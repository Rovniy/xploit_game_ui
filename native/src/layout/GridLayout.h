#pragma once

#include "css/ComputedStyle.h"
#include "layout/Rect.h"

#include <optional>
#include <string>
#include <vector>

namespace xgu::layout {

// What a grid has to ask about its items, which only the layout engine knows.
// Every size is the outer one, margins included.
class GridItemSizer {
public:
    virtual ~GridItemSizer() = default;
    virtual float minContentWidth(size_t item) = 0;
    virtual float maxContentWidth(size_t item) = 0;
    // How high the item is in an area `width` wide.
    virtual float heightAt(size_t item, float width) = 0;
};

// How many times repeat(auto-fill) and repeat(auto-fit) give their tracks: as
// many as fit into `fitInto`, else the fewest that reach `reach`, else once.
struct GridRepeatRoom {
    std::optional<float> fitInto;
    std::optional<float> reach;
};

struct GridInput {
    const css::ComputedStyle* style = nullptr; // of the container
    css::LengthContext context;
    // The content box, on the axes where it is known.
    std::optional<float> width;
    std::optional<float> height;
    // What the repetitions are counted against. Not always the size above: a
    // grid that is as high as its rows counts against its max-height.
    GridRepeatRoom columnRoom;
    GridRepeatRoom rowRoom;
    // Only the least width the columns fit into is wanted; no rows, no areas.
    bool minContent = false;
    // The placement of each item, in document order; null for auto.
    std::vector<const css::GridPlacement*> items;
};

struct GridOutput {
    // The size of each track, the implicit ones after the explicit ones.
    std::vector<float> columns;
    std::vector<float> rows;
    size_t explicitColumns = 0;
    size_t explicitRows = 0;
    // The names of the lines of the explicit grid, for getComputedStyle.
    std::vector<std::vector<std::string>> columnNames;
    std::vector<std::vector<std::string>> rowNames;
    // Where each item goes, from the corner of the content box.
    std::vector<Rect> areas;
    // What the tracks and the gaps between them add up to.
    float width = 0.0f;
    float height = 0.0f;
};

// Places the items and sizes the tracks: CSS Grid Layout, chapters 7 to 12,
// for one writing mode and without subgrid. docs/css-support.md says what is left out.
GridOutput layoutGrid(const GridInput& input, GridItemSizer& sizer);

} // namespace xgu::layout
