#include "input/ElementGeometry.h"

#include "css/ComputedStyle.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "layout/LayoutBox.h"
#include "paint/BoxGeometry.h"

#include <algorithm>

namespace xgu::input {
namespace {

using layout::LayoutBox;
using layout::Rect;

void applyOwnTransform(const LayoutBox& box, SkMatrix& matrix) {
    // An anonymous box reads the style of its container, whose transform is
    // applied when the walk gets there.
    const css::ComputedStyle* style = box.style();
    if (!box.isAnonymous() && style && !style->transform.identity) {
        matrix.postConcat(paint::transformMatrix(box));
    }
}

void applyAncestors(const LayoutBox& box, SkMatrix& matrix) {
    for (const LayoutBox* ancestor = box.parent(); ancestor; ancestor = ancestor->parent()) {
        matrix.postTranslate(-ancestor->scrollLeft(), -ancestor->scrollTop());
        applyOwnTransform(*ancestor, matrix);
    }
}

// The box whose content an element without a box of its own is part of.
const LayoutBox* containerOf(const dom::Element& element) {
    for (const dom::Element* parent = element.parentElement(); parent; parent = parent->parentElement()) {
        if (const LayoutBox* box = parent->layoutBox()) {
            return box;
        }
    }
    return nullptr;
}

Rect mapRect(const SkMatrix& matrix, const Rect& rect) {
    const SkRect mapped = matrix.mapRect(paint::toSkRect(rect));
    return Rect{mapped.x(), mapped.y(), mapped.width(), mapped.height()};
}

std::vector<Rect> inlineRects(const dom::Element& element) {
    const dom::Document* document = element.document();
    return document && document->boxProvider() ? document->boxProvider()->inlineRectsFor(element)
                                               : std::vector<Rect>();
}

Rect unite(const std::vector<Rect>& rects) {
    if (rects.empty()) {
        return Rect{};
    }
    float left = rects.front().x;
    float top = rects.front().y;
    float right = rects.front().right();
    float bottom = rects.front().bottom();
    for (const Rect& rect : rects) {
        left = std::min(left, rect.x);
        top = std::min(top, rect.y);
        right = std::max(right, rect.right());
        bottom = std::max(bottom, rect.bottom());
    }
    return Rect{left, top, right - left, bottom - top};
}

// The scroll offset along one axis that puts [start, start + size) where
// `alignment` wants it in a viewport of `extent`.
float alignedScroll(float current, float start, float size, float extent, ScrollAlignment alignment) {
    switch (alignment) {
    case ScrollAlignment::Start:
        return start;
    case ScrollAlignment::Center:
        return start + size * 0.5f - extent * 0.5f;
    case ScrollAlignment::End:
        return start + size - extent;
    case ScrollAlignment::Nearest:
        break;
    }
    const float atStart = start;
    const float atEnd = start + size - extent;
    // Bigger than the viewport: the two edges swap roles, and showing either
    // one is as good as it gets.
    return std::clamp(current, std::min(atStart, atEnd), std::max(atStart, atEnd));
}

} // namespace

SkMatrix boxToView(const LayoutBox& box) {
    SkMatrix matrix;
    applyOwnTransform(box, matrix);
    applyAncestors(box, matrix);
    return matrix;
}

SkMatrix contentToView(const LayoutBox& box) {
    SkMatrix matrix = SkMatrix::Translate(-box.scrollLeft(), -box.scrollTop());
    applyOwnTransform(box, matrix);
    applyAncestors(box, matrix);
    return matrix;
}

std::vector<Rect> clientRects(const dom::Element& element) {
    if (const LayoutBox* box = element.layoutBox()) {
        return {mapRect(boxToView(*box), box->borderBox())};
    }
    std::vector<Rect> rects = inlineRects(element);
    if (const LayoutBox* container = rects.empty() ? nullptr : containerOf(element)) {
        const SkMatrix matrix = contentToView(*container);
        for (Rect& rect : rects) {
            rect = mapRect(matrix, rect);
        }
    }
    return rects;
}

Rect boundingClientRect(const dom::Element& element) { return unite(clientRects(element)); }

SkPoint offsetWithin(const dom::Element& element, float x, float y) {
    if (const LayoutBox* box = element.layoutBox()) {
        SkMatrix inverse;
        if (!boxToView(*box).invert(&inverse)) {
            return SkPoint::Make(0.0f, 0.0f); // scaled to nothing
        }
        const SkPoint local = inverse.mapPoint(SkPoint::Make(x, y));
        const Rect padding = box->paddingBox();
        return SkPoint::Make(local.x() - padding.x, local.y() - padding.y);
    }
    const Rect bounds = boundingClientRect(element);
    return SkPoint::Make(x - bounds.x, y - bounds.y);
}

std::vector<RefPtr<dom::Element>> scrollIntoView(dom::Element& element, ScrollAlignment block,
                                                 ScrollAlignment inlineAxis) {
    std::vector<RefPtr<dom::Element>> scrolled;
    LayoutBox* box = element.layoutBox();
    Rect target = box ? box->borderBox() : unite(inlineRects(element));
    // An inline element sits inside its container, which may scroll itself.
    LayoutBox* ancestor = box ? box->parent() : const_cast<LayoutBox*>(containerOf(element));
    for (; ancestor; ancestor = ancestor->parent()) {
        if (ancestor->scrollsHorizontally() || ancestor->scrollsVertically()) {
            const Rect viewport = ancestor->paddingBox();
            const float left = alignedScroll(ancestor->scrollLeft(), target.x - viewport.x, target.width,
                                             viewport.width, inlineAxis);
            const float top = alignedScroll(ancestor->scrollTop(), target.y - viewport.y, target.height,
                                            viewport.height, block);
            if (ancestor->setScroll(ancestor->scrollsHorizontally() ? left : ancestor->scrollLeft(),
                                    ancestor->scrollsVertically() ? top : ancestor->scrollTop())) {
                ancestor->owner().markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
                scrolled.emplace_back(&ancestor->owner());
            }
        }
        // Further out, the element is where the scrolling left it.
        target.x -= ancestor->scrollLeft();
        target.y -= ancestor->scrollTop();
    }
    return scrolled;
}

} // namespace xgu::input
