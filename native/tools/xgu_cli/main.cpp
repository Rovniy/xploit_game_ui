// xgu_cli — headless tool.
//
//   xgu_cli --test-frame <out.png> [--width W] [--height H] [--dpr F]
//       Renders the built-in Stage 1 test frame through the CPU provider.
//   xgu_cli js <script.js> [--origin NAME]
//       Runs a script in a fresh view; console output goes to stdout/stderr.
//       Exit code 1 when the script reports an uncaught error.
//   xgu_cli layout <page.html> [--width W] [--height H] [--dpr F]
//       Loads the page, styles and lays it out, and prints the box tree as JSON
//       (used by the layout golden tests in CI).
//   xgu_cli render <page.html> <out.png> [--width W] [--height H] [--dpr F] [--frames N]
//       Loads, lays out and paints the page, then writes the result as PNG
//       (used by the golden image tests). With --frames the page first runs for
//       N frames at 60 Hz, so animations and requestAnimationFrame get somewhere.
//   xgu_cli bench <page.html> [--frames N] [--width W] [--height H] [--mouse X] [--threads T]
//       Ticks the page N times and reports what a frame costs, split into
//       style, layout, recording and rasterising. With --mouse the pointer goes
//       down the page at X, 32 pixels a frame. The page is rasterised by one
//       thread; a game without Direct3D 12 uses a quarter of the logical cores,
//       four at most, which --threads stands for.
//   xgu_cli serve <page.html> [--port P] [--seconds S] [--width W] [--height H]
//       Runs the page on the runtime thread with Chrome DevTools on
//       127.0.0.1:P (9222) until Ctrl+C, or for S seconds: a way to debug a
//       page without Unity.
//
// --no-jit with any of them runs V8 without its compilers, as XGU_INIT_NO_JIT does.
//
// A later stage adds `run <html>` for scripted input.

#include "core/Runtime.h"
#include "css/ComputedStyle.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "layout/LayoutEngine.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <include/core/SkImageInfo.h>
#include <include/core/SkPixmap.h>
#include <include/core/SkStream.h>
#include <include/encode/SkPngEncoder.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

int g_errorCount = 0;
bool g_noJit = false;

void usage() {
    std::fprintf(stderr,
                 "xgu_cli %s\n"
                 "usage:\n"
                 "  xgu_cli --test-frame <out.png> [--width W] [--height H] [--dpr F]\n"
                 "  xgu_cli js <script.js> [--origin NAME]\n"
                 "  xgu_cli layout <page.html> [--width W] [--height H] [--dpr F]\n"
                 "  xgu_cli render <page.html> <out.png> [--width W] [--height H] [--dpr F] [--frames N]\n"
                 "  xgu_cli bench <page.html> [--frames N] [--width W] [--height H] [--mouse X] [--threads T]\n"
                 "  xgu_cli serve <page.html> [--port P] [--seconds S] [--width W] [--height H]\n"
                 "with any of them:\n"
                 "  --no-jit   scripts are interpreted and never compiled to machine code\n",
                 xgu_version());
}

void logToConsole(void*, int level, const char* message) {
    if (level >= XGU_LOG_WARNING) {
        if (level == XGU_LOG_ERROR) {
            ++g_errorCount;
        }
        std::fprintf(stderr, "%s\n", message);
    } else {
        std::printf("%s\n", message);
    }
}

bool initialize(bool singleThreaded = true) {
    xgu_init_desc init{};
    init.struct_size = sizeof(init);
    init.log_fn = &logToConsole;
    init.flags = (singleThreaded ? XGU_INIT_SINGLE_THREADED : 0u) | (g_noJit ? XGU_INIT_NO_JIT : 0u);
    if (xgu_initialize(&init) != XGU_OK) {
        std::fprintf(stderr, "xgu_initialize failed\n");
        return false;
    }
    xgu::Runtime::instance().render().setNoDevice();
    return true;
}

xgu_view_id createCpuView(uint32_t width, uint32_t height, float dpr, const char* name) {
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = width;
    desc.height = height;
    desc.device_pixel_ratio = dpr;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    desc.name = name;
    return xgu_view_create(&desc);
}

