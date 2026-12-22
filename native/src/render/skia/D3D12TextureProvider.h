#pragma once

#include "core/interfaces/ITextureProvider.h"
#include "render/skia/D3D12GrContext.h"

#include <include/core/SkImage.h>
#include <include/core/SkSurface.h>
#include <include/gpu/ganesh/GrBackendSurface.h>

#include <d3d12.h>
#include <wrl/client.h>

#include <functional>
#include <vector>

namespace xgu::render {

// Per-view D3D12 surface: a plugin-owned committed resource that Unity wraps
// with Texture2D.CreateExternalTexture, plus the Skia surface around it.
struct D3D12ViewSurface final : ViewSurface {
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    // Copy provider only: what the host gets instead of `resource`.
    Microsoft::WRL::ComPtr<ID3D12Resource> shared;
    GrBackendTexture backendTexture;
    sk_sp<SkSurface> surface; // created on the submission thread on first paint
    bool wrapped = false;

    void* hostTexture() const override { return shared ? shared.Get() : resource.Get(); }
};

// A texture of the host on the GPU: the host copies its picture into it, and Skia
// only reads it. With mipmaps, because pages show icons smaller than they are.
struct D3D12HostSurface final : ViewSurface {
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    sk_sp<SkImage> image; // created on the submission thread on first paint

    void* hostTexture() const override { return resource.Get(); }
};

// Only the texture that the host has of another surface, for as long as the host may
// draw it. Nothing of Skia, whose context goes in a reset.
struct D3D12HostsTexture final : ViewSurface {
    explicit D3D12HostsTexture(const ViewSurface& of) : resource(static_cast<ID3D12Resource*>(of.hostTexture())) {}
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;

    void* hostTexture() const override { return resource.Get(); }
};

// Both D3D12 providers. XGU_PROVIDER_D3D12_EXTERNAL gives the host the texture
// Skia paints into. A host that blends in linear light reads it through an sRGB
// view, which D3D12 allows on a typeless texture only, and Skia can only paint
// into a typed one. XGU_PROVIDER_D3D12_COPY is for such a host: it gets a second,
// typeless texture, and what a frame changed is copied there.
//
// Resources are created in D3D12_RESOURCE_STATE_COMMON with
// ALLOW_RENDER_TARGET | ALLOW_SIMULTANEOUS_ACCESS. Skia's flush with
// BackendSurfaceAccess::kPresent leaves them in PRESENT (== COMMON); D3D12
// then promotes implicitly when Unity samples and decays back to COMMON after
// each ExecuteCommandLists, so Skia's tracked state stays correct.
class D3D12TextureProvider final : public ITextureProvider {
public:
    using FenceValueFn = std::function<uint64_t()>;

    explicit D3D12TextureProvider(D3D12GrContext& context);
    ~D3D12TextureProvider() override;

    // Fence used to defer destruction until the GPU finished using a resource.
    // `nextValue` must be callable on the submission thread. Both may be null;
    // retire() then waits for the GPU synchronously.
    void setFrameFence(ID3D12Fence* fence, FenceValueFn nextValue);

    ProviderKind kind() const override { return ProviderKind::D3D12External; }

    // Submission thread.
    bool ensureSurface(View& view) override;
    bool paint(View& view, const DisplayList& frame) override;
    // Paints a frame as paint() does, into a texture of its own
    // that nobody is shown, and which dropUnseen() gives back.
    void paintUnseen(const DisplayList& frame);
    void dropUnseen();
    void retire(std::unique_ptr<ViewSurface> surface) override;
    void collectGarbage() override;
    bool hasRetired() const { return !retired_.empty(); }
    std::vector<const ViewSurface*> retired() const;
    bool acquirePixels(View&, const void**, uint32_t*, uint32_t*, uint32_t*, uint64_t*) override { return false; }
    void releasePixels(View&) override {}
    void releaseAll(bool waitIdle) override;

    // --- any thread, under the device mutex or the render mutex; no Skia objects ---
    // Gives a view that has no surface its first one, before there is a frame to paint.
    void createFirstSurface(View& view);
    std::unique_ptr<D3D12ViewSurface> createSurface(uint32_t width, uint32_t height, TextureFormat format,
                                                    bool copied);

    // Null without a device.
    std::unique_ptr<ViewSurface> createHostSurface(uint32_t width, uint32_t height);

private:
    struct Retired {
        std::unique_ptr<ViewSurface> surface;
        uint64_t fenceValue = 0;
    };

    // One submitted copy. The allocator can be used again once the GPU is past it.
    struct CopyAllocator {
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
        uint64_t fenceValue = 0;
    };

    std::unique_ptr<ViewSurface> createViewSurface(const View& view, uint32_t width, uint32_t height);
    bool wrapSurface(D3D12ViewSurface& surface);
    // What a page shows of the host's texture; null when there is nothing yet.
    sk_sp<SkImage> hostImage(HostTexture& texture);
    Microsoft::WRL::ComPtr<ID3D12Resource> createTexture(uint32_t width, uint32_t height, DXGI_FORMAT format,
                                                         D3D12_RESOURCE_FLAGS flags, const wchar_t* name,
                                                         uint16_t mipLevels = 1) const;
    // Copies what was painted to the texture of the host.
    bool copyToShared(const D3D12ViewSurface& surface, const DamageRegion& painted);
    void waitForCopies();

    D3D12GrContext& context_;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    FenceValueFn nextFenceValue_;
    std::unique_ptr<D3D12ViewSurface> unseen_;
    std::vector<Retired> retired_;
    std::vector<CopyAllocator> copyAllocators_;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> copyList_;
    Microsoft::WRL::ComPtr<ID3D12Fence> copyFence_;
    uint64_t copyFenceValue_ = 0;
};

} // namespace xgu::render
