#include "render/RenderSystem.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <utility>

#include "core/Log.h"
#include "render/skia/CpuTextureProvider.h"
#include "render/skia/D3D12GrContext.h"
#include "render/skia/D3D12TextureProvider.h"

#include <xploit_game_ui/xgu.h>

namespace xgu::render {
namespace {

// A frame that ends with an exception, out of memory say, is one that failed: what it
// should have changed is still missing from the surface.
bool paintFrame(ITextureProvider& provider, View& view, const DisplayList& frame) {
    try {
        return provider.paint(view, frame);
    } catch (...) {
        logException("painting a frame");
        return false;
    }
}

} // namespace

RenderSystem::RenderSystem(ViewRegistry& views)
    : views_(views), context_(std::make_unique<D3D12GrContext>()),
      d3d12_(std::make_unique<D3D12TextureProvider>(*context_)), cpu_(std::make_unique<CpuTextureProvider>()) {}

RenderSystem::~RenderSystem() { shutdownDevice(false); }

void RenderSystem::setD3D12Device(const D3D12Handles& handles) {
    std::lock_guard lock(mutex_);
    std::lock_guard deviceLock(context_->deviceMutex());
    context_->setDevice(handles.device, handles.queue);
    d3d12_->setFrameFence(handles.frameFence, handles.nextFenceValue);
    warmUpDone_ = 0; // the shaders went with the context
    active_ = ProviderKind::D3D12External;
    deviceLost_ = false;
    XGU_LOG_INFO("Render provider: D3D12");
}

void RenderSystem::setNoDevice() {
    std::lock_guard lock(mutex_);
    active_ = ProviderKind::Cpu;
    XGU_LOG_INFO("Render provider: CPU raster");
}

bool RenderSystem::noticeDeviceLoss(bool inFrame) {
    if (deviceLost_ || !context_->isDeviceLost()) {
        return deviceLost_;
    }
    XGU_LOG_ERROR("RenderSystem: the graphics device is lost");
    std::lock_guard deviceLock(context_->deviceMutex());
    deviceLost_ = true;
    context_->abandonContext(inFrame);
    cleanUpAt_ = kNever;
    d3d12_->releaseAll(false);
    dropTextures();
    updateGarbageFlag();
    views_.forEach([](ViewId, View& view) {
        if (view.provider() == ProviderKind::Cpu) {
            return; // its pixels are in main memory, and the host may be reading them
        }
        view.setStatus(kStatusDeviceLost);
        view.takeSurface().reset();
    });
    return true;
}

void RenderSystem::shutdownDevice(bool waitIdle) {
    std::lock_guard lock(mutex_);
    std::lock_guard deviceLock(context_->deviceMutex());
    releaseDevice(waitIdle);
    if (active_ == ProviderKind::D3D12External || active_ == ProviderKind::D3D12Copy) {
        active_ = ProviderKind::None;
    }
}

void RenderSystem::beforeReset() {
    std::lock_guard lock(mutex_);
    std::lock_guard deviceLock(context_->deviceMutex());
    std::vector<std::unique_ptr<ViewSurface>> kept;
    if (!context_->isDeviceLost()) { // Windows makes no new device while anything holds a lost one
        kept = texturesOfHost();
    }
    releaseDevice(true);
    std::lock_guard retireLock(retireMutex_);
    std::ranges::move(kept, std::back_inserter(pendingRetire_));
    hasGarbage_ = !pendingRetire_.empty();
}

std::vector<std::unique_ptr<ViewSurface>> RenderSystem::texturesOfHost() {
    std::vector<std::unique_ptr<ViewSurface>> textures;
    const auto add = [&textures](const ViewSurface* surface) {
        if (surface && surface->hostTexture()) {
            textures.push_back(std::make_unique<D3D12HostsTexture>(*surface));
        }
    };
    views_.forEach([&add](ViewId, View& view) { add(view.surface()); });
    for (const std::shared_ptr<HostTexture>& texture : textures_.alive()) {
        add(texture->surface());
    }
    // Those of closed and resized views, which the host may not have heard of either.
    std::ranges::for_each(d3d12_->retired(), add);
    std::lock_guard retireLock(retireMutex_);
    for (const std::unique_ptr<ViewSurface>& surface : pendingRetire_) {
        add(surface.get());
    }
    return textures;
}

void RenderSystem::releaseDevice(bool waitIdle) {
    d3d12_->releaseAll(waitIdle); // first: it waits for the copies into the textures freed below
    views_.forEach([](ViewId, View& view) {
        if (view.provider() == ProviderKind::D3D12External || view.provider() == ProviderKind::D3D12Copy) {
            view.takeSurface().reset();
            view.invalidateFrame(); // the texture that comes after the reset is empty
        }
    });
    dropTextures();
    updateGarbageFlag();
    d3d12_->setFrameFence(nullptr, nullptr); // Windows gives out no new device while anything holds a lost one
    context_->reset();
    cleanUpAt_ = kNever;
}

ProviderKind RenderSystem::activeProvider() const { return active_; }

ITextureProvider* RenderSystem::providerFor(View& view) {
    ProviderKind kind = view.provider();
    if (kind == ProviderKind::Auto) {
        const ProviderKind active = active_;
        view.resolveProvider(active == ProviderKind::None ? ProviderKind::Cpu : active);
        kind = view.provider();
    }
    if (kind == ProviderKind::Cpu) {
        return cpu_.get();
    }
    return d3d12_.get();
}

void RenderSystem::createFirstSurface(View& view) {
    if (!deviceLost_ && context_->hasDevice()) {
        d3d12_->createFirstSurface(view);
    }
}

ViewId RenderSystem::addView(std::unique_ptr<View> view) {
    if (providerFor(*view) == cpu_.get()) {
        cpu_->ensureSurface(*view);
        return views_.add(std::move(view));
    }
    std::lock_guard lock(context_->deviceMutex()); // or a reset between the two would not find the view
    createFirstSurface(*view); // Skia hears of it when the view is first painted
    return views_.add(std::move(view));
}

void RenderSystem::destroyView(std::unique_ptr<View> view) {
    if (!view) {
        return;
    }
    views_.waitUntilUnpinned(*view);
    std::unique_ptr<ViewSurface> surface = view->takeSurface();
    view->mailbox().clear();
    if (!surface) {
        return;
    }
    if (view->provider() == ProviderKind::Cpu) {
        cpu_->retire(std::move(surface));
        return;
    }
    retireLater(std::move(surface));
}

void RenderSystem::retireLater(std::unique_ptr<ViewSurface> surface) {
    // GPU surfaces need a fence value that is only obtainable on the submission
    // thread; hand them over via the next PAINT/GC event.
    std::lock_guard lock(retireMutex_);
    pendingRetire_.push_back(std::move(surface));
    hasGarbage_.store(true, std::memory_order_release);
}

std::shared_ptr<HostTexture> RenderSystem::createTexture(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) {
        return nullptr;
    }
    return textures_.create(width, height,
                            [this](std::unique_ptr<ViewSurface> surface) { retireLater(std::move(surface)); });
}

