#include "layout/GridLayout.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <tuple>
#include <utility>

namespace xgu::layout {
namespace {

using css::GridSizeKind;

constexpr float kInfinity = std::numeric_limits<float>::infinity();
// More tracks than this is a page that went wrong; repeat() stops there.
constexpr size_t kMaxTracks = 1000;

enum Axis : size_t { kColumns = 0, kRows = 1 };

std::optional<float> definiteBreadth(const css::GridBreadth& breadth, std::optional<float> available,
                                     const css::LengthContext& context) {
    if (breadth.kind != GridSizeKind::Length) {
        return std::nullopt;
    }
    // A percentage of a size that is not known yet is auto.
    if ((breadth.length.isPercent() || breadth.length.isMixed()) && !available) {
        return std::nullopt;
    }
    return std::max(0.0f, css::resolveAgainst(breadth.length, available.value_or(0.0f), context));
}

// --- the explicit grid -------------------------------------------------------------

// The tracks of one axis with repeat(auto-fill) written out.
struct ExplicitTracks {
    std::vector<css::GridTrackSize> sizes;
    std::vector<std::vector<std::string>> names; // one more than there are sizes
    // repeat(auto-fit): these tracks collapse when no item is in them.
    size_t fitBegin = 0;
    size_t fitEnd = 0;
};

// What one track takes, for counting how many repetitions fit.
float repeatedSize(const css::GridTrackSize& size, std::optional<float> available, const css::LengthContext& context) {
    const std::optional<float> least = definiteBreadth(size.min, available, context);
    const std::optional<float> most = definiteBreadth(size.max, available, context);
    if (most) {
        return least ? std::max(*most, *least) : *most;
    }
    return least.value_or(0.0f);
}

ExplicitTracks expandTracks(const css::GridTrackList& list, std::optional<float> available, const GridRepeatRoom& room,
                            float gap, const css::LengthContext& context) {
    ExplicitTracks out;
    const auto append = [](std::vector<std::string>& to, const std::vector<std::string>& from) {
        to.insert(to.end(), from.begin(), from.end());
    };
    size_t repetitions = 0;
    if (list.autoRepeat != css::GridAutoRepeat::None && !list.autoTracks.empty()) {
        // As many as fit, gaps included, or as many as reach the least size; one
        // when neither is known.
        repetitions = 1;
        const std::optional<float> target = room.fitInto ? room.fitInto : room.reach;
        if (target) {
            float others = 0.0f;
            for (const css::GridTrackSize& size : list.tracks) {
                others += repeatedSize(size, available, context);
            }
            float repeated = 0.0f;
            for (const css::GridTrackSize& size : list.autoTracks) {
                repeated += repeatedSize(size, available, context);
            }
            const float each = repeated + gap * static_cast<float>(list.autoTracks.size());
            const float left = *target - others - gap * (static_cast<float>(list.tracks.size()) - 1.0f);
            if (each > 0.0f && left > 0.0f) {
                const float times = left / each;
                repetitions = std::max<size_t>(
                    1, static_cast<size_t>(room.fitInto ? std::floor(times + 1.0e-4f) : std::ceil(times - 1.0e-4f)));
            }
        }
        repetitions = std::min(repetitions, std::max<size_t>(1, kMaxTracks / list.autoTracks.size()));
    }
    static const std::vector<std::string> kNoNames;
    out.names.emplace_back();
    for (size_t i = 0; i <= list.tracks.size(); ++i) {
        if (repetitions > 0 && i == list.autoIndex) {
            append(out.names.back(), list.namesBeforeRepeat);
            out.fitBegin = out.sizes.size();
            for (size_t time = 0; time < repetitions; ++time) {
                append(out.names.back(), list.autoLineNames.front());
                for (size_t j = 0; j < list.autoTracks.size(); ++j) {
                    out.sizes.push_back(list.autoTracks[j]);
                    out.names.push_back(j + 1 < list.autoLineNames.size() ? list.autoLineNames[j + 1] : kNoNames);
                }
            }
            out.fitEnd = list.autoRepeat == css::GridAutoRepeat::Fit ? out.sizes.size() : out.fitBegin;
        }
        if (i < list.lineNames.size()) {
            append(out.names.back(), list.lineNames[i]);
        }
        if (i < list.tracks.size()) {
            out.sizes.push_back(list.tracks[i]);
            out.names.emplace_back();
        }
    }
    return out;
}

// --- placement ----------------------------------------------------------------------

struct Lines {
    int32_t explicitTracks = 0;
    std::vector<std::vector<std::string>> names; // of each explicit line

