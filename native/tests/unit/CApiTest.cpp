#include "core/Runtime.h"
#include "core/View.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

namespace {

// A view on the single-threaded runtime, with a page in it.
class CApiViewTest : public ::testing::Test {
protected:
    void SetUp() override {
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();
    }

    void TearDown() override { xgu_views_destroy_all(); }

    void load(const std::string& html, float devicePixelRatio = 1.0f) {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 200;
        desc.height = 200;
        desc.device_pixel_ratio = devicePixelRatio;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "capi-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
        ASSERT_EQ(xgu_view_load_html(view_, html.c_str(), nullptr), XGU_OK);
    }

    void click(float x, float y) {
        for (const xgu_input_type type : {XGU_INPUT_MOUSE_DOWN, XGU_INPUT_MOUSE_UP}) {
            xgu_input_event event{};
            event.struct_size = sizeof(event);
            event.type = type;
            event.x = x;
            event.y = y;
            event.button = XGU_BUTTON_LEFT;
            ASSERT_EQ(xgu_view_send_input(view_, &event), XGU_OK);
        }
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
};

} // namespace

TEST(CApi, PingReturns42) { EXPECT_EQ(xgu_ping(), 42); }

TEST(CApi, VersionIsNonEmpty) {
    const char* version = xgu_version();
    ASSERT_NE(version, nullptr);
    EXPECT_GT(std::strlen(version), 0u);
}

TEST(CApi, VersionIsTheOneOfThePackage) {
    const std::filesystem::path manifest = std::filesystem::path(XGU_TESTDATA_DIR) / ".." / ".." / ".." / "unity" /
                                           "Packages" / "com.xploit.game_ui" / "package.json";
    std::ifstream file(manifest, std::ios::binary);
    ASSERT_TRUE(file) << manifest;
    std::ostringstream contents;
    contents << file.rdbuf();
    EXPECT_NE(contents.str().find("\"version\": \"" + std::string(xgu_version()) + "\""), std::string::npos)
        << xgu_version();
}

TEST(CApi, InitializeIsIdempotent) {
    xgu_init_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.flags = XGU_INIT_SINGLE_THREADED;
    EXPECT_EQ(xgu_initialize(&desc), XGU_OK);
    EXPECT_TRUE(xgu_is_initialized());
    EXPECT_EQ(xgu_initialize(&desc), XGU_OK);
    EXPECT_EQ(xgu_initialize(nullptr), XGU_OK);
    xgu_shutdown();
    EXPECT_FALSE(xgu_is_initialized());
    xgu_shutdown(); // second shutdown is a no-op
    // Re-initialise so later tests in this process keep the single-threaded runtime.
    EXPECT_EQ(xgu_initialize(&desc), XGU_OK);
}

TEST(CApi, InvalidViewIdsAreRejected) {
    EXPECT_EQ(xgu_view_destroy(XGU_INVALID_VIEW), XGU_ERR_INVALID_VIEW);
    EXPECT_EQ(xgu_view_resize(XGU_INVALID_VIEW, 10, 10, 1.0f), XGU_ERR_INVALID_VIEW);
    EXPECT_EQ(xgu_view_resize(0x1234567800000001ull, 0, 10, 1.0f), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_get_native_texture(0x1234567800000001ull, nullptr, nullptr), nullptr);
    EXPECT_FALSE(xgu_view_has_pending_frame(0x1234567800000001ull));
    EXPECT_EQ(xgu_view_status(0x1234567800000001ull), 0u);
    EXPECT_EQ(xgu_view_draw_test_frame(0x1234567800000001ull), XGU_ERR_INVALID_VIEW);
    EXPECT_EQ(xgu_view_is_text_input_focused(0x1234567800000001ull), 0);
    EXPECT_EQ(xgu_view_hit_test(0x1234567800000001ull, 1.0f, 1.0f), 0);
    EXPECT_EQ(xgu_view_load_status(0x1234567800000001ull), 0);
    EXPECT_EQ(xgu_view_js_available(0x1234567800000001ull), 0);
}

TEST_F(CApiViewTest, TextInputFocusFollowsThePage) {
    load(R"html(
      <style>html,body{margin:0} input{position:absolute;left:0;top:0;width:100px;height:30px}
             button{position:absolute;left:0;top:100px;width:100px;height:30px}</style>
      <input id="name"><button id="ok">OK</button>)html");
    EXPECT_EQ(xgu_view_is_text_input_focused(view_), 0);
    click(10, 10);
    EXPECT_EQ(xgu_view_is_text_input_focused(view_), 1);
    click(10, 110);
    EXPECT_EQ(xgu_view_is_text_input_focused(view_), 0) << "a button takes the focus, but no text";
    ASSERT_EQ(xgu_view_execute_js(view_, "document.getElementById('name').focus();", nullptr), XGU_OK);
    EXPECT_EQ(xgu_view_is_text_input_focused(view_), 1) << "the page may move the focus itself";
    ASSERT_EQ(xgu_view_load_html(view_, "<p>gone</p>", nullptr), XGU_OK);
    EXPECT_EQ(xgu_view_is_text_input_focused(view_), 0);
}

TEST_F(CApiViewTest, HitTestAsksForElementsThatWantThePointer) {
    load(R"html(
      <style>html,body{margin:0;width:100%;height:100%} div{position:absolute;width:40px;height:40px}
             #panel{left:10px;top:10px} #hud{left:100px;top:10px;pointer-events:none}
             #button{left:10px;top:10px;width:10px;height:10px;pointer-events:auto}
             #moved{left:10px;top:100px;transform:translateX(100px)}
             #clip{left:100px;top:150px;width:20px;height:20px;overflow:hidden}
             #hidden{left:10px;top:150px;visibility:hidden}</style>
      <div id="panel"></div><div id="hud"><div id="button"></div></div><div id="moved"></div>
      <div id="clip"><div id="inside" style="left:0;top:0"></div></div><div id="hidden"></div>)html");
    EXPECT_EQ(xgu_view_hit_test(view_, 20, 20), 1);
    EXPECT_EQ(xgu_view_hit_test(view_, 60, 20), 0) << "only <body> is there, and it shows nothing";
    EXPECT_EQ(xgu_view_hit_test(view_, 105, 15), 0) << "pointer-events: none";
    EXPECT_EQ(xgu_view_hit_test(view_, 115, 25), 1) << "a child may take the pointer again";
    EXPECT_EQ(xgu_view_hit_test(view_, 20, 110), 0);
    EXPECT_EQ(xgu_view_hit_test(view_, 120, 110), 1) << "transforms count";
    EXPECT_EQ(xgu_view_hit_test(view_, 110, 160), 1);
    EXPECT_EQ(xgu_view_hit_test(view_, 130, 160), 0) << "what is clipped away cannot be clicked";
    EXPECT_EQ(xgu_view_hit_test(view_, 20, 160), 0) << "visibility: hidden";

    ASSERT_EQ(xgu_view_execute_js(view_, "document.getElementById('panel').remove();", nullptr), XGU_OK);
    xgu_tick(0.0);
    EXPECT_EQ(xgu_view_hit_test(view_, 20, 20), 0) << "the next frame brings the answer up to date";

    ASSERT_EQ(xgu_view_execute_js(view_, "document.body.style.backgroundColor = '#102030';", nullptr), XGU_OK);
    xgu_tick(0.0);
    EXPECT_EQ(xgu_view_hit_test(view_, 60, 60), 1) << "a page with a background covers the view";
}

TEST_F(CApiViewTest, HitTestFindsText) {
    load(R"html(
      <style>html,body{margin:0;font-size:40px}
             div{position:absolute;left:0;top:100px;width:30px;transform:translateX(50px)}</style>
      <span>MM</span><div>M</div>)html");
    EXPECT_EQ(xgu_view_hit_test(view_, 10, 25), 1);
    EXPECT_EQ(xgu_view_hit_test(view_, 180, 25), 0) << "next to the text there is only <body>";
    EXPECT_EQ(xgu_view_hit_test(view_, 60, 125), 1);
    EXPECT_EQ(xgu_view_hit_test(view_, 10, 125), 0);
    EXPECT_EQ(xgu_view_hit_test(view_, 130, 125), 0) << "the text moves with its box, once";
}

TEST_F(CApiViewTest, HitTestSpeaksCssPixels) {
    load("<style>html,body{margin:0} div{width:40px;height:40px}</style><div></div>", 2.0f);
    EXPECT_EQ(xgu_view_hit_test(view_, 39, 39), 1);
    EXPECT_EQ(xgu_view_hit_test(view_, 41, 41), 0);
}

TEST_F(CApiViewTest, APausedViewGetsNoInput) {
    load("<style>html,body{margin:0} input{position:absolute;left:0;top:0;width:100px;height:30px}</style><input>");
    ASSERT_EQ(xgu_view_set_paused(view_, true), XGU_OK);
    click(10, 10);
    EXPECT_EQ(xgu_view_is_text_input_focused(view_), 0);
    ASSERT_EQ(xgu_view_set_paused(view_, false), XGU_OK);
    click(10, 10);
    EXPECT_EQ(xgu_view_is_text_input_focused(view_), 1);
}

TEST_F(CApiViewTest, TheSoftwareProviderLeavesNoGarbageForARenderEvent) {
    load("<p>hello</p>");
    ASSERT_EQ(xgu_view_destroy(view_), XGU_OK);
    EXPECT_EQ(xgu_has_pending_garbage(), 0);
}

TEST_F(CApiViewTest, TheSoftwareProviderHasNoShadersToWarmUp) { EXPECT_EQ(xgu_warm_up_remaining(), 0); }

TEST(CApi, WhatFailsInsideComesBackAsAStatus) {
    // Not UTF-8, which std::filesystem answers with an exception.
    xgu_status status = XGU_OK;
    EXPECT_NO_THROW(status = xgu_set_local_storage_file("caf\xE9.bin"));
    EXPECT_EQ(status, XGU_ERR_INTERNAL);
}

TEST(CApi, NoChangeOfAStatusIsMissed) {
    constexpr int kChanges = 200000;
    xgu::View view(xgu::ViewDesc{});
    std::atomic<int> seen{0};
    std::atomic<bool> lost{false};
    // The render thread sets the flag again once the host has seen it, which is while
    // the host asks the next time.
    std::thread render([&] {
        for (int i = 0; i < kChanges && !lost; ++i) {
            view.setStatus(xgu::kStatusTextureRecreated);
            const auto start = std::chrono::steady_clock::now();
            while (seen <= i && !lost) {
                lost = std::chrono::steady_clock::now() - start > std::chrono::seconds(2);
            }
        }
    });
    while (seen < kChanges && !lost) {
        if (view.readStatus(xgu::kStatusTextureRecreated) & xgu::kStatusTextureRecreated) {
            ++seen;
        }
    }
    render.join();
    EXPECT_EQ(seen, kChanges);
}

TEST(CApi, CreateRejectsBadDescriptors) {
    EXPECT_EQ(xgu_view_create(nullptr), XGU_INVALID_VIEW);
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = 0;
    desc.height = 10;
    EXPECT_EQ(xgu_view_create(&desc), XGU_INVALID_VIEW);
}

TEST(CApi, RenderEventFuncIsStable) {
    EXPECT_NE(xgu_get_render_event_func(), nullptr);
    EXPECT_EQ(xgu_get_render_event_func(), xgu_get_render_event_func());
}
