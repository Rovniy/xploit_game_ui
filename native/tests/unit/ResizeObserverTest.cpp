// ResizeObserver: what it reports, when, and how its callbacks fit into the frame.
//
// The clock is driven by xgu_tick, and every tick makes one frame.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <cstdint>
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

struct Pixel {
    uint8_t r = 0, g = 0, b = 0, a = 0;
};

class ResizeObserverTest : public ::testing::Test {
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
        desc.width = 200;
        desc.height = 200;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "resize-observer-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    void load(const std::string& html) {
        const std::string page =
            "<style>html,body{margin:0;width:100%;height:100%;background:transparent}</style>" + html;
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
        capture();
    }

    void run(const std::string& script) { ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK); }

    void mouseMove(float x, float y) {
        xgu_input_event event{};
        event.struct_size = sizeof(event);
        event.type = XGU_INPUT_MOUSE_MOVE;
        event.button = XGU_BUTTON_NONE;
        event.x = x;
        event.y = y;
        ASSERT_EQ(xgu_view_send_input(view_, &event), XGU_OK);
    }

    // One frame, and the pixels it painted, if it painted any.
    void tick() {
        clock_ += 1.0 / 60.0;
        xgu_tick(clock_);
        capture();
    }

    // The value of an expression, as text.
    std::string eval(const std::string& expression) {
        run("console.log('=> ' + (" + expression + "));");
        std::lock_guard lock(g_logMutex);
        for (auto line = g_logs.rbegin(); line != g_logs.rend(); ++line) {
            if (const size_t at = line->find("=> "); at != std::string::npos) {
                return line->substr(at + 3);
            }
        }
        return "(nothing was logged)";
    }

    static int count(const std::string& needle) {
        std::lock_guard lock(g_logMutex);
        int found = 0;
        for (const std::string& line : g_logs) {
            found += line.find(needle) != std::string::npos ? 1 : 0;
        }
        return found;
    }

    static std::string transcript() {
        std::lock_guard lock(g_logMutex);
        std::string all;
        for (const std::string& line : g_logs) {
            all += line + "\n";
        }
        return all;
    }

    uint64_t framesPublished() {
        xgu_frame_stats stats{};
        stats.struct_size = sizeof(stats);
        EXPECT_TRUE(xgu_view_get_stats(view_, &stats));
        return stats.frames_published;
    }

    Pixel at(uint32_t x, uint32_t y) const {
        if (pixels_.empty() || x >= width_ || y >= height_) {
            return Pixel{};
        }
        const size_t offset = (static_cast<size_t>(height_ - 1 - y) * width_ + x) * 4;
        return Pixel{pixels_[offset], pixels_[offset + 1], pixels_[offset + 2], pixels_[offset + 3]};
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;

private:
    void capture() {
        const void* data = nullptr;
        uint32_t size = 0;
        if (!xgu_view_acquire_pixels(view_, &data, &size, &width_, &height_, nullptr)) {
            return; // nothing new this frame; the previous capture still stands
        }
        const auto* bytes = static_cast<const uint8_t*>(data);
        pixels_.assign(bytes, bytes + size);
        xgu_view_release_pixels(view_);
    }

    double clock_ = 0.0;
    std::vector<uint8_t> pixels_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
};

} // namespace

TEST_F(ResizeObserverTest, ReportsTheBoxesOfTheElement) {
    load(R"html(
      <style>#box { position: absolute; left: 10px; top: 20px; width: 50px; height: 30px; padding: 5px 6px;
                    border: 2px solid red; }</style>
      <div id="box"></div>
      <script>
        const box = document.getElementById('box');
        const seen = [];
        new ResizeObserver((entries) => {
          for (const e of entries) {
            const r = e.contentRect;
            seen.push([e.target.id, r.x, r.y, r.width, r.height, r.top, r.right, r.bottom, r.left,
                       e.contentBoxSize[0].inlineSize, e.contentBoxSize[0].blockSize,
                       e.borderBoxSize[0].inlineSize, e.borderBoxSize[0].blockSize,
                       e.devicePixelContentBoxSize[0].inlineSize,
                       e.devicePixelContentBoxSize[0].blockSize].join());
          }
        }).observe(box);
      </script>)html");
    tick();
    EXPECT_EQ(eval("seen.join(' | ')"), "box,6,5,50,30,5,56,35,6,50,30,66,44,50,30") << transcript();
}

