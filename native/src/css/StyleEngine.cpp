#include "css/StyleEngine.h"

#include "core/AssetLoader.h"
#include "core/DataUrl.h"
#include "core/Log.h"
#include "dom/Element.h"
#include "text/FontManager.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>
#include <utility>

namespace xgu::css {
namespace {

constexpr std::string_view kUserAgentCss = R"CSS(
html { display: block; font-family: "Segoe UI", Arial, sans-serif; font-size: 16px; color: #000000; }
body { display: block; margin: 8px; }
div, p, ul, ol, li, h1, h2, h3, h4, h5, h6, header, footer, section, nav, main, article, aside { display: block; }
span, label, a, strong, b, em, i, small, code { display: inline; }
head, meta, link, style, script, title { display: none; }
[hidden] { display: none; }
p { margin-top: 1em; margin-bottom: 1em; }
ul, ol { margin-top: 1em; margin-bottom: 1em; padding-left: 40px; }
h1 { font-size: 2em; font-weight: bold; margin-top: 0.67em; margin-bottom: 0.67em; }
h2 { font-size: 1.5em; font-weight: bold; margin-top: 0.83em; margin-bottom: 0.83em; }
h3 { font-size: 1.17em; font-weight: bold; margin-top: 1em; margin-bottom: 1em; }
h4 { font-weight: bold; margin-top: 1.33em; margin-bottom: 1.33em; }
h5 { font-size: 0.83em; font-weight: bold; }
h6 { font-size: 0.67em; font-weight: bold; }
strong, b { font-weight: bold; }
em, i { font-style: italic; }
small { font-size: 0.8em; }
a { text-decoration: underline; }
img, canvas { display: inline-block; }
button {
  display: inline-block; box-sizing: border-box; padding: 2px 8px;
  border: 1px solid #767676; border-radius: 2px; background-color: #efefef;
  color: #000000; font-size: 13.333px; text-align: center; white-space: nowrap; cursor: pointer;
}
input {
  display: inline-block; box-sizing: border-box; width: 150px; padding: 1px 2px;
  border: 1px solid #767676; border-radius: 2px; background-color: #ffffff;
  color: #000000; font-size: 13.333px; white-space: pre; overflow: hidden; cursor: text;
}
textarea {
  display: inline-block; box-sizing: border-box; width: 300px; height: 60px; padding: 2px;
  border: 1px solid #767676; background-color: #ffffff; color: #000000;
  font-size: 13.333px; white-space: pre-wrap; overflow: hidden; cursor: text;
}
button:focus, input:focus, textarea:focus { border-color: #0078d4; }
button[disabled], input[disabled], textarea[disabled] { color: #808080; background-color: #f0f0f0; cursor: auto; }
)CSS";

// The parser lowercases keywords, so comparing the text is enough.
bool keywordIs(const CssValue& value, std::string_view name) { return value.isKeyword(name); }

// --- value -> typed field conversions ---------------------------------------

TimingFunction toTimingFunction(const CssValue& value) {
    TimingFunction timing;
    if (value.type == ValueType::Function && value.keyword.equalsIgnoringCase("cubic-bezier") &&
        value.items.size() >= 4) {
        timing.kind = TimingKind::CubicBezier;
        timing.x1 = value.items[0].length.value;
        timing.y1 = value.items[1].length.value;
        timing.x2 = value.items[2].length.value;
        timing.y2 = value.items[3].length.value;
        return timing;
    }
    if (!value.isKeyword()) {
        return timing;
    }
    if (value.keyword.equalsIgnoringCase("linear")) timing.kind = TimingKind::Linear;
    else if (value.keyword.equalsIgnoringCase("ease-in")) timing.kind = TimingKind::EaseIn;
    else if (value.keyword.equalsIgnoringCase("ease-out")) timing.kind = TimingKind::EaseOut;
    else if (value.keyword.equalsIgnoringCase("ease-in-out")) timing.kind = TimingKind::EaseInOut;
    else timing.kind = TimingKind::Ease;
    return timing;
}

bool isTimingKeyword(const CssValue& value) {
    if (value.type == ValueType::Function) {
        return value.keyword.equalsIgnoringCase("cubic-bezier");
    }
    return value.isKeyword() &&
           (value.keyword.equalsIgnoringCase("linear") || value.keyword.equalsIgnoringCase("ease") ||
            value.keyword.equalsIgnoringCase("ease-in") || value.keyword.equalsIgnoringCase("ease-out") ||
            value.keyword.equalsIgnoringCase("ease-in-out"));
}

bool isTime(const CssValue& value) { return value.isLength() && value.length.unit == LengthUnit::Seconds; }

// The whole value of `transition` or `animation` and its longhands, by position
// from the shorthand. They are only put together once the cascade is through,
// because a longhand may come from another rule than the shorthand.
constexpr size_t kTimingPartCount =
    static_cast<size_t>(PropertyId::AnimationFillMode) - static_cast<size_t>(PropertyId::Transition) + 1;

struct TimingParts {
    std::array<const CssValue*, kTimingPartCount> values{};

    static bool covers(PropertyId property) {
        return property >= PropertyId::Transition && property <= PropertyId::AnimationFillMode;
    }
    const CssValue*& operator[](PropertyId property) {
        return values[static_cast<size_t>(property) - static_cast<size_t>(PropertyId::Transition)];
    }
    void reset(PropertyId first, PropertyId last) {
        for (size_t i = static_cast<size_t>(first); i <= static_cast<size_t>(last); ++i) {
            (*this)[static_cast<PropertyId>(i)] = nullptr;
        }
    }
    void set(PropertyId property, const CssValue* value) {
        if (property == PropertyId::Transition) {
            reset(PropertyId::Transition, PropertyId::TransitionDelay);
        } else if (property == PropertyId::Animation) {
            reset(PropertyId::Animation, PropertyId::AnimationFillMode);
        }
        (*this)[property] = value;
    }
    bool any(PropertyId first, PropertyId last) {
        for (size_t i = static_cast<size_t>(first); i <= static_cast<size_t>(last); ++i) {
            if ((*this)[static_cast<PropertyId>(i)]) {
                return true;
            }
        }
        return false;
    }
};

// background-image, -size, -position and -repeat. The images say how many
// layers there are, and the lists of the other three repeat to cover them, so
// they are put together once the cascade is through.
struct BackgroundParts {
    std::optional<CssValue> image;
    std::optional<CssValue> size;
    std::optional<CssValue> position;
    std::optional<CssValue> repeat;

    static bool covers(PropertyId property) {
        return property == PropertyId::BackgroundImage || property == PropertyId::BackgroundSize ||
               property == PropertyId::BackgroundPosition || property == PropertyId::BackgroundRepeat;
    }
    std::optional<CssValue>& operator[](PropertyId property) {
        return property == PropertyId::BackgroundImage   ? image
               : property == PropertyId::BackgroundSize  ? size
               : property == PropertyId::BackgroundPosition ? position
                                                            : repeat;
    }
    bool any() const { return image || size || position || repeat; }
};

// The single component of entry `index` of a comma separated longhand. Short
// lists repeat, as CSS asks.
const CssValue* listEntry(const CssValue* list, size_t index) {
    return list && !list->items.empty() ? &list->items[index % list->items.size()].items.front() : nullptr;
}

// transition: <property> <duration> [<timing>] [<delay>], ...
std::vector<TransitionSpec> toTransitions(TimingParts& parts) {
    struct Entry {
        std::string_view name = "all";
        TransitionSpec timing;
    };
    std::vector<Entry> entries;
    if (const CssValue* whole = parts[PropertyId::Transition]; whole && !keywordIs(*whole, "none")) {
        for (const CssValue& layer : whole->items) {
            Entry& entry = entries.emplace_back();
            bool sawDuration = false;
            for (const CssValue& item : layer.items) {
                if (isTime(item)) {
                    // The first time is the duration, the second the delay.
                    (sawDuration ? entry.timing.delaySeconds : entry.timing.durationSeconds) = item.length.value;
                    sawDuration = true;
                } else if (isTimingKeyword(item)) {
                    entry.timing.timing = toTimingFunction(item);
                } else if (item.isKeyword()) {
                    entry.name = item.keyword.view();
                }
            }
        }
    }
    if (entries.empty()) {
        Entry& entry = entries.emplace_back();
        if (parts[PropertyId::Transition]) {
            entry.name = "none";
        }
    }
    if (const CssValue* names = parts[PropertyId::TransitionProperty]) {
        const size_t count = entries.size();
        for (size_t i = count; i < names->items.size(); ++i) {
            entries.push_back(entries[i % count]);
        }
        entries.resize(names->items.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            entries[i].name = listEntry(names, i)->keyword.view();
        }
    }

    std::vector<TransitionSpec> result;
    bool moves = false;
    for (size_t i = 0; i < entries.size(); ++i) {
        TransitionSpec spec = entries[i].timing;
        if (const CssValue* duration = listEntry(parts[PropertyId::TransitionDuration], i)) {
            spec.durationSeconds = duration->length.value;
        }
        if (const CssValue* timing = listEntry(parts[PropertyId::TransitionTimingFunction], i)) {
            spec.timing = toTimingFunction(*timing);
        }
        if (const CssValue* delay = listEntry(parts[PropertyId::TransitionDelay], i)) {
            spec.delaySeconds = delay->length.value;
        }
        moves = moves || spec.durationSeconds > 0.0f || spec.delaySeconds > 0.0f;

        const std::string_view name = entries[i].name;
        if (name == "all") {
            spec.all = true;
            result.push_back(spec);
        } else if (const PropertyId property = propertyFromName(name); property != PropertyId::Invalid) {
            spec.property = property;
            result.push_back(spec);
        } else {
            for (const PropertyId longhand : longhandsOf(name)) { // "border-color"
                spec.property = longhand;
                result.push_back(spec);
            }
        }
    }
    // An entry without a duration still overrides an earlier "all", but alone it
    // animates nothing.
    if (!moves) {
        result.clear();
    }
    return result;
}

// One word of `animation`, or the value of one of its longhands. Returns false
// when the word says nothing about the direction, the fill mode or the count.
bool applyAnimationKeyword(const CssValue& item, AnimationSpec& spec) {
    if (item.isLength() && item.length.unit == LengthUnit::Number) {
        spec.iterations = item.length.value;
    } else if (keywordIs(item, "infinite")) {
        spec.iterations = -1.0f;
    } else if (keywordIs(item, "normal")) {
        spec.direction = AnimationDirection::Normal;
    } else if (keywordIs(item, "reverse")) {
        spec.direction = AnimationDirection::Reverse;
    } else if (keywordIs(item, "alternate")) {
        spec.direction = AnimationDirection::Alternate;
    } else if (keywordIs(item, "alternate-reverse")) {
        spec.direction = AnimationDirection::AlternateReverse;
    } else if (keywordIs(item, "none")) {
        spec.fill = AnimationFillMode::None;
    } else if (keywordIs(item, "forwards")) {
        spec.fill = AnimationFillMode::Forwards;
    } else if (keywordIs(item, "backwards")) {
        spec.fill = AnimationFillMode::Backwards;
    } else if (keywordIs(item, "both")) {
        spec.fill = AnimationFillMode::Both;
    } else {
        return false;
    }
    return true;
}

// animation: <name> <duration> [<timing>] [<delay>] [<count>] [<direction>] [<fill>]
AnimationSpec toAnimation(TimingParts& parts) {
    AnimationSpec spec;
    if (const CssValue* whole = parts[PropertyId::Animation]) {
        bool sawDuration = false;
        for (const CssValue& item : whole->items) {
            if (isTime(item)) {
                (sawDuration ? spec.delaySeconds : spec.durationSeconds) = item.length.value;
                sawDuration = true;
            } else if (isTimingKeyword(item)) {
                spec.timing = toTimingFunction(item);
            } else if (!applyAnimationKeyword(item, spec) && item.isKeyword() && !keywordIs(item, "running")) {
                spec.name = item.keyword;
            }
        }
    }
    if (const CssValue* name = listEntry(parts[PropertyId::AnimationName], 0)) {
        spec.name = keywordIs(*name, "none") ? Atom() : name->keyword;
    }
    if (const CssValue* duration = listEntry(parts[PropertyId::AnimationDuration], 0)) {
        spec.durationSeconds = duration->length.value;
    }
    if (const CssValue* timing = listEntry(parts[PropertyId::AnimationTimingFunction], 0)) {
        spec.timing = toTimingFunction(*timing);
    }
    if (const CssValue* delay = listEntry(parts[PropertyId::AnimationDelay], 0)) {
        spec.delaySeconds = delay->length.value;
    }
    for (const PropertyId property :
         {PropertyId::AnimationIterationCount, PropertyId::AnimationDirection, PropertyId::AnimationFillMode}) {
        if (const CssValue* word = listEntry(parts[property], 0)) {
            applyAnimationKeyword(*word, spec);
        }
    }
    return spec;
}

// "to right", "to bottom left", ... as the CSS angle they stand for. Returns the
// number of keywords consumed, or zero when this is not a side specification.
size_t toSideAngle(const std::vector<CssValue>& items, size_t first, float& outDegrees) {
    bool top = false, bottom = false, left = false, right = false;
    size_t i = first;
    for (; i < items.size() && items[i].isKeyword(); ++i) {
        const Atom& word = items[i].keyword;
        if (word.equalsIgnoringCase("top")) top = true;
        else if (word.equalsIgnoringCase("bottom")) bottom = true;
        else if (word.equalsIgnoringCase("left")) left = true;
        else if (word.equalsIgnoringCase("right")) right = true;
        else break;
    }
    if (top && right) outDegrees = 45.0f;
    else if (bottom && right) outDegrees = 135.0f;
    else if (bottom && left) outDegrees = 225.0f;
    else if (top && left) outDegrees = 315.0f;
    else if (top) outDegrees = 0.0f;
    else if (right) outDegrees = 90.0f;
    else if (bottom) outDegrees = 180.0f;
    else if (left) outDegrees = 270.0f;
    else return 0;
    return i - first;
}

// Percentages are kept, also with px added, and the rest becomes px.
Length toPxOrPercent(const Length& length, const LengthContext& context) {
    return length.isRelative() ? length : Length::px(resolveLength(length, context));
}

// linear-gradient([<angle> | to <side>,] <color> [<position> [<position>]], ...)
// radial-gradient([circle | ellipse] [at <position>,] <color> [<position> [<position>]], ...)
// conic-gradient([from <angle>] [at <position>,] <color> [<position> [<position>]], ...)
//
// The parser drops the commas, which costs nothing here: in this syntax a colour
// always starts the next stop, and only the head can be an angle or a keyword.
// The size keywords of radial-gradient are ignored; a game UI wants a glow, and
// the full syntax would be a lot of surface for that.
Gradient toGradient(const CssValue& value, const ComputedStyle& style, const LengthContext& context) {
    Gradient gradient;
    if (value.keyword.equalsIgnoringCase("linear-gradient")) {
        gradient.kind = GradientKind::Linear;
    } else if (value.keyword.equalsIgnoringCase("radial-gradient")) {
        gradient.kind = GradientKind::Radial;
    } else if (value.keyword.equalsIgnoringCase("conic-gradient")) {
        gradient.kind = GradientKind::Conic;
        gradient.angleDegrees = 0.0f;
    } else {
        return {};
    }
    const bool conic = gradient.kind == GradientKind::Conic;

    const std::vector<CssValue>& items = value.items;
    size_t i = 0;
    if (!items.empty()) {
        float degrees = 0.0f;
        if (items[0].isLength() && items[0].length.unit == LengthUnit::Number) {
            // Angles reach us already converted to degrees.
            gradient.angleDegrees = items[0].length.value;
            i = 1;
        } else if (items[0].isKeyword() && items[0].keyword.equalsIgnoringCase("to")) {
            const size_t consumed = toSideAngle(items, 1, degrees);
            if (consumed > 0) {
                gradient.angleDegrees = degrees;
                i = 1 + consumed;
            }
        } else if (gradient.kind == GradientKind::Radial && items[0].isKeyword() &&
                   (items[0].keyword.equalsIgnoringCase("circle") ||
                    items[0].keyword.equalsIgnoringCase("ellipse"))) {
            i = 1;
        } else if (conic && items.size() > 1 && keywordIs(items[0], "from")) {
            gradient.angleDegrees = items[1].length.value;
            i = 2;
        }
    }
    if (gradient.kind != GradientKind::Linear) {
        const auto at = std::find_if(items.begin(), items.end(), [](const CssValue& item) { return keywordIs(item, "at"); });
        // Two lengths, unless the parser has given up on the position.
        if (items.end() - at > 2 && at[1].isLength() && at[2].isLength()) {
            gradient.center = {toPxOrPercent(at[1].length, context), toPxOrPercent(at[2].length, context)};
            i = static_cast<size_t>(at - items.begin()) + 3;
        }
    }
    // The share of the gradient line, or of the circle, at which a stop is.
    const auto stopPosition = [&](const Length& length) -> std::optional<float> {
        if (length.isPercent()) {
            return std::max(0.0f, length.value / 100.0f);
        }
        if (length.value == 0.0f) {
            return 0.0f;
        }
        if (conic && length.unit == LengthUnit::Number) { // degrees
            return std::max(0.0f, length.value / 360.0f);
        }
        // A px position needs the length of the gradient line, which is not known
        // here, so only percentages are honoured.
        return std::nullopt;
    };

    for (; i < items.size(); ++i) {
        const CssValue& item = items[i];
        GradientStop stop;
        if (keywordIs(item, "currentcolor")) {
            stop.color = style.color;
        } else if (item.type == ValueType::Color) {
            stop.color = item.color;
        } else {
            continue; // not a colour: skip it rather than reject the gradient
        }
        // A second position repeats the colour there.
        bool placed = false;
        for (; i + 1 < items.size() && items[i + 1].isLength(); ++i) {
            if (const std::optional<float> position = stopPosition(items[i + 1].length)) {
                stop.position = *position;
                gradient.stops.push_back(stop);
                placed = true;
            }
        }
        if (!placed) {
            gradient.stops.push_back(stop);
        }
    }

    // Stops without a position spread evenly between the ones that have one.
    if (!gradient.stops.empty()) {
        if (gradient.stops.front().position < 0.0f) {
            gradient.stops.front().position = 0.0f;
        }
        if (gradient.stops.back().position < 0.0f) {
            gradient.stops.back().position = 1.0f;
        }
        for (size_t k = 1; k + 1 < gradient.stops.size(); ++k) {
            if (gradient.stops[k].position >= 0.0f) {
                continue;
            }
            size_t next = k + 1;
            while (next < gradient.stops.size() && gradient.stops[next].position < 0.0f) {
                ++next;
            }
            const float from = gradient.stops[k - 1].position;
            const float to = next < gradient.stops.size() ? gradient.stops[next].position : 1.0f;
            const size_t gaps = next - k + 1;
            for (size_t j = k; j < next; ++j) {
                gradient.stops[j].position =
                    from + (to - from) * static_cast<float>(j - k + 1) / static_cast<float>(gaps);
            }
            k = next - 1;
        }
        // Positions never go backwards, as CSS requires.
        for (size_t k = 1; k < gradient.stops.size(); ++k) {
            gradient.stops[k].position = std::max(gradient.stops[k].position, gradient.stops[k - 1].position);
        }
    }
    return gradient.valid() ? gradient : Gradient{};
}

Display toDisplay(const CssValue& value) {
    if (keywordIs(value, "block")) return Display::Block;
    if (keywordIs(value, "inline")) return Display::Inline;
    if (keywordIs(value, "inline-block")) return Display::InlineBlock;
    if (keywordIs(value, "flex")) return Display::Flex;
    if (keywordIs(value, "inline-flex")) return Display::InlineFlex;
    if (keywordIs(value, "grid")) return Display::Grid;
    if (keywordIs(value, "inline-grid")) return Display::InlineGrid;
    if (keywordIs(value, "none")) return Display::None;
    if (keywordIs(value, "contents")) return Display::Contents;
    return Display::Inline;
}

PositionType toPosition(const CssValue& value) {
    if (keywordIs(value, "relative")) return PositionType::Relative;
    if (keywordIs(value, "absolute")) return PositionType::Absolute;
    if (keywordIs(value, "fixed")) return PositionType::Fixed;
    return PositionType::Static;
}

Overflow toOverflow(const CssValue& value) {
    if (keywordIs(value, "hidden") || keywordIs(value, "clip")) return Overflow::Hidden;
    if (keywordIs(value, "scroll")) return Overflow::Scroll;
    if (keywordIs(value, "auto")) return Overflow::Auto;
    return Overflow::Visible;
}

BorderStyle toBorderStyle(const CssValue& value) {
    if (keywordIs(value, "solid")) return BorderStyle::Solid;
    if (keywordIs(value, "dashed")) return BorderStyle::Dashed;
    if (keywordIs(value, "dotted")) return BorderStyle::Dotted;
    if (keywordIs(value, "double")) return BorderStyle::Double;
    if (keywordIs(value, "hidden")) return BorderStyle::Hidden;
    if (keywordIs(value, "auto")) return BorderStyle::Auto;
    return BorderStyle::None;
}

FlexDirection toFlexDirection(const CssValue& value) {
    if (keywordIs(value, "row-reverse")) return FlexDirection::RowReverse;
    if (keywordIs(value, "column")) return FlexDirection::Column;
    if (keywordIs(value, "column-reverse")) return FlexDirection::ColumnReverse;
    return FlexDirection::Row;
}

Justify toJustify(const CssValue& value) {
    if (keywordIs(value, "flex-end") || keywordIs(value, "end") || keywordIs(value, "right")) return Justify::FlexEnd;
    if (keywordIs(value, "center")) return Justify::Center;
    if (keywordIs(value, "space-between")) return Justify::SpaceBetween;
    if (keywordIs(value, "space-around")) return Justify::SpaceAround;
    if (keywordIs(value, "space-evenly")) return Justify::SpaceEvenly;
    if (keywordIs(value, "normal")) return Justify::Normal;
    if (keywordIs(value, "stretch")) return Justify::Stretch;
    return Justify::FlexStart;
}

// normal and legacy are Auto: what they mean depends on the container.
Align toAlign(const CssValue& value) {
    if (keywordIs(value, "flex-start") || keywordIs(value, "start") || keywordIs(value, "self-start") ||
        keywordIs(value, "left")) {
        return Align::FlexStart;
    }
    if (keywordIs(value, "flex-end") || keywordIs(value, "end") || keywordIs(value, "self-end") ||
        keywordIs(value, "right")) {
        return Align::FlexEnd;
    }
    if (keywordIs(value, "center")) return Align::Center;
    if (keywordIs(value, "baseline")) return Align::Baseline;
    if (keywordIs(value, "stretch")) return Align::Stretch;
    if (keywordIs(value, "space-between")) return Align::SpaceBetween;
    if (keywordIs(value, "space-around")) return Align::SpaceAround;
    if (keywordIs(value, "space-evenly")) return Align::SpaceEvenly;
    return Align::Auto;
}

TextAlign toTextAlign(const CssValue& value) {
    if (keywordIs(value, "left")) return TextAlign::Left;
    if (keywordIs(value, "right")) return TextAlign::Right;
    if (keywordIs(value, "center")) return TextAlign::Center;
    if (keywordIs(value, "justify")) return TextAlign::Justify;
    if (keywordIs(value, "end")) return TextAlign::Right;
    return TextAlign::Start;
}

WhiteSpace toWhiteSpace(const CssValue& value) {
    if (keywordIs(value, "nowrap")) return WhiteSpace::NoWrap;
    if (keywordIs(value, "pre")) return WhiteSpace::Pre;
    if (keywordIs(value, "pre-wrap")) return WhiteSpace::PreWrap;
    if (keywordIs(value, "pre-line")) return WhiteSpace::PreLine;
    return WhiteSpace::Normal;
}

BackgroundRepeat toBackgroundRepeat(const CssValue& value) {
    if (keywordIs(value, "no-repeat")) return BackgroundRepeat::NoRepeat;
    if (keywordIs(value, "repeat-x")) return BackgroundRepeat::RepeatX;
    if (keywordIs(value, "repeat-y")) return BackgroundRepeat::RepeatY;
    return BackgroundRepeat::Repeat;
}

BackgroundSize toBackgroundSize(const CssValue& value) {
    BackgroundSize size;
    if (keywordIs(value, "cover")) {
        size.kind = BackgroundSizeKind::Cover;
    } else if (keywordIs(value, "contain")) {
        size.kind = BackgroundSizeKind::Contain;
    } else if (value.type == ValueType::List && !value.items.empty()) {
        const auto axis = [&value](size_t index) {
            return index < value.items.size() && value.items[index].isLength() ? value.items[index].length
                                                                               : Length::automatic();
        };
        size = BackgroundSize{BackgroundSizeKind::Explicit, axis(0), axis(1)};
    } else if (value.isLength()) {
        size = BackgroundSize{BackgroundSizeKind::Explicit, value.length, Length::automatic()};
    }
    return size;
}

// What each layer of a list of background layers is; a single one is not wrapped.
std::vector<const CssValue*> layersOf(const CssValue& value) {
    std::vector<const CssValue*> layers;
    if (value.isLayers()) {
        for (const CssValue& layer : value.items) {
            layers.push_back(&layer);
        }
    } else {
        layers.push_back(&value);
    }
    return layers;
}

void applyBackgrounds(ComputedStyle& style, const BackgroundParts& parts, const LengthContext& context) {
    if (parts.image) {
        const std::vector<const CssValue*> images = layersOf(*parts.image);
        style.setBackgroundCount(images.size());
        for (size_t i = 0; i < images.size(); ++i) {
            const CssValue& image = *images[i];
            ImageLayer& layer = style.backgroundLayer(i);
            layer.image = image.type == ValueType::Url ? image.text : std::string();
            layer.gradient = image.type == ValueType::Function ? toGradient(image, style, context) : Gradient{};
        }
    }
    const auto spread = [&](const std::optional<CssValue>& value, auto apply) {
        if (!value) {
            return;
        }
        const std::vector<const CssValue*> values = layersOf(*value);
        for (size_t i = 0; i < style.backgroundCount(); ++i) {
            apply(style.backgroundLayer(i), *values[i % values.size()]);
        }
    };
    spread(parts.size, [](ImageLayer& layer, const CssValue& value) { layer.size = toBackgroundSize(value); });
    spread(parts.position, [](ImageLayer& layer, const CssValue& value) {
        layer.position = {value.items[0].length, value.items[1].length};
    });
    spread(parts.repeat, [](ImageLayer& layer, const CssValue& value) { layer.repeat = toBackgroundRepeat(value); });
}

ObjectFit toObjectFit(const CssValue& value) {
    if (keywordIs(value, "contain")) return ObjectFit::Contain;
    if (keywordIs(value, "cover")) return ObjectFit::Cover;
    if (keywordIs(value, "none")) return ObjectFit::None;
    if (keywordIs(value, "scale-down")) return ObjectFit::ScaleDown;
    return ObjectFit::Fill;
}

VerticalAlign toVerticalAlign(const CssValue& value) {
    if (keywordIs(value, "top")) return VerticalAlign::Top;
    if (keywordIs(value, "middle")) return VerticalAlign::Middle;
    if (keywordIs(value, "bottom")) return VerticalAlign::Bottom;
    return VerticalAlign::Baseline;
}

// The parser only lets the functions handled here through.
std::vector<TransformOperation> toTransform(const CssValue& value, const LengthContext& context) {
    std::vector<TransformOperation> result;
    for (const CssValue& function : value.items) {
        const std::string_view name = function.keyword.view();
        // An angle has been turned into degrees by the parser.
        const auto number = [&](size_t index, float fallback = 0.0f) {
            return index < function.items.size() ? resolveLength(function.items[index].length, context, fallback)
                                                 : fallback;
        };
        const auto translate = [&](size_t index, float& px, float& percent) {
            if (index < function.items.size() && function.items[index].length.isRelative()) {
                const Length& length = function.items[index].length;
                percent = length.value / 100.0f;
                px = length.offset; // translate(calc(-50% + 4px))
            } else {
                px = number(index);
            }
        };
        const auto factor = [&](size_t index) {
            const Length& length = function.items[index].length;
            return length.isPercent() ? length.value / 100.0f : length.value;
        };
        TransformOperation operation;
        if (name == "translate" || name == "translatex" || name == "translatey") {
            operation.kind = TransformKind::Translate;
            if (name != "translatey") {
                translate(0, operation.x, operation.xPercent);
            }
            if (name != "translatex") {
                translate(name == "translatey" ? 0 : 1, operation.y, operation.yPercent);
            }
        } else if (name == "scale" || name == "scalex" || name == "scaley") {
            operation.kind = TransformKind::Scale;
            operation.x = name == "scaley" ? 1.0f : factor(0);
            operation.y = name == "scalex" ? 1.0f : factor(function.items.size() > 1 ? 1 : 0);
        } else if (name == "rotate") {
            operation.kind = TransformKind::Rotate;
            operation.x = number(0);
        } else if (name == "skew" || name == "skewx" || name == "skewy") {
            operation.kind = TransformKind::Skew;
            operation.x = name == "skewy" ? 0.0f : number(0);
            operation.y = name == "skewy" ? number(0) : name == "skew" ? number(1) : 0.0f;
        } else {
            operation.kind = TransformKind::Matrix;
            operation.matrix.identity = false;
            operation.matrix.a = number(0);
            operation.matrix.b = number(1);
            operation.matrix.c = number(2);
            operation.matrix.d = number(3);
            operation.matrix.e = number(4);
            operation.matrix.f = number(5);
        }
        result.push_back(operation);
    }
    return result;
}

// Like text-shadow below, with the spread as a fourth length and `inset`.
std::vector<BoxShadow> toBoxShadows(const CssValue& value, const LengthContext& context, const Color& currentColor) {
    std::vector<BoxShadow> shadows;
    for (const CssValue& layer : value.items) {
        if (layer.items.size() < 4) {
            continue;
        }
        BoxShadow shadow;
        shadow.offsetX = resolveLength(layer.items[0].length, context);
        shadow.offsetY = resolveLength(layer.items[1].length, context);
        shadow.blur = std::max(0.0f, resolveLength(layer.items[2].length, context));
        shadow.spread = resolveLength(layer.items[3].length, context);
        shadow.color = currentColor;
        for (size_t i = 4; i < layer.items.size(); ++i) {
            if (layer.items[i].isColor()) {
                shadow.color = layer.items[i].color;
            } else {
                shadow.inset = true;
            }
        }
        shadows.push_back(shadow);
    }
    return shadows;
}

// The parser already normalised every layer to three lengths and an optional
// colour, so this only resolves the units.
std::vector<TextShadow> toTextShadows(const CssValue& value, const LengthContext& context) {
    std::vector<TextShadow> shadows;
    if (value.type != ValueType::List) {
        return shadows;
    }
    for (const CssValue& layer : value.items) {
        if (layer.type != ValueType::List || layer.items.size() < 3) {
            continue;
        }
        TextShadow shadow;
        shadow.offsetX = resolveLength(layer.items[0].length, context, 0.0f);
        shadow.offsetY = resolveLength(layer.items[1].length, context, 0.0f);
        shadow.blur = std::max(0.0f, resolveLength(layer.items[2].length, context, 0.0f));
        if (layer.items.size() > 3 && layer.items[3].isColor()) {
            shadow.color = layer.items[3].color;
            shadow.currentColor = false;
        }
        shadows.push_back(shadow);
    }
    return shadows;
}

// The parser has checked the functions, and put a shadow into the order of
// text-shadow.
std::vector<FilterOperation> toFilter(const CssValue& value, const LengthContext& context, const Color& currentColor) {
    static constexpr std::pair<std::string_view, FilterKind> kKinds[] = {
        {"blur", FilterKind::Blur},           {"brightness", FilterKind::Brightness},
        {"contrast", FilterKind::Contrast},   {"grayscale", FilterKind::Grayscale},
        {"hue-rotate", FilterKind::HueRotate}, {"invert", FilterKind::Invert},
        {"opacity", FilterKind::Opacity},     {"saturate", FilterKind::Saturate},
        {"sepia", FilterKind::Sepia},         {"drop-shadow", FilterKind::DropShadow}};
    std::vector<FilterOperation> filter;
    for (const CssValue& function : value.items) {
        const std::string_view name = function.keyword.view();
        const auto kind = std::find_if(std::begin(kKinds), std::end(kKinds),
                                       [name](const auto& entry) { return entry.first == name; });
        if (kind == std::end(kKinds)) {
            continue;
        }
        const std::vector<CssValue>& items = function.items;
        FilterOperation operation;
        operation.kind = kind->second;
        switch (operation.kind) {
        case FilterKind::Blur:
            operation.amount = items.empty() ? 0.0f : std::max(0.0f, resolveLength(items[0].length, context));
            break;
        case FilterKind::HueRotate:
            operation.amount = items.empty() ? 0.0f : items[0].length.value;
            break;
        case FilterKind::DropShadow:
            operation.offsetX = resolveLength(items[0].length, context);
            operation.offsetY = resolveLength(items[1].length, context);
            operation.amount = std::max(0.0f, resolveLength(items[2].length, context));
            operation.color = items.size() > 3 ? items[3].color : currentColor;
            break;
        default:
            operation.amount = items.empty()                     ? 1.0f
                               : items[0].length.isPercent() ? items[0].length.value / 100.0f
                                                             : items[0].length.value;
            if (operation.kind != FilterKind::Brightness && operation.kind != FilterKind::Contrast &&
                operation.kind != FilterKind::Saturate) {
                operation.amount = std::min(operation.amount, 1.0f); // the rest is complete at 100%
            }
            break;
        }
        filter.push_back(operation);
    }
    return filter;
}

// The order of the lengths is described at ClipPath.
ClipPath toClipPath(const CssValue& value, const LengthContext& context) {
    ClipPath clip;
    if (value.type != ValueType::Function) {
        return clip;
    }
    const std::string_view name = value.keyword.view();
    const std::vector<CssValue>& items = value.items;
    const auto add = [&](const CssValue& item) {
        clip.lengths.push_back(keywordIs(item, "closest-side")    ? Length::automatic()
                               : keywordIs(item, "farthest-side") ? Length::none()
                                                                  : toPxOrPercent(item.length, context));
    };
    // The sides of a box or its corners: what is left out repeats what is opposite.
    const auto addFour = [&](size_t first, size_t count) {
        for (size_t side = 0; side < 4; ++side) {
            const size_t index = side < count ? side : side == 3 && count > 1 ? 1 : 0;
            add(items[first + index]);
        }
    };
    const auto indexOf = [&items](std::string_view word) {
        const auto found =
            std::find_if(items.begin(), items.end(), [word](const CssValue& item) { return keywordIs(item, word); });
        return static_cast<size_t>(found - items.begin());
    };
    if (name == "polygon") {
        clip.shape = ClipShape::Polygon;
        clip.evenOdd = keywordIs(items.front(), "evenodd");
        for (size_t i = items.front().isKeyword() ? 1 : 0; i < items.size(); ++i) {
            add(items[i]);
        }
    } else if (name == "inset") {
        clip.shape = ClipShape::Inset;
        const size_t round = indexOf("round");
        addFour(0, round);
        if (round < items.size()) {
            addFour(round + 1, std::min(indexOf("/"), items.size()) - round - 1);
        } else {
            clip.lengths.resize(8, Length::zero());
        }
    } else {
        const bool circle = name == "circle";
        clip.shape = circle ? ClipShape::Circle : ClipShape::Ellipse;
        const size_t at = indexOf("at");
        for (size_t i = 0; i < at; ++i) {
            add(items[i]);
        }
        if (at == 0) {
            clip.lengths.assign(circle ? 1 : 2, Length::automatic());
        }
        for (size_t axis = 1; axis <= 2; ++axis) {
            clip.lengths.push_back(at < items.size() ? toPxOrPercent(items[at + axis].length, context)
                                                     : Length::percent(50.0f));
        }
    }
    return clip;
}

// Every entry is a list of one name, a string or an identifier.
std::vector<std::string> toFontFamilies(const CssValue& value) {
    std::vector<std::string> families;
    families.reserve(value.items.size());
    for (const CssValue& entry : value.items) {
        const CssValue& name = entry.items.front();
        families.push_back(name.type == ValueType::String ? name.text : name.keyword.string());
    }
    return families;
}

enum class GlobalKeyword : uint8_t { None, Inherit, Initial };

// What a global keyword comes down to for this property. `revert` would go back
// to the user-agent sheet; for a game page `unset` is close enough.
GlobalKeyword globalKeyword(PropertyId property, const CssValue& value) {
    if (!value.isKeyword()) {
        return GlobalKeyword::None;
    }
    if (keywordIs(value, "inherit")) return GlobalKeyword::Inherit;
    if (keywordIs(value, "initial")) return GlobalKeyword::Initial;
    if (keywordIs(value, "unset") || keywordIs(value, "revert")) {
        return propertyIsInherited(property) ? GlobalKeyword::Inherit : GlobalKeyword::Initial;
    }
    return GlobalKeyword::None;
}

// Only a calc() can still come out negative here: a plain value was checked when
// it was parsed, but a calc() has no value before the cascade.
bool allowsNegative(PropertyId property) {
    switch (property) {
    case PropertyId::Width:
    case PropertyId::Height:
    case PropertyId::MinWidth:
    case PropertyId::MinHeight:
    case PropertyId::MaxWidth:
    case PropertyId::MaxHeight:
    case PropertyId::PaddingTop:
    case PropertyId::PaddingRight:
    case PropertyId::PaddingBottom:
    case PropertyId::PaddingLeft:
    case PropertyId::BorderTopWidth:
    case PropertyId::BorderRightWidth:
    case PropertyId::BorderBottomWidth:
    case PropertyId::BorderLeftWidth:
    case PropertyId::OutlineWidth:
    case PropertyId::BorderTopLeftRadius:
    case PropertyId::BorderTopRightRadius:
    case PropertyId::BorderBottomRightRadius:
    case PropertyId::BorderBottomLeftRadius:
    case PropertyId::FlexBasis:
    case PropertyId::RowGap:
    case PropertyId::ColumnGap:
    case PropertyId::FontSize:
    case PropertyId::LineHeight:
        return false;
    default:
        return true;
    }
}

constexpr float kMediumBorder = 3.0f;

// Initial values that ComputedStyle::initial() cannot hold: `currentcolor` is
// the element's own, and a `medium` border only counts once it has a style.
void setDependentInitial(PropertyId property, ComputedStyle& style) {
    switch (property) {
    case PropertyId::BorderTopWidth:
    case PropertyId::BorderRightWidth:
    case PropertyId::BorderBottomWidth:
    case PropertyId::BorderLeftWidth:
        style.borderWidth[static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopWidth)] =
            kMediumBorder;
        break;
    case PropertyId::BorderTopColor:
    case PropertyId::BorderRightColor:
    case PropertyId::BorderBottomColor:
    case PropertyId::BorderLeftColor:
        style.borderColor[static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopColor)] =
            style.color;
        break;
    case PropertyId::TextDecorationColor:
        style.textDecorationColor = style.color;
        break;
    case PropertyId::OutlineWidth:
        style.outlineWidth = kMediumBorder;
        break;
    case PropertyId::OutlineColor:
        style.outlineColor = style.color;
        break;
    default:
        break;
    }
}

// Computes the custom properties one element declares. They may refer to each
// other in any order, and to themselves by mistake.
class CustomPropertyResolver {
public:
    CustomPropertyResolver(const std::vector<const Declaration*>& cascade,
                           const std::shared_ptr<const CustomProperties>& inherited)
        : inherited_(inherited), level_(std::make_shared<CustomProperties>()) {
        for (const Declaration* declaration : cascade) {
            if (declaration->property != PropertyId::Custom) {
                continue;
            }
            const auto same = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& entry) {
                return entry.declaration->name == declaration->name;
            });
            if (same != entries_.end()) {
                same->declaration = declaration; // the later one wins
            } else {
                entries_.push_back(Entry{declaration});
            }
        }
        // `--x: inherit` is the same as not declaring it.
        std::erase_if(entries_, [](const Entry& entry) {
            const std::string& text = entry.declaration->value.text;
            return text == "inherit" || text == "unset" || text == "revert";
        });
    }

