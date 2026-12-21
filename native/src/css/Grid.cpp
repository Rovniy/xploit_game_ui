#include "css/Grid.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <sstream>
#include <utility>

namespace xgu::css {
namespace {

// Line names are a function named "[" whose arguments are the names.
bool isLineNames(const CssValue& value) {
    return value.type == ValueType::Function && value.keyword.view() == "[";
}

// A name an author made up, as it was written: names are case-sensitive. The
// parser still has the identifier, the cascade the raw text it was turned into.
std::string customIdent(const CssValue& value) {
    if (value.type == ValueType::Raw) {
        return value.text;
    }
    if ((value.isKeyword() || value.isColor()) && !value.text.empty()) {
        return value.text;
    }
    return {};
}

CssValue keptName(const CssValue& value) {
    const std::string name = customIdent(value);
    return name.empty() ? value : CssValue::makeRaw(name);
}

// The line names in a track list, inside repeat() too, as raw text.
CssValue keepLineNames(const CssValue& value) {
    if (value.type != ValueType::Function) {
        return value;
    }
    CssValue result = value;
    for (CssValue& item : result.items) {
        item = isLineNames(value) ? keptName(item) : keepLineNames(item);
    }
    return result;
}

bool isLengthLike(const CssValue& value) {
    if (value.isCalc() || isMinMax(value)) {
        return true;
    }
    if (!value.isLength()) {
        return false;
    }
    switch (value.length.unit) {
    case LengthUnit::Px:
    case LengthUnit::Percent:
    case LengthUnit::Em:
    case LengthUnit::Rem:
    case LengthUnit::Vw:
    case LengthUnit::Vh:
    case LengthUnit::Vmin:
    case LengthUnit::Vmax:
    case LengthUnit::Mixed:
        return value.length.value >= 0.0f || value.length.unit == LengthUnit::Mixed;
    case LengthUnit::Number:
        return value.length.value == 0.0f;
    default:
        return false;
    }
}

Length lengthOf(const CssValue& value) {
    if (value.isLength()) {
        return value.length.unit == LengthUnit::Number ? Length::zero() : value.length;
    }
    return Length::zero(); // a calc() the cascade has not resolved yet
}

// One end of a track size. `flexAllowed` for the max of minmax() and a size of
// its own; a min may not be flexible.
bool parseBreadth(const CssValue& value, bool flexAllowed, GridBreadth& out) {
    if (value.isKeyword("auto")) {
        out = GridBreadth{GridSizeKind::Auto};
        return true;
    }
    if (value.isKeyword("min-content")) {
        out = GridBreadth{GridSizeKind::MinContent};
        return true;
    }
    if (value.isKeyword("max-content")) {
        out = GridBreadth{GridSizeKind::MaxContent};
        return true;
    }
    if (value.isLength() && value.length.unit == LengthUnit::Fr) {
        if (!flexAllowed || value.length.value < 0.0f) {
            return false;
        }
        out = GridBreadth{GridSizeKind::Flex, Length::zero(), value.length.value};
        return true;
    }
    if (isLengthLike(value)) {
        out = GridBreadth{GridSizeKind::Length, lengthOf(value)};
        return true;
    }
    return false;
}

bool parseTrackSize(const CssValue& value, GridTrackSize& out) {
    if (value.type == ValueType::Function && value.keyword.view() == "minmax") {
        if (value.items.size() != 2 || !parseBreadth(value.items[0], false, out.min) ||
            !parseBreadth(value.items[1], true, out.max)) {
            return false;
        }
        return true;
    }
    if (value.type == ValueType::Function && value.keyword.view() == "fit-content") {
        if (value.items.size() != 1 || !isLengthLike(value.items[0])) {
            return false;
        }
        out.min = GridBreadth{GridSizeKind::Auto};
        out.max = GridBreadth{GridSizeKind::FitContent, lengthOf(value.items[0])};
        return true;
    }
    GridBreadth breadth;
    if (!parseBreadth(value, true, breadth)) {
        return false;
    }
    out.min = breadth.kind == GridSizeKind::Flex ? GridBreadth{GridSizeKind::Auto} : breadth;
    out.max = breadth;
    return true;
}

// A size repeat(auto-fill) can count with: one end is a length.
bool isFixed(const GridTrackSize& size) {
    return size.min.kind == GridSizeKind::Length || size.max.kind == GridSizeKind::Length;
}

bool addNames(const CssValue& names, std::vector<std::string>& out) {
    for (const CssValue& name : names.items) {
        const std::string text = customIdent(name);
        if (text.empty() || name.isKeyword("span") || name.isKeyword("auto")) {
            return false;
        }
        out.push_back(text);
    }
    return true;
}

// [names]? size [names]? size ... [names]? into tracks and the names between.
bool parseTracks(const std::vector<CssValue>& components, size_t begin, size_t end, std::vector<GridTrackSize>& tracks,
                 std::vector<std::vector<std::string>>& names) {
    for (size_t i = begin; i < end; ++i) {
        const CssValue& component = components[i];
        if (isLineNames(component)) {
            if (!addNames(component, names.back())) {
                return false;
            }
            continue;
        }
        GridTrackSize size;
        if (!parseTrackSize(component, size)) {
            return false;
        }
        tracks.push_back(size);
        names.emplace_back();
    }
    return true;
}

std::string breadthText(const GridBreadth& breadth, const LengthText& length) {
    switch (breadth.kind) {
    case GridSizeKind::Length:
        return length(breadth.length);
    case GridSizeKind::Flex: {
        std::ostringstream out;
        out << breadth.flex << "fr";
        return out.str();
    }
    case GridSizeKind::Auto:
        return "auto";
    case GridSizeKind::MinContent:
        return "min-content";
    case GridSizeKind::MaxContent:
        return "max-content";
    case GridSizeKind::FitContent:
        return "fit-content(" + length(breadth.length) + ")";
    }
    return "auto";
}

std::string sizeText(const GridTrackSize& size, const LengthText& length) {
    if (size.max.kind == GridSizeKind::FitContent ||
        (size.max.kind == GridSizeKind::Flex && size.min.kind == GridSizeKind::Auto) || size.min == size.max) {
        return breadthText(size.max, length);
    }
    return "minmax(" + breadthText(size.min, length) + ", " + breadthText(size.max, length) + ")";
}

void appendNames(std::string& out, const std::vector<std::string>& names) {
    if (names.empty()) {
        return;
    }
    if (!out.empty()) {
        out += ' ';
    }
    out += '[';
    for (size_t i = 0; i < names.size(); ++i) {
        out += (i ? " " : "") + names[i];
    }
    out += ']';
}

void appendWord(std::string& out, const std::string& word) {
    if (!out.empty()) {
        out += ' ';
    }
    out += word;
}

bool isNameToken(const CssValue& value) {
    if (value.isKeyword("auto") || value.isKeyword("span")) {
        return false;
    }
    return !customIdent(value).empty();
}

} // namespace

const GridArea* GridTemplateAreas::find(const std::string& name) const {
    for (const GridArea& area : areas) {
        if (area.name == name) {
            return &area;
        }
    }
    return nullptr;
}

bool parseGridTrackList(const std::vector<CssValue>& components, GridTrackList& out) {
    out = GridTrackList{};
    if (components.size() == 1 && components.front().isKeyword("none")) {
        return true;
    }
    if (components.empty()) {
        return false;
    }
    out.lineNames.assign(1, {});
    for (const CssValue& component : components) {
        if (component.type == ValueType::Function && component.keyword.view() == "repeat") {
            const std::vector<CssValue>& arguments = component.items;
            if (arguments.size() < 2) {
                return false;
            }
            const CssValue& count = arguments.front();
            if (count.isKeyword("auto-fill") || count.isKeyword("auto-fit")) {
                if (out.autoRepeat != GridAutoRepeat::None) {
                    return false; // only one of them
                }
                out.autoRepeat = count.isKeyword("auto-fill") ? GridAutoRepeat::Fill : GridAutoRepeat::Fit;
                out.autoIndex = out.tracks.size();
                out.namesBeforeRepeat = std::exchange(out.lineNames.back(), {});
                out.autoLineNames.assign(1, {});
                if (!parseTracks(arguments, 1, arguments.size(), out.autoTracks, out.autoLineNames) ||
                    out.autoTracks.empty() || !std::all_of(out.autoTracks.begin(), out.autoTracks.end(), isFixed)) {
                    return false;
                }
                continue;
            }
            if (!count.isLength() || count.length.unit != LengthUnit::Number || count.length.value < 1.0f ||
                count.length.value != std::floor(count.length.value)) {
                return false;
            }
            std::vector<GridTrackSize> tracks;
            std::vector<std::vector<std::string>> names(1);
            if (!parseTracks(arguments, 1, arguments.size(), tracks, names) || tracks.empty()) {
                return false;
            }
            const int times = static_cast<int>(std::min(count.length.value, 1000.0f));
            for (int time = 0; time < times; ++time) {
                // The names at the end of one repetition and the start of the next
                // name the same line.
                for (const std::string& name : names.front()) {
                    out.lineNames.back().push_back(name);
                }
                for (size_t i = 0; i < tracks.size(); ++i) {
                    out.tracks.push_back(tracks[i]);
                    out.lineNames.push_back(names[i + 1]);
                }
            }
            continue;
        }
        if (isLineNames(component)) {
            if (!addNames(component, out.lineNames.back())) {
                return false;
            }
            continue;
        }
        GridTrackSize size;
        if (!parseTrackSize(component, size)) {
            return false;
        }
        out.tracks.push_back(size);
        out.lineNames.emplace_back();
    }
    if (out.tracks.empty() && out.autoRepeat == GridAutoRepeat::None) {
        return false;
    }
    if (out.namesBeforeRepeat.empty() &&
        std::all_of(out.lineNames.begin(), out.lineNames.end(), [](const auto& names) { return names.empty(); })) {
        out.lineNames.clear(); // nothing to keep
    }
    return true;
}

bool parseGridTrackSizes(const std::vector<CssValue>& components, std::vector<GridTrackSize>& out) {
    out.clear();
    for (const CssValue& component : components) {
        GridTrackSize size;
        if (!parseTrackSize(component, size)) {
            return false;
        }
        out.push_back(size);
    }
    return !out.empty();
}

bool parseGridAreas(const std::vector<CssValue>& components, GridTemplateAreas& out) {
    out = GridTemplateAreas{};
    if (components.size() == 1 && components.front().isKeyword("none")) {
        return true;
    }
    std::vector<std::vector<std::string>> cells;
    for (const CssValue& component : components) {
        if (component.type != ValueType::String) {
            return false;
        }
        std::vector<std::string> row;
        std::string cell;
        const auto close = [&] {
            if (!cell.empty()) {
                // A run of dots is one empty cell.
                row.push_back(cell.find_first_not_of('.') == std::string::npos ? std::string(".") : cell);
                cell.clear();
            }
        };
        for (const char c : component.text) {
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
                close();
            } else if (c == '.' && !cell.empty() && cell.back() != '.') {
                close();
                cell = ".";
            } else if (c != '.' && !cell.empty() && cell.back() == '.') {
                close();
                cell = std::string(1, c);
            } else {
                cell += c;
            }
        }
        close();
        if (row.empty() || (!cells.empty() && row.size() != cells.front().size())) {
            return false; // every row has as many cells as the first
        }
        cells.push_back(std::move(row));
        out.rowTexts.push_back(component.text);
    }
    if (cells.empty()) {
        return false;
    }
    out.rows = static_cast<uint32_t>(cells.size());
    out.columns = static_cast<uint32_t>(cells.front().size());
    std::map<std::string, GridArea> found;
    for (uint32_t row = 0; row < out.rows; ++row) {
        for (uint32_t column = 0; column < out.columns; ++column) {
            const std::string& name = cells[row][column];
            if (name == ".") {
                continue;
            }
            auto [entry, added] = found.try_emplace(name, GridArea{name, row, row + 1, column, column + 1});
            if (!added) {
                GridArea& area = entry->second;
                area.rowStart = std::min(area.rowStart, row);
                area.rowEnd = std::max(area.rowEnd, row + 1);
                area.columnStart = std::min(area.columnStart, column);
                area.columnEnd = std::max(area.columnEnd, column + 1);
            }
        }
    }
    // Each name has to fill a rectangle, and nothing else may be in it.
    for (const auto& [name, area] : found) {
        for (uint32_t row = area.rowStart; row < area.rowEnd; ++row) {
            for (uint32_t column = area.columnStart; column < area.columnEnd; ++column) {
                if (cells[row][column] != name) {
                    return false;
                }
            }
        }
        out.areas.push_back(area);
    }
    return true;
}

