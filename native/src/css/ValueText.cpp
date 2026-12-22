#include "css/ValueText.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace xgu::css {
namespace {

// The name of an enumerator, from a list in the order of the enum.
template <size_t Count, typename Enum>
std::string nameOf(const char* const (&names)[Count], Enum value) {
    const auto index = static_cast<size_t>(value);
    return index < Count ? names[index] : "";
}

// calc(50% - 10px), as a browser writes a percentage with px added.
std::string mixedText(const Length& value) {
    return "calc(" + numberText(value.value) + "% " + (value.offset < 0.0f ? "- " : "+ ") +
           numberText(std::fabs(value.offset)) + "px)";
}

} // namespace

std::string numberText(float value) {
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%.4f", static_cast<double>(value));
    std::string text = buffer;
    text.erase(text.find_last_not_of('0') + 1);
    if (text.back() == '.') {
        text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

std::string pixelText(float value) { return numberText(value) + "px"; }
std::string secondsText(float value) { return numberText(value) + "s"; }

std::string colorText(const Color& color) {
    const std::string channels =
        std::to_string(color.r) + ", " + std::to_string(color.g) + ", " + std::to_string(color.b);
    if (color.a == 255) {
        return "rgb(" + channels + ")";
    }
    return "rgba(" + channels + ", " + numberText(std::round(static_cast<float>(color.a) / 2.55f) / 100.0f) + ")";
}

std::string lengthText(const Length& value, const LengthContext& lengths) {
    switch (value.unit) {
    case LengthUnit::Auto:
        return value.isFitContent() ? "fit-content" : "auto";
    case LengthUnit::None:
        return "none";
    case LengthUnit::Percent:
        return numberText(value.value) + "%";
    case LengthUnit::Mixed:
        return mixedText(value);
    case LengthUnit::Number:
        // Where a length goes, a number is the unitless zero.
        return value.value == 0.0f ? "0px" : numberText(value.value);
    default:
        return pixelText(resolveLength(value, lengths));
    }
}

// The shorthands with four sides leave out what repeats.
std::string sidesText(const std::array<std::string, 4>& sides) {
    if (sides[1] != sides[3]) {
        return sides[0] + " " + sides[1] + " " + sides[2] + " " + sides[3];
    }
    if (sides[0] != sides[2]) {
        return sides[0] + " " + sides[1] + " " + sides[2];
    }
    return sides[0] != sides[1] ? sides[0] + " " + sides[1] : sides[0];
}

std::string timingText(const TimingFunction& timing) {
    switch (timing.kind) {
    case TimingKind::Linear:
        return "linear";
    case TimingKind::Ease:
        return "ease";
    case TimingKind::EaseIn:
        return "ease-in";
    case TimingKind::EaseOut:
        return "ease-out";
    case TimingKind::EaseInOut:
        return "ease-in-out";
    case TimingKind::CubicBezier:
        break;
    }
    return "cubic-bezier(" + numberText(timing.x1) + ", " + numberText(timing.y1) + ", " + numberText(timing.x2) +
           ", " + numberText(timing.y2) + ")";
}

namespace {

std::string gradientText(const Gradient& gradient) {
    const auto& [x, y] = gradient.center;
    const bool centred = x == Length::percent(50.0f) && y == Length::percent(50.0f);
    const auto length = [](const Length& value) {
        return value.isMixed() ? mixedText(value) : numberText(value.value) + (value.isPercent() ? "%" : "px");
    };
    const std::string at = centred ? "" : " at " + length(x) + " " + length(y);
    std::string text;
    switch (gradient.kind) {
    case GradientKind::Radial:
        text = centred ? "radial-gradient(" : "radial-gradient(circle" + at + ", ";
        break;
    case GradientKind::Conic:
        text = "conic-gradient(from " + numberText(gradient.angleDegrees) + "deg" + at + ", ";
        break;
    default:
        text = "linear-gradient(" + numberText(gradient.angleDegrees) + "deg, ";
        break;
    }
    // Only the painter knows how long the line is. Without a length among the stops all
    // of them have a place in per cent, and otherwise each is given as it was written.
    const bool inPercent = std::all_of(gradient.stops.begin(), gradient.stops.end(), [](const GradientStop& stop) {
        return stop.position.isPercent() || stop.position.isAuto();
    });
    const std::vector<float> positions = inPercent ? gradient.positions(0.0f) : std::vector<float>();
    for (size_t i = 0; i < gradient.stops.size(); ++i) {
        const GradientStop& stop = gradient.stops[i];
        text += (i > 0 ? ", " : "") + colorText(stop.color);
        if (inPercent) {
            text += " " + numberText(positions[i] * 100.0f) + "%";
        } else if (!stop.position.isAuto()) {
            text += " " + length(stop.position);
        }
    }
    return text + ")";
}

} // namespace

std::string imageText(const ImageLayer& layer) {
    if (!layer.image.empty()) {
        return "url(\"" + layer.image + "\")";
    }
    return layer.gradient.valid() ? gradientText(layer.gradient) : "none";
}

std::string repeatText(BackgroundRepeat repeat) {
    static const char* const kNames[] = {"repeat", "no-repeat", "repeat-x", "repeat-y"};
    return nameOf(kNames, repeat);
}

std::string sizeText(const BackgroundSize& size, const LengthContext& lengths) {
    switch (size.kind) {
    case BackgroundSizeKind::Cover:
        return "cover";
    case BackgroundSizeKind::Contain:
        return "contain";
    case BackgroundSizeKind::Explicit:
        return lengthText(size.width, lengths) + " " + lengthText(size.height, lengths);
    case BackgroundSizeKind::Auto:
        break;
    }
    return "auto";
}

std::string filterText(const std::vector<FilterOperation>& filter) {
    static const char* const kNames[] = {"blur",   "brightness", "contrast", "grayscale", "hue-rotate",
                                         "invert", "opacity",    "saturate", "sepia",     "drop-shadow"};
    std::string text;
    for (const FilterOperation& operation : filter) {
        text += (text.empty() ? "" : " ") + nameOf(kNames, operation.kind) + "(";
        switch (operation.kind) {
        case FilterKind::Blur:
            text += pixelText(operation.amount);
            break;
        case FilterKind::HueRotate:
            text += numberText(operation.amount) + "deg";
            break;
        case FilterKind::DropShadow:
            text += colorText(operation.color) + " " + pixelText(operation.offsetX) + " " +
                    pixelText(operation.offsetY) + " " + pixelText(operation.amount);
            break;
        default:
            text += numberText(operation.amount);
            break;
        }
        text += ")";
    }
    return text.empty() ? "none" : text;
}

std::string clipPathText(const ClipPath& clip, const LengthContext& lengths) {
    const auto at = [&](size_t index) {
        const Length& value = clip.lengths[index];
        return value.isAuto() ? "closest-side" : value.isNone() ? "farthest-side" : lengthText(value, lengths);
    };
    switch (clip.shape) {
    case ClipShape::None:
        break;
    case ClipShape::Inset: {
        const std::string radii = sidesText({at(4), at(5), at(6), at(7)});
        return "inset(" + sidesText({at(0), at(1), at(2), at(3)}) + (radii == "0px" ? "" : " round " + radii) + ")";
    }
    case ClipShape::Circle:
        return "circle(" + at(0) + " at " + at(1) + " " + at(2) + ")";
    case ClipShape::Ellipse:
        return "ellipse(" + at(0) + " " + at(1) + " at " + at(2) + " " + at(3) + ")";
    case ClipShape::Polygon: {
        std::string text = clip.evenOdd ? "polygon(evenodd" : "polygon(";
        for (size_t i = 0; i + 1 < clip.lengths.size(); i += 2) {
            text += (text.back() == '(' ? "" : ", ") + at(i) + " " + at(i + 1);
        }
        return text + ")";
    }
    }
    return "none";
}

std::string transformText(const Transform& t, float width, float height) {
    if (t.identity) {
        return "none";
    }
    const float e = t.e + t.ew * width + t.eh * height;
    const float f = t.f + t.fw * width + t.fh * height;
    return "matrix(" + numberText(t.a) + ", " + numberText(t.b) + ", " + numberText(t.c) + ", " + numberText(t.d) +
           ", " + numberText(e) + ", " + numberText(f) + ")";
}

std::string boxShadowText(const std::vector<BoxShadow>& shadows) {
    const std::string text = listText(shadows, [](const BoxShadow& shadow) {
        return colorText(shadow.color) + " " + pixelText(shadow.offsetX) + " " + pixelText(shadow.offsetY) + " " +
               pixelText(shadow.blur) + " " + pixelText(shadow.spread) + (shadow.inset ? " inset" : "");
    });
    return text.empty() ? "none" : text;
}

std::string textShadowText(const std::vector<TextShadow>& shadows, const Color& textColor) {
    const std::string text = listText(shadows, [&textColor](const TextShadow& shadow) {
        return colorText(shadow.resolvedColor(textColor)) + " " + pixelText(shadow.offsetX) + " " +
               pixelText(shadow.offsetY) + " " + pixelText(shadow.blur);
    });
    return text.empty() ? "none" : text;
}

std::string decorationText(uint8_t lines) {
    std::string text;
    const auto add = [&](uint8_t bit, const char* name) {
        if (lines & bit) {
            text += (text.empty() ? "" : " ") + std::string(name);
        }
    };
    add(kDecorationUnderline, "underline");
    add(kDecorationOverline, "overline");
    add(kDecorationLineThrough, "line-through");
    return text.empty() ? "none" : text;
}

} // namespace xgu::css