    // `previous` is what the element had before. The same object again tells what is
    // below at a glance that nothing changed, however many properties there are.
    std::shared_ptr<const CustomProperties> resolve(const std::shared_ptr<const CustomProperties>& previous) {
        if (entries_.empty()) {
            return inherited_;
        }
        level_->parent = inherited_;
        // References into this vector are handed out below, so it must not grow.
        level_->own.resize(entries_.size());
        for (size_t i = 0; i < entries_.size(); ++i) {
            compute(i, 0);
        }
        if (previous && previous->parent == inherited_ && previous->own == level_->own) {
            return previous;
        }
        return level_;
    }

private:
    static constexpr int kNoCycle = std::numeric_limits<int>::max();
    static constexpr int kMaxDepth = 128;

    struct Entry {
        const Declaration* declaration = nullptr;
        int depth = -1; // in the chain being computed, -1 when not in it
        bool done = false;
    };

    void compute(size_t index, int depth) {
        Entry& entry = entries_[index];
        if (entry.done) {
            return;
        }
        entry.depth = depth;
        CustomProperty& result = level_->own[index];
        result.name = entry.declaration->name;
        const std::string& text = entry.declaration->value.text;
        if (text == "initial") {
            result.valid = false;
        } else if (!containsVariables(text)) {
            result.value = text;
        } else {
            std::string value;
            result.valid = substituteVariables(
                text, [this, depth](const Atom& name) { return lookup(name, depth + 1); }, value);
            // Everything on a cycle is invalid, whatever its fallbacks say.
            if (cycleStart_ <= depth) {
                result.valid = false;
                if (cycleStart_ == depth) {
                    cycleStart_ = kNoCycle;
                }
            }
            if (result.valid) {
                const size_t first = value.find_first_not_of(' ');
                const size_t last = value.find_last_not_of(' ');
                result.value = first == std::string::npos ? std::string() : value.substr(first, last - first + 1);
            }
        }
        entry.depth = -1;
        entry.done = true;
    }

