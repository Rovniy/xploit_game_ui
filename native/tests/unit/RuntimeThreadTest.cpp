// The runtime thread itself, and the runtime on a thread of its own the way Unity
// uses it: batches, coalesced input, the stack, and scripts that never end.

#include "core/Log.h"
#include "core/Runtime.h"
#include "core/RuntimeThread.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {

bool waitUntil(const std::function<bool()>& condition, std::chrono::milliseconds limit = 10s) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(2ms);
    }
    return true;
}

// Uses `depth` pages of stack; the sum keeps the compiler from removing it.
int useStack(int depth) {
    volatile char page[4096];
    page[0] = static_cast<char>(depth);
    page[4095] = 1;
    return depth == 0 ? page[0] : useStack(depth - 1) + page[4095];
}

} // namespace

TEST(RuntimeThreadTest, RunsTheBatchHandlerOnceAfterTheWaitingTasks) {
    xgu::RuntimeThread thread;
    std::vector<std::string> order;
    std::promise<void> done;
    thread.setBatchHandler([&] {
        order.emplace_back("batch");
        if (order.size() > 4) {
            done.set_value();
        }
    });
    ASSERT_TRUE(thread.start(false));
    std::promise<void> gate;
    std::promise<void> started;
    thread.post([&] {
        started.set_value();
        gate.get_future().wait();
        order.emplace_back("gate");
    });
    started.get_future().wait();
    for (const char* name : {"a", "b"}) {
        thread.post([&order, name] { order.emplace_back(name); });
    }
    gate.set_value();
    ASSERT_EQ(done.get_future().wait_for(5s), std::future_status::ready);
    thread.stop();
    EXPECT_EQ(order, (std::vector<std::string>{"gate", "batch", "a", "b", "batch"}));
}

TEST(RuntimeThreadTest, AnErrorThatCannotBeLoggedDoesNotEndTheThread) {
    xgu::Log::setCallback([](void*, int, const char*) { throw std::bad_alloc(); }, nullptr);
    xgu::RuntimeThread thread;
    EXPECT_TRUE(thread.start(false));
    thread.post([] { throw std::runtime_error("no luck"); });
    std::promise<void> done;
    thread.post([&] { done.set_value(); });
    EXPECT_EQ(done.get_future().wait_for(5s), std::future_status::ready);
    thread.stop();
    xgu::Log::setCallback(nullptr, nullptr);
}

TEST(RuntimeThreadTest, InlineTheBatchHandlerFollowsTheOutermostTask) {
    xgu::RuntimeThread thread;
    std::vector<std::string> order;
    thread.setBatchHandler([&] { order.emplace_back("batch"); });
    ASSERT_TRUE(thread.start(true));
    thread.post([&] {
        thread.post([&] { order.emplace_back("inner"); });
        order.emplace_back("outer");
    });
    EXPECT_EQ(order, (std::vector<std::string>{"inner", "outer", "batch"}));
}

TEST(RuntimeThreadTest, ATaskReplacesOnlyTheOneQueuedRightBeforeIt) {
    xgu::RuntimeThread thread;
    ASSERT_TRUE(thread.start(false));
    std::vector<int> ran;
    std::promise<void> gate;
    thread.post([&] { gate.get_future().wait(); });
    std::this_thread::sleep_for(20ms); // let it take the gate on its own
    thread.post([&] { ran.push_back(1); }, 7);
    thread.post([&] { ran.push_back(2); }, 7);
    thread.post([&] { ran.push_back(3); });
    thread.post([&] { ran.push_back(4); }, 7);
    thread.post([&] { ran.push_back(5); }, 8);
    gate.set_value();
    thread.stop(); // drains
    EXPECT_EQ(ran, (std::vector<int>{2, 3, 4, 5}));
}