int writePng(const std::string& path, const uint8_t* bottomUp, uint32_t width, uint32_t height) {
    // Convert bottom-up rows (Unity convention) to top-down for the PNG.
    const size_t rowBytes = static_cast<size_t>(width) * 4u;
    std::vector<uint8_t> topDown(rowBytes * height);
    for (uint32_t y = 0; y < height; ++y) {
        std::memcpy(topDown.data() + static_cast<size_t>(y) * rowBytes,
                    bottomUp + static_cast<size_t>(height - 1 - y) * rowBytes, rowBytes);
    }
    const SkImageInfo info =
        SkImageInfo::Make(static_cast<int>(width), static_cast<int>(height), kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    SkPixmap pixmap(info, topDown.data(), rowBytes);
    SkFILEWStream stream(path.c_str());
    if (!stream.isValid()) {
        std::fprintf(stderr, "cannot open %s for writing\n", path.c_str());
        return 2;
    }
    if (!SkPngEncoder::Encode(&stream, pixmap, SkPngEncoder::Options{})) {
        std::fprintf(stderr, "PNG encode failed\n");
        return 3;
    }
    return 0;
}

int commandTestFrame(int argc, char** argv) {
    std::string output;
    uint32_t width = 640;
    uint32_t height = 360;
    float dpr = 1.0f;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--test-frame" && i + 1 < argc) {
            output = argv[++i];
        } else if (arg == "--width" && i + 1 < argc) {
            width = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            height = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--dpr" && i + 1 < argc) {
            dpr = static_cast<float>(std::atof(argv[++i]));
        } else {
            usage();
            return 1;
        }
    }
    if (output.empty() || width == 0 || height == 0) {
        usage();
        return 1;
    }
    if (!initialize()) {
        return 4;
    }
    const xgu_view_id view = createCpuView(width, height, dpr, "cli");
    if (view == XGU_INVALID_VIEW) {
        std::fprintf(stderr, "view creation failed\n");
        return 4;
    }
    if (xgu_view_draw_test_frame(view) != XGU_OK) {
        std::fprintf(stderr, "test frame failed\n");
        return 5;
    }
    const void* pixels = nullptr;
    uint32_t size = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    uint64_t frameId = 0;
    if (!xgu_view_acquire_pixels(view, &pixels, &size, &w, &h, &frameId)) {
        std::fprintf(stderr, "no pixels available\n");
        return 6;
    }
    const int rc = writePng(output, static_cast<const uint8_t*>(pixels), w, h);
    xgu_view_release_pixels(view);
    xgu_view_destroy(view);
    xgu_shutdown();
    if (rc == 0) {
        std::printf("wrote %s (%ux%u, frame %llu)\n", output.c_str(), w, h, static_cast<unsigned long long>(frameId));
    }
    return rc;
}

int commandJs(int argc, char** argv) {
    std::string path;
    std::string origin;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--origin" && i + 1 < argc) {
            origin = argv[++i];
        } else if (path.empty()) {
            path = arg;
        } else {
            usage();
            return 1;
        }
    }
    if (path.empty()) {
        usage();
        return 1;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::fprintf(stderr, "cannot read %s\n", path.c_str());
        return 2;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string source = buffer.str();
    if (origin.empty()) {
        origin = path;
    }
    if (!initialize()) {
        return 4;
    }
    const xgu_view_id view = createCpuView(1, 1, 1.0f, "cli-js");
    if (view == XGU_INVALID_VIEW) {
        std::fprintf(stderr, "view creation failed\n");
        return 4;
    }
    const xgu_status status = xgu_view_execute_js(view, source.c_str(), origin.c_str());
    xgu_tick(0.0);
    xgu_view_destroy(view);
    xgu_shutdown();
    if (status != XGU_OK) {
        std::fprintf(stderr, "execute_js failed (%d)\n", static_cast<int>(status));
        return 5;
    }
    return g_errorCount > 0 ? 1 : 0;
}

