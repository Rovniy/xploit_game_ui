// The two D3D12 providers on the software adapter of Windows (WARP): a texture
// the host gets holds the whole page after every frame, although a frame only
// paints and copies what it changed.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;

constexpr uint32_t kWidth = 60;
constexpr uint32_t kHeight = 40;
constexpr uint32_t kBox = 20;
constexpr uint32_t kBoxes = (kWidth / kBox) * (kHeight / kBox);

struct Colour {
    const char* css;
    std::array<uint8_t, 4> bgra;
};

constexpr Colour kColours[] = {
    {"#ff0000", {0, 0, 255, 255}},
    {"#00ff00", {0, 255, 0, 255}},
    {"#0000ff", {255, 0, 0, 255}},
    {"#ffffff", {255, 255, 255, 255}},
};

class D3D12ProviderTest : public ::testing::TestWithParam<xgu_provider> {
protected:
    void SetUp() override {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> adapter;
        // Only where the Graphics Tools of Windows are installed; it reports wrong
        // resource states and formats, which the software adapter forgives.
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
        }
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) ||
            FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)))) {
            GTEST_SKIP() << "no software D3D12 adapter";
        }
        D3D12_COMMAND_QUEUE_DESC queue{};
        queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        ASSERT_HRESULT_SUCCEEDED(device_->CreateCommandQueue(&queue, IID_PPV_ARGS(&queue_)));
        ASSERT_HRESULT_SUCCEEDED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)));

        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::render::D3D12Handles handles;
        handles.device = device_.Get();
        handles.queue = queue_.Get();
        handles.frameFence = fence_.Get();
        handles.nextFenceValue = [this] { return fenceValue_ + 1; };
        render().setD3D12Device(handles);

        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = kWidth;
        desc.height = kHeight;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_BGRA8;
        desc.provider = GetParam();
        desc.name = "d3d12-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);

        std::string html = "<style>html,body{margin:0} div{position:absolute;width:20px;height:20px;"
                           "background-color:#ff0000}</style>";
        for (uint32_t i = 0; i < kBoxes; ++i) {
            html += "<div id=\"b" + std::to_string(i) + "\" style=\"left:" + std::to_string(i % 3 * kBox) +
                    "px;top:" + std::to_string(i / 3 * kBox) + "px\"></div>";
        }
        ASSERT_EQ(xgu_view_load_html(view_, html.c_str(), nullptr), XGU_OK);
        frame();
    }

    void TearDown() override {
        if (!device_) {
            return;
        }
        xgu_views_destroy_all();
        event(XGU_EVT_GC, XGU_INVALID_VIEW);
        // The host may still draw the texture in the frame after the next.
        for (int i = 0; i < 2; ++i) {
            signalAndWait();
            event(XGU_EVT_GC, XGU_INVALID_VIEW);
            EXPECT_TRUE(render().hasGarbage()) << i;
        }
        signalAndWait();
        event(XGU_EVT_GC, XGU_INVALID_VIEW);
        EXPECT_FALSE(render().hasGarbage());
        render().shutdownDevice(true);
        EXPECT_EQ(debugErrors(), "");
    }

    static xgu::render::RenderSystem& render() { return xgu::Runtime::instance().render(); }

    static void event(int offset, xgu_view_id view) {
        xgu_get_render_event_func()(xgu_render_event_base() + offset,
                                    reinterpret_cast<void*>(static_cast<uintptr_t>(view)));
    }

    // One frame of a host: the runtime, then the submission of what it drew.
    void frame() {
        xgu_tick(time_ += 1.0 / 60.0);
        event(XGU_EVT_PAINT, view_);
        ASSERT_HRESULT_SUCCEEDED(queue_->Signal(fence_.Get(), ++fenceValue_));
    }

    void signalAndWait() {
        ASSERT_HRESULT_SUCCEEDED(queue_->Signal(fence_.Get(), ++fenceValue_));
        ASSERT_HRESULT_SUCCEEDED(fence_->SetEventOnCompletion(fenceValue_, nullptr));
    }

    void recolour(uint32_t box, size_t colour) {
        const std::string script = "document.getElementById('b" + std::to_string(box) +
                                   "').style.backgroundColor = '" + kColours[colour].css + "';";
        ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK);
        boxes_[box] = colour;
    }

    ID3D12Resource* texture(uint32_t* width = nullptr, uint32_t* height = nullptr) {
        return static_cast<ID3D12Resource*>(xgu_view_get_native_texture(view_, width, height));
    }

    // The pixels of the host's texture, top row first (it is stored bottom-up).
    std::vector<uint8_t> read() {
        ID3D12Resource* source = texture();
        const D3D12_RESOURCE_DESC desc = source->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 size = 0;
        device_->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &size);

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bufferDesc{};
        bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bufferDesc.Width = size;
        bufferDesc.Height = 1;
        bufferDesc.DepthOrArraySize = 1;
        bufferDesc.MipLevels = 1;
        bufferDesc.SampleDesc.Count = 1;
        bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> buffer;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                    IID_PPV_ARGS(&buffer))) ||
            FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
            FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&list)))) {
            ADD_FAILURE() << "cannot read the texture back";
            return {};
        }
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = source;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION to{};
        to.pResource = buffer.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint = footprint;
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        list->Close();
        ID3D12CommandList* lists[] = {list.Get()};
        queue_->ExecuteCommandLists(1, lists);
        signalAndWait();

        const uint32_t width = static_cast<uint32_t>(desc.Width);
        std::vector<uint8_t> pixels(size_t{width} * desc.Height * 4);
        uint8_t* data = nullptr;
        if (FAILED(buffer->Map(0, nullptr, reinterpret_cast<void**>(&data)))) {
            ADD_FAILURE() << "cannot map the read back texture";
            return {};
        }
        for (uint32_t y = 0; y < desc.Height; ++y) {
            std::memcpy(&pixels[size_t{y} * width * 4],
                        data + size_t{desc.Height - 1 - y} * footprint.Footprint.RowPitch, size_t{width} * 4);
        }
        buffer->Unmap(0, nullptr);
        return pixels;
    }

    int wrongPixels() {
        const std::vector<uint8_t> pixels = read();
        if (pixels.size() != size_t{kWidth} * kHeight * 4) {
            return -1;
        }
        int wrong = 0;
        for (uint32_t y = 0; y < kHeight; ++y) {
            for (uint32_t x = 0; x < kWidth; ++x) {
                const Colour& expected = kColours[boxes_[y / kBox * 3 + x / kBox]];
                wrong += std::memcmp(&pixels[(size_t{y} * kWidth + x) * 4], expected.bgra.data(), 4) != 0;
            }
        }
        return wrong;
    }

    // What the debug layer objected to, where it is installed. Skia asks every
    // descriptor heap for its GPU handle, also those that have none, and does not
    // use the answer.
    std::string debugErrors() {
        ComPtr<ID3D12InfoQueue> messages;
        std::string out;
        if (FAILED(device_.As(&messages))) {
            return out;
        }
        for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            messages->GetMessage(i, nullptr, &size);
            std::vector<char> storage(size);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            if (SUCCEEDED(messages->GetMessage(i, message, &size)) &&
                message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR &&
                !std::strstr(message->pDescription, "GetGPUDescriptorHandleForHeapStart")) {
                out += std::string(message->pDescription) + "\n";
            }
        }
        return out;
    }

    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12Fence> fence_;
    uint64_t fenceValue_ = 0;
    xgu_view_id view_ = XGU_INVALID_VIEW;
    double time_ = 0;
    std::array<size_t, kBoxes> boxes_{};
};

