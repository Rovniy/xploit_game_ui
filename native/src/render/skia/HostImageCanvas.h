#pragma once

#include "render/DisplayList.h"
#include "render/skia/ScaledImages.h"

#include <include/core/SkImage.h>
#include <include/core/SkRefCnt.h>

#include <functional>

class SkCanvas;

namespace xgu::render {

// Draws the frame over the one before it, where it differs, or all of it when there is
// none or `everything` is asked for. `size` is that of the surface, whose pixels are
// the units of the canvas. Returns what was painted.
//
// The picture comes with the present contents of the host's textures in the place of
// their placeholders. `contents` returns null for a texture that has none yet, which
// then draws nothing. `scaled` is for a canvas on the CPU: see there.
DamageRegion drawFrame(SkCanvas& canvas, const DisplayList& frame, SkISize size, bool everything,
                       const std::function<sk_sp<SkImage>(HostTexture&)>& contents, ScaledImages* scaled = nullptr);

} // namespace xgu::render
