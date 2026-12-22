#pragma once

#include "core/Atom.h"
#include "css/Properties.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace xgu::css {

struct Declaration;
class MediaQueryList;

// --- timing ------------------------------------------------------------------

enum class TimingKind : uint8_t { Linear, Ease, EaseIn, EaseOut, EaseInOut, CubicBezier };

// A CSS easing curve. Everything but `linear` is a cubic Bézier, so the named
// ones just carry their control points.
struct TimingFunction {
    TimingKind kind = TimingKind::Ease;
    float x1 = 0.25f;
    float y1 = 0.1f;
    float x2 = 0.25f;
    float y2 = 1.0f;

    // Maps progress 0..1 through the curve.
    float evaluate(float t) const;

    bool operator==(const TimingFunction& other) const {
        return kind == other.kind && x1 == other.x1 && y1 == other.y1 && x2 == other.x2 && y2 == other.y2;
    }
};

// --- transitions -------------------------------------------------------------

struct TransitionSpec {
    // Which property to animate; `all` covers every animatable one.
    PropertyId property = PropertyId::Invalid;
    bool all = false;
    float durationSeconds = 0.0f;
    float delaySeconds = 0.0f;
    TimingFunction timing;

    bool operator==(const TransitionSpec& other) const {
        return property == other.property && all == other.all && durationSeconds == other.durationSeconds &&
               delaySeconds == other.delaySeconds && timing == other.timing;
    }
};

// --- animations --------------------------------------------------------------

enum class AnimationDirection : uint8_t { Normal, Reverse, Alternate, AlternateReverse };
enum class AnimationFillMode : uint8_t { None, Forwards, Backwards, Both };

struct AnimationSpec {
    // Empty name means no animation.
    Atom name;
    float durationSeconds = 0.0f;
    float delaySeconds = 0.0f;
    // Negative means infinite.
    float iterations = 1.0f;
    AnimationDirection direction = AnimationDirection::Normal;
    AnimationFillMode fill = AnimationFillMode::None;
    TimingFunction timing;

    // One without a duration is not empty: it is over as soon as it starts, which
    // `forwards` shows and the events tell.
    bool empty() const { return name.empty(); }
    // What all runs take together; infinite when they never end.
    double activeSeconds() const {
        if (durationSeconds <= 0.0f) {
            return 0.0; // however many there are
        }
        return iterations < 0.0f ? std::numeric_limits<double>::infinity() : double{iterations} * durationSeconds;
    }

    bool operator==(const AnimationSpec& other) const {
        return name == other.name && durationSeconds == other.durationSeconds &&
               delaySeconds == other.delaySeconds && iterations == other.iterations &&
               direction == other.direction && fill == other.fill && timing == other.timing;
    }
};

// --- @keyframes --------------------------------------------------------------

struct KeyframeStep {
    // 0..1, from "0%"/"from" to "100%"/"to".
    float offset = 0.0f;
    std::shared_ptr<const std::vector<Declaration>> declarations;
};

struct KeyframesRule {
    Atom name;
    // Sorted by offset.
    std::vector<KeyframeStep> steps;
    // Of the @media it is in, if any.
    std::shared_ptr<const MediaQueryList> media;
    uint32_t layer = UINT32_MAX; // as StyleRule::layer
};

} // namespace xgu::css
