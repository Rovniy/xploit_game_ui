// Media queries: what they match, how they are read, and what @media,
// the media attribute and matchMedia() do with them as the view changes.

#include "core/Runtime.h"
#include "css/MediaQuery.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <mutex>
#include <string>
#include <vector>

using xgu::css::MediaEnvironment;
using xgu::css::MediaQueryList;

namespace {

bool matches(std::string_view query, MediaEnvironment environment = {800.0f, 600.0f, 1.0f},
             std::vector<std::string>* problems = nullptr) {
    return MediaQueryList::parse(query, problems)->matches(environment);
}

bool anyContains(const std::vector<std::string>& problems, std::string_view needle) {
    for (const std::string& problem : problems) {
        if (problem.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(MediaQuery, SizesAndRanges) {
    EXPECT_TRUE(matches("(min-width: 600px)"));
    EXPECT_FALSE(matches("(min-width: 600px)", {500.0f, 600.0f, 1.0f}));
    EXPECT_TRUE(matches("(max-height: 600px)"));
    EXPECT_FALSE(matches("(height: 601px)"));
    EXPECT_TRUE(matches("(width >= 800px)"));
    EXPECT_FALSE(matches("(width > 800px)"));
    EXPECT_TRUE(matches("(400px <= width < 801px)"));
    EXPECT_FALSE(matches("(400px < width < 800px)"));
    EXPECT_TRUE(matches("(1000px > width > 799px)"));
    EXPECT_TRUE(matches("(800px = width)"));
    EXPECT_TRUE(matches("(min-width: 50em)")) << "an em is 16px whatever the page says";
    EXPECT_FALSE(matches("(min-width: 51em)"));
    EXPECT_TRUE(matches("(width)"));
    EXPECT_FALSE(matches("(width)", {0.0f, 600.0f, 1.0f}));
}

TEST(MediaQuery, RatioOrientationAndResolution) {
    const MediaEnvironment wide{1600.0f, 900.0f, 2.0f};
    EXPECT_TRUE(matches("(aspect-ratio: 16/9)", wide));
    EXPECT_TRUE(matches("(aspect-ratio: 16 / 9)", wide));
    EXPECT_TRUE(matches("(min-aspect-ratio: 1)", wide));
    EXPECT_FALSE(matches("(max-aspect-ratio: 4/3)", wide));
    EXPECT_TRUE(matches("(orientation: landscape)", wide));
    EXPECT_TRUE(matches("(orientation: portrait)", {600.0f, 800.0f, 1.0f}));
    EXPECT_TRUE(matches("(orientation: portrait)", {600.0f, 600.0f, 1.0f})) << "a square is portrait";
    EXPECT_TRUE(matches("(resolution: 2dppx)", wide));
    EXPECT_TRUE(matches("(min-resolution: 192dpi)", wide));
    EXPECT_TRUE(matches("(resolution >= 1.5x)", wide));
    EXPECT_FALSE(matches("(min-resolution: 2dppx)"));
}

TEST(MediaQuery, TypesAndLogic) {
    EXPECT_TRUE(matches("screen"));
    EXPECT_TRUE(matches("all"));
    EXPECT_TRUE(matches("only screen and (min-width: 100px)"));
    EXPECT_FALSE(matches("print"));
    EXPECT_TRUE(matches("not print"));
    EXPECT_FALSE(matches("not screen and (min-width: 100px)")) << "not takes the whole query";
    EXPECT_TRUE(matches("not all and (monochrome)"));
    EXPECT_TRUE(matches("print, (min-width: 100px)")) << "one query of the list is enough";
    EXPECT_TRUE(matches("(min-width: 900px) or (orientation: landscape)"));
    EXPECT_FALSE(matches("(min-width: 900px) and (orientation: landscape)"));
    EXPECT_TRUE(matches("not ((min-width: 900px) and (hover))"));
    EXPECT_TRUE(matches("(hover: hover) and (pointer: fine) and (color)"));
    EXPECT_TRUE(matches("(prefers-reduced-motion: no-preference)"));
    EXPECT_FALSE(matches("(prefers-reduced-motion)"));
    EXPECT_FALSE(matches("(prefers-color-scheme: dark)"));
    EXPECT_TRUE(matches("SCREEN AND (MIN-WIDTH: 600PX)")) << "case does not matter";
    EXPECT_TRUE(matches("")) << "an empty list matches everything";
}

TEST(MediaQuery, WhatCannotBeReadMatchesNothingAndSaysWhy) {
    std::vector<std::string> problems;
    EXPECT_FALSE(matches("(min-width: 50%)", {}, &problems));
    EXPECT_TRUE(anyContains(problems, "(min-width: 50%)"));
    problems.clear();
    EXPECT_FALSE(matches("(display-mode: fullscreen)", {}, &problems));
    EXPECT_FALSE(matches("not (display-mode: fullscreen)", {}, &problems)) << "not of unknown is unknown";
    EXPECT_TRUE(anyContains(problems, "display-mode"));
    problems.clear();
    EXPECT_FALSE(matches("screen and (min-width: 1px) or (max-width: 1px)", {}, &problems));
    EXPECT_TRUE(anyContains(problems, "cannot be parsed"));
    EXPECT_FALSE(matches("(min-width: 1px) and (max-width: 9999px) or (color)"));
    EXPECT_FALSE(matches("(min-orientation: portrait)"));
    EXPECT_FALSE(matches("(400px < width > 100px)"));
    EXPECT_FALSE(matches("((min-width: 1px)"));
    EXPECT_TRUE(matches("(foo: 1), (min-width: 1px)")) << "the rest of the list still counts";
}

TEST(MediaQuery, ANestedListNeedsBoth) {
    const auto outer = MediaQueryList::parse("(min-width: 400px)");
    const auto inner = MediaQueryList::parse("  (max-width:   600px) ");
    const auto both = MediaQueryList::both(outer, inner);
    EXPECT_TRUE(both->matches({500.0f, 100.0f, 1.0f}));
    EXPECT_FALSE(both->matches({300.0f, 100.0f, 1.0f}));
    EXPECT_FALSE(both->matches({700.0f, 100.0f, 1.0f}));
    EXPECT_EQ(both->text(), "(max-width: 600px)");
}

namespace {

std::mutex g_logMutex;
std::vector<std::string> g_logs;

void captureLog(void*, int, const char* message) {
    std::lock_guard lock(g_logMutex);
    g_logs.emplace_back(message ? message : "");
}

class MediaQueryViewTest : public ::testing::Test {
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
        desc.width = 800;
        desc.height = 600;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "media-query-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    void load(const std::string& html) {
        ASSERT_EQ(xgu_view_load_html(view_, html.c_str(), nullptr), XGU_OK);
        tick();
    }

    void run(const std::string& script) { ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK); }

    void tick() {
        clock_ += 1.0 / 60.0;
        xgu_tick(clock_);
    }

    void resize(uint32_t width, uint32_t height, float ratio = 1.0f) {
        ASSERT_EQ(xgu_view_resize(view_, width, height, ratio), XGU_OK);
        tick();
    }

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

    std::string colour(const std::string& id) {
        return eval("getComputedStyle(document.getElementById('" + id + "')).backgroundColor");
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    double clock_ = 0.0;
};

} // namespace

TEST_F(MediaQueryViewTest, RulesFollowTheViewAsItResizes) {
    load(R"html(
      <style>
        #a, #b, #c { width: 10px; height: 10px; background: rgb(1, 1, 1) }
        @media (max-width: 600px) { #a { background: rgb(2, 2, 2) } }
        @media (orientation: portrait) { @media (min-resolution: 2dppx) { #b { background: rgb(3, 3, 3) } } }
      </style>
      <style media="(max-width: 600px)">#c { background: rgb(4, 4, 4) }</style>
      <div id="a"></div><div id="b"></div><div id="c"></div>)html");
    EXPECT_EQ(colour("a"), "rgb(1, 1, 1)");
    EXPECT_EQ(colour("c"), "rgb(1, 1, 1)");
    resize(500, 600);
    EXPECT_EQ(colour("a"), "rgb(2, 2, 2)");
    EXPECT_EQ(colour("b"), "rgb(1, 1, 1)");
    EXPECT_EQ(colour("c"), "rgb(4, 4, 4)") << "the media attribute of a sheet";
    resize(1000, 1200, 2.0f);
    EXPECT_EQ(colour("a"), "rgb(2, 2, 2)") << "500 CSS px at a pixel ratio of 2";
    EXPECT_EQ(colour("b"), "rgb(3, 3, 3)");
    resize(800, 600);
    EXPECT_EQ(colour("a"), "rgb(1, 1, 1)");
    EXPECT_EQ(colour("b"), "rgb(1, 1, 1)");
}

TEST_F(MediaQueryViewTest, KeyframesInAMediaRuleCountWhileItMatches) {
    load(R"html(
      <style>
        @media (max-width: 600px) { @keyframes fade { from { opacity: 0.5 } to { opacity: 0.5 } } }
        #a { width: 10px; height: 10px; animation: fade 100s }
      </style>
      <div id="a"></div>)html");
    EXPECT_EQ(eval("getComputedStyle(document.getElementById('a')).opacity"), "1");
    resize(500, 600);
    EXPECT_EQ(eval("getComputedStyle(document.getElementById('a')).opacity"), "0.5");
}

TEST_F(MediaQueryViewTest, MatchMediaTellsItsListenersWhatChanged) {
    load(R"html(
      <script>
        const narrow = matchMedia('(max-width: 600px)');
        const seen = [];
        narrow.addEventListener('change', (event) => seen.push('listener:' + event.matches + ':' + event.media));
        narrow.onchange = (event) => seen.push('onchange:' + (event.target === narrow));
        const removed = () => seen.push('removed');
        narrow.addListener(removed);
        narrow.removeListener(removed);
        const once = matchMedia('(min-width: 0px), (max-width: 600px)');
        once.addEventListener('change', () => seen.push('never'));
        const quiet = matchMedia('(orientation: portrait)');
      </script>)html");
    EXPECT_EQ(eval("[narrow.matches, narrow.media, narrow instanceof MediaQueryList].join()"),
              "false,(max-width: 600px),true");
    resize(500, 600);
    EXPECT_EQ(eval("seen.join(' ')"), "listener:true:(max-width: 600px) onchange:true");
    EXPECT_EQ(eval("narrow.matches"), "true");
    resize(550, 600);
    EXPECT_EQ(eval("seen.length"), "2") << "nothing changed for this query";
    resize(800, 600);
    EXPECT_EQ(eval("seen.join(' ')"),
              "listener:true:(max-width: 600px) onchange:true listener:false:(max-width: 600px) onchange:true");

    // A list without a listener has no change to report when one comes later.
    resize(500, 900);
    run("quiet.addEventListener('change', (event) => seen.push('quiet:' + event.matches));");
    resize(500, 950);
    EXPECT_EQ(eval("seen.filter((s) => s.startsWith('quiet')).join()"), "");
    resize(1000, 600);
    EXPECT_EQ(eval("seen.filter((s) => s.startsWith('quiet')).join()"), "quiet:false");
}

TEST_F(MediaQueryViewTest, MatchMediaComplainsAboutWhatItCannotRead) {
    load("<p></p>");
    EXPECT_EQ(eval("matchMedia('(min-width: 50%)').matches"), "false");
    std::lock_guard lock(g_logMutex);
    bool reported = false;
    for (const std::string& line : g_logs) {
        reported = reported || line.find("matchMedia(\"(min-width: 50%)\")") != std::string::npos;
    }
    EXPECT_TRUE(reported);
}
