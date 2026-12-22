// The garbage collector against the DOM: what a page can still reach has to stay
// as it was, and what it cannot has to go.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>
#include <v8.h>

#include <mutex>
#include <string>
#include <vector>

namespace {

// Gives every page a gc() function. V8 reads its flags when the first view starts
// it, which is after this.
const bool g_gcExposed = [] {
    v8::V8::SetFlagsFromString("--expose-gc");
    return true;
}();

std::mutex g_logMutex;
std::vector<std::string> g_logs;

void captureLog(void*, int, const char* message) {
    std::lock_guard lock(g_logMutex);
    g_logs.emplace_back(message ? message : "");
}

class GcTest : public ::testing::Test {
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
        desc.name = "gc-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    void load(const std::string& html) {
        const std::string page = "<style>html,body{margin:0;width:100%;height:100%}</style>" + html;
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
    }

    void run(const std::string& script) {
        ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK);
    }

    static int count(const std::string& needle) {
        std::lock_guard lock(g_logMutex);
        int found = 0;
        for (const std::string& line : g_logs) {
            found += line.find(needle) != std::string::npos ? 1 : 0;
        }
        return found;
    }

    static bool logged(const std::string& needle) { return count(needle) > 0; }

    static std::string transcript() {
        std::lock_guard lock(g_logMutex);
        std::string all;
        for (const std::string& line : g_logs) {
            all += line + "\n";
        }
        return all;
    }

    // Separate scripts, because a weak reference that has been looked at keeps its
    // object until the script is over.
    void collect() {
        ASSERT_TRUE(g_gcExposed);
        for (int i = 0; i < 3; ++i) {
            run("gc({ type: 'minor' });");
            run("gc();");
        }
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
};

} // namespace

TEST_F(GcTest, AnElementInTheDocumentKeepsItsIdentityAndProperties) {
    load(R"html(<div id="outer"><div id="inner"></div></div>
      <script>
        const seen = new WeakSet();
        seen.add(document.getElementById('inner'));
        document.getElementById('inner').mark = { value: 42 };
        document.getElementById('inner').firstOfAll = true;
      </script>)html");
    collect();
    run("const inner = document.getElementById('inner');"
        "console.log('mark=' + (inner.mark && inner.mark.value) + ' same=' + seen.has(inner));");
    EXPECT_TRUE(logged("mark=42 same=true")) << transcript();
}

TEST_F(GcTest, ListenersOfTheDocumentStay) {
    load(R"html(<div id="a"></div>
      <script>
        document.getElementById('a').addEventListener('ping', function () { console.log('listener ran'); });
        document.getElementById('a').onclick = function () { console.log('handler ran'); };
        window.addEventListener('pong', { handleEvent() { console.log('object ran'); } });
      </script>)html");
    collect();
    run("document.getElementById('a').dispatchEvent(new Event('ping'));"
        "document.getElementById('a').click();"
        "window.dispatchEvent(new Event('pong'));");
    EXPECT_TRUE(logged("listener ran")) << transcript();
    EXPECT_TRUE(logged("handler ran"));
    EXPECT_TRUE(logged("object ran"));
}

TEST_F(GcTest, ADetachedElementGoesEvenWhenItsListenersReferToIt) {
    load(R"html(<div id="host"></div>
      <script>
        const gone = [];
        const kept = [];
        (function () {
          for (let i = 0; i < 20; ++i) {
            const element = document.createElement('div');
            const child = element.appendChild(document.createElement('span'));
            document.getElementById('host').appendChild(element);
            element.addEventListener('click', function () { child.title = element.title; });
            child.onclick = function () { return element; };
            element.style.width = i + 'px';
            element.classList.add('x');
            (i % 2 ? gone : kept).push(new WeakRef(element));
            if (i % 2) {
              element.remove();
            }
          }
        })();
      </script>)html");
    collect();
    run("console.log('gone=' + gone.filter(r => !r.deref()).length + ' kept=' + kept.filter(r => r.deref()).length);");
    EXPECT_TRUE(logged("gone=10 kept=10")) << transcript();
}

