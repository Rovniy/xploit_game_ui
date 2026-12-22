#pragma once

#include "core/Crew.h"
#include "core/interfaces/ITextureProvider.h"
#include "render/DamageRegion.h"
#include "render/skia/ScaledImages.h"

#include <include/core/SkBitmap.h>
#include <include/core/SkRect.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace xgu::render {

struct CpuViewSurface final : ViewSurface {
    // --- the painting thread, under the render mutex ---
    SkBitmap raster;
    // Where each buffer is behind `raster`, in the coordinates of the page. The two
    // take turns, so either one has missed more than the latest frame.
    DamageRegion stale[2];
    std::unique_ptr<ScaledImages> scaled;

    // --- both sides, under View::pixelsMutex() ---
    using Pixels = std::shared_ptr<std::vector<uint8_t>>;
    Pixels buffers[2];
    // What the host borrowed and has not released. It may belong to a surface
    // that was replaced since; sharing it keeps the memory alive.
    Pixels held;
    DamageRegion unseen;      // painted since the host borrowed pixels the last time
    DamageRegion heldDamage;  // where `held` differs from what it borrowed before, in rows of the buffer
    int front = -1;           // index of the buffer the host may read; -1 = none yet
    bool fresh = false;       // a frame newer than the last acquire is available
    bool pendingSwap = false; // a frame was painted while the host held `front`
    uint64_t frameId = 0;
};

// Software provider: Skia raster surface + pixel buffer that the host uploads
// with Texture2D.LoadRawTextureData. Used when Unity runs without D3D12
// (D3D11, -nographics), for headless tools and for pixel-exact tests.
//
// The page is drawn upright and copied into the buffers bottom-up (Unity convention).
//
// A large area is drawn in bands, by several threads if it is given them. They sleep while
// there is nothing to do, and do not exist before there was.
class CpuTextureProvider final : public ITextureProvider {
public:
    CpuTextureProvider();
    ~CpuTextureProvider() override;

    // With the one that paints; 1, which is how it starts, for no others. Under the render
    // mutex, as painting is. Ends those there are.
    void setThreads(int threads);

    ProviderKind kind() const override { return ProviderKind::Cpu; }

    bool ensureSurface(View& view) override;
    bool paint(View& view, const DisplayList& frame) override;
    void retire(std::unique_ptr<ViewSurface> surface) override { surface.reset(); }
    void collectGarbage() override {}
    bool acquirePixels(View& view, const void** outData, uint32_t* outSize, uint32_t* outWidth,
                       uint32_t* outHeight, uint64_t* outFrameId) override;
    void releasePixels(View& view) override;
    // Where the borrowed pixels differ from those that were borrowed before them, with y
    // counted from the first row of the buffer. False when none are borrowed.
    bool heldDamage(View& view, DamageRegion& outDamage) const;
    void releaseAll(bool) override {}

private:
    int bandsFor(const SkIRect& area) const;
    void inParts(int parts, const std::function<void(int)>& work);

    int threads_ = 1;
    std::unique_ptr<Crew> crew_;
};

} // namespace xgu::render