void* RenderSystem::nativeTexture(HostTexture& texture) {
    if (void* native = texture.nativeTexture()) {
        return native;
    }
    std::lock_guard lock(context_->deviceMutex());
    if (!deviceLost_ && context_->hasDevice()) {
        texture.setSurface(d3d12_->createHostSurface(texture.width(), texture.height()));
    }
    return texture.nativeTexture();
}

void RenderSystem::dropTextures() {
    for (const std::shared_ptr<HostTexture>& texture : textures_.alive()) {
        texture->setSurface(nullptr);
    }
    std::lock_guard lock(retireMutex_);
    pendingRetire_.clear();
}

void* RenderSystem::nativeTexture(View& view, uint32_t* outWidth, uint32_t* outHeight) {
    if (void* texture = view.hostTexture(outWidth, outHeight)) {
        return texture;
    }
    // The device was not there yet when the view was created, or has been reset.
    if (providerFor(view) == d3d12_.get()) {
        std::lock_guard lock(context_->deviceMutex());
        createFirstSurface(view);
    }
    return view.hostTexture(outWidth, outHeight);
}

bool RenderSystem::acquirePixels(View& view, const void** outData, uint32_t* outSize, uint32_t* outWidth,
                                 uint32_t* outHeight, uint64_t* outFrameId) {
    // Without the render mutex: the host asks every frame and must not wait for
    // one that is being painted. The provider has a lock of its own for this.
    return view.provider() == ProviderKind::Cpu &&
           cpu_->acquirePixels(view, outData, outSize, outWidth, outHeight, outFrameId);
}