    const std::string* lookup(const Atom& name, int depth) {
        for (size_t i = 0; i < entries_.size(); ++i) {
            Entry& entry = entries_[i];
            if (entry.declaration->name != name) {
                continue;
            }
            if (entry.depth >= 0) {
                cycleStart_ = std::min(cycleStart_, entry.depth);
                return nullptr;
            }
            if (depth > kMaxDepth) {
                return nullptr;
            }
            compute(i, depth);
            return level_->own[i].valid ? &level_->own[i].value : nullptr;
        }
        return inherited_ ? inherited_->find(name) : nullptr;
    }

    std::shared_ptr<const CustomProperties> inherited_;
    std::shared_ptr<CustomProperties> level_;
    std::vector<Entry> entries_;
    int cycleStart_ = kNoCycle;
};

// A url() in a style sheet from a file is relative to that file, as in a
// browser, and not to the page: it becomes the file: URL of the place it names,
// which the computed value shows too. One that is no path (data:, unity:, #id,
// another scheme) stays as it is, and so does one from the root.
std::string urlOfSheet(const IAssetLoader& loader, const std::string& sheetPath, std::string_view url) {
    size_t begin = 0;
    size_t end = url.size();
    while (begin < end && (url[begin] == ' ' || url[begin] == '\t' || url[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (url[end - 1] == ' ' || url[end - 1] == '\t' || url[end - 1] == '\n')) {
        --end;
    }
    const std::string_view reference = url.substr(begin, end - begin);
    const auto isSchemeChar = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '-' ||
               c == '.';
    };
    size_t schemeEnd = 0;
    while (schemeEnd < reference.size() && isSchemeChar(reference[schemeEnd])) {
        ++schemeEnd;
    }
    const bool scheme = schemeEnd > 0 && schemeEnd < reference.size() && reference[schemeEnd] == ':' &&
                        ((reference[0] >= 'a' && reference[0] <= 'z') || (reference[0] >= 'A' && reference[0] <= 'Z'));
    if (reference.empty() || reference.front() == '#' || reference.front() == '/' || reference.front() == '\\' ||
        scheme) {
        return std::string(url);
    }
    const size_t suffixAt = reference.find_first_of("?#");
    const std::string_view suffix = suffixAt == std::string_view::npos ? std::string_view() : reference.substr(suffixAt);
    if (const std::optional<std::string> path = loader.resolve(sheetPath, reference)) {
        return FileAssetLoader::toFileUrl(*path) + std::string(suffix);
    }
    // Out of the UI root: written from the root it is refused as such, with
    // the place it went to in the message.
    const size_t slash = sheetPath.rfind('/');
    const std::string directory = slash == std::string::npos ? std::string() : sheetPath.substr(0, slash + 1);
    return FileAssetLoader::toFileUrl(directory) + std::string(reference);
}

} // namespace

