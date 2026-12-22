#pragma once

#include "css/ComputedStyle.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace xgu::css {

// Computed values as CSS text, the way getComputedStyle() gives them. What the
// layout decides (the width in use, the tracks of a grid) js/v8/ComputedStyleText.cpp
// puts in their place.

std::string numberText(float value);
std::string pixelText(float value);
std::string secondsText(float value);
std::string colorText(const Color& color);
// `lengths` resolves what is relative to a font size or to the view.
std::string lengthText(const Length& value, const LengthContext& lengths);
// What margin and the like are for their four sides: they leave out what repeats.
std::string sidesText(const std::array<std::string, 4>& sides);
std::string timingText(const TimingFunction& timing);

std::string imageText(const ImageLayer& layer);
std::string repeatText(BackgroundRepeat repeat);
std::string sizeText(const BackgroundSize& size, const LengthContext& lengths);
std::string filterText(const std::vector<FilterOperation>& filter);
std::string clipPathText(const ClipPath& clip, const LengthContext& lengths);
// `width` and `height` are those of the border box, which percentages are of.
std::string transformText(const Transform& t, float width, float height);
std::string boxShadowText(const std::vector<BoxShadow>& shadows);
std::string textShadowText(const std::vector<TextShadow>& shadows, const Color& textColor);
std::string decorationText(uint8_t lines);

// The texts of all items, with commas between them.
template <typename Item, typename Format>
std::string listText(const std::vector<Item>& items, Format format) {
    std::string text;
    for (const Item& item : items) {
        text += (text.empty() ? "" : ", ") + format(item);
    }
    return text;
}

} // namespace xgu::css
