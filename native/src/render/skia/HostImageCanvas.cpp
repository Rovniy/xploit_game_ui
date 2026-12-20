#include "render/skia/HostImageCanvas.h"

#include <include/core/SkCanvas.h>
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
    HostImageCanvas(SkCanvas* target, std::vector<Replacement> replacements)
        : SkPaintFilterCanvas(target), replacements_(std::move(replacements)) {}

protected:
    // A repeated background comes as a rectangle with the image in its shader.
    bool onFilter(SkPaint& paint) const override {
        const SkShader* shader = paint.getShader();
        SkMatrix local;
        SkTileMode tiles[2];
        const SkImage* image = shader ? shader->isAImage(&local, tiles) : nullptr;
        const Replacement* replacement = image ? find(*image) : nullptr;
        if (!replacement) {
            return true;
        }
        if (!replacement->image) {
            return false;
        }
        paint.setShader(replacement->image->makeShader(
            tiles[0], tiles[1], SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear), &local));
        return true;
    }

    void onDrawImageRect2(const SkImage* image, const SkRect& source, const SkRect& target,
                          const SkSamplingOptions& sampling, const SkPaint* paint,
                          SrcRectConstraint constraint) override {
        if (const Replacement* replacement = find(*image)) {
            image = replacement->image.get();
        }
        if (image) {
            SkPaintFilterCanvas::onDrawImageRect2(image, source, target, sampling, paint, constraint);
        }
    }

private:
    const Replacement* find(const SkImage& image) const {
        const auto it = std::find_if(replacements_.begin(), replacements_.end(), [&image](const Replacement& entry) {
            return entry.placeholder == image.uniqueID();
        });
        return it == replacements_.end() ? nullptr : &*it;
    }

    std::vector<Replacement> replacements_;
};

} // namespace

void drawFrame(SkCanvas& canvas, const DisplayList& frame,
               const std::function<sk_sp<SkImage>(HostTexture&)>& contents) {
    if (frame.hostImages.empty()) {
        canvas.drawPicture(frame.picture);
        return;
    }
    std::vector<Replacement> replacements;
    replacements.reserve(frame.hostImages.size());
    for (const HostImage& image : frame.hostImages) {
        replacements.push_back({image.texture->placeholder()->uniqueID(), contents(*image.texture)});
    }
    HostImageCanvas filter(&canvas, std::move(replacements));
    frame.picture->playback(&filter); // drawPicture would pass the picture on as a whole
}

} // namespace xgu::render
