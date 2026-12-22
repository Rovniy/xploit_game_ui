// Stage 3 end-to-end: loading a document through the C ABI, running its scripts
// and driving the DOM from JavaScript.

#include "core/Runtime.h"
#include "js/v8/V8Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include "TestDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::mutex g_logMutex;
std::vector<std::pair<int, std::string>> g_logs;

void captureLog(void*, int level, const char* message) {
    std::lock_guard lock(g_logMutex);
    g_logs.emplace_back(level, message ? message : "");
}

class DocumentLoadTest : public ::testing::Test {
protected:
    void SetUp() override {
        {
            std::lock_guard lock(g_logMutex);
            g_logs.clear();
        }
        root_ = xgu::test::testDirectory("xgu_doc_test");
        std::filesystem::create_directories(root_ / "UI" / "Menu");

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
        xgu::test::removeTestDirectory(root_);
    }

    void write(const std::string& relative, const std::string& contents) {
        const std::filesystem::path path = root_ / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary);
        file << contents;
    }

    xgu_view_id createView() {
        const std::string rootPath = root_.string();
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 16;
        desc.height = 16;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.ui_root = rootPath.c_str();
        desc.name = "doc-test";
        return xgu_view_create(&desc);
    }

    static int countLogged(const std::string& needle) {
        std::lock_guard lock(g_logMutex);
        int count = 0;
        for (const auto& [level, text] : g_logs) {
            if (text.find(needle) != std::string::npos) {
                ++count;
            }
        }
        return count;
    }

    static bool logContains(const std::string& needle) { return countLogged(needle) > 0; }

    static bool errorContains(const std::string& needle) {
        std::lock_guard lock(g_logMutex);
        for (const auto& [level, text] : g_logs) {
            if (level == XGU_LOG_ERROR && text.find(needle) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    std::filesystem::path root_;
};

// Stands for the lack of memory, which any line of the log may meet.
void failingLog(void* text, int, const char* message) {
    if (std::string_view(message).find(static_cast<const char*>(text)) != std::string_view::npos) {
        throw std::bad_alloc();
    }
}

} // namespace

TEST_F(DocumentLoadTest, ALoadThatEndsWithAnExceptionHasFailed) {
    const xgu_view_id view = createView();
    char missing[] = "cannot read";
    xgu_set_log_callback(&failingLog, missing);
    ASSERT_EQ(xgu_view_load(view, "missing.html"), XGU_OK);
    EXPECT_EQ(xgu_view_load_status(view), 3) << "or a host that waits for the page waits for ever";
    char ready[] = "DOM ready"; // this one is thrown after the new page has taken the place of the old one
    xgu_set_log_callback(&failingLog, ready);
    ASSERT_EQ(xgu_view_load_html(view, "<p>One</p>", nullptr), XGU_OK);
    EXPECT_EQ(xgu_view_load_status(view), 3);
    xgu_set_log_callback(&captureLog, nullptr);
    ASSERT_EQ(xgu_view_load_html(view, "<p>Two</p>", nullptr), XGU_OK);
    EXPECT_EQ(xgu_view_load_status(view), 2);
}

TEST_F(DocumentLoadTest, AViewThatClosesWithAnExceptionIsGone) {
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load_html(view, "<script>window.a = 1</script>", nullptr), XGU_OK);
    char disposed[] = "isolate disposed";
    xgu_set_log_callback(&failingLog, disposed);
    xgu_view_destroy(view);
    xgu_set_log_callback(&captureLog, nullptr);
    EXPECT_EQ(xgu_has_pending_garbage(), 0) << "or the host issues an event for it in every frame";
}

