#include "css/Animation.h"

#include <algorithm>
#include <cmath>

namespace xgu::css {
namespace {

// Solves the cubic Bézier for y at the given x, the way CSS easing works.
// Newton first, bisection as a fallback, which is what browsers do.
float solveBezier(float x, float x1, float y1, float x2, float y2) {
    const auto curve = [](float a, float b, float t) {
        const float inverse = 1.0f - t;
        return 3.0f * inverse * inverse * t * a + 3.0f * inverse * t * t * b + t * t * t;
    };
    const auto slope = [](float a, float b, float t) {
        const float inverse = 1.0f - t;
        return 3.0f * inverse * inverse * a + 6.0f * inverse * t * (b - a) + 3.0f * t * t * (1.0f - b);
    };

    float t = x;
    for (int i = 0; i < 8; ++i) {
        const float error = curve(x1, x2, t) - x;
        if (std::fabs(error) < 1e-4f) {
            return curve(y1, y2, t);
        }
        const float derivative = slope(x1, x2, t);
        if (std::fabs(derivative) < 1e-6f) {
            break;
        }
        t -= error / derivative;
    }
    float low = 0.0f;
    float high = 1.0f;
    t = x;
    for (int i = 0; i < 24; ++i) {
        const float value = curve(x1, x2, t);
        if (std::fabs(value - x) < 1e-4f) {
            break;
        }
        if (value > x) {
            high = t;
        } else {
            low = t;
        }
        t = (low + high) * 0.5f;
    }
    return curve(y1, y2, t);
}

} // namespace

float TimingFunction::evaluate(float t) const {
    t = std::clamp(t, 0.0f, 1.0f);
    switch (kind) {
    case TimingKind::Linear:
        return t;
    case TimingKind::Ease:
        return solveBezier(t, 0.25f, 0.1f, 0.25f, 1.0f);
    case TimingKind::EaseIn:
        return solveBezier(t, 0.42f, 0.0f, 1.0f, 1.0f);
    case TimingKind::EaseOut:
        return solveBezier(t, 0.0f, 0.0f, 0.58f, 1.0f);
    case TimingKind::EaseInOut:
        return solveBezier(t, 0.42f, 0.0f, 0.58f, 1.0f);
    case TimingKind::CubicBezier:
        return solveBezier(t, x1, y1, x2, y2);
    }
    return t;
}

} // namespace xgu::css
