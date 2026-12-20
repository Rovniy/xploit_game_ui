#include "render/skia/CpuTextureProvider.h"

#include "core/Log.h"
#include "render/skia/HostImageCanvas.h"

#include <include/core/SkCanvas.h>
#include <include/core/SkImageInfo.h>

#include <mutex>
#include <utility>

namespace xgu::render {
namespace {

SkColorType toSkColorType(TextureFormat format) {
    return format == TextureFormat::BGRA8 ? kBGRA_8888_SkColorType : kRGBA_8888_SkColorType;
}

} // namespace

bool CpuTextureProvider::ensureSurface(View& view) {
    const uint32_t width = view.width();
    const uint32_t height = view.height();
    auto* current = static_cast<CpuViewSurface*>(view.surface());
    if (current && current->width == width && current->height == height) {
        return true;
    }
    if (width == 0 || height == 0) {
        return false;
    }
    auto fresh = std::make_unique<CpuViewSurface>();
    const SkImageInfo info =
        SkImageInfo::Make(static_cast<int>(width), static_cast<int>(height), toSkColorType(view.desc().format),
                          kPremul_SkAlphaType);
    fresh->raster = SkSurfaces::Raster(info);
    if (!fresh->raster) {
        XGU_LOG_ERROR("CpuTextureProvider: SkSurfaces::Raster(%ux%u) failed", width, height);
        return false;
    }
    fresh->width = width;
    fresh->height = height;
    fresh->format = view.desc().format;
    const size_t bytes = static_cast<size_t>(width) * height * 4u;
    fresh->buffers[0] = std::make_shared<std::vector<uint8_t>>(bytes);
    fresh->buffers[1] = std::make_shared<std::vector<uint8_t>>(bytes);
    std::lock_guard lock(view.pixelsMutex());
    if (current) {
        fresh->held = std::move(current->held);
        view.clearStatus(kStatusPixelsReady); // of the surface that goes away
        view.setStatus(kStatusTextureRecreated);
    }
    view.setSurface(std::move(fresh));
    return true;
}

bool CpuTextureProvider::paint(View& view, const DisplayList& frame) {
    if (!ensureSurface(view)) {
        return false;
    }
    auto* surface = static_cast<CpuViewSurface*>(view.surface());
    SkCanvas* canvas = surface->raster->getCanvas();
    canvas->save();
    // Flip vertically: Unity's LoadRawTextureData expects the bottom row first.
    canvas->translate(0, static_cast<SkScalar>(surface->height));
    canvas->scale(1, -1);
    // Damage of a frame made for another size says nothing about this surface.
    const bool sameSize = frame.sizePx.width() == static_cast<int>(surface->width) &&
                          frame.sizePx.height() == static_cast<int>(surface->height);
    SkIRect dirty = SkIRect::MakeWH(static_cast<int>(surface->width), static_cast<int>(surface->height));
    if (sameSize && !frame.dirtyPx.isEmpty() && !surface->needsFullPaint) {
        if (!dirty.intersect(frame.dirtyPx)) {
            dirty.setEmpty();
        }
        canvas->clipIRect(dirty);
    }
    surface->needsFullPaint = false;
    canvas->clear(SK_ColorTRANSPARENT);
    if (frame.picture) {
        if (!sameSize) {
            canvas->scale(static_cast<float>(surface->width) / static_cast<float>(frame.sizePx.width()),
                          static_cast<float>(surface->height) / static_cast<float>(frame.sizePx.height()));
        }
        drawFrame(*canvas, frame, [](HostTexture& texture) { return texture.pixels(); });
    }
    canvas->restore();

    const int height = static_cast<int>(surface->height);
    const SkIRect flipped =
        SkIRect::MakeLTRB(dirty.left(), height - dirty.bottom(), dirty.right(), height - dirty.top());
    surface->stale[0].join(flipped);
    surface->stale[1].join(flipped);

    int back = 0;
    {
        std::lock_guard lock(view.pixelsMutex());
        // Write into the buffer the host is not holding. A release must not swap
        // to it while it is half written, so an earlier pending swap is off.
        back = surface->front < 0 ? 0 : 1 - surface->front;
        surface->pendingSwap = false;
    }
    if (SkIRect& area = surface->stale[back]; !area.isEmpty()) {
        const size_t rowBytes = static_cast<size_t>(surface->width) * 4u;
        uint8_t* target = surface->buffers[back]->data() + static_cast<size_t>(area.top()) * rowBytes +
                          static_cast<size_t>(area.left()) * 4u;
        if (!surface->raster->readPixels(surface->raster->imageInfo().makeDimensions(area.size()), target, rowBytes,
                                         area.left(), area.top())) {
            XGU_LOG_ERROR("CpuTextureProvider: readPixels failed");
            return false;
        }
        area.setEmpty();
    }

    std::lock_guard lock(view.pixelsMutex());
    surface->frameId = frame.frameId;
    if (surface->held && surface->front >= 0 && surface->held == surface->buffers[surface->front]) {
        // Host still reads `front`; publish the new frame when it releases.
        surface->pendingSwap = true;
    } else {
        surface->front = back;
        surface->pendingSwap = false;
        surface->fresh = true;
        view.setStatus(kStatusPixelsReady);
    }
    view.setStatus(kStatusTextureReady);
    return true;
}

void* CpuTextureProvider::nativeTexture(const View&, uint32_t* outWidth, uint32_t* outHeight) const {
    if (outWidth) *outWidth = 0;
    if (outHeight) *outHeight = 0;
    return nullptr;
}

bool CpuTextureProvider::acquirePixels(View& view, const void** outData, uint32_t* outSize, uint32_t* outWidth,
                                       uint32_t* outHeight, uint64_t* outFrameId) {
    std::lock_guard lock(view.pixelsMutex());
    auto* surface = static_cast<CpuViewSurface*>(view.surface());
    if (!surface || surface->front < 0 || !surface->fresh || surface->held) {
        return false;
    }
    surface->held = surface->buffers[surface->front];
    surface->fresh = false;
    const std::vector<uint8_t>& buffer = *surface->held;
    if (outData) *outData = buffer.data();
    if (outSize) *outSize = static_cast<uint32_t>(buffer.size());
    if (outWidth) *outWidth = surface->width;
    if (outHeight) *outHeight = surface->height;
    if (outFrameId) *outFrameId = surface->frameId;
    view.clearStatus(kStatusPixelsReady);
    return true;
}

void CpuTextureProvider::releasePixels(View& view) {
    std::lock_guard lock(view.pixelsMutex());
    auto* surface = static_cast<CpuViewSurface*>(view.surface());
    if (!surface) {
        return;
    }
    surface->held.reset();
    if (surface->pendingSwap) {
        surface->front = 1 - surface->front;
        surface->pendingSwap = false;
        surface->fresh = true;
        view.setStatus(kStatusPixelsReady);
    }
}

} // namespace xgu::render