TEST_F(DocumentLoadTest, LoadsHtmlAndRunsInlineScripts) {
    write("UI/Menu/index.html", R"(<!DOCTYPE html>
<html><head><title>Menu</title></head>
<body><div id="greeting">Hello</div>
<script>
  console.log('title=' + document.title);
  console.log('url=' + document.URL);
  console.log('greeting=' + document.getElementById('greeting').textContent);
  console.log('body tag=' + document.body.tagName);
</script>
</body></html>)");

    const xgu_view_id view = createView();
    ASSERT_NE(view, XGU_INVALID_VIEW);
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);

    // Loading paints a frame, which promotes JsReady to Interactive.
    EXPECT_EQ(xgu_view_get_state(view), XGU_STATE_INTERACTIVE);
    EXPECT_TRUE(logContains("title=Menu"));
    EXPECT_TRUE(logContains("url=file:///UI/Menu/index.html"));
    EXPECT_TRUE(logContains("greeting=Hello"));
    EXPECT_TRUE(logContains("body tag=BODY"));
}

TEST_F(DocumentLoadTest, RunsExternalScriptsInDocumentOrder) {
    write("UI/Menu/index.html",
          "<div id=\"x\">1</div><script src=\"./first.js\"></script><script>console.log('inline second');</script>"
          "<script src=\"sub/third.js\"></script>");
    write("UI/Menu/first.js", "console.log('external first');");
    write("UI/Menu/sub/third.js", "console.log('external third');");

    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);

    std::lock_guard lock(g_logMutex);
    int first = -1, second = -1, third = -1;
    for (int i = 0; i < static_cast<int>(g_logs.size()); ++i) {
        const std::string& text = g_logs[static_cast<size_t>(i)].second;
        if (text.find("external first") != std::string::npos) first = i;
        if (text.find("inline second") != std::string::npos) second = i;
        if (text.find("external third") != std::string::npos) third = i;
    }
    ASSERT_GE(first, 0);
    ASSERT_GE(second, 0);
    ASSERT_GE(third, 0);
    EXPECT_LT(first, second);
    EXPECT_LT(second, third);
}

TEST_F(DocumentLoadTest, ScriptsCannotEscapeTheUiRoot) {
    // One level above the UI root: must be refused however the path is spelled.
    {
        std::ofstream file(root_.parent_path() / "xgu_outside.js", std::ios::binary);
        file << "console.log('should not run');";
    }
    write("UI/Menu/index.html", "<script src=\"../../../xgu_outside.js\"></script>"
                                "<script src=\"/xgu_outside.js\"></script>");

    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_FALSE(logContains("should not run"));
    EXPECT_TRUE(errorContains("was rejected"));
}

TEST_F(DocumentLoadTest, ScriptsMayWalkUpInsideTheUiRoot) {
    // "../" that stays within the root is legitimate.
    write("shared.js", "console.log('shared ran');");
    write("UI/Menu/index.html", "<script src=\"../../shared.js\"></script>");

    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_TRUE(logContains("shared ran"));
}

TEST_F(DocumentLoadTest, MissingDocumentIsReported) {
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/missing.html"), XGU_OK); // queued successfully
    EXPECT_TRUE(errorContains("cannot read"));
    EXPECT_NE(xgu_view_get_state(view), XGU_STATE_JS_READY);
}

TEST_F(DocumentLoadTest, LoadStatusTellsWhatBecameOfTheLastRequest) {
    write("UI/Menu/index.html", "<script>var page = 'first'; function ask() { console.log('still ' + page); }</script>");
    const xgu_view_id view = createView();
    EXPECT_EQ(xgu_view_load_status(view), 0);
    ASSERT_EQ(xgu_view_reload(view), XGU_OK);
    EXPECT_EQ(xgu_view_load_status(view), 3) << "there is nothing to reload";

    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_EQ(xgu_view_load_status(view), 2);

    ASSERT_EQ(xgu_view_load(view, "UI/Menu/missing.html"), XGU_OK);
    EXPECT_EQ(xgu_view_load_status(view), 3);
    EXPECT_EQ(xgu_view_get_state(view), XGU_STATE_INTERACTIVE) << "the page before is still there";
    ASSERT_EQ(xgu_view_execute_js(view, "ask();", nullptr), XGU_OK);
    EXPECT_TRUE(logContains("still first"));

    ASSERT_EQ(xgu_view_load(view, "../outside.html"), XGU_OK);
    EXPECT_EQ(xgu_view_load_status(view), 3) << "rejected";
    ASSERT_EQ(xgu_view_load_html(view, "<p>hi</p>", nullptr), XGU_OK);
    EXPECT_EQ(xgu_view_load_status(view), 2);
}

