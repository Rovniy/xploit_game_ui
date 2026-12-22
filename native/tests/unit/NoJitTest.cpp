// XGU_INIT_NO_JIT. V8 is set up once in a process, so each case runs in one of its own:
// GoogleTest starts the program again for EXPECT_EXIT.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

std::string g_log;

void captureLog(void*, int, const char* message) {
    g_log += message ? message : "";
    g_log += '\n';
}

void initialize(uint32_t flags) {
    xgu_init_desc init{};
    init.struct_size = sizeof(init);
    init.log_fn = &captureLog;
    init.flags = XGU_INIT_SINGLE_THREADED | flags;
    if (xgu_initialize(&init) != XGU_OK) {
        std::exit(2);
    }
    xgu::Runtime::instance().render().setNoDevice();
}

// The memory that no file is behind and that may run: what a compiler has written.
size_t executablePrivateBytes() {
    size_t bytes = 0;
    MEMORY_BASIC_INFORMATION info{};
    for (const char* at = nullptr; VirtualQuery(at, &info, sizeof(info)) == sizeof(info);
         at = static_cast<const char*>(info.BaseAddress) + info.RegionSize) {
        constexpr DWORD kExecutable =
            PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (info.State == MEM_COMMIT && info.Type == MEM_PRIVATE && (info.Protect & kExecutable) != 0) {
            bytes += info.RegionSize;
        }
    }
    return bytes;
}

// Ends the process, with 0 when the log has every one of `expected`.
[[noreturn]] void finish(const std::vector<std::string>& expected) {
    int missing = 0;
    for (const std::string& line : expected) {
        if (g_log.find(line) == std::string::npos) {
            std::fprintf(stderr, "missing in the log: %s\n", line.c_str());
            ++missing;
        }
    }
    std::fprintf(stderr, "%s", g_log.c_str());
    std::fflush(stderr);
    std::_Exit(missing);
}

// Runs a page with a function hot enough to be compiled, a regular expression and
// an event.
[[noreturn]] void runPage(uint32_t flags, const char* machineCode) {
    const size_t before = executablePrivateBytes();
    initialize(flags);
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = 16;
    desc.height = 16;
    desc.device_pixel_ratio = 1.0f;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    const xgu_view_id view = xgu_view_create(&desc);
    xgu_view_load_html(view, R"html(<p id="p">1</p><script>
        function sum(n) { let s = 0; for (let i = 0; i < n; ++i) { s = (s + i * 7) % 1000003; } return s; }
        let total = 0;
        for (let i = 0; i < 300; ++i) { total += sum(1000); }
        document.getElementById('p').addEventListener('click', () => console.log('clicked'));
        document.getElementById('p').click();
        console.log('sum ' + total, 'regexp ' + 'a1b22c333'.replace(/([a-c])(\d+)/g, '$2$1'), typeof WebAssembly);
    </script>)html",
                       nullptr);
    for (int i = 1; i <= 3; ++i) {
        xgu_tick(i / 60.0);
    }
    captureLog(nullptr, 0, executablePrivateBytes() > before ? "machine code: some" : "machine code: none");
    finish({"clicked", "sum 148947300 regexp 1a22b333c undefined", machineCode});
}

[[noreturn]] void askTwice(uint32_t first, uint32_t second, const char* answer) {
    initialize(first);
    initialize(second);
    finish({answer});
}

} // namespace

TEST(NoJitDeathTest, ScriptsRunAndNoMachineCodeIsMadeOfThem) {
    EXPECT_EXIT(runPage(XGU_INIT_NO_JIT, "machine code: none"), ::testing::ExitedWithCode(0), "");
}

TEST(NoJitDeathTest, ByDefaultHotFunctionsAreCompiled) {
    EXPECT_EXIT(runPage(0, "machine code: some"), ::testing::ExitedWithCode(0), "");
}

TEST(NoJitDeathTest, TheFirstChoiceOfTheProcessStaysAndIsSaid) {
    EXPECT_EXIT(askTwice(0, XGU_INIT_NO_JIT, "already runs with its compilers"), ::testing::ExitedWithCode(0), "");
    EXPECT_EXIT(askTwice(XGU_INIT_NO_JIT, 0, "runs without its compilers"), ::testing::ExitedWithCode(0), "");
}