bool parseGridLine(const std::vector<CssValue>& components, GridLine& out) {
    out = GridLine{};
    if (components.size() == 1 && components.front().isKeyword("auto")) {
        return true;
    }
    bool span = false;
    bool hasNumber = false;
    int32_t number = 0;
    std::string name;
    for (const CssValue& component : components) {
        if (component.isKeyword("span") && !span) {
            span = true;
        } else if (component.isLength() && component.length.unit == LengthUnit::Number && !hasNumber &&
                   component.length.value == std::floor(component.length.value) && component.length.value != 0.0f) {
            hasNumber = true;
            number = static_cast<int32_t>(std::clamp(component.length.value, -10000.0f, 10000.0f));
        } else if (isNameToken(component) && name.empty()) {
            name = customIdent(component);
        } else {
            return false;
        }
    }
    if (span) {
        // span with a name counts lines of that name; that is not supported.
        if (!name.empty() || (hasNumber && number < 1)) {
            return false;
        }
        out.kind = GridLine::Kind::Span;
        out.number = hasNumber ? number : 1;
        return true;
    }
    if (hasNumber && !name.empty()) {
        return false; // the n-th line of a name is not supported
    }
    if (!hasNumber && name.empty()) {
        return false;
    }
    out.kind = GridLine::Kind::Line;
    out.number = number;
    out.name = name;
    return true;
}