TEST_F(DocumentLoadTest, FiresDomContentLoadedAfterTheScriptsAndLoadAfterTheLayout) {
    write("UI/Menu/index.html", R"(<style>#box { width: 10px; height: 5px }</style>
<script>
  document.addEventListener('DOMContentLoaded', function () { console.log('1 content ' + typeof late); });
  document.addEventListener('load', function () {
    console.log('2 load ' + document.getElementById('box').getBoundingClientRect().width);
  });
</script>
<div id="box"></div>
<script>var late = 1; console.log('0 scripts');</script>)");
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);

    std::vector<std::string> seen;
    {
        std::lock_guard lock(g_logMutex);
        for (const auto& [level, text] : g_logs) {
            for (const char* line : {"0 scripts", "1 content number", "2 load 10"}) {
                if (text.find(line) != std::string::npos) {
                    seen.emplace_back(line);
                }
            }
        }
    }
    EXPECT_EQ(seen, (std::vector<std::string>{"0 scripts", "1 content number", "2 load 10"}));
}

TEST_F(DocumentLoadTest, AScriptThatThrowsDoesNotStopTheNext) {
    write("UI/Menu/index.html", "<script>throw new Error('first');</script><script>console.log('second ran');</script>");
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_TRUE(errorContains("Uncaught Error: first"));
    EXPECT_TRUE(logContains("second ran"));
    EXPECT_EQ(xgu_view_get_state(view), XGU_STATE_INTERACTIVE);
}

TEST_F(DocumentLoadTest, FilesMayStartWithAByteOrderMark) {
    const std::string bom = "\xEF\xBB\xBF";
    write("UI/Menu/index.html", bom + "<link rel=\"stylesheet\" href=\"menu.css\"><div id=\"box\"></div>"
                                      "<script src=\"menu.js\"></script>");
    write("UI/Menu/menu.css", bom + "#box { width: 12px }");
    write("UI/Menu/menu.js", bom + "console.log('text=' + document.body.textContent.length + ' width=' + "
                                   "document.getElementById('box').getBoundingClientRect().width);");
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_TRUE(logContains("text=0 width=12")) << "the mark is neither text nor part of the first selector";
}

TEST_F(DocumentLoadTest, ReferencesMayHaveEscapesAndAQuery) {
    write("UI/Menu/index.html", "<script src=\"my%20script.js?v=3\"></script>");
    write("UI/Menu/my script.js", "console.log('escaped ran');");
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_TRUE(logContains("escaped ran"));
}

TEST_F(DocumentLoadTest, ADocumentPathMayContainUrlCharacters) {
    write("UI/C#/50%/index.html", "<script>console.log('odd path');</script>");
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/C#/50%/index.html"), XGU_OK);
    EXPECT_TRUE(logContains("odd path"));
}

TEST_F(DocumentLoadTest, ReloadAfterLoadHtmlRunsThatHtmlAgain) {
    write("UI/Menu/index.html", "<script>console.log('from the file');</script>");
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    ASSERT_EQ(xgu_view_load_html(view, "<script>console.log('from memory ' + document.URL);</script>", "UI/a.html"),
              XGU_OK);
    ASSERT_EQ(xgu_view_reload(view), XGU_OK);
    EXPECT_EQ(countLogged("from the file"), 1);
    EXPECT_EQ(countLogged("from memory file:///UI/a.html"), 2);
}