std::string_view userAgentStyleSheet() { return kUserAgentCss; }

// --- RuleIndex ---------------------------------------------------------------

void StyleReach::add(const StyleReach& other) {
    self = self || other.self;
    below = below || other.below;
    siblings = std::max(siblings, other.siblings);
    belowSiblings = belowSiblings || other.belowSiblings;
}

StyleReach RuleIndex::reachOf(const dom::Element& element, const dom::AttributeChange& change) const {
    StyleReach reach;
    const auto look = [&reach](const std::unordered_map<Atom, StyleReach>& names, const Atom& name) {
        if (const auto it = names.find(name); it != names.end()) {
            reach.add(it->second);
        }
    };
    look(attributeReach_, change.name);
    if (change.oldClasses && !classReach_.empty()) {
        // Only the classes that were added or removed matter.
        const std::vector<Atom>& before = *change.oldClasses;
        const std::vector<Atom>& after = element.classList();
        const auto lookAtNew = [&](const std::vector<Atom>& names, const std::vector<Atom>& others) {
            for (const Atom& name : names) {
                if (std::find(others.begin(), others.end(), name) == others.end()) {
                    look(classReach_, name);
                }
            }
        };
        lookAtNew(before, after);
        lookAtNew(after, before);
    }
    if (change.oldId) {
        look(idReach_, *change.oldId);
        look(idReach_, element.id());
    }
    return reach;
}

namespace {

uint8_t statesOf(PseudoClass kind) {
    switch (kind) {
    case PseudoClass::Hover:
        return dom::Element::kStateHover;
    case PseudoClass::Active:
        return dom::Element::kStateActive;
    case PseudoClass::Focus:
        return dom::Element::kStateFocus;
    case PseudoClass::FocusWithin:
        return dom::Element::kStateFocus | dom::Element::kStateFocusWithin;
    case PseudoClass::FocusVisible:
        return dom::Element::kStateFocusVisible;
    case PseudoClass::PlaceholderShown:
        return dom::Element::kStatePlaceholder;
    default:
        return 0;
    }
}

} // namespace

bool RuleIndex::NamedCompound::canMatch(const dom::Element& element) const {
    return (tagName.empty() || tagName == element.tagName()) && (id.empty() || id == element.id()) &&
           std::all_of(classes.begin(), classes.end(), [&](const Atom& name) { return element.hasClass(name); });
}

StyleReach RuleIndex::reachOf(const dom::Element& element, uint8_t changedStates) const {
    StyleReach reach;
    for (const NamedCompound& compound : withStates_) {
        if ((compound.states & changedStates) != 0 && compound.canMatch(element)) {
            reach.add(compound.reach);
        }
    }
    return reach;
}

StyleReach RuleIndex::reachPast(const dom::Element& cameOrWent) const {
    StyleReach reach = pastPlus_;
    for (const NamedCompound& compound : beforeTilde_) {
        if (compound.canMatch(cameOrWent)) {
            reach.add(compound.reach);
        }
    }
    return reach;
}

void RuleIndex::note(const CompoundSelector& compound, const StyleReach& reach) {
    static const Atom disabledAttribute("disabled");
    static const Atom checkedAttribute("checked");
    static const Atom requiredAttribute("required");
    static const Atom readOnlyAttribute("readonly");
    static const Atom typeAttribute("type");
    static const Atom valueAttribute("value");
    static const Atom placeholderAttribute("placeholder");

    for (const Atom& name : compound.classes) {
        classReach_[name].add(reach);
    }
    if (!compound.id.empty()) {
        idReach_[compound.id].add(reach);
    }
    for (const AttributeSelector& attribute : compound.attributes) {
        attributeReach_[attribute.name].add(reach);
    }
    const auto place = [&](Placement change) { placements_[static_cast<size_t>(change)].add(reach); };
    uint8_t states = 0;
    for (const PseudoSelector& pseudo : compound.pseudos) {
        switch (pseudo.kind) {
        case PseudoClass::Disabled:
        case PseudoClass::Enabled:
            attributeReach_[disabledAttribute].add(reach);
            break;
        case PseudoClass::Checked:
            attributeReach_[checkedAttribute].add(reach);
            break;
        case PseudoClass::Required:
        case PseudoClass::Optional:
            attributeReach_[requiredAttribute].add(reach);
            break;
        case PseudoClass::ReadOnly:
        case PseudoClass::ReadWrite:
            for (const Atom& name : {readOnlyAttribute, disabledAttribute, typeAttribute}) {
                attributeReach_[name].add(reach);
            }
            break;
        case PseudoClass::PlaceholderShown:
            for (const Atom& name : {placeholderAttribute, valueAttribute, typeAttribute}) {
                attributeReach_[name].add(reach);
            }
            states |= statesOf(pseudo.kind);
            break;
        case PseudoClass::Root:
        case PseudoClass::Not:
        case PseudoClass::Is:
        case PseudoClass::Where:
        case PseudoClass::Unknown:
            break;
        case PseudoClass::FirstChild:
            place(Placement::First);
            break;
        case PseudoClass::LastChild:
            place(Placement::Last);
            break;
        case PseudoClass::OnlyChild:
            place(Placement::First);
            place(Placement::Last);
            break;
        case PseudoClass::FirstOfType:
            place(Placement::FirstOfType);
            break;
        case PseudoClass::LastOfType:
            place(Placement::LastOfType);
            break;
        case PseudoClass::OnlyOfType:
            place(Placement::FirstOfType);
            place(Placement::LastOfType);
            break;
        case PseudoClass::NthChild:
        case PseudoClass::NthOfType:
            place(Placement::FromStart);
            break;
        case PseudoClass::NthLastChild:
        case PseudoClass::NthLastOfType:
            place(Placement::FromEnd);
            break;
        case PseudoClass::Empty:
            place(Placement::Empty);
            break;
        case PseudoClass::Hover:
        case PseudoClass::Active:
        case PseudoClass::Focus:
        case PseudoClass::FocusWithin:
        case PseudoClass::FocusVisible:
            states |= statesOf(pseudo.kind);
            break;
        }
        // The last compound of a nested selector is tested on the same element
        // as the compound that holds it.
        for (const Selector& nested : pseudo.arguments) {
            note(nested, reach);
        }
    }
    if (states != 0) {
        withStates_.push_back(NamedCompound{compound.tagName, compound.id, compound.classes, states, reach});
    }
}

void RuleIndex::note(const Selector& selector, StyleReach reach) {
    for (size_t i = selector.compounds.size(); i-- > 0;) {
        const CompoundSelector& compound = selector.compounds[i];
        note(compound, reach);
        const bool subtree = reach.below || reach.belowSiblings;
        switch (compound.combinatorToLeft) {
        case Combinator::Descendant:
        case Combinator::Child:
            reach = StyleReach{false, true};
            break;
        case Combinator::NextSibling: {
            const int past = std::min(reach.siblings + 1, +StyleReach::kAll);
            reach = StyleReach{false, false, static_cast<uint8_t>(past), subtree};
            // Whoever comes between the two parts them, whatever its names are.
            pastPlus_.add(reach);
            break;
        }
        case Combinator::SubsequentSibling: {
            reach = StyleReach{false, false, StyleReach::kAll, subtree};
            const CompoundSelector& before = selector.compounds[i - 1];
            beforeTilde_.push_back(NamedCompound{before.tagName, before.id, before.classes, 0, reach});
            break;
        }
        case Combinator::None:
            break;
        }
    }
}

void AncestorNames::add(const dom::Element& element) {
    add(element.tagName());
    if (!element.id().empty()) {
        add(element.id());
    }
    for (const Atom& name : element.classList()) {
        add(name);
    }
}

RuleIndex::Entry RuleIndex::entryFor(const StyleRule& rule) {
    Entry entry{&rule};
    size_t count = 0;
    const auto ask = [&](const Atom& name) {
        if (!name.empty() && count < entry.above.size()) {
            entry.above[count++] = AncestorNames::bitOf(name);
        }
    };
    // The combinator to the right of a compound tells whether it is about an
    // ancestor. One of an earlier sibling is not; what is above that sibling is
    // above the element too.
    const auto forEachAbove = [&](auto&& visit) {
        const std::vector<CompoundSelector>& compounds = rule.selector.compounds;
        for (size_t i = 0; i + 1 < compounds.size(); ++i) {
            const Combinator combinator = compounds[i + 1].combinatorToLeft;
            if (combinator == Combinator::Descendant || combinator == Combinator::Child) {
                visit(compounds[i]);
            }
        }
    };
    // Tags last: every page has a <div> above everything.
    forEachAbove([&](const CompoundSelector& compound) {
        ask(compound.id);
        std::for_each(compound.classes.begin(), compound.classes.end(), ask);
    });
    forEachAbove([&](const CompoundSelector& compound) { ask(compound.tagName); });
    return entry;
}

void RuleIndex::add(const StyleRule& rule) {
    if (rule.selector.empty()) {
        return;
    }
    ++ruleCount_;
    note(rule.selector, StyleReach{true});
    const CompoundSelector& rightmost = rule.selector.rightmost();
    if (!rightmost.id.empty()) {
        byId_[rightmost.id].push_back(entryFor(rule));
        return;
    }
    if (!rightmost.classes.empty()) {
        byClass_[rightmost.classes.front()].push_back(entryFor(rule));
        return;
    }
    if (!rightmost.tagName.empty()) {
        byTag_[rightmost.tagName].push_back(entryFor(rule));
        return;
    }
    universal_.push_back(entryFor(rule));
}

void RuleIndex::clear() {
    byId_.clear();
    byClass_.clear();
    byTag_.clear();
    universal_.clear();
    ruleCount_ = 0;
    classReach_.clear();
    idReach_.clear();
    attributeReach_.clear();
    placements_ = {};
    withStates_.clear();
    beforeTilde_.clear();
    pastPlus_ = {};
}

void RuleIndex::collect(const dom::Element& element, const AncestorNames* above,
                        std::vector<const StyleRule*>& out) const {
    const auto take = [&](const Bucket& bucket) {
        for (const Entry& entry : bucket) {
            if (!above || (above->has(entry.above[0]) && above->has(entry.above[1]) && above->has(entry.above[2]))) {
                out.push_back(entry.rule);
            }
        }
    };
    if (!element.id().empty()) {
        if (const auto it = byId_.find(element.id()); it != byId_.end()) {
            take(it->second);
        }
    }
    for (const Atom& className : element.classList()) {
        if (const auto it = byClass_.find(className); it != byClass_.end()) {
            take(it->second);
        }
    }
    if (const auto it = byTag_.find(element.tagName()); it != byTag_.end()) {
        take(it->second);
    }
    take(universal_);
}

// --- StyleEngine ---------------------------------------------------------------

StyleEngine::StyleEngine(dom::Document& document) : document_(document) {
    userAgentSheet_ = parseStyleSheet(kUserAgentCss, Origin::UserAgent);
    document_.setMutationSink(this);
}

StyleEngine::~StyleEngine() {
    if (document_.mutationSink() == this) {
        document_.setMutationSink(nullptr);
    }
}

void StyleEngine::addStyleSheet(std::string_view css, Origin origin) {
    addedSheets_.push_back(parseSheet(css, origin, {}));
    loadFontFaces(addedSheets_.back());
    sheetsChanged();
}

void StyleEngine::clearAuthorStyleSheets() {
    documentSheets_.clear();
    addedSheets_.clear();
    warnings_.clear();
    sheetsChanged();
}

StyleSheet StyleEngine::parseSheet(std::string_view css, Origin origin, std::string_view source) {
    StyleSheet sheet = parseStyleSheet(css, origin, 0, source);
    for (const std::string& warning : sheet.warnings) {
        warn(warning);
    }
    return sheet;
}

void StyleEngine::warn(const std::string& message) {
    if (warnings_.size() < 64) {
        warnings_.push_back(message);
    }
    XGU_LOG_WARNING("css: %s", message.c_str());
}