// Prints one box and its subtree. Keeping this in the CLI (instead of the
// engine) means the dump format can change without touching the runtime.
void dumpBox(const xgu::layout::LayoutBox& box, int depth, bool last, std::string& out) {
    const std::string indent(static_cast<size_t>(depth) * 2, ' ');
    std::string name = "#anonymous";
    if (box.element()) {
        name = box.element()->tagName().string();
        if (!box.element()->id().empty()) {
            name += "#" + box.element()->id().string();
        }
        for (const xgu::Atom& className : box.element()->classList()) {
            name += "." + className.string();
        }
    }
    const xgu::layout::Rect& frame = box.borderBox();
    char buffer[512];
    std::snprintf(buffer, sizeof(buffer),
                  "%s{\"node\": \"%s\", \"x\": %.2f, \"y\": %.2f, \"width\": %.2f, \"height\": %.2f",
                  indent.c_str(), name.c_str(), frame.x, frame.y, frame.width, frame.height);
    out += buffer;

    std::vector<const xgu::layout::LayoutBox*> children;
    for (const auto& child : box.children()) {
        children.push_back(child.get());
    }
    for (const auto& child : box.atomicInlines()) {
        children.push_back(child.get());
    }
    if (children.empty()) {
        out += "}";
    } else {
        out += ", \"children\": [\n";
        for (size_t i = 0; i < children.size(); ++i) {
            dumpBox(*children[i], depth + 1, i + 1 == children.size(), out);
        }
        out += "\n" + indent + "]}";
    }
    if (!last) {
        out += ",";
    }
    out += "\n";
}

int commandLayout(int argc, char** argv) {
    std::string path;
    uint32_t width = 800;
    uint32_t height = 600;
    float dpr = 1.0f;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--width" && i + 1 < argc) {
            width = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            height = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--dpr" && i + 1 < argc) {
            dpr = static_cast<float>(std::atof(argv[++i]));
        } else if (path.empty()) {
            path = arg;
        } else {
            usage();
            return 1;
        }
    }
    if (path.empty()) {
        usage();
        return 1;
    }

    // The UI root is the file's directory, so relative references resolve.
    std::filesystem::path full = std::filesystem::absolute(path);
    const std::string uiRoot = full.parent_path().string();
    const std::string fileName = full.filename().string();

    if (!initialize()) {
        return 4;
    }
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = width;
    desc.height = height;
    desc.device_pixel_ratio = dpr;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    desc.ui_root = uiRoot.c_str();
    desc.name = "cli-layout";
    const xgu_view_id view = xgu_view_create(&desc);
    if (view == XGU_INVALID_VIEW) {
        std::fprintf(stderr, "view creation failed\n");
        return 4;
    }
    if (xgu_view_load(view, fileName.c_str()) != XGU_OK) {
        std::fprintf(stderr, "load failed\n");
        return 5;
    }

    int result = 0;
    xgu::Runtime::instance().views().withView(static_cast<xgu::ViewId>(view), [&](xgu::View& v) {
        xgu::layout::LayoutEngine* engine = v.layoutEngine();
        if (!engine || !engine->root()) {
            std::fprintf(stderr, "nothing was laid out\n");
            result = 6;
            return;
        }
        std::string out;
        dumpBox(*engine->root(), 0, true, out);
        std::fputs(out.c_str(), stdout);
    });

    xgu_view_destroy(view);
    xgu_shutdown();
    return result == 0 && g_errorCount > 0 ? 1 : result;
}

// Sorted timings, so the report can quote a median rather than an average that
// one slow frame skews.
double percentile(std::vector<double> values, double fraction) {
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const size_t index = static_cast<size_t>(fraction * static_cast<double>(values.size() - 1));
    return values[index];
}

