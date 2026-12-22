#include "render/skia/D3D12TextureProvider.h"

#include "core/Log.h"
#include "render/skia/HostImageCanvas.h"

#include <include/core/SkCanvas.h>
#include <include/core/SkColorSpace.h>
#include <include/core/SkSurfaceProps.h>
#include <include/gpu/ganesh/GrDirectContext.h>
#include <include/gpu/ganesh/GrTypes.h>
#include <include/gpu/ganesh/SkImageGanesh.h>
#include <include/gpu/ganesh/SkSurfaceGanesh.h>
#include <include/gpu/ganesh/d3d/GrD3DBackendSurface.h>
#include <include/gpu/ganesh/d3d/GrD3DTypes.h>

#include <algorithm>
#include <bit>
#include <iterator>

namespace xgu::render {
namespace {

DXGI_FORMAT toDxgiFormat(TextureFormat format) {
    switch (format) {
    case TextureFormat::BGRA8:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case TextureFormat::RGBA8:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    }
    return DXGI_FORMAT_B8G8R8A8_UNORM;
}

DXGI_FORMAT toTypelessFormat(TextureFormat format) {
    return format == TextureFormat::RGBA8 ? DXGI_FORMAT_R8G8B8A8_TYPELESS : DXGI_FORMAT_B8G8R8A8_TYPELESS;
}

SkColorType toSkColorType(TextureFormat format) {
    switch (format) {
    case TextureFormat::BGRA8:
        return kBGRA_8888_SkColorType;
    case TextureFormat::RGBA8:
        return kRGBA_8888_SkColorType;
    }
    return kBGRA_8888_SkColorType;
}

} // namespace

D3D12TextureProvider::D3D12TextureProvider(D3D12GrContext& context) : context_(context) {}

D3D12TextureProvider::~D3D12TextureProvider() { releaseAll(false); }

void D3D12TextureProvider::setFrameFence(ID3D12Fence* fence, FenceValueFn nextValue) {
    fence_ = fence;
    nextFenceValue_ = std::move(nextValue);
}

Microsoft::WRL::ComPtr<ID3D12Resource> D3D12TextureProvider::createTexture(uint32_t width, uint32_t height,
                                                                           DXGI_FORMAT format,
                                                                           D3D12_RESOURCE_FLAGS flags,
                                                                           const wchar_t* name,
                                                                           uint16_t mipLevels) const {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = mipLevels;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = flags;

    Microsoft::WRL::ComPtr<ID3D12Resource> texture;
    const HRESULT hr = context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                                  D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                                  IID_PPV_ARGS(&texture));
    if (FAILED(hr)) {
        XGU_LOG_ERROR("D3D12TextureProvider: CreateCommittedResource(%ux%u) failed: 0x%08lX", width, height,
                      static_cast<unsigned long>(hr));
        return nullptr;
    }
    texture->SetName(name);
    return texture;
}

std::unique_ptr<D3D12ViewSurface> D3D12TextureProvider::createSurface(uint32_t width, uint32_t height,
                                                                      TextureFormat format, bool copied) {
    if (!context_.device() || width == 0 || height == 0) {
        return nullptr;
    }
    auto surface = std::make_unique<D3D12ViewSurface>();
    surface->resource = createTexture(
        width, height, toDxgiFormat(format),
        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS,
        L"xploit_game_ui view texture");
    if (!surface->resource) {
        return nullptr;
    }
    if (copied) {
        surface->shared = createTexture(width, height, toTypelessFormat(format),
                                        D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS,
                                        L"xploit_game_ui shared view texture");
        if (!surface->shared) {
            return nullptr;
        }
    }
    surface->width = width;
    surface->height = height;
    surface->format = format;
    return surface;
}