void StyleEngine::sheetsChanged() {
    indexDirty_ = true;
    forceFullRecalc_ = true;
    reportedVariables_.clear();
    substituted_.clear();
    mediaResults_.clear();

    orderLayers();
    std::vector<std::pair<uint32_t, KeyframesRule>> found;
    for (const std::vector<StyleSheet>* sheets : {&documentSheets_, &addedSheets_}) {
        for (const StyleSheet& sheet : *sheets) {
            if (!mediaMatches(sheet.media)) {
                continue;
            }
            for (const KeyframesRule& rule : sheet.keyframes) {
                if (mediaMatches(rule.media)) {
                    found.emplace_back(layerOrderOf(sheet, rule.layer), rule);
                }
            }
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<KeyframesRule> keyframes;
    for (auto& [order, rule] : found) {
        keyframes.push_back(std::move(rule));
    }
    animator_.setKeyframes(std::move(keyframes));
}

uint32_t StyleEngine::layerOrderOf(const StyleSheet& sheet, uint32_t layer) {
    return layer == CascadeLayer::kNone ? kUnlayered : sheet.layers[layer].order;
}

void StyleEngine::orderLayers() {
    // All layers as a tree, in the order they are first named: a layer comes after
    // the one it is in. The first stands for what is in no layer.
    struct Node {
        std::string_view name;
        uint32_t outer = 0;
        std::vector<uint32_t> inner;
        uint32_t size = 1; // with all that is in it
        uint32_t next = 1; // the order of the next one inside it
    };
    std::vector<Node> tree(1);
    std::vector<std::pair<CascadeLayer*, uint32_t>> places;
    for (std::vector<StyleSheet>* sheets : {&documentSheets_, &addedSheets_}) {
        for (StyleSheet& sheet : *sheets) {
            if (sheet.layers.empty() || !mediaMatches(sheet.media)) {
                continue;
            }
            std::vector<uint32_t> nodes(sheet.layers.size(), 0);
            for (size_t i = 0; i < sheet.layers.size(); ++i) {
                CascadeLayer& layer = sheet.layers[i];
                if (!mediaMatches(layer.media)) {
                    continue; // nor does what is in it: that has the same @media around it
                }
                const uint32_t outer = layer.outer == CascadeLayer::kNone ? 0 : nodes[layer.outer];
                const std::vector<uint32_t>& inner = tree[outer].inner;
                const auto known = std::find_if(inner.begin(), inner.end(), [&](uint32_t node) {
                    return !layer.name.empty() && tree[node].name == layer.name;
                });
                if (known != inner.end()) {
                    nodes[i] = *known;
                } else {
                    nodes[i] = static_cast<uint32_t>(tree.size());
                    tree[outer].inner.push_back(nodes[i]);
                    tree.push_back(Node{layer.name, outer, {}});
                }
                places.emplace_back(&layer, nodes[i]);
            }
        }
    }
    // The rules right in a layer win over those in the layers inside it, so it comes
    // after all of these.
    for (size_t i = tree.size() - 1; i > 0; --i) {
        tree[tree[i].outer].size += tree[i].size;
    }
    for (size_t i = 1; i < tree.size(); ++i) {
        uint32_t& next = tree[tree[i].outer].next;
        tree[i].next = next;
        next += tree[i].size;
    }
    for (const auto& [layer, node] : places) {
        // `next` has moved past what is inside by now, and that is its own place.
        layer->order = tree[node].next;
    }
}

bool StyleEngine::mediaMatches(const std::shared_ptr<const MediaQueryList>& media) {
    if (!media) {
        return true;
    }
    for (const auto& [list, result] : mediaResults_) {
        if (list == media) {
            return result;
        }
    }
    const bool result = media->matches(media_);
    mediaResults_.emplace_back(media, result);
    return result;
}

void StyleEngine::reloadStyleSheets() {
    loadedFonts_.clear(); // the files may have changed since
    documentSheets_.clear();
    documentSheetKeys_.clear();
    collectDocumentSheets();
}

bool StyleEngine::sheetEnabled(const dom::Element& element) const {
    static const Atom disabledAttribute("disabled");
    return !element.hasAttribute(disabledAttribute);
}

std::shared_ptr<const MediaQueryList> StyleEngine::sheetMedia(const dom::Element& element) {
    static const Atom mediaAttribute("media");
    const std::string media = element.getAttributeOrEmpty(mediaAttribute);
    if (media.find_first_not_of(" \t\r\n\f") == std::string::npos) {
        return nullptr;
    }
    std::vector<std::string> problems;
    std::shared_ptr<const MediaQueryList> list = MediaQueryList::parse(media, &problems);
    if (!problems.empty() && reportedMedia_.insert(media).second) {
        for (const std::string& problem : problems) {
            warn("media=\"" + media + "\": " + problem);
        }
    }
    return list;
}

void StyleEngine::collectDocumentSheets() {
    static const Atom relAttribute("rel");
    static const Atom hrefAttribute("href");

    documentSheetsDirty_ = false;
    std::vector<StyleSheet> oldSheets = std::exchange(documentSheets_, {});
    std::vector<std::string> oldKeys = std::exchange(documentSheetKeys_, {});
    warnings_.clear();
    const auto keep = [&](const std::string& key) {
        const auto found = std::find(oldKeys.begin(), oldKeys.end(), key);
        if (found == oldKeys.end()) {
            return false;
        }
        found->clear(); // once: the page may hold the same text twice
        documentSheets_.push_back(std::move(oldSheets[static_cast<size_t>(found - oldKeys.begin())]));
        const std::vector<std::string>& known = documentSheets_.back().warnings;
        warnings_.insert(warnings_.end(), known.begin(), known.end());
        return true;
    };
    // `file` is the path of a sheet from a file, whose URLs are relative to it.
    const auto add = [&](std::string_view css, std::string_view source, const std::string* file) {
        documentSheets_.push_back(parseSheet(css, Origin::Author, source));
        if (const IAssetLoader* loader = document_.assetLoader(); file && loader) {
            rewriteUrls(documentSheets_.back(),
                        [&](std::string_view url) { return urlOfSheet(*loader, *file, url); });
        }
        loadFontFaces(documentSheets_.back());
    };
    const auto load = [&](const std::string& href) {
        if (isDataUrl(href)) {
            std::optional<DataUrl> data = parseDataUrl(href);
            if (!data) {
                XGU_LOG_ERROR("css: <link href=\"%s\"> is not a valid data: URL", describeDataUrl(href).c_str());
                return false;
            }
            add(data->bytes, "data:", nullptr);
            return true;
        }
        const IAssetLoader* loader = document_.assetLoader();
        if (!loader) {
            XGU_LOG_ERROR("css: <link href=\"%s\"> needs a UI root", href.c_str());
            return false;
        }
        const std::optional<std::string> resolved = loader->resolve(document_.url(), href);
        if (!resolved) {
            XGU_LOG_ERROR("css: <link href=\"%s\"> was rejected", href.c_str());
            return false;
        }
        const std::optional<std::string> contents = loader->read(*resolved);
        if (!contents) {
            XGU_LOG_ERROR("css: cannot read stylesheet \"%s\"", resolved->c_str());
            return false;
        }
        add(*contents, *resolved, &*resolved);
        return true;
    };
    int styleCount = 0;

    for (dom::Node* node = &document_; node; node = dom::nextInTreeOrder(node, &document_)) {
        if (!node->isElement()) {
            continue;
        }
        const auto& element = static_cast<const dom::Element&>(*node);
        std::string key;
        if (element.knownTag() == html::HtmlTag::Style) {
            ++styleCount;
            if (!sheetEnabled(element)) {
                continue;
            }
            std::string text = element.textContent();
            key = "<style>" + text;
            if (!keep(key)) {
                add(text, styleCount == 1 ? "<style>" : "<style #" + std::to_string(styleCount) + ">", nullptr);
            }
            documentSheets_.back().media = sheetMedia(element);
        } else if (element.knownTag() == html::HtmlTag::Link &&
                   Atom(element.getAttributeOrEmpty(relAttribute)).equalsIgnoringCase("stylesheet")) {
            const std::string href = element.getAttributeOrEmpty(hrefAttribute);
            if (href.empty() || !sheetEnabled(element)) {
                continue;
            }
            key = "<link>" + href;
            if (!keep(key) && !load(href)) {
                documentSheets_.emplace_back(); // an empty one, so that the error is logged once
            }
            documentSheets_.back().media = sheetMedia(element);
        } else {
            continue;
        }
        documentSheetKeys_.push_back(std::move(key));
    }
    if (warnings_.size() > 64) {
        warnings_.resize(64);
    }
    sheetsChanged();
}

void StyleEngine::loadFontFaces(const StyleSheet& sheet) {
    const IAssetLoader* loader = document_.assetLoader();
    bool added = false;
    for (const FontFaceRule& face : sheet.fontFaces) {
        bool loaded = false;
        for (const std::string& source : face.sources) {
            const bool data = isDataUrl(source);
            std::optional<std::string> path;
            if (data) {
                // A data: URL may be long: its hash and length stand for it.
                path = "data:" + std::to_string(std::hash<std::string_view>{}(source)) + ':' +
                       std::to_string(source.size());
            } else if (loader) {
                path = loader->resolve(document_.url(), source);
            }
            if (!path) {
                continue;
            }
            const std::string key = face.family + '|' + std::to_string(face.weight) +
                                    (face.italic ? "|italic|" : "|normal|") + *path;
            if (loadedFonts_.count(key) != 0) {
                loaded = true;
                break;
            }
            std::optional<std::string> bytes;
            if (!data) {
                bytes = loader->read(*path);
            } else if (std::optional<DataUrl> url = parseDataUrl(source)) {
                bytes = std::move(url->bytes);
            }
            if (!bytes) {
                continue;
            }
            text::FontManager::instance().registerFontFace(face.family, face.weight, face.italic, std::move(*bytes));
            loadedFonts_.insert(key);
            loaded = added = true;
            break;
        }
        if (!loaded) {
            XGU_LOG_ERROR("css: @font-face \"%s\": none of its files can be read", face.family.c_str());
        }
    }
    // Text that is already shaped used a fallback for the new family.
    if (dom::Element* root = document_.documentElement(); added && root && root->computedStyle()) {
        dom::forEachElement(*root, [](dom::Element& element) {
            element.markDirty(dom::kDirtyText);
            for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
                if (dom::Element* pseudo = element.shownPseudoElement(which)) {
                    pseudo->markDirty(dom::kDirtyText);
                }
            }
        });
    }
}

void StyleEngine::rebuildIndex() {
    index_.clear();
    uint32_t order = 0;
    const auto add = [&](StyleSheet& sheet) {
        const bool sheetMatches = mediaMatches(sheet.media);
        // The rules of one @media share their list.
        const MediaQueryList* last = nullptr;
        bool lastMatches = true;
        for (StyleRule& rule : sheet.rules) {
            rule.order = order++;
            rule.layerOrder = rule.origin == Origin::UserAgent ? 0 : layerOrderOf(sheet, rule.layer);
            if (rule.media.get() != last) {
                last = rule.media.get();
                lastMatches = mediaMatches(rule.media);
            }
            if (sheetMatches && (!last || lastMatches)) {
                index_.add(rule);
            }
        }
    };
    add(userAgentSheet_);
    for (StyleSheet& sheet : documentSheets_) {
        add(sheet);
    }
    for (StyleSheet& sheet : addedSheets_) {
        add(sheet);
    }
    indexDirty_ = false;
}

void StyleEngine::styleTextChanged(const dom::Node& node) {
    const dom::Node* owner = node.isElement() ? &node : node.parentNode();
    if (owner && owner->isConnected() && owner->isElement() &&
        static_cast<const dom::Element*>(owner)->knownTag() == html::HtmlTag::Style) {
        documentSheetsChanged();
    }
}

void StyleEngine::documentSheetsChanged() {
    documentSheetsDirty_ = true;
    // Nothing else may be dirty, and then no frame would come to notice this.
    if (dom::Element* root = document_.documentElement()) {
        root->markDirty(dom::kDirtyStyleSelf);
    }
}

void StyleEngine::invalidateAll() { forceFullRecalc_ = true; }

void StyleEngine::restyleFrom(dom::Element* first, uint8_t count, bool below) {
    if (count == StyleReach::kAll) {
        restyleSide(first, true, below);
        return;
    }
    dom::Element* element = first;
    for (unsigned left = count; element && left > 0; --left) {
        element->markDirty(below ? dom::kDirtyStyleSubtree : dom::kDirtyStyleSelf);
        element = element->nextElementSibling();
    }
}

void StyleEngine::restyleSide(dom::Element* from, bool after, bool below) {
    if (!from) {
        return;
    }
    MarkedSide& marked = after ? markedAfter_ : markedBefore_;
    const dom::Element* known = marked.from.get();
    if (known && (known->parentNode() != from->parentNode() || (below && !marked.below))) {
        known = nullptr;
    }
    if (known && (after ? known->indexInParent() <= from->indexInParent()
                        : known->indexInParent() >= from->indexInParent())) {
        return;
    }
    for (dom::Element* element = from; element && element != known;
         element = after ? element->nextElementSibling() : element->previousElementSibling()) {
        element->markDirty(below ? dom::kDirtyStyleSubtree : dom::kDirtyStyleSelf);
    }
    marked = MarkedSide{RefPtr<dom::Element>(from), below};
}

void StyleEngine::restyle(dom::Element& element, const StyleReach& reach) {
    if (reach.self || reach.below) {
        element.markDirty(reach.below ? dom::kDirtyStyleSubtree : dom::kDirtyStyleSelf);
    }
    if (reach.siblings != 0) {
        restyleFrom(element.nextElementSibling(), reach.siblings, reach.belowSiblings);
    }
}

void StyleEngine::placesChanged(const dom::Element& moved, dom::Element* previous, dom::Element* next) {
    if (next && !previous) {
        restyle(*next, index_.reachOf(Placement::First));
    }
    if (previous && !next) {
        restyle(*previous, index_.reachOf(Placement::Last));
    }
    // Of its tag, only the nearest can have become the first or the last, or have
    // stopped being it. A list that grows at its end must not restyle all of it.
    const auto nearestOfType = [&](dom::Element* from, Placement change, auto&& step) {
        const StyleReach reach = index_.reachOf(change);
        while (reach.any() && from && from->tagName() != moved.tagName()) {
            from = step(*from);
        }
        if (reach.any() && from) {
            restyle(*from, reach);
        }
    };
    nearestOfType(next, Placement::FirstOfType, [](dom::Element& element) { return element.nextElementSibling(); });
    nearestOfType(previous, Placement::LastOfType,
                  [](dom::Element& element) { return element.previousElementSibling(); });

    // Everything on one side has another number now. Where that decides about later
    // siblings too, those are on the same side, or all of them are marked.
    if (const StyleReach reach = index_.reachOf(Placement::FromStart); reach.any()) {
        restyleSide(next, true, reach.below || reach.belowSiblings);
    }
    if (const StyleReach reach = index_.reachOf(Placement::FromEnd); reach.any() && previous) {
        if (reach.siblings != 0) {
            restyleSide(previous->parentNode()->firstElementChild(), true, reach.below || reach.belowSiblings);
        } else {
            restyleSide(previous, false, reach.below);
        }
    }

    const StyleReach past = index_.reachPast(moved);
    restyleFrom(next, past.siblings, past.belowSiblings);
}

void StyleEngine::contentChanged(dom::Node& parent) {
    if (parent.isElement() && static_cast<dom::Element&>(parent).knownTag() == html::HtmlTag::Textarea) {
        // Its value, for as long as nobody typed or set another one.
        auto& textarea = static_cast<dom::Element&>(parent);
        restyle(textarea, index_.reachOf(textarea, dom::Element::kStatePlaceholder));
    }
    const StyleReach reach = index_.reachOf(Placement::Empty);
    if (!reach.any() || !parent.isElement()) {
        return;
    }
    // One change adds or takes at most one child, so with two left it was not
    // empty before either.
    int filled = 0;
    for (const dom::Node* child = parent.firstChild(); child; child = child->nextSibling()) {
        filled += child->isElement() ||
                  (child->isText() && !static_cast<const dom::CharacterData*>(child)->data().empty());
        if (filled == 2) {
            return;
        }
    }
    restyle(static_cast<dom::Element&>(parent), reach);
}

namespace {

bool holdsStyleSheet(dom::Node& subtree) {
    for (dom::Node* node = &subtree; node; node = dom::nextInTreeOrder(node, &subtree)) {
        if (node->isElement()) {
            const html::HtmlTag tag = static_cast<dom::Element*>(node)->knownTag();
            if (tag == html::HtmlTag::Style || tag == html::HtmlTag::Link) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

void StyleEngine::onNodeInserted(dom::Node& node) {
    if (node.isElement()) {
        // It may have been styled somewhere else, under other ancestors.
        node.markDirty(dom::kDirtyStyleSubtree);
    }
    if (dom::Node* parent = node.parentNode()) {
        if (node.isElement()) {
            placesChanged(static_cast<dom::Element&>(node), node.previousElementSibling(), node.nextElementSibling());
        }
        contentChanged(*parent);
        styleTextChanged(*parent);
    }
    if (node.isConnected() && holdsStyleSheet(node)) {
        documentSheetsChanged();
    }
}

void StyleEngine::onNodeRemoved(dom::Node& node, dom::Node& formerParent, dom::Node* formerNext) {
    // The whole subtree left, and the animator must not keep pointers into it.
    dom::forEachElement(node, [this](dom::Element& element) {
        animator_.forget(element);
        for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
            if (dom::Element* pseudo = element.pseudoElement(which)) {
                animator_.forget(*pseudo);
            }
        }
    });
    if (node.isElement()) {
        const auto elementOr = [](dom::Node* node, dom::Element* other) {
            return node && node->isElement() ? static_cast<dom::Element*>(node) : other;
        };
        dom::Node* formerPrevious = formerNext ? formerNext->previousSibling() : formerParent.lastChild();
        dom::Element* previous =
            elementOr(formerPrevious, formerPrevious ? formerPrevious->previousElementSibling() : nullptr);
        dom::Element* next = elementOr(formerNext, formerNext ? formerNext->nextElementSibling() : nullptr);
        // What is marked beside it stays marked without it.
        if (markedAfter_.from.get() == &node) {
            markedAfter_.from = next;
        }
        if (markedBefore_.from.get() == &node) {
            markedBefore_.from = previous;
        }
        placesChanged(static_cast<dom::Element&>(node), previous, next);
    }
    contentChanged(formerParent);
    styleTextChanged(formerParent);
    if ((formerParent.isConnected() || formerParent.isDocument()) && holdsStyleSheet(node)) {
        documentSheetsChanged();
    }
}

void StyleEngine::onTextChanged(dom::CharacterData& node) {
    styleTextChanged(node);
    if (node.isText() && node.parentNode()) {
        contentChanged(*node.parentNode());
    }
}

void StyleEngine::onAttributeChanged(dom::Element& element, const dom::AttributeChange& change) {
    static const Atom styleAttribute("style");
    static const Atom srcAttribute("src");
    static const Atom widthAttribute("width");
    static const Atom heightAttribute("height");

    if (change.name == styleAttribute) {
        element.markDirty(dom::kDirtyStyleSelf);
    }
    restyle(element, index_.reachOf(element, change));
    // A ::before or ::after that shows an attribute with attr().
    for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
        if (const dom::Element* pseudo = element.shownPseudoElement(which);
            pseudo && pseudo->computedStyle()->contentUsesAttr) {
            element.markDirty(dom::kDirtyStyleSelf);
        }
    }
    static const Atom disabledAttribute("disabled");
    static const Atom mediaAttribute("media");
    static const Atom hrefAttribute("href");
    static const Atom relAttribute("rel");
    const bool isLink = element.knownTag() == html::HtmlTag::Link;
    if ((isLink || element.knownTag() == html::HtmlTag::Style) && element.isConnected() &&
        (change.name == disabledAttribute || change.name == mediaAttribute ||
         (isLink && (change.name == hrefAttribute || change.name == relAttribute)))) {
        documentSheetsChanged();
    }
    // Attributes that change what the element shows, and not only through a rule.
    if (element.knownTag() == html::HtmlTag::Img) {
        if (change.name == widthAttribute || change.name == heightAttribute) {
            element.markDirty(dom::kDirtyStyleSelf);
        }
        if (change.name == srcAttribute || change.name == widthAttribute || change.name == heightAttribute) {
            element.markDirty(dom::kDirtyLayout | dom::kDirtyPaintSelf);
        }
    } else if (element.knownTag() == html::HtmlTag::Canvas) {
        if (change.name == widthAttribute || change.name == heightAttribute) {
            element.markDirty(dom::kDirtyLayout | dom::kDirtyPaintSelf);
        }
    } else if (element.isTextControl()) {
        element.markDirty(dom::kDirtyLayoutTree | dom::kDirtyPaintSelf);
    }
}

void StyleEngine::onStateChanged(dom::Element& element, uint8_t changed) {
    restyle(element, index_.reachOf(element, changed));
    // The caret and the selection follow the focus without any rule saying so.
    if ((changed & dom::Element::kStateFocus) && element.isTextControl()) {
        element.markDirty(dom::kDirtyPaintSelf);
    }
}

namespace {

// "64", "64px" and "50%" as HTML reads a width or height attribute.
std::optional<Length> parseDimension(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || (text.front() >= '\t' && text.front() <= '\r'))) {
        text.remove_prefix(1);
    }
    float value = 0.0f;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed);
    if (error != std::errc() || !std::isfinite(value) || value < 0.0f) {
        return std::nullopt;
    }
    const bool isPercent = end != text.data() + text.size() && *end == '%';
    return isPercent ? Length::percent(value) : Length::px(value);
}

bool setsContent(const DeclarationBlock& block) {
    return std::any_of(block.begin(), block.end(),
                       [](const Declaration& declaration) { return declaration.property == PropertyId::Content; });
}

// The size an <img> has been given in the markup, as declarations.
void addDimensions(const dom::Element& element, DeclarationBlock& out) {
    static const std::pair<PropertyId, Atom> attributes[] = {{PropertyId::Width, Atom("width")},
                                                             {PropertyId::Height, Atom("height")}};
    for (const auto& [property, name] : attributes) {
        const std::string* text = element.getAttribute(name);
        if (const std::optional<Length> length = text ? parseDimension(*text) : std::nullopt) {
            out.push_back(Declaration{property, CssValue::makeLength(*length), false, Atom()});
        }
    }
}

} // namespace

