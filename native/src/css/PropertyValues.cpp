#include "css/PropertyValues.h"

#include "css/Grid.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace xgu::css {

bool isKeywordIn(const CssValue& value, std::initializer_list<std::string_view> allowed) {
    return value.isKeyword() && std::find(allowed.begin(), allowed.end(), value.keyword.view()) != allowed.end();
}

// A length in any unit, a percentage, 0, or a calc() of lengths.
bool acceptsLength(const CssValue& value, bool allowAuto, bool allowNegative) {
    if (value.isKeyword()) {
        return allowAuto && value.isKeyword("auto");
    }
    if (value.isCalc() || isMinMax(value)) {
        return true; // a negative result is clamped when it is known
    }
    if (!value.isLength() || value.length.unit == LengthUnit::Seconds || value.length.unit == LengthUnit::Fr) {
        return false;
    }
    if (value.length.unit == LengthUnit::Number && value.length.value != 0.0f) {
        return false; // only 0 may be unitless
    }
    return allowNegative || value.length.value >= 0.0f;
}

bool isGradientColor(const CssValue& value) { return value.isColor() || value.isKeyword("currentcolor"); }

namespace {

bool isNumber(const CssValue& value) { return value.isLength() && value.length.unit == LengthUnit::Number; }

bool isTime(const CssValue& value) { return value.isLength() && value.length.unit == LengthUnit::Seconds; }

// An identifier, as opposed to a delimiter such as '/', which is a keyword too.
// A name may happen to be a colour: an animation called "gold" is fine.
bool isName(const CssValue& value) {
    return (value.isKeyword() || value.isColor()) && !value.text.empty();
}

// A name in the case it was written in.
CssValue makeName(const CssValue& value) {
    return CssValue::makeKeyword(Atom(value.text));
}

// text-shadow and box-shadow: `none`, or comma separated layers of lengths with
// an optional colour before or after them. Each layer becomes a list of exactly
// `lengthCount` lengths, followed by the colour when one was given (no colour
// means currentColor) and, for box-shadow, by `inset`.
bool normalizeShadow(const std::vector<Group>& groups, size_t lengthCount, bool allowInset, CssValue& out) {
    if (groups.size() == 1 && groups.front().size() == 1 && groups.front().front().isKeyword("none")) {
        out = groups.front().front();
        return true;
    }
    std::vector<CssValue> layers;
    for (const Group& group : groups) {
        std::vector<CssValue> layer;
        std::optional<CssValue> color;
        bool sawColor = false;
        bool sawInset = false;
        bool lengthsDone = false;
        for (const CssValue& component : group) {
            if (acceptsLength(component, false, true)) {
                if (lengthsDone || layer.size() == lengthCount ||
                    (component.isLength() && component.length.isPercent())) {
                    return false; // the lengths have to be one uninterrupted run
                }
                layer.push_back(component);
                continue;
            }
            lengthsDone = !layer.empty();
            if (allowInset && !sawInset && component.isKeyword("inset")) {
                sawInset = true;
                continue;
            }
            const bool isColor = component.isColor() || component.isKeyword("currentcolor");
            if (!isColor || sawColor) {
                return false;
            }
            sawColor = true;
            if (!component.isKeyword()) {
                color = component;
            }
        }
        if (layer.size() < 2 || (layer.size() > 2 && layer[2].isLength() && layer[2].length.value < 0.0f)) {
            return false; // both offsets are required, and a blur cannot be negative
        }
        while (layer.size() < lengthCount) {
            layer.push_back(CssValue::makeLength(Length::zero()));
        }
        if (color) {
            layer.push_back(*color);
        }
        if (sawInset) {
            layer.push_back(CssValue::makeKeyword(Atom("inset")));
        }
        layers.push_back(CssValue::makeList(std::move(layer)));
    }
    out = CssValue::makeList(std::move(layers));
    return true;
}

bool isTimingFunction(const CssValue& value) {
    if (value.type == ValueType::Function && value.keyword.view() == "cubic-bezier") {
        // The x of both control points is a share of the time, so it has to stay
        // within it; y may overshoot.
        return value.items.size() == 4 && std::all_of(value.items.begin(), value.items.end(), isNumber) &&
               value.items[0].length.value >= 0.0f && value.items[0].length.value <= 1.0f &&
               value.items[2].length.value >= 0.0f && value.items[2].length.value <= 1.0f;
    }
    return isKeywordIn(value, {"linear", "ease", "ease-in", "ease-out", "ease-in-out"});
}

bool isDuration(const CssValue& value) { return isTime(value) && value.length.value >= 0.0f; }

bool isDirection(const CssValue& value) {
    return isKeywordIn(value, {"normal", "reverse", "alternate", "alternate-reverse"});
}

bool isFillMode(const CssValue& value) { return isKeywordIn(value, {"none", "forwards", "backwards", "both"}); }

bool isIterationCount(const CssValue& value) {
    return value.isKeyword("infinite") || (isNumber(value) && value.length.value >= 0.0f);
}

// transition: [<property>] <duration> [<timing>] [<delay>], ...
bool normalizeTransition(const std::vector<Group>& groups, CssValue& out) {
    if (groups.size() == 1 && groups.front().size() == 1 && groups.front().front().isKeyword("none")) {
        out = groups.front().front();
        return true;
    }
    std::vector<CssValue> layers;
    for (const Group& group : groups) {
        int times = 0;
        bool sawTiming = false;
        bool sawProperty = false;
        for (const CssValue& component : group) {
            if (times == 0 ? isDuration(component) : (times == 1 && isTime(component))) {
                ++times;
            } else if (!sawTiming && isTimingFunction(component)) {
                sawTiming = true;
            } else if (!sawProperty && isName(component)) {
                sawProperty = true;
            } else {
                return false;
            }
        }
        layers.push_back(CssValue::makeList(group));
    }
    out = CssValue::makeList(std::move(layers));
    return true;
}

// animation: the components in any order. Only a name is left to say after the
// keywords have been taken, so a name that is also a keyword has to come last.
bool normalizeAnimation(const Group& group, CssValue& out) {
    if (group.size() == 1 && group.front().isKeyword("none")) {
        out = group.front();
        return true;
    }
    std::vector<CssValue> components;
    int times = 0;
    bool sawTiming = false, sawCount = false, sawDirection = false, sawFill = false, sawName = false;
    for (const CssValue& component : group) {
        CssValue normalized = component;
        if (times == 0 ? isDuration(component) : (times == 1 && isTime(component))) {
            ++times;
        } else if (!sawTiming && isTimingFunction(component)) {
            sawTiming = true;
        } else if (!sawCount && isIterationCount(component)) {
            sawCount = true;
        } else if (!sawDirection && isDirection(component)) {
            sawDirection = true;
        } else if (!sawFill && isFillMode(component)) {
            sawFill = true;
        } else if (!sawName && component.type == ValueType::String) {
            normalized = CssValue::makeKeyword(Atom(component.text));
            sawName = true;
        } else if (!sawName && isName(component) && !isKeywordIn(component, {"running", "paused"})) {
            normalized = makeName(component);
            sawName = true;
        } else if (!component.isKeyword("running")) {
            return false;
        }
        components.push_back(std::move(normalized));
    }
    out = CssValue::makeList(std::move(components));
    return true;
}

// The longhands of transition and animation: one component per comma.
bool normalizeTimingList(PropertyId property, const std::vector<Group>& groups, CssValue& out) {
    std::vector<CssValue> layers;
    for (const Group& group : groups) {
        if (group.size() != 1) {
            return false;
        }
        CssValue item = group.front();
        bool valid = false;
        switch (property) {
        case PropertyId::TransitionProperty:
            valid = isName(item);
            break;
        case PropertyId::AnimationName:
            valid = isName(item) || item.type == ValueType::String;
            if (valid && !item.isKeyword("none")) {
                item = CssValue::makeKeyword(Atom(item.text));
            }
            break;
        case PropertyId::TransitionDuration:
        case PropertyId::AnimationDuration:
            valid = isDuration(item);
            break;
        case PropertyId::TransitionDelay:
        case PropertyId::AnimationDelay:
            valid = isTime(item);
            break;
        case PropertyId::TransitionTimingFunction:
        case PropertyId::AnimationTimingFunction:
            valid = isTimingFunction(item);
            break;
        case PropertyId::AnimationIterationCount:
            valid = isIterationCount(item);
            break;
        case PropertyId::AnimationDirection:
            valid = isDirection(item);
            break;
        case PropertyId::AnimationFillMode:
            valid = isFillMode(item);
            break;
        default:
            break;
        }
        if (!valid) {
            return false;
        }
        layers.push_back(CssValue::makeList({std::move(item)}));
    }
    out = CssValue::makeList(std::move(layers));
    return true;
}

// background-position and transform-origin: always two lengths, x then y. The
// keywords say which axis they belong to, so "top left" is "left top".
bool normalizePosition(const Group& components, CssValue& out) {
    if (components.empty() || components.size() > 2) {
        return false;
    }
    const auto isHorizontal = [](const CssValue& value) { return isKeywordIn(value, {"left", "right"}); };
    const auto isVertical = [](const CssValue& value) { return isKeywordIn(value, {"top", "bottom"}); };
    CssValue x = components.front();
    CssValue y = components.size() > 1 ? components[1] : CssValue::makeKeyword(Atom("center"));
    if (isVertical(x) || isHorizontal(y)) {
        if (!x.isKeyword() || !y.isKeyword()) {
            return false; // "top 10px": only keywords may be swapped
        }
        std::swap(x, y);
    }
    if (isVertical(x) || isHorizontal(y)) {
        return false; // "top bottom"
    }
    for (CssValue* axis : {&x, &y}) {
        if (axis->isKeyword("center")) {
            *axis = CssValue::makeLength(Length::percent(50.0f));
        } else if (isKeywordIn(*axis, {"left", "top"})) {
            *axis = CssValue::makeLength(Length::percent(0.0f));
        } else if (isKeywordIn(*axis, {"right", "bottom"})) {
            *axis = CssValue::makeLength(Length::percent(100.0f));
        } else if (!acceptsLength(*axis, false, true)) {
            return false;
        }
    }
    out = CssValue::makeList({std::move(x), std::move(y)});
    return true;
}

// "at <position>" in the head of a radial or conic gradient becomes two lengths.
// False when there is something else after the `at`.
bool normalizeGradientCenter(std::vector<CssValue>& items) {
    const auto at = std::find_if(items.begin(), items.end(), [](const CssValue& item) { return item.isKeyword("at"); });
    if (at == items.end()) {
        return true;
    }
    const auto end = std::find_if(at, items.end(), isGradientColor);
    CssValue center;
    if (!normalizePosition(Group(at + 1, end), center)) {
        return false;
    }
    const auto rest = items.erase(at + 1, end);
    items.insert(rest, center.items.begin(), center.items.end());
    return true;
}

// conic-gradient([from <angle>] [at <position>], <color> [<position> [<position>]], ...)
bool normalizeConicGradient(CssValue function, CssValue& out) {
    std::vector<CssValue>& items = function.items;
    if (!normalizeGradientCenter(items)) {
        return false;
    }
    size_t i = 0;
    if (items.size() > 1 && items[0].isKeyword("from")) {
        if (!isNumber(items[1])) {
            return false;
        }
        i = 2;
    }
    if (i < items.size() && items[i].isKeyword("at")) {
        i += 3;
    }
    size_t stops = 0;
    size_t positions = 0;
    for (; i < items.size(); ++i) {
        if (isGradientColor(items[i])) {
            ++stops;
            positions = 0;
        } else if (stops == 0 || ++positions > 2 ||
                   !(isNumber(items[i]) || (items[i].isLength() && items[i].length.isPercent()))) {
            return false;
        }
    }
    if (stops < 2) {
        return false;
    }
    out = std::move(function);
    return true;
}

// background-image and mask-image.
bool normalizeImage(const CssValue& value, CssValue& out) {
    if (value.isKeyword("none") || value.type == ValueType::Url) {
        out = value;
        return true;
    }
    if (value.type != ValueType::Function) {
        return false;
    }
    const std::string_view name = value.keyword.view();
    if (name == "conic-gradient") {
        return normalizeConicGradient(value, out);
    }
    if (name != "linear-gradient" && name != "radial-gradient") {
        return false;
    }
    out = value;
    if (name == "radial-gradient" && !normalizeGradientCenter(out.items)) {
        out = value; // an unusual position is ignored, like the size keywords
    }
    return true;
}

// filter and backdrop-filter: functions that apply one after the other.
bool normalizeFilter(const Group& components, CssValue& out) {
    std::vector<CssValue> functions;
    for (const CssValue& component : components) {
        if (component.type != ValueType::Function) {
            return false;
        }
        CssValue function = component;
        const std::string_view name = function.keyword.view();
        if (name == "drop-shadow") {
            CssValue shadow;
            if (!normalizeShadow({function.items}, 3, false, shadow) || shadow.isKeyword()) {
                return false;
            }
            function.items = shadow.items.front().items;
        } else if (function.items.size() > 1) {
            return false;
        } else if (!function.items.empty()) {
            const CssValue& argument = function.items.front();
            const bool percent = argument.isLength() && argument.length.isPercent();
            if (name == "blur") {
                if (percent || !acceptsLength(argument, false, false)) {
                    return false;
                }
            } else if (!isNumber(argument) && (!percent || name == "hue-rotate")) {
                return false;
            } else if (name != "hue-rotate" && argument.length.value < 0.0f) {
                return false;
            }
        }
        static constexpr std::string_view kNames[] = {"blur",   "brightness", "contrast", "drop-shadow", "grayscale",
                                                      "invert", "hue-rotate", "opacity",  "saturate",    "sepia"};
        if (std::find(std::begin(kNames), std::end(kNames), name) == std::end(kNames)) {
            return false;
        }
        functions.push_back(std::move(function));
    }
    out = CssValue::makeList(std::move(functions));
    return true;
}

// clip-path: one basic shape, which is measured by the border box.
bool normalizeClipPath(const Group& components, CssValue& out) {
    if (components.size() > 2 || (components.size() == 2 && !components[1].isKeyword("border-box")) ||
        components.front().type != ValueType::Function) {
        return false;
    }
    CssValue shape = components.front();
    const std::string_view name = shape.keyword.view();
    std::vector<CssValue>& items = shape.items;
    const auto areLengths = [](auto first, auto last, bool allowNegative) {
        return std::all_of(first, last, [allowNegative](const CssValue& item) {
            return acceptsLength(item, false, allowNegative);
        });
    };
    const auto find = [&items](std::string_view word) {
        return std::find_if(items.begin(), items.end(), [word](const CssValue& item) { return item.isKeyword(word); });
    };
    if (name == "polygon") {
        const auto points = items.begin() + (!items.empty() && isKeywordIn(items.front(), {"nonzero", "evenodd"}));
        const auto count = items.end() - points;
        if (count == 0 || count % 2 != 0 || !areLengths(points, items.end(), true)) {
            return false;
        }
    } else if (name == "inset") {
        const auto upToFour = [](auto first, auto last) { return last - first >= 1 && last - first <= 4; };
        const auto round = find("round");
        if (!upToFour(items.begin(), round) || !areLengths(items.begin(), round, true)) {
            return false;
        }
        if (round != items.end()) {
            const auto slash = find("/");
            if (!upToFour(round + 1, slash) || !areLengths(round + 1, slash, false) ||
                (slash != items.end() &&
                 (!upToFour(slash + 1, items.end()) || !areLengths(slash + 1, items.end(), false)))) {
                return false;
            }
        }
    } else if (name == "circle" || name == "ellipse") {
        const auto at = find("at");
        const auto radii = at - items.begin();
        if (radii != 0 && radii != (name == "circle" ? 1 : 2)) {
            return false;
        }
        if (!std::all_of(items.begin(), at, [](const CssValue& item) {
                return isKeywordIn(item, {"closest-side", "farthest-side"}) || acceptsLength(item, false, false);
            })) {
            return false;
        }
        if (at != items.end()) {
            CssValue center;
            if (!normalizePosition(Group(at + 1, items.end()), center)) {
                return false;
            }
            items.erase(at + 1, items.end());
            items.insert(items.end(), center.items.begin(), center.items.end());
        }
    } else {
        return false;
    }
    out = std::move(shape);
    return true;
}

// The 3D forms authors write out of habit become their 2D part; what has no 2D
// meaning is refused, because half of a transform is worse than none.
bool normalizeTransform(const Group& components, CssValue& out) {
    std::vector<CssValue> functions;
    for (const CssValue& component : components) {
        if (component.type != ValueType::Function || component.items.empty() ||
            !std::all_of(component.items.begin(), component.items.end(), [](const CssValue& argument) {
                return argument.isCalc() || isMinMax(argument) ||
                       (argument.isLength() && argument.length.unit != LengthUnit::Seconds &&
                        argument.length.unit != LengthUnit::Fr);
            })) {
            return false;
        }
        CssValue function = component;
        const std::string_view name = component.keyword.view();
        if (name == "translatez") {
            continue;
        }
        if (name == "translate3d" || name == "scale3d") {
            if (component.items.size() != 3) {
                return false;
            }
            function.keyword = Atom(name == "translate3d" ? "translate" : "scale");
            function.items.pop_back();
        } else if (name == "rotatez") {
            function.keyword = Atom("rotate");
        } else if (name == "matrix" ? component.items.size() != 6
                                    : name != "translate" && name != "translatex" && name != "translatey" &&
                                          name != "scale" && name != "scalex" && name != "scaley" &&
                                          name != "rotate" && name != "skew" && name != "skewx" && name != "skewy") {
            return false;
        }
        functions.push_back(std::move(function));
    }
    out = functions.empty() ? CssValue::makeKeyword(Atom("none")) : CssValue::makeList(std::move(functions));
    return true;
}

} // namespace

