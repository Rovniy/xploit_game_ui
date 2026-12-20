#pragma once

#include "render/DisplayList.h"

#include <include/core/SkImage.h>
#include <include/core/SkRefCnt.h>

#include <functional>

class SkCanvas;

namespace xgu::render {

// Draws the frame's picture with the present contents of the host's textures in
// the place of their placeholders. `contents` returns null for a texture that has
// none yet, which then draws nothing.
void drawFrame(SkCanvas& canvas, const DisplayList& frame,
               const std::function<sk_sp<SkImage>(HostTexture&)>& contents);

} // namespace xgu::render