    std::optional<int32_t> find(const std::string& name) const {
        for (size_t line = 0; line < names.size(); ++line) {
            if (std::find(names[line].begin(), names[line].end(), name) != names[line].end()) {
                return static_cast<int32_t>(line);
            }
        }
        return std::nullopt;
    }
};

// A line as an index from 0.
int32_t resolveLine(const css::GridLine& line, const Lines& lines, bool isEnd) {
    if (line.name.empty()) {
        // From 1 at the start or -1 at the end. Nothing is made before the first
        // line: what would start there starts at it.
        return line.number > 0 ? line.number - 1 : std::max(0, lines.explicitTracks + 1 + line.number);
    }
    // An area names the lines around it: foo-start and foo-end.
    if (const std::optional<int32_t> edge = lines.find(line.name + (isEnd ? "-end" : "-start"))) {
        return *edge;
    }
    if (const std::optional<int32_t> named = lines.find(line.name)) {
        return *named;
    }
    return lines.explicitTracks + 1; // every implicit line has the names nobody gave
}

struct AxisSpan {
    std::optional<int32_t> start;
    int32_t span = 1;
};

AxisSpan resolveSpan(const css::GridLine& start, const css::GridLine& end, const Lines& lines) {
    using Kind = css::GridLine::Kind;
    const auto limit = [](int32_t span) { return std::clamp(span, 1, static_cast<int32_t>(kMaxTracks)); };
    std::optional<int32_t> from;
    std::optional<int32_t> to;
    if (start.kind == Kind::Line) {
        from = resolveLine(start, lines, false);
    }
    if (end.kind == Kind::Line) {
        to = resolveLine(end, lines, true);
    }
    if (from && to) {
        if (*from > *to) {
            std::swap(from, to);
        }
        return {from, limit(*to - *from)};
    }
    if (from) {
        return {from, limit(end.kind == Kind::Span ? end.number : 1)};
    }
    if (to) {
        const int32_t first = std::max(0, *to - (start.kind == Kind::Span ? start.number : 1));
        return {first, limit(*to - first)};
    }
    return {std::nullopt, limit(start.kind == Kind::Span ? start.number : end.kind == Kind::Span ? end.number : 1)};
}

// Which cells are taken: [secondary][primary], rows and columns in a row flow.
class Occupancy {
public:
    bool isFree(int32_t secondary, int32_t secondarySpan, int32_t primary, int32_t primarySpan) const {
        const int32_t lastRow = std::min(secondary + secondarySpan, static_cast<int32_t>(cells_.size()));
        for (int32_t s = secondary; s < lastRow; ++s) {
            const std::vector<bool>& row = cells_[static_cast<size_t>(s)];
            const int32_t last = std::min(primary + primarySpan, static_cast<int32_t>(row.size()));
            for (int32_t p = primary; p < last; ++p) {
                if (row[static_cast<size_t>(p)]) {
                    return false;
                }
            }
        }
        return true;
    }
    void take(int32_t secondary, int32_t secondarySpan, int32_t primary, int32_t primarySpan) {
        const auto rows = static_cast<size_t>(secondary + secondarySpan);
        if (cells_.size() < rows) {
            cells_.resize(rows);
        }
        for (int32_t s = secondary; s < secondary + secondarySpan; ++s) {
            std::vector<bool>& row = cells_[static_cast<size_t>(s)];
            const auto columns = static_cast<size_t>(primary + primarySpan);
            if (row.size() < columns) {
                row.resize(columns, false);
            }
            for (int32_t p = primary; p < primary + primarySpan; ++p) {
                row[static_cast<size_t>(p)] = true;
            }
        }
    }

private:
    std::vector<std::vector<bool>> cells_;
};

struct Placed {
    int32_t start[2] = {0, 0}; // [kColumns], [kRows]
    int32_t span[2] = {1, 1};
    int32_t end(size_t axis) const { return start[axis] + span[axis]; }
};

// Where a dense flow has to start looking. It takes the first room from the beginning,
// and cells are never given back, so there is still none before the place where an
// item of the same size, or a smaller one, found its own. Without this memory a grid
// of n items looks at n * n cells.
class DenseSearch {
public:
    // A place as [secondary][primary], in the order the search goes through them.
    using Place = std::pair<int32_t, int32_t>;

