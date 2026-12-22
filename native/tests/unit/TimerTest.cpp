// setTimeout, setInterval, requestAnimationFrame and performance.now.
//
// Time is driven by xgu_tick, so the tests advance the clock themselves and
// nothing depends on wall-clock timing.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <mutex>
#include <string>
#include <vector>

namespace {

std::mutex g_logMutex;
std::vector<std::string> g_logs;

void captureLog(void*, int, const char* message) {
    std::lock_guard lock(g_logMutex);
    g_logs.emplace_back(message ? message : "");
}

class TimerTest : public ::testing::Test {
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
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    xgu_view_id load(const std::string& html) {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 64;
        desc.height = 64;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "timer-test";
        const xgu_view_id view = xgu_view_create(&desc);
        EXPECT_NE(view, XGU_INVALID_VIEW);
        EXPECT_EQ(xgu_view_load_html(view, html.c_str(), nullptr), XGU_OK);
        // No tick here: the tests drive the clock. The first tick only sets the
        // time the page's own clock counts from.
        return view;
    }

    static int countLogged(const std::string& needle) {
        std::lock_guard lock(g_logMutex);
        int count = 0;
        for (const std::string& line : g_logs) {
            if (line.find(needle) != std::string::npos) {
                ++count;
            }
        }
        return count;
    }

    static bool logged(const std::string& needle) { return countLogged(needle) > 0; }

    static std::string transcript() {
        std::lock_guard lock(g_logMutex);
        std::string all;
        for (const std::string& line : g_logs) {
            all += line;
            all += "\n";
        }
        return all;
    }
};

} // namespace

TEST_F(TimerTest, SetTimeoutFiresOnceAfterItsDelay) {
    const xgu_view_id view = load("<script>setTimeout(function () { console.log('fired'); }, 100);</script>");
    (void)view;

    xgu_tick(0.05);
    EXPECT_FALSE(logged("fired")) << "too early";

    xgu_tick(0.15);
    EXPECT_EQ(countLogged("fired"), 1) << transcript();

    xgu_tick(1.0);
    EXPECT_EQ(countLogged("fired"), 1) << "a timeout does not repeat";
}

TEST_F(TimerTest, SetTimeoutPassesItsExtraArguments) {
    load("<script>setTimeout(function (a, b) { console.log('got ' + a + ' ' + b); }, 0, 'x', 7);</script>");
    xgu_tick(0.01);
    EXPECT_TRUE(logged("got x 7")) << transcript();
}

TEST_F(TimerTest, SetIntervalRepeats) {
    load("<script>globalThis.n = 0; setInterval(function () { console.log('tick' + (++globalThis.n)); }, 100);</script>");

    xgu_tick(0.05);
    xgu_tick(0.15);
    xgu_tick(0.25);
    xgu_tick(0.35);
    EXPECT_EQ(countLogged("tick1"), 1);
    EXPECT_EQ(countLogged("tick2"), 1);
    EXPECT_EQ(countLogged("tick3"), 1) << transcript();
}

TEST_F(TimerTest, ClearTimeoutStopsAPendingTimer) {
    load(R"html(<script>
      const id = setTimeout(function () { console.log('should not run'); }, 100);
      clearTimeout(id);
    </script>)html");

    xgu_tick(1.0);
    EXPECT_FALSE(logged("should not run"));
}

TEST_F(TimerTest, ClearIntervalStopsARepeatingTimerFromInsideItself) {
    load(R"html(<script>
      let count = 0;
      const id = setInterval(function () {
        console.log('run' + (++count));
        if (count === 2) {
          clearInterval(id);
        }
      }, 50);
    </script>)html");

    for (double t = 0.06; t < 0.6; t += 0.06) {
        xgu_tick(t);
    }
    EXPECT_EQ(countLogged("run1"), 1);
    EXPECT_EQ(countLogged("run2"), 1);
    EXPECT_FALSE(logged("run3")) << transcript();
}

