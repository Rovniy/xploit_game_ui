// Unity.state and Unity.watch: the state the host gives a view.

#include "bridge/StateStore.h"
#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <mutex>
#include <string>
#include <vector>

namespace {

using xgu::bridge::StateStore;

std::mutex g_logMutex;
std::vector<std::string> g_logs;

void (*g_onLog)(const std::string& message) = nullptr; // what a test does while the runtime logs

void captureLog(void*, int, const char* message) {
    {
        std::lock_guard lock(g_logMutex);
        g_logs.emplace_back(message ? message : "");
    }
    if (g_onLog) {
        g_onLog(message ? message : "");
    }
}

TEST(StateStore, TellsOnlyWhatChanged) {
    StateStore store;
    EXPECT_TRUE(store.set("gold", std::string("10")));
    EXPECT_FALSE(store.set("gold", std::string("10")));
    EXPECT_TRUE(store.set("hp", std::string("{\"now\":5}")));
    EXPECT_TRUE(store.set("gold", std::string("11")));
    EXPECT_FALSE(store.set("mana", std::nullopt)); // never there
    EXPECT_TRUE(store.set("hp", std::nullopt));

    std::vector<StateStore::Change> changes;
    EXPECT_EQ(store.takeChanges(1, changes), store.version());
    ASSERT_EQ(changes.size(), 2u);
    EXPECT_EQ(changes[0].key, "gold");
    EXPECT_EQ(changes[1].key, "hp");
    EXPECT_EQ(store.keys(), std::vector<std::string>{"gold"});
    std::string json;
    uint64_t version = 0;
    EXPECT_TRUE(store.get("gold", json, version));
    EXPECT_EQ(json, "11");
    EXPECT_FALSE(store.get("hp", json, version));
}

TEST(StateStore, ARemovedKeyIsToldOnceAndForgotten) {
    StateStore store;
    store.set("a", std::string("1"));
    store.set("b", std::string("2"));
    std::vector<StateStore::Change> changes;
    uint64_t seen = store.takeChanges(0, changes);
    ASSERT_EQ(changes.size(), 2u);

    // Removed and there again before anybody asked: one change, and not a removal.
    changes.clear();
    store.set("a", std::nullopt);
    EXPECT_FALSE(store.contains("a"));
    store.set("a", std::string("3"));
    seen = store.takeChanges(seen, changes);
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0].key, "a");
    EXPECT_TRUE(store.contains("a"));

    changes.clear();
    store.set("a", std::nullopt);
    store.set("b", std::string("4"));
    seen = store.takeChanges(seen, changes);
    ASSERT_EQ(changes.size(), 2u);
    EXPECT_EQ(changes[0].key, "a");
    EXPECT_EQ(changes[1].key, "b");
    EXPECT_EQ(store.keys(), std::vector<std::string>{"b"});

    // Nothing is told twice, and a key set after its removal is a new one.
    changes.clear();
    seen = store.takeChanges(seen, changes);
    EXPECT_TRUE(changes.empty());
    EXPECT_FALSE(store.set("a", std::nullopt));
    EXPECT_TRUE(store.set("a", std::string("5")));
    store.takeChanges(seen, changes);
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0].key, "a");
    // Asked from the beginning, as a new page does, the removals are not there.
    changes.clear();
    store.set("b", std::nullopt);
    store.takeChanges(store.version(), changes);
    EXPECT_TRUE(changes.empty()) << "the page came after the removal";
    store.takeChanges(0, changes);
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0].key, "a");
}

class StateTest : public ::testing::Test {
protected:
    void SetUp() override {
        {
            std::lock_guard lock(g_logMutex);
            g_logs.clear();
        }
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
        desc.name = "state-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    void load(const std::string& script) {
        ASSERT_EQ(xgu_view_load_html(view_, ("<script>" + script + "</script>").c_str(), nullptr), XGU_OK);
        frames(4);
    }
    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            clock_ += 1.0 / 60.0;
            xgu_tick(clock_);
        }
    }
    void set(const char* key, const char* json) { ASSERT_EQ(xgu_view_set_state(view_, key, json), XGU_OK); }

    // The value of an expression in the page, as a string.
    std::string eval(const std::string& expression) {
        const std::string prefix = "EVAL" + std::to_string(++evals_) + " ";
        const std::string script = "console.log(" + quote(prefix) + " + String(" + expression + "))";
        if (xgu_view_execute_js(view_, script.c_str(), nullptr) != XGU_OK) {
            return "(execute_js failed)";
        }
        frames(2);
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
    static std::string quote(const std::string& text) { return "'" + text + "'"; }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    double clock_ = 0.0;
    int evals_ = 0;
};

TEST_F(StateTest, APageReadsWhatWasSetBeforeItLoaded) {
    set("player", "{\"name\":\"Ann\",\"gold\":12}");
    set("gone", "1");
    set("gone", nullptr);
    ASSERT_EQ(xgu_view_load_html(view_,
                                 "<script>"
                                 "window.seen = Unity.state.player.name + ' ' + Unity.state.player.gold +"
                                 " ' ' + ('gone' in Unity.state) + ' ' + Object.keys(Unity.state).join();"
                                 "</script>",
                                 nullptr),
              XGU_OK);
    frames(4);
    EXPECT_EQ(eval("window.seen"), "Ann 12 false player");
}