std::unique_ptr<ViewSurface> D3D12TextureProvider::createHostSurface(uint32_t width, uint32_t height) {
    if (!context_.device() || width == 0 || height == 0) {
        return nullptr;
    }
    auto surface = std::make_unique<D3D12HostSurface>();
    // All the levels down to 1x1. A new resource is cleared, so it is transparent
    // until the host has drawn something.
    surface->resource = createTexture(width, height, toDxgiFormat(TextureFormat::RGBA8),
                                      D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS, L"xploit_game_ui host texture",
                                      static_cast<uint16_t>(std::bit_width(std::max(width, height))));
    if (!surface->resource) {
        return nullptr;
    }
    surface->width = width;
    surface->height = height;
    surface->format = TextureFormat::RGBA8;
    return surface;
}

sk_sp<SkImage> D3D12TextureProvider::hostImage(HostTexture& texture) {
    D3D12HostSurface* surface = nullptr;
    {
        // The host may be creating it. Once there, it stays for as long as this thread
        // has the render mutex.
        std::lock_guard lock(context_.deviceMutex());
        surface = static_cast<D3D12HostSurface*>(texture.surface());
    }
    if (!surface) {
        return texture.pixels(); // a host that has its picture in main memory only
    }
    if (!surface->image) {
        GrD3DTextureResourceInfo info;
        surface->resource->AddRef();
        info.fResource.reset(surface->resource.Get());
        info.fResourceState = D3D12_RESOURCE_STATE_COMMON;
        info.fFormat = toDxgiFormat(surface->format);
        info.fSampleCount = 1;
        info.fLevelCount = surface->resource->GetDesc().MipLevels;
        info.fSampleQualityPattern = 0;
        const GrBackendTexture backend = GrBackendTextures::MakeD3D(
            static_cast<int>(surface->width), static_cast<int>(surface->height), info, "xgu-host");
        // kBottomLeft: the host's textures start with the bottom row. The image stays
        // the same when the host draws into the texture again: Skia keeps nothing of
        // its contents, since it has mipmaps of its own.
        surface->image = SkImages::BorrowTextureFrom(context_.context(), backend, kBottomLeft_GrSurfaceOrigin,
                                                     toSkColorType(surface->format), kPremul_SkAlphaType, nullptr);
        if (!surface->image) {
            XGU_LOG_ERROR("D3D12TextureProvider: SkImages::BorrowTextureFrom failed (%ux%u)", surface->width,
                          surface->height);
        }
    }
    return surface->image;
}

std::unique_ptr<ViewSurface> D3D12TextureProvider::createViewSurface(const View& view, uint32_t width,
                                                                     uint32_t height) {
    return createSurface(width, height, view.desc().format, view.provider() == ProviderKind::D3D12Copy);
}

void D3D12TextureProvider::createFirstSurface(View& view) {
    if (view.surface()) {
        return;
    }
    if (std::unique_ptr<ViewSurface> surface = createViewSurface(view, view.width(), view.height())) {
        view.setSurface(std::move(surface));
    }
}

bool D3D12TextureProvider::ensureSurface(View& view) {
    const uint32_t width = view.width();
    const uint32_t height = view.height();
    std::unique_ptr<ViewSurface> old;
    {
        std::lock_guard lock(context_.deviceMutex());
        const ViewSurface* current = view.surface();
        if (current && current->width == width && current->height == height) {
            return true;
        }
        std::unique_ptr<ViewSurface> fresh = createViewSurface(view, width, height);
        if (!fresh) {
            return false;
        }
        // Replaced in one step, so the host never finds the view without a texture.
        old = view.setSurface(std::move(fresh));
    }
    if (old) {
        retire(std::move(old));
        view.setStatus(kStatusTextureRecreated);
        view.clearStatus(kStatusTextureReady);
    }
    return true;
}