TEST(RuntimeThreadTest, AnExceptionEndsTheTaskAndNotTheProcess) {
    xgu::RuntimeThread thread;
    ASSERT_TRUE(thread.start(false));
    std::atomic<bool> ran{false};
    thread.post([] { throw std::runtime_error("boom"); });
    thread.post([&] { ran = true; });
    thread.stop();
    EXPECT_TRUE(ran);
}

TEST(RuntimeThreadTest, HasRoomForDeepRecursion) {
    xgu::RuntimeThread thread;
    ASSERT_TRUE(thread.start(false));
    std::atomic<int> result{0};
    thread.post([&] { result = useStack(2500); }); // 10 MB
    thread.stop();
    EXPECT_EQ(result, 2500);
}

TEST(RuntimeThreadTest, WakesUpByItselfWhenAsked) {
    xgu::RuntimeThread thread;
    std::atomic<int> batches{0};
    thread.setBatchHandler([&] {
        if (++batches < 3) {
            thread.wakeAt(std::chrono::steady_clock::now() + 10ms);
        }
    });
    ASSERT_TRUE(thread.start(false));
    thread.post([] {});
    EXPECT_TRUE(waitUntil([&] { return batches == 3; }, 5s));
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(batches, 3) << "once for each time it was asked";
    thread.stop();
}

TEST(RuntimeThreadTest, ReportsAStallOnce) {
    xgu::RuntimeThread thread;
    std::atomic<int> reports{0};
    thread.setStallHandler([&](double seconds) {
        EXPECT_GE(seconds, 0.1);
        ++reports;
    }, 100ms);
    ASSERT_TRUE(thread.start(false));
    thread.post([] {}); // no stall
    thread.post([&] {
        EXPECT_TRUE(waitUntil([&] { return reports > 0; }, 10s));
        std::this_thread::sleep_for(150ms); // the watchdog looks every 25 ms
    });
    thread.stop();
    EXPECT_EQ(reports, 1);
}

// --- the whole runtime ---------------------------------------------------------

