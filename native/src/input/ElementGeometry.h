#pragma once

#include "core/RefCounted.h"
#include "layout/Rect.h"

#include <include/core/SkMatrix.h>

#include <vector>

namespace xgu::dom {
class Element;
}

namespace xgu::layout {
class LayoutBox;
}

// Where elements are on screen. Layout frames know nothing of scrolling and
// transforms; everything a script or the pointer asks about does.
//
// Nothing here runs layout: call Document::updateLayout() first.
namespace xgu::input {

// From the coordinates `box` was laid out in to the view, in CSS pixels.
SkMatrix boxToView(const layout::LayoutBox& box);
// The same for what is inside the box and scrolls with it.
SkMatrix contentToView(const layout::LayoutBox& box);

// What the element covers: its border box, or one rectangle per line of an
// inline element. Empty when it is not rendered.
std::vector<layout::Rect> clientRects(const dom::Element& element);
layout::Rect boundingClientRect(const dom::Element& element);

// A point of the view relative to the padding edge of the element, with its
// transform undone. This is what MouseEvent.offsetX and offsetY report.
SkPoint offsetWithin(const dom::Element& element, float x, float y);

enum class ScrollAlignment { Start, Center, End, Nearest };

// Scrolls every container around the element so that it shows. Returns the
// containers that moved, for their `scroll` events.
std::vector<RefPtr<dom::Element>> scrollIntoView(dom::Element& element, ScrollAlignment block,
                                                 ScrollAlignment inlineAxis);

} // namespace xgu::input