CssValue gridTrackListValue(const std::vector<CssValue>& components) {
    std::vector<CssValue> items;
    for (const CssValue& component : components) {
        items.push_back(keepLineNames(component));
    }
    return CssValue::makeList(std::move(items));
}

CssValue gridLineValue(const std::vector<CssValue>& components) {
    std::vector<CssValue> items;
    for (const CssValue& component : components) {
        items.push_back(isNameToken(component) ? keptName(component) : component);
    }
    return CssValue::makeList(std::move(items));
}

bool isGridLineName(const std::vector<CssValue>& components) {
    GridLine line;
    return parseGridLine(components, line) && line.kind == GridLine::Kind::Line && !line.name.empty();
}

std::string gridTrackListText(const GridTrackList& list, const LengthText& length) {
    if (list.isNone()) {
        return "none";
    }
    std::string out;
    for (size_t i = 0; i <= list.tracks.size(); ++i) {
        if (list.autoRepeat != GridAutoRepeat::None && list.autoIndex == i) {
            appendNames(out, list.namesBeforeRepeat);
            std::string inner;
            for (size_t j = 0; j < list.autoTracks.size(); ++j) {
                appendNames(inner, list.autoLineNames[j]);
                appendWord(inner, sizeText(list.autoTracks[j], length));
            }
            appendNames(inner, list.autoLineNames.back());
            appendWord(out, std::string("repeat(") +
                                (list.autoRepeat == GridAutoRepeat::Fill ? "auto-fill" : "auto-fit") + ", " + inner +
                                ")");
        }
        if (i < list.lineNames.size()) {
            appendNames(out, list.lineNames[i]);
        }
        if (i < list.tracks.size()) {
            appendWord(out, sizeText(list.tracks[i], length));
        }
    }
    return out;
}

std::string gridTrackSizesText(const std::vector<GridTrackSize>& sizes, const LengthText& length) {
    std::string out;
    for (const GridTrackSize& size : sizes) {
        appendWord(out, sizeText(size, length));
    }
    return out.empty() ? "auto" : out;
}

std::string gridAreasText(const GridTemplateAreas& areas) {
    if (areas.isNone()) {
        return "none";
    }
    std::string out;
    for (const std::string& row : areas.rowTexts) {
        appendWord(out, "\"" + row + "\"");
    }
    return out;
}

std::string gridLineText(const GridLine& line) {
    switch (line.kind) {
    case GridLine::Kind::Auto:
        return "auto";
    case GridLine::Kind::Span:
        return "span " + std::to_string(line.number);
    case GridLine::Kind::Line:
        return line.name.empty() ? std::to_string(line.number) : line.name;
    }
    return "auto";
}

} // namespace xgu::css
