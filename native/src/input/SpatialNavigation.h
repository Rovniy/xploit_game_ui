#pragma once

#include "layout/Rect.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace xgu::dom {
class Element;
}

namespace xgu::layout {
class LayoutEngine;
}

// Moving the focus up, down, left and right, as a gamepad does it. The rules are
// those of the CSS Spatial Navigation draft (css-nav-1), as far as they fit a game.
namespace xgu::input {

enum class Direction : uint8_t { Up, Down, Left, Right };

// "up", "down", "left" and "right", as the page and the host call them.
const char* directionName(Direction direction);
std::optional<Direction> directionNamed(std::string_view name);

// What one step in a direction comes to. Neither: there is nothing that way.
struct NavigationStep {
    // Gets the focus. The element that has it already when that is out of sight.
    dom::Element* target = nullptr;
    // Without a target: scrolls to these offsets.
    dom::Element* scroller = nullptr;
    float scrollLeft = 0.0f;
    float scrollTop = 0.0f;
};

// Where the step starts.
struct NavigationStart {
    dom::Element* focused = nullptr;
    // Without a focus: where it was when its element went away, if it did.
    std::optional<layout::Rect> lost;
    // The element that had it when the view lost the keyboard. The step only goes back
    // to it, whatever the direction, if the player can see it.
    dom::Element* left = nullptr;
};

// `candidates` are the elements that can take the focus, in document order. An element
// is found only where the pointer could reach it too, so nothing behind an open window
// is. The containers that scroll are searched from the inside out; one that can still
// scroll that way does so before the search leaves it.
//
// Layout has to be up to date. May move scroll offsets to look at what is out of sight,
// and puts them back.
NavigationStep findNavigationStep(layout::LayoutEngine& layout, const std::vector<dom::Element*>& candidates,
                                  const NavigationStart& start, Direction direction);

} // namespace xgu::input