// Every family becomes a list of one name, so that the value reads back with
// commas. The words of an unquoted name ("Segoe UI") are joined.
bool normalizeFontFamily(const std::vector<Group>& groups, CssValue& out) {
    std::vector<CssValue> families;
    for (const Group& group : groups) {
        CssValue family;
        if (group.size() == 1 && group.front().type == ValueType::String) {
            family = group.front();
        } else {
            std::string name;
            for (const CssValue& word : group) {
                if (!isName(word)) {
                    return false;
                }
                name += (name.empty() ? "" : " ") + word.text;
            }
            family = group.size() == 1 ? CssValue::makeKeyword(Atom(name)) : CssValue::makeString(name);
            if (isKeywordIn(group.front(), {"serif", "sans-serif", "monospace", "cursive", "fantasy", "system-ui"})) {
                family = CssValue::makeKeyword(group.front().keyword);
            }
        }
        families.push_back(CssValue::makeList({std::move(family)}));
    }
    out = CssValue::makeList(std::move(families));
    return true;
}

// Normalises a single-value property; returns false when the value is invalid.
bool normalizeValue(PropertyId property, const Group& components, CssValue& out) {
    if (components.empty()) {
        return false;
    }
    const CssValue& first = components.front();
    const bool single = components.size() == 1;

    switch (property) {
    case PropertyId::Display:
        return single &&
               isKeywordIn(first, {"block", "inline", "inline-block", "flex", "inline-flex", "grid", "inline-grid",
                                   "none", "contents"}) &&
               (out = first, true);
    case PropertyId::GridTemplateColumns:
    case PropertyId::GridTemplateRows: {
        GridTrackList list;
        return parseGridTrackList(components, list) && (out = gridTrackListValue(components), true);
    }
    case PropertyId::GridTemplateAreas: {
        GridTemplateAreas areas;
        return parseGridAreas(components, areas) && (out = CssValue::makeList(components), true);
    }
    case PropertyId::GridAutoColumns:
    case PropertyId::GridAutoRows: {
        std::vector<GridTrackSize> sizes;
        return parseGridTrackSizes(components, sizes) && (out = CssValue::makeList(components), true);
    }
    case PropertyId::GridAutoFlow: {
        // row or column, and dense, in either order.
        bool direction = false;
        bool dense = false;
        for (const CssValue& component : components) {
            if (!direction && isKeywordIn(component, {"row", "column"})) {
                direction = true;
            } else if (!dense && component.isKeyword("dense")) {
                dense = true;
            } else {
                return false;
            }
        }
        out = CssValue::makeList(components);
        return true;
    }
    case PropertyId::GridColumnStart:
    case PropertyId::GridColumnEnd:
    case PropertyId::GridRowStart:
    case PropertyId::GridRowEnd: {
        GridLine line;
        return parseGridLine(components, line) && (out = gridLineValue(components), true);
    }
    case PropertyId::JustifyItems:
        return single &&
               isKeywordIn(first, {"normal", "legacy", "stretch", "start", "end", "center", "left", "right",
                                   "flex-start", "flex-end", "self-start", "self-end", "baseline"}) &&
               (out = first, true);
    case PropertyId::JustifySelf:
        return single &&
               isKeywordIn(first, {"auto", "normal", "stretch", "start", "end", "center", "left", "right", "flex-start",
                                   "flex-end", "self-start", "self-end", "baseline"}) &&
               (out = first, true);
    case PropertyId::Position:
        return single && isKeywordIn(first, {"static", "relative", "absolute", "fixed"}) && (out = first, true);
    case PropertyId::BoxSizing:
        return single && isKeywordIn(first, {"content-box", "border-box"}) && (out = first, true);
    case PropertyId::OverflowX:
    case PropertyId::OverflowY:
        return single && isKeywordIn(first, {"visible", "hidden", "scroll", "auto", "clip"}) && (out = first, true);
    case PropertyId::Visibility:
        return single && isKeywordIn(first, {"visible", "hidden", "collapse"}) && (out = first, true);
    case PropertyId::PointerEvents:
        return single && isKeywordIn(first, {"auto", "none"}) && (out = first, true);
    case PropertyId::Cursor:
        return single && first.isKeyword() && (out = first, true);
    case PropertyId::ScrollbarWidth:
        return single && isKeywordIn(first, {"auto", "thin", "none"}) && (out = first, true);
    case PropertyId::Content: {
        // normal, none, or strings and attr() one after the other.
        if (single && isKeywordIn(first, {"normal", "none"})) {
            out = first;
            return true;
        }
        for (const CssValue& component : components) {
            const bool isAttr = component.type == ValueType::Function && component.keyword.view() == "attr" &&
                                component.items.size() == 1 && component.items.front().isKeyword();
            if (component.type != ValueType::String && !isAttr) {
                return false;
            }
        }
        out = CssValue::makeList(components);
        return true;
    }
    case PropertyId::ScrollbarColor: {
        // auto, or the colour of the thumb and that of the track.
        if (single && first.isKeyword("auto")) {
            out = first;
            return true;
        }
        const auto isColor = [](const CssValue& value) { return value.isColor() || value.isKeyword("currentcolor"); };
        if (components.size() != 2 || !isColor(components[0]) || !isColor(components[1])) {
            return false;
        }
        out = CssValue::makeList({components[0], components[1]});
        return true;
    }

    case PropertyId::Top:
    case PropertyId::Right:
    case PropertyId::Bottom:
    case PropertyId::Left:
    case PropertyId::MarginTop:
    case PropertyId::MarginRight:
    case PropertyId::MarginBottom:
    case PropertyId::MarginLeft:
        return single && acceptsLength(first, true, true) && (out = first, true);
    case PropertyId::Width:
    case PropertyId::Height:
    case PropertyId::MinWidth:
    case PropertyId::MinHeight:
    case PropertyId::FlexBasis:
        return single && acceptsLength(first, true, false) && (out = first, true);
    case PropertyId::MaxWidth:
    case PropertyId::MaxHeight:
        if (single && isKeywordIn(first, {"none"})) {
            out = CssValue::makeLength(Length::none());
            return true;
        }
        return single && acceptsLength(first, false, false) && (out = first, true);
    case PropertyId::PaddingTop:
    case PropertyId::PaddingRight:
    case PropertyId::PaddingBottom:
    case PropertyId::PaddingLeft:
    case PropertyId::RowGap:
    case PropertyId::ColumnGap:
    case PropertyId::BorderTopLeftRadius:
    case PropertyId::BorderTopRightRadius:
    case PropertyId::BorderBottomRightRadius:
    case PropertyId::BorderBottomLeftRadius:
        return single && acceptsLength(first, false, false) && (out = first, true);

    case PropertyId::BorderTopWidth:
    case PropertyId::BorderRightWidth:
    case PropertyId::BorderBottomWidth:
    case PropertyId::BorderLeftWidth:
    case PropertyId::OutlineWidth:
        if (single && first.isKeyword()) {
            if (first.isKeyword("thin")) {
                out = CssValue::makeLength(Length::px(1.0f));
                return true;
            }
            if (first.isKeyword("medium")) {
                out = CssValue::makeLength(Length::px(3.0f));
                return true;
            }
            if (first.isKeyword("thick")) {
                out = CssValue::makeLength(Length::px(5.0f));
                return true;
            }
            return false;
        }
        return single && acceptsLength(first, false, false) && (out = first, true);
    case PropertyId::BorderTopStyle:
    case PropertyId::BorderRightStyle:
    case PropertyId::BorderBottomStyle:
    case PropertyId::BorderLeftStyle:
        return single && isKeywordIn(first, {"none", "hidden", "solid", "dashed", "dotted", "double"}) &&
               (out = first, true);
    case PropertyId::OutlineStyle:
        // auto is the focus ring of the platform; it is drawn solid.
        return single && isKeywordIn(first, {"none", "auto", "solid", "dashed", "dotted", "double"}) &&
               (out = first, true);
    case PropertyId::OutlineOffset:
        return single && acceptsLength(first, false, true) && !first.length.isPercent() && (out = first, true);

    case PropertyId::ZIndex:
        if (single && isKeywordIn(first, {"auto"})) {
            out = first;
            return true;
        }
        if (!single || !isNumber(first) ||
            (first.text.empty() && first.length.value != std::floor(first.length.value))) {
            return false;
        }
        out = CssValue::makeNumber(std::floor(first.length.value + 0.5f));
        return true;

    case PropertyId::FlexDirection:
        return single && isKeywordIn(first, {"row", "row-reverse", "column", "column-reverse"}) && (out = first, true);
    case PropertyId::FlexWrap:
        return single && isKeywordIn(first, {"nowrap", "wrap", "wrap-reverse"}) && (out = first, true);
    case PropertyId::JustifyContent:
        return single &&
               isKeywordIn(first, {"normal", "flex-start", "start", "left", "flex-end", "end", "right", "center",
                                   "stretch", "space-between", "space-around", "space-evenly"}) &&
               (out = first, true);
    case PropertyId::AlignItems:
    case PropertyId::AlignSelf:
        return single &&
               isKeywordIn(first, {"auto", "normal", "flex-start", "start", "self-start", "flex-end", "end", "self-end",
                                   "center", "stretch", "baseline"}) &&
               (out = first, true);
    case PropertyId::AlignContent:
        return single &&
               isKeywordIn(first, {"normal", "flex-start", "start", "flex-end", "end", "center", "stretch",
                                   "space-between", "space-around", "space-evenly"}) &&
               (out = first, true);
    case PropertyId::FlexGrow:
    case PropertyId::FlexShrink:
        return single && first.isLength() && first.length.unit == LengthUnit::Number && first.length.value >= 0.0f &&
               (out = first, true);

    case PropertyId::Color:
    case PropertyId::BackgroundColor:
    case PropertyId::BorderTopColor:
    case PropertyId::BorderRightColor:
    case PropertyId::BorderBottomColor:
    case PropertyId::BorderLeftColor:
    case PropertyId::OutlineColor:
    case PropertyId::TextDecorationColor:
        if (single && first.isKeyword("currentcolor")) {
            out = first;
            return true;
        }
        return single && first.isColor() && (out = first, true);

    case PropertyId::Opacity:
        if (single && first.isLength() && first.length.unit == LengthUnit::Percent) {
            out = CssValue::makeNumber(std::clamp(first.length.value / 100.0f, 0.0f, 1.0f));
            return true;
        }
        return single && first.isLength() && first.length.unit == LengthUnit::Number &&
               (out = CssValue::makeNumber(std::clamp(first.length.value, 0.0f, 1.0f)), true);

    case PropertyId::BackgroundImage:
        return single && normalizeImage(first, out);
    case PropertyId::MaskImage:
        // "#name" is a <mask> of SVG.
        return single && !(first.type == ValueType::Url && first.text.starts_with('#')) && normalizeImage(first, out);
    case PropertyId::BackgroundRepeat:
    case PropertyId::MaskRepeat:
        if (components.size() == 2 && first.isKeyword("repeat") && components[1].isKeyword("no-repeat")) {
            out = CssValue::makeKeyword(Atom("repeat-x"));
            return true;
        }
        if (components.size() == 2 && first.isKeyword("no-repeat") && components[1].isKeyword("repeat")) {
            out = CssValue::makeKeyword(Atom("repeat-y"));
            return true;
        }
        return single && isKeywordIn(first, {"repeat", "no-repeat", "repeat-x", "repeat-y", "space", "round"}) &&
               (out = first, true);
    case PropertyId::BackgroundSize:
    case PropertyId::MaskSize:
        if (single && isKeywordIn(first, {"auto", "cover", "contain"})) {
            out = first;
            return true;
        }
        if (components.size() > 2 ||
            !std::all_of(components.begin(), components.end(),
                         [](const CssValue& component) { return acceptsLength(component, true, false); })) {
            return false;
        }
        out = CssValue::makeList(components);
        return true;
    case PropertyId::BackgroundPosition:
    case PropertyId::MaskPosition:
        return normalizePosition(components, out);

    case PropertyId::Filter:
    case PropertyId::BackdropFilter:
    case PropertyId::ClipPath:
        if (single && first.isKeyword("none")) {
            out = first;
            return true;
        }
        return property == PropertyId::ClipPath ? normalizeClipPath(components, out) : normalizeFilter(components, out);
    case PropertyId::TransformOrigin:
        // A third value moves the origin along z, which a 2D transform has no use for.
        return components.size() == 3 && acceptsLength(components[2], false, true)
                   ? normalizePosition({components[0], components[1]}, out)
                   : normalizePosition(components, out);

    case PropertyId::Transform:
        if (single && isKeywordIn(first, {"none"})) {
            out = first;
            return true;
        }
        return normalizeTransform(components, out);

    case PropertyId::AspectRatio: {
        // auto | <width> [/ <height>]; "auto 16 / 9" is for replaced elements,
        // which keep their own ratio anyway.
        size_t i = first.isKeyword("auto") ? 1 : 0;
        if (i == components.size()) {
            out = first;
            return true;
        }
        if (!isNumber(components[i])) {
            return false;
        }
        float ratio = components[i].length.value;
        ++i;
        if (i + 2 == components.size() && components[i].isKeyword("/") && isNumber(components[i + 1])) {
            ratio /= components[i + 1].length.value;
            i += 2;
        }
        if (i != components.size() || !std::isfinite(ratio) || ratio <= 0.0f) {
            return false;
        }
        out = CssValue::makeNumber(ratio);
        return true;
    }
    case PropertyId::ObjectFit:
        return single && isKeywordIn(first, {"fill", "contain", "cover", "none", "scale-down"}) &&
               (out = first, true);
    case PropertyId::VerticalAlign:
        return single && isKeywordIn(first, {"baseline", "top", "middle", "bottom"}) && (out = first, true);

    case PropertyId::FontSize:
        if (single && first.isKeyword()) {
            // Absolute keywords, relative to the 16px default.
            static constexpr std::pair<std::string_view, float> kSizes[] = {
                {"xx-small", 9.0f}, {"x-small", 10.0f}, {"small", 13.0f},  {"medium", 16.0f},
                {"large", 18.0f},   {"x-large", 24.0f}, {"xx-large", 32.0f}};
            for (const auto& [name, size] : kSizes) {
                if (first.isKeyword(name)) {
                    out = CssValue::makeLength(Length::px(size));
                    return true;
                }
            }
            return false;
        }
        return single && acceptsLength(first, false, false) && (out = first, true);
    case PropertyId::FontWeight:
        if (single && first.isKeyword()) {
            if (first.isKeyword("normal")) {
                out = CssValue::makeNumber(400.0f);
                return true;
            }
            if (first.isKeyword("bold")) {
                out = CssValue::makeNumber(700.0f);
                return true;
            }
            if (first.isKeyword("lighter")) {
                out = CssValue::makeNumber(300.0f);
                return true;
            }
            if (first.isKeyword("bolder")) {
                out = CssValue::makeNumber(600.0f);
                return true;
            }
            return false;
        }
        return single && isNumber(first) && first.length.value >= 1.0f && first.length.value <= 1000.0f &&
               (out = first, true);
    case PropertyId::FontStyle:
        return single && isKeywordIn(first, {"normal", "italic", "oblique"}) && (out = first, true);
    case PropertyId::LineHeight:
        if (single && isKeywordIn(first, {"normal"})) {
            out = first;
            return true;
        }
        return single && (acceptsLength(first, false, false) || (isNumber(first) && first.length.value >= 0.0f)) &&
               (out = first, true);
    case PropertyId::LetterSpacing:
        if (single && isKeywordIn(first, {"normal"})) {
            out = CssValue::makeLength(Length::px(0.0f));
            return true;
        }
        return single && acceptsLength(first, false, true) && (out = first, true);
    case PropertyId::TextAlign:
        return single && isKeywordIn(first, {"left", "right", "center", "justify", "start", "end"}) &&
               (out = first, true);
    case PropertyId::TextDecorationLine:
        for (const CssValue& component : components) {
            if (!isKeywordIn(component, {"none", "underline", "overline", "line-through"})) {
                return false;
            }
        }
        out = CssValue::makeList(components);
        return true;
    case PropertyId::TextTransform:
        return single && isKeywordIn(first, {"none", "uppercase", "lowercase", "capitalize"}) && (out = first, true);
    case PropertyId::WhiteSpace:
        return single && isKeywordIn(first, {"normal", "nowrap", "pre", "pre-wrap", "pre-line"}) &&
               (out = first, true);
    case PropertyId::TextOverflow:
        return single && isKeywordIn(first, {"clip", "ellipsis"}) && (out = first, true);

    default:
        break; // the comma separated ones, see normalizeGroups
    }
    return false;
}