    Place startFor(int32_t secondarySpan, int32_t primarySpan) const {
        Place start{0, 0};
        for (const Found& found : found_) {
            if (found.secondarySpan <= secondarySpan && found.primarySpan <= primarySpan) {
                start = std::max(start, found.place);
            }
        }
        return start;
    }
    void remember(int32_t secondarySpan, int32_t primarySpan, Place place) {
        for (Found& found : found_) {
            if (found.secondarySpan == secondarySpan && found.primarySpan == primarySpan) {
                found.place = place;
                return;
            }
        }
        found_.push_back({secondarySpan, primarySpan, place});
    }

private:
    struct Found {
        int32_t secondarySpan = 1;
        int32_t primarySpan = 1;
        Place place;
    };
    std::vector<Found> found_; // one for each size there is, which are few
};

// The grid item placement algorithm of CSS Grid, chapter 8.5.
std::vector<Placed> placeItems(const GridInput& input, const Lines (&lines)[2], bool columnFlow, bool dense) {
    static const css::GridPlacement kAutomatic;
    const size_t count = input.items.size();
    std::vector<std::array<AxisSpan, 2>> spans(count);
    for (size_t i = 0; i < count; ++i) {
        const css::GridPlacement& placement = input.items[i] ? *input.items[i] : kAutomatic;
        spans[i][kColumns] = resolveSpan(placement.columnStart, placement.columnEnd, lines[kColumns]);
        spans[i][kRows] = resolveSpan(placement.rowStart, placement.rowEnd, lines[kRows]);
    }
    // The cursor moves along the primary axis and goes on to the next line of
    // the secondary one: columns and rows in a row flow.
    const size_t primary = columnFlow ? kRows : kColumns;
    const size_t secondary = 1 - primary;
    Occupancy cells;
    std::vector<Placed> placed(count);
    std::vector<bool> done(count, false);
    const auto put = [&](size_t i, int32_t along, int32_t across) {
        placed[i].start[secondary] = along;
        placed[i].start[primary] = across;
        placed[i].span[secondary] = spans[i][secondary].span;
        placed[i].span[primary] = spans[i][primary].span;
        cells.take(along, spans[i][secondary].span, across, spans[i][primary].span);
        done[i] = true;
    };

    // 1. What has its place on both axes.
    for (size_t i = 0; i < count; ++i) {
        if (spans[i][kColumns].start && spans[i][kRows].start) {
            put(i, *spans[i][secondary].start, *spans[i][primary].start);
        }
    }
    // 2. What has its row (in a row flow), in the first room in that row: after
    //    the items this step put there before, unless the flow is dense.
    std::map<int32_t, int32_t> nextInRow;
    std::map<int32_t, DenseSearch> denseInRow;
    for (size_t i = 0; i < count; ++i) {
        if (done[i] || !spans[i][secondary].start) {
            continue;
        }
        const int32_t along = *spans[i][secondary].start;
        const int32_t alongSpan = spans[i][secondary].span;
        const int32_t acrossSpan = spans[i][primary].span;
        int32_t across = dense ? denseInRow[along].startFor(alongSpan, acrossSpan).second : nextInRow[along];
        while (!cells.isFree(along, alongSpan, across, acrossSpan)) {
            ++across;
        }
        put(i, along, across);
        if (dense) {
            denseInRow[along].remember(alongSpan, acrossSpan, {0, across});
        } else {
            nextInRow[along] = across + acrossSpan;
        }
    }
    // 3. How many tracks the primary axis has.
    int32_t primaryCount = lines[primary].explicitTracks;
    for (size_t i = 0; i < count; ++i) {
        if (done[i]) {
            primaryCount = std::max(primaryCount, placed[i].end(primary));
        } else if (spans[i][primary].start) {
            primaryCount = std::max(primaryCount, *spans[i][primary].start + spans[i][primary].span);
        } else {
            primaryCount = std::max(primaryCount, spans[i][primary].span);
        }
    }
    // 4. The rest, where the cursor finds room.
    int32_t cursorAlong = 0;
    int32_t cursorAcross = 0;
    DenseSearch denseAnywhere;
    std::map<int32_t, DenseSearch> denseInColumn;
    for (size_t i = 0; i < count; ++i) {
        if (done[i]) {
            continue;
        }
        const int32_t alongSpan = spans[i][secondary].span;
        const int32_t acrossSpan = spans[i][primary].span;
        if (spans[i][primary].start) {
            const int32_t across = *spans[i][primary].start;
            if (dense) {
                cursorAlong = denseInColumn[across].startFor(alongSpan, acrossSpan).first;
            } else if (across < cursorAcross) {
                ++cursorAlong;
            }
            cursorAcross = across;
            while (!cells.isFree(cursorAlong, alongSpan, across, acrossSpan)) {
                ++cursorAlong;
            }
            put(i, cursorAlong, across);
            if (dense) {
                denseInColumn[across].remember(alongSpan, acrossSpan, {cursorAlong, 0});
            }
            continue;
        }
        if (dense) {
            std::tie(cursorAlong, cursorAcross) = denseAnywhere.startFor(alongSpan, acrossSpan);
        }
        for (;;) {
            if (cursorAcross + acrossSpan > primaryCount) {
                ++cursorAlong;
                cursorAcross = 0;
            } else if (cells.isFree(cursorAlong, alongSpan, cursorAcross, acrossSpan)) {
                break;
            } else {
                ++cursorAcross;
            }
        }
        put(i, cursorAlong, cursorAcross);
        if (dense) {
            denseAnywhere.remember(alongSpan, acrossSpan, {cursorAlong, cursorAcross});
        }
    }
    return placed;
}

// --- track sizing ---------------------------------------------------------------------

struct Track {
    GridSizeKind minKind = GridSizeKind::Auto;
    GridSizeKind maxKind = GridSizeKind::Auto;
    float minValue = 0.0f;
    float maxValue = 0.0f; // a fixed max, or what fit-content() stops at
    float flex = 0.0f;
    float base = 0.0f;
    float limit = 0.0f;
    bool collapsed = false; // an empty track of repeat(auto-fit)

