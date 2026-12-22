#pragma once

#include "css/ComputedStyle.h"
#include "css/StyleSheet.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xgu::css {

// What the parsed values become in a ComputedStyle. They are valid: the parser has
// refused everything else.

// The parser lowercases keywords, so comparing the text is enough.
inline bool keywordIs(const CssValue& value, std::string_view name) { return value.isKeyword(name); }

Display toDisplay(const CssValue& value);
PositionType toPosition(const CssValue& value);
Overflow toOverflow(const CssValue& value);
BorderStyle toBorderStyle(const CssValue& value);
FlexDirection toFlexDirection(const CssValue& value);
Justify toJustify(const CssValue& value);
Align toAlign(const CssValue& value);
TextAlign toTextAlign(const CssValue& value);
WhiteSpace toWhiteSpace(const CssValue& value);
ObjectFit toObjectFit(const CssValue& value);
VerticalAlign toVerticalAlign(const CssValue& value);

BackgroundRepeat toBackgroundRepeat(const CssValue& value);
BackgroundSize toBackgroundSize(const CssValue& value);
// `style` has the colour that currentcolor is.
Gradient toGradient(const CssValue& value, const ComputedStyle& style, const LengthContext& context);
std::vector<TransformOperation> toTransform(const CssValue& value, const LengthContext& context);
std::vector<BoxShadow> toBoxShadows(const CssValue& value, const LengthContext& context, const Color& currentColor);
std::vector<TextShadow> toTextShadows(const CssValue& value, const LengthContext& context);
std::vector<FilterOperation> toFilter(const CssValue& value, const LengthContext& context, const Color& currentColor);
ClipPath toClipPath(const CssValue& value, const LengthContext& context);
std::vector<std::string> toFontFamilies(const CssValue& value);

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

std::vector<TransitionSpec> toTransitions(TimingParts& parts);
AnimationSpec toAnimation(TimingParts& parts);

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

void applyBackgrounds(ComputedStyle& style, const BackgroundParts& parts, const LengthContext& context);

} // namespace xgu::css