bool D3D12TextureProvider::wrapSurface(D3D12ViewSurface& surface) {
    if (surface.wrapped) {
        return true;
    }
    GrDirectContext* ctx = context_.context();
    if (!ctx) {
        return false;
    }

    GrD3DTextureResourceInfo info;
    surface.resource->AddRef();
    info.fResource.reset(surface.resource.Get());
    info.fResourceState = D3D12_RESOURCE_STATE_COMMON;
    info.fFormat = toDxgiFormat(surface.format);
    info.fSampleCount = 1;
    info.fLevelCount = 1;
    // Our resource is created with SampleDesc.Quality = 0. Skia's default here is
    // DXGI_STANDARD_MULTISAMPLE_QUALITY_PATTERN, which the D3D12 debug layer flags as a
    // PSO/RTV sample-desc mismatch (id 614) for single-sampled targets.
    info.fSampleQualityPattern = 0;

    surface.backendTexture = GrBackendTextures::MakeD3D(static_cast<int>(surface.width),
                                                        static_cast<int>(surface.height), info, "xgu-view");

    // No LCD text on a transparent UI layer.
    SkSurfaceProps props(0, kUnknown_SkPixelGeometry);
    // kBottomLeft: Skia renders bottom-up so Unity (bottom-up UVs) shows it upright.
    surface.surface = SkSurfaces::WrapBackendTexture(ctx, surface.backendTexture, kBottomLeft_GrSurfaceOrigin, 1,
                                                     toSkColorType(surface.format), nullptr, &props);
    if (!surface.surface) {
        XGU_LOG_ERROR("D3D12TextureProvider: SkSurfaces::WrapBackendTexture failed (%ux%u)", surface.width,
                      surface.height);
        return false;
    }
    surface.wrapped = true;
    return true;
}

bool D3D12TextureProvider::paint(View& view, const DisplayList& frame) {
    if (!context_.ensureContext()) {
        return false;
    }
    if (!ensureSurface(view)) {
        return false;
    }
    auto* surface = static_cast<D3D12ViewSurface*>(view.surface());
    if (!surface || !wrapSurface(*surface)) {
        return false;
    }

    GrDirectContext* ctx = context_.context();
    SkCanvas* canvas = surface->surface->getCanvas();
    const DamageRegion painted =
        drawFrame(*canvas, frame, SkISize::Make(static_cast<int>(surface->width), static_cast<int>(surface->height)),
                  surface->needsFullPaint, [this](HostTexture& texture) { return hostImage(texture); });
    surface->needsFullPaint = false;

    GrFlushInfo flushInfo{};
    ctx->flush(surface->surface.get(), SkSurfaces::BackendSurfaceAccess::kPresent, flushInfo);
    ctx->submit(GrSyncCpu::kNo);
    ctx->checkAsyncWorkCompletion();

    if (surface->shared && !painted.isEmpty() && !copyToShared(*surface, painted)) {
        return false;
    }
    return !context_.isDeviceLost();
}

void D3D12TextureProvider::paintUnseen(const DisplayList& frame) {
    const auto width = static_cast<uint32_t>(frame.sizePx.width());
    const auto height = static_cast<uint32_t>(frame.sizePx.height());
    if (unseen_ && (unseen_->width != width || unseen_->height != height)) {
        dropUnseen();
    }
    if (!unseen_) {
        unseen_ = createSurface(width, height, TextureFormat::BGRA8, false);
    }
    if (!unseen_ || !wrapSurface(*unseen_)) {
        return;
    }
    drawFrame(*unseen_->surface->getCanvas(), frame, frame.sizePx, false,
              [](HostTexture&) -> sk_sp<SkImage> { return nullptr; });
    GrDirectContext* ctx = context_.context();
    ctx->flush(unseen_->surface.get(), SkSurfaces::BackendSurfaceAccess::kPresent, GrFlushInfo{});
    ctx->submit(GrSyncCpu::kNo);
}

void D3D12TextureProvider::dropUnseen() { retire(std::move(unseen_)); }

