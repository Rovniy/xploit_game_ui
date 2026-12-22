// xgu_host — standalone Win32/D3D12 host for developing and debugging the
// renderer without Unity. Mirrors the Unity integration: pages run on the runtime
// thread, a submission thread paints into a plugin-owned D3D12 texture through the
// same RenderSystem/event path, and the host copies that texture into the swap chain
// back buffer every frame.
//
//   xgu_host [page.html] [--width W] [--height H] [--debug]
//       Opens a window with the page, or with the built-in test frame. The mouse
//       works in it, the keyboard does not. Escape closes it.
//   --bench [N]        Paints N frames of the page (300), prints what the PAINT events
//                      cost the submission thread, and exits. The page's clock goes on by
//                      1/60 s a frame, so every run paints the same animation.
//   --warm-up          Compiles the usual shaders before the page is loaded, as a
//                      game does during its loading screen.
//   --screenshot out.png [--frames N]
//                      Reads the view texture back from the GPU N frames (3) after the
//                      first one, writes it as PNG and exits.
//   --debug            Turns the D3D12 debug layer on.
//
// Exit code 0; 1 when something failed, and when the page logged an error.

#include "core/Log.h"
#include "core/Runtime.h"
#include "render/RenderSystem.h"
#include "render/skia/D3D12GrContext.h"

#include <xploit_game_ui/xgu.h>

#include <include/core/SkImageInfo.h>
#include <include/core/SkPixmap.h>
#include <include/core/SkStream.h>
#include <include/encode/SkPngEncoder.h>

#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT kBackBufferCount = 2;

using Clock = std::chrono::steady_clock;

double millisecondsSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Does what Unity's submission thread does for the plugin, one frame at a time.
class SubmissionThread {
public:
    SubmissionThread() : thread_([this] { run(); }) {}
    ~SubmissionThread() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        changed_.notify_all();
        thread_.join();
    }

    // Waits for the work before it.
    void post(std::function<void()> work) {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return !work_; });
        work_ = std::move(work);
        changed_.notify_all();
    }

    void finish() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return !work_; });
    }

private:
    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            changed_.wait(lock, [this] { return stopping_ || work_; });
            if (!work_) {
                return;
            }
            lock.unlock();
            work_();
            lock.lock();
            work_ = nullptr;
            changed_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    std::function<void()> work_; // empty once it is done
    bool stopping_ = false;
    std::thread thread_; // last: it uses the others
};

struct HostState {
    HWND hwnd = nullptr;
    UINT width = 1280;
    UINT height = 720;
    bool resized = false;
    bool running = true;
    bool debugLayer = false;
    std::filesystem::path page; // empty = the test frame
    std::string screenshotPath; // UTF-8; empty = no screenshot
    int framesBeforeScreenshot = 3;
    int benchFrames = 0; // 0 = no bench
    bool warmUp = false;
    std::atomic<int> errors{0};

    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<IDXGISwapChain3> swapChain;
    ComPtr<ID3D12Resource> backBuffers[kBackBufferCount];
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commandList;
    ComPtr<ID3D12Fence> fence;
    HANDLE fenceEvent = nullptr;
    std::atomic<uint64_t> fenceValue{0};

    xgu_view_id view = XGU_INVALID_VIEW;
    float devicePixelRatio = 1.0f;

    // Written by the submission thread, read when it has finished.
    std::vector<double> paintMs; // one for every frame painted
    Clock::time_point lastPaint{};
};

HostState g_host;

