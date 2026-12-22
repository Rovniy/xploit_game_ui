#include "render/skia/CpuTextureProvider.h"

#include "core/Log.h"
#include "render/skia/HostImageCanvas.h"

#include <include/core/SkCanvas.h>
#include <include/core/SkImageInfo.h>
#include <include/core/SkPixmap.h>

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

namespace xgu::render {
namespace {

constexpr size_t kLeastForScaledImages = size_t{16} << 20;

// What the page is drawn in, whatever the host wants. Skia has older code for BGRA, its
// native format on Windows, which built with MSVC fills translucent areas four times and
// draws text nine times slower than the code for all other formats.
constexpr SkColorType kRaster = kRGBA_8888_SkColorType;

SkColorType toSkColorType(TextureFormat format) {
    return format == TextureFormat::BGRA8 ? kBGRA_8888_SkColorType : kRGBA_8888_SkColorType;
}

// A band of fewer pixels than this is done before another thread has woken up.
constexpr int64_t kLeastPixelsOfABand = 48 * 1024;
// More bands than threads, for they are not all as much work.
constexpr int kBandsPerThread = 2;

} // namespace

CpuTextureProvider::CpuTextureProvider() = default;
CpuTextureProvider::~CpuTextureProvider() = default;

void CpuTextureProvider::setThreads(int threads) {
    threads_ = std::max(1, threads);
    crew_.reset();
}

int CpuTextureProvider::bandsFor(const SkIRect& area) const {
    const int64_t most = int64_t{area.width()} * area.height() / kLeastPixelsOfABand;
    return threads_ == 1 ? 1 : static_cast<int>(std::clamp<int64_t>(most, 1, int64_t{threads_} * kBandsPerThread));
}

void CpuTextureProvider::inParts(int parts, const std::function<void(int)>& work) {
    if (parts == 1) {
        work(0);
        return;
    }
    if (!crew_) {
        crew_ = std::make_unique<Crew>(threads_ - 1); // not before there is work for it
    }
    crew_->run(parts, work);
}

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
        SkImageInfo::Make(static_cast<int>(width), static_cast<int>(height), kRaster, kPremul_SkAlphaType);
    if (!fresh->raster.tryAllocPixels(info)) {
        XGU_LOG_ERROR("CpuTextureProvider: no memory for %ux%u pixels", width, height);
        return false;
    }
    fresh->raster.eraseColor(SK_ColorTRANSPARENT);
    fresh->width = width;
    fresh->height = height;
    fresh->format = view.desc().format;
    const size_t bytes = static_cast<size_t>(width) * height * 4u;
    fresh->buffers[0] = std::make_shared<std::vector<uint8_t>>(bytes);
    fresh->buffers[1] = std::make_shared<std::vector<uint8_t>>(bytes);
    fresh->scaled = std::make_unique<ScaledImages>(kRaster, std::max(kLeastForScaledImages, bytes * 2));
    std::lock_guard lock(view.pixelsMutex());
    if (current) {
        fresh->held = std::move(current->held);
        fresh->heldDamage = std::move(current->heldDamage);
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
    const int height = static_cast<int>(surface->height);
    surface->scaled->beginFrame();
    const FrameDrawing drawing(
        frame, SkISize::Make(static_cast<int>(surface->width), height),
        [](HostTexture& texture) { return texture.pixels(); }, surface->scaled.get());
    const DamageRegion painted = drawing.area(surface->needsFullPaint);
    for (const SkIRect& area : painted.rects()) { // which may overlap, so one after the other
        const std::vector<SkIRect> bands = drawing.bands(area, bandsFor(area));
        inParts(static_cast<int>(bands.size()), [&](int i) {
            const auto canvas = SkCanvas::MakeRasterDirect(surface->raster.info(), surface->raster.getPixels(),
                                                           surface->raster.rowBytes());
            drawing.draw(*canvas, bands[static_cast<size_t>(i)]);
        });
    }
    surface->needsFullPaint = false;
    surface->stale[0].add(painted);
    surface->stale[1].add(painted);

    int back = 0;
    {
        std::lock_guard lock(view.pixelsMutex());
        // Write into the buffer the host is not holding. A release must not swap
        // to it while it is half written, so an earlier pending swap is off.
        back = surface->front < 0 ? 0 : 1 - surface->front;
        surface->pendingSwap = false;
    }
    const SkPixmap& raster = surface->raster.pixmap();
    // Unity's LoadRawTextureData expects the bottom row first. The rows are turned round
    // here, for a copy is made anyway: under a canvas that is upside down Skia has to
    // sample a picture that otherwise is copied as it is.
    const size_t rowBytes = static_cast<size_t>(surface->width) * 4u;
    for (const SkIRect& area : surface->stale[back].rects()) {
        const SkImageInfo row =
            SkImageInfo::Make(area.width(), 1, toSkColorType(surface->format), kPremul_SkAlphaType);
        uint8_t* target = surface->buffers[back]->data() + static_cast<size_t>(area.left()) * 4u;
        for (int y = area.top(); y < area.bottom(); ++y) {
            raster.readPixels(row, target + static_cast<size_t>(height - 1 - y) * rowBytes, rowBytes, area.left(), y);
        }
    }
    surface->stale[back] = {};

    std::lock_guard lock(view.pixelsMutex());
    surface->frameId = frame.frameId;
    surface->unseen.add(painted);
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

bool CpuTextureProvider::acquirePixels(View& view, const void** outData, uint32_t* outSize, uint32_t* outWidth,
                                       uint32_t* outHeight, uint64_t* outFrameId) {
    std::lock_guard lock(view.pixelsMutex());
    auto* surface = static_cast<CpuViewSurface*>(view.surface());
    if (!surface || surface->front < 0 || !surface->fresh || surface->held) {
        return false;
    }
    surface->held = surface->buffers[surface->front];
    surface->fresh = false;
    surface->heldDamage = {};
    for (const SkIRect& rect : surface->unseen.rects()) {
        const int height = static_cast<int>(surface->height);
        surface->heldDamage.add(
            SkIRect::MakeLTRB(rect.left(), height - rect.bottom(), rect.right(), height - rect.top()));
    }
    surface->unseen = {};
    const std::vector<uint8_t>& buffer = *surface->held;
    if (outData) *outData = buffer.data();
    if (outSize) *outSize = static_cast<uint32_t>(buffer.size());
    if (outWidth) *outWidth = surface->width;
    if (outHeight) *outHeight = surface->height;
    if (outFrameId) *outFrameId = surface->frameId;
    view.clearStatus(kStatusPixelsReady);
    return true;
}

bool CpuTextureProvider::heldDamage(View& view, DamageRegion& outDamage) const {
    std::lock_guard lock(view.pixelsMutex());
    const auto* surface = static_cast<const CpuViewSurface*>(view.surface());
    if (!surface || !surface->held) {
        return false;
    }
    outDamage = surface->heldDamage;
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