StyleEngine::CascadeContents StyleEngine::collectCascade(const dom::Element& element, const DeclarationBlock* extra,
                                                        PseudoElement pseudo) {
    candidates_.clear();
    matches_.clear();
    cascade_.clear();
    attributes_.clear();
    if (pseudo == PseudoElement::None) {
        pseudoContent_ = 0;
    }

    index_.collect(element, above_.empty() ? nullptr : &above_.back(), candidates_);
    for (const StyleRule* rule : candidates_) {
        const PseudoElement target = rule->selector.pseudoElement;
        if (target != pseudo) {
            // The element's own cascade finds out which of its pseudo-elements a
            // rule gives content: `*::before { box-sizing: border-box }` alone
            // makes none, and is in nearly every page.
            const auto bit = static_cast<uint8_t>(1u << static_cast<unsigned>(target));
            if (pseudo == PseudoElement::None && (pseudoContent_ & bit) == 0 && setsContent(*rule->declarations) &&
                matcher_.matchesOriginatingElement(element, rule->selector)) {
                pseudoContent_ |= bit;
            }
            continue;
        }
        if (matcher_.matchesOriginatingElement(element, rule->selector)) {
            matches_.push_back(Match{rule->layerOrder,
                                     (static_cast<uint64_t>(rule->selector.specificity) << 32) | rule->order, rule});
        }
    }
    std::sort(matches_.begin(), matches_.end(), [](const Match& a, const Match& b) {
        return a.layer != b.layer ? a.layer < b.layer : a.key < b.key;
    });

    // From the weakest to the strongest: the user agent's rules, the attributes that
    // stand for style, the author's rules layer by layer, the style attribute, the
    // keyframes of an animation, and then everything !important, where the layers
    // count the other way round and the user agent has the last word.
    CascadeContents contents;
    bool important = false;
    const auto add = [&](const Declaration& declaration) {
        contents.custom = contents.custom || declaration.property == PropertyId::Custom;
        contents.variables = contents.variables || (declaration.value.type == ValueType::Raw &&
                                                    declaration.property != PropertyId::Custom);
        cascade_.push_back(&declaration);
    };
    const auto addNormal = [&](const DeclarationBlock& block) {
        for (const Declaration& declaration : block) {
            if (declaration.important) {
                important = true;
            } else {
                add(declaration);
            }
        }
    };
    const auto addImportant = [&](const DeclarationBlock& block) {
        for (const Declaration& declaration : block) {
            if (declaration.important) {
                add(declaration);
            }
        }
    };
    const DeclarationBlock* inlineStyle = pseudo == PseudoElement::None ? element.inlineStyle() : nullptr;

    if (element.knownTag() == html::HtmlTag::Img && pseudo == PseudoElement::None) {
        addDimensions(element, attributes_);
    }
    const auto author = std::find_if(matches_.begin(), matches_.end(), [](const Match& match) {
        return match.rule->origin != Origin::UserAgent;
    });
    std::for_each(matches_.begin(), author, [&](const Match& match) { addNormal(*match.rule->declarations); });
    addNormal(attributes_);
    std::for_each(author, matches_.end(), [&](const Match& match) { addNormal(*match.rule->declarations); });
    if (inlineStyle) {
        addNormal(*inlineStyle);
    }
    if (extra) {
        for (const Declaration& declaration : *extra) {
            add(declaration);
        }
    }
    if (important) {
        for (auto end = matches_.end(); end != author;) {
            const auto begin = std::partition_point(author, end, [&](const Match& match) {
                return match.layer < std::prev(end)->layer;
            });
            std::for_each(begin, end, [&](const Match& match) { addImportant(*match.rule->declarations); });
            end = begin;
        }
        if (inlineStyle) {
            addImportant(*inlineStyle);
        }
        std::for_each(matches_.begin(), author, [&](const Match& match) { addImportant(*match.rule->declarations); });
    }
    return contents;
}

const StyleEngine::Substituted& StyleEngine::parseSubstituted(std::string_view name, const std::string& text) {
    std::string key;
    key.reserve(name.size() + 1 + text.size());
    key.append(name).push_back(':');
    key += text;
    if (const auto known = substituted_.find(key); known != substituted_.end()) {
        return known->second;
    }
    // Values that scripts animate through a variable are never the same again.
    constexpr size_t kMaxEntries = 4096;
    if (substituted_.size() >= kMaxEntries) {
        substituted_.clear();
    }
    Substituted entry;
    auto block = std::make_shared<DeclarationBlock>();
    std::vector<std::string> problems;
    parseDeclaration(name, text, *block, &problems);
    if (!problems.empty()) {
        entry.problem = std::move(problems.front());
    }
    entry.block = std::move(block);
    return substituted_.emplace(std::move(key), std::move(entry)).first->second;
}

void StyleEngine::substituteCascade(const ComputedStyle& style,
                                    std::vector<std::shared_ptr<const DeclarationBlock>>& storage) {
    const auto lookup = [&style](const Atom& name) { return style.customProperty(name); };
    // The longhands of one shorthand follow each other, so the last result is
    // usually the next one too.
    const Declaration* previous = nullptr;
    const DeclarationBlock* parsed = nullptr;

    for (const Declaration*& slot : cascade_) {
        const Declaration& raw = *slot;
        if (raw.value.type != ValueType::Raw || raw.property == PropertyId::Custom) {
            continue;
        }
        const bool sameShorthand = previous && !raw.name.empty() && previous->name == raw.name &&
                                   previous->value.text == raw.value.text;
        if (!sameShorthand) {
            const std::string_view name = raw.name.empty() ? propertyName(raw.property) : raw.name.view();
            std::string text;
            std::string missing;
            static const auto nothing = std::make_shared<const DeclarationBlock>();
            std::string problem;
            if (!substituteVariables(raw.value.text, lookup, text, &missing)) {
                problem = missing.empty() ? "the value is too long" : missing + " is not set";
                storage.push_back(nothing);
            } else {
                const Substituted& result = parseSubstituted(name, text);
                problem = result.problem;
                storage.push_back(result.block);
            }
            if (!problem.empty()) {
                const std::string what = std::string(name) + ": " + raw.value.text;
                if (reportedVariables_.insert(what).second) {
                    warn(what + ": " + problem);
                }
            }
            parsed = storage.back().get();
        }
        previous = &raw;

        const auto match = std::find_if(parsed->begin(), parsed->end(), [&raw](const Declaration& declaration) {
            return declaration.property == raw.property && declaration.value.type != ValueType::Raw;
        });
        if (match != parsed->end()) {
            slot = &*match;
            continue;
        }
        // Too late to fall back to a weaker rule: the property counts as unset.
        static const CssValue unset = CssValue::makeKeyword(Atom("unset"));
        storage.push_back(
            std::make_shared<const DeclarationBlock>(1, Declaration{raw.property, unset, false, Atom()}));
        slot = &storage.back()->front();
    }
}