void fail(const char* what, HRESULT hr) {
    char buffer[256];
    std::snprintf(buffer, sizeof(buffer), "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    XGU_LOG_ERROR("%s", buffer);
    std::fflush(nullptr);
    std::_Exit(1); // from any thread, and the others are still running
}

void usage() {
    std::fprintf(stderr,
                 "xgu_host %s\n"
                 "usage:\n"
                 "  xgu_host [page.html] [--width W] [--height H] [--debug] [--warm-up]\n"
                 "  xgu_host page.html --bench [N] [--width W] [--height H] [--warm-up]\n"
                 "  xgu_host [page.html] --screenshot out.png [--frames N] [--width W] [--height H]\n",
                 xgu_version());
}

void logToConsole(void*, int level, const char* message) {
    if (level == XGU_LOG_ERROR) {
        ++g_host.errors;
    }
    std::fprintf(level >= XGU_LOG_WARNING ? stderr : stdout, "%s\n", message);
}

void sendMouse(xgu_input_type type, float x, float y, int button, WPARAM keys, float wheel = 0.0f) {
    xgu_input_event event{};
    event.struct_size = sizeof(event);
    event.type = type;
    event.x = x / g_host.devicePixelRatio;
    event.y = y / g_host.devicePixelRatio;
    event.delta_y = wheel;
    event.button = button;
    event.buttons = ((keys & MK_LBUTTON) ? XGU_BUTTONS_LEFT : 0u) | ((keys & MK_RBUTTON) ? XGU_BUTTONS_RIGHT : 0u) |
                    ((keys & MK_MBUTTON) ? XGU_BUTTONS_MIDDLE : 0u);
    event.modifiers = ((keys & MK_CONTROL) ? XGU_MOD_CTRL : 0u) | ((keys & MK_SHIFT) ? XGU_MOD_SHIFT : 0u);
    event.time = static_cast<double>(GetTickCount64()) / 1000.0;
    xgu_view_send_input(g_host.view, &event);
}

// False when the message is not one of the mouse.
bool handleMouse(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    POINT point{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
    const auto send = [&](xgu_input_type type, int button, float wheel = 0.0f) {
        sendMouse(type, static_cast<float>(point.x), static_cast<float>(point.y), button, LOWORD(wParam), wheel);
    };
    switch (msg) {
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        send(XGU_INPUT_MOUSE_MOVE, XGU_BUTTON_NONE);
        return true;
    }
    case WM_MOUSELEAVE:
        sendMouse(XGU_INPUT_POINTER_LEAVE, 0.0f, 0.0f, XGU_BUTTON_NONE, 0);
        return true;
    case WM_LBUTTONDOWN:
        SetCapture(hwnd);
        send(XGU_INPUT_MOUSE_DOWN, XGU_BUTTON_LEFT);
        return true;
    case WM_LBUTTONUP:
        ReleaseCapture();
        send(XGU_INPUT_MOUSE_UP, XGU_BUTTON_LEFT);
        return true;
    case WM_RBUTTONDOWN:
        send(XGU_INPUT_MOUSE_DOWN, XGU_BUTTON_RIGHT);
        return true;
    case WM_RBUTTONUP:
        send(XGU_INPUT_MOUSE_UP, XGU_BUTTON_RIGHT);
        return true;
    case WM_MOUSEWHEEL:
        ScreenToClient(hwnd, &point);
        // 100 CSS pixels a notch, as in browsers; positive scrolls down.
        send(XGU_INPUT_WHEEL, XGU_BUTTON_NONE,
             -100.0f * static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA);
        return true;
    default:
        return false;
    }
}

#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        const HRESULT hr_ = (expr);                                                                                    \
        if (FAILED(hr_)) fail(#expr, hr_);                                                                             \
    } while (0)

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            const UINT w = LOWORD(lParam);
            const UINT h = HIWORD(lParam);
            if (w > 0 && h > 0 && (w != g_host.width || h != g_host.height)) {
                g_host.width = w;
                g_host.height = h;
                g_host.resized = true;
            }
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            PostQuitMessage(0);
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        if (g_host.view != XGU_INVALID_VIEW && handleMouse(hwnd, msg, wParam, lParam)) {
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void waitForGpu() {
    const uint64_t value = ++g_host.fenceValue;
    CHECK(g_host.queue->Signal(g_host.fence.Get(), value));
    if (g_host.fence->GetCompletedValue() < value) {
        CHECK(g_host.fence->SetEventOnCompletion(value, g_host.fenceEvent));
        WaitForSingleObject(g_host.fenceEvent, INFINITE);
    }
}

void createDevice() {
    UINT factoryFlags = 0;
    if (g_host.debugLayer) {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
            XGU_LOG_INFO("D3D12 debug layer enabled");
        } else {
            XGU_LOG_WARNING("D3D12 debug layer unavailable (install Graphics Tools)");
        }
    }

    ComPtr<IDXGIFactory6> factory;
    CHECK(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&factory)));

    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                                    IID_PPV_ARGS(&adapter)));
         ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
            continue;
        }
        if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g_host.device)))) {
            char name[128];
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
            XGU_LOG_INFO("xgu_host: using adapter \"%s\"", name);
            break;
        }
    }
    if (!g_host.device) {
        fail("D3D12CreateDevice (no hardware adapter)", E_FAIL);
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    CHECK(g_host.device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&g_host.queue)));

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = g_host.width;
    scDesc.Height = g_host.height;
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = kBackBufferCount;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> swapChain1;
    CHECK(factory->CreateSwapChainForHwnd(g_host.queue.Get(), g_host.hwnd, &scDesc, nullptr, nullptr, &swapChain1));
    CHECK(swapChain1.As(&g_host.swapChain));
    factory->MakeWindowAssociation(g_host.hwnd, DXGI_MWA_NO_ALT_ENTER);
    for (UINT i = 0; i < kBackBufferCount; ++i) {
        CHECK(g_host.swapChain->GetBuffer(i, IID_PPV_ARGS(&g_host.backBuffers[i])));
    }

    CHECK(g_host.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_host.allocator)));
    CHECK(g_host.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_host.allocator.Get(), nullptr,
                                           IID_PPV_ARGS(&g_host.commandList)));
    CHECK(g_host.commandList->Close());
    CHECK(g_host.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_host.fence)));
    g_host.fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

