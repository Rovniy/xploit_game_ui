#pragma once

#include "core/HostTexture.h"

#include <include/core/SkPicture.h>
#include <include/core/SkRect.h>
#include <include/core/SkRefCnt.h>
#include <include/core/SkSize.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace xgu::render {

// A texture of the host in a frame: the picture has the texture's placeholder.
struct HostImage {
    std::shared_ptr<HostTexture> texture;
    SkIRect boundsPx = SkIRect::MakeEmpty(); // everything it covers, in device pixels; never empty
};

// Output of the paint stage for one frame. Immutable once published; safe to
// hand across threads because SkPicture is immutable and ref-counted.
struct DisplayList {
    sk_sp<SkPicture> picture;
    SkIRect dirtyPx = SkIRect::MakeEmpty(); // device pixels; full viewport in the MVP
    SkISize sizePx = SkISize::MakeEmpty(); // viewport in device pixels
    float devicePixelRatio = 1.0f;
    uint64_t frameId = 0;
    std::vector<HostImage> hostImages;
    // Where an element filters what is behind it, in device pixels. The filter reads
    // the whole area, so it is either painted as a whole or not at all.
    std::vector<SkIRect> backdrops;

    bool valid() const { return picture != nullptr && !sizePx.isEmpty(); }
    // Null when the frame does not show the texture.
    const HostImage* find(const HostTexture& texture) const {
        for (const HostImage& image : hostImages) {
            if (image.texture.get() == &texture) {
                return &image;
            }
        }
        return nullptr;
    }
    // The region with every backdrop that it touches.
    SkIRect withBackdrops(SkIRect region) const {
        for (bool grown = !region.isEmpty(); grown;) {
            grown = false;
            for (const SkIRect& area : backdrops) {
                if (SkIRect::Intersects(region, area) && !region.contains(area)) {
                    region.join(area);
                    grown = true;
                }
            }
        }
        return region;
    }
};

} // namespace xgu::render