    bool isFlexible() const { return maxKind == GridSizeKind::Flex; }
    bool intrinsicMin() const { return minKind != GridSizeKind::Length; }
    bool intrinsicMax() const { return maxKind != GridSizeKind::Length && maxKind != GridSizeKind::Flex; }
};

Track makeTrack(const css::GridTrackSize& size, std::optional<float> available, const css::LengthContext& context) {
    Track track;
    track.minKind = size.min.kind;
    track.maxKind = size.max.kind;
    if (size.min.kind == GridSizeKind::Length) {
        const std::optional<float> least = definiteBreadth(size.min, available, context);
        track.minKind = least ? GridSizeKind::Length : GridSizeKind::Auto;
        track.minValue = least.value_or(0.0f);
    }
    if (size.max.kind == GridSizeKind::Length) {
        const std::optional<float> most = definiteBreadth(size.max, available, context);
        track.maxKind = most ? GridSizeKind::Length : GridSizeKind::Auto;
        track.maxValue = most.value_or(0.0f);
    } else if (size.max.kind == GridSizeKind::FitContent) {
        const std::optional<float> most =
            definiteBreadth(css::GridBreadth{GridSizeKind::Length, size.max.length}, available, context);
        track.maxKind = most ? GridSizeKind::FitContent : GridSizeKind::MaxContent;
        track.maxValue = most.value_or(0.0f);
    } else if (size.max.kind == GridSizeKind::Flex) {
        track.flex = size.max.flex;
    }
    return track;
}

struct AxisItem {
    int32_t start = 0;
    int32_t span = 1;
};

// How big an fr is when `space` is shared by the tracks in [begin, end): a
// flexible track that would get less than its base size keeps that instead.
float frSize(const std::vector<Track>& tracks, int32_t begin, int32_t end, float space) {
    std::vector<bool> inflexible(tracks.size(), false);
    for (;;) {
        float leftover = space;
        float flexes = 0.0f;
        for (int32_t k = begin; k < end; ++k) {
            const Track& track = tracks[static_cast<size_t>(k)];
            if (track.isFlexible() && !inflexible[static_cast<size_t>(k)]) {
                flexes += track.flex;
            } else {
                leftover -= track.base;
            }
        }
        const float fr = leftover / std::max(flexes, 1.0f);
        bool changed = false;
        for (int32_t k = begin; k < end; ++k) {
            const Track& track = tracks[static_cast<size_t>(k)];
            if (track.isFlexible() && !inflexible[static_cast<size_t>(k)] && fr * track.flex < track.base) {
                inflexible[static_cast<size_t>(k)] = true;
                changed = true;
            }
        }
        if (!changed) {
            return std::max(0.0f, fr);
        }
    }
}

float gapsBetween(const std::vector<Track>& tracks, float gap) {
    const auto visible =
        std::count_if(tracks.begin(), tracks.end(), [](const Track& track) { return !track.collapsed; });
    return visible > 1 ? gap * static_cast<float>(visible - 1) : 0.0f;
}

float usedSpace(const std::vector<Track>& tracks, float gap) {
    float used = gapsBetween(tracks, gap);
    for (const Track& track : tracks) {
        used += track.base;
    }
    return used;
}

// The track sizing algorithm of CSS Grid, chapter 12, for one axis. The
// contribution of an item is its min-content one, or with `most` its
// max-content one.
void sizeTracks(std::vector<Track>& tracks, const std::vector<AxisItem>& items, std::optional<float> available,
                float gap, bool minContent, bool stretch, const std::function<float(size_t, bool)>& contribution) {
    // 1. What the sizes are before any item is looked at.
    for (Track& track : tracks) {
        if (track.collapsed) {
            // A fixed size of 0, which shares in no fraction either.
            track.minKind = track.maxKind = GridSizeKind::Length;
            track.minValue = track.maxValue = track.flex = 0.0f;
        }
        track.base = track.minKind == GridSizeKind::Length ? track.minValue : 0.0f;
        track.limit = track.maxKind == GridSizeKind::Length ? track.maxValue
                      : track.isFlexible()                  ? track.base
                                                            : kInfinity;
        track.limit = std::max(track.limit, track.base);
    }
    const auto crossesFlexible = [&tracks](const AxisItem& item) {
        for (int32_t k = item.start; k < item.start + item.span; ++k) {
            if (tracks[static_cast<size_t>(k)].isFlexible()) {
                return true;
            }
        }
        return false;
    };
    const auto grow = [](float& limit, float value) { limit = limit == kInfinity ? value : std::max(limit, value); };

    // 2. Items in one track that is not flexible.
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].span != 1) {
            continue;
        }
        Track& track = tracks[static_cast<size_t>(items[i].start)];
        if (track.isFlexible() || track.collapsed) {
            continue;
        }
        if (track.minKind == GridSizeKind::Auto || track.minKind == GridSizeKind::MinContent) {
            track.base = std::max(track.base, contribution(i, false));
        } else if (track.minKind == GridSizeKind::MaxContent) {
            track.base = std::max(track.base, contribution(i, true));
        }
        if (track.maxKind == GridSizeKind::MinContent) {
            grow(track.limit, contribution(i, false));
        } else if (track.maxKind == GridSizeKind::MaxContent || track.maxKind == GridSizeKind::Auto) {
            grow(track.limit, contribution(i, true));
        } else if (track.maxKind == GridSizeKind::FitContent) {
            grow(track.limit, std::min(contribution(i, true), track.maxValue));
        }
    }
    // Items across several tracks share what they need out among them: the
    // ones that span fewer tracks first, and the ones in a flexible track last,
    // which only flexible tracks take.
    const auto distribute = [&](const std::vector<size_t>& group, bool flexible) {
        std::vector<float> baseIncrease(tracks.size(), 0.0f);
        std::vector<float> limitIncrease(tracks.size(), 0.0f);
        for (const size_t i : group) {
            const AxisItem& item = items[i];
            std::vector<size_t> forBase;
            std::vector<size_t> forLimit;
            float bases = gap * static_cast<float>(item.span - 1);
            float limits = bases;
            for (int32_t k = item.start; k < item.start + item.span; ++k) {
                const auto index = static_cast<size_t>(k);
                const Track& track = tracks[index];
                bases += track.base;
                limits += track.limit == kInfinity ? track.base : track.limit;
                if (track.intrinsicMin() && (!flexible || track.isFlexible())) {
                    forBase.push_back(index);
                }
                if (!flexible && track.intrinsicMax()) {
                    forLimit.push_back(index);
                }
            }
            if (!forBase.empty()) {
                const float extra = contribution(i, false) - bases;
                for (const size_t index : forBase) {
                    baseIncrease[index] = std::max(baseIncrease[index], extra / static_cast<float>(forBase.size()));
                }
            }
            if (!forLimit.empty()) {
                const float extra = contribution(i, true) - limits;
                for (const size_t index : forLimit) {
                    limitIncrease[index] = std::max(limitIncrease[index], extra / static_cast<float>(forLimit.size()));
                }
            }
        }
        for (size_t index = 0; index < tracks.size(); ++index) {
            Track& track = tracks[index];
            track.base += baseIncrease[index];
            if (limitIncrease[index] > 0.0f) {
                track.limit = (track.limit == kInfinity ? track.base : track.limit) + limitIncrease[index];
            }
            if (track.limit != kInfinity) {
                track.limit = std::max(track.limit, track.base);
            }
        }
    };
    int32_t widest = 1;
    for (const AxisItem& item : items) {
        widest = std::max(widest, item.span);
    }
    for (int32_t span = 2; span <= widest; ++span) {
        std::vector<size_t> group;
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].span == span && !crossesFlexible(items[i])) {
                group.push_back(i);
            }
        }
        if (!group.empty()) {
            distribute(group, false);
        }
    }
    std::vector<size_t> inFlexible;
    for (size_t i = 0; i < items.size(); ++i) {
        if (crossesFlexible(items[i])) {
            inFlexible.push_back(i);
        }
    }
    if (!inFlexible.empty()) {
        distribute(inFlexible, true);
    }
    for (Track& track : tracks) {
        track.limit = track.limit == kInfinity ? track.base : std::max(track.limit, track.base);
    }

    // 3. The free space goes to the tracks that may grow, up to their limits.
    if (!minContent) {
        if (!available) {
            for (Track& track : tracks) {
                track.base = track.limit; // as wide as the content wants
            }
        } else {
            float free = *available - usedSpace(tracks, gap);
            while (free > 0.01f) {
                const auto growable = std::count_if(tracks.begin(), tracks.end(), [](const Track& track) {
                    return !track.collapsed && track.base < track.limit;
                });
                if (growable == 0) {
                    break;
                }
                const float share = free / static_cast<float>(growable);
                for (Track& track : tracks) {
                    if (!track.collapsed && track.base < track.limit) {
                        const float delta = std::min(share, track.limit - track.base);
                        track.base += delta;
                        free -= delta;
                    }
                }
            }
        }
    }

    // 4. Flexible tracks share what is left by their fr.
    const bool anyFlexible =
        std::any_of(tracks.begin(), tracks.end(), [](const Track& track) { return track.isFlexible(); });
    if (!minContent && anyFlexible) {
        float fr = 0.0f;
        const auto count = static_cast<int32_t>(tracks.size());
        if (available) {
            fr = frSize(tracks, 0, count, *available - gapsBetween(tracks, gap));
        } else {
            // As big as the content of the flexible tracks needs an fr to be.
            for (const Track& track : tracks) {
                if (track.isFlexible()) {
                    fr = std::max(fr, track.flex > 1.0f ? track.base / track.flex : track.base);
                }
            }
            for (const size_t i : inFlexible) {
                const AxisItem& item = items[i];
                const float space = contribution(i, true) - gap * static_cast<float>(item.span - 1);
                fr = std::max(fr, frSize(tracks, item.start, item.start + item.span, space));
            }
        }
        for (Track& track : tracks) {
            if (track.isFlexible()) {
                track.base = std::max(track.base, fr * track.flex);
                track.limit = track.base;
            }
        }
    }

    // 5. With normal or stretch alignment, the auto tracks take what is still free.
    if (!minContent && stretch && available) {
        const float free = *available - usedSpace(tracks, gap);
        const auto stretchable = std::count_if(tracks.begin(), tracks.end(), [](const Track& track) {
            return !track.collapsed && track.maxKind == GridSizeKind::Auto;
        });
        if (free > 0.0f && stretchable > 0) {
            for (Track& track : tracks) {
                if (!track.collapsed && track.maxKind == GridSizeKind::Auto) {
                    track.base += free / static_cast<float>(stretchable);
                }
            }
        }
    }
}