namespace {

std::mutex g_logMutex;
std::vector<std::string> g_logs;

void captureLog(void*, int, const char* message) {
    std::lock_guard lock(g_logMutex);
    g_logs.emplace_back(message ? message : "");
}

bool logged(const std::string& needle) {
    std::lock_guard lock(g_logMutex);
    for (const std::string& line : g_logs) {
        if (line.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

class ThreadedRuntimeTest : public ::testing::Test {
protected:
    void SetUp() override {
        {
            std::lock_guard lock(g_logMutex);
            g_logs.clear();
        }
        xgu_shutdown(); // an earlier test may have left the single-threaded one
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.log_fn = &captureLog;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu_set_log_callback(&captureLog, nullptr);
        xgu::Runtime::instance().render().setNoDevice();
    }

    void TearDown() override {
        xgu_shutdown();
        xgu_set_log_callback(nullptr, nullptr);
    }

    static xgu_view_id create(uint32_t size = 64) {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = size;
        desc.height = size;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "threaded-test";
        return xgu_view_create(&desc);
    }

    static xgu_view_id load(const std::string& html) {
        const xgu_view_id view = create();
        EXPECT_EQ(xgu_view_load_html(view, html.c_str(), nullptr), XGU_OK);
        EXPECT_TRUE(waitUntil([&] { return xgu_view_get_state(view) == XGU_STATE_INTERACTIVE; }));
        return view;
    }

    // Keeps the runtime thread busy until the returned gate is opened, so what
    // the test sends next is all waiting when it goes on.
    static std::promise<void> holdRuntimeThread() {
        std::promise<void> gate;
        auto held = std::make_shared<std::promise<void>>();
        std::future<void> holding = held->get_future();
        auto opened = std::make_shared<std::future<void>>(gate.get_future());
        xgu::Runtime::instance().thread().post([opened, held] {
            held->set_value();
            opened->wait();
        });
        holding.wait();
        return gate;
    }

    // Returns when what was posted before has run and is painted: the thread takes
    // the second task only after the batch of the first.
    static void finishBatch() {
        holdRuntimeThread().set_value();
        holdRuntimeThread().set_value();
    }

    // Not a lambda in the test: MSVC 14.52 takes one with a gtest macro in it for
    // a constant expression and gives 0.
    static uint64_t framesPublished(xgu_view_id view) {
        xgu_frame_stats stats{};
        stats.struct_size = sizeof(stats);
        EXPECT_TRUE(xgu_view_get_stats(view, &stats));
        return stats.frames_published;
    }

    static void sendMouse(xgu_view_id view, xgu_input_type type, float x) {
        xgu_input_event event{};
        event.struct_size = sizeof(event);
        event.type = type;
        event.x = x;
        event.y = 5.0f;
        event.button = type == XGU_INPUT_MOUSE_MOVE ? XGU_BUTTON_NONE : XGU_BUTTON_LEFT;
        ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    }
};

const char* const kEndless = "<script>console.log('looping'); for (;;) {}</script>";

} // namespace

TEST_F(ThreadedRuntimeTest, AnEndlessScriptDoesNotOutliveItsView) {
    const xgu_view_id stuck = create();
    ASSERT_EQ(xgu_view_load_html(stuck, kEndless, nullptr), XGU_OK);
    ASSERT_TRUE(waitUntil([] { return logged("looping"); }));
    ASSERT_EQ(xgu_view_destroy(stuck), XGU_OK);

    const xgu_view_id next = create();
    ASSERT_EQ(xgu_view_load_html(next, "<p>fine</p>", nullptr), XGU_OK);
    EXPECT_TRUE(waitUntil([&] { return xgu_view_get_state(next) == XGU_STATE_INTERACTIVE; }))
        << "the runtime thread is free again";
    EXPECT_EQ(xgu_has_pending_garbage(), 0);
}

TEST_F(ThreadedRuntimeTest, AnEndlessListenerDoesNotHoldUpShutdown) {
    // Nested: the loop runs in a listener that script called. Both have to end.
    const xgu_view_id view = create();
    ASSERT_EQ(xgu_view_load_html(view, R"html(<div id="d"></div><script>
      const d = document.getElementById('d');
      d.addEventListener('ping', function () { console.log('looping'); for (;;) {} });
      for (;;) { d.dispatchEvent(new Event('ping')); }
    </script>)html",
                                 nullptr),
              XGU_OK);
    ASSERT_TRUE(waitUntil([] { return logged("looping"); }));
    std::future<void> shutdown = std::async(std::launch::async, [] { xgu_shutdown(); });
    ASSERT_EQ(shutdown.wait_for(10s), std::future_status::ready);
}

TEST_F(ThreadedRuntimeTest, AnEndlessScriptIsStoppedInsideOfACall) {
    // The stop arrives while the engine runs script on behalf of a call, or while it
    // formats a value, and must not be lost there.
    for (const char* loop :
         {"const big = { items: Array.from({ length: 5000 }, (_, i) => ({ id: i, name: 'item' + i })) };"
          " for (;;) console.log(big);",
          "const slow = { toJSON() { const end = Date.now() + 100; while (Date.now() < end); return 1; } };"
          " for (;;) console.log(slow);",
          "const slow = { toString() { const end = Date.now() + 100; while (Date.now() < end); return 'x'; } };"
          " for (;;) document.body.title = slow;",
          "for (;;) document.body.classList.toggle('a');"}) {
        const xgu_view_id stuck = create();
        const std::string page = std::string("<body><script>console.log('looping');") + loop + "</script>";
        ASSERT_EQ(xgu_view_load_html(stuck, page.c_str(), nullptr), XGU_OK);
        ASSERT_TRUE(waitUntil([] { return logged("looping"); }));
        std::this_thread::sleep_for(50ms);
        ASSERT_EQ(xgu_view_destroy(stuck), XGU_OK);
        const xgu_view_id next = create();
        ASSERT_EQ(xgu_view_load_html(next, "<p>fine</p>", nullptr), XGU_OK);
        EXPECT_TRUE(waitUntil([&] { return xgu_view_get_state(next) == XGU_STATE_INTERACTIVE; })) << loop;
        xgu_view_destroy(next);
        std::lock_guard lock(g_logMutex);
        g_logs.clear();
    }
}

TEST_F(ThreadedRuntimeTest, AnEndlessLoopOverBuiltInsIsStopped) {
    // Small enough for the optimiser to unroll, and nothing in it calls back.
    for (const char* loop : {"let s = 0; for (;;) { s = new Array(1000).fill(1); }",
                             "const a = []; for (;;) { a.push(new Array(1000).fill(a.length)); }"}) {
        const xgu_view_id stuck = create();
        const std::string page = std::string("<script>console.log('looping');") + loop + "</script>";
        ASSERT_EQ(xgu_view_load_html(stuck, page.c_str(), nullptr), XGU_OK);
        ASSERT_TRUE(waitUntil([] { return logged("looping"); }));
        std::this_thread::sleep_for(500ms); // long enough to be optimised
        ASSERT_EQ(xgu_view_destroy(stuck), XGU_OK);
        const xgu_view_id next = create();
        ASSERT_EQ(xgu_view_load_html(next, "<p>fine</p>", nullptr), XGU_OK);
        ASSERT_TRUE(waitUntil([&] { return xgu_view_get_state(next) == XGU_STATE_INTERACTIVE; })) << loop;
        ASSERT_EQ(xgu_view_destroy(next), XGU_OK);
    }
}

TEST_F(ThreadedRuntimeTest, AViewStoppedAtABreakpointCanBeDestroyed) {
    const xgu_view_id view = load("<p>debug me</p>");
    const auto hostGot = [](const std::string& needle) {
        return waitUntil([&] {
            xgu_view_id source = XGU_INVALID_VIEW;
            const char* message = nullptr;
            while (xgu_devtools_poll(&source, &message)) {
                if (std::string(message).find(needle) != std::string::npos) {
                    return true;
                }
            }
            return false;
        });
    };
    ASSERT_EQ(xgu_view_devtools_send(view, R"({"id":1,"method":"Debugger.enable"})"), XGU_OK);
    ASSERT_TRUE(hostGot("\"id\":1"));
    ASSERT_EQ(xgu_view_execute_js(view, "debugger; for (;;) {}", nullptr), XGU_OK);
    ASSERT_TRUE(hostGot("Debugger.paused"));
    ASSERT_EQ(xgu_view_destroy(view), XGU_OK);
    load("<p>the runtime thread goes on</p>");
}

TEST_F(ThreadedRuntimeTest, LoadStatusIsAboutTheNewestRequest) {
    const xgu_view_id view = load("<p>first</p>");
    EXPECT_EQ(xgu_view_load_status(view), 2);

    std::promise<void> gate = holdRuntimeThread();
    ASSERT_EQ(xgu_view_load(view, "missing.html"), XGU_OK);
    ASSERT_EQ(xgu_view_load_html(view, "<script>console.log('second page');</script>", nullptr), XGU_OK);
    EXPECT_EQ(xgu_view_load_status(view), 1);
    EXPECT_EQ(xgu_view_get_state(view), XGU_STATE_INTERACTIVE) << "still the page before";
    gate.set_value();
    EXPECT_TRUE(waitUntil([&] { return xgu_view_load_status(view) != 1; }));
    EXPECT_EQ(xgu_view_load_status(view), 2) << "the failure before it does not count";
}

TEST_F(ThreadedRuntimeTest, WaitingMouseMovesBecomeOne) {
    const xgu_view_id view = load(R"html(<style>html,body{margin:0;height:100%}</style><script>
      let moves = 0;
      document.addEventListener('mousemove', function (e) { ++moves; });
      document.addEventListener('mousedown', function (e) { console.log('down after ' + moves + ' at ' + e.clientX); });
      document.addEventListener('mouseup', function (e) { console.log('up after ' + moves + ' at ' + e.clientX); });
    </script>)html");

    std::promise<void> gate = holdRuntimeThread();
    for (int i = 0; i < 50; ++i) {
        sendMouse(view, XGU_INPUT_MOUSE_MOVE, static_cast<float>(i));
    }
    sendMouse(view, XGU_INPUT_MOUSE_DOWN, 49.0f);
    sendMouse(view, XGU_INPUT_MOUSE_MOVE, 20.0f);
    sendMouse(view, XGU_INPUT_MOUSE_UP, 20.0f);
    gate.set_value();
    EXPECT_TRUE(waitUntil([] { return logged("up after 2 at 20"); }));
    EXPECT_TRUE(logged("down after 1 at 49")) << "moves stay on their side of the button";
}

TEST_F(ThreadedRuntimeTest, WaitingMessagesArePaintedOnce) {
    const xgu_view_id view = load(R"html(<div id="box" style="width:10px;height:10px;background:#000000"></div><script>
      const box = document.getElementById('box');
      Unity.on('colour', function (c) { box.style.backgroundColor = c; });
      Unity.on('last', function () { console.log('last one'); });
    </script>)html");
    // The frame of the load itself is behind us once the thread is held.
    ASSERT_TRUE(waitUntil([view] { return framesPublished(view) > 0; }));
    std::promise<void> gate = holdRuntimeThread();
    const uint64_t before = framesPublished(view);
    for (const char* colour : {"[\"#ff0000\"]", "[\"#00ff00\"]", "[\"#0000ff\"]", "[\"#ffffff\"]"}) {
        ASSERT_EQ(xgu_view_send_event(view, "colour", colour), XGU_OK);
    }
    ASSERT_EQ(xgu_view_send_event(view, "last", nullptr), XGU_OK);
    gate.set_value();
    ASSERT_TRUE(waitUntil([] { return logged("last one"); }));
    ASSERT_TRUE(waitUntil([&] { return framesPublished(view) > before; }));
    holdRuntimeThread().set_value(); // and everything after it
    EXPECT_EQ(framesPublished(view), before + 1);
}

// Every message and every move of the mouse changes what the page looks like.
const char* const kCounter = R"html(<div id="box" style="width:10px;height:10px"></div><script>
  const box = document.getElementById('box');
  let count = 0;
  Unity.on('step', function () { ++count; box.style.backgroundColor = 'rgb(' + count % 256 + ',0,0)'; });
  document.addEventListener('mousemove', function () { ++count; box.style.backgroundColor = 'rgb(' + count % 256 + ',9,0)'; });
</script>)html";

TEST_F(ThreadedRuntimeTest, MessagesWithPausesBetweenThemPaintOnceUntilTheNextTick) {
    const xgu_view_id view = load(kCounter);
    ASSERT_TRUE(waitUntil([view] { return framesPublished(view) > 0; }));
    double time = 0.0;
    xgu_tick(time += 1.0 / 60.0);
    finishBatch();
    const uint64_t before = framesPublished(view);
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i) {
        ASSERT_EQ(xgu_view_send_event(view, "step", nullptr), XGU_OK);
        finishBatch(); // it is delivered, and painted if it is going to be
        if (i == 0) {
            EXPECT_EQ(framesPublished(view), before + 1) << "the first is shown without waiting for the tick";
        }
    }
    const auto took = std::chrono::steady_clock::now() - start;
    if (took < 40ms) { // a busy machine may come past the time a frame waits for a tick
        EXPECT_EQ(framesPublished(view), before + 1);
    }
    xgu_tick(time += 1.0 / 60.0);
    finishBatch();
    EXPECT_LE(framesPublished(view), before + 2 + static_cast<uint64_t>(took / 50ms));
    // And the first after the tick is painted at once again.
    const uint64_t ticked = framesPublished(view);
    ASSERT_EQ(xgu_view_send_event(view, "step", nullptr), XGU_OK);
    finishBatch();
    EXPECT_EQ(framesPublished(view), ticked + 1);
}

