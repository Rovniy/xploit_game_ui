#include "core/HitMap.h"

#include "css/ComputedStyle.h"
#include "dom/Element.h"
#include "layout/LayoutBox.h"
#include "paint/BoxGeometry.h"
#include "text/InlineContent.h"

#include <include/core/SkMatrix.h>

#include <memory>
#include <utility>

namespace xgu {
namespace {

using css::ComputedStyle;
using layout::LayoutBox;

// <html> and <body> cover the whole view, so they only count when they show.
bool wantsPointer(const dom::Element& element) {
    const ComputedStyle* style = element.computedStyle();
    if (!style || style->pointerEvents == css::PointerEvents::None || style->visibility != css::Visibility::Visible) {
        return false;
    }
    if (element.knownTag() == html::HtmlTag::Html || element.knownTag() == html::HtmlTag::Body) {
        return !style->backgroundColor.isTransparent() || style->background.gradient.valid() ||
               !style->background.image.empty();
    }
    return true;
}

// Walks the boxes the way input::hitTest does, carrying the transforms, the
// scroll offsets and the clips down instead of taking a point up.
struct Collector {
    std::vector<SkRect>& rects;

    // What applies to everything inside a box.
    struct Space {
        SkMatrix toView;
        SkRect clip;
        // A rectangle already in the list: whatever lies inside it adds nothing,
        // which keeps the list to a handful of entries.
        SkRect covering;
    };

    void add(const layout::Rect& rect, Space& space) {
        SkRect bounds = space.toView.mapRect(paint::toSkRect(rect));
        if (bounds.intersect(space.clip) && !space.covering.contains(bounds)) {
            rects.push_back(bounds);
            space.covering = bounds;
        }
    }

    void visit(const LayoutBox& box, Space space) {
        const ComputedStyle* style = box.style();
        if (!style || style->display == css::Display::None) {
            return;
        }
        if (box.isAnonymous()) {
            visitText(box, space);
            return;
        }
        if (!style->transform.identity) {
            space.toView.preConcat(paint::transformMatrix(box));
        }
        if (!style->clipPath.empty() &&
            !space.clip.intersect(space.toView.mapRect(paint::clipPathOutline(box).getBounds()))) {
            return;
        }
        if (wantsPointer(box.owner())) {
            add(box.borderBox(), space);
        }
        if (style->clipsOverflow() &&
            !space.clip.intersect(space.toView.mapRect(paint::toSkRect(box.paddingBox())))) {
            return; // nothing inside can be reached
        }
        space.toView.preTranslate(-box.scrollLeft(), -box.scrollTop());
        for (const std::unique_ptr<LayoutBox>& child : box.children()) {
            visit(*child, space);
        }
    }

    void visitText(const LayoutBox& box, const Space& space) {
        Space own = space;
        if (wantsPointer(box.owner())) {
            add(box.overflowRect(), own);
        } else if (text::InlineContent* content = box.inlineContent(); content && content->hasInlineElements()) {
            // A link in a text that takes no events itself.
            content->forEachInlineElement([&](dom::Element& element) {
                if (!wantsPointer(element)) {
                    return;
                }
                for (layout::Rect rect : content->rectsForElement(element)) {
                    rect.x += box.borderBox().x;
                    rect.y += box.borderBox().y;
                    add(rect, own);
                }
            });
        }
        for (const std::unique_ptr<LayoutBox>& child : box.atomicInlines()) {
            visit(*child, space);
        }
    }
};

} // namespace

void HitMap::rebuild(const layout::LayoutBox* root) {
    std::vector<SkRect> rects;
    if (root) {
        constexpr float kUnbounded = 1.0e9f;
        Collector{rects}.visit(*root, {SkMatrix::I(), SkRect::MakeLTRB(-kUnbounded, -kUnbounded, kUnbounded, kUnbounded),
                                       SkRect::MakeEmpty()});
    }
    std::lock_guard lock(mutex_);
    rects_ = std::move(rects);
}

bool HitMap::contains(float x, float y) const {
    std::lock_guard lock(mutex_);
    for (const SkRect& rect : rects_) {
        if (rect.contains(x, y)) {
            return true;
        }
    }
    return false;
}

} // namespace xgu