// Normalises a longhand from all of its comma separated groups. `note` gets a
// remark about a value that is accepted but not followed completely.
bool normalizeGroups(PropertyId property, const std::vector<Group>& groups, CssValue& out, std::string& note) {
    switch (property) {
    case PropertyId::TextShadow:
        return normalizeShadow(groups, 3, false, out);
    case PropertyId::BoxShadow:
        return normalizeShadow(groups, 4, true, out);
    case PropertyId::FontFamily:
        return normalizeFontFamily(groups, out);
    case PropertyId::Transition:
        return normalizeTransition(groups, out);
    case PropertyId::Animation:
        if (groups.size() > 1) {
            note = "only the first animation is used";
        }
        return normalizeAnimation(groups.front(), out);
    case PropertyId::TransitionProperty:
    case PropertyId::TransitionDuration:
    case PropertyId::TransitionTimingFunction:
    case PropertyId::TransitionDelay:
    case PropertyId::AnimationName:
    case PropertyId::AnimationDuration:
    case PropertyId::AnimationTimingFunction:
    case PropertyId::AnimationDelay:
    case PropertyId::AnimationIterationCount:
    case PropertyId::AnimationDirection:
    case PropertyId::AnimationFillMode:
        return normalizeTimingList(property, groups, out);
    case PropertyId::BackgroundImage:
    case PropertyId::BackgroundSize:
    case PropertyId::BackgroundPosition:
    case PropertyId::BackgroundRepeat: {
        if (groups.size() == 1) {
            return normalizeValue(property, groups.front(), out);
        }
        std::vector<CssValue> layers(groups.size());
        for (size_t i = 0; i < groups.size(); ++i) {
            if (!normalizeValue(property, groups[i], layers[i])) {
                return false;
            }
        }
        out = CssValue::makeLayers(std::move(layers));
        return true;
    }
    case PropertyId::MaskImage:
    case PropertyId::MaskSize:
    case PropertyId::MaskPosition:
    case PropertyId::MaskRepeat:
        if (groups.size() > 1) {
            note = "only the first mask layer is used";
        }
        return normalizeValue(property, groups.front(), out);
    case PropertyId::ClipPath: {
        const std::vector<CssValue>& items = groups.front().front().items;
        if (std::any_of(items.begin(), items.end(), [](const CssValue& item) { return item.isKeyword("/"); })) {
            note = "elliptical corners are not supported, the radii before the '/' are used";
        }
        return groups.size() == 1 && normalizeValue(property, groups.front(), out);
    }
    case PropertyId::Cursor:
        // The keyword at the end is the fallback for the url() images before it.
        return normalizeValue(property, groups.back(), out);
    default:
        return groups.size() == 1 && normalizeValue(property, groups.front(), out);
    }
}

} // namespace xgu::css