TEST_F(ResizeObserverTest, TellsAboutChangesOfSizeOnly) {
    load(R"html(
      <div id="box" style="position: absolute; left: 0; top: 0; width: 50px; height: 20px"></div>
      <script>
        const box = document.getElementById('box');
        const widths = [];
        new ResizeObserver((entries) => widths.push(entries[0].contentRect.width)).observe(box);
      </script>)html");
    tick();
    EXPECT_EQ(eval("widths.join()"), "50") << "the first report comes by itself";
    tick();
    run("box.style.left = '40px'; box.style.transform = 'scale(2)';");
    tick();
    EXPECT_EQ(eval("widths.join()"), "50") << "moving and transforming is not resizing";
    run("box.style.width = '70px';");
    tick();
    tick();
    EXPECT_EQ(eval("widths.join()"), "50,70");
}

TEST_F(ResizeObserverTest, EachBoxIsComparedOnItsOwn) {
    load(R"html(
      <div id="box" style="position: absolute; left: 0; top: 0; width: 50px; height: 20px"></div>
      <script>
        const box = document.getElementById('box');
        const reports = { content: 0, border: 0, pixels: [] };
        new ResizeObserver(() => reports.content++).observe(box);
        new ResizeObserver(() => reports.border++).observe(box, { box: 'border-box' });
        new ResizeObserver((entries) => {
          const size = entries[0].devicePixelContentBoxSize[0];
          reports.pixels.push(size.inlineSize + 'x' + size.blockSize);
        }).observe(box, { box: 'device-pixel-content-box' });
      </script>)html");
    tick();
    EXPECT_EQ(eval("[reports.content, reports.border, reports.pixels].join(' ')"), "1 1 50x20");
    run("box.style.padding = '3px';");
    tick();
    EXPECT_EQ(eval("[reports.content, reports.border, reports.pixels].join(' ')"), "1 2 50x20")
        << "padding changes the border box only";
    ASSERT_EQ(xgu_view_resize(view_, 400, 400, 2.0f), XGU_OK);
    tick();
    EXPECT_EQ(eval("[reports.content, reports.border, reports.pixels].join(' ')"), "1 2 50x20,100x40")
        << "the same size in CSS pixels covers more device pixels";
}

// What a dialog does: it is put into the page, measured, and placed by its height.
TEST_F(ResizeObserverTest, ACallbackPlacesWhatItMeasuredBeforeTheFrameIsPainted) {
    load(R"html(
      <style>#dialog { position: absolute; left: 0; top: 0; width: 200px; height: 40px; background: #ff0000 }</style>
      <script>
        function open() {
          const dialog = document.createElement('div');
          dialog.id = 'dialog';
          document.body.appendChild(dialog);
          new ResizeObserver(([entry]) => {
            const tall = entry.borderBoxSize[0].blockSize;
            // As a framework does it: the style changes in a microtask.
            Promise.resolve().then(() => { dialog.style.top = (innerHeight - tall) / 2 + 'px'; });
          }).observe(dialog);
        }
      </script>)html");
    tick();
    tick();
    const uint64_t before = framesPublished();
    run("open();");
    tick();
    EXPECT_EQ(framesPublished(), before + 1) << "one frame, laid out again before it was painted";
    EXPECT_EQ(at(100, 10).a, 0) << "never painted at the top";
    EXPECT_GT(at(100, 100).r, 240) << "painted where the callback put it";
    EXPECT_EQ(eval("document.getElementById('dialog').offsetTop"), "80");
    tick();
    EXPECT_EQ(framesPublished(), before + 1) << "and nothing more to do after that";
}

TEST_F(ResizeObserverTest, WhatHasNoBoxIsZeroByZero) {
    load(R"html(
      <div id="hidden" style="display: none; width: 30px; height: 10px"></div><span id="text">text</span>
      <script>
        const hidden = document.getElementById('hidden');
        const log = [];
        const observer = new ResizeObserver((entries) => {
          for (const e of entries) log.push(e.target.id + ':' + e.contentRect.width + 'x' + e.contentRect.height);
        });
        observer.observe(hidden);
        observer.observe(document.getElementById('text'));
      </script>)html");
    tick();
    EXPECT_EQ(eval("log.join()"), "hidden:0x0,text:0x0") << "observing reports once, whatever the size";
    run("hidden.style.display = 'block';");
    tick();
    EXPECT_EQ(eval("log.join()"), "hidden:0x0,text:0x0,hidden:30x10");
    run("hidden.remove();");
    tick();
    EXPECT_EQ(eval("log.join()"), "hidden:0x0,text:0x0,hidden:30x10,hidden:0x0");
    run("document.body.appendChild(hidden);");
    tick();
    EXPECT_EQ(eval("log.join()"), "hidden:0x0,text:0x0,hidden:30x10,hidden:0x0,hidden:30x10");
}

