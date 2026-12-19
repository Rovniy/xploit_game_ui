#include "paint/BoxGeometry.h"

#include "dom/Element.h"

#include <algorithm>
#include <cmath>

namespace xgu::paint {
namespace {
// Resolves a border radius against the box it rounds.
float resolveRadius(const css::Length& radius, float boxWidth, float boxHeight, const css::LengthContext& context) {
    if (radius.isPercent()) {
        // CSS resolves horizontal radii against the width and vertical ones
        // against the height; the engine keeps corners circular, so the smaller
        // dimension wins.
        return radius.value / 100.0f * std::min(boxWidth, boxHeight);
    }
    return std::max(0.0f, css::resolveLength(radius, context, 0.0f));
}

} // namespace

SkRect toSkRect(const layout::Rect& rect) {
    return SkRect::MakeXYWH(rect.x, rect.y, rect.width, rect.height);
}

// Rounded rectangle of a box, shrunk by `inset` on every side (used for the
// inner edge of a border).
SkRRect roundedRect(const layout::Rect& box, const css::ComputedStyle& style, const css::LengthContext& context,
                    const float inset[4]) {
    SkRect rect = toSkRect(box);
    if (inset) {
        rect.fLeft += inset[css::kLeft];
        rect.fTop += inset[css::kTop];
        rect.fRight -= inset[css::kRight];
        rect.fBottom -= inset[css::kBottom];
        if (rect.fRight < rect.fLeft) {
            rect.fRight = rect.fLeft;
        }
        if (rect.fBottom < rect.fTop) {
            rect.fBottom = rect.fTop;
        }
    }
    if (!style.hasBorderRadius()) {
        return SkRRect::MakeRect(rect);
    }
    const float width = box.width;
    const float height = box.height;
    // The inner curve is the outer one minus the border it sits behind. With
    // borders of different widths that makes an ellipse, not a circle.
    const auto corner = [&](css::Corner which, css::Side vertical, css::Side horizontal) {
        const float radius =
            resolveRadius(style.borderRadius[static_cast<size_t>(which)], width, height, context);
        return SkVector{std::max(0.0f, radius - (inset ? inset[horizontal] : 0.0f)),
                        std::max(0.0f, radius - (inset ? inset[vertical] : 0.0f))};
    };
    const SkVector corners[4] = {
        corner(css::kTopLeft, css::kTop, css::kLeft),
        corner(css::kTopRight, css::kTop, css::kRight),
        corner(css::kBottomRight, css::kBottom, css::kRight),
        corner(css::kBottomLeft, css::kBottom, css::kLeft),
    };
    SkRRect result;
    result.setRectRadii(rect, corners);
    return result;
}

SkRRect borderBoxRRect(const layout::LayoutBox& box) {
    return roundedRect(box.borderBox(), *box.style(), box.lengthContext(), nullptr);
}

SkRRect paddingBoxRRect(const layout::LayoutBox& box) {
    const float inset[4] = {box.borderEdge(css::kTop), box.borderEdge(css::kRight), box.borderEdge(css::kBottom),
                            box.borderEdge(css::kLeft)};
    return roundedRect(box.borderBox(), *box.style(), box.lengthContext(), inset);
}

bool contains(const SkRRect& rrect, float x, float y) {
    const SkRect& bounds = rrect.rect();
    if (x < bounds.fLeft || x > bounds.fRight || y < bounds.fTop || y > bounds.fBottom) {
        return false;
    }
    if (rrect.isRect() || rrect.isEmpty()) {
        return true;
    }
    // Inside the bounds: only the four corner ellipses can still exclude it.
    const SkRRect::Corner corners[4] = {SkRRect::kUpperLeft_Corner, SkRRect::kUpperRight_Corner,
                                        SkRRect::kLowerRight_Corner, SkRRect::kLowerLeft_Corner};
    for (const SkRRect::Corner corner : corners) {
        const SkVector radius = rrect.radii(corner);
        if (radius.fX <= 0.0f || radius.fY <= 0.0f) {
            continue;
        }
        const float centreX = corner == SkRRect::kUpperLeft_Corner || corner == SkRRect::kLowerLeft_Corner
                                  ? bounds.fLeft + radius.fX
                                  : bounds.fRight - radius.fX;
        const float centreY = corner == SkRRect::kUpperLeft_Corner || corner == SkRRect::kUpperRight_Corner
                                  ? bounds.fTop + radius.fY
                                  : bounds.fBottom - radius.fY;
        const bool inCornerQuadrant =
            (corner == SkRRect::kUpperLeft_Corner || corner == SkRRect::kLowerLeft_Corner ? x < centreX
                                                                                          : x > centreX) &&
            (corner == SkRRect::kUpperLeft_Corner || corner == SkRRect::kUpperRight_Corner ? y < centreY
                                                                                           : y > centreY);
        if (!inCornerQuadrant) {
            continue;
        }
        const float dx = (x - centreX) / radius.fX;
        const float dy = (y - centreY) / radius.fY;
        return dx * dx + dy * dy <= 1.0f;
    }
    return true;
}

// The transform matrix with its origin applied, ready for SkCanvas::concat.
SkMatrix transformMatrix(const layout::LayoutBox& box) {
    const css::ComputedStyle& style = *box.style();
    const layout::Rect& frame = box.borderBox();
    const auto axis = [&](size_t index, float extent) {
        const css::Length& length = style.transformOrigin[index];
        if (length.isPercent()) {
            return length.value / 100.0f * extent;
        }
        return css::resolveLength(length, box.lengthContext(), extent / 2.0f);
    };
    const float originX = frame.x + axis(0, frame.width);
    const float originY = frame.y + axis(1, frame.height);

    // A translation in per cent is relative to the size of the box itself.
    const css::Transform& transform = style.transform;
    const float moveX = transform.e + transform.ew * frame.width + transform.eh * frame.height;
    const float moveY = transform.f + transform.fw * frame.width + transform.fh * frame.height;
    SkMatrix matrix = SkMatrix::MakeAll(transform.a, transform.c, moveX, transform.b, transform.d, moveY, 0.0f,
                                        0.0f, 1.0f);
    SkMatrix result = SkMatrix::Translate(originX, originY);
    result.preConcat(matrix);
    result.preTranslate(-originX, -originY);
    return result;
}

bool isVisible(const layout::LayoutBox& box) {
    const css::ComputedStyle* style = box.style();
    return style && style->visibility == css::Visibility::Visible;
}

// z-index of a box for ordering; boxes that are not stacking contexts sort as 0.
int stackingOrder(const layout::LayoutBox& box) {
    const css::ComputedStyle* style = box.style();
    return style && !style->zIndexAuto ? style->zIndex : 0;
}

bool createsStackingContext(const layout::LayoutBox& box) {
    const css::ComputedStyle* style = box.style();
    return style && style->createsStackingContext();
}

bool isPositioned(const layout::LayoutBox& box) {
    const css::ComputedStyle* style = box.style();
    return style && style->isPositioned();
}

bool leavesTreeOrder(const layout::LayoutBox& box) {
    return !box.isAnonymous() && (createsStackingContext(box) || isPositioned(box));
}

namespace {

void collectStacked(const layout::LayoutBox& parent, bool damaged, std::vector<StackedBox>& out) {
    const auto visit = [&](layout::LayoutBox& child) {
        const css::ComputedStyle* style = child.style();
        if (!style || style->display == css::Display::None) {
            return;
        }
        if (leavesTreeOrder(child)) {
            const bool context = createsStackingContext(child);
            out.push_back({&child, context ? stackingOrder(child) : 0, damaged});
            if (context) {
                return;
            }
        }
        const dom::Element* element = child.element();
        collectStacked(child, damaged || (element && (element->dirtyBits() & dom::kDirtyPaintChildren) != 0), out);
    };
    for (const std::unique_ptr<layout::LayoutBox>& child : parent.atomicInlines()) {
        visit(*child);
    }
    for (const std::unique_ptr<layout::LayoutBox>& child : parent.children()) {
        visit(*child);
    }
}

} // namespace

std::vector<StackedBox> stackedBoxes(const layout::LayoutBox& context) {
    std::vector<StackedBox> boxes;
    collectStacked(context, false, boxes);
    std::stable_sort(boxes.begin(), boxes.end(),
                     [](const StackedBox& a, const StackedBox& b) { return a.order < b.order; });
    return boxes;
}

} // namespace xgu::paint