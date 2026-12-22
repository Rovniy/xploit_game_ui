#include "render/skia/HostImageCanvas.h"

#include <include/core/SkCanvas.h>
#include <include/core/SkClipOp.h>
#include <include/core/SkMatrix.h>
#include <include/core/SkPaint.h>
#include <include/core/SkSamplingOptions.h>
#include <include/core/SkShader.h>
#include <include/core/SkTileMode.h>
#include <include/utils/SkPaintFilterCanvas.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace xgu::render {
namespace {

struct Replacement {
    uint32_t placeholder = 0;
    sk_sp<SkImage> image;
};

class HostImageCanvas final : public SkPaintFilterCanvas {
public:
    HostImageCanvas(SkCanvas* target, std::vector<Replacement> replacements, ScaledImages* scaled)
        : SkPaintFilterCanvas(target), target_(*target), replacements_(std::move(replacements)), scaled_(scaled) {}

protected:
    // A repeated background comes as a rectangle with the image in its shader.
    bool onFilter(SkPaint& paint) const override {
        if (!paint.getShader()) {
            return true;
        }
        paint.setShader(replaced(paint.refShader()));
        return paint.getShader() != nullptr;
    }

    // The mask of an element that also filters its backdrop.
    void onClipShader(sk_sp<SkShader> shader, SkClipOp op) override {
        shader = replaced(std::move(shader));
        SkPaintFilterCanvas::onClipShader(shader ? std::move(shader) : SkShaders::Color(SK_ColorTRANSPARENT), op);
    }

    void onDrawImageRect2(const SkImage* image, const SkRect& source, const SkRect& target,
                          const SkSamplingOptions& sampling, const SkPaint* paint,
                          SrcRectConstraint constraint) override {
        if (const Replacement* replacement = find(*image)) {
            image = replacement->image.get();
        }
        if (!image || (scaled_ && scaled_->draw(target_, *image, source, target, sampling, paint, constraint))) {
            return;
        }
        SkPaintFilterCanvas::onDrawImageRect2(image, source, target, sampling, paint, constraint);
    }

private:
    // The shader, with the contents of the texture when it shows a placeholder.
    // Null when the texture has none.
    sk_sp<SkShader> replaced(sk_sp<SkShader> shader) const {
        SkMatrix local;
        SkTileMode tiles[2];
        const SkImage* image = shader->isAImage(&local, tiles);
        const Replacement* replacement = image ? find(*image) : nullptr;
        if (!replacement) {
            return shader;
        }
        return replacement->image ? replacement->image->makeShader(tiles[0], tiles[1],
                                                                   SkSamplingOptions(SkFilterMode::kLinear,
                                                                                     SkMipmapMode::kLinear),
                                                                   &local)
                                  : nullptr;
    }

    const Replacement* find(const SkImage& image) const {
        const auto it = std::find_if(replacements_.begin(), replacements_.end(), [&image](const Replacement& entry) {
            return entry.placeholder == image.uniqueID();
        });
        return it == replacements_.end() ? nullptr : &*it;
    }

    SkCanvas& target_;
    std::vector<Replacement> replacements_;
    ScaledImages* scaled_;
};

} // namespace

DamageRegion drawFrame(SkCanvas& canvas, const DisplayList& frame, SkISize size, bool everything,
                       const std::function<sk_sp<SkImage>(HostTexture&)>& contents, ScaledImages* scaled) {
    const SkIRect whole = SkIRect::MakeSize(size);
    // Damage of a frame made for another size says nothing about this surface.
    const bool sameSize = frame.sizePx == size;
    DamageRegion painted;
    if (everything || !sameSize || frame.damage.isEmpty()) {
        painted = whole;
    } else {
        for (SkIRect rect : frame.damage.rects()) {
            if (rect.intersect(whole)) {
                painted.add(rect);
            }
        }
    }
    std::vector<Replacement> replacements;
    replacements.reserve(frame.hostImages.size());
    for (const HostImage& image : frame.hostImages) {
        replacements.push_back({image.texture->placeholder()->uniqueID(), contents(*image.texture)});
    }
    for (const SkIRect& rect : painted.rects()) {
        SkAutoCanvasRestore restore(&canvas, true);
        canvas.clipIRect(rect);
        canvas.clear(SK_ColorTRANSPARENT);
        if (!frame.picture) {
            continue;
        }
        if (!sameSize) {
            // Recorded in the device pixels of a surface that was resized since.
            canvas.scale(static_cast<float>(size.width()) / static_cast<float>(frame.sizePx.width()),
                         static_cast<float>(size.height()) / static_cast<float>(frame.sizePx.height()));
        }
        if (replacements.empty() && !scaled) {
            canvas.drawPicture(frame.picture);
        } else {
            HostImageCanvas filter(&canvas, replacements, scaled);
            frame.picture->playback(&filter); // drawPicture would pass the picture on as a whole
        }
    }
    return painted;
}

} // namespace xgu::render