TEST_F(ThreadedRuntimeTest, AFrameDoesNotWaitForATickThatNeverComes) {
    const xgu_view_id view = load(kCounter);
    ASSERT_TRUE(waitUntil([view] { return framesPublished(view) > 0; }));
    finishBatch();
    const uint64_t before = framesPublished(view);
    // Two that change the page, with a frame between them, and then nothing.
    ASSERT_EQ(xgu_view_send_event(view, "step", nullptr), XGU_OK);
    finishBatch();
    ASSERT_EQ(xgu_view_send_event(view, "step", nullptr), XGU_OK);
    EXPECT_TRUE(waitUntil([&] { return framesPublished(view) == before + 2; }, 2s));

    // Input waits the same way, and so does a view that is paused, which no tick paints.
    std::this_thread::sleep_for(60ms); // long enough for the next one not to wait
    sendMouse(view, XGU_INPUT_MOUSE_MOVE, 1.0f);
    finishBatch();
    sendMouse(view, XGU_INPUT_MOUSE_MOVE, 2.0f);
    ASSERT_EQ(xgu_view_set_paused(view, 1), XGU_OK);
    EXPECT_TRUE(waitUntil([&] { return framesPublished(view) == before + 4; }, 2s));
}

TEST_F(ThreadedRuntimeTest, ATickPaintsWhatAPausedViewWasSent) {
    const xgu_view_id view = load(kCounter);
    ASSERT_TRUE(waitUntil([view] { return framesPublished(view) > 0; }));
    ASSERT_EQ(xgu_view_set_paused(view, 1), XGU_OK);
    xgu_tick(1.0);
    finishBatch();
    const uint64_t before = framesPublished(view);
    for (int i = 0; i < 2; ++i) {
        ASSERT_EQ(xgu_view_send_event(view, "step", nullptr), XGU_OK);
        finishBatch();
    }
    xgu_tick(1.1);
    finishBatch();
    EXPECT_EQ(framesPublished(view), before + 2);
}