TEST_P(D3D12ProviderTest, EveryFrameLeavesTheWholePageInTheTexture) {
    EXPECT_EQ(wrongPixels(), 0);
    for (uint32_t step = 0; step < 24; ++step) {
        // One box in most frames, two that are apart in some.
        recolour(step * 5 % kBoxes, (step + 1) % std::size(kColours));
        if (step % 4 == 3) {
            recolour((step * 5 + 2) % kBoxes, (step + 2) % std::size(kColours));
        }
        frame();
        if (step % 3 != 1) { // without a read in between, the copies follow each other directly
            EXPECT_EQ(wrongPixels(), 0) << "step " << step;
        }
    }
}

TEST_P(D3D12ProviderTest, ResizeGivesANewTexture) {
    const std::vector<uint8_t> before = read();
    ASSERT_EQ(xgu_view_resize(view_, kWidth * 2, kHeight + 10, 1.0f), XGU_OK);
    frame();
    uint32_t width = 0;
    uint32_t height = 0;
    ASSERT_NE(texture(&width, &height), nullptr);
    EXPECT_EQ(width, kWidth * 2);
    EXPECT_EQ(height, kHeight + 10);
    const std::vector<uint8_t> after = read();
    ASSERT_EQ(after.size(), size_t{width} * height * 4);
    // The boxes are where they were, and what was added is empty.
    for (uint32_t y = 0; y < kHeight; ++y) {
        EXPECT_EQ(std::memcmp(&after[size_t{y} * width * 4], &before[size_t{y} * kWidth * 4], kWidth * 4), 0) << y;
        EXPECT_EQ(after[(size_t{y} * width + kWidth) * 4 + 3], 0) << y;
    }
    EXPECT_EQ(after[(size_t{height} - 1) * width * 4 + 3], 0);
}

// A host that blends in linear light makes such a view of the texture, and D3D12
// refuses it for a texture with another format than a typeless one.
TEST_P(D3D12ProviderTest, CopiedTextureCanBeReadAsSrgb) {
    const DXGI_FORMAT format = texture()->GetDesc().Format;
    if (GetParam() == XGU_PROVIDER_D3D12_EXTERNAL) {
        EXPECT_EQ(format, DXGI_FORMAT_B8G8R8A8_UNORM);
        return;
    }
    EXPECT_EQ(format, DXGI_FORMAT_B8G8R8A8_TYPELESS);
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.NumDescriptors = 1;
    ComPtr<ID3D12DescriptorHeap> heap;
    ASSERT_HRESULT_SUCCEEDED(device_->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap)));
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(texture(), &srv, heap->GetCPUDescriptorHandleForHeapStart());
    EXPECT_EQ(debugErrors(), "");
    EXPECT_HRESULT_SUCCEEDED(device_->GetDeviceRemovedReason());
}

INSTANTIATE_TEST_SUITE_P(Providers, D3D12ProviderTest,
                         ::testing::Values(XGU_PROVIDER_D3D12_EXTERNAL, XGU_PROVIDER_D3D12_COPY),
                         [](const ::testing::TestParamInfo<xgu_provider>& info) {
                             return info.param == XGU_PROVIDER_D3D12_COPY ? "Copy" : "External";
                         });

} // namespace