TEST_F(ResizeObserverTest, ThePointerFollowsWhatACallbackMoved) {
    load(R"html(
      <style>
        #panel { position: absolute; left: 0; top: 100px; width: 100px; height: 40px; background: #ff0000 }
        #panel:hover { background: #0000ff; width: 120px }
      </style>
      <div id="panel"></div>
      <script>
        const panel = document.getElementById('panel');
        const widths = [];
        function watch() {
          new ResizeObserver(([entry]) => {
            widths.push(entry.borderBoxSize[0].inlineSize);
            panel.style.top = '0px';
          }).observe(panel);
        }
      </script>)html");
    mouseMove(10.0f, 10.0f);
    tick();
    EXPECT_EQ(at(10, 10).a, 0) << "nothing under the pointer yet";
    run("watch();");
    tick();
    EXPECT_EQ(eval("widths.join()"), "100");
    EXPECT_GT(at(10, 10).b, 240) << "hovered in the frame the callback moved it in";
    tick();
    EXPECT_EQ(eval("widths.join()"), "100,120") << "what the hover changed comes in the next frame";
}

TEST_F(ResizeObserverTest, DeeperElementsAreReportedInTheSameFrame) {
    load(R"html(
      <div id="outer" style="width: 100px; height: 10px"><div id="inner" style="width: 25px; height: 5px"></div></div>
      <script>
        const outer = document.getElementById('outer'), inner = document.getElementById('inner');
        const order = [];
        new ResizeObserver((entries) => {
          for (const e of entries) {
            order.push('outer:' + e.contentRect.width);
            inner.style.width = e.contentRect.width / 4 + 'px';
          }
        }).observe(outer);
        new ResizeObserver((entries) => {
          for (const e of entries) order.push('inner:' + e.contentRect.width);
        }).observe(inner);
      </script>)html");
    tick();
    EXPECT_EQ(eval("order.join()"), "outer:100,inner:25");
    run("order.length = 0; outer.style.width = '200px';");
    tick();
    EXPECT_EQ(eval("order.join()"), "outer:200,inner:50");
    EXPECT_EQ(count("ResizeObserver loop"), 0) << transcript();
}

TEST_F(ResizeObserverTest, ALoopWaitsForTheNextFrameAndIsLoggedOnce) {
    load(R"html(
      <div id="box" style="width: 10px; height: 10px"></div>
      <script>
        const box = document.getElementById('box');
        let calls = 0;
        new ResizeObserver((entries) => {
          ++calls;
          box.style.width = entries[0].contentRect.width + 1 + 'px';
        }).observe(box);
      </script>)html");
    tick();
    const int first = std::stoi(eval("calls"));
    EXPECT_GE(first, 1);
    tick();
    tick();
    tick();
    EXPECT_EQ(std::stoi(eval("calls")), first + 3) << "one report a frame, and every frame comes";
    EXPECT_EQ(eval("box.offsetWidth"), std::to_string(10 + first + 3));
    EXPECT_EQ(count("ResizeObserver loop completed with undelivered notifications"), 1) << transcript();
}

TEST_F(ResizeObserverTest, ObservingIsEnoughForAReport) {
    load(R"html(
      <div id="box" style="width: 10px; height: 10px"></div>
      <script>
        const box = document.getElementById('box');
        let calls = 0;
        const observer = new ResizeObserver(() => ++calls);
      </script>)html");
    tick();
    tick();
    const uint64_t before = framesPublished();
    run("observer.observe(box);");
    tick();
    EXPECT_EQ(eval("calls"), "1") << "though nothing in the document has changed";
    EXPECT_EQ(framesPublished(), before) << "and there was nothing new to paint";
}