TEST_F(ThreadedRuntimeTest, MessagesOfABusyPageQueueOneDelivery) {
    const xgu_view_id view = load(R"html(<script>
      let seen = 0;
      Unity.on('step', function () { ++seen; });
      Unity.on('last', function () { console.log('seen ' + seen); });
    </script>)html");
    std::promise<void> gate = holdRuntimeThread();
    const size_t waiting = xgu::Runtime::instance().thread().waitingTasks();
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(xgu_view_send_event(view, "step", nullptr), XGU_OK);
    }
    ASSERT_EQ(xgu_view_send_event(view, "last", nullptr), XGU_OK);
    EXPECT_EQ(xgu::Runtime::instance().thread().waitingTasks(), waiting + 1);
    gate.set_value();
    EXPECT_TRUE(waitUntil([] { return logged("seen 1000"); }));
    // And the next one is delivered as well.
    ASSERT_EQ(xgu_view_send_event(view, "step", nullptr), XGU_OK);
    ASSERT_EQ(xgu_view_send_event(view, "last", nullptr), XGU_OK);
    EXPECT_TRUE(waitUntil([] { return logged("seen 1001"); }));
}

TEST_F(ThreadedRuntimeTest, ADeeplyNestedPageFitsOnTheStack) {
    std::string html = "<style>div{padding-left:0.01px}</style>";
    for (int i = 0; i < 700; ++i) {
        html += "<div>";
    }
    load(html + "deep");
}