TEST_F(TimerTest, ATimeoutScheduledFromATimeoutWaitsForTheNextTick) {
    load(R"html(<script>
      setTimeout(function () {
        console.log('outer');
        setTimeout(function () { console.log('inner'); }, 0);
      }, 0);
    </script>)html");

    xgu_tick(0.01);
    EXPECT_TRUE(logged("outer"));
    EXPECT_FALSE(logged("inner")) << "the nested timer belongs to the next frame";

    xgu_tick(0.02);
    EXPECT_TRUE(logged("inner")) << transcript();
}

TEST_F(TimerTest, RequestAnimationFrameRunsOncePerTick) {
    load(R"html(<script>
      let frames = 0;
      function step() {
        console.log('frame' + (++frames));
        requestAnimationFrame(step);
      }
      requestAnimationFrame(step);
    </script>)html");

    xgu_tick(0.016);
    xgu_tick(0.032);
    xgu_tick(0.048);
    EXPECT_EQ(countLogged("frame1"), 1);
    EXPECT_EQ(countLogged("frame2"), 1);
    EXPECT_EQ(countLogged("frame3"), 1) << transcript();
}

TEST_F(TimerTest, CancelAnimationFrameStopsTheCallback) {
    load(R"html(<script>
      const id = requestAnimationFrame(function () { console.log('should not run'); });
      cancelAnimationFrame(id);
    </script>)html");

    xgu_tick(0.016);
    EXPECT_FALSE(logged("should not run"));
}

TEST_F(TimerTest, AnAnimationFrameCanCancelAnotherOneOfTheSameTick) {
    load(R"html(<script>
      let second;
      requestAnimationFrame(function () { cancelAnimationFrame(second); });
      second = requestAnimationFrame(function () { console.log('should not run'); });
    </script>)html");

    xgu_tick(0.016);
    EXPECT_FALSE(logged("should not run"));
}

TEST_F(TimerTest, ADelayCountsFromTheLoadWhateverTheHostClockSays) {
    // Unity's clock runs since the game started, not since the page was loaded.
    load("<script>setTimeout(function () { console.log('fired'); }, 100);</script>");

    xgu_tick(1000.0);
    EXPECT_FALSE(logged("fired")) << "the page has only just been loaded";
    xgu_tick(1000.05);
    EXPECT_FALSE(logged("fired"));
    xgu_tick(1000.1);
    EXPECT_TRUE(logged("fired")) << transcript();
}

TEST_F(TimerTest, APauseStopsTheClock) {
    const xgu_view_id view = load(R"html(<script>
      setTimeout(function () { console.log('fired at ' + Math.round(performance.now())); }, 100);
    </script>)html");

    xgu_tick(0.0);
    xgu_tick(0.05);
    ASSERT_EQ(xgu_view_set_paused(view, true), XGU_OK);
    xgu_tick(1.0);
    xgu_tick(60.0);
    ASSERT_EQ(xgu_view_set_paused(view, false), XGU_OK);
    xgu_tick(60.1);
    EXPECT_FALSE(logged("fired")) << "the minute it was paused does not count";
    xgu_tick(60.15);
    EXPECT_TRUE(logged("fired at 100")) << transcript();
}

TEST_F(TimerTest, AnAnimationStartsWithThePageAndNotWithTheHostClock) {
    const xgu_view_id view = load(R"html(
      <style>html,body{margin:0}
             @keyframes fade { from { background-color: #ff0000 } to { background-color: #0000ff } }
             #box{width:64px;height:64px;animation:fade 1s linear forwards}</style>
      <div id="box"></div>)html");

    xgu_tick(1000.0);
    xgu_tick(1000.25);
    const void* pixels = nullptr;
    uint32_t size = 0, w = 0, h = 0;
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &pixels, &size, &w, &h, nullptr));
    const auto* bytes = static_cast<const uint8_t*>(pixels);
    EXPECT_NEAR(bytes[0], 191, 6) << "a quarter of the way from red to blue";
    EXPECT_NEAR(bytes[2], 64, 6);
    xgu_view_release_pixels(view);
}

