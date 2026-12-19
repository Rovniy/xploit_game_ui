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

// Same rules as paint::Painter::paintChildren.
bool isOutOfOrder(const LayoutBox& box) {
    return !box.isAnonymous() && (paint::createsStackingContext(box) || paint::isPositioned(box));
}

struct Tester {
    HitResult result;

    // Runs the box subtree with the point already in the box's parent space.
    bool testBox(LayoutBox& box, float px, float py);
    bool testText(LayoutBox& box, float px, float py);
    bool testChildren(LayoutBox& box, float px, float py);
    bool record(LayoutBox& box, dom::Element& element, float px, float py);
};

bool Tester::record(LayoutBox& box, dom::Element& element, float px, float py) {
    result.box = &box;
    result.element = &element;
    result.localX = px;
    result.localY = py;
    return true;
}

bool Tester::testChildren(LayoutBox& box, float px, float py) {
    const std::vector<std::unique_ptr<LayoutBox>>& children = box.children();
    // Reverse paint order: what was painted last is tested first. Most boxes
    // paint their children in tree order, and sorting those would only cost time.
    if (std::none_of(children.begin(), children.end(),
                     [](const std::unique_ptr<LayoutBox>& child) { return isOutOfOrder(*child); })) {
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            if (testBox(**it, px, py)) {
                return true;
            }
        }
        return false;
    }

    struct Ordered {
        int layer; // negative z-index, in flow, positioned, positive z-index
        int order;
        LayoutBox* box;
    };
    std::vector<Ordered> ordered;
    ordered.reserve(children.size());
    for (const std::unique_ptr<LayoutBox>& child : children) {
        if (!isOutOfOrder(*child)) {
            ordered.push_back({1, 0, child.get()});
            continue;
        }
        const int order = paint::createsStackingContext(*child) ? paint::stackingOrder(*child) : 0;
        ordered.push_back({order < 0 ? 0 : order > 0 ? 3 : 2, order, child.get()});
    }
    std::stable_sort(ordered.begin(), ordered.end(), [](const Ordered& a, const Ordered& b) {
        return a.layer != b.layer ? a.layer < b.layer : a.order < b.order;
    });
    for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
        if (testBox(*it->box, px, py)) {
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
        if (testBox(**it, px, py)) {
            return true;
        }
    }
    if (!box.overflowRect().contains(px, py)) {
        return false;
    }
    dom::Element* element = &box.owner();
    if (text::InlineContent* content = box.inlineContent(); content && content->hasInlineElements()) {
        const layout::Rect& origin = box.borderBox();
        if (dom::Element* inner = content->elementAtPoint(px - origin.x, py - origin.y)) {
            element = inner;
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

bool Tester::testBox(LayoutBox& box, float px, float py) {
    if (!isRendered(box)) {
        return false;
    }
    if (box.isAnonymous()) {
        return testText(box, px, py);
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
    tester.testBox(root, x, y);
    return tester.result;
}

} // namespace xgu::input
