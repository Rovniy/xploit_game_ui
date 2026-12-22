#pragma once

#include "render/DisplayList.h"
#include "render/skia/ScaledImages.h"

#include <include/core/SkImage.h>
#include <include/core/SkRefCnt.h>

#include <cstdint>
#include <functional>
#include <vector>

class SkCanvas;

namespace xgu::render {

// A frame that is drawn into a canvas, whole or area by area.
//
// The picture comes with the present contents of the host's textures in the place of
// their placeholders. `contents` returns null for a texture that has none yet, which
// then draws nothing. `scaled` is for a canvas on the CPU: see there.
class FrameDrawing {
public:
    using Contents = std::function<sk_sp<SkImage>(HostTexture&)>;
    struct Replacement {
        uint32_t placeholder = 0;
        sk_sp<SkImage> image;
    };

    // The frame has to outlive this. `size` is that of the surface, whose pixels are the
    // units of the canvas.
    FrameDrawing(const DisplayList& frame, SkISize size, const Contents& contents, ScaledImages* scaled);

    // Where the frame differs from the one before it, or all of it when there is none or
    // `everything` is asked for.
    DamageRegion area(bool everything) const;
    // The area in bands from the top down, `count` of them or fewer: none ends in the
    // middle of an element that filters what is behind it, which it has to see all of.
    std::vector<SkIRect> bands(const SkIRect& area, int count) const;
    // Clears the area and draws the frame there. Several threads may do this at once, each
    // with a canvas and an area of its own.
    void draw(SkCanvas& canvas, const SkIRect& area) const;

private:
    const DisplayList& frame_;
    const SkISize size_;
    ScaledImages* const scaled_;
    std::vector<Replacement> replacements_;
};

// Draws the frame over the one before it. Returns what was painted.
DamageRegion drawFrame(SkCanvas& canvas, const DisplayList& frame, SkISize size, bool everything,
                       const FrameDrawing::Contents& contents, ScaledImages* scaled = nullptr);

} // namespace xgu::render