TEST_F(GcTest, ADetachedTreeStaysWholeWhileAnyPartOfItIsHeld) {
    load(R"html(<div id="root"><p><b id="leaf"></b></p></div>
      <script>
        const leaf = document.getElementById('leaf');
        document.getElementById('root').mark = 'still here';
        document.getElementById('root').remove();
      </script>)html");
    collect();
    run("console.log('root: ' + leaf.parentNode.parentNode.mark);");
    EXPECT_TRUE(logged("root: still here")) << transcript();
}

TEST_F(GcTest, WhatAnElementHandsOutKeepsTheElement) {
    load(R"html(<script>
        const style = document.createElement('div').style;
        const classes = document.createElement('div').classList;
        const data = document.createElement('div').dataset;
        const computed = getComputedStyle(document.createElement('div'));
      </script>)html");
    collect();
    run("style.width = '5px'; classes.add('a', 'b'); data.itemId = '7'; void computed.width;"
        "console.log(style.cssText + ' ' + classes.value + ' ' + data.itemId);");
    EXPECT_TRUE(logged("width: 5px; a b 7")) << transcript();
}

// Without gc(): the collector has to come by itself, which it does by the memory it
// knows of. A canvas is a few bytes to it and a megabyte to the engine.
TEST_F(GcTest, TheBitmapsOfDroppedCanvasesAreCollected) {
    load(R"html(<script>
        const canvases = [];
        const patterns = [];
        const alive = list => list.filter(r => r.deref()).length;
      </script>)html");
    for (int frame = 0; frame < 40; ++frame) {
        run(R"js((function () {
          for (let i = 0; i < 5; ++i) {
            const canvas = document.createElement('canvas');
            canvas.width = canvas.height = 512;
            const context = canvas.getContext('2d');
            context.fillRect(0, 0, 9, 9);
            canvases.push(new WeakRef(canvas));
          }
        })();)js");
        xgu_tick(1.0 + frame / 60.0);
    }
    run("console.log('canvases ' + (alive(canvases) < 150 ? 'go' : 'stay: ' + alive(canvases)));");
    EXPECT_TRUE(logged("canvases go")) << transcript();

    // One canvas, and a pattern of what it shows in each frame.
    run("const source = document.createElement('canvas'); source.width = source.height = 512;"
        "const drawn = source.getContext('2d');");
    for (int frame = 0; frame < 200; ++frame) {
        run("drawn.fillRect(patterns.length, 0, 1, 1);"
            "patterns.push(new WeakRef(drawn.createPattern(source, 'repeat')));");
        xgu_tick(2.0 + frame / 60.0);
    }
    run("console.log('patterns ' + (alive(patterns) < 150 ? 'go' : 'stay: ' + alive(patterns)));");
    EXPECT_TRUE(logged("patterns go")) << transcript();
}

TEST_F(GcTest, AnEventKeepsItsTarget) {
    load(R"html(<script>
        let last = null;
        (function () {
          const element = document.createElement('div');
          element.id = 'target';
          element.addEventListener('ping', function (e) { last = e; });
          element.dispatchEvent(new CustomEvent('ping', { detail: { n: 3 } }));
        })();
      </script>)html");
    collect();
    run("console.log('target=' + last.target.id + ' detail=' + last.detail.n);");
    EXPECT_TRUE(logged("target=target detail=3")) << transcript();
}

TEST_F(GcTest, AListenerMayCollectAndRemoveWhileTheEventIsUnderWay) {
    load(R"html(<div id="outer"><div id="inner"></div></div>
      <script>
        const inner = () => document.getElementById('inner');
        inner().addEventListener('ping', function (e) { e.note = 'kept'; e.currentTarget.remove(); gc(); }, { once: true });
        document.getElementById('outer').addEventListener('ping', function (e) {
          gc();
          console.log('outer: ' + e.note + ' from ' + e.target.id);
        });
      </script>)html");
    run("inner().dispatchEvent(new Event('ping', { bubbles: true }));");
    EXPECT_TRUE(logged("outer: kept from inner")) << transcript();
}