RefPtr<ComputedStyle> StyleEngine::computeStyle(dom::Element& element, const ComputedStyle& parentStyle,
                                                const DeclarationBlock* extra, PseudoElement pseudo) {
    // 1. Everything starts at its initial value, except what is inherited.
    RefPtr<ComputedStyle> style = makeRef<ComputedStyle>();
    style->inheritFrom(parentStyle);

    // 2. The declarations that apply, in the order they win.
    const CascadeContents contents = collectCascade(element, extra, pseudo);
    std::vector<std::shared_ptr<const DeclarationBlock>> substituted; // keeps what cascade_ points to
    if (contents.custom) {
        const dom::Element* owner = pseudo == PseudoElement::None ? &element : element.pseudoElement(pseudo);
        const ComputedStyle* before = owner ? owner->computedStyle() : nullptr;
        style->customProperties = CustomPropertyResolver(cascade_, style->customProperties)
                                      .resolve(before ? before->customProperties : nullptr);
    }
    if (contents.variables) {
        substituteCascade(*style, substituted);
    }

    // 3. font-size and color come first, wherever they stand: every em depends on
    // the one and every currentcolor on the other.
    LengthContext context = lengthContext_;
    context.fontSize = parentStyle.fontSize;
    for (const Declaration* declaration : cascade_) {
        const PropertyId property = declaration->property;
        if (property != PropertyId::FontSize && property != PropertyId::Color) {
            continue;
        }
        const CssValue& value = declaration->value;
        if (const GlobalKeyword global = globalKeyword(property, value); global != GlobalKeyword::None) {
            copyProperty(property, global == GlobalKeyword::Inherit ? parentStyle : ComputedStyle::initial(), *style);
        } else if (property == PropertyId::Color) {
            // The only keyword left is currentcolor, which here is the parent's.
            style->color = value.isColor() ? value.color : parentStyle.color;
        } else if (containsCalc(value)) {
            // A percentage in a calc() is one of the parent's font size.
            const Length length = resolveCalc(value, context).length;
            style->fontSize = resolveAgainst(length, parentStyle.fontSize, context);
        } else if (value.isLength()) {
            style->fontSize = value.length.isPercent() ? parentStyle.fontSize * value.length.value / 100.0f
                                                       : resolveLength(value.length, context, style->fontSize);
        }
    }
    style->fontSize = std::max(1.0f, style->fontSize);
    context.fontSize = style->fontSize;
    style->borderWidth.fill(kMediumBorder);
    style->borderColor.fill(style->color);
    style->textDecorationColor = style->color;
    style->outlineWidth = kMediumBorder;
    style->outlineColor = style->color;

    const auto resolvePx = [&](const Length& length, float fallback = 0.0f) {
        return resolveLength(length, context, fallback);
    };

    // 4. Everything else; later declarations win.
    TimingParts timing;
    BackgroundParts backgrounds;
    for (const Declaration* declaration : cascade_) {
        const PropertyId property = declaration->property;
        if (property == PropertyId::FontSize || property == PropertyId::Color || property == PropertyId::Custom) {
            continue;
        }
        if (const GlobalKeyword global = globalKeyword(property, declaration->value); global != GlobalKeyword::None) {
            if (TimingParts::covers(property)) {
                timing.set(property, nullptr);
            }
            if (BackgroundParts::covers(property)) {
                backgrounds[property].reset();
            }
            if (global == GlobalKeyword::Inherit) {
                copyProperty(property, parentStyle, *style);
                explicitInherit_ = explicitInherit_ || !propertyIsInherited(property);
            } else {
                copyProperty(property, ComputedStyle::initial(), *style);
                setDependentInitial(property, *style);
            }
            continue;
        }
        CssValue resolved;
        if (containsCalc(declaration->value)) {
            resolved = resolveCalc(declaration->value, context);
            if ((declaration->value.isCalc() || isMinMax(declaration->value)) && !allowsNegative(property) &&
                !resolved.length.isMixed()) {
                resolved.length.value = std::max(0.0f, resolved.length.value);
            }
        }
        const CssValue& value = resolved.valid() ? resolved : declaration->value;

        switch (property) {
        case PropertyId::Display:
            style->display = toDisplay(value);
            break;
        case PropertyId::Position:
            style->position = toPosition(value);
            break;
        case PropertyId::Top:
            style->inset[kTop] = value.length;
            break;
        case PropertyId::Right:
            style->inset[kRight] = value.length;
            break;
        case PropertyId::Bottom:
            style->inset[kBottom] = value.length;
            break;
        case PropertyId::Left:
            style->inset[kLeft] = value.length;
            break;
        case PropertyId::ZIndex:
            if (keywordIs(value, "auto")) {
                style->zIndexAuto = true;
                style->zIndex = 0;
            } else {
                style->zIndexAuto = false;
                // 2147483647, the z-index of everything that has to be on top, is
                // rounded up by a float and would come out negative.
                style->zIndex = static_cast<int>(std::clamp(value.length.value, -2147483648.0f, 2147483520.0f));
            }
            break;
        case PropertyId::Width:
            style->width = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::Height:
            style->height = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::MinWidth:
            style->minWidth = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::MinHeight:
            style->minHeight = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::MaxWidth:
            style->maxWidth = value.isKeyword() ? Length::none() : value.length;
            break;
        case PropertyId::MaxHeight:
            style->maxHeight = value.isKeyword() ? Length::none() : value.length;
            break;
        case PropertyId::MarginTop:
        case PropertyId::MarginRight:
        case PropertyId::MarginBottom:
        case PropertyId::MarginLeft: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::MarginTop);
            style->margin[side] = value.isKeyword() ? Length::automatic() : value.length;
            break;
        }
        case PropertyId::PaddingTop:
        case PropertyId::PaddingRight:
        case PropertyId::PaddingBottom:
        case PropertyId::PaddingLeft: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::PaddingTop);
            style->padding[side] = value.length;
            break;
        }
        case PropertyId::BorderTopWidth:
        case PropertyId::BorderRightWidth:
        case PropertyId::BorderBottomWidth:
        case PropertyId::BorderLeftWidth: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopWidth);
            style->borderWidth[side] = std::max(0.0f, resolvePx(value.length));
            break;
        }
        case PropertyId::BorderTopStyle:
        case PropertyId::BorderRightStyle:
        case PropertyId::BorderBottomStyle:
        case PropertyId::BorderLeftStyle: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopStyle);
            style->borderStyle[side] = toBorderStyle(value);
            break;
        }
        case PropertyId::BorderTopColor:
        case PropertyId::BorderRightColor:
        case PropertyId::BorderBottomColor:
        case PropertyId::BorderLeftColor: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopColor);
            style->borderColor[side] = value.isColor() ? value.color : style->color;
            break;
        }
        case PropertyId::OutlineWidth:
            style->outlineWidth = std::max(0.0f, resolvePx(value.length));
            break;
        case PropertyId::OutlineStyle:
            style->outlineStyle = toBorderStyle(value);
            break;
        case PropertyId::OutlineColor:
            style->outlineColor = value.isColor() ? value.color : style->color;
            break;
        case PropertyId::OutlineOffset:
            style->outlineOffset = resolvePx(value.length);
            break;
        case PropertyId::BorderTopLeftRadius:
        case PropertyId::BorderTopRightRadius:
        case PropertyId::BorderBottomRightRadius:
        case PropertyId::BorderBottomLeftRadius: {
            const size_t corner =
                static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopLeftRadius);
            style->borderRadius[corner] = value.length;
            break;
        }
        case PropertyId::BoxSizing:
            style->boxSizing = keywordIs(value, "border-box") ? BoxSizing::BorderBox : BoxSizing::ContentBox;
            break;
        case PropertyId::AspectRatio:
            style->aspectRatio = value.isLength() ? value.length.value : 0.0f;
            break;
        case PropertyId::OverflowX:
            style->overflowX = toOverflow(value);
            break;
        case PropertyId::OverflowY:
            style->overflowY = toOverflow(value);
            break;
        case PropertyId::VerticalAlign:
            style->verticalAlign = toVerticalAlign(value);
            break;

        case PropertyId::FlexDirection:
            style->flexDirection = toFlexDirection(value);
            break;
        case PropertyId::FlexWrap:
            style->flexWrap = keywordIs(value, "wrap")          ? FlexWrap::Wrap
                              : keywordIs(value, "wrap-reverse") ? FlexWrap::WrapReverse
                                                                 : FlexWrap::NoWrap;
            break;
        case PropertyId::JustifyContent:
            style->justifyContent = toJustify(value);
            break;
        case PropertyId::AlignItems:
            style->alignItems = toAlign(value);
            break;
        case PropertyId::AlignSelf:
            style->alignSelf = toAlign(value);
            break;
        case PropertyId::AlignContent:
            style->alignContent = toAlign(value);
            break;
        case PropertyId::FlexGrow:
            style->flexGrow = value.length.value;
            break;
        case PropertyId::FlexShrink:
            style->flexShrink = value.length.value;
            break;
        case PropertyId::FlexBasis:
            style->flexBasis = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::RowGap:
            style->rowGap = value.length;
            break;
        case PropertyId::ColumnGap:
            style->columnGap = value.length;
            break;
        case PropertyId::JustifyItems:
            style->justifyItems = toAlign(value);
            break;
        case PropertyId::JustifySelf:
            style->justifySelf = toAlign(value);
            break;
        case PropertyId::GridTemplateColumns:
            parseGridTrackList(value.items, writable(style->grid).columns);
            break;
        case PropertyId::GridTemplateRows:
            parseGridTrackList(value.items, writable(style->grid).rows);
            break;
        case PropertyId::GridTemplateAreas:
            parseGridAreas(value.items, writable(style->grid).areas);
            break;
        case PropertyId::GridAutoColumns:
            parseGridTrackSizes(value.items, writable(style->grid).autoColumns);
            break;
        case PropertyId::GridAutoRows:
            parseGridTrackSizes(value.items, writable(style->grid).autoRows);
            break;
        case PropertyId::GridAutoFlow: {
            GridContainerStyle& grid = writable(style->grid);
            grid.columnFlow = std::any_of(value.items.begin(), value.items.end(),
                                          [](const CssValue& item) { return keywordIs(item, "column"); });
            grid.dense = std::any_of(value.items.begin(), value.items.end(),
                                     [](const CssValue& item) { return keywordIs(item, "dense"); });
            break;
        }
        case PropertyId::GridColumnStart:
            parseGridLine(value.items, writable(style->gridPlacement).columnStart);
            break;
        case PropertyId::GridColumnEnd:
            parseGridLine(value.items, writable(style->gridPlacement).columnEnd);
            break;
        case PropertyId::GridRowStart:
            parseGridLine(value.items, writable(style->gridPlacement).rowStart);
            break;
        case PropertyId::GridRowEnd:
            parseGridLine(value.items, writable(style->gridPlacement).rowEnd);
            break;

        case PropertyId::BackgroundColor:
            style->backgroundColor = value.isColor() ? value.color : style->color;
            break;
        case PropertyId::Transition:
        case PropertyId::TransitionProperty:
        case PropertyId::TransitionDuration:
        case PropertyId::TransitionTimingFunction:
        case PropertyId::TransitionDelay:
        case PropertyId::Animation:
        case PropertyId::AnimationName:
        case PropertyId::AnimationDuration:
        case PropertyId::AnimationTimingFunction:
        case PropertyId::AnimationDelay:
        case PropertyId::AnimationIterationCount:
        case PropertyId::AnimationDirection:
        case PropertyId::AnimationFillMode:
            timing.set(property, &declaration->value);
            break;
        case PropertyId::BackgroundImage:
        case PropertyId::BackgroundSize:
        case PropertyId::BackgroundPosition:
        case PropertyId::BackgroundRepeat:
            backgrounds[property] = value;
            break;
        case PropertyId::MaskImage:
            style->mask.image = value.type == ValueType::Url ? value.text : std::string();
            style->mask.gradient = value.type == ValueType::Function ? toGradient(value, *style, context) : Gradient{};
            break;
        case PropertyId::MaskRepeat:
            style->mask.repeat = toBackgroundRepeat(value);
            break;
        case PropertyId::ClipPath:
            style->clipPath = toClipPath(value, context);
            break;
        case PropertyId::Filter:
            style->filter = toFilter(value, context, style->color); // empty for `none`
            break;
        case PropertyId::BackdropFilter:
            style->backdropFilter = toFilter(value, context, style->color);
            break;
        case PropertyId::ObjectFit:
            style->objectFit = toObjectFit(value);
            break;
        case PropertyId::MaskSize:
            style->mask.size = toBackgroundSize(value);
            break;
        case PropertyId::MaskPosition:
            style->mask.position = {value.items[0].length, value.items[1].length};
            break;
        case PropertyId::Opacity:
            style->opacity = std::clamp(value.length.value, 0.0f, 1.0f);
            break;
        case PropertyId::BoxShadow:
            style->boxShadow = toBoxShadows(value, context, style->color); // empty for `none`
            break;
        case PropertyId::TextShadow:
            style->textShadow = keywordIs(value, "none") ? std::vector<TextShadow>() : toTextShadows(value, context);
            break;
        case PropertyId::Visibility:
            style->visibility = keywordIs(value, "hidden")     ? Visibility::Hidden
                                : keywordIs(value, "collapse") ? Visibility::Collapse
                                                               : Visibility::Visible;
            break;
        case PropertyId::Transform:
            style->transformOperations = toTransform(value, context); // empty for `none`
            style->transform = composeTransform(style->transformOperations);
            break;
        case PropertyId::TransformOrigin:
            style->transformOrigin = {value.items[0].length, value.items[1].length};
            break;
        case PropertyId::PointerEvents:
            style->pointerEvents = keywordIs(value, "none") ? PointerEvents::None : PointerEvents::Auto;
            break;
        case PropertyId::Cursor:
            style->cursor = value.keyword;
            break;
        case PropertyId::Content:
            style->contentText.clear();
            style->contentUsesAttr = false;
            if (value.type != ValueType::List) {
                style->content = keywordIs(value, "none") ? ContentKind::None : ContentKind::Normal;
                break;
            }
            style->content = ContentKind::Text;
            for (const CssValue& item : value.items) {
                if (item.type == ValueType::String) {
                    style->contentText += item.text;
                    continue;
                }
                // attr(): computeStyle gets the element of a pseudo-element.
                style->contentUsesAttr = true;
                if (const std::string* text = element.getAttribute(item.items.front().keyword)) {
                    style->contentText += *text;
                }
            }
            break;
        case PropertyId::ScrollbarWidth:
            style->scrollbarWidth = keywordIs(value, "none")   ? ScrollbarWidth::None
                                    : keywordIs(value, "thin") ? ScrollbarWidth::Thin
                                                               : ScrollbarWidth::Auto;
            break;
        case PropertyId::ScrollbarColor:
            style->scrollbarColorAuto = value.type != ValueType::List || value.items.size() != 2;
            if (!style->scrollbarColorAuto) {
                // currentcolor is the element's own, and inherited as that colour.
                style->scrollbarThumbColor = value.items[0].isColor() ? value.items[0].color : style->color;
                style->scrollbarTrackColor = value.items[1].isColor() ? value.items[1].color : style->color;
            }
            break;

        case PropertyId::FontFamily:
            style->fontFamily = toFontFamilies(value);
            break;
        case PropertyId::FontWeight:
            style->fontWeight = static_cast<int>(std::clamp(value.length.value, 1.0f, 1000.0f));
            break;
        case PropertyId::FontStyle:
            style->fontStyle = keywordIs(value, "italic")    ? FontStyle::Italic
                               : keywordIs(value, "oblique") ? FontStyle::Oblique
                                                             : FontStyle::Normal;
            break;
        case PropertyId::LineHeight:
            style->lineHeightFactor = 0.0f;
            if (keywordIs(value, "normal")) {
                style->lineHeight = -1.0f;
            } else if (value.length.unit == LengthUnit::Number) {
                style->lineHeightFactor = value.length.value;
                style->lineHeight = 0.0f; // the factor decides, see below
            } else if (value.length.isRelative()) {
                style->lineHeight = resolveAgainst(value.length, style->fontSize, context);
            } else {
                style->lineHeight = resolvePx(value.length, style->fontSize * 1.2f);
            }
            break;
        case PropertyId::LetterSpacing:
            style->letterSpacing = resolvePx(value.length);
            break;
        case PropertyId::TextAlign:
            style->textAlign = toTextAlign(value);
            break;
        case PropertyId::TextDecorationLine: {
            uint8_t lines = kDecorationNone;
            const auto apply = [&](const CssValue& item) {
                if (keywordIs(item, "underline")) lines |= kDecorationUnderline;
                if (keywordIs(item, "overline")) lines |= kDecorationOverline;
                if (keywordIs(item, "line-through")) lines |= kDecorationLineThrough;
            };
            if (value.type == ValueType::List) {
                for (const CssValue& item : value.items) {
                    apply(item);
                }
            } else {
                apply(value);
            }
            style->textDecorationLine = lines;
            break;
        }
        case PropertyId::TextDecorationColor:
            style->textDecorationColor = value.isColor() ? value.color : style->color;
            break;
        case PropertyId::TextTransform:
            style->textTransform = keywordIs(value, "uppercase")    ? TextTransform::Uppercase
                                   : keywordIs(value, "lowercase")  ? TextTransform::Lowercase
                                   : keywordIs(value, "capitalize") ? TextTransform::Capitalize
                                                                    : TextTransform::None;
            break;
        case PropertyId::WhiteSpace:
            style->whiteSpace = toWhiteSpace(value);
            break;
        case PropertyId::TextOverflow:
            style->textOverflow = keywordIs(value, "ellipsis") ? TextOverflow::Ellipsis : TextOverflow::Clip;
            break;

        case PropertyId::FontSize:
        case PropertyId::Color:
        case PropertyId::Custom:
        case PropertyId::Invalid:
        case PropertyId::Count:
            break;
        }
    }

    // 5. Used values that depend on other properties.
    if (backgrounds.any()) {
        applyBackgrounds(*style, backgrounds, context);
    }
    if (timing.any(PropertyId::Transition, PropertyId::TransitionDelay)) {
        style->transitions = toTransitions(timing);
    }
    if (timing.any(PropertyId::Animation, PropertyId::AnimationFillMode)) {
        style->animation = toAnimation(timing);
    }
    if (style->lineHeightFactor > 0.0f) {
        style->lineHeight = style->lineHeightFactor * style->fontSize;
    }
    for (size_t side = 0; side < 4; ++side) {
        if (style->borderStyle[side] == BorderStyle::None || style->borderStyle[side] == BorderStyle::Hidden) {
            style->borderWidth[side] = 0.0f;
        }
    }
    if (style->outlineStyle == BorderStyle::None) {
        style->outlineWidth = 0.0f;
    }
    // Absolutely positioned and floated boxes are blockified.
    if (style->position == PositionType::Absolute || style->position == PositionType::Fixed) {
        if (style->display == Display::Inline || style->display == Display::InlineBlock) {
            style->display = Display::Block;
        } else if (style->display == Display::InlineFlex) {
            style->display = Display::Flex;
        } else if (style->display == Display::InlineGrid) {
            style->display = Display::Grid;
        }
    }
    return style;
}