bool D3D12TextureProvider::copyToShared(const D3D12ViewSurface& surface, const DamageRegion& painted) {
    ID3D12Device* device = context_.device();
    if (!copyFence_ && FAILED(device->CreateFence(copyFenceValue_, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&copyFence_)))) {
        XGU_LOG_ERROR("D3D12TextureProvider: CreateFence failed");
        return false;
    }
    const uint64_t completed = copyFence_->GetCompletedValue();
    auto free = std::find_if(copyAllocators_.begin(), copyAllocators_.end(),
                             [completed](const CopyAllocator& entry) { return entry.fenceValue <= completed; });
    if (free == copyAllocators_.end()) {
        CopyAllocator fresh;
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&fresh.allocator)))) {
            XGU_LOG_ERROR("D3D12TextureProvider: CreateCommandAllocator failed");
            return false;
        }
        copyAllocators_.push_back(std::move(fresh));
        free = std::prev(copyAllocators_.end());
    } else if (FAILED(free->allocator->Reset())) {
        return false;
    }
    const HRESULT opened =
        copyList_ ? copyList_->Reset(free->allocator.Get(), nullptr)
                  : device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, free->allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&copyList_));
    if (FAILED(opened)) {
        XGU_LOG_ERROR("D3D12TextureProvider: cannot record a copy: 0x%08lX", static_cast<unsigned long>(opened));
        return false;
    }

    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = surface.resource.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION to = from;
    to.pResource = surface.shared.Get();
    // No barriers: both textures are in COMMON between command lists, and one with
    // simultaneous access is promoted from there to what a list does with it.
    for (const SkIRect& rect : painted.rects()) {
        // The textures are stored bottom-up.
        const D3D12_BOX box{static_cast<UINT>(rect.left()),
                            surface.height - static_cast<UINT>(rect.bottom()),
                            0,
                            static_cast<UINT>(rect.right()),
                            surface.height - static_cast<UINT>(rect.top()),
                            1};
        copyList_->CopyTextureRegion(&to, box.left, box.top, 0, &from, &box);
    }
    if (FAILED(copyList_->Close())) {
        copyList_.Reset();
        return false;
    }
    ID3D12CommandList* lists[] = {copyList_.Get()};
    context_.queue()->ExecuteCommandLists(1, lists);
    free->fenceValue = ++copyFenceValue_;
    return SUCCEEDED(context_.queue()->Signal(copyFence_.Get(), copyFenceValue_));
}

void D3D12TextureProvider::waitForCopies() {
    // A removed device completes every fence, so this cannot hang on one.
    if (copyFence_ && copyFence_->GetCompletedValue() < copyFenceValue_) {
        copyFence_->SetEventOnCompletion(copyFenceValue_, nullptr); // returns when it is reached
    }
}

void D3D12TextureProvider::retire(std::unique_ptr<ViewSurface> surface) {
    if (!surface) {
        return;
    }
    if (fence_ && nextFenceValue_) {
        // The host's main thread may be a frame ahead and have handed the old
        // texture to its renderer once more before it could hear of the new one.
        constexpr uint64_t kFramesAhead = 2;
        retired_.push_back(Retired{std::move(surface), nextFenceValue_() + kFramesAhead});
        return;
    }
    // No fence available: make sure the GPU is idle before freeing.
    if (GrDirectContext* ctx = context_.context()) {
        ctx->flush();
        ctx->submit(GrSyncCpu::kYes);
    }
    waitForCopies();
    surface.reset();
}

std::vector<const ViewSurface*> D3D12TextureProvider::retired() const {
    std::vector<const ViewSurface*> surfaces;
    for (const Retired& retired : retired_) {
        surfaces.push_back(retired.surface.get());
    }
    return surfaces;
}

void D3D12TextureProvider::collectGarbage() {
    if (retired_.empty()) {
        return;
    }
    if (!fence_) {
        retired_.clear();
        return;
    }
    const uint64_t completed = fence_->GetCompletedValue();
    std::erase_if(retired_, [completed](const Retired& r) { return r.fenceValue <= completed; });
}

void D3D12TextureProvider::releaseAll(bool waitIdle) {
    if (waitIdle) {
        if (GrDirectContext* ctx = context_.context()) {
            ctx->flush();
            ctx->submit(GrSyncCpu::kYes);
        }
    }
    waitForCopies();
    copyList_.Reset();
    copyAllocators_.clear();
    copyFence_.Reset();
    unseen_.reset();
    retired_.clear();
}

} // namespace xgu::render
