// linear-gradient and radial-gradient in background-image.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

struct Pixel {
    uint8_t r = 0, g = 0, b = 0, a = 0;
};

class GradientTest : public ::testing::Test {
protected:
    void SetUp() override {
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();
    }

    void TearDown() override { xgu_views_destroy_all(); }

    // Creates the view, loads `page` and keeps a copy of the painted frame. A
    // frame can only be acquired once, so the copy is what the probes read.
    void render(const std::string& page) {
        if (view_ != XGU_INVALID_VIEW) {
            xgu_view_destroy(view_);
        }
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 100;
        desc.height = 100;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "gradient-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);

        const void* data = nullptr;
        uint32_t size = 0;
        ASSERT_TRUE(xgu_view_acquire_pixels(view_, &data, &size, &width_, &height_, nullptr))
            << "no frame was painted";
        const auto* bytes = static_cast<const uint8_t*>(data);
        pixels_.assign(bytes, bytes + size);
        xgu_view_release_pixels(view_);
    }

    // Paints a 100x100 box filling the view with the given background.
    void paint(const std::string& background) {
        render("<style>html,body{margin:0;width:100%;height:100%;background:transparent}"
               "#box{position:absolute;left:0;top:0;width:100px;height:100px;background-image:" +
               background + "}</style><div id=\"box\"></div>");
    }

    Pixel at(uint32_t x, uint32_t y) const {
        if (pixels_.empty() || x >= width_ || y >= height_) {
            return Pixel{};
        }
        // The buffer is bottom-up.
        const size_t offset = (static_cast<size_t>(height_ - 1 - y) * width_ + x) * 4;
        return Pixel{pixels_[offset], pixels_[offset + 1], pixels_[offset + 2], pixels_[offset + 3]};
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    std::vector<uint8_t> pixels_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
};

} // namespace

TEST_F(GradientTest, DefaultDirectionRunsTopToBottom) {
    paint("linear-gradient(#ff0000, #0000ff)");

    const Pixel top = at(50, 2);
    const Pixel bottom = at(50, 97);
    EXPECT_GT(top.r, 200) << "red at the top";
    EXPECT_LT(top.b, 60);
    EXPECT_GT(bottom.b, 200) << "blue at the bottom";
    EXPECT_LT(bottom.r, 60);

    const Pixel middle = at(50, 50);
    EXPECT_GT(middle.r, 60) << "mixed in the middle";
    EXPECT_GT(middle.b, 60);
}

TEST_F(GradientTest, ToRightRunsLeftToRight) {
    paint("linear-gradient(to right, #ff0000, #0000ff)");

    EXPECT_GT(at(2, 50).r, 200);
    EXPECT_GT(at(97, 50).b, 200);
    // Nothing changes down a column.
    const Pixel high = at(50, 5);
    const Pixel low = at(50, 95);
    EXPECT_NEAR(high.r, low.r, 4);
    EXPECT_NEAR(high.b, low.b, 4);
}

TEST_F(GradientTest, AnAngleInDegreesPointsTheGradient) {
    // 90deg is to the right, the same as "to right".
    paint("linear-gradient(90deg, #ff0000, #0000ff)");
    EXPECT_GT(at(2, 50).r, 200);
    EXPECT_GT(at(97, 50).b, 200);

    // 270deg is the other way round.
    paint("linear-gradient(270deg, #ff0000, #0000ff)");
    EXPECT_GT(at(2, 50).b, 200);
    EXPECT_GT(at(97, 50).r, 200);
}

TEST_F(GradientTest, StopPositionsMoveTheTransition) {
    // Red until 80%, then a short run to blue.
    paint("linear-gradient(to right, #ff0000 80%, #0000ff 100%)");

    EXPECT_GT(at(50, 50).r, 240) << "still solid red well past the middle";
    EXPECT_LT(at(50, 50).b, 20);
    EXPECT_GT(at(97, 50).b, 200);
}

