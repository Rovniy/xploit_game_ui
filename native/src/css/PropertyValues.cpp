#include "css/PropertyValues.h"

#include "css/Grid.h"
#include "css/PropertyTable.h"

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

// One of the names, or a length that is not negative.
bool normalizeNamedLength(const Group& components, std::initializer_list<std::pair<std::string_view, float>> names,
                          CssValue& out) {
    if (components.size() != 1) {
        return false;
    }
    for (const auto& [name, px] : names) {
        if (components.front().isKeyword(name)) {
            out = CssValue::makeLength(Length::px(px));
            return true;
        }
    }
    return acceptsLength(components.front(), false, false) && (out = components.front(), true);
}

bool isNone(const Group& components) { return components.size() == 1 && components.front().isKeyword("none"); }

} // namespace

bool normalizeTextShadow(const std::vector<Group>& groups, CssValue& out, std::string&) {
    return normalizeShadow(groups, 3, false, out);
}
bool normalizeBoxShadow(const std::vector<Group>& groups, CssValue& out, std::string&) {
    return normalizeShadow(groups, 4, true, out);
}

// transition: [<property>] <duration> [<timing>] [<delay>], ...
bool normalizeTransition(const std::vector<Group>& groups, CssValue& out, std::string&) {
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
bool normalizeAnimation(const std::vector<Group>& groups, CssValue& out, std::string& note) {
    if (groups.size() > 1) {
        note = "only the first animation is used";
    }
    const Group& group = groups.front();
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

namespace {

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
    // The positions of the stops. What comes before the first colour is taken as it is.
    const auto stops = std::find_if(value.items.begin(), value.items.end(), isGradientColor);
    if (std::any_of(stops, value.items.end(), [](const CssValue& item) {
            return item.isLength() && !acceptsLength(item, false, true);
        })) {
        return false;
    }
    out = value;
    if (name == "radial-gradient" && !normalizeGradientCenter(out.items)) {
        out = value; // an unusual position is ignored, like the size keywords
    }
    return true;
}

} // namespace

bool normalizeBackgroundImage(const Group& components, CssValue& out) {
    return components.size() == 1 && normalizeImage(components.front(), out);
}
bool normalizeMaskImage(const Group& components, CssValue& out) {
    // "#name" is a <mask> of SVG.
    const CssValue& first = components.front();
    return !(first.type == ValueType::Url && first.text.starts_with('#')) && normalizeBackgroundImage(components, out);
}

// filter and backdrop-filter: functions that apply one after the other.
bool normalizeFilter(const Group& components, CssValue& out) {
    if (isNone(components)) {
        out = components.front();
        return true;
    }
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
    if (isNone(components)) {
        out = components.front();
        return true;
    }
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

bool normalizeClipPathList(const std::vector<Group>& groups, CssValue& out, std::string& note) {
    const std::vector<CssValue>& items = groups.front().front().items;
    if (std::any_of(items.begin(), items.end(), [](const CssValue& item) { return item.isKeyword("/"); })) {
        note = "elliptical corners are not supported, the radii before the '/' are used";
    }
    return groups.size() == 1 && normalizeClipPath(groups.front(), out);
}

// The 3D forms authors write out of habit become their 2D part; what has no 2D
// meaning is refused, because half of a transform is worse than none.
bool normalizeTransform(const Group& components, CssValue& out) {
    if (isNone(components)) {
        out = components.front();
        return true;
    }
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

bool normalizeTransformOrigin(const Group& components, CssValue& out) {
    // A third value moves the origin along z, which a 2D transform has no use for.
    return components.size() == 3 && acceptsLength(components[2], false, true)
               ? normalizePosition({components[0], components[1]}, out)
               : normalizePosition(components, out);
}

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

bool normalizeGridTracks(const Group& components, CssValue& out) {
    GridTrackList list;
    return parseGridTrackList(components, list) && (out = gridTrackListValue(components), true);
}

bool normalizeGridAreas(const Group& components, CssValue& out) {
    GridTemplateAreas areas;
    return parseGridAreas(components, areas) && (out = CssValue::makeList(components), true);
}

bool normalizeGridSizes(const Group& components, CssValue& out) {
    std::vector<GridTrackSize> sizes;
    return parseGridTrackSizes(components, sizes) && (out = CssValue::makeList(components), true);
}

// row or column, and dense, in either order.
bool normalizeGridFlow(const Group& components, CssValue& out) {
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

bool normalizeGridLine(const Group& components, CssValue& out) {
    GridLine line;
    return parseGridLine(components, line) && (out = gridLineValue(components), true);
}

bool normalizeKeyword(const Group& components, CssValue& out) {
    return components.size() == 1 && components.front().isKeyword() && (out = components.front(), true);
}

bool normalizeColor(const Group& components, CssValue& out) {
    return components.size() == 1 && isGradientColor(components.front()) && (out = components.front(), true);
}

bool normalizeFactor(const Group& components, CssValue& out) {
    return components.size() == 1 && isNumber(components.front()) && components.front().length.value >= 0.0f &&
           (out = components.front(), true);
}

bool normalizeZIndex(const Group& components, CssValue& out) {
    const CssValue& first = components.front();
    if (components.size() != 1) {
        return false;
    }
    if (first.isKeyword("auto")) {
        out = first;
        return true;
    }
    if (!isNumber(first) || (first.text.empty() && first.length.value != std::floor(first.length.value))) {
        return false;
    }
    out = CssValue::makeNumber(std::floor(first.length.value + 0.5f));
    return true;
}

bool normalizeOpacity(const Group& components, CssValue& out) {
    const CssValue& first = components.front();
    const bool percent = first.isLength() && first.length.isPercent();
    if (components.size() != 1 || (!percent && !isNumber(first))) {
        return false;
    }
    out = CssValue::makeNumber(std::clamp(percent ? first.length.value / 100.0f : first.length.value, 0.0f, 1.0f));
    return true;
}

// auto | <width> [/ <height>]; "auto 16 / 9" is for replaced elements, which keep
// their own ratio anyway.
bool normalizeAspectRatio(const Group& components, CssValue& out) {
    size_t i = components.front().isKeyword("auto") ? 1 : 0;
    if (i == components.size()) {
        out = components.front();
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

bool normalizeLineWidth(const Group& components, CssValue& out) {
    return normalizeNamedLength(components, {{"thin", 1.0f}, {"medium", kMediumLine}, {"thick", 5.0f}}, out);
}

bool normalizeOutlineOffset(const Group& components, CssValue& out) {
    const CssValue& first = components.front();
    return components.size() == 1 && acceptsLength(first, false, true) && !first.length.isPercent() &&
           (out = first, true);
}

bool normalizeRepeat(const Group& components, CssValue& out) {
    const CssValue& first = components.front();
    if (components.size() == 2 && first.isKeyword("repeat") && components[1].isKeyword("no-repeat")) {
        out = CssValue::makeKeyword(Atom("repeat-x"));
        return true;
    }
    if (components.size() == 2 && first.isKeyword("no-repeat") && components[1].isKeyword("repeat")) {
        out = CssValue::makeKeyword(Atom("repeat-y"));
        return true;
    }
    return components.size() == 1 &&
           isKeywordIn(first, {"repeat", "no-repeat", "repeat-x", "repeat-y", "space", "round"}) && (out = first, true);
}

bool normalizeBackgroundSize(const Group& components, CssValue& out) {
    if (components.size() == 1 && isKeywordIn(components.front(), {"auto", "cover", "contain"})) {
        out = components.front();
        return true;
    }
    if (components.size() > 2 ||
        !std::all_of(components.begin(), components.end(),
                     [](const CssValue& component) { return acceptsLength(component, true, false); })) {
        return false;
    }
    out = CssValue::makeList(components);
    return true;
}

// normal, none, or strings and attr() one after the other.
bool normalizeContent(const Group& components, CssValue& out) {
    if (components.size() == 1 && isKeywordIn(components.front(), {"normal", "none"})) {
        out = components.front();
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

// auto, or the colour of the thumb and that of the track.
bool normalizeScrollbarColor(const Group& components, CssValue& out) {
    if (components.size() == 1 && components.front().isKeyword("auto")) {
        out = components.front();
        return true;
    }
    if (components.size() != 2 || !isGradientColor(components[0]) || !isGradientColor(components[1])) {
        return false;
    }
    out = CssValue::makeList(components);
    return true;
}

bool normalizeFontSize(const Group& components, CssValue& out) {
    // Relative to the 16px default.
    return normalizeNamedLength(components,
                                {{"xx-small", 9.0f},
                                 {"x-small", 10.0f},
                                 {"small", 13.0f},
                                 {"medium", 16.0f},
                                 {"large", 18.0f},
                                 {"x-large", 24.0f},
                                 {"xx-large", 32.0f}},
                                out);
}

bool normalizeFontWeight(const Group& components, CssValue& out) {
    const CssValue& first = components.front();
    if (components.size() != 1) {
        return false;
    }
    static constexpr std::pair<std::string_view, float> kNames[] = {
        {"normal", 400.0f}, {"bold", 700.0f}, {"lighter", 300.0f}, {"bolder", 600.0f}};
    for (const auto& [name, weight] : kNames) {
        if (first.isKeyword(name)) {
            out = CssValue::makeNumber(weight);
            return true;
        }
    }
    return isNumber(first) && first.length.value >= 1.0f && first.length.value <= 1000.0f && (out = first, true);
}

bool normalizeLineHeight(const Group& components, CssValue& out) {
    const CssValue& first = components.front();
    return components.size() == 1 &&
           (first.isKeyword("normal") || acceptsLength(first, false, false) ||
            (isNumber(first) && first.length.value >= 0.0f)) &&
           (out = first, true);
}

bool normalizeLetterSpacing(const Group& components, CssValue& out) {
    if (components.size() == 1 && components.front().isKeyword("normal")) {
        out = CssValue::makeLength(Length::zero());
        return true;
    }
    return components.size() == 1 && acceptsLength(components.front(), false, true) &&
           (out = components.front(), true);
}

bool normalizeDecorationLine(const Group& components, CssValue& out) {
    if (!std::all_of(components.begin(), components.end(), [](const CssValue& component) {
            return isKeywordIn(component, {"none", "underline", "overline", "line-through"});
        })) {
        return false;
    }
    out = CssValue::makeList(components);
    return true;
}

bool normalizeValue(PropertyId property, const Group& components, CssValue& out) {
    const PropertyRow& row = propertyRow(property);
    return row.parse && !components.empty() && row.parse(components, out);
}

bool normalizeGroups(PropertyId property, const std::vector<Group>& groups, CssValue& out, std::string& note) {
    const PropertyRow& row = propertyRow(property);
    return row.parseList ? row.parseList(groups, out, note)
                         : groups.size() == 1 && normalizeValue(property, groups.front(), out);
}

} // namespace xgu::css