TEST_F(TimerTest, AnimationFrameCallbacksGetTheTimestamp) {
    // The first tick starts the clock, so the timestamp is measured from it.
    load(R"html(<script>
      requestAnimationFrame(function () {
        requestAnimationFrame(function (t) { console.log('t=' + Math.round(t)); });
      });
    </script>)html");

    xgu_tick(0.0);
    xgu_tick(0.25);
    EXPECT_TRUE(logged("t=250")) << transcript();
}

TEST_F(TimerTest, PerformanceNowAdvancesWithTheClock) {
    const xgu_view_id view =
        load("<script>globalThis.report = function () { console.log('now=' + Math.round(performance.now())); };</script>");

    xgu_tick(0.0);
    xgu_tick(0.5);
    ASSERT_EQ(xgu_view_execute_js(view, "report();", nullptr), XGU_OK);
    EXPECT_TRUE(logged("now=500")) << transcript();
}

// The clock of the page is that of its frames; Date.now() is there to measure with.
TEST_F(TimerTest, PerformanceNowStandsStillWithinAScript) {
    load(R"html(<script>
      requestAnimationFrame(time => {
        const start = Date.now(), first = performance.now();
        while (Date.now() - start < 20) {}
        console.log('moved ' + (performance.now() - first) + ' off ' + (time - first)
                    + ' event ' + (new Event('x').timeStamp - first));
      });
    </script>)html");
    xgu_tick(0.0);
    xgu_tick(0.5);
    EXPECT_TRUE(logged("moved 0 off 0 event 0")) << transcript();
}

TEST_F(TimerTest, ATimerThatThrowsDoesNotStopTheOthers) {
    load(R"html(<script>
      setTimeout(function () { throw new Error('boom'); }, 0);
      setTimeout(function () { console.log('still ran'); }, 0);
    </script>)html");

    xgu_tick(0.01);
    EXPECT_TRUE(logged("Uncaught Error: boom")) << transcript();
    EXPECT_TRUE(logged("still ran"));
}

TEST_F(TimerTest, TimersFromAPreviousDocumentDoNotSurviveAReload) {
    const xgu_view_id view = load("<script>setInterval(function () { console.log('old'); }, 50);</script>");

    xgu_tick(0.0);
    xgu_tick(0.06);
    ASSERT_TRUE(logged("old"));

    ASSERT_EQ(xgu_view_load_html(view, "<script>console.log('new document');</script>", nullptr), XGU_OK);
    {
        std::lock_guard lock(g_logMutex);
        g_logs.clear();
    }
    xgu_tick(0.2);
    xgu_tick(0.3);
    EXPECT_FALSE(logged("old")) << "the old isolate and its timers are gone";
}

TEST_F(TimerTest, ATimerThatChangesTheDomRepaints) {
    const xgu_view_id view = load(R"html(
      <style>html,body{margin:0;width:100%;height:100%}
             #box{position:absolute;left:0;top:0;width:64px;height:64px;background:#ff0000}</style>
      <div id="box"></div>
      <script>
        setTimeout(function () { document.getElementById('box').style.backgroundColor = '#0000ff'; }, 50);
      </script>)html");

    const void* pixels = nullptr;
    uint32_t size = 0, w = 0, h = 0;
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &pixels, &size, &w, &h, nullptr));
    const auto* bytes = static_cast<const uint8_t*>(pixels);
    const size_t centre = (static_cast<size_t>(h - 1 - 32) * w + 32) * 4;
    EXPECT_EQ(bytes[centre], 255) << "red to start with";
    xgu_view_release_pixels(view);

    xgu_tick(0.0);
    xgu_tick(0.1);
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &pixels, &size, &w, &h, nullptr)) << "the timer should repaint";
    bytes = static_cast<const uint8_t*>(pixels);
    EXPECT_EQ(bytes[centre + 2], 255) << "blue after the timer ran";
    xgu_view_release_pixels(view);
}