TEST_F(ResizeObserverTest, UnobserveAndDisconnectStopTheReports) {
    load(R"html(
      <div id="a" style="width: 10px; height: 10px"></div><div id="b" style="width: 10px; height: 10px"></div>
      <script>
        const a = document.getElementById('a'), b = document.getElementById('b');
        let reported = [];
        const observer = new ResizeObserver((entries) => {
          for (const e of entries) reported.push(e.target.id);
        });
        observer.observe(a);
        observer.observe(b);
      </script>)html");
    tick();
    EXPECT_EQ(eval("reported.join()"), "a,b");
    run("reported = []; observer.observe(a);");
    tick();
    EXPECT_EQ(eval("reported.join()"), "") << "observing the same box again changes nothing";
    run("observer.observe(a, { box: 'border-box' });");
    tick();
    EXPECT_EQ(eval("reported.join()"), "a") << "another box starts over";
    run("reported = []; observer.unobserve(a); a.style.width = '20px'; b.style.width = '20px';");
    tick();
    EXPECT_EQ(eval("reported.join()"), "b");
    run("reported = []; observer.disconnect(); b.style.width = '30px';");
    tick();
    EXPECT_EQ(eval("reported.join()"), "");
    run("observer.unobserve(a); observer.disconnect(); observer.observe(b);");
    tick();
    EXPECT_EQ(eval("reported.join()"), "b") << "and it can start again";
}

TEST_F(ResizeObserverTest, TheInterfacesAreThoseOfABrowser) {
    load(R"html(
      <div id="box" style="width: 10px; height: 10px"></div>
      <script>
        const box = document.getElementById('box');
        const fails = (f) => { try { f(); return 'no error'; } catch (e) { return e.name + ': ' + e.message; } };
        let seen = '';
        const observer = new ResizeObserver(function (entries, self) {
          const e = entries[0];
          seen = [this === observer, self === observer, Array.isArray(entries), entries.length,
                  e instanceof ResizeObserverEntry, e.target === box, Object.isFrozen(e.borderBoxSize),
                  Object.isFrozen(e.borderBoxSize[0]), Object.isFrozen(e.contentRect)].join();
          console.log(e);
        });
        observer.observe(box);
        class Watcher extends ResizeObserver {}
        const watcher = new Watcher(() => {});
      </script>)html");
    EXPECT_EQ(eval("typeof ResizeObserver + ' ' + typeof ResizeObserverEntry"), "function function");
    EXPECT_EQ(eval("Object.prototype.toString.call(observer)"), "[object ResizeObserver]");
    EXPECT_EQ(eval("'borderBoxSize' in ResizeObserverEntry.prototype"), "true");
    EXPECT_EQ(eval("watcher instanceof ResizeObserver && fails(() => watcher.observe(box))"), "no error");
    EXPECT_EQ(eval("fails(() => new ResizeObserver())").rfind("TypeError", 0), 0u);
    EXPECT_EQ(eval("fails(() => ResizeObserver(() => {}))").rfind("TypeError", 0), 0u);
    EXPECT_EQ(eval("fails(() => observer.observe(document))").rfind("TypeError", 0), 0u);
    EXPECT_EQ(eval("fails(() => observer.observe({}))").rfind("TypeError", 0), 0u);
    EXPECT_EQ(eval("fails(() => observer.unobserve(null))").rfind("TypeError", 0), 0u);
    EXPECT_EQ(eval("fails(() => observer.observe(box, { box: 'padding-box' }))").rfind("TypeError", 0), 0u);
    EXPECT_EQ(eval("fails(() => ResizeObserver.prototype.observe.call({}, box))").rfind("TypeError", 0), 0u);
    EXPECT_EQ(eval("fails(() => new ResizeObserverEntry())"), "TypeError: Illegal constructor");
    tick();
    EXPECT_EQ(eval("seen"), "true,true,true,1,true,true,true,true,true");
    EXPECT_EQ(count("ResizeObserverEntry <div#box>"), 1) << transcript();
}

TEST_F(ResizeObserverTest, ACallbackThatThrowsLeavesTheOthersToRun) {
    load(R"html(
      <div id="box" style="width: 10px; height: 10px"></div>
      <script>
        const box = document.getElementById('box');
        let second = 0;
        new ResizeObserver(() => { throw new Error('the first one fails'); }).observe(box);
        new ResizeObserver(() => ++second).observe(box);
      </script>)html");
    tick();
    EXPECT_EQ(eval("second"), "1");
    EXPECT_EQ(count("Uncaught Error: the first one fails"), 1) << transcript();
}

TEST_F(ResizeObserverTest, AReloadedPageStartsWithoutObservers) {
    load(R"html(
      <div id="box" style="width: 10px; height: 10px"></div>
      <script>
        new ResizeObserver(() => console.log('old page reports')).observe(document.getElementById('box'));
      </script>)html");
    tick();
    load(R"html(<div id="box" style="width: 20px; height: 10px"></div>)html");
    tick();
    tick();
    EXPECT_EQ(count("old page reports"), 1) << transcript();
}
