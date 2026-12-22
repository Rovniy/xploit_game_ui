#include "css/ValueConversion.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace xgu::css {
namespace {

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

// The single component of entry `index` of a comma separated longhand. Short
// lists repeat, as CSS asks.
const CssValue* listEntry(const CssValue* list, size_t index) {
    return list && !list->items.empty() ? &list->items[index % list->items.size()].items.front() : nullptr;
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

} // namespace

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

} // namespace xgu::css