enum class Distribution : uint8_t { Start, End, Center, Between, Around, Evenly };

Distribution fromJustify(css::Justify justify, bool& stretch) {
    switch (justify) {
    case css::Justify::FlexEnd:
        return Distribution::End;
    case css::Justify::Center:
        return Distribution::Center;
    case css::Justify::SpaceBetween:
        return Distribution::Between;
    case css::Justify::SpaceAround:
        return Distribution::Around;
    case css::Justify::SpaceEvenly:
        return Distribution::Evenly;
    case css::Justify::Normal:
    case css::Justify::Stretch:
        stretch = true;
        break;
    case css::Justify::FlexStart:
        break;
    }
    return Distribution::Start;
}

Distribution fromAlign(css::Align align, bool& stretch) {
    switch (align) {
    case css::Align::FlexEnd:
        return Distribution::End;
    case css::Align::Center:
        return Distribution::Center;
    case css::Align::SpaceBetween:
        return Distribution::Between;
    case css::Align::SpaceAround:
        return Distribution::Around;
    case css::Align::SpaceEvenly:
        return Distribution::Evenly;
    case css::Align::Auto:
    case css::Align::Stretch:
        stretch = true;
        break;
    case css::Align::FlexStart:
    case css::Align::Baseline:
        break;
    }
    return Distribution::Start;
}