void RenderSystem::releasePixels(View& view) {
    if (view.provider() == ProviderKind::Cpu) {
        cpu_->releasePixels(view);
    }
}

bool RenderSystem::borrowedDamage(View& view, DamageRegion& outDamage) const {
    return view.provider() == ProviderKind::Cpu && cpu_->heldDamage(view, outDamage);
}

bool RenderSystem::paintIfCpu(View& view) {
    if (providerFor(view) != cpu_.get()) {
        return false; // before the lock, or the page would wait for the GPU
    }
    std::lock_guard lock(mutex_);
    std::optional<DisplayList> frame = view.mailbox().take();
    if (!frame || !frame->valid()) {
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    const bool painted = paintFrame(*cpu_, view, *frame);
    if (!painted) {
        if (ViewSurface* surface = view.surface()) surface->needsFullPaint = true;
    }
    view.framePainted(painted);
    view.recordRasterMs(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    return painted;
}

void RenderSystem::setRasterThreads(int threads) {
    std::lock_guard lock(mutex_);
    cpu_->setThreads(threads);
}

void RenderSystem::expectWarmUpFrames(int count) { warmUpSteps_ = count + 1; }

void RenderSystem::setWarmUpFrames(std::vector<DisplayList> frames) {
    std::lock_guard lock(mutex_);
    warmUpFrames_ = std::move(frames);
    expectWarmUpFrames(static_cast<int>(warmUpFrames_.size()));
}

int RenderSystem::warmUpRemaining() const {
    return active_ == ProviderKind::D3D12External && !deviceLost_ ? std::max(0, warmUpSteps_ - warmUpDone_) : 0;
}

void RenderSystem::warmUpNext() {
    std::lock_guard lock(mutex_);
    if (warmUpRemaining() == 0 || noticeDeviceLoss(false)) {
        return;
    }
    const auto frame = static_cast<size_t>(warmUpDone_.load());
    if (frame == 0) {
        if (!context_->ensureContext()) {
            warmUpDone_ = warmUpSteps_.load(); // or the host would try for ever
            return;
        }
    } else if (frame > warmUpFrames_.size()) {
        return; // not recorded yet
    } else {
        try {
            d3d12_->paintUnseen(warmUpFrames_[frame - 1]);
        } catch (...) {
            logException("warming up"); // the step counts, or the host would try for ever
        }
        drewWithSkia();
        if (noticeDeviceLoss(true)) {
            return;
        }
    }
    if (++warmUpDone_ == warmUpSteps_) {
        d3d12_->dropUnseen();
    }
}

void RenderSystem::handleRenderEvent(int eventId, void* data) {
    const int offset = eventId - eventBase_;
    switch (offset) {
    case XGU_EVT_PAINT: {
        const ViewId id = static_cast<ViewId>(reinterpret_cast<uintptr_t>(data));
        std::lock_guard lock(mutex_);
        if (const ViewRegistry::Pin view = views_.pin(id)) {
            paintView(*view);
        }
        flushPendingRetires();
        collectGarbage();
        break;
    }
    case XGU_EVT_WARM_UP:
        warmUpNext();
        collectGarbage();
        break;
    case XGU_EVT_GC:
        flushPendingRetires();
        collectGarbage();
        break;
    case XGU_EVT_TEXTURE: {
        // Here and not in the call that asks for it: a frame painted from now on is
        // submitted after the commands that drew the new contents.
        const HostTextureId id = static_cast<HostTextureId>(reinterpret_cast<uintptr_t>(data));
        std::lock_guard lock(mutex_);
        if (const std::shared_ptr<HostTexture> texture = textures_.find(id)) {
            views_.forEach([&texture](ViewId, View& view) { view.mailbox().refresh(*texture); });
        }
        break;
    }
    default:
        XGU_LOG_WARNING("RenderSystem: unknown render event %d (base %d)", eventId, eventBase_);
        break;
    }
}

bool RenderSystem::paintView(View& view) {
    std::lock_guard lock(mutex_);
    if (noticeDeviceLoss(false)) {
        view.setStatus(kStatusDeviceLost);
        return false;
    }
    ITextureProvider* provider = providerFor(view);
    if (provider == d3d12_.get() && !context_->hasDevice()) {
        return false;
    }
    std::optional<DisplayList> frame = view.mailbox().take();
    if (!frame || !frame->valid()) {
        // Nothing new; still make sure the surface exists (resize without content).
        provider->ensureSurface(view);
        return true;
    }
    const bool ok = paintFrame(*provider, view, *frame);
    if (provider == d3d12_.get()) {
        drewWithSkia();
    }
    if (ok) {
        view.setStatus(kStatusTextureReady);
    } else if (ViewSurface* surface = view.surface()) {
        surface->needsFullPaint = true; // the taken frame's damage was not applied
    }
    view.framePainted(ok);
    if (!ok) {
        noticeDeviceLoss(true);
    }
    return ok;
}

void RenderSystem::flushPendingRetires() {
    std::lock_guard lock(mutex_);
    if (active_ == ProviderKind::D3D12External && !context_->hasDevice()) {
        return; // in a reset: there are no frames to count
    }
    std::vector<std::unique_ptr<ViewSurface>> surfaces;
    {
        std::lock_guard retireLock(retireMutex_);
        surfaces = std::exchange(pendingRetire_, {});
    }
    for (auto& surface : surfaces) {
        d3d12_->retire(std::move(surface));
    }
}

void RenderSystem::setKeepFor(KeepFor keepFor) {
    std::lock_guard lock(mutex_);
    keepFor_ = keepFor;
    if (cleanUpAt_ != kNever) {
        cleanUpAt_ = (lastDrawn_ + keepFor_.targets).time_since_epoch().count();
    }
}

void RenderSystem::drewWithSkia() {
    lastDrawn_ = Clock::now();
    cleanUpAt_ = (lastDrawn_ + keepFor_.targets).time_since_epoch().count();
}

void RenderSystem::collectGarbage() {
    std::lock_guard lock(mutex_);
    d3d12_->collectGarbage();
    GrDirectContext* ctx = context_->context();
    if (!ctx) {
        cleanUpAt_ = kNever;
        updateGarbageFlag();
        return;
    }
    ctx->checkAsyncWorkCompletion();
    // Not by the age of each resource once nothing is drawn: Skia counts from when it
    // hears that the GPU is done with one, and after the last frame that is only now.
    const Clock::duration idle = Clock::now() - lastDrawn_;
    if (idle >= keepFor_.pictures) {
        ctx->purgeUnlockedResources(GrPurgeResourceOptions::kAllResources);
        cleanUpAt_ = kNever;
    } else if (idle >= keepFor_.targets) {
        ctx->purgeUnlockedResources(GrPurgeResourceOptions::kScratchResourcesOnly);
        cleanUpAt_ = (lastDrawn_ + keepFor_.pictures).time_since_epoch().count();
    } else {
        ctx->performDeferredCleanup(keepFor_.targets, GrPurgeResourceOptions::kScratchResourcesOnly);
        ctx->performDeferredCleanup(keepFor_.pictures);
    }
    updateGarbageFlag();
}

void RenderSystem::updateGarbageFlag() {
    std::lock_guard lock(retireMutex_);
    hasGarbage_.store(!pendingRetire_.empty() || d3d12_->hasRetired(), std::memory_order_release);
}

} // namespace xgu::render