TEST_F(DocumentLoadTest, APageWithoutAJavaScriptRuntimeIsStillDrawn) {
    xgu::View::setJavaScriptRuntimeFactory([](xgu::View&) { return std::unique_ptr<xgu::IJavaScriptRuntime>(); });
    const xgu_view_id view = createView();
    EXPECT_EQ(xgu_view_js_available(view), 1) << "nothing has failed yet";
    ASSERT_EQ(xgu_view_load_html(view, "<style>html { background: #ff0000 }</style><script>1</script>", nullptr), XGU_OK);
    xgu::View::setJavaScriptRuntimeFactory(&xgu::js::V8Runtime::create);

    EXPECT_EQ(xgu_view_js_available(view), 0);
    EXPECT_EQ(xgu_view_get_state(view), XGU_STATE_DOM_READY);
    const void* pixels = nullptr;
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &pixels, nullptr, nullptr, nullptr, nullptr));
    EXPECT_EQ(static_cast<const uint8_t*>(pixels)[0], 255);
    xgu_view_release_pixels(view);

    ASSERT_EQ(xgu_view_reload(view), XGU_OK);
    EXPECT_EQ(xgu_view_js_available(view), 1) << "the next document tries again";
    EXPECT_EQ(xgu_view_get_state(view), XGU_STATE_INTERACTIVE);
}

namespace {

// Scripts that throw as a page does that is out of memory, for as long as asked to.
class ThrowingRuntime final : public xgu::IJavaScriptRuntime {
public:
    static inline bool inTick = false;
    static inline bool inFrame = false;

    bool initialize() override { return true; }
    bool ready() const override { return true; }
    void evaluate(std::string_view, std::string_view) override {}
    void tick(double) override { throwIf(inTick); }
    bool deliverResizeObservations() override {
        throwIf(inFrame);
        return false;
    }
    void deliverBridgeMessage(const xgu::BridgeMessage&) override {}
    void terminate() override {}
    void dispose() override {}

private:
    static void throwIf(bool asked) {
        if (asked) {
            throw std::bad_alloc();
        }
    }
};

uint64_t framesOf(xgu_view_id view) {
    xgu_frame_stats stats{};
    stats.struct_size = sizeof(stats);
    EXPECT_TRUE(xgu_view_get_stats(view, &stats));
    return stats.frames_published;
}

} // namespace

TEST_F(DocumentLoadTest, APageThatThrowsCostsNoOtherPageItsFrame) {
    xgu::View::setJavaScriptRuntimeFactory([](xgu::View&) { return std::make_unique<ThrowingRuntime>(); });
    const xgu_view_id broken = createView();
    ASSERT_EQ(xgu_view_load_html(broken, "<style>html { background: #ff0000 }</style>", nullptr), XGU_OK);
    xgu::View::setJavaScriptRuntimeFactory(&xgu::js::V8Runtime::create);
    const xgu_view_id other = createView();
    ASSERT_EQ(xgu_view_load_html(other,
                                 "<body><script>(function step(t) { document.body.style.background ="
                                 "`rgb(${Math.round(t) % 256}, 0, 0)`; requestAnimationFrame(step); })(0)</script>",
                                 nullptr),
              XGU_OK);
    double time = 1.0;
    xgu_tick(time);

    for (bool* where : {&ThrowingRuntime::inTick, &ThrowingRuntime::inFrame}) {
        const uint64_t before = framesOf(other);
        const uint64_t shown = framesOf(broken);
        *where = true;
        ASSERT_EQ(xgu_view_repaint(broken), XGU_OK);
        for (int i = 0; i < 3; ++i) {
            xgu_tick(time += 0.02);
        }
        *where = false;
        EXPECT_EQ(framesOf(other), before + 3);
        EXPECT_TRUE(logContains("bad allocation"));
        xgu_tick(time += 0.02);
        EXPECT_EQ(framesOf(broken), shown + 1) << "the frame that was asked for comes when it can";
    }
}