// Where each track starts, with what is left over shared out as the content
// alignment says. `extent` is what the tracks and gaps take.
std::vector<float> positionTracks(const std::vector<Track>& tracks, float gap, std::optional<float> available,
                                  Distribution distribution, float& extent) {
    extent = usedSpace(tracks, gap);
    const float free = available ? *available - extent : 0.0f;
    const auto visible = static_cast<float>(
        std::count_if(tracks.begin(), tracks.end(), [](const Track& track) { return !track.collapsed; }));
    float offset = 0.0f;
    float between = 0.0f;
    switch (distribution) {
    case Distribution::End:
        offset = free;
        break;
    case Distribution::Center:
        offset = free / 2.0f;
        break;
    case Distribution::Between:
        if (free > 0.0f && visible > 1.0f) {
            between = free / (visible - 1.0f);
        }
        break;
    case Distribution::Around:
        if (free > 0.0f && visible > 0.0f) {
            between = free / visible;
            offset = between / 2.0f;
        } else {
            offset = free / 2.0f;
        }
        break;
    case Distribution::Evenly:
        if (free > 0.0f) {
            between = free / (visible + 1.0f);
            offset = between;
        } else {
            offset = free / 2.0f;
        }
        break;
    case Distribution::Start:
        break;
    }
    std::vector<float> starts(tracks.size(), 0.0f);
    float position = offset;
    bool first = true;
    for (size_t k = 0; k < tracks.size(); ++k) {
        if (!tracks[k].collapsed) {
            if (!first) {
                position += gap + between;
            }
            first = false;
        }
        starts[k] = position;
        position += tracks[k].base;
    }
    return starts;
}

} // namespace