TEST_F(GradientTest, AStopMayBeALengthFromTheStart) {
    paint("linear-gradient(to right, #ff0000 30px, #0000ff 30px)");
    EXPECT_EQ(at(28, 50).r, 255);
    EXPECT_EQ(at(28, 50).b, 0);
    EXPECT_EQ(at(31, 50).r, 0);
    EXPECT_EQ(at(31, 50).b, 255);

    // To the top: the line starts at the bottom.
    paint("linear-gradient(to top, #ff0000 2em, #0000ff 0)");
    EXPECT_EQ(at(50, 70).r, 255) << "2em are 32px";
    EXPECT_EQ(at(50, 65).b, 255);

    // Across, the line is as long as the diagonal of the square, 141px.
    paint("linear-gradient(135deg, #ff0000 70px, #0000ff 0)");
    EXPECT_EQ(at(47, 47).r, 255);
    EXPECT_EQ(at(52, 52).b, 255);

    // One without a position is halfway between its neighbours: at 40px.
    paint("linear-gradient(to right, #ff0000 20px, #00ff00, #0000ff 60px)");
    EXPECT_GT(at(40, 50).g, 245);
    EXPECT_EQ(at(18, 50).r, 255);
    EXPECT_EQ(at(62, 50).b, 255);

    // Per cent and px together.
    paint("linear-gradient(to right, #ff0000 calc(100% - 20px), #0000ff 0)");
    EXPECT_EQ(at(78, 50).r, 255);
    EXPECT_EQ(at(81, 50).b, 255);

    // A stop before the one in front of it moves up to that one.
    paint("linear-gradient(to right, #ff0000 60%, #00ff00 10px, #0000ff 100%)");
    EXPECT_EQ(at(58, 50).r, 255);
    EXPECT_GT(at(61, 50).g, 230);
}

TEST_F(GradientTest, StopsMayBeOutsideOfTheBox) {
    // The right edge is halfway to blue, whichever way that is written.
    for (const char* stop : {"200px", "200%"}) {
        paint("linear-gradient(to right, #ff0000, #0000ff " + std::string(stop) + ")");
        EXPECT_NEAR(at(99, 50).r, 128, 4) << stop;
        EXPECT_NEAR(at(99, 50).b, 127, 4) << stop;
        EXPECT_GT(at(1, 50).r, 250) << stop;
    }
    for (const char* stop : {"-100px", "-100%"}) {
        paint("linear-gradient(to right, #ff0000 " + std::string(stop) + ", #0000ff)");
        EXPECT_NEAR(at(0, 50).r, 128, 4) << stop;
        EXPECT_GT(at(98, 50).b, 250) << stop;
    }
    // The circle reaches the corner at 71px.
    paint("radial-gradient(#ff0000, #0000ff 100px)");
    EXPECT_NEAR(at(99, 50).r, 128, 5) << "50px from the centre";
    paint("radial-gradient(#ff0000 -50px, #0000ff 50px)");
    EXPECT_NEAR(at(50, 50).r, 128, 5) << "half of the way is before the centre";
    EXPECT_GT(at(97, 50).b, 245);
    paint("radial-gradient(#ff0000 -50px, #0000ff -10px)");
    EXPECT_EQ(at(50, 50).b, 255) << "all of them are";
}

TEST_F(GradientTest, ARadialStopMayBeALength) {
    paint("radial-gradient(circle at 50px 50px, #ff0000 20px, #0000ff 20px)");
    EXPECT_EQ(at(68, 50).r, 255);
    EXPECT_EQ(at(71, 50).b, 255);
    EXPECT_EQ(at(50, 71).b, 255);
}

TEST_F(GradientTest, ThreeStopsPutTheMiddleColourInTheMiddle) {
    paint("linear-gradient(to right, #ff0000, #00ff00, #0000ff)");

    EXPECT_GT(at(2, 50).r, 200);
    EXPECT_GT(at(50, 50).g, 200) << "the unpositioned middle stop lands at 50%";
    EXPECT_GT(at(97, 50).b, 200);
}

TEST_F(GradientTest, RadialGradientRunsFromTheCentreOutwards) {
    paint("radial-gradient(#ff0000, #0000ff)");

    const Pixel centre = at(50, 50);
    const Pixel corner = at(2, 2);
    EXPECT_GT(centre.r, 200) << "red in the middle";
    EXPECT_GT(corner.b, 200) << "blue at the corner";
}

