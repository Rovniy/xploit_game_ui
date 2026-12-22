// The two D3D12 providers on the software adapter of Windows (WARP): a texture
// the host gets holds the whole page after every frame, although a frame only
// paints and copies what it changed.

#include "core/Log.h"
#include "core/Runtime.h"
#include "core/WarmUp.h"
#include "render/RenderSystem.h"
#include "render/skia/D3D12GrContext.h"

#include "TestImages.h"

#include <xploit_game_ui/xgu.h>

#include <include/core/SkBitmap.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkPicture.h>

#include <gtest/gtest.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <future>
#include <iterator>
#include <string>
#include <thread>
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
        if (!makeDevice()) {
            GTEST_SKIP() << "no software D3D12 adapter";
        }
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        setDevice();

        view_ = createView();
        ASSERT_NE(view_, XGU_INVALID_VIEW);
        loadBoxes();
        frame();
    }

    bool makeDevice() {
        fence_.Reset(); // anything that holds a lost device keeps Windows from making another
        queue_.Reset();
        device_.Reset();
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> adapter;
        // Only where the Graphics Tools of Windows are installed; it reports wrong
        // resource states and formats, which the software adapter forgives.
        ComPtr<ID3D12Debug> debug;
        if (debugLayer_ && SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
        }
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) ||
            FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)))) {
            return false;
        }
        D3D12_COMMAND_QUEUE_DESC queue{};
        queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        fenceValue_ = 0;
        return SUCCEEDED(device_->CreateCommandQueue(&queue, IID_PPV_ARGS(&queue_))) &&
               SUCCEEDED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)));
    }

    // Not while it draws: the software adapter goes on with that, and with what is freed now.
    void removeDevice() {
        ComPtr<ID3D12Device5> device;
        ASSERT_HRESULT_SUCCEEDED(device_.As(&device));
        device->RemoveDevice();
    }

    // What a host does that gets a new device, the old one being lost or not.
    void replaceDevice() {
        render().beforeReset();
        ASSERT_TRUE(makeDevice());
        setDevice();
    }

    void loadBoxes() {
        std::string html = "<style>html,body{margin:0} div{position:absolute;width:20px;height:20px;"
                           "background-color:#ff0000}</style>";
        for (uint32_t i = 0; i < kBoxes; ++i) {
            html += "<div id=\"b" + std::to_string(i) + "\" style=\"left:" + std::to_string(i % 3 * kBox) +
                    "px;top:" + std::to_string(i / 3 * kBox) + "px\"></div>";
        }
        ASSERT_EQ(xgu_view_load_html(view_, html.c_str(), nullptr), XGU_OK);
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

    static xgu_view_id createView() {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = kWidth;
        desc.height = kHeight;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_BGRA8;
        desc.provider = GetParam();
        desc.name = "d3d12-test";
        return xgu_view_create(&desc);
    }

    xgu::render::D3D12Handles handles() {
        xgu::render::D3D12Handles handles;
        handles.device = device_.Get();
        handles.queue = queue_.Get();
        handles.frameFence = fence_.Get();
        handles.nextFenceValue = [this] { return fenceValue_ + 1; };
        return handles;
    }

    void setDevice() { render().setD3D12Device(handles()); }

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

    uint64_t published() const {
        xgu_frame_stats stats{};
        stats.struct_size = sizeof(stats);
        EXPECT_TRUE(xgu_view_get_stats(view_, &stats));
        return stats.frames_published;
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

    // Draws into a texture as the host does, and tells the plugin so. `rows` are
    // the colours of level 0 from the top; the smaller levels are `reduced`.
    void draw(xgu_texture_id id, const std::vector<std::array<uint8_t, 4>>& rows,
              const std::array<uint8_t, 4>& reduced) {
        auto* target = static_cast<ID3D12Resource*>(xgu_texture_get_native(id));
        ASSERT_NE(target, nullptr);
        const D3D12_RESOURCE_DESC desc = target->GetDesc();
        ASSERT_EQ(desc.Format, DXGI_FORMAT_R8G8B8A8_UNORM);
        ASSERT_EQ(desc.Height, rows.size());
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> levels(desc.MipLevels);
        UINT64 size = 0;
        device_->GetCopyableFootprints(&desc, 0, desc.MipLevels, 0, levels.data(), nullptr, nullptr, &size);

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_UPLOAD;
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
        ASSERT_HRESULT_SUCCEEDED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                                  D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                                  IID_PPV_ARGS(&buffer)));
        ASSERT_HRESULT_SUCCEEDED(
            device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
        ASSERT_HRESULT_SUCCEEDED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
                                                            nullptr, IID_PPV_ARGS(&list)));
        uint8_t* data = nullptr;
        ASSERT_HRESULT_SUCCEEDED(buffer->Map(0, nullptr, reinterpret_cast<void**>(&data)));
        for (UINT level = 0; level < desc.MipLevels; ++level) {
            const D3D12_SUBRESOURCE_FOOTPRINT& footprint = levels[level].Footprint;
            for (UINT y = 0; y < footprint.Height; ++y) {
                const std::array<uint8_t, 4>& colour = level == 0 ? rows[footprint.Height - 1 - y] : reduced;
                for (UINT x = 0; x < footprint.Width; ++x) {
                    std::memcpy(data + levels[level].Offset + size_t{y} * footprint.RowPitch + size_t{x} * 4,
                                colour.data(), 4);
                }
            }
            D3D12_TEXTURE_COPY_LOCATION from{};
            from.pResource = buffer.Get();
            from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            from.PlacedFootprint = levels[level];
            D3D12_TEXTURE_COPY_LOCATION to{};
            to.pResource = target;
            to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.SubresourceIndex = level;
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        }
        buffer->Unmap(0, nullptr);
        list->Close();
        ID3D12CommandList* lists[] = {list.Get()};
        queue_->ExecuteCommandLists(1, lists);
        event(XGU_EVT_TEXTURE, id);
        signalAndWait(); // the buffer has to outlive the copy
    }

    // One pixel of the view, from the top left corner, as {b, g, r, a}.
    std::array<uint8_t, 4> pixel(uint32_t x, uint32_t y) {
        const std::vector<uint8_t> pixels = read();
        std::array<uint8_t, 4> out{};
        std::memcpy(out.data(), &pixels[(size_t{y} * kWidth + x) * 4], 4);
        return out;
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
    bool debugLayer_ = true;
};

