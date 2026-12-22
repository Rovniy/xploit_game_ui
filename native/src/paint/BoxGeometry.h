#pragma once

#include "css/ComputedStyle.h"
#include "layout/LayoutBox.h"

#include <include/core/SkMatrix.h>
#include <include/core/SkPath.h>
#include <include/core/SkRRect.h>
#include <include/core/SkRect.h>

#include <utility>
#include <vector>

// Geometry shared by painting and hit testing. Both have to agree on where a box
// is, which corners are rounded, what a transform does and in which order boxes
// stack, so the rules live in one place and neither can drift from the other.
namespace xgu::paint {

SkRect toSkRect(const layout::Rect& rect);

// SkMatrix::mapRect, to the bit. Every box is mapped on every frame, nearly always
// by a scale and a translation, and Skia's own way is many times slower in our build:
// its vector types are plain loops under MSVC.
inline SkRect mapRect(const SkMatrix& matrix, const SkRect& rect) {
    if (!matrix.isScaleTranslate()) {
        return matrix.mapRect(rect);
    }
    float left = rect.fLeft * matrix.getScaleX() + matrix.getTranslateX();
    float right = rect.fRight * matrix.getScaleX() + matrix.getTranslateX();
    float top = rect.fTop * matrix.getScaleY() + matrix.getTranslateY();
    float bottom = rect.fBottom * matrix.getScaleY() + matrix.getTranslateY();
    // Not left > right: a NaN ends up on the side where Skia has it.
    if (!(left < right)) {
        std::swap(left, right);
    }
    if (!(top < bottom)) {
        std::swap(top, bottom);
    }
    return SkRect::MakeLTRB(left, top, right, bottom);
}

// Rounded rectangle of `box`, shrunk by `inset` on every side when given (the
// inner edge of a border). `context` resolves the radii.
SkRRect roundedRect(const layout::Rect& box, const css::ComputedStyle& style, const css::LengthContext& context,
                    const float inset[4]);
SkRRect borderBoxRRect(const layout::LayoutBox& box);
SkRRect paddingBoxRRect(const layout::LayoutBox& box);

// True when the point is inside the rounded rectangle. SkRRect::contains only
// answers for whole rectangles, and hit testing asks about a point.
bool contains(const SkRRect& rrect, float x, float y);

// The box's transform with transform-origin applied, ready for SkCanvas::concat.
SkMatrix transformMatrix(const layout::LayoutBox& box);

// The shape of clip-path around the border box, which is also where a pointer
// reaches the box and what is in it. Empty when nothing is left.
SkPath clipPathOutline(const layout::LayoutBox& box);

bool isVisible(const layout::LayoutBox& box);
// z-index used for ordering; boxes that are not stacking contexts sort as 0.
int stackingOrder(const layout::LayoutBox& box);
bool createsStackingContext(const layout::LayoutBox& box);
bool isPositioned(const layout::LayoutBox& box);

// Whether a box is painted apart from its siblings, at its place in the stacking
// context: it is positioned, or is a stacking context itself.
bool leavesTreeOrder(const layout::LayoutBox& box);

struct StackedBox {
    layout::LayoutBox* box = nullptr;
    int order = 0;
    // Something between the context and the box asks for all it holds to be
    // painted again.
    bool damaged = false;
    // Something between the two clips it.
    bool clipped = false;
};
// The boxes in `context` that leave the tree order, however deep, from the lowest to
// the highest. Those with a negative order go below what stays in it, the others
// above. A box in here that is a context itself keeps its own to itself.
std::vector<StackedBox> stackedBoxes(const layout::LayoutBox& context);

} // namespace xgu::paint
