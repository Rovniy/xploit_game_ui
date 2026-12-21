#pragma once

#include "layout/Rect.h"

#include <optional>

namespace xgu::layout {

class LayoutBox;

// One bar of a box that scrolls, in the coordinates the box was laid out in.
struct ScrollbarPart {
    Rect track;          // where the thumb runs
    Rect thumb;          // what is painted
    Rect grab;           // where the pointer takes hold of the thumb: wider than it
    float travel = 0.0f; // how far the thumb moves from one end of the track to the other
};

// The bars sit over the content at the end and at the bottom of the padding box
// and take no room, as overlay scrollbars do. Painting and the pointer both take
// them from here, so a thumb is grabbed where it is drawn.
struct Scrollbars {
    std::optional<ScrollbarPart> vertical;
    std::optional<ScrollbarPart> horizontal;
};

// Nothing for an axis that does not scroll, or with scrollbar-width: none. A
// bar in LayoutBox::activeScrollbars() is wider, to show that it can be dragged.
Scrollbars scrollbarsOf(const LayoutBox& box);

} // namespace xgu::layout
