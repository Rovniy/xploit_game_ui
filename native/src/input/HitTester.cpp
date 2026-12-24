#include "input/HitTester.h"

#include "css/ComputedStyle.h"
#include "dom/Element.h"
#include "layout/LayoutBox.h"
#include "paint/BoxGeometry.h"
#include "text/InlineContent.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace xgu::input {
namespace {

using css::ComputedStyle;
using layout::LayoutBox;

bool isRendered(const LayoutBox& box) {
    const ComputedStyle* style = box.style();
    return style && style->display != css::Display::None;
}

bool takesPointer(const ComputedStyle* style) {
    return style && style->pointerEvents != css::PointerEvents::None &&
           style->visibility == css::Visibility::Visible;
}

// Takes a point from the content of `context` into that of `box`, which is somewhere
// in it. False when something between the two clips the point away.
bool enterContent(const LayoutBox& context, const LayoutBox* box, float& x, float& y) {
    if (!box || box == &context) {
        return true;
    }
    if (!enterContent(context, box->parent(), x, y)) {
        return false;
    }
    if (!box->isAnonymous() && box->style()->clipsOverflow()) {
        if (!paint::contains(paint::paddingBoxRRect(*box), x, y)) {
            return false;
        }
        x += box->scrollLeft();
        y += box->scrollTop();
    }
    return true;
}

struct Tester {
    const LayoutBox* root = nullptr;
    HitResult result;

    // Runs the box subtree with the point already in the box's parent space.
    bool testBox(LayoutBox& box, float px, float py);
    bool testText(LayoutBox& box, float px, float py);
    bool testInlineElement(LayoutBox& box, float px, float py);
    bool testChildren(LayoutBox& box, float px, float py);
    bool testStacked(const LayoutBox& context, LayoutBox& box, float px, float py);
    bool record(LayoutBox& box, dom::Element& element, float px, float py);
};

bool Tester::record(LayoutBox& box, dom::Element& element, float px, float py) {
    result.box = &box;
    // A ::before or ::after is its element as far as events and :hover go.
    result.element = element.isPseudoElement() && element.pseudoHost() ? element.pseudoHost() : &element;
    result.localX = px;
    result.localY = py;
    return true;
}

bool Tester::testStacked(const LayoutBox& context, LayoutBox& box, float px, float py) {
    return enterContent(context, box.parent(), px, py) && testBox(box, px, py);
}

// Reverse paint order: what was painted last is tested first. Same rules as
// paint::Painter.
bool Tester::testChildren(LayoutBox& box, float px, float py) {
    std::vector<paint::StackedBox> stacked;
    if (&box == root || paint::createsStackingContext(box)) {
        stacked = paint::stackedBoxes(box);
    }
    auto next = stacked.rbegin();
    for (; next != stacked.rend() && next->order >= 0; ++next) {
        if (testStacked(box, *next->box, px, py)) {
            return true;
        }
    }
    const std::vector<std::unique_ptr<LayoutBox>>& children = box.children();
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
        if (!paint::leavesTreeOrder(**it) && testBox(**it, px, py)) {
            return true;
        }
    }
    for (; next != stacked.rend(); ++next) {
        if (testStacked(box, *next->box, px, py)) {
            return true;
        }
    }
    return false;
}

// An anonymous box: the text of an element, with images and buttons in it. The
// style it reads is the container's, and the container has applied it already.
bool Tester::testText(LayoutBox& box, float px, float py) {
    const std::vector<std::unique_ptr<LayoutBox>>& atomics = box.atomicInlines();
    for (auto it = atomics.rbegin(); it != atomics.rend(); ++it) {
        if (!paint::leavesTreeOrder(**it) && testBox(**it, px, py)) {
            return true;
        }
    }
    if (!box.overflowRect().contains(px, py)) {
        return false;
    }
    dom::Element* element = &box.owner();
    const LayoutBox* text = box.textBox();
    if (text::InlineContent* content = text ? text->inlineContent() : nullptr;
        content && content->hasInlineElements()) {
        const layout::Rect& origin = text->borderBox();
        if (dom::Element* inner = content->elementAtPoint(px - origin.x, py - origin.y, content->partOf(box))) {
            element = inner;
        } else if (&box != text) {
            return false; // between its lines
        } else if (!content->aparts().empty()) {
            // What left the text counts for how far it reaches, and is not in its lines.
            const layout::Rect lines{origin.x, origin.y, std::max(origin.width, content->lineExtent()),
                                     std::max(origin.height, content->layout(origin.width).height)};
            if (!lines.contains(px, py)) {
                return false;
            }
        }
    }
    // An inline element that takes no events leaves them to what is around it.
    while (element != &box.owner() && !takesPointer(element->computedStyle())) {
        element = element->parentElement();
        if (!element) {
            return false;
        }
    }
    return takesPointer(element->computedStyle()) && record(box, *element, px, py);
}

// An inline element that is painted apart from the text it stands in.
bool Tester::testInlineElement(LayoutBox& box, float px, float py) {
    if (!box.style()->clipPath.empty() && !paint::clipPathOutline(box).contains(px, py)) {
        return false;
    }
    const std::vector<paint::StackedBox> stacked =
        paint::createsStackingContext(box) ? paint::stackedBoxes(box) : std::vector<paint::StackedBox>();
    auto next = stacked.rbegin();
    for (; next != stacked.rend() && next->order >= 0; ++next) {
        if (testStacked(box, *next->box, px, py)) {
            return true;
        }
    }
    if (testText(box, px, py)) {
        return true;
    }
    for (; next != stacked.rend(); ++next) {
        if (testStacked(box, *next->box, px, py)) {
            return true;
        }
    }
    return false;
}

bool Tester::testBox(LayoutBox& box, float px, float py) {
    if (!isRendered(box)) {
        return false;
    }
    if (box.isAnonymous()) {
        return box.kind() == layout::BoxKind::InlineElement ? testInlineElement(box, px, py) : testText(box, px, py);
    }

    const ComputedStyle* style = box.style();
    float localX = px;
    float localY = py;
    if (!style->transform.identity) {
        SkMatrix inverse;
        if (!paint::transformMatrix(box).invert(&inverse)) {
            return false; // degenerate transform: nothing is reachable
        }
        const SkPoint point = inverse.mapPoint(SkPoint{px, py});
        localX = point.x();
        localY = point.y();
    }

    if (!style->clipPath.empty() && !paint::clipPathOutline(box).contains(localX, localY)) {
        return false;
    }

    const bool inside = box.borderBox().contains(localX, localY);
    // overflow: hidden clips descendants, including out-of-flow ones, so a point
    // outside the padding box cannot reach anything inside.
    const bool reachesContent =
        !style->clipsOverflow() || (inside && paint::contains(paint::paddingBoxRRect(box), localX, localY));
    // Children live in the scrolled content space.
    if (reachesContent && testChildren(box, localX + box.scrollLeft(), localY + box.scrollTop())) {
        return true;
    }

    // The box itself, last: its own background paints below its children.
    return inside && takesPointer(style) &&
           (!style->hasBorderRadius() || paint::contains(paint::borderBoxRRect(box), localX, localY)) &&
           record(box, box.owner(), localX, localY);
}

} // namespace

HitResult hitTest(LayoutBox& root, float x, float y) {
    Tester tester;
    tester.root = &root;
    tester.testBox(root, x, y);
    return tester.result;
}

} // namespace xgu::input