TEST_F(DocumentLoadTest, DomMutationFromJavaScript) {
    write("UI/Menu/index.html", R"(<div id="root"><span class="item">a</span></div>
<script>
  const root = document.getElementById('root');
  const item = document.createElement('span');
  item.className = 'item second';
  item.textContent = 'b';
  root.appendChild(item);
  console.log('children=' + root.children.length);
  console.log('items=' + document.querySelectorAll('.item').length);
  console.log('html=' + root.innerHTML);
  console.log('text=' + root.textContent);
  item.remove();
  console.log('after remove=' + root.children.length);
</script>)");

    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_TRUE(logContains("children=2"));
    EXPECT_TRUE(logContains("items=2"));
    EXPECT_TRUE(logContains("html=<span class=\"item\">a</span><span class=\"item second\">b</span>"));
    EXPECT_TRUE(logContains("text=ab"));
    EXPECT_TRUE(logContains("after remove=1"));
}

TEST_F(DocumentLoadTest, QueryApisAndClassList) {
    write("UI/Menu/index.html", R"(<ul id="list"><li class="a">1</li><li class="a b">2</li></ul>
<script>
  const list = document.getElementById('list');
  console.log('q1=' + list.querySelector('li.b').textContent);
  console.log('q2=' + document.querySelectorAll('li').length);
  console.log('byClass=' + document.getElementsByClassName('a').length);
  console.log('byTag=' + document.getElementsByTagName('li').length);
  const first = list.querySelector('li');
  console.log('has-a=' + first.classList.contains('a'));
  first.classList.add('c');
  console.log('after-add=' + first.className);
  console.log('len=' + first.classList.length);
  console.log('toggled=' + first.classList.toggle('a'));
  console.log('final=' + first.className);
  console.log('matches=' + first.matches('li.c'));
</script>)");

    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_TRUE(logContains("q1=2"));
    EXPECT_TRUE(logContains("q2=2"));
    EXPECT_TRUE(logContains("byClass=2"));
    EXPECT_TRUE(logContains("byTag=2"));
    EXPECT_TRUE(logContains("has-a=true"));
    EXPECT_TRUE(logContains("after-add=a c"));
    EXPECT_TRUE(logContains("len=2"));
    EXPECT_TRUE(logContains("toggled=false"));
    EXPECT_TRUE(logContains("final=c"));
    EXPECT_TRUE(logContains("matches=true"));
}

TEST_F(DocumentLoadTest, WrapperIdentityIsStable) {
    write("UI/Menu/index.html", R"(<div id="a"></div>
<script>
  const first = document.getElementById('a');
  const second = document.getElementById('a');
  console.log('same=' + (first === second));
  first.expando = 42;
  console.log('expando=' + document.getElementById('a').expando);
  console.log('parent-is-body=' + (first.parentNode === document.body));
</script>)");

    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_TRUE(logContains("same=true"));
    EXPECT_TRUE(logContains("expando=42"));
    EXPECT_TRUE(logContains("parent-is-body=true"));
}

TEST_F(DocumentLoadTest, InvalidSelectorThrows) {
    write("UI/Menu/index.html", R"(<script>
  try { document.querySelector('::bogus'); } catch (e) { console.log('caught=' + e.message); }
</script>)");

    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_TRUE(logContains("caught="));
    EXPECT_TRUE(logContains("not a valid selector"));
}

TEST_F(DocumentLoadTest, LoadHtmlFromMemory) {
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load_html(view, "<p id=\"p\">inline</p><script>console.log('mem=' + "
                                       "document.getElementById('p').textContent);</script>",
                                 "UI/Menu/virtual.html"),
              XGU_OK);
    EXPECT_TRUE(logContains("mem=inline"));
    // Loading paints a frame, which promotes JsReady to Interactive.
    EXPECT_EQ(xgu_view_get_state(view), XGU_STATE_INTERACTIVE);
}

TEST_F(DocumentLoadTest, ReloadStartsFromACleanIsolate) {
    write("UI/Menu/index.html", "<script>globalThis.counter = (globalThis.counter || 0) + 1; "
                                "console.log('counter=' + globalThis.counter);</script>");
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    ASSERT_EQ(xgu_view_reload(view), XGU_OK);

    std::lock_guard lock(g_logMutex);
    int seen = 0;
    for (const auto& [level, text] : g_logs) {
        if (text.find("counter=1") != std::string::npos) {
            ++seen;
        }
        EXPECT_EQ(text.find("counter=2"), std::string::npos) << "globals must not survive a reload";
    }
    EXPECT_EQ(seen, 2);
}