TEST_F(GradientTest, RadialAcceptsTheShapeKeyword) {
    paint("radial-gradient(circle, #ff0000, #0000ff)");
    EXPECT_GT(at(50, 50).r, 200);
    EXPECT_GT(at(2, 2).b, 200);
}

TEST_F(GradientTest, GradientsPaintOverTheBackgroundColour) {
    render("<style>html,body{margin:0;width:100%;height:100%}"
           "#box{position:absolute;left:0;top:0;width:100px;height:100px;"
           "background-color:#00ff00;background-image:linear-gradient(#ff0000, #ff0000)}</style>"
           "<div id=\"box\"></div>");

    const Pixel middle = at(50, 50);
    EXPECT_GT(middle.r, 240) << "the gradient covers the colour underneath";
    EXPECT_LT(middle.g, 20);
}

TEST_F(GradientTest, AMalformedGradientPaintsNothing) {
    // One stop cannot make a gradient; the box stays transparent.
    paint("linear-gradient(#ff0000)");
    EXPECT_EQ(at(50, 50).a, 0);

    paint("linear-gradient(to nowhere, #ff0000, #0000ff)");
    // "nowhere" is not a side, so the head is not consumed and the colours still
    // make a top-to-bottom gradient rather than nothing at all.
    EXPECT_GT(at(50, 2).r, 200);
}

TEST_F(GradientTest, TheBackgroundShorthandTakesAGradient) {
    render("<style>html,body{margin:0;width:100%;height:100%;background:transparent}"
           "#box{position:absolute;left:0;top:0;width:100px;height:100px;"
           "background:linear-gradient(to right, #ff0000, #0000ff)}</style><div id=\"box\"></div>");
    EXPECT_GT(at(2, 50).r, 200);
    EXPECT_GT(at(97, 50).b, 200);
}

TEST_F(GradientTest, CurrentColorResolvesAgainstTheElement) {
    render("<style>html,body{margin:0;width:100%;height:100%;background:transparent}"
           "#box{position:absolute;left:0;top:0;width:100px;height:100px;color:#ff0000;"
           "background-image:linear-gradient(currentColor, currentColor)}</style>"
           "<div id=\"box\"></div>");

    const Pixel middle = at(50, 50);
    EXPECT_GT(middle.r, 240);
    EXPECT_LT(middle.g, 20);
}

TEST_F(GradientTest, FadingToTransparentKeepsTheColour) {
    render("<style>html,body{margin:0;width:100%;height:100%;background:#ffffff}"
           "#box{position:absolute;left:0;top:0;width:100px;height:100px;"
           "background-image:linear-gradient(to right, transparent, #ffffff)}</style><div id=\"box\"></div>");
    for (uint32_t x = 0; x < 100; x += 10) {
        EXPECT_GE(at(x, 50).r, 254) << "white on white at x=" << x;
    }

    // The same for a transition, half way.
    render("<style>html,body{margin:0;width:100%;height:100%;background:#ffffff}"
           "#box{position:absolute;left:0;top:0;width:100px;height:100px;background-color:transparent;"
           "transition:background-color 1s linear}#box.on{background-color:#ffffff}</style><div id=\"box\"></div>");
    xgu_tick(1.0);
    ASSERT_EQ(xgu_view_execute_js(view_, "document.getElementById('box').className = 'on';", nullptr), XGU_OK);
    xgu_tick(1.0);
    xgu_tick(1.5);
    ASSERT_EQ(xgu_view_execute_js(view_, "document.title = getComputedStyle(document.getElementById('box'))"
                                         ".backgroundColor; document.body.style.width = '99px';", nullptr), XGU_OK);
    const void* data = nullptr;
    uint32_t size = 0;
    ASSERT_TRUE(xgu_view_acquire_pixels(view_, &data, &size, &width_, &height_, nullptr));
    const auto* bytes = static_cast<const uint8_t*>(data);
    pixels_.assign(bytes, bytes + size);
    xgu_view_release_pixels(view_);
    EXPECT_GE(at(50, 50).r, 254);
}
