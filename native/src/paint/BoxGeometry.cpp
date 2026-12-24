#include "paint/BoxGeometry.h"

#include "dom/Element.h"
#include "text/InlineContent.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <span>

namespace xgu::paint {
namespace {
// Resolves a border radius against the box it rounds.
float resolveRadius(const css::Length& radius, float boxWidth, float boxHeight, const css::LengthContext& context) {
    if (radius.isRelative()) {
        // CSS resolves horizontal radii against the width and vertical ones
        // against the height; the engine keeps corners circular, so the smaller
        // dimension wins.
        return std::max(0.0f, css::resolveAgainst(radius, std::min(boxWidth, boxHeight), context));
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
        if (length.isRelative()) {
            return css::resolveAgainst(length, extent, box.lengthContext());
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

SkPath clipPathOutline(const layout::LayoutBox& box) {
    const css::ClipPath& clip = box.style()->clipPath;
    const layout::Rect& frame = box.borderBox();
    // The lengths are in px or per cent, see ClipPath.
    const auto at = [&clip](size_t index, float extent) {
        const css::Length& length = clip.lengths[index];
        return css::resolveAgainst(length, extent, css::LengthContext{}, length.value);
    };
    // The distance from the centre to the nearer or to the farther side.
    const auto toSide = [&clip](size_t index, float centre, float extent) {
        const float toStart = std::fabs(centre);
        const float toEnd = std::fabs(extent - centre);
        return clip.lengths[index].isAuto() ? std::min(toStart, toEnd) : std::max(toStart, toEnd);
    };
    const auto isSide = [&clip](size_t index) { return clip.lengths[index].isAuto() || clip.lengths[index].isNone(); };
    switch (clip.shape) {
    case css::ClipShape::None:
        break;
    case css::ClipShape::Inset: {
        const SkRect rect = SkRect::MakeLTRB(frame.x + at(3, frame.width), frame.y + at(0, frame.height),
                                             frame.right() - at(1, frame.width), frame.bottom() - at(2, frame.height));
        if (rect.isEmpty()) {
            return SkPath();
        }
        SkVector corners[4];
        for (size_t i = 0; i < 4; ++i) {
            const float radius = at(4 + i, std::min(frame.width, frame.height));
            corners[i] = {radius, radius};
        }
        SkRRect shape;
        shape.setRectRadii(rect, corners);
        return SkPath::RRect(shape);
    }
    case css::ClipShape::Circle:
    case css::ClipShape::Ellipse: {
        const bool circle = clip.shape == css::ClipShape::Circle;
        const size_t centre = circle ? 1 : 2;
        const float x = at(centre, frame.width);
        const float y = at(centre + 1, frame.height);
        float radiusX = 0.0f;
        float radiusY = 0.0f;
        if (!circle) {
            radiusX = isSide(0) ? toSide(0, x, frame.width) : at(0, frame.width);
            radiusY = isSide(1) ? toSide(1, y, frame.height) : at(1, frame.height);
        } else if (isSide(0)) {
            const float acrossX = toSide(0, x, frame.width);
            const float acrossY = toSide(0, y, frame.height);
            radiusX = radiusY = clip.lengths[0].isAuto() ? std::min(acrossX, acrossY) : std::max(acrossX, acrossY);
        } else {
            radiusX = radiusY = at(0, std::hypot(frame.width, frame.height) / std::sqrt(2.0f));
        }
        if (radiusX <= 0.0f || radiusY <= 0.0f) {
            return SkPath();
        }
        return SkPath::Oval(SkRect::MakeLTRB(frame.x + x - radiusX, frame.y + y - radiusY, frame.x + x + radiusX,
                                             frame.y + y + radiusY));
    }
    case css::ClipShape::Polygon: {
        std::vector<SkPoint> points;
        points.reserve(clip.lengths.size() / 2);
        for (size_t i = 0; i + 1 < clip.lengths.size(); i += 2) {
            points.push_back({frame.x + at(i, frame.width), frame.y + at(i + 1, frame.height)});
        }
        return SkPath::Polygon(points, true, clip.evenOdd ? SkPathFillType::kEvenOdd : SkPathFillType::kWinding);
    }
    }
    return SkPath::Rect(toSkRect(frame));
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
    if (style && box.kind() == layout::BoxKind::InlineElement) {
        return style->hasEffect() || (style->isPositioned() && !style->zIndexAuto); // not by a transform
    }
    return style && style->createsStackingContext();
}

bool isPositioned(const layout::LayoutBox& box) {
    const css::ComputedStyle* style = box.style();
    return style && style->isPositioned();
}

bool leavesTreeOrder(const layout::LayoutBox& box) {
    return box.kind() == layout::BoxKind::InlineElement ||
           (!box.isAnonymous() && (createsStackingContext(box) || isPositioned(box)));
}

namespace {

bool isOutOfFlow(const layout::LayoutBox& box) {
    const css::ComputedStyle* style = box.isAnonymous() ? nullptr : box.style();
    return style && (style->position == css::PositionType::Absolute || style->position == css::PositionType::Fixed);
}

// The box of a text comes after those that were found in it and are positioned. Calls
// visit(box) for them, `found`, and for the boxes in the text in the order of the document.
template <typename Visit>
void visitLine(std::span<const std::unique_ptr<layout::LayoutBox>> found, const layout::LayoutBox& line,
               const Visit& visit) {
    const std::vector<std::unique_ptr<layout::LayoutBox>>& boxes = line.atomicInlines();
    const std::vector<text::InlineContent::Positioned>& places = line.inlineContent()->positioned();
    // From the last to the first: those in front of the text are in `found` as well.
    std::vector<size_t> before(found.size(), 0);
    for (size_t i = found.size(), place = places.size(); i > 0; --i) {
        while (place > 0 && places[place - 1].element.get() != &found[i - 1]->owner()) {
            --place;
        }
        if (place == 0) {
            break;
        }
        before[i - 1] = places[--place].boxesBefore;
    }
    size_t next = 0;
    for (size_t i = 0; i < boxes.size(); ++i) {
        for (; next < found.size() && before[next] <= i; ++next) {
            visit(*found[next]);
        }
        visit(*boxes[i]);
    }
    for (; next < found.size(); ++next) {
        visit(*found[next]);
    }
}

void collectStacked(const layout::LayoutBox& parent, bool damaged, bool clipped, std::vector<StackedBox>& out) {
    const auto visit = [&](layout::LayoutBox& child) {
        const css::ComputedStyle* style = child.style();
        if (!style || style->display == css::Display::None) {
            return;
        }
        if (leavesTreeOrder(child)) {
            const bool context = createsStackingContext(child);
            out.push_back({&child, context ? stackingOrder(child) : 0, damaged, clipped});
            if (context) {
                return;
            }
        }
        // An inline element has bits of its own as well, and no box of its own to clip with.
        const dom::Element* element = child.kind() == layout::BoxKind::InlineContext ? nullptr : &child.owner();
        if (element && child.paintReach() && !child.hasStackedInside() &&
            (element->dirtyBits() & dom::kDirtyPaintMask) == 0) {
            return; // there was nothing in here when it was painted, and nothing has changed
        }
        const size_t before = out.size();
        collectStacked(child, damaged || (element && (element->dirtyBits() & dom::kDirtyPaintChildren) != 0),
                       clipped || (!child.isAnonymous() && style->clipsOverflow()), out);
        child.setStackedInside(out.size() > before);
    };
    for (const std::unique_ptr<layout::LayoutBox>& child : parent.atomicInlines()) {
        visit(*child);
    }
    const std::vector<std::unique_ptr<layout::LayoutBox>>& children = parent.children();
    size_t waiting = 0; // from here on they are positioned, and not visited
    for (size_t i = 0; i < children.size(); ++i) {
        if (isOutOfFlow(*children[i])) {
            continue;
        }
        const std::span<const std::unique_ptr<layout::LayoutBox>> found(children.data() + waiting, i - waiting);
        waiting = i + 1;
        if (!found.empty() && children[i]->inlineContent() && !children[i]->atomicInlines().empty()) {
            visitLine(found, *children[i], visit);
            continue;
        }
        for (const std::unique_ptr<layout::LayoutBox>& child : found) {
            visit(*child);
        }
        visit(*children[i]);
    }
    for (; waiting < children.size(); ++waiting) {
        visit(*children[waiting]);
    }
}

} // namespace

std::vector<StackedBox> stackedBoxes(const layout::LayoutBox& context) {
    std::vector<StackedBox> boxes;
    collectStacked(context, false, false, boxes);
    std::stable_sort(boxes.begin(), boxes.end(),
                     [](const StackedBox& a, const StackedBox& b) { return a.order < b.order; });
    return boxes;
}

} // namespace xgu::paint