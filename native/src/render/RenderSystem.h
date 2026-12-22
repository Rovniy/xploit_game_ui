#pragma once

#include "core/HostTexture.h"
#include "core/View.h"
#include "core/ViewRegistry.h"
#include "core/interfaces/ITextureProvider.h"

#include <d3d12.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace xgu::render {

class D3D12GrContext;
class D3D12TextureProvider;
class CpuTextureProvider;

struct D3D12Handles {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    // Optional fence signalled by the host when a frame completes. `nextFenceValue`
    // is called on the submission thread when a resource is retired.
    ID3D12Fence* frameFence = nullptr;
    std::function<uint64_t()> nextFenceValue;
};

// Chooses the texture provider, owns the Skia D3D12 context and dispatches
// render events. One instance per process (owned by Runtime).
//
// Whoever paints holds the render mutex, for as long as it takes. The host's main
// thread and, apart from the CPU provider's frames, the runtime thread do without it,
// so neither waits for the GPU or for a shader:
// - The device mutex is held for a moment, to give a view or a host texture its first
//   surface and while the device is changed. Only the painting thread, with the render
//   mutex, replaces a surface that is there or takes it away.
// - A view that is being painted is pinned in the registry, and destroyView waits for
//   that one view.
// Lock order: render, device, view registry.
class RenderSystem {
public:
    explicit RenderSystem(ViewRegistry& views);
    ~RenderSystem();

    RenderSystem(const RenderSystem&) = delete;
    RenderSystem& operator=(const RenderSystem&) = delete;

    // --- device lifecycle (render/submission thread, or host main thread) ---
    void setD3D12Device(const D3D12Handles& handles);
    void setNoDevice();
    void shutdownDevice(bool waitIdle);
    // The device goes and comes back with setD3D12Device. Until then the provider stays
    // what it was: a view that is made meanwhile waits for its texture like the others.
    // The textures that the host has stay for two frames of the new device, as after a
    // resize: it has recorded frames that draw them, and may be about to wrap one. While
    // they are there no new one has the address of an old one either, by which the host
    // tells them apart. Those of a lost device go at once.
    void beforeReset();

    ProviderKind activeProvider() const;
    void setEventBase(int base) { eventBase_ = base; }
    int eventBase() const { return eventBase_; }

    // --- main thread ---
    // Resolves Auto to the active provider. Never null. Any thread.
    ITextureProvider* providerFor(View& view);
    // Gives a new view its surface and registers it.
    ViewId addView(std::unique_ptr<View> view);
    // Takes ownership of a view that is out of the registry; its surface is retired on
    // the submission thread.
    void destroyView(std::unique_ptr<View> view);
    void* nativeTexture(View& view, uint32_t* outWidth, uint32_t* outHeight);
    bool acquirePixels(View& view, const void** outData, uint32_t* outSize, uint32_t* outWidth, uint32_t* outHeight,
                       uint64_t* outFrameId);
    void releasePixels(View& view);
    // See CpuTextureProvider::heldDamage.
    bool borrowedDamage(View& view, DamageRegion& outDamage) const;

    // --- textures of the host, main thread ---
    // Null for an empty size.
    std::shared_ptr<HostTexture> createTexture(uint32_t width, uint32_t height);
    HostTextures& textures() { return textures_; }
    // The texture the host draws into, created on the first call; null without a
    // D3D12 device. Another one after the device was reset, and that one is empty.
    void* nativeTexture(HostTexture& texture);

    // Paints immediately on the calling thread (CPU provider only). Returns false
    // for GPU providers, whose frames wait for XGU_EVT_PAINT.
    bool paintIfCpu(View& view);
    // How many threads the CPU provider may use for a frame, with the one that paints.
    void setRasterThreads(int threads);

    // --- shader warm-up, any thread; see core/WarmUp.h ---
    // Every XGU_EVT_WARM_UP takes one step: the Skia context first, then a frame each.
    // The frames may come later than the number of them; until then the events after
    // the first do nothing.
    void expectWarmUpFrames(int count);
    void setWarmUpFrames(std::vector<DisplayList> frames);
    // 0 without a D3D12 device, whose shaders are the only ones there are.
    int warmUpRemaining() const;

    // --- submission thread ---
    void handleRenderEvent(int eventId, void* data);
    bool paintView(View& view);
    void collectGarbage();

    D3D12GrContext* grContext() const { return context_.get(); }

    // Any thread: XGU_EVT_GC has something to free. That is a surface of a closed or
    // resized view, or what Skia keeps for a next frame that does not come.
    bool hasGarbage() const {
        return hasGarbage_.load(std::memory_order_acquire) ||
               Clock::now().time_since_epoch().count() >= cleanUpAt_.load(std::memory_order_relaxed);
    }

    // How long the GPU memory of Skia is kept without being used: the textures that
    // blurs and layers are drawn into, which are large and cost nothing to make, and
    // everything else, above all the pictures, which would have to be uploaded again.
    struct KeepFor {
        std::chrono::milliseconds targets{2000};
        std::chrono::milliseconds pictures{10000};
    };
    void setKeepFor(KeepFor keepFor); // for the tests, which do not wait; counts for the last frame too

private:
    using Clock = std::chrono::steady_clock;
    static constexpr Clock::rep kNever = std::numeric_limits<Clock::rep>::max();

    // These two have mutex_ and the device mutex held by the caller.
    void releaseDevice(bool waitIdle);
    std::vector<std::unique_ptr<ViewSurface>> texturesOfHost();
    // For a D3D12 view that has none, if there is a device. Any thread.
    void createFirstSurface(View& view); // the device mutex held by the caller
    void warmUpNext();
    void drewWithSkia(); // mutex_ held by the caller
    // True when the device is gone. Then every view of it has lost its surface and says so,
    // and Skia is not to be asked for anything until there is another device: it does not
    // check what a removed one gives it. `inFrame` right after Skia was at work.
    bool noticeDeviceLoss(bool inFrame); // mutex_ held by the caller
    void flushPendingRetires();
    void updateGarbageFlag(); // mutex_ held by the caller
    // Any thread, whatever locks it holds: see HostTexture::Retire.
    void retireLater(std::unique_ptr<ViewSurface> surface);
    // The GPU objects of every texture; the host draws its pictures again.
    void dropTextures(); // mutex_ held by the caller

    ViewRegistry& views_;
    mutable std::recursive_mutex mutex_;
    std::unique_ptr<D3D12GrContext> context_;
    std::unique_ptr<D3D12TextureProvider> d3d12_;
    std::unique_ptr<CpuTextureProvider> cpu_;
    HostTextures textures_;
    std::mutex retireMutex_; // the innermost lock; guards the two below
    std::vector<std::unique_ptr<ViewSurface>> pendingRetire_;
    std::atomic<bool> hasGarbage_{false};
    KeepFor keepFor_;                          // guarded by mutex_
    Clock::time_point lastDrawn_;              // guarded by mutex_
    std::atomic<Clock::rep> cleanUpAt_{kNever}; // when an idle host has to send a GC event
    std::atomic<ProviderKind> active_{ProviderKind::None};
    int eventBase_ = 0;
    std::atomic<bool> deviceLost_{false};
    std::vector<DisplayList> warmUpFrames_; // guarded by mutex_
    std::atomic<int> warmUpSteps_{0};
    std::atomic<int> warmUpDone_{0};
};

} // namespace xgu::render