TEST_F(StateTest, AWatcherGetsTheValueNowAndEachChangeOnce) {
    load("window.log = [];"
         "window.stop = Unity.watch('gold', v => log.push(v === undefined ? 'none' : v));");
    EXPECT_EQ(eval("log.join()"), "none");
    set("gold", "5");
    frames(2);
    set("gold", "5"); // the same value is no news
    frames(2);
    set("gold", "6");
    set("gold", "7"); // one frame, two values: the last one counts
    frames(2);
    set("gold", nullptr);
    frames(2);
    EXPECT_EQ(eval("log.join()"), "none,5,7,none");
    EXPECT_EQ(eval("(stop(), stop(), typeof stop)"), "function");
    set("gold", "8");
    frames(2);
    EXPECT_EQ(eval("log.join()"), "none,5,7,none");
}

// The host writes on its own thread, also while the page is being told of the value
// before. Here it does so from the log callback, which runs at just that moment: after
// the value was read, and before the watchers get it.
TEST_F(StateTest, AValueSetWhileTheOneBeforeItIsToldIsNotLost) {
    static xgu_view_id view;
    view = view_;
    load("window.log = [];"
         "Unity.watch('hint', v => log.push(v === undefined ? 'none' : v));");
    g_onLog = [](const std::string& message) {
        if (message.find("is not valid JSON") != std::string::npos) {
            g_onLog = nullptr;
            EXPECT_EQ(xgu_view_set_state(view, "hint", "2"), XGU_OK);
        }
    };
    set("hint", "{");
    frames(3);
    EXPECT_EQ(g_onLog, nullptr) << "the value was not parsed";
    g_onLog = nullptr;
    EXPECT_EQ(eval("log.join() + ' ' + Unity.state.hint"), "none,none,2 2");
}

TEST_F(StateTest, AHandlerOfASendSeesTheStateSetBeforeIt) {
    load("window.seen = '';"
         "Unity.on('opened', () => { seen = Unity.state.page; });");
    set("page", "\"inventory\"");
    ASSERT_EQ(xgu_view_send_event(view_, "opened", nullptr), XGU_OK);
    frames(2);
    EXPECT_EQ(eval("window.seen"), "inventory");
}

TEST_F(StateTest, TheValuesAreFrozenAndTheStateIsReadOnly) {
    set("player", "{\"bag\":[1,2]}");
    load("window.out = [];"
         "try { Unity.state.player = 1; } catch (e) { out.push(e.name); }"
         "try { delete Unity.state.player; } catch (e) { out.push(e.name); }"
         "out.push(Object.isFrozen(Unity.state.player), Object.isFrozen(Unity.state.player.bag),"
         " Unity.state.player === Unity.state.player);");
    EXPECT_EQ(eval("out.join()"), "TypeError,TypeError,true,true,true");
}

TEST_F(StateTest, WatchersStopAndStartInsideHandlers) {
    load("window.log = [];"
         "let stopB;"
         "Unity.watch('x', v => { log.push('a' + v); if (v === 2 && stopB) stopB(); });"
         "stopB = Unity.watch('x', v => log.push('b' + v));"
         "Unity.watch('x', v => { if (v === 3) Unity.watch('x', w => log.push('c' + w)); });");
    set("x", "2");
    frames(2);
    set("x", "3");
    frames(2);
    set("x", "4");
    frames(2);
    // b stopped before its turn at 2; c started at 3 and got 3 at once.
    EXPECT_EQ(eval("log.join()"), "aundefined,bundefined,a2,a3,c3,a4,c4");
}

TEST_F(StateTest, ARemovalIsNotToldToAWatcherThatCameAfterIt) {
    set("x", "1");
    set("y", "2");
    load("window.log = [];"
         "Unity.watch('x', v => { if (v === 5) { Unity.watch('y', w => log.push('late ' + w)); } });"
         "Unity.watch('y', w => log.push('early ' + w));");
    set("x", "5");
    ASSERT_EQ(xgu_view_set_state(view_, "y", nullptr), XGU_OK);
    frames(3);
    EXPECT_EQ(eval("log.join() + ' ' + ('y' in Unity.state) + ' ' + Object.keys(Unity.state)"),
              "early 2,late undefined,early undefined false x");
}

TEST_F(StateTest, ANewDocumentReadsTheStateAndForgetsTheOldWatchers) {
    load("Unity.watch('n', v => { window.old = (window.old || 0) + 1; });");
    set("n", "1");
    frames(2);
    ASSERT_EQ(xgu_view_load_html(view_,
                                 "<script>window.log = [];"
                                 "Unity.watch('n', v => log.push(v));</script>",
                                 nullptr),
              XGU_OK);
    frames(4);
    set("n", "2");
    frames(2);
    EXPECT_EQ(eval("log.join() + ' ' + window.old"), "1,2 undefined");
}

TEST_F(StateTest, BadArgumentsAreRefused) {
    EXPECT_EQ(xgu_view_set_state(view_, nullptr, "1"), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_set_state(view_, "", "1"), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_set_state(XGU_INVALID_VIEW, "a", "1"), XGU_ERR_INVALID_VIEW);
    load("window.out = [];"
         "try { Unity.watch('a'); } catch (e) { out.push(e.message); }"
         "try { Unity.watch('a', 1); } catch (e) { out.push(e.message); }");
    EXPECT_EQ(eval("out.join(' | ')"), "Unity.watch needs a key and a function | Unity.watch needs a key and a function");
}

TEST_F(StateTest, AThrowingWatcherDoesNotStopTheOthers) {
    load("window.log = [];"
         "Unity.watch('k', v => { if (v) throw new Error('boom'); });"
         "Unity.watch('k', v => log.push(v));");
    set("k", "1");
    frames(2);
    EXPECT_EQ(eval("log.join()"), ",1");
}

} // namespace
