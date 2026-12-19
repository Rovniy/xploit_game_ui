#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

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
}

TEST_F(CApiViewTest, TheSoftwareProviderLeavesNoGarbageForARenderEvent) {
    load("<p>hello</p>");
    ASSERT_EQ(xgu_view_destroy(view_), XGU_OK);
    EXPECT_EQ(xgu_has_pending_garbage(), 0);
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
