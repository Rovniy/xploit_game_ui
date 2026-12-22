// unity-mock.js, the stand-in for the bridge that the package ships for pages in a
// browser: it stays out of the way in the engine, and in a page without the bridge it
// behaves as the bridge does.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::mutex g_logMutex;
std::vector<std::string> g_logs;

void captureLog(void*, int, const char* message) {
    std::lock_guard lock(g_logMutex);
    g_logs.emplace_back(message ? message : "");
}

std::string readMock() {
    const std::filesystem::path path = std::filesystem::path(XGU_TESTDATA_DIR) / ".." / ".." / ".." / "unity" /
                                       "Packages" / "com.xploit.game_ui" / "Web~" / "unity-mock.js";
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

class UnityMockTest : public ::testing::Test {
protected:
    void SetUp() override {
        {
            std::lock_guard lock(g_logMutex);
            g_logs.clear();
        }
        mock_ = readMock();
        ASSERT_FALSE(mock_.empty()) << "unity-mock.js was not found";
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.log_fn = &captureLog;
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu_set_log_callback(&captureLog, nullptr);
        xgu::Runtime::instance().render().setNoDevice();

        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 100;
        desc.height = 100;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "unity-mock-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    // The mock runs as a script of its own between the two, as a <script src> would.
    void load(const std::string& before, const std::string& after) {
        const std::string page = "<script>" + before + "</script>";
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
        ASSERT_EQ(xgu_view_execute_js(view_, mock_.c_str(), nullptr), XGU_OK);
        ASSERT_EQ(xgu_view_execute_js(view_, after.c_str(), nullptr), XGU_OK);
        for (int i = 0; i < 20; ++i) {
            clock_ += 1.0 / 60.0;
            xgu_tick(clock_);
        }
    }

    // What the page logged after the prefix, or a note that it logged nothing of the kind.
    static std::string logged(const std::string& prefix) {
        std::lock_guard lock(g_logMutex);
        for (const std::string& line : g_logs) {
            if (const size_t at = line.find(prefix); at != std::string::npos) {
                return line.substr(at + prefix.size());
            }
        }
        std::string all;
        for (const std::string& line : g_logs) {
            all += line + "\n";
        }
        return "(nothing; the log was:\n" + all + ")";
    }

    std::string mock_;
    xgu_view_id view_ = XGU_INVALID_VIEW;
    double clock_ = 0.0;
};

} // namespace

TEST_F(UnityMockTest, InTheEngineTheRealBridgeStays) {
    load("const real = Unity;", "console.log('MOCK ' + (Unity === real) + ' ' + typeof UnityMock + ' ' + Unity.isMock);");
    EXPECT_EQ(logged("MOCK "), "true undefined undefined");
}

TEST_F(UnityMockTest, WithoutTheBridgeItPlaysTheGame) {
    load("delete globalThis.Unity;", R"(
const seen = [];
Unity.on('health', (value, extra) => seen.push('health ' + value + ' ' + JSON.stringify(extra)));
UnityMock.log = false;
UnityMock.on('inventory', (...args) => seen.push('inventory ' + JSON.stringify(args)));
UnityMock.handle('getAmmo', (n) => n * 2);
UnityMock.handle('slow', async () => { await null; return { a: 1, f: () => 1 }; });
UnityMock.handle('nothing', () => undefined);
UnityMock.handle('fail', () => { throw new RangeError('too far'); });
(async () => {
  Unity.emit('inventory', 1, undefined, () => 2);
  seen.push('after emit');
  await UnityMock.send('health', 75, { at: new Date(0) });
  seen.push('ammo ' + await Unity.call('getAmmo', 15));
  seen.push('slow ' + JSON.stringify(await Unity.call('slow')));
  seen.push('nothing ' + await Unity.call('nothing'));
  try { await Unity.call('fail'); } catch (e) { seen.push('fail ' + e.name + ': ' + e.message + ' ' + (e instanceof Error)); }
  try { await Unity.call('missing'); } catch (e) { seen.push('missing ' + e.name + ': ' + e.message); }
  const cyclic = {};
  cyclic.self = cyclic;
  try { await Unity.call('getAmmo', cyclic); } catch (e) { seen.push('cyclic ' + e.name + ': ' + e.message); }
  try { Unity.emit('inventory', cyclic); } catch (e) { seen.push('emit cyclic ' + e.name); }
  try { Unity.on('health'); } catch (e) { seen.push('on ' + e.message); }
  console.log('MOCK ' + seen.join(' | '));
})();
)");
    EXPECT_EQ(logged("MOCK "),
              "after emit | inventory [1,null,null] | health 75 {\"at\":\"1970-01-01T00:00:00.000Z\"} | ammo 30 | "
              "slow {\"a\":1} | nothing null | fail RangeError: too far true | "
              "missing ReferenceError: no C# function is registered as \"missing\" | "
              "cyclic TypeError: arguments are not JSON-serialisable | emit cyclic TypeError | "
              "on Unity.on needs an event name and a function");
}

TEST_F(UnityMockTest, WithoutTheBridgeItKeepsTheState) {
    load("delete globalThis.Unity;", R"(
        const log = [];
        const show = v => v === undefined ? 'none' : JSON.stringify(v);
        UnityMock.setState('gold', 5);
        const stop = Unity.watch('gold', v => log.push(show(v)));
        UnityMock.setState('gold', 6).setState('gold', 7).setState('gold', 7);
        UnityMock.setState('bag', { items: [1] });
        const errors = [];
        try { Unity.state.gold = 1; } catch (e) { errors.push(e.message); }
        try { Unity.watch('gold'); } catch (e) { errors.push(e.message); }
        setTimeout(() => {
            UnityMock.removeState('gold');
            setTimeout(() => {
                stop();
                UnityMock.setState('gold', 8);
                setTimeout(() => console.log('STATE ' + log.join(',') + ' | ' + Object.keys(Unity.state).join() +
                    ' ' + Object.isFrozen(Unity.state.bag.items) + ' ' + ('gold' in Unity.state) +
                    ' | ' + errors.join(' | ')), 0);
            }, 0);
        }, 0);
    )");
    EXPECT_EQ(logged("STATE "), "5,7,none | bag,gold true true | Unity.state is read-only: the game sets it with SetState | "
                                "Unity.watch needs a key and a function");
}

TEST_F(UnityMockTest, EachHandlerGetsArgumentsOfItsOwn) {
    load("delete globalThis.Unity;", "Unity.on('items', list => { list.push(3); });"
                                     "Unity.on('items', list => console.log('second got ' + list));"
                                     "UnityMock.send('items', [1, 2]);");
    EXPECT_EQ(logged("second got "), "1,2");
}

TEST_F(UnityMockTest, OffAndResetForgetHandlers) {
    load("delete globalThis.Unity;", R"(
const seen = [];
const one = (v) => seen.push('one ' + v);
const two = (v) => seen.push('two ' + v);
Unity.on('tick', one);
Unity.on('tick', two);
UnityMock.log = false;
(async () => {
  await UnityMock.send('tick', 1);
  Unity.off('tick', one);
  await UnityMock.send('tick', 2);
  Unity.off('tick');
  await UnityMock.send('tick', 3);
  Unity.on('tick', one);
  UnityMock.reset();
  await UnityMock.send('tick', 4);
  console.log('MOCK ' + seen.join(' | '));
})();
)");
    EXPECT_EQ(logged("MOCK "), "one 1 | two 1 | two 2");
}