void resizeSwapChain() {
    waitForGpu();
    for (auto& buffer : g_host.backBuffers) {
        buffer.Reset();
    }
    CHECK(g_host.swapChain->ResizeBuffers(kBackBufferCount, g_host.width, g_host.height, DXGI_FORMAT_B8G8R8A8_UNORM, 0));
    for (UINT i = 0; i < kBackBufferCount; ++i) {
        CHECK(g_host.swapChain->GetBuffer(i, IID_PPV_ARGS(&g_host.backBuffers[i])));
    }
}

void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    list->ResourceBarrier(1, &barrier);
}

// Reads the view texture back through a READBACK buffer and writes a top-down PNG.
bool saveViewTexturePng(ID3D12Resource* texture, uint32_t width, uint32_t height, const std::string& path) {
    D3D12_RESOURCE_DESC desc = texture->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT numRows = 0;
    UINT64 rowSizeInBytes = 0;
    UINT64 totalBytes = 0;
    g_host.device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &numRows, &rowSizeInBytes, &totalBytes);

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC bufferDesc{};
    bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufferDesc.Width = totalBytes;
    bufferDesc.Height = 1;
    bufferDesc.DepthOrArraySize = 1;
    bufferDesc.MipLevels = 1;
    bufferDesc.SampleDesc.Count = 1;
    bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    CHECK(g_host.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                 D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));

    CHECK(g_host.allocator->Reset());
    CHECK(g_host.commandList->Reset(g_host.allocator.Get(), nullptr));
    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = texture;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = readback.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = footprint;
    g_host.commandList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); // COMMON promotes to COPY_SOURCE
    CHECK(g_host.commandList->Close());
    ID3D12CommandList* lists[] = {g_host.commandList.Get()};
    g_host.queue->ExecuteCommandLists(1, lists);
    waitForGpu();

    void* mapped = nullptr;
    D3D12_RANGE readRange{0, static_cast<SIZE_T>(totalBytes)};
    CHECK(readback->Map(0, &readRange, &mapped));
    // Skia rendered with kBottomLeft origin, so texture row 0 is the bottom of the image: flip.
    const size_t tightRow = static_cast<size_t>(width) * 4u;
    std::vector<uint8_t> pixels(tightRow * height);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* srcRow = static_cast<const uint8_t*>(mapped) + footprint.Offset +
                                static_cast<size_t>(height - 1 - y) * footprint.Footprint.RowPitch;
        std::memcpy(pixels.data() + static_cast<size_t>(y) * tightRow, srcRow, tightRow);
    }
    D3D12_RANGE noWrite{0, 0};
    readback->Unmap(0, &noWrite);

    const SkImageInfo info = SkImageInfo::Make(static_cast<int>(width), static_cast<int>(height),
                                               kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    SkPixmap pixmap(info, pixels.data(), tightRow);
    SkFILEWStream stream(path.c_str());
    if (!stream.isValid()) {
        XGU_LOG_ERROR("xgu_host: cannot open %s for writing", path.c_str());
        return false;
    }
    if (!SkPngEncoder::Encode(&stream, pixmap, SkPngEncoder::Options{})) {
        XGU_LOG_ERROR("xgu_host: PNG encode failed");
        return false;
    }
    XGU_LOG_INFO("xgu_host: wrote %s (%ux%u)", path.c_str(), width, height);
    return true;
}