TEST_F(DocumentLoadTest, InvalidArgumentsAreRejected) {
    const xgu_view_id view = createView();
    EXPECT_EQ(xgu_view_load(view, nullptr), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_load(view, ""), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_load(0x9999000000000001ull, "UI/Menu/index.html"), XGU_ERR_INVALID_VIEW);
    EXPECT_EQ(xgu_view_load_html(view, nullptr, nullptr), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_reload(0x9999000000000001ull), XGU_ERR_INVALID_VIEW);
}

TEST_F(DocumentLoadTest, AThemeSwitchWritesTheHrefOfALink) {
    write("UI/Menu/day.css", "#x{width:10px}");
    write("UI/Menu/night.css", "#x{width:20px}");
    write("UI/Menu/index.html", "<link id='theme' rel='stylesheet' href='day.css'><div id='x'></div>");
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    const auto width = [&] {
        EXPECT_EQ(xgu_view_execute_js(view, "console.log('width', document.getElementById('x').offsetWidth);", nullptr),
                  XGU_OK);
    };
    width();
    EXPECT_TRUE(logContains("width 10"));
    ASSERT_EQ(xgu_view_execute_js(view, "const link = document.getElementById('theme'); link.href = 'night.css';"
                                        "console.log(link.rel, link instanceof HTMLLinkElement,"
                                        " link.getAttribute('href'));", nullptr), XGU_OK);
    width();
    EXPECT_TRUE(logContains("stylesheet true night.css"));
    EXPECT_TRUE(logContains("width 20"));
}

TEST_F(DocumentLoadTest, AScriptThatAScriptInsertsRuns) {
    write("UI/Menu/chunk.js", "console.log('chunk ran'); window.chunk = 1;");
    write("UI/Menu/late.js", "console.log('late ran');");
    write("UI/Menu/index.html", R"(<body><script>
        const load = (src, done) => {
          const script = document.createElement('script');
          script.src = src;
          script.onload = () => console.log(src, 'loaded', done());
          script.onerror = () => console.log(src, 'failed');
          document.head.appendChild(script);
        };
        load('chunk.js', () => window.chunk);
        load('missing.js', () => 0);
        window.addEventListener('load', () => console.log('page loaded', window.chunk));
        document.body.insertAdjacentHTML('beforeend', '<script>console.log("from markup")<' + '/script>');
      </script></body>)");
    const xgu_view_id view = createView();
    ASSERT_EQ(xgu_view_load(view, "UI/Menu/index.html"), XGU_OK);
    EXPECT_EQ(countLogged("chunk ran"), 1);
    EXPECT_TRUE(logContains("chunk.js loaded 1"));
    EXPECT_TRUE(logContains("missing.js failed"));
    EXPECT_TRUE(logContains("page loaded 1")) << "load waits for it";
    EXPECT_FALSE(logContains("from markup"));

    ASSERT_EQ(xgu_view_execute_js(view, "load('late.js', () => 2);"
                                        "const inline = document.createElement('script');"
                                        "inline.text = \"console.log('inline ran')\";"
                                        "document.body.appendChild(inline);", nullptr), XGU_OK);
    xgu_tick(0.1);
    EXPECT_TRUE(logContains("late.js loaded 2"));
    EXPECT_TRUE(logContains("inline ran"));
    // Moving it does not run it again, nor does a copy.
    ASSERT_EQ(xgu_view_execute_js(view, "document.head.appendChild(inline);"
                                        "document.body.appendChild(inline.cloneNode(true));", nullptr), XGU_OK);
    xgu_tick(0.2);
    EXPECT_EQ(countLogged("inline ran"), 1);
}