TEST_F(TimerTest, TimersRunInTheOrderOfTheirTime) {
    load("<script>const order = [];"
         "setTimeout(() => order.push('late'), 30); setTimeout(() => order.push('early'), 10);"
         "setTimeout(() => order.push('early too'), 10);"
         "setTimeout(() => console.log(order.join()), 40);</script>");
    xgu_tick(0.0);
    xgu_tick(0.1); // all of them at once
    EXPECT_TRUE(logged("early,early too,late")) << transcript();
}

TEST_F(TimerTest, AnIntervalKeepsItsRate) {
    load("<script>setInterval(() => console.log('tock'), 50);</script>");
    for (int frame = 0; frame <= 60; ++frame) {
        xgu_tick(frame / 60.0);
    }
    // Counted from when it ran, and not from when it was due, it would be 15.
    EXPECT_GE(countLogged("tock"), 19) << "20 times a second, whatever the frame rate";
    EXPECT_LE(countLogged("tock"), 20);
}

TEST_F(TimerTest, EventsAndPerformanceNowShareOneClock) {
    // The host's clock is far ahead of the page's.
    xgu_tick(5000.0);
    const xgu_view_id view = load(R"html(<div id="b" style="width:100px;height:100px"></div><script>
        const report = e => console.log(e.type, 'at', Math.round(e.timeStamp), 'now', Math.round(performance.now()));
        document.getElementById('b').addEventListener('mousedown', report);
        document.getElementById('b').addEventListener('made', report);
        window.addEventListener('resize', report);
    </script>)html");
    xgu_tick(5001.0);
    xgu_tick(5001.5);
    xgu_input_event event{};
    event.struct_size = sizeof(event);
    event.type = XGU_INPUT_MOUSE_DOWN;
    event.x = event.y = 10.0f;
    event.time = 5001.5;
    ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    ASSERT_EQ(xgu_view_execute_js(view, "document.getElementById('b').dispatchEvent(new Event('made'));", nullptr),
              XGU_OK);
    ASSERT_EQ(xgu_view_resize(view, 120, 120, 1.0f), XGU_OK);
    xgu_tick(5002.0);
    EXPECT_TRUE(logged("mousedown at 500 now 500")) << transcript();
    EXPECT_TRUE(logged("made at 500 now 500")) << transcript();
    EXPECT_TRUE(logged("resize at 1000 now 1000")) << transcript();
}

TEST_F(TimerTest, ARejectedDelayDoesNotLeaveATimerRunning) {
    load(R"html(<script>
      for (const schedule of [setTimeout, setInterval]) {
        try {
          schedule(() => console.log('unexpected callback'), Symbol('bad delay'));
        } catch (error) {
          console.log('rejected delay');
        }
      }
    </script>)html");

    xgu_tick(0.0);
    xgu_tick(0.02);
    xgu_tick(0.04);
    EXPECT_EQ(countLogged("rejected delay"), 2) << transcript();
    EXPECT_FALSE(logged("unexpected callback")) << transcript();
}

TEST_F(TimerTest, IntervalSkipsMissedBeatsWithoutDriftingAfterASlowFrame) {
    load(R"html(<script>
      setInterval(() => console.log('beat ' + Math.round(performance.now())), 100);
    </script>)html");

    xgu_tick(0.0);
    xgu_tick(0.350); // Three deadlines passed. Fire once, then wait for 400 ms.
    xgu_tick(0.351);
    xgu_tick(0.399);
    EXPECT_EQ(countLogged("beat "), 1) << transcript();
    EXPECT_TRUE(logged("beat 350"));
    xgu_tick(0.400);
    EXPECT_TRUE(logged("beat 400")) << transcript();
    xgu_tick(0.700); // Land exactly on a later deadline.
    xgu_tick(0.700);
    EXPECT_EQ(countLogged("beat 700"), 1) << transcript();
    xgu_tick(0.800);
    EXPECT_TRUE(logged("beat 800")) << transcript();
}

