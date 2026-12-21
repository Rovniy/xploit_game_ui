#include "paint/CanvasStyle.h"

#include <include/core/SkColor.h>
#include <include/core/SkMatrix.h>
#include <include/core/SkPoint.h>
#include <include/core/SkTileMode.h>
#include <include/effects/SkGradient.h>

#include <algorithm>
#include <numbers>

namespace xgu::paint {

void CanvasGradient::addColorStop(float offset, css::Color color) {
    const auto after = std::upper_bound(stops_.begin(), stops_.end(), offset,
                                        [](float value, const Stop& stop) { return value < stop.offset; });
    stops_.insert(after, Stop{offset, color});
}

sk_sp<SkShader> CanvasGradient::shader() const {
    if (stops_.empty()) {
        return nullptr;
    }
    const std::array<float, 6>& g = geometry_;
    if ((kind_ == Kind::Linear && g[0] == g[2] && g[1] == g[3]) ||
        (kind_ == Kind::Radial && g[0] == g[3] && g[1] == g[4] && g[2] == g[5])) {
        return nullptr;
    }
    if (stops_.size() == 1) {
        return SkShaders::Color(SkColor4f::FromColor(stops_.front().color.toArgb()), nullptr);
    }
    std::vector<SkColor4f> colors;
    std::vector<float> offsets;
    colors.reserve(stops_.size());
    offsets.reserve(stops_.size());
    for (const Stop& stop : stops_) {
        colors.push_back(SkColor4f::FromColor(stop.color.toArgb()));
        offsets.push_back(stop.offset);
    }
    // Not premultiplied, as browsers draw the gradients of a canvas: from red to
    // transparent goes through dark red.
    SkGradient::Interpolation interpolation;
    interpolation.fInPremul = SkGradient::Interpolation::InPremul::kNo;
    const SkGradient description(
        SkGradient::Colors(SkSpan<const SkColor4f>(colors), SkSpan<const float>(offsets), SkTileMode::kClamp),
        interpolation);
    switch (kind_) {
    case Kind::Linear: {
        const SkPoint ends[2] = {{g[0], g[1]}, {g[2], g[3]}};
        return SkShaders::LinearGradient(ends, description);
    }
    case Kind::Radial:
        return SkShaders::TwoPointConicalGradient({g[0], g[1]}, g[2], {g[3], g[4]}, g[5], description);
    case Kind::Conic: {
        // Both start on the right and go clockwise; the canvas turns by the angle.
        const SkPoint centre = {g[1], g[2]};
        const SkMatrix turn = SkMatrix::RotateDeg(g[0] * 180.0f / std::numbers::pi_v<float>, centre);
        return SkShaders::SweepGradient(centre, description, &turn);
    }
    }
    return nullptr;
}

sk_sp<SkShader> CanvasPattern::shader(const SkSamplingOptions& sampling) const {
    if (!image_) {
        return nullptr;
    }
    // Where it does not repeat, there is nothing.
    const bool alongX = repeat_ == Repeat::Both || repeat_ == Repeat::X;
    const bool alongY = repeat_ == Repeat::Both || repeat_ == Repeat::Y;
    const SkImage* image = image_.get();
    if (sampling.mipmap != SkMipmapMode::kNone && !image_->hasMipmaps()) {
        if (!mipmapped_) {
            mipmapped_ = image_->withDefaultMipmaps();
        }
        image = mipmapped_ ? mipmapped_.get() : image;
    }
    return image->makeShader(alongX ? SkTileMode::kRepeat : SkTileMode::kDecal,
                              alongY ? SkTileMode::kRepeat : SkTileMode::kDecal, sampling, &transform_);
}

} // namespace xgu::paint
