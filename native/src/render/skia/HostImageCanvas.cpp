#include "render/skia/HostImageCanvas.h"

#include <include/core/SkCanvas.h>
#include <include/core/SkClipOp.h>
#include <include/core/SkMatrix.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPicture.h>
#include <include/core/SkSamplingOptions.h>
#include <include/core/SkShader.h>
#include <include/core/SkTileMode.h>
#include <include/utils/SkPaintFilterCanvas.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace xgu::render {
namespace {

using Replacement = FrameDrawing::Replacement;

class HostImageCanvas final : public SkPaintFilterCanvas {
public:
    HostImageCanvas(SkCanvas* target, const std::vector<Replacement>& replacements, ScaledImages* scaled)
        : SkPaintFilterCanvas(target), target_(*target), replacements_(replacements), scaled_(scaled) {}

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

    // A picture inside the picture. The base class hands it to the target as a whole, and
    // the images in it would not come by here.
    void onDrawPicture(const SkPicture* picture, const SkMatrix* matrix, const SkPaint* paint) override {
        SkCanvas::onDrawPicture(picture, matrix, paint);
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
    const std::vector<Replacement>& replacements_;
    ScaledImages* scaled_;
};

} // namespace

FrameDrawing::FrameDrawing(const DisplayList& frame, SkISize size, const Contents& contents, ScaledImages* scaled)
    : frame_(frame), size_(size), scaled_(scaled) {
    replacements_.reserve(frame.hostImages.size());
    for (const HostImage& image : frame.hostImages) {
        replacements_.push_back({image.texture->placeholder()->uniqueID(), contents(*image.texture)});
    }
}

DamageRegion FrameDrawing::area(bool everything) const {
    const SkIRect whole = SkIRect::MakeSize(size_);
    // Damage of a frame made for another size says nothing about this surface.
    if (everything || frame_.sizePx != size_ || frame_.damage.isEmpty()) {
        return whole;
    }
    DamageRegion area;
    for (SkIRect rect : frame_.damage.rects()) {
        if (rect.intersect(whole)) {
            area.add(rect);
        }
    }
    return area;
}

std::vector<SkIRect> FrameDrawing::bands(const SkIRect& area, int count) const {
    if (count <= 1 || (frame_.sizePx != size_ && !frame_.backdrops.empty())) {
        return {area};
    }
    std::vector<SkIRect> bands;
    const int height = std::max(1, (area.height() + count - 1) / count);
    for (int top = area.top(); top < area.bottom();) {
        int bottom = std::min(top + height, area.bottom());
        for (bool cut = true; cut;) {
            cut = false;
            for (const SkIRect& backdrop : frame_.backdrops) {
                if (backdrop.top() < bottom && bottom < std::min(backdrop.bottom(), area.bottom()) &&
                    backdrop.left() < area.right() && area.left() < backdrop.right()) {
                    bottom = std::min(backdrop.bottom(), area.bottom());
                    cut = true;
                }
            }
        }
        bands.push_back(SkIRect::MakeLTRB(area.left(), top, area.right(), bottom));
        top = bottom;
    }
    return bands;
}

void FrameDrawing::draw(SkCanvas& canvas, const SkIRect& area) const {
    SkAutoCanvasRestore restore(&canvas, true);
    canvas.clipIRect(area);
    canvas.clear(SK_ColorTRANSPARENT);
    if (!frame_.picture) {
        return;
    }
    if (frame_.sizePx != size_) {
        // Recorded in the device pixels of a surface that was resized since.
        canvas.scale(static_cast<float>(size_.width()) / static_cast<float>(frame_.sizePx.width()),
                     static_cast<float>(size_.height()) / static_cast<float>(frame_.sizePx.height()));
    }
    if (replacements_.empty() && !scaled_) {
        canvas.drawPicture(frame_.picture);
    } else {
        HostImageCanvas filter(&canvas, replacements_, scaled_);
        frame_.picture->playback(&filter); // drawPicture would pass the picture on as a whole
    }
}

DamageRegion drawFrame(SkCanvas& canvas, const DisplayList& frame, SkISize size, bool everything,
                       const FrameDrawing::Contents& contents, ScaledImages* scaled) {
    const FrameDrawing drawing(frame, size, contents, scaled);
    const DamageRegion area = drawing.area(everything);
    for (const SkIRect& rect : area.rects()) {
        drawing.draw(canvas, rect);
    }
    return area;
}

} // namespace xgu::render
