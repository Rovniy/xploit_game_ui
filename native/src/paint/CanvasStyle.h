#pragma once

// What a canvas fills and strokes with: a colour, or a CanvasGradient.

#include "core/RefCounted.h"
#include "core/WrapperSlot.h"
#include "css/CssValue.h"

#include <include/core/SkImage.h>
#include <include/core/SkMatrix.h>
#include <include/core/SkRefCnt.h>
#include <include/core/SkSamplingOptions.h>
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

// A picture repeated, or not, from createPattern. It keeps the picture as it
// was then, also that of a canvas that is drawn on afterwards.
class CanvasPattern final : public RefCounted {
public:
    enum class Repeat : uint8_t { Both, X, Y, None };

    // `charge` is held along with the picture: what tells the collector of it.
    CanvasPattern(sk_sp<SkImage> image, Repeat repeat, RefPtr<RefCounted> charge = nullptr)
        : image_(std::move(image)), charge_(std::move(charge)), repeat_(repeat) {}

    void setTransform(const SkMatrix& matrix) { transform_ = matrix; }
    const SkMatrix& transform() const { return transform_; }
    // In the coordinates it is drawn in, sampled as the context says when it is.
    sk_sp<SkShader> shader(const SkSamplingOptions& sampling) const;

    WrapperSlot& wrapperSlot() { return wrapperSlot_; }

private:
    sk_sp<SkImage> image_;
    RefPtr<RefCounted> charge_;
    mutable sk_sp<SkImage> mipmapped_; // made when a sampling first needs it
    Repeat repeat_;
    SkMatrix transform_;
    WrapperSlot wrapperSlot_;
};

// fillStyle or strokeStyle: a colour, a gradient or a pattern. A gradient is
// shared: a stop added after it was set counts, as in a browser.
struct CanvasStyle {
    css::Color color = css::Color::black();
    RefPtr<CanvasGradient> gradient; // when set, instead of the colour
    RefPtr<CanvasPattern> pattern;   // when set, instead of the colour
};

} // namespace xgu::paint