int commandBench(int argc, char** argv) {
    std::string path;
    uint32_t width = 800;
    uint32_t height = 600;
    int frames = 240;
    int mouseX = -1;
    int threads = 1;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--width" && i + 1 < argc) {
            width = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            height = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--frames" && i + 1 < argc) {
            frames = std::atoi(argv[++i]);
        } else if (arg == "--mouse" && i + 1 < argc) {
            mouseX = std::atoi(argv[++i]);
        } else if (arg == "--threads" && i + 1 < argc) {
            threads = std::atoi(argv[++i]);
        } else if (path.empty()) {
            path = arg;
        } else {
            usage();
            return 1;
        }
    }
    if (path.empty() || frames <= 0) {
        usage();
        return 1;
    }

    const std::filesystem::path full = std::filesystem::absolute(path);
    const std::string uiRoot = full.parent_path().string();
    const std::string fileName = full.filename().string();

    if (!initialize()) {
        return 4;
    }
    xgu::Runtime::instance().render().setRasterThreads(threads);
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = width;
    desc.height = height;
    desc.device_pixel_ratio = 1.0f;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    desc.ui_root = uiRoot.c_str();
    desc.name = "cli-bench";
    const xgu_view_id view = xgu_view_create(&desc);
    if (view == XGU_INVALID_VIEW || xgu_view_load(view, fileName.c_str()) != XGU_OK) {
        std::fprintf(stderr, "load failed\n");
        return 5;
    }

    std::vector<double> total;
    std::vector<double> style;
    std::vector<double> layout;
    std::vector<double> paint;
    std::vector<double> raster;
    total.reserve(static_cast<size_t>(frames));

    // A steady 60 Hz clock, so animations and timers advance as they would in a
    // game rather than as fast as the loop runs.
    for (int i = 0; i < frames; ++i) {
        const auto start = std::chrono::steady_clock::now();
        if (mouseX >= 0) {
            xgu_input_event event{};
            event.struct_size = sizeof(event);
            event.type = XGU_INPUT_MOUSE_MOVE;
            event.button = -1;
            event.x = static_cast<float>(mouseX);
            event.y = static_cast<float>(static_cast<uint32_t>(i) * 32u % std::max(height, 1u));
            xgu_view_send_input(view, &event);
        }
        xgu_tick(static_cast<double>(i) / 60.0);
        const double elapsed =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

        xgu_frame_stats stats{};
        stats.struct_size = sizeof(stats);
        if (!xgu_view_get_stats(view, &stats)) {
            break;
        }
        total.push_back(elapsed);
        style.push_back(stats.style_ms);
        layout.push_back(stats.layout_ms);
        paint.push_back(stats.paint_ms);
        raster.push_back(stats.raster_ms);
    }

    xgu_frame_stats stats{};
    stats.struct_size = sizeof(stats);
    xgu_view_get_stats(view, &stats);

    std::printf("%s  %ux%u  %d frames\n", fileName.c_str(), width, height, frames);
    std::printf("  published %llu, skipped %llu\n", static_cast<unsigned long long>(stats.frames_published),
                static_cast<unsigned long long>(stats.frames_skipped));
    std::printf("  last damage %dx%d at %d,%d, %llu pixels of it\n", stats.damage_width, stats.damage_height,
                stats.damage_x, stats.damage_y, static_cast<unsigned long long>(stats.damage_pixels));
    const auto report = [](const char* name, const std::vector<double>& values) {
        std::printf("  %-8s median %6.3f ms   p95 %6.3f ms   max %6.3f ms\n", name, percentile(values, 0.5),
                    percentile(values, 0.95), percentile(values, 1.0));
    };
    report("frame", total);
    report("style", style);
    report("layout", layout);
    report("paint", paint);
    report("raster", raster);

    xgu_view_destroy(view);
    xgu_shutdown();
    return g_errorCount > 0 ? 1 : 0; // a page that failed has numbers too
}

int commandRender(int argc, char** argv) {
    std::string path;
    std::string output;
    uint32_t width = 800;
    uint32_t height = 600;
    float dpr = 1.0f;
    int frames = 0;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--width" && i + 1 < argc) {
            width = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            height = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--dpr" && i + 1 < argc) {
            dpr = static_cast<float>(std::atof(argv[++i]));
        } else if (arg == "--frames" && i + 1 < argc) {
            frames = std::atoi(argv[++i]);
        } else if (path.empty()) {
            path = arg;
        } else if (output.empty()) {
            output = arg;
        } else {
            usage();
            return 1;
        }
    }
    if (path.empty() || output.empty() || width == 0 || height == 0) {
        usage();
        return 1;
    }

    const std::filesystem::path full = std::filesystem::absolute(path);
    const std::string uiRoot = full.parent_path().string();
    const std::string fileName = full.filename().string();

    if (!initialize()) {
        return 4;
    }
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = width;
    desc.height = height;
    desc.device_pixel_ratio = dpr;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    desc.ui_root = uiRoot.c_str();
    desc.name = "cli-render";
    const xgu_view_id view = xgu_view_create(&desc);
    if (view == XGU_INVALID_VIEW) {
        std::fprintf(stderr, "view creation failed\n");
        return 4;
    }
    if (xgu_view_load(view, fileName.c_str()) != XGU_OK) {
        std::fprintf(stderr, "load failed\n");
        return 5;
    }
    // One tick more than frames: the first only sets the time to count from.
    for (int i = 0; frames > 0 && i <= frames; ++i) {
        xgu_tick(static_cast<double>(i) / 60.0);
    }
    xgu_view_repaint(view);

    const void* pixels = nullptr;
    uint32_t size = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    if (!xgu_view_acquire_pixels(view, &pixels, &size, &w, &h, nullptr)) {
        std::fprintf(stderr, "nothing was painted\n");
        return 6;
    }
    const int rc = writePng(output, static_cast<const uint8_t*>(pixels), w, h);
    xgu_view_release_pixels(view);
    xgu_view_destroy(view);
    xgu_shutdown();
    if (rc == 0) {
        std::printf("wrote %s (%ux%u)\n", output.c_str(), w, h);
    }
    return rc;
}

} // namespace