GridOutput layoutGrid(const GridInput& input, GridItemSizer& sizer) {
    GridOutput out;
    const css::ComputedStyle& style = *input.style;
    const css::GridContainerStyle& grid = style.gridStyle();
    const css::LengthContext& context = input.context;
    const auto gapOf = [&context](const css::Length& length, std::optional<float> available) {
        if ((length.isPercent() || length.isMixed()) && !available) {
            return 0.0f;
        }
        return std::max(0.0f, css::resolveAgainst(length, available.value_or(0.0f), context));
    };
    const float columnGap = gapOf(style.columnGap, input.width);
    const float rowGap = gapOf(style.rowGap, input.height);

    // The explicit grid: the templates, and the areas, which name its lines.
    const ExplicitTracks explicitTracks[2] = {
        expandTracks(grid.columns, input.width, input.columnRoom, columnGap, context),
        expandTracks(grid.rows, input.height, input.rowRoom, rowGap, context)};
    Lines lines[2];
    for (const size_t axis : {kColumns, kRows}) {
        const uint32_t fromAreas = axis == kColumns ? grid.areas.columns : grid.areas.rows;
        lines[axis].explicitTracks =
            static_cast<int32_t>(std::max<size_t>(explicitTracks[axis].sizes.size(), fromAreas));
        lines[axis].names = explicitTracks[axis].names;
        lines[axis].names.resize(static_cast<size_t>(lines[axis].explicitTracks) + 1);
    }
    for (const css::GridArea& area : grid.areas.areas) {
        lines[kColumns].names[area.columnStart].push_back(area.name + "-start");
        lines[kColumns].names[area.columnEnd].push_back(area.name + "-end");
        lines[kRows].names[area.rowStart].push_back(area.name + "-start");
        lines[kRows].names[area.rowEnd].push_back(area.name + "-end");
    }

    const std::vector<Placed> placed = placeItems(input, lines, grid.columnFlow, grid.dense);
    const size_t count = placed.size();

    const auto makeTracks = [&](size_t axis, std::optional<float> available) {
        int32_t trackCount = lines[axis].explicitTracks;
        for (const Placed& item : placed) {
            trackCount = std::max(trackCount, item.end(axis));
        }
        const ExplicitTracks& given = explicitTracks[axis];
        const std::vector<css::GridTrackSize>& automatic = axis == kColumns ? grid.autoColumns : grid.autoRows;
        std::vector<Track> tracks(static_cast<size_t>(trackCount));
        for (size_t k = 0; k < tracks.size(); ++k) {
            css::GridTrackSize size; // auto
            if (k < given.sizes.size()) {
                size = given.sizes[k];
            } else if (!automatic.empty()) {
                size = automatic[(k - given.sizes.size()) % automatic.size()];
            }
            tracks[k] = makeTrack(size, available, context);
            tracks[k].collapsed = k >= given.fitBegin && k < given.fitEnd;
        }
        for (const Placed& item : placed) {
            for (int32_t k = item.start[axis]; k < item.end(axis); ++k) {
                tracks[static_cast<size_t>(k)].collapsed = false;
            }
        }
        return tracks;
    };
    const auto axisItems = [&](size_t axis) {
        std::vector<AxisItem> items(count);
        for (size_t i = 0; i < count; ++i) {
            items[i] = AxisItem{placed[i].start[axis], placed[i].span[axis]};
        }
        return items;
    };
    const auto sizes = [](const std::vector<Track>& tracks) {
        std::vector<float> result;
        result.reserve(tracks.size());
        for (const Track& track : tracks) {
            result.push_back(track.base);
        }
        return result;
    };

    // The columns, from the widths of the items.
    std::vector<Track> columns = makeTracks(kColumns, input.width);
    std::vector<std::optional<float>> widths[2] = {std::vector<std::optional<float>>(count),
                                                   std::vector<std::optional<float>>(count)};
    const auto widthOf = [&](size_t i, bool most) {
        std::optional<float>& known = widths[most ? 1 : 0][i];
        if (!known) {
            known = most ? sizer.maxContentWidth(i) : sizer.minContentWidth(i);
        }
        return *known;
    };
    bool stretchColumns = false;
    const Distribution justify = fromJustify(style.justifyContent, stretchColumns);
    sizeTracks(columns, axisItems(kColumns), input.width, columnGap, input.minContent, stretchColumns, widthOf);
    out.columns = sizes(columns);
    out.explicitColumns = static_cast<size_t>(lines[kColumns].explicitTracks);
    if (input.minContent) {
        out.width = usedSpace(columns, columnGap);
        return out;
    }
    const std::vector<float> columnStarts = positionTracks(columns, columnGap, input.width, justify, out.width);
    const auto extentOf = [](const std::vector<float>& starts, const std::vector<Track>& tracks, int32_t begin,
                             int32_t end) {
        const auto last = static_cast<size_t>(end - 1);
        return starts[last] + tracks[last].base - starts[static_cast<size_t>(begin)];
    };

    // The rows, from how high the items are in their columns.
    std::vector<Track> rows = makeTracks(kRows, input.height);
    std::vector<std::optional<float>> heights(count);
    const auto heightOf = [&](size_t i, bool) {
        if (!heights[i]) {
            heights[i] =
                sizer.heightAt(i, extentOf(columnStarts, columns, placed[i].start[kColumns], placed[i].end(kColumns)));
        }
        return *heights[i];
    };
    bool stretchRows = false;
    const Distribution align = fromAlign(style.alignContent, stretchRows);
    sizeTracks(rows, axisItems(kRows), input.height, rowGap, false, stretchRows, heightOf);
    const std::vector<float> rowStarts = positionTracks(rows, rowGap, input.height, align, out.height);
    out.rows = sizes(rows);
    out.explicitRows = static_cast<size_t>(lines[kRows].explicitTracks);
    out.columnNames = explicitTracks[kColumns].names;
    out.rowNames = explicitTracks[kRows].names;

    out.areas.resize(count);
    for (size_t i = 0; i < count; ++i) {
        const Placed& item = placed[i];
        out.areas[i] = Rect{columnStarts[static_cast<size_t>(item.start[kColumns])],
                            rowStarts[static_cast<size_t>(item.start[kRows])],
                            extentOf(columnStarts, columns, item.start[kColumns], item.end(kColumns)),
                            extentOf(rowStarts, rows, item.start[kRows], item.end(kRows))};
    }
    return out;
}

} // namespace xgu::layout