// The debug layer of Windows Server 2022 crashes by itself when a device that is gone is
// asked for a command allocator, which is what Skia does in the middle of a frame.
class D3D12WithoutDebugLayerTest : public D3D12ProviderTest {
protected:
    D3D12WithoutDebugLayerTest() { debugLayer_ = false; }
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

TEST_P(D3D12ProviderTest, ChangesFarApartArePaintedAndCopiedOnTheirOwn) {
    ASSERT_EQ(xgu_view_resize(view_, 600, 400, 1.0f), XGU_OK);
    ASSERT_EQ(xgu_view_load_html(view_,
                                 "<style>html,body{margin:0;height:100%;background:#00ff00}"
                                 "div{position:absolute;width:20px;height:20px;background:#ff0000}</style>"
                                 "<div></div><div style='right:0;top:30px'></div><div style='left:200px;bottom:0'></div>",
                                 nullptr),
              XGU_OK);
    frame();
    for (const char* colour : {"#0000ff", "#ffffff", "#ff0000"}) {
        const std::string script = std::string("document.querySelectorAll('div').forEach(box => "
                                               "{ box.style.backgroundColor = '") + colour + "'; })";
        ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK);
        frame();
        xgu_frame_stats stats{};
        stats.struct_size = sizeof(stats);
        ASSERT_TRUE(xgu_view_get_stats(view_, &stats));
        EXPECT_EQ(stats.damage_width, 600);
        EXPECT_LE(stats.damage_pixels, 3u * 22 * 22);
        const std::vector<uint8_t> parts = read();
        ASSERT_EQ(xgu_view_repaint(view_), XGU_OK);
        frame();
        EXPECT_EQ(parts, read()) << colour;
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

TEST_P(D3D12ProviderTest, FiltersMasksAndBackdrops) {
    ASSERT_EQ(xgu_view_load_html(view_,
                                 "<style>html,body{margin:0} div{position:absolute;width:20px;height:20px}</style>"
                                 "<div style='width:60px;background:#ff0000'></div>"
                                 "<div id=dot style='left:8px;top:8px;width:4px;height:4px;background:#0000ff'></div>"
                                 "<div style='backdrop-filter:blur(3px)'></div>"
                                 "<div style='left:20px;border-radius:10px;backdrop-filter:invert(1);opacity:0.5'></div>"
                                 "<div style='left:40px;backdrop-filter:invert(1);"
                                 "mask-image:linear-gradient(to right,#000 50%,transparent 0)'></div>"
                                 "<div style='top:20px;background:#00ff00;filter:invert(1) blur(1px)'></div>"
                                 "<div style='left:20px;top:20px;background:#00ff00;"
                                 "mask-image:conic-gradient(#000 25%,transparent 0)'></div>"
                                 "<div style='left:40px;top:20px;background:#00ff00;clip-path:circle(50%)'></div>",
                                 nullptr),
              XGU_OK);
    frame();
    const auto expectNear = [this](uint32_t x, uint32_t y, const std::array<int, 4>& rgba) {
        const std::array<uint8_t, 4> bgra = pixel(x, y);
        EXPECT_NEAR(bgra[2], rgba[0], 4) << x << ',' << y;
        EXPECT_NEAR(bgra[1], rgba[1], 4) << x << ',' << y;
        EXPECT_NEAR(bgra[0], rgba[2], 4) << x << ',' << y;
        EXPECT_NEAR(bgra[3], rgba[3], 4) << x << ',' << y;
    };
    EXPECT_GT(pixel(6, 10)[0], 10) << "the dot is blurred";
    EXPECT_LT(pixel(10, 10)[0], 200);
    expectNear(30, 10, {128, 128, 128, 255});
    expectNear(21, 1, {255, 0, 0, 255});
    expectNear(45, 10, {0, 255, 255, 255});
    expectNear(55, 10, {255, 0, 0, 255});
    expectNear(10, 30, {255, 0, 255, 255});
    expectNear(35, 25, {0, 255, 0, 255});
    expectNear(35, 35, {0, 0, 0, 0});
    expectNear(50, 30, {0, 255, 0, 255});
    expectNear(41, 21, {0, 0, 0, 0});

    // A part of the page gives the same as all of it.
    ASSERT_EQ(xgu_view_execute_js(view_, "document.getElementById('dot').style.left = '12px'", nullptr), XGU_OK);
    frame();
    const std::vector<uint8_t> part = read();
    ASSERT_EQ(xgu_view_repaint(view_), XGU_OK);
    frame();
    const std::vector<uint8_t> whole = read();
    ASSERT_EQ(part.size(), whole.size());
    int worst = 0;
    for (size_t i = 0; i < part.size(); ++i) {
        worst = std::max(worst, std::abs(int{part[i]} - int{whole[i]}));
    }
    EXPECT_LE(worst, 3);
}

// The render thread is in the middle of a frame, for as long as the test likes: it
// asks the host for the value of the fence when it replaces a texture.
class HeldFrame {
public:
    HeldFrame(xgu::render::D3D12Handles handles, xgu_view_id view) {
        handles.nextFenceValue = [this, next = handles.nextFenceValue] {
            if (!held_.exchange(true)) {
                started_.set_value();
                gate_.get_future().wait();
            }
            return next();
        };
        xgu::Runtime::instance().render().setD3D12Device(handles);
        painting_ = std::thread([view] {
            xgu_get_render_event_func()(xgu_render_event_base() + XGU_EVT_PAINT,
                                        reinterpret_cast<void*>(static_cast<uintptr_t>(view)));
        });
        started_.get_future().wait();
    }

    void finish() {
        gate_.set_value();
        painting_.join();
    }

private:
    std::atomic<bool> held_{false};
    std::promise<void> started_;
    std::promise<void> gate_;
    std::thread painting_;
};

TEST_P(D3D12ProviderTest, TheHostDoesNotWaitForAFrame) {
    ASSERT_EQ(xgu_view_resize(view_, kWidth + 20, kHeight, 1.0f), XGU_OK);
    xgu_tick(time_ += 1.0 / 60.0);
    HeldFrame frameOfTheFirst(handles(), view_);

    void* texture = nullptr;
    void* hostTexture = nullptr;
    std::future<void> host = std::async(std::launch::async, [&] {
        xgu_render_provider();
        const xgu_view_id other = createView();
        texture = xgu_view_get_native_texture(other, nullptr, nullptr);
        xgu_view_resize(other, 30, 30, 1.0f);
        xgu_view_resize(view_, kWidth, kHeight, 1.0f);
        const xgu_texture_id picture = xgu_texture_create(8, 8);
        hostTexture = xgu_texture_get_native(picture);
        xgu_texture_destroy(picture);
        xgu_view_destroy(other);
        xgu_has_pending_garbage();
    });
    EXPECT_EQ(host.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    frameOfTheFirst.finish();
    host.get();
    EXPECT_NE(texture, nullptr);
    EXPECT_NE(hostTexture, nullptr);

    setDevice(); // the test's own fence function again
    frame();
    EXPECT_EQ(wrongPixels(), 0);
}

TEST_P(D3D12ProviderTest, AViewIsNotFreedInTheMiddleOfItsFrame) {
    const xgu_view_id other = createView();
    ASSERT_EQ(xgu_view_draw_test_frame(other), XGU_OK);
    event(XGU_EVT_PAINT, other);
    ASSERT_EQ(xgu_view_resize(other, 30, 30, 1.0f), XGU_OK);
    ASSERT_EQ(xgu_view_draw_test_frame(other), XGU_OK);
    HeldFrame itsFrame(handles(), other);

    std::future<xgu_status> closed = std::async(std::launch::async, [other] { return xgu_view_destroy(other); });
    EXPECT_EQ(closed.wait_for(std::chrono::milliseconds(100)), std::future_status::timeout);
    itsFrame.finish();
    EXPECT_EQ(closed.get(), XGU_OK);
    setDevice();
}

// All three threads of a game at once. Nothing here is about a picture: no call may
// hang or crash, and the debug layer must have nothing to say about what the GPU got.
TEST_P(D3D12ProviderTest, TheThreadsOfAGameAtOnce) {
    xgu_shutdown(); // the runtime of the fixture has no thread of its own
    xgu_init_desc init{};
    init.struct_size = sizeof(init);
    ASSERT_EQ(xgu_initialize(&init), XGU_OK);
    std::atomic<uint64_t> fence{fenceValue_};
    xgu::render::D3D12Handles counted = handles();
    counted.nextFenceValue = [&fence] { return fence + 1; };
    render().setD3D12Device(counted);

    std::array<std::atomic<xgu_view_id>, 4> views{};
    const xgu_texture_id picture = xgu_texture_create(16, 16);
    std::atomic<bool> done{false};
    std::thread submission([&] {
        while (!done) {
            for (const std::atomic<xgu_view_id>& view : views) {
                event(XGU_EVT_PAINT, view); // may be closed by now, as in a real host
            }
            event(XGU_EVT_TEXTURE, picture);
            event(XGU_EVT_GC, XGU_INVALID_VIEW);
            queue_->Signal(fence_.Get(), ++fence);
        }
    });

    const char* const page = "<style>div{width:20px;height:20px;background:#f00}</style><div></div>"
                             "<img src='unity:picture'><script>const box = document.querySelector('div');"
                             "(function move(t) { box.style.marginLeft = t % 30 + 'px';"
                             "requestAnimationFrame(move); })(0);</script>";
    for (uint32_t i = 0; i < 16; ++i) {
        std::atomic<xgu_view_id>& view = views[i % views.size()];
        if (view != XGU_INVALID_VIEW) {
            xgu_view_destroy(view);
        }
        const xgu_view_id fresh = createView();
        xgu_view_set_texture(fresh, "picture", picture);
        xgu_view_load_html(fresh, page, nullptr);
        view = fresh;
        for (uint32_t step = 0; step < 8; ++step) {
            const xgu_view_id other = views[(i + step) % views.size()];
            xgu_view_resize(other, kWidth + step % 3, kHeight, 1.0f);
            xgu_view_get_native_texture(other, nullptr, nullptr);
            xgu_texture_get_native(picture);
            xgu_tick(time_ += 1.0 / 60.0);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (i % 5 == 2) { // Unity resets the device when the window goes full screen
            render().shutdownDevice(true);
            render().setD3D12Device(counted);
        }
    }
    done = true;
    submission.join();
    fenceValue_ = fence;
    xgu_shutdown();
    init.flags = XGU_INIT_SINGLE_THREADED;
    ASSERT_EQ(xgu_initialize(&init), XGU_OK);
    setDevice();
}

TEST_P(D3D12ProviderTest, AnIdleHostIsAskedToFreeWhatSkiaKeeps) {
    using namespace std::chrono_literals;
    const auto cached = [] {
        size_t bytes = 0;
        render().grContext()->context()->getResourceCacheUsage(nullptr, &bytes);
        return bytes;
    };
    // Never by waiting: a frame takes seconds here when other programs keep the CPU busy.
    render().setKeepFor({1h, 1h});
    ASSERT_EQ(xgu_view_load_html(view_,
                                 "<style>html,body{margin:0} div{width:60px;height:40px;filter:blur(6px);"
                                 "background:url(data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAIAAABLbSncAAAA"
                                 "EUlEQVR42mNwaDiAFTEMLQkAYvNgAQlPC90AAAAASUVORK5CYII=)}</style><div></div>",
                                 nullptr),
              XGU_OK);
    frame();
    signalAndWait();
    EXPECT_EQ(xgu_has_pending_garbage(), 0) << "the next frame may need all of it";
    const size_t all = cached();

    render().setKeepFor({0ms, 1h});
    EXPECT_EQ(xgu_has_pending_garbage(), 1);
    event(XGU_EVT_GC, XGU_INVALID_VIEW);
    const size_t withoutTargets = cached();
    EXPECT_LT(withoutTargets, all);
    EXPECT_EQ(xgu_has_pending_garbage(), 0) << "the pictures have time";

    render().setKeepFor({0ms, 0ms});
    EXPECT_EQ(xgu_has_pending_garbage(), 1);
    event(XGU_EVT_GC, XGU_INVALID_VIEW);
    EXPECT_LT(cached(), withoutTargets);
    EXPECT_EQ(xgu_has_pending_garbage(), 0) << "there is nothing left to ask for";
}

TEST_P(D3D12ProviderTest, WarmingUpTakesOneStepForEveryEvent) {
    const int steps = xgu_warm_up_remaining();
    ASSERT_GT(steps, 1);
    // All of them take seconds on this adapter, and half the test would wait for them.
    const int last = GetParam() == XGU_PROVIDER_D3D12_EXTERNAL ? 0 : steps - 5;
    for (int left = steps - 1; left >= last; --left) {
        event(XGU_EVT_WARM_UP, XGU_INVALID_VIEW);
        ASSERT_EQ(xgu_warm_up_remaining(), left);
    }
    if (last == 0) {
        event(XGU_EVT_WARM_UP, XGU_INVALID_VIEW); // one too many
        EXPECT_EQ(xgu_warm_up_remaining(), 0);
    }
    EXPECT_EQ(wrongPixels(), 0) << "the pages do not see any of it";

    // The shaders go with the device.
    signalAndWait();
    render().shutdownDevice(true);
    EXPECT_EQ(xgu_warm_up_remaining(), 0) << "there is nothing to draw with";
    event(XGU_EVT_WARM_UP, XGU_INVALID_VIEW);
    setDevice();
    EXPECT_EQ(xgu_warm_up_remaining(), steps);
    frame();
    EXPECT_EQ(wrongPixels(), 0);
}

TEST_P(D3D12ProviderTest, AWarmUpThatIsNotRecordedYetTakesNoStep) {
    render().setWarmUpFrames({});
    render().expectWarmUpFrames(2);
    event(XGU_EVT_WARM_UP, XGU_INVALID_VIEW); // the Skia context, which needs no frame
    EXPECT_EQ(render().warmUpRemaining(), 2);
    event(XGU_EVT_WARM_UP, XGU_INVALID_VIEW);
    EXPECT_EQ(render().warmUpRemaining(), 2);
    render().setWarmUpFrames(xgu::recordWarmUpFrames());
    event(XGU_EVT_WARM_UP, XGU_INVALID_VIEW);
    EXPECT_EQ(render().warmUpRemaining(), xgu::warmUpFrameCount() - 1);
}

TEST_P(D3D12ProviderTest, AWarmUpFrameThatThrowsIsOneStepToo) {
    std::vector<xgu::render::DisplayList> frames = xgu::recordWarmUpFrames();
    frames.resize(3);
    frames[1] = frames[2] = xgu::test::frameThatThrows(400, 240);
    render().setWarmUpFrames(std::move(frames));
    for (int left = 3; left >= 0; --left) {
        event(XGU_EVT_WARM_UP, XGU_INVALID_VIEW);
        EXPECT_EQ(render().warmUpRemaining(), left);
    }
    frame();
    EXPECT_EQ(wrongPixels(), 0);
}

TEST_P(D3D12ProviderTest, TheHostCanStillDrawAnOldTextureAfterAReset) {
    const xgu_texture_id picture = xgu_texture_create(16, 16);
    int same = 0;
    for (int round = 0; round < 20; ++round) {
        ID3D12Resource* const old = texture();
        ID3D12Resource* const oldPicture = static_cast<ID3D12Resource*>(xgu_texture_get_native(picture));
        signalAndWait();
        for (int resets = 0; resets <= round % 2; ++resets) { // in every other round a second one right after
            render().beforeReset();
            setDevice();
        }
        same += texture() == old || xgu_texture_get_native(picture) == oldPicture ? 1 : 0;
        frame();
        if (!HasFailure() && same == 0) {
            for (ID3D12Resource* const kept : {old, oldPicture}) { // freed, this would be somebody else's memory
                kept->AddRef();
                EXPECT_EQ(kept->Release(), 1u);
            }
        }
        // Two frames later nothing is left of them.
        for (int i = 0; i < 2; ++i) {
            EXPECT_TRUE(render().hasGarbage()) << i;
            signalAndWait();
            event(XGU_EVT_GC, XGU_INVALID_VIEW);
        }
        EXPECT_FALSE(render().hasGarbage());
    }
    EXPECT_EQ(same, 0) << "the host sees by the address that a texture is another one";
    EXPECT_EQ(wrongPixels(), 0);
    xgu_texture_destroy(picture);
}

TEST_P(D3D12ProviderTest, AViewMadeDuringAResetIsForTheDevice) {
    signalAndWait();
    const int steps = xgu_warm_up_remaining();
    render().beforeReset();
    EXPECT_EQ(xgu_render_provider(), XGU_PROVIDER_D3D12_EXTERNAL) << "the host asks this before it makes a view";
    EXPECT_EQ(xgu_warm_up_remaining(), steps) << "a host that waits for 0 would take it for done";
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = kWidth;
    desc.height = kHeight;
    desc.device_pixel_ratio = 1.0f;
    desc.format = XGU_FORMAT_BGRA8;
    desc.provider = XGU_PROVIDER_AUTO;
    xgu_view_destroy(view_);
    view_ = xgu_view_create(&desc);
    loadBoxes();
    xgu_tick(time_ += 1.0 / 60.0);
    EXPECT_EQ(texture(), nullptr);

    setDevice();
    ASSERT_NE(texture(), nullptr);
    frame();
    EXPECT_EQ(wrongPixels(), 0);
}

TEST_P(D3D12ProviderTest, AViewMadeDuringAResetKeepsNoTextureOfTheOldDevice) {
    signalAndWait();
    int kept = 0;
    xgu::Log::setCallback([](void*, int, const char*) {}, nullptr);
    for (int round = 0; round < 500; ++round) {
        setDevice();
        std::atomic<int> count{0};
        std::atomic<bool> stop{false};
        std::vector<xgu_view_id> views;
        std::thread game([&] {
            while (!stop) {
                views.push_back(createView());
                ++count;
            }
        });
        while (count < 3) {
            std::this_thread::yield();
        }
        render().shutdownDevice(false);
        stop = true;
        game.join();
        for (const xgu_view_id view : views) {
            kept += xgu_view_get_native_texture(view, nullptr, nullptr) != nullptr ? 1 : 0;
            xgu_view_destroy(view);
        }
        event(XGU_EVT_GC, XGU_INVALID_VIEW);
    }
    xgu::Log::setCallback(nullptr, nullptr);
    setDevice();
    frame();
    EXPECT_EQ(kept, 0);
}

TEST(WarmUpTest, EveryFrameDrawsSomething) {
    const std::vector<xgu::render::DisplayList> frames = xgu::recordWarmUpFrames();
    ASSERT_EQ(frames.size(), static_cast<size_t>(xgu::warmUpFrameCount()));
    SkBitmap bitmap;
    bitmap.allocPixels(SkImageInfo::MakeN32Premul(frames[0].sizePx));
    for (size_t i = 0; i < frames.size(); ++i) {
        ASSERT_TRUE(frames[i].valid()) << i;
        bitmap.eraseColor(SK_ColorTRANSPARENT);
        SkCanvas canvas(bitmap);
        canvas.drawPicture(frames[i].picture);
        bool drawn = false;
        for (int y = 0; y < bitmap.height() && !drawn; ++y) {
            for (int x = 0; x < bitmap.width() && !drawn; ++x) {
                drawn = *bitmap.getAddr32(x, y) != 0;
            }
        }
        // A backdrop-filter over nothing has nothing to show, but is there.
        EXPECT_TRUE(drawn || !frames[i].backdrops.empty()) << i;
    }
}

TEST_P(D3D12ProviderTest, AFrameThatThrowsIsAskedForAgain) {
    xgu::render::D3D12Handles failing = handles();
    failing.nextFenceValue = []() -> uint64_t { throw std::bad_alloc(); };
    render().setD3D12Device(failing);
    recolour(1, 2);
    ASSERT_EQ(xgu_view_resize(view_, kWidth + 1, kHeight, 1.0f), XGU_OK);
    signalAndWait(); // or the texture that is lost on the way may still be in use
    EXPECT_NO_THROW(frame());

    setDevice();
    ASSERT_EQ(xgu_view_resize(view_, kWidth, kHeight, 1.0f), XGU_OK);
    frame();
    EXPECT_EQ(wrongPixels(), 0);
}

TEST_P(D3D12ProviderTest, AFrameThatFailedIsAskedForAgain) {
    const auto start = std::chrono::steady_clock::now();
    // Wider than a texture can be, so there is nothing to paint the frame into.
    ASSERT_EQ(xgu_view_resize(view_, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION + 1, 8, 1.0f), XGU_OK);
    frame();
    const uint64_t first = published();
    frame();
    EXPECT_EQ(published(), first + 1) << "the page has not changed, but nobody has seen it";
    for (int i = 0; i < 10; ++i) {
        frame();
    }
    const auto took = std::chrono::steady_clock::now() - start;
    EXPECT_LE(published(), first + 1 + static_cast<uint64_t>(took / std::chrono::milliseconds(500)))
        << "but not in every frame when it goes on failing";
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    const uint64_t waited = published();
    frame();
    EXPECT_EQ(published(), waited + 1);

    ASSERT_EQ(xgu_view_resize(view_, kWidth, kHeight, 1.0f), XGU_OK);
    frame();
    EXPECT_EQ(wrongPixels(), 0);
    const uint64_t shown = published();
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    frame();
    EXPECT_EQ(published(), shown) << "a frame that arrived is not asked for";

    // The debug layer has a word to say about the size, which is not what TearDown is after.
    ComPtr<ID3D12InfoQueue> messages;
    if (SUCCEEDED(device_.As(&messages))) {
        messages->ClearStoredMessages();
    }
}

// What a driver does that hangs or is updated.
TEST_P(D3D12ProviderTest, ALostDeviceEndsTheViewsAndNotTheProcess) {
    signalAndWait();
    removeDevice();
    recolour(1, 2);
    xgu_tick(time_ += 1.0 / 60.0);
    event(XGU_EVT_PAINT, view_);
    EXPECT_NE(xgu_view_status(view_) & XGU_ST_DEVICE_LOST, 0u);
    EXPECT_EQ(texture(), nullptr);
    const xgu_view_id other = createView();
    EXPECT_EQ(xgu_view_get_native_texture(other, nullptr, nullptr), nullptr);
    for (const int offset : {XGU_EVT_PAINT, XGU_EVT_WARM_UP, XGU_EVT_GC}) {
        event(offset, other);
    }
    EXPECT_NE(xgu_view_status(other) & XGU_ST_DEVICE_LOST, 0u);
    EXPECT_EQ(xgu_warm_up_remaining(), 0);

    replaceDevice();
    frame();
    EXPECT_EQ(wrongPixels(), 0);
}

TEST_P(D3D12ProviderTest, ADeviceLostBeforeItsFirstFrame) {
    signalAndWait();
    replaceDevice(); // Skia has seen nothing of this one
    removeDevice();
    ASSERT_GT(xgu_warm_up_remaining(), 0);
    event(XGU_EVT_WARM_UP, XGU_INVALID_VIEW);
    EXPECT_EQ(xgu_warm_up_remaining(), 0);
    xgu_tick(time_ += 1.0 / 60.0);
    event(XGU_EVT_PAINT, view_);
    EXPECT_NE(xgu_view_status(view_) & XGU_ST_DEVICE_LOST, 0u);

    replaceDevice();
    frame();
    EXPECT_EQ(wrongPixels(), 0);
}

TEST_P(D3D12ProviderTest, ADeviceLostWhileNobodyPaints) {
    signalAndWait();
    removeDevice();
    event(XGU_EVT_GC, XGU_INVALID_VIEW);
    replaceDevice();
    frame();
    EXPECT_EQ(wrongPixels(), 0);
}

// In a process of its own: Skia cannot be cleaned up after this and keeps the lost device,
// and as long as anybody does Windows makes no other one, for the tests after this say.
TEST_P(D3D12WithoutDebugLayerTest, ADeviceLostInTheMiddleOfAFrame) {
    const auto loseIt = [this] {
        signalAndWait();
        xgu::render::D3D12Handles going = handles();
        going.nextFenceValue = [this] { // asked for the texture that a resize replaces
            removeDevice();
            return fenceValue_ + 1;
        };
        render().setD3D12Device(going);
        xgu_view_resize(view_, kWidth + 1, kHeight, 1.0f);
        xgu_tick(time_ += 1.0 / 60.0);
        event(XGU_EVT_PAINT, view_);
        const bool lost = (xgu_view_status(view_) & XGU_ST_DEVICE_LOST) != 0;
        event(XGU_EVT_GC, XGU_INVALID_VIEW);
        xgu_views_destroy_all();
        render().shutdownDevice(true);
        std::_Exit(lost ? 0 : 1);
    };
    EXPECT_EXIT(loseIt(), ::testing::ExitedWithCode(0), "");
}

constexpr std::array<uint8_t, 4> kRed{255, 0, 0, 255}; // as {r, g, b, a}
constexpr std::array<uint8_t, 4> kGreen{0, 255, 0, 255};
constexpr std::array<uint8_t, 4> kBlue{0, 0, 255, 255};

constexpr const char* kMapPage = "<style>body{margin:0} img{display:block}</style><img src='unity:map'>";

constexpr std::array<uint8_t, 4> swapped(const std::array<uint8_t, 4>& c) { return {c[2], c[1], c[0], c[3]}; }

TEST_P(D3D12ProviderTest, APageShowsATextureOfTheHost) {
    const xgu_texture_id map = xgu_texture_create(16, 16);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", map), XGU_OK);
    ASSERT_EQ(xgu_view_load_html(view_,
                                 "<style>html,body{margin:0} img{display:block}</style>"
                                 "<img src='unity:map'><img src='unity:map' width=4 height=4>",
                                 nullptr),
              XGU_OK);
    frame();
    EXPECT_EQ(pixel(8, 4)[3], 0) << "nothing has been drawn into it yet";
    EXPECT_EQ(xgu_view_shows_texture(view_, map), 1);

    std::vector<std::array<uint8_t, 4>> rows(16, kRed);
    std::fill(rows.begin() + 8, rows.end(), kBlue);
    draw(map, rows, kGreen);
    frame();
    EXPECT_EQ(pixel(8, 4), swapped(kRed));
    EXPECT_EQ(pixel(8, 12), swapped(kBlue));
    EXPECT_EQ(pixel(2, 18), swapped(kGreen)) << "a small image is drawn from a small level";
    EXPECT_EQ(pixel(30, 8)[3], 0);

    // The page does nothing from here on.
    xgu_frame_stats before{};
    before.struct_size = sizeof(before);
    ASSERT_TRUE(xgu_view_get_stats(view_, &before));
    for (const std::array<uint8_t, 4>& colour : {kGreen, kRed, kBlue}) {
        draw(map, std::vector<std::array<uint8_t, 4>>(16, colour), colour);
        frame();
        EXPECT_EQ(pixel(8, 4), swapped(colour));
        EXPECT_EQ(pixel(2, 18), swapped(colour));
    }
    xgu_frame_stats after{};
    after.struct_size = sizeof(after);
    ASSERT_TRUE(xgu_view_get_stats(view_, &after));
    EXPECT_EQ(after.frames_published, before.frames_published);
}

TEST_P(D3D12ProviderTest, ATextureOfTheHostIsFreedWhenNoPageShowsIt) {
    const xgu_texture_id map = xgu_texture_create(8, 8);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", map), XGU_OK);
    ASSERT_EQ(xgu_view_load_html(view_, kMapPage, nullptr), XGU_OK);
    draw(map, std::vector<std::array<uint8_t, 4>>(8, kRed), kRed);
    frame();
    ComPtr<ID3D12Resource> resource = static_cast<ID3D12Resource*>(xgu_texture_get_native(map));
    ASSERT_EQ(xgu_texture_destroy(map), XGU_OK);
    ASSERT_EQ(xgu_view_repaint(view_), XGU_OK);
    frame();
    EXPECT_EQ(pixel(4, 4), swapped(kRed)) << "the page has it as long as it has the name";

    ASSERT_EQ(xgu_view_set_texture(view_, "map", XGU_INVALID_TEXTURE), XGU_OK);
    frame();
    EXPECT_EQ(pixel(4, 4)[3], 0);
    for (int i = 0; i < 4; ++i) {
        signalAndWait();
        event(XGU_EVT_GC, XGU_INVALID_VIEW);
    }
    EXPECT_FALSE(render().hasGarbage());
    EXPECT_EQ((resource->AddRef(), resource->Release()), 1u) << "only the test still holds it";
}

TEST_P(D3D12ProviderTest, ATextureOfTheHostIsEmptyAfterAReset) {
    const xgu_texture_id map = xgu_texture_create(8, 8);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", map), XGU_OK);
    ASSERT_EQ(xgu_view_load_html(view_, kMapPage, nullptr), XGU_OK);
    draw(map, std::vector<std::array<uint8_t, 4>>(8, kRed), kRed);
    frame();
    EXPECT_EQ(pixel(4, 4), swapped(kRed));

    signalAndWait();
    render().shutdownDevice(true);
    EXPECT_EQ(xgu_texture_get_native(map), nullptr);
    setDevice();
    frame();
    ASSERT_NE(texture(), nullptr);
    EXPECT_EQ(pixel(4, 4)[3], 0);
    draw(map, std::vector<std::array<uint8_t, 4>>(8, kBlue), kBlue);
    frame();
    EXPECT_EQ(pixel(4, 4), swapped(kBlue));
}

const auto kProviders = ::testing::Values(XGU_PROVIDER_D3D12_EXTERNAL, XGU_PROVIDER_D3D12_COPY);
const auto providerName = [](const ::testing::TestParamInfo<xgu_provider>& info) {
    return info.param == XGU_PROVIDER_D3D12_COPY ? "Copy" : "External";
};
INSTANTIATE_TEST_SUITE_P(Providers, D3D12ProviderTest, kProviders, providerName);
INSTANTIATE_TEST_SUITE_P(Providers, D3D12WithoutDebugLayerTest, kProviders, providerName);

} // namespace
