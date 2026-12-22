#pragma once

#include <include/core/SkRect.h>

#include <mutex>
#include <vector>

namespace xgu::layout {
class LayoutBox;
}

namespace xgu {

// Where the page wants the pointer, as a flat list of rectangles in CSS pixels
// of the view. The runtime thread rebuilds it when a frame moved something or changed
// who takes the pointer, see Document::noteHitAreas(). The host's main thread asks it
// whether a click belongs to the page or to the game behind it, without going near
// the DOM.
//
// Rotated and rounded boxes count with their bounding rectangle: the question is
// only who gets the click, and the page hit-tests it exactly afterwards.
class HitMap {
public:
    // Runtime thread. `root` may be null, for a view that shows nothing.
    void rebuild(const layout::LayoutBox* root);
    // Any thread.
    bool contains(float x, float y) const;

private:
    mutable std::mutex mutex_;
    std::vector<SkRect> rects_;
};

} // namespace xgu