TEST_F(ThreadedRuntimeTest, NestingWithoutEndDoesNotOverflowTheStack) {
    std::string html;
    for (int i = 0; i < 20000; ++i) {
        html += "<div>";
    }
    const xgu_view_id view = load(html + "deep<script>console.log('loaded', document.body.textContent);</script>");
    EXPECT_TRUE(waitUntil([] { return logged("loaded deep"); }));
    EXPECT_TRUE(logged("became siblings"));

    // A script is not stopped by the parser.
    ASSERT_EQ(xgu_view_execute_js(view, "let inner = document.body;"
                                        "for (let i = 0; i < 5000; ++i) {"
                                        "  inner = inner.appendChild(document.createElement('div')); }"
                                        "inner.textContent = 'deeper';"
                                        "requestAnimationFrame(() => console.log('height', inner.offsetHeight));"
                                        "const copy = document.body.cloneNode(true);"
                                        "console.log('copied', copy.innerHTML.length > 50000);", nullptr), XGU_OK);
    double time = 0.0;
    EXPECT_TRUE(waitUntil([&] { xgu_tick(time += 0.016); return logged("height 0"); }));
    EXPECT_TRUE(logged("copied true"));
    EXPECT_TRUE(logged("are not shown"));
}

TEST_F(ThreadedRuntimeTest, AScriptCannotNestWithoutEnd) {
    // 200,000 levels overflowed the 16 MB of the runtime thread, whichever of these
    // walked them first.
    const xgu_view_id view = load("<div id=a></div>");
    ASSERT_EQ(xgu_view_execute_js(view, "const top = document.createElement('div');"
                                        "let inner = top, error = null, depth = 1;"
                                        "try { for (; depth < 200000; ++depth) {"
                                        "  inner = inner.appendChild(document.createElement('div')); } }"
                                        "catch (e) { error = e; }"
                                        "console.log('stopped', depth, error && error.name);"
                                        "inner.remove(); inner = null;"
                                        "document.body.append('x');"
                                        "let walks = top.outerHTML.length + top.cloneNode(true).textContent.length"
                                        "  + top.querySelectorAll('div').length;"
                                        "top.normalize && top.normalize();"
                                        "try { document.body.appendChild(top); } catch (e) { console.log(e.name); }"
                                        "top.firstChild.firstChild.remove();"
                                        "document.body.appendChild(top);"
                                        "console.log('walked', walks);", nullptr), XGU_OK);
    double time = 0.0;
    EXPECT_TRUE(waitUntil([&] { xgu_tick(time += 0.016); return logged("walked"); }));
    EXPECT_TRUE(logged("stopped 10000 HierarchyRequestError"));
}