std::atomic<bool> g_stopServing{false};

BOOL WINAPI onConsoleSignal(DWORD) {
    g_stopServing.store(true);
    return TRUE;
}

int commandServe(int argc, char** argv) {
    std::string path;
    uint32_t width = 1280;
    uint32_t height = 720;
    int port = 9222;
    double seconds = 0.0;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--width" && i + 1 < argc) {
            width = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            height = static_cast<uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--port" && i + 1 < argc) {
            port = std::atoi(argv[++i]);
        } else if (arg == "--seconds" && i + 1 < argc) {
            seconds = std::atof(argv[++i]);
        } else if (path.empty()) {
            path = arg;
        } else {
            usage();
            return 1;
        }
    }
    if (path.empty() || width == 0 || height == 0 || port < 0 || port > 65535) {
        usage();
        return 1;
    }
    const std::filesystem::path full = std::filesystem::absolute(path);
    const std::string uiRoot = full.parent_path().string();
    const std::string fileName = full.filename().string();

    // The same threading as in Unity: JavaScript on its own thread, this one
    // ticking the frames.
    if (!initialize(false)) {
        return 4;
    }
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = width;
    desc.height = height;
    desc.device_pixel_ratio = 1.0f;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    desc.ui_root = uiRoot.c_str();
    desc.name = fileName.c_str();
    const xgu_view_id view = xgu_view_create(&desc);
    if (view == XGU_INVALID_VIEW || xgu_view_load(view, fileName.c_str()) != XGU_OK) {
        std::fprintf(stderr, "cannot load %s\n", full.string().c_str());
        return 5;
    }
    if (xgu_devtools_start(static_cast<uint16_t>(port)) != XGU_OK) {
        xgu_shutdown();
        return 6;
    }
    SetConsoleCtrlHandler(&onConsoleSignal, TRUE);
    std::printf("DevTools: chrome://inspect, or open devtools://devtools/bundled/js_app.html?v8only=true&ws=127.0.0.1:%u/devtools/page/%llu\n",
                static_cast<unsigned>(xgu_devtools_port()), static_cast<unsigned long long>(view));
    std::fflush(stdout);

    const auto start = std::chrono::steady_clock::now();
    while (!g_stopServing.load()) {
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (seconds > 0.0 && elapsed >= seconds) {
            break;
        }
        xgu_tick(elapsed);
        // Nothing shows the frames; taking them keeps the CPU provider going.
        const void* pixels = nullptr;
        uint32_t size = 0, w = 0, h = 0;
        if (xgu_view_acquire_pixels(view, &pixels, &size, &w, &h, nullptr)) {
            xgu_view_release_pixels(view);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    xgu_shutdown();
    return 0;
}

int main(int argc, char** argv) {
    // For every command, so that none has to know it.
    const auto isNoJit = [](const char* argument) { return std::strcmp(argument, "--no-jit") == 0; };
    char** const end = std::remove_if(argv + std::min(argc, 1), argv + argc, isNoJit);
    g_noJit = end != argv + argc;
    argc = static_cast<int>(end - argv);
    if (argc >= 2 && std::strcmp(argv[1], "serve") == 0) {
        return commandServe(argc, argv);
    }
    if (argc >= 2 && std::strcmp(argv[1], "js") == 0) {
        return commandJs(argc, argv);
    }
    if (argc >= 2 && std::strcmp(argv[1], "layout") == 0) {
        return commandLayout(argc, argv);
    }
    if (argc >= 2 && std::strcmp(argv[1], "render") == 0) {
        return commandRender(argc, argv);
    }
    if (argc >= 2 && std::strcmp(argv[1], "bench") == 0) {
        return commandBench(argc, argv);
    }
    if (argc >= 2 && std::strcmp(argv[1], "--test-frame") == 0) {
        return commandTestFrame(argc, argv);
    }
    usage();
    return 1;
}
