#include "render/skia/D3D12GrContext.h"

#include "core/Log.h"

#include <include/gpu/ganesh/GrContextOptions.h>
#include <include/gpu/ganesh/GrTypes.h>
#include <include/gpu/ganesh/d3d/GrD3DBackendContext.h>
#include <include/gpu/ganesh/d3d/GrD3DDirectContext.h>
#include <include/gpu/ganesh/d3d/GrD3DTypes.h>

#include <dxgi1_4.h>

#include <algorithm>
#include <cstdint>
#include <utility>

// The allocator that Skia makes for itself. It is not in the public headers, so this
// declares the one function that is called here.
class GrD3DAMDMemoryAllocator {
public:
    static sk_sp<GrD3DMemoryAllocator> Make(IDXGIAdapter* adapter, ID3D12Device* device);
};

namespace xgu::render {
namespace {

// Skia places its textures in shared heaps and draws into the ones for a blur without
// clearing them first. D3D12 does not allow that for a placed render target, whose
// compression data may be garbage from the one before it. A committed resource comes
// zeroed, so render targets are made that way, and all the rest is left to Skia.
class RenderTargetAllocator final : public GrD3DMemoryAllocator {
public:
    RenderTargetAllocator(sk_sp<GrD3DMemoryAllocator> base, Microsoft::WRL::ComPtr<ID3D12Device> device)
        : base_(std::move(base)), device_(std::move(device)) {}

    gr_cp<ID3D12Resource> createResource(D3D12_HEAP_TYPE heapType, const D3D12_RESOURCE_DESC* desc,
                                         D3D12_RESOURCE_STATES state, sk_sp<GrD3DAlloc>* allocation,
                                         const D3D12_CLEAR_VALUE* clearValue) override {
        // Skia may alias the memory of a texture it makes the smaller levels of.
        const bool plainTarget = heapType == D3D12_HEAP_TYPE_DEFAULT &&
                                 (desc->Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0 &&
                                 (desc->Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0 &&
                                 desc->MipLevels == 1;
        if (!plainTarget) {
            return base_->createResource(heapType, desc, state, allocation, clearValue);
        }
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = heapType;
        gr_cp<ID3D12Resource> resource;
        if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, desc, state, clearValue,
                                                    IID_PPV_ARGS(&resource)))) {
            return nullptr;
        }
        *allocation = sk_make_sp<GrD3DAlloc>(); // the resource owns its memory
        return resource;
    }

    gr_cp<ID3D12Resource> createAliasingResource(sk_sp<GrD3DAlloc>& allocation, uint64_t localOffset,
                                                 const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state,
                                                 const D3D12_CLEAR_VALUE* clearValue) override {
        return base_->createAliasingResource(allocation, localOffset, desc, state, clearValue);
    }

private:
    sk_sp<GrD3DMemoryAllocator> base_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
};

// A page whose pictures do not fit uploads all of them again for every frame, and the
// copies that the GPU is not done with yet take more memory than the limit saves. So
// an adapter that has the room gives more than Skia's 256 MB.
size_t resourceCacheLimit(IDXGIAdapter1* adapter, size_t least) {
    constexpr uint64_t kMost = 512ull * 1024 * 1024;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter3;
    DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
    if (FAILED(adapter->QueryInterface(IID_PPV_ARGS(&adapter3))) ||
        FAILED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory))) {
        return least;
    }
    return std::max(least, static_cast<size_t>(std::min(memory.Budget / 8, kMost)));
}

} // namespace

D3D12GrContext::~D3D12GrContext() { reset(); }

void D3D12GrContext::setDevice(ID3D12Device* device, ID3D12CommandQueue* queue) {
    device_ = device;
    queue_ = queue;
}

bool D3D12GrContext::ensureContext() {
    if (context_) {
        return true;
    }
    if (!hasDevice()) {
        XGU_LOG_ERROR("D3D12GrContext: no device/queue configured");
        return false;
    }

    // Resolve the adapter that owns the device (never assume adapter 0: the dev
    // machine has a discrete NVIDIA GPU and an AMD iGPU).
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    if (SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
        const LUID luid = device_->GetAdapterLuid();
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapterBase;
        if (SUCCEEDED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapterBase)))) {
            adapterBase.As(&adapter);
        }
    }
    if (!adapter) {
        XGU_LOG_ERROR("D3D12GrContext: failed to resolve the DXGI adapter for the device");
        return false;
    }

    GrD3DBackendContext backend;
    adapter->AddRef();
    backend.fAdapter.reset(adapter.Get());
    device_->AddRef();
    backend.fDevice.reset(device_.Get());
    queue_->AddRef();
    backend.fQueue.reset(queue_.Get());
    sk_sp<GrD3DMemoryAllocator> allocator = GrD3DAMDMemoryAllocator::Make(adapter.Get(), device_.Get());
    if (!allocator) {
        XGU_LOG_ERROR("D3D12GrContext: failed to create the memory allocator");
        return false;
    }
    backend.fMemoryAllocator = sk_make_sp<RenderTargetAllocator>(std::move(allocator), device_);
    backend.fProtectedContext = skgpu::Protected::kNo;

    GrContextOptions options;
    options.fSuppressPrints = false;
    options.fReducedShaderVariations = true;

    context_ = GrDirectContexts::MakeD3D(backend, options);
    if (!context_) {
        XGU_LOG_ERROR("D3D12GrContext: GrDirectContexts::MakeD3D failed");
        return false;
    }
    context_->setResourceCacheLimit(resourceCacheLimit(adapter.Get(), context_->getResourceCacheLimit()));

    DXGI_ADAPTER_DESC1 desc{};
    adapter->GetDesc1(&desc);
    char name[128];
    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
    XGU_LOG_INFO("Skia Ganesh D3D12 context created on adapter \"%s\"", name);
    return true;
}

bool D3D12GrContext::isDeviceLost() const { return device_ && device_->GetDeviceRemovedReason() != S_OK; }

void D3D12GrContext::releaseContext(bool waitIdle) {
    if (!context_) {
        return;
    }
    if (waitIdle) {
        context_->flush();
        context_->submit(GrSyncCpu::kYes);
    }
    context_->releaseResourcesAndAbandonContext();
    context_.reset();
    XGU_LOG_INFO("Skia Ganesh D3D12 context released");
}

void D3D12GrContext::abandonContext(bool inFrame) {
    if (!context_) {
        return;
    }
    context_->abandonContext();
    if (inFrame) {
        // Skia goes on with a command list that the device did not give it any more, and
        // its destructor uses that one without a look. Better to lose the memory.
        context_->ref();
    }
    context_.reset();
    XGU_LOG_WARNING("Skia Ganesh D3D12 context abandoned (device lost)");
}

void D3D12GrContext::reset() {
    releaseContext(false);
    queue_.Reset();
    device_.Reset();
}

} // namespace xgu::render