void renderEvent(xgu_render_event event, xgu_view_id view = XGU_INVALID_VIEW) {
    xgu_get_render_event_func()(xgu_render_event_base() + event, reinterpret_cast<void*>(view));
}

// What the main thread found out about the frame, as Unity's does before it issues events.
struct Frame {
    bool paint = false;
    ID3D12Resource* texture = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
};

// Submission thread.
void renderFrame(const Frame& frame) {
    // 1. Let the runtime paint into the view texture (same path as Unity's PAINT event).
    if (frame.paint) {
        const Clock::time_point start = Clock::now();
        renderEvent(XGU_EVT_PAINT, g_host.view);
        g_host.paintMs.push_back(millisecondsSince(start));
        g_host.lastPaint = Clock::now();
    }

    // 2. Copy the view texture into the back buffer.
    const UINT backIndex = g_host.swapChain->GetCurrentBackBufferIndex();
    ID3D12Resource* backBuffer = g_host.backBuffers[backIndex].Get();

    CHECK(g_host.allocator->Reset());
    CHECK(g_host.commandList->Reset(g_host.allocator.Get(), nullptr));
    transition(g_host.commandList.Get(), backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
    if (frame.texture) {
        // The view texture sits in COMMON (simultaneous access) and promotes to COPY_SOURCE implicitly.
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = backBuffer;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = frame.texture;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_RESOURCE_DESC target = backBuffer->GetDesc();
        D3D12_BOX box{};
        box.right = std::min<UINT>(frame.width, static_cast<UINT>(target.Width));
        box.bottom = std::min<UINT>(frame.height, target.Height);
        box.back = 1;
        g_host.commandList->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    }
    transition(g_host.commandList.Get(), backBuffer, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    CHECK(g_host.commandList->Close());
    ID3D12CommandList* lists[] = {g_host.commandList.Get()};
    g_host.queue->ExecuteCommandLists(1, lists);
    const HRESULT presented = g_host.swapChain->Present(1, 0);
    CHECK(presented);
    if (presented == DXGI_STATUS_OCCLUDED) {
        std::this_thread::sleep_for(std::chrono::milliseconds(16)); // nothing waits for the screen then
    }

    // 3. Signal the frame fence (the value retire() asked for) and keep it simple: wait.
    waitForGpu();
    if (xgu_has_pending_garbage()) {
        renderEvent(XGU_EVT_GC);
    }
}

// Submission thread. What Skia's context costs is in no PAINT event then.
void prepareSkia() {
    const Clock::time_point start = Clock::now();
    xgu::Runtime::instance().render().grContext()->ensureContext();
    std::printf("Skia's context: %.1f ms\n", millisecondsSince(start));
    if (!g_host.warmUp) {
        return;
    }
    std::vector<double> steps;
    for (int32_t left = xgu_warm_up_remaining(); left > 0;) {
        const Clock::time_point step = Clock::now();
        renderEvent(XGU_EVT_WARM_UP);
        const double ms = millisecondsSince(step);
        waitForGpu();
        const int32_t before = std::exchange(left, xgu_warm_up_remaining());
        if (left < before) {
            steps.push_back(ms);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1)); // its pictures are still being made
        }
    }
    double total = 0.0;
    for (const double ms : steps) {
        total += ms;
    }
    std::printf("warm-up: %zu events, %.0f ms\n", steps.size(), total);
}

