#pragma once

#include "core/HostTexture.h"
#include "render/DamageRegion.h"

#include <include/core/SkPicture.h>
#include <include/core/SkRect.h>
#include <include/core/SkRefCnt.h>
#include <include/core/SkSize.h>

#include <cstdint>
#include <memory>
#include <utility>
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
    DamageRegion damage; // what differs from the frame before; empty means everything
    SkISize sizePx = SkISize::MakeEmpty(); // viewport in device pixels
    float devicePixelRatio = 1.0f;
    uint64_t frameId = 0;
    std::vector<HostImage> hostImages;
    // Where an element filters what is behind it, in device pixels. The filter reads
    // the whole area, so one rectangle of the damage holds all of it or none.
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
    // The region with all of every backdrop that it touches.
    DamageRegion withBackdrops(DamageRegion region) const {
        for (bool grown = !backdrops.empty(); grown;) {
            grown = false;
            DamageRegion next;
            for (SkIRect rect : region.rects()) {
                for (const SkIRect& area : backdrops) {
                    if (SkIRect::Intersects(rect, area) && !rect.contains(area)) {
                        rect.join(area);
                        grown = true;
                    }
                }
                next.add(rect); // which may join two, and cut through another backdrop
            }
            region = std::move(next);
        }
        return region;
    }
};

} // namespace xgu::render