TEST_F(GcTest, WrappersComeAndGoUnderPressure) {
    load(R"html(<div id="host"></div>
      <script>
        const host = document.getElementById('host');
        function churn(rounds) {
          for (let round = 0; round < rounds; ++round) {
            host.innerHTML = '<p class="row"><span>a</span><b onclick="void 0">b</b></p>'.repeat(40);
            for (const row of host.children) {
              row.addEventListener('ping', () => row.classList.toggle('on'));
              row.style.left = round + 'px';
              row.dispatchEvent(new Event('ping'));
            }
            const moved = host.firstChild;
            host.appendChild(moved);
            moved.expando = round;
            if (round % 4 === 0) { gc({ type: 'minor' }); }
            if (round % 16 === 0) { gc(); }
            if (host.lastChild.expando !== round) { throw new Error('lost in round ' + round); }
          }
          return 'survived ' + rounds;
        }
      </script>)html");
    run("console.log(churn(200));");
    collect();
    run("console.log('again: ' + churn(20));");
    EXPECT_TRUE(logged("again: survived 20")) << transcript();
    EXPECT_FALSE(logged("Uncaught"));
}

TEST_F(GcTest, APageGoesWhileItsObjectsAreInUse) {
    const std::string page = R"html(<div id="a" onclick="void 0"><i></i></div>
      <script>
        const all = [];
        for (let i = 0; i < 200; ++i) {
          const element = document.createElement('div');
          element.addEventListener('click', () => element);
          all.push(element, element.style, element.classList, new Event('x'));
          if (i % 2) { document.body.appendChild(element); }
        }
        document.getElementById('a').dispatchEvent(new Event('click'));
        console.log('page ran');
      </script>)html";
    for (int i = 0; i < 5; ++i) {
        load(page);
        if (i % 2 == 0) {
            collect();
        }
    }
    EXPECT_EQ(count("page ran"), 5) << transcript();
}

TEST_F(GcTest, AResizeObserverThatWatchesSomethingOutlivesItsLastReference) {
    load(R"html(<div id="box" style="width: 10px; height: 10px"></div>
      <script>
        const box = document.getElementById('box');
        let calls = 0;
        new ResizeObserver(() => ++calls).observe(box);
      </script>)html");
    xgu_tick(0.0);
    collect();
    run("box.style.width = '20px';");
    xgu_tick(0.1);
    run("console.log('calls=' + calls);");
    EXPECT_TRUE(logged("calls=2")) << transcript();
}

TEST_F(GcTest, AResizeObserverThatWatchesNothingGoes) {
    load(R"html(<div id="box"></div>
      <script>
        const box = document.getElementById('box');
        const refs = [];
        { const idle = new ResizeObserver(() => idle); refs.push(new WeakRef(idle)); }
        { const done = new ResizeObserver(() => {}); done.observe(box); done.disconnect(); refs.push(new WeakRef(done)); }
        { const left = new ResizeObserver(() => {}); left.observe(box); left.unobserve(box); refs.push(new WeakRef(left)); }
        { const kept = new ResizeObserver(() => {}); kept.observe(box); refs.push(new WeakRef(kept)); }
      </script>)html");
    collect();
    run("console.log('alive=' + refs.map((ref) => ref.deref() !== undefined).join());");
    EXPECT_TRUE(logged("alive=false,false,false,true")) << transcript();
}

TEST_F(GcTest, AnObservedElementKeepsItsWrapperOutsideTheDocument) {
    load(R"html(<div id="box" style="width: 10px; height: 10px"></div>
      <script>
        let seen = '';
        new ResizeObserver((entries) => {
          seen = entries.map((e) => e.target.mark + ':' + e.contentRect.width).join();
        }).observe(document.getElementById('box'));
        document.getElementById('box').mark = 'kept';
      </script>)html");
    xgu_tick(0.0);
    run("console.log('first=' + seen); document.getElementById('box').remove();");
    collect();
    xgu_tick(0.1);
    run("console.log('then=' + seen);");
    EXPECT_TRUE(logged("first=kept:10")) << transcript();
    EXPECT_TRUE(logged("then=kept:0")) << transcript();
}