void reportBench() {
    std::vector<double> sorted = g_host.paintMs;
    std::sort(sorted.begin(), sorted.end());
    std::printf("PAINT, %zu frames of %ux%u: first %.2f ms, median %.2f ms, longest %.2f ms\n", sorted.size(),
                g_host.width, g_host.height, g_host.paintMs.front(), sorted[sorted.size() / 2], sorted.back());
    if (sorted.size() < static_cast<size_t>(g_host.benchFrames)) {
        std::printf("the page stands still: no new frame for 2 s\n");
    }
}

// Main thread, between two frames. True when a bench or a screenshot has what it wants.
bool isDone(int& framesAfterFirst) {
    if (g_host.benchFrames <= 0 && g_host.screenshotPath.empty()) {
        return false;
    }
    if (!g_host.page.empty() && xgu_view_load_status(g_host.view) == 3) {
        return true; // the log says why, and that is an error
    }
    if (g_host.paintMs.empty()) {
        return false;
    }
    if (g_host.benchFrames > 0) {
        if (g_host.paintMs.size() < static_cast<size_t>(g_host.benchFrames) &&
            Clock::now() - g_host.lastPaint < std::chrono::seconds(2)) {
            return false;
        }
        reportBench();
    } else if (++framesAfterFirst < g_host.framesBeforeScreenshot) {
        return false;
    }
    if (!g_host.screenshotPath.empty()) {
        uint32_t width = 0;
        uint32_t height = 0;
        auto* texture = static_cast<ID3D12Resource*>(xgu_view_get_native_texture(g_host.view, &width, &height));
        if (!texture || !saveViewTexturePng(texture, width, height, g_host.screenshotPath)) {
            XGU_LOG_ERROR("xgu_host: screenshot failed");
        }
    }
    return true;
}