RefPtr<ComputedStyle> StyleEngine::styleOnDemand(dom::Element& element) {
    if (element.computedStyle()) {
        return element.computedStyleRef();
    }
    if (element.isPseudoElement()) {
        // One that shows nothing: getComputedStyle(element, "::before") still has an answer.
        dom::Element* host = element.pseudoHost();
        if (!host) {
            return nullptr;
        }
        const RefPtr<ComputedStyle> above = styleOnDemand(*host);
        return computeStyle(*host, above ? *above : ComputedStyle::initial(), nullptr, element.pseudoKind());
    }
    dom::Element* parent = element.parentElement();
    const RefPtr<ComputedStyle> above = parent ? styleOnDemand(*parent) : nullptr;
    return computeStyle(element, above ? *above : ComputedStyle::initial());
}

bool StyleEngine::noteStyleChange(dom::Element& element, const ComputedStyle& previous, const ComputedStyle& next) {
    const ComputedStyle::Diff difference = ComputedStyle::diff(previous, next);
    uint16_t bits = dom::kDirtyNone;
    if (difference.boxes) {
        // Whether and how the element takes part in its parent's layout
        // changed, so it is the parent's boxes that are out of date.
        if (dom::Node* parent = element.parentNode()) {
            parent->markDirty(dom::kDirtyLayoutTree);
        }
    }
    if (difference.layout) {
        bits |= dom::kDirtyLayout;
    }
    if (difference.text) {
        bits |= dom::kDirtyText;
    }
    if (difference.paint) {
        bits |= dom::kDirtyPaintSelf;
    }
    if (difference.paintSubtree) {
        bits |= dom::kDirtyPaintChildren;
    }
    if (bits != dom::kDirtyNone) {
        element.markDirty(bits);
    }
    return difference.inheritedChanged || (explicitInherit_ && difference.any());
}

void StyleEngine::recalcPseudoElements(dom::Element& element, std::optional<uint8_t> withContent, bool inherited) {
    for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
        dom::Element* pseudo = element.pseudoElement(which);
        const uint16_t dirty = pseudo ? pseudo->dirtyBits() & dom::kDirtyStyleMask : 0;
        if (pseudo) {
            pseudo->clearDirty(dom::kDirtyStyleMask);
        }
        const bool hasContent = withContent ? (*withContent & (1u << static_cast<unsigned>(which))) != 0
                                            : pseudo && pseudo->computedStyle();
        if (!hasContent) {
            hidePseudoElement(element, pseudo);
            continue;
        }
        const bool cascade = withContent || inherited || (dirty & ~dom::kDirtyStyleClock) != 0;
        if (!cascade && dirty == 0) {
            continue;
        }
        const ComputedStyle& elementStyle = *element.computedStyle();
        const auto resolve = [this, &element, &elementStyle, which](const DeclarationBlock* extra) {
            return computeStyle(element, elementStyle, extra, which);
        };
        RefPtr<ComputedStyle> computed = cascade ? resolve(nullptr) : animator_.tick(*pseudo, resolve);
        if (cascade && computed->generatesPseudoBox()) {
            computed = animator_.apply(element.ensurePseudoElement(which), std::move(computed), resolve);
        }
        pseudo = element.pseudoElement(which);
        if (!computed->generatesPseudoBox()) {
            hidePseudoElement(element, pseudo);
            continue;
        }
        if (const ComputedStyle* previous = pseudo->computedStyle()) {
            noteStyleChange(*pseudo, *previous, *computed);
        } else {
            element.markDirty(dom::kDirtyLayoutTree); // it has a box from now on
        }
        pseudo->setGeneratedText(computed->contentText);
        pseudo->setComputedStyle(std::move(computed));
    }
}

void StyleEngine::hidePseudoElement(dom::Element& element, dom::Element* pseudo) {
    if (!pseudo || !pseudo->computedStyle()) {
        return;
    }
    animator_.forget(*pseudo);
    pseudo->setComputedStyle(nullptr);
    element.markDirty(dom::kDirtyLayoutTree);
}

void StyleEngine::dropPseudoElements(dom::Element& element) {
    for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
        if (dom::Element* pseudo = element.pseudoElement(which)) {
            pseudo->clearDirty(dom::kDirtyStyleMask);
            animator_.forget(*pseudo);
            pseudo->setComputedStyle(nullptr);
        }
    }
}

void StyleEngine::dropStylesBelow(dom::Element& element) {
    dropPseudoElements(element);
    for (dom::Node* child = element.firstChild(); child; child = child->nextSibling()) {
        if (!child->isElement()) {
            continue;
        }
        auto& descendant = static_cast<dom::Element&>(*child);
        // Without a style nothing below it has one, unless an element that did was
        // moved in here, and that left its flag on the way down.
        const bool holdsStyles =
            descendant.computedStyle() || (descendant.dirtyBits() & dom::kDirtyStyleChildren) != 0;
        descendant.clearDirty(dom::kDirtyStyleMask);
        if (!holdsStyles) {
            continue;
        }
        animator_.forget(descendant);
        descendant.setComputedStyle(nullptr);
        dropStylesBelow(descendant);
    }
}

void StyleEngine::recalcSubtree(dom::Element& element, const ComputedStyle& parentStyle, Recalc recalc) {
    const uint16_t dirty = element.dirtyBits();
    const bool subtree = recalc == Recalc::Subtree || (dirty & dom::kDirtyStyleSubtree) != 0;
    const bool self = subtree || recalc == Recalc::Self || (dirty & dom::kDirtyStyleSelf) != 0 ||
                      !element.computedStyle();
    if (!self && (dirty & (dom::kDirtyStyleChildren | dom::kDirtyStyleClock)) == 0) {
        return;
    }
    element.clearDirty(dom::kDirtyStyleMask);

    Recalc forChildren = subtree ? Recalc::Subtree : Recalc::IfDirty;
    std::optional<uint8_t> withContent;
    bool inherited = false; // a value that what is below takes over is another one
    const auto resolve = [this, &element, &parentStyle](const DeclarationBlock* extra) {
        return computeStyle(element, parentStyle, extra);
    };
    if (self) {
        RefPtr<ComputedStyle> computed = computeStyle(element, parentStyle);
        if (depth_ > kMaxDepth && !computed->isDisplayNone()) {
            computed->display = Display::None;
            if (!reportedDepth_) {
                reportedDepth_ = true;
                XGU_LOG_WARNING("css: <%s> is nested more than %u deep; elements from there on are not shown",
                                element.tagName().string().c_str(), kMaxDepth);
            }
        }
        if (computed->isDisplayNone()) {
            // Nothing that is not shown animates; showing it again starts over.
            animator_.forget(element);
        } else {
            // Transitions and animations turn the cascade's result into what is
            // actually shown this frame.
            computed = animator_.apply(element, std::move(computed), resolve);
        }
        withContent = pseudoContent_;
        if (const ComputedStyle* previous = element.computedStyle()) {
            inherited = noteStyleChange(element, *previous, *computed);
        }
        element.setComputedStyle(std::move(computed));
    } else if (dirty & dom::kDirtyStyleClock) {
        RefPtr<ComputedStyle> computed = animator_.tick(element, resolve);
        inherited = noteStyleChange(element, *element.computedStyle(), *computed);
        element.setComputedStyle(std::move(computed));
    }
    if (inherited && forChildren == Recalc::IfDirty) {
        forChildren = Recalc::Self;
    }

    // The children of an element that is not displayed have no boxes, and most
    // of a game's screens are hidden most of the time: styling them is put off
    // until they are shown.
    if (element.computedStyle()->isDisplayNone()) {
        dropStylesBelow(element);
        return;
    }
    recalcPseudoElements(element, withContent, inherited);
    dom::Element* child = element.firstElementChild();
    if (!child) {
        return;
    }
    const ComputedStyle& style = *element.computedStyle();
    ++depth_;
    above_.push_back(above_.back());
    above_.back().add(element);
    for (; child; child = child->nextElementSibling()) {
        recalcSubtree(*child, style, forChildren);
    }
    above_.pop_back();
    --depth_;
}

void StyleEngine::recalcStyles(float viewportWidth, float viewportHeight, double timeSeconds,
                               float devicePixelRatio) {
    markedAfter_ = {};
    markedBefore_ = {};
    const bool clockMoved = timeSeconds != animator_.time();
    animator_.setTime(timeSeconds);
    animator_.dropEvents(); // nobody asked for the previous ones
    if (const MediaEnvironment media{viewportWidth, viewportHeight, devicePixelRatio > 0.0f ? devicePixelRatio : 1.0f};
        media != media_) {
        media_ = media;
        // Only a list whose answer changed makes other rules count.
        for (const auto& [list, result] : mediaResults_) {
            if (list->matches(media_) != result) {
                sheetsChanged();
                break;
            }
        }
    }
    if (documentSheetsDirty_) {
        collectDocumentSheets();
    }
    if (indexDirty_) {
        rebuildIndex();
    }
    matcher_ = SelectorMatcher(document_.elementStateProvider());

    dom::Element* root = document_.documentElement();
    if (!root) {
        return;
    }

    if (lengthContext_.viewportWidth != viewportWidth || lengthContext_.viewportHeight != viewportHeight) {
        // vw and vh are already pixels in a computed style (font sizes, shadows,
        // transforms), so a resize has to compute them again.
        lengthContext_.viewportWidth = viewportWidth;
        lengthContext_.viewportHeight = viewportHeight;
        forceFullRecalc_ = true;
    }

    // An element with something running gets a new style every frame, even when
    // nothing else touched it. Marking it lets the walk below go straight there.
    if (clockMoved) {
        animator_.forEachRunning([](dom::Element& element) { element.markDirty(dom::kDirtyStyleClock); });
    }

    bool force = forceFullRecalc_;
    if (force || (root->dirtyBits() & (dom::kDirtyStyleSelf | dom::kDirtyStyleSubtree)) != 0 ||
        !root->computedStyle()) {
        // rem is the root's font size, so that has to be known before anything
        // below is computed, and everything may depend on it.
        lengthContext_.fontSize = ComputedStyle::initial().fontSize;
        const float before = lengthContext_.rootFontSize;
        lengthContext_.rootFontSize = ComputedStyle::initial().fontSize;
        lengthContext_.rootFontSize = computeStyle(*root, ComputedStyle::initial())->fontSize;
        force = force || lengthContext_.rootFontSize != before;
    }

    above_.assign(1, AncestorNames());
    recalcSubtree(*root, ComputedStyle::initial(), force ? Recalc::Subtree : Recalc::IfDirty);
    above_.clear();
    document_.clearDirty(dom::kDirtyStyleMask);
    forceFullRecalc_ = false;
}

const ComputedStyle* StyleEngine::styleFor(const dom::Element& element) const { return element.computedStyle(); }

} // namespace xgu::css
