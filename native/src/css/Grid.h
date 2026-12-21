#pragma once

#include "css/CssValue.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace xgu::css {

// --- grid tracks ----------------------------------------------------------------

// One end of the size of a grid track: a length or a percentage, a share of the
// free room (fr), or what the items in the track need.
enum class GridSizeKind : uint8_t { Length, Flex, Auto, MinContent, MaxContent, FitContent };

struct GridBreadth {
    GridSizeKind kind = GridSizeKind::Auto;
    Length length;     // Length, and the limit of FitContent
    float flex = 0.0f; // Flex: how many fr

    bool isIntrinsic() const {
        return kind == GridSizeKind::Auto || kind == GridSizeKind::MinContent || kind == GridSizeKind::MaxContent ||
               kind == GridSizeKind::FitContent;
    }
    bool operator==(const GridBreadth&) const = default;
};

// minmax(min, max); a single size is both ends, except that `1fr` is
// minmax(auto, 1fr) and fit-content(L) is minmax(auto, fit-content(L)).
struct GridTrackSize {
    GridBreadth min;
    GridBreadth max;

    bool isFlexible() const { return max.kind == GridSizeKind::Flex; }
    bool operator==(const GridTrackSize&) const = default;
};

enum class GridAutoRepeat : uint8_t { None, Fill, Fit };

// grid-template-columns or grid-template-rows. repeat() with a count is written
// out; repeat(auto-fill) and repeat(auto-fit) wait for the size of the grid.
struct GridTrackList {
    std::vector<GridTrackSize> tracks;
    // The names of the lines between them: none, or one list more than there are
    // tracks.
    std::vector<std::vector<std::string>> lineNames;
    GridAutoRepeat autoRepeat = GridAutoRepeat::None;
    size_t autoIndex = 0; // the repeated tracks come before tracks[autoIndex]
    // The names written just before repeat(auto-fill); lineNames[autoIndex] has
    // those after it.
    std::vector<std::string> namesBeforeRepeat;
    std::vector<GridTrackSize> autoTracks;
    std::vector<std::vector<std::string>> autoLineNames; // autoTracks.size() + 1

    bool isNone() const { return tracks.empty() && autoRepeat == GridAutoRepeat::None; }
    bool operator==(const GridTrackList&) const = default;
};

// --- grid areas -----------------------------------------------------------------

struct GridArea {
    std::string name;
    // Lines from 0, the end one past the last track.
    uint32_t rowStart = 0;
    uint32_t rowEnd = 0;
    uint32_t columnStart = 0;
    uint32_t columnEnd = 0;

    bool operator==(const GridArea&) const = default;
};

struct GridTemplateAreas {
    uint32_t rows = 0;
    uint32_t columns = 0;
    std::vector<GridArea> areas;
    std::vector<std::string> rowTexts; // the strings, for reading them back

    bool isNone() const { return rows == 0; }
    const GridArea* find(const std::string& name) const;
    bool operator==(const GridTemplateAreas&) const = default;
};

// grid-row-start and the others: auto, a line by its number or its name, or a
// number of tracks to span.
struct GridLine {
    enum class Kind : uint8_t { Auto, Line, Span };
    Kind kind = Kind::Auto;
    int32_t number = 0; // Line: from 1, or from -1 at the end; 0 when named. Span: how many
    std::string name;   // Line: a named line, or an area

    bool isAuto() const { return kind == Kind::Auto; }
    bool operator==(const GridLine&) const = default;
};

// What grid-template-*, grid-auto-* and grid-auto-flow make of a grid
// container. Kept apart from the rest of the style, which most elements have.
struct GridContainerStyle {
    GridTrackList columns;
    GridTrackList rows;
    GridTemplateAreas areas;
    std::vector<GridTrackSize> autoColumns; // empty: auto
    std::vector<GridTrackSize> autoRows;
    bool columnFlow = false;
    bool dense = false;

    bool operator==(const GridContainerStyle&) const = default;
};

// grid-row-start and the others, for a grid item.
struct GridPlacement {
    GridLine columnStart;
    GridLine columnEnd;
    GridLine rowStart;
    GridLine rowEnd;

    bool operator==(const GridPlacement&) const = default;
};

// The style keeps a null pointer while all of them are initial. These give the
// part to change, a copy when another style shares it.
template <typename T> T& writable(std::shared_ptr<const T>& shared) {
    if (!shared || shared.use_count() > 1) {
        shared = std::make_shared<const T>(shared ? *shared : T{});
    }
    return const_cast<T&>(*shared);
}
template <typename T> const T& valueOf(const std::shared_ptr<const T>& shared) {
    static const T initial{};
    return shared ? *shared : initial;
}
template <typename T> bool sameValue(const std::shared_ptr<const T>& a, const std::shared_ptr<const T>& b) {
    return a == b || valueOf(a) == valueOf(b);
}

// From the components of a declaration value; false when they are not one. A
// calc() is taken for a length, so the parser can check a value before the
// cascade has resolved it.
bool parseGridTrackList(const std::vector<CssValue>& components, GridTrackList& out);
bool parseGridTrackSizes(const std::vector<CssValue>& components, std::vector<GridTrackSize>& out);
bool parseGridAreas(const std::vector<CssValue>& components, GridTemplateAreas& out);
bool parseGridLine(const std::vector<CssValue>& components, GridLine& out);

// The components as the declaration keeps them: the names of lines and areas
// keep their case, which keywords lose after parsing.
CssValue gridTrackListValue(const std::vector<CssValue>& components);
CssValue gridLineValue(const std::vector<CssValue>& components);
// A grid line that is a name: what a shorthand repeats for the end it omits.
bool isGridLineName(const std::vector<CssValue>& components);

// Read back as CSS; `length` writes a length the way the caller wants it.
using LengthText = std::function<std::string(const Length&)>;
std::string gridTrackListText(const GridTrackList& list, const LengthText& length);
std::string gridTrackSizesText(const std::vector<GridTrackSize>& sizes, const LengthText& length);
std::string gridAreasText(const GridTemplateAreas& areas);
std::string gridLineText(const GridLine& line);

} // namespace xgu::css