std::string toUtf8(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, out.data(), size, nullptr, nullptr);
    out.resize(static_cast<size_t>(size) - 1);
    return out;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == L"--debug") {
            g_host.debugLayer = true;
        } else if (arg == L"--warm-up") {
            g_host.warmUp = true;
        } else if (arg == L"--width" && hasValue) {
            g_host.width = static_cast<UINT>(_wtoi(argv[++i]));
        } else if (arg == L"--height" && hasValue) {
            g_host.height = static_cast<UINT>(_wtoi(argv[++i]));
        } else if (arg == L"--screenshot" && hasValue) {
            g_host.screenshotPath = toUtf8(argv[++i]);
        } else if (arg == L"--frames" && hasValue) {
            g_host.framesBeforeScreenshot = std::max(1, _wtoi(argv[++i]));
        } else if (arg == L"--bench") {
            g_host.benchFrames = hasValue && _wtoi(argv[i + 1]) > 0 ? _wtoi(argv[++i]) : 300;
        } else if (g_host.page.empty() && !arg.starts_with(L"--")) {
            g_host.page = std::filesystem::absolute(arg);
        } else {
            usage();
            return 1;
        }
    }
    if (g_host.width == 0 || g_host.height == 0 || (g_host.benchFrames > 0 && g_host.page.empty())) {
        usage();
        return 1;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = windowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"XguHostWindow";
    RegisterClassExW(&wc);

    RECT rect{0, 0, static_cast<LONG>(g_host.width), static_cast<LONG>(g_host.height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    g_host.hwnd = CreateWindowExW(0, wc.lpszClassName, L"xploit_game_ui host — Skia Ganesh D3D12",
                                  WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                                  rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr);
    // A window that closes on its own does not take the keyboard from the one in use.
    const bool closesItself = g_host.benchFrames > 0 || !g_host.screenshotPath.empty();
    ShowWindow(g_host.hwnd, closesItself ? SW_SHOWNOACTIVATE : SW_SHOW);

    xgu_init_desc init{};
    init.struct_size = sizeof(init);
    init.log_fn = &logToConsole;
    if (xgu_initialize(&init) != XGU_OK) {
        return 1;
    }

    createDevice();

    xgu::render::D3D12Handles handles;
    handles.device = g_host.device.Get();
    handles.queue = g_host.queue.Get();
    handles.frameFence = g_host.fence.Get();
    handles.nextFenceValue = [] { return g_host.fenceValue + 1; };
    xgu::Runtime::instance().render().setEventBase(0);
    xgu::Runtime::instance().render().setD3D12Device(handles);

    SubmissionThread submission;
    submission.post(&prepareSkia);
    submission.finish();

    const std::u8string uiRoot = g_host.page.parent_path().u8string();
    const std::u8string pageName = g_host.page.filename().u8string();
    g_host.devicePixelRatio = static_cast<float>(GetDpiForWindow(g_host.hwnd)) / 96.0f;
    xgu_view_desc viewDesc{};
    viewDesc.struct_size = sizeof(viewDesc);
    viewDesc.width = g_host.width;
    viewDesc.height = g_host.height;
    viewDesc.device_pixel_ratio = g_host.devicePixelRatio;
    viewDesc.format = XGU_FORMAT_BGRA8;
    viewDesc.provider = XGU_PROVIDER_D3D12_EXTERNAL;
    viewDesc.ui_root = g_host.page.empty() ? nullptr : reinterpret_cast<const char*>(uiRoot.c_str());
    viewDesc.name = "host";
    g_host.view = xgu_view_create(&viewDesc);
    if (g_host.page.empty()) {
        xgu_view_draw_test_frame(g_host.view);
    } else {
        xgu_view_load(g_host.view, reinterpret_cast<const char*>(pageName.c_str()));
    }

    const Clock::time_point start = Clock::now();
    uint64_t ticks = 0;
    int framesAfterFirst = 0;
    MSG msg{};
    while (g_host.running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                g_host.running = false;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        submission.finish();
        if (!g_host.running || isDone(framesAfterFirst)) {
            break;
        }
        if (g_host.resized) {
            g_host.resized = false;
            resizeSwapChain();
            xgu_view_resize(g_host.view, g_host.width, g_host.height, g_host.devicePixelRatio);
            if (g_host.page.empty()) {
                xgu_view_draw_test_frame(g_host.view);
            }
        }
        ++ticks;
        xgu_tick(g_host.benchFrames > 0 ? static_cast<double>(ticks) / 60.0 : millisecondsSince(start) / 1000.0);
        Frame frame;
        frame.paint = xgu_view_has_pending_frame(g_host.view);
        if (xgu_view_status(g_host.view) & XGU_ST_TEXTURE_READY) {
            frame.texture = static_cast<ID3D12Resource*>(
                xgu_view_get_native_texture(g_host.view, &frame.width, &frame.height));
        }
        submission.post([frame] { renderFrame(frame); });
    }

    submission.finish();
    xgu_view_destroy(g_host.view);
    g_host.view = XGU_INVALID_VIEW;
    submission.post([] {
        renderEvent(XGU_EVT_GC);
        waitForGpu();
        xgu::Runtime::instance().render().shutdownDevice(true);
    });
    submission.finish();
    xgu_shutdown();
    if (g_host.fenceEvent) {
        CloseHandle(g_host.fenceEvent);
    }
    return g_host.errors > 0 ? 1 : 0;
}
