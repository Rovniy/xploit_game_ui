#pragma once

// What a canvas fills and strokes with: a colour, or a CanvasGradient.

#include "core/RefCounted.h"
#include "core/WrapperSlot.h"
#include "css/CssValue.h"

#include <include/core/SkRefCnt.h>
#include <include/core/SkShader.h>

#include <array>
#include <cstdint>
#include <vector>

namespace xgu::paint {

class CanvasGradient final : public RefCounted {
public:
    enum class Kind : uint8_t { Linear, Radial, Conic };
    struct Stop {
        float offset = 0.0f;
        css::Color color;
    };

    // Linear: x0, y0, x1, y1. Radial: x0, y0, r0, x1, y1, r1. Conic: the start
    // angle, x, y.
    CanvasGradient(Kind kind, const std::array<float, 6>& geometry) : kind_(kind), geometry_(geometry) {}

    Kind kind() const { return kind_; }
    // After the stops with the same offset, as the spec has it. The offset is in
    // [0, 1]; the bindings check it.
    void addColorStop(float offset, css::Color color);
    const std::vector<Stop>& stops() const { return stops_; }
    // What it paints, in the coordinates it was made in. Null when it paints
    // nothing: without a stop, or between two equal points or circles.
    sk_sp<SkShader> shader() const;

    WrapperSlot& wrapperSlot() { return wrapperSlot_; }

private:
    Kind kind_;
    std::array<float, 6> geometry_;
    std::vector<Stop> stops_;
    WrapperSlot wrapperSlot_;
};

// fillStyle or strokeStyle. A gradient is shared: a stop added after it was set
// counts, as in a browser.
struct CanvasStyle {
    css::Color color = css::Color::black();
    RefPtr<CanvasGradient> gradient; // when set, instead of the colour
};

} // namespace xgu::paint