TEST_F(TimerTest, TimerAndAnimationFrameCancellationStaySeparate) {
    load(R"html(<script>
      const timeout = setTimeout(() => console.log('timeout survived'), 0);
      const frame = requestAnimationFrame(() => console.log('frame survived'));
      clearTimeout(frame);
      cancelAnimationFrame(timeout);
      clearInterval(setTimeout(() => console.log('cancelled timeout'), 0));
      clearTimeout(setInterval(() => console.log('cancelled interval'), 10));
    </script>)html");

    xgu_tick(0.0);
    xgu_tick(0.02);
    EXPECT_TRUE(logged("timeout survived")) << transcript();
    EXPECT_TRUE(logged("frame survived")) << transcript();
    EXPECT_FALSE(logged("cancelled")) << transcript();
}

TEST_F(TimerTest, DueCallbacksCanGrowTheQueueAndCancelAnotherDueTimer) {
    load(R"html(<script>
      const order = [];
      let nested = 0;
      const skip = setTimeout(() => order.push('cancelled'), 20);
      setTimeout(() => {
        order.push('first');
        for (let i = 0; i < 256; ++i) setTimeout(() => ++nested, 0);
        clearTimeout(skip);
      }, 10);
      setTimeout((name, value) => order.push(name + value), 20, 'second', 2);
      setTimeout(() => console.log('batch ' + order.join(',') + ' nested ' + nested), 20);
      setTimeout(() => console.log('total ' + nested), 40);
    </script>)html");

    xgu_tick(0.0);
    xgu_tick(0.030);
    EXPECT_TRUE(logged("batch first,second2 nested 0")) << transcript();
    xgu_tick(0.040);
    EXPECT_TRUE(logged("total 256")) << transcript();
}

TEST_F(TimerTest, AStringOfCodeIsNotRunAndSaysSo) {
    load(R"html(<body><script>
      let ran = 0;
      const ids = [setTimeout("ran++", 0), setTimeout("ran++; tick(2)", 0), setInterval("ran++", 0)];
      setTimeout(() => console.log('ids ' + ids + ' ran ' + ran), 20);
      setTimeout(undefined, 0);
    </script></body>)html");
    xgu_tick(0.0);
    xgu_tick(0.030);
    EXPECT_TRUE(logged("ids 0,0,0 ran 0")) << transcript();
    EXPECT_EQ(countLogged("setTimeout(\"ran++\")"), 1) << transcript();
    EXPECT_EQ(countLogged("setInterval(\"ran++\")"), 1) << transcript();
    EXPECT_EQ(countLogged("takes a function"), 2) << "once for each of the two\n" << transcript();
}

TEST_F(TimerTest, AnInsertedScriptStartsTimersOnTheCurrentFrameClock) {
    load(R"html(<body><script>
      requestAnimationFrame(() => {
        const script = document.createElement('script');
        script.text = `
          console.log('shown at ' + Math.round(performance.now()));
          setTimeout(() => console.log('deferred'), 0);
          setTimeout(() => console.log('hidden at ' + Math.round(performance.now())), 50);
        `;
        document.head.appendChild(script);
      });
    </script></body>)html");

    xgu_tick(0.0);
    xgu_tick(0.200);
    EXPECT_TRUE(logged("shown at 200")) << transcript();
    EXPECT_FALSE(logged("deferred")) << transcript();
    EXPECT_FALSE(logged("hidden at")) << transcript();
    xgu_tick(0.210);
    EXPECT_TRUE(logged("deferred")) << transcript();
    EXPECT_FALSE(logged("hidden at")) << transcript();
    xgu_tick(0.250);
    EXPECT_TRUE(logged("hidden at 250")) << transcript();
}