TEST_F(ThreadedRuntimeTest, TheLastResizeWins) {
    // The size may change while a frame for the old one is being made. The frame
    // after that has to pick it up although nothing in the document changed.
    const xgu_view_id view = load("<style>html{background:#ff0000}</style>");
    for (int round = 0; round < 100; ++round) {
        const uint32_t size = 32 + static_cast<uint32_t>(round % 7) * 16;
        ASSERT_EQ(xgu_view_resize(view, size, size, 1.0f), XGU_OK);
        xgu_tick(round / 60.0);
        std::this_thread::sleep_for(std::chrono::microseconds(50 * (round % 13)));
    }
    ASSERT_EQ(xgu_view_resize(view, 50, 50, 1.0f), XGU_OK);
    double time = 10.0;
    uint32_t width = 0;
    bool red = false;
    EXPECT_TRUE(waitUntil([&] {
        xgu_tick(time += 1.0 / 60.0);
        const void* pixels = nullptr;
        uint32_t size = 0;
        if (!xgu_view_acquire_pixels(view, &pixels, &size, &width, nullptr, nullptr)) {
            return false;
        }
        const auto* bytes = static_cast<const uint8_t*>(pixels);
        red = bytes[0] == 255 && bytes[size - 4] == 255;
        xgu_view_release_pixels(view);
        return width == 50 && red;
    })) << "last frame: " << width << " pixels wide";
}
