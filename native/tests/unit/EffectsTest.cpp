// filter, backdrop-filter, clip-path, mask and conic-gradient, as pixels of the
// software provider. The D3D12 side of it is in D3D12ProviderTest, and what a
// partial repaint makes of them in IncrementalRenderTest.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <ostream>
#include <string>
#include <vector>

namespace {

struct Pixel {
    int r = 0, g = 0, b = 0, a = 0;
};

std::ostream& operator<<(std::ostream& out, const Pixel& pixel) {
    return out << pixel.r << ',' << pixel.g << ',' << pixel.b << ',' << pixel.a;
}

::testing::AssertionResult isNear(const Pixel& actual, const Pixel& expected, int tolerance = 3) {
    if (std::abs(actual.r - expected.r) <= tolerance && std::abs(actual.g - expected.g) <= tolerance &&
        std::abs(actual.b - expected.b) <= tolerance && std::abs(actual.a - expected.a) <= tolerance) {
        return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure() << "got " << actual << " instead of " << expected;
}

constexpr Pixel kNothing{0, 0, 0, 0};
constexpr Pixel kRed{255, 0, 0, 255};
constexpr Pixel kGreen{0, 255, 0, 255};
constexpr Pixel kBlue{0, 0, 255, 255};
constexpr Pixel kWhite{255, 255, 255, 255};

class EffectsTest : public ::testing::Test {
protected:
    void SetUp() override {
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 100;
        desc.height = 100;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "effects-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override { xgu_views_destroy_all(); }

    // Every <div> is absolute, and 40 by 40 unless it says otherwise.
    void load(const std::string& body) {
        const std::string page = "<style>html,body{margin:0;width:100%;height:100%}"
                                 "div{position:absolute;left:0;top:0;width:40px;height:40px}</style>" + body;
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
        capture();
    }

    void tick(double seconds) {
        xgu_tick(seconds);
        capture();
    }

    void run(const std::string& javascript) {
        ASSERT_EQ(xgu_view_execute_js(view_, javascript.c_str(), nullptr), XGU_OK);
    }

    // A premultiplied pixel of the last frame, from the top left corner.
    Pixel at(uint32_t x, uint32_t y) const {
        if (pixels_.size() != 100u * 100u * 4u) {
            return {-1, -1, -1, -1};
        }
        const uint8_t* pixel = &pixels_[((99 - y) * 100u + x) * 4];
        return {pixel[0], pixel[1], pixel[2], pixel[3]};
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;

private:
    void capture() {
        const void* data = nullptr;
        uint32_t size = 0;
        if (xgu_view_acquire_pixels(view_, &data, &size, nullptr, nullptr, nullptr)) {
            pixels_.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
            xgu_view_release_pixels(view_);
        }
    }

    std::vector<uint8_t> pixels_;
};

} // namespace

// --- filter -----------------------------------------------------------------------

TEST_F(EffectsTest, ColourFiltersFollowTheSpecification) {
    const auto filtered = [this](const std::string& filter) {
        load("<div style='background:#ff0000;filter:" + filter + "'></div>");
        return at(20, 20);
    };
    EXPECT_TRUE(isNear(filtered("grayscale(1)"), {54, 54, 54, 255}));
    EXPECT_TRUE(isNear(filtered("grayscale(50%)"), {155, 27, 27, 255}));
    EXPECT_TRUE(isNear(filtered("invert(100%)"), {0, 255, 255, 255}));
    EXPECT_TRUE(isNear(filtered("brightness(0.5)"), {128, 0, 0, 255}));
    EXPECT_TRUE(isNear(filtered("contrast(0)"), {128, 128, 128, 255}));
    EXPECT_TRUE(isNear(filtered("sepia()"), {100, 89, 69, 255}));
    EXPECT_TRUE(isNear(filtered("saturate(0)"), {54, 54, 54, 255}));
    EXPECT_TRUE(isNear(filtered("hue-rotate(120deg)"), {0, 113, 0, 255}));
    EXPECT_TRUE(isNear(filtered("opacity(0.5)"), {128, 0, 0, 128}));
    EXPECT_TRUE(isNear(filtered("none"), kRed));
}

TEST_F(EffectsTest, FunctionsApplyInTheirOrder) {
    load("<div style='background:#ff0000;filter:invert(1) brightness(0.5)'></div>"
         "<div style='background:#ff0000;left:50px;filter:brightness(0.5) invert(1)'></div>");
    EXPECT_TRUE(isNear(at(20, 20), {0, 128, 128, 255}));
    EXPECT_TRUE(isNear(at(70, 20), {128, 255, 255, 255}));
}

TEST_F(EffectsTest, ABlurReachesPastTheBoxAndItsDescendants) {
    load("<div style='left:30px;top:30px;filter:blur(4px)'>"
         "<div style='left:20px;background:#ff0000'></div></div>");
    EXPECT_GT(at(70, 50).r, 240) << "the middle of the child, which overflows its parent";
    EXPECT_NEAR(at(50, 50).a, 128, 12) << "half of it is at the edge";
    EXPECT_GT(at(46, 50).a, 8);
    EXPECT_EQ(at(30, 50).a, 0);
}

TEST_F(EffectsTest, ABoxOutsideTheViewBlursIntoIt) {
    load("<div style='left:-42px;background:#ff0000;filter:blur(6px)'></div>");
    EXPECT_GT(at(0, 20).a, 40);
    EXPECT_EQ(at(40, 20).a, 0);
}

TEST_F(EffectsTest, ADropShadowHasTheShapeOfTheContents) {
    load("<div style='filter:drop-shadow(50px 10px #0000ff)'>"
         "<div style='width:10px;background:#ff0000'></div></div>");
    EXPECT_TRUE(isNear(at(5, 5), kRed));
    EXPECT_TRUE(isNear(at(55, 30), kBlue));
    EXPECT_TRUE(isNear(at(55, 5), kNothing));
    EXPECT_TRUE(isNear(at(70, 30), kNothing)) << "the box itself is empty there";
}

TEST_F(EffectsTest, AShadowWithoutAColourTakesTheColourOfTheText) {
    load("<div style='color:#00ff00;background:#ff0000;filter:drop-shadow(50px 0)'></div>");
    EXPECT_TRUE(isNear(at(70, 20), kGreen));
}

TEST_F(EffectsTest, OpacityAppliesToTheFilteredResult) {
    load("<div style='background:#ff0000;opacity:0.5;filter:drop-shadow(20px 0 #0000ff)'></div>");
    EXPECT_TRUE(isNear(at(10, 20), {128, 0, 0, 128}));
    EXPECT_TRUE(isNear(at(30, 20), {128, 0, 0, 128})) << "the shadow does not show through the box";
    EXPECT_TRUE(isNear(at(50, 20), {0, 0, 128, 128}));
}

TEST_F(EffectsTest, AFilterMakesAStackingContext) {
    load("<div style='filter:brightness(1)'><div style='z-index:5;background:#ff0000'></div></div>"
         "<div style='background:#0000ff'></div>");
    EXPECT_TRUE(isNear(at(20, 20), kBlue));
}

TEST_F(EffectsTest, ARemovedShadowLeavesNothingBehind) {
    load("<div id='box' style='background:#ff0000;filter:drop-shadow(50px 50px 2px #0000ff)'></div>");
    ASSERT_TRUE(isNear(at(70, 70), kBlue));
    run("document.getElementById('box').style.filter = ''");
    tick(1.0);
    EXPECT_TRUE(isNear(at(70, 70), kNothing));
    EXPECT_TRUE(isNear(at(20, 20), kRed));
}

// --- backdrop-filter ----------------------------------------------------------------

TEST_F(EffectsTest, ABackdropFilterChangesWhatIsBehindTheElement) {
    load("<div style='width:100px;background:#ff0000'></div>"
         "<div style='left:30px;backdrop-filter:invert(1)'></div>");
    EXPECT_TRUE(isNear(at(15, 20), kRed));
    EXPECT_TRUE(isNear(at(50, 20), {0, 255, 255, 255}));
    EXPECT_TRUE(isNear(at(85, 20), kRed));
}

TEST_F(EffectsTest, ABackdropIsReplacedAndNotCovered) {
    // Half of the game shows through both, with the filter as without it.
    load("<div style='width:100px;background:rgba(255,0,0,0.5)'></div>"
         "<div style='left:30px;backdrop-filter:blur(2px)'></div>");
    EXPECT_TRUE(isNear(at(15, 20), {128, 0, 0, 128}));
    EXPECT_TRUE(isNear(at(50, 20), {128, 0, 0, 128}));
}

TEST_F(EffectsTest, ABackdropFollowsOpacityMaskAndRoundCorners) {
    load("<div style='width:100px;background:#ff0000'></div>"
         "<div style='backdrop-filter:invert(1);opacity:0.5'></div>"
         "<div style='left:50px;border-radius:20px;backdrop-filter:invert(1);"
         "mask-image:linear-gradient(to right, #000 50%, transparent 0)'></div>");
    EXPECT_TRUE(isNear(at(20, 20), {128, 128, 128, 255}));
    EXPECT_TRUE(isNear(at(60, 20), {0, 255, 255, 255}));
    EXPECT_TRUE(isNear(at(80, 20), kRed)) << "masked out";
    EXPECT_TRUE(isNear(at(51, 1), kRed)) << "outside of the corner";
}

TEST_F(EffectsTest, AMaskFadesOverALength) {
    load("<div style='background:#ff0000;mask-image:linear-gradient(to right, #000 10px, transparent 30px)'></div>");
    EXPECT_TRUE(isNear(at(5, 20), kRed));
    EXPECT_TRUE(isNear(at(20, 20), {128, 0, 0, 128}, 8));
    EXPECT_TRUE(isNear(at(32, 20), {0, 0, 0, 0}));
}

TEST_F(EffectsTest, WhatIsNextToTheElementDoesNotShowInItsBackdrop) {
    load("<div style='background:#ff0000'></div><div style='left:40px;background:#0000ff'></div>"
         "<div style='left:40px;backdrop-filter:blur(6px)'></div>");
    EXPECT_TRUE(isNear(at(41, 20), kBlue));
}

TEST_F(EffectsTest, AChangeUnderABackdropRepaintsAllOfIt) {
    load("<div id='dot' style='width:4px;height:4px;left:40px;top:20px;background:#ff0000'></div>"
         "<div style='left:20px;width:60px;backdrop-filter:blur(6px)'></div>");
    const Pixel before = at(52, 22);
    run("document.getElementById('dot').style.backgroundColor = '#0000ff'");
    tick(1.0);
    EXPECT_GT(before.r, 0);
    EXPECT_EQ(at(52, 22).r, 0);
    EXPECT_EQ(at(52, 22).b, before.r);
}

// --- clip-path ------------------------------------------------------------------------

TEST_F(EffectsTest, ClipPathShapes) {
    load("<div style='background:#ff0000;clip-path:circle(50%)'></div>"
         "<div style='left:50px;background:#ff0000;clip-path:inset(10px 0 0 25%)'></div>"
         "<div style='top:50px;background:#ff0000;clip-path:polygon(0 0, 100% 0, 0 100%)'></div>"
         "<div style='left:50px;top:50px;background:#ff0000;clip-path:ellipse(closest-side 5px at 10px 50%)'></div>");
    EXPECT_TRUE(isNear(at(20, 20), kRed));
    EXPECT_TRUE(isNear(at(2, 2), kNothing));
    EXPECT_TRUE(isNear(at(75, 25), kRed));
    EXPECT_TRUE(isNear(at(75, 5), kNothing));
    EXPECT_TRUE(isNear(at(55, 25), kNothing));
    EXPECT_TRUE(isNear(at(5, 55), kRed));
    EXPECT_TRUE(isNear(at(35, 85), kNothing));
    EXPECT_TRUE(isNear(at(60, 70), kRed));
    EXPECT_TRUE(isNear(at(60, 78), kNothing));
    EXPECT_TRUE(isNear(at(75, 70), kNothing));
}

TEST_F(EffectsTest, ClipPathCutsTheDescendantsAndTheShadow) {
    load("<div style='clip-path:inset(0);box-shadow:0 0 0 10px #0000ff'>"
         "<div style='left:20px;background:#ff0000'></div></div>");
    EXPECT_TRUE(isNear(at(30, 20), kRed));
    EXPECT_TRUE(isNear(at(50, 20), kNothing));
    EXPECT_TRUE(isNear(at(10, 45), kNothing));
}

TEST_F(EffectsTest, NothingIsLeftOfAnEmptyShape) {
    load("<div style='background:#ff0000;clip-path:circle(0)'></div>"
         "<div style='left:50px;background:#ff0000;clip-path:inset(60% 0 60% 0)'></div>");
    EXPECT_TRUE(isNear(at(20, 20), kNothing));
    EXPECT_TRUE(isNear(at(70, 20), kNothing));
}

TEST_F(EffectsTest, AWipeRunsFromPerCentToZero) {
    load("<style>#box{background:#ff0000;width:100px;clip-path:inset(0 100% 0 0);transition:clip-path 1s linear}"
         "#box.open{clip-path:inset(0)}</style><div id='box'></div>");
    EXPECT_TRUE(isNear(at(10, 20), kNothing));
    tick(0.0);
    run("document.getElementById('box').className = 'open'");
    tick(0.0);
    tick(0.5);
    EXPECT_TRUE(isNear(at(45, 20), kRed));
    EXPECT_TRUE(isNear(at(55, 20), kNothing));
    tick(1.0);
    EXPECT_TRUE(isNear(at(95, 20), kRed));
}

// --- mask -----------------------------------------------------------------------------

TEST_F(EffectsTest, AGradientMaskFadesTheElement) {
    load("<div style='width:100px;background:#ff0000;mask-image:linear-gradient(to right, transparent, #123456)'>"
         "<div style='left:50px;background:#0000ff'></div></div>");
    EXPECT_TRUE(isNear(at(25, 20), {64, 0, 0, 64}, 4));
    EXPECT_TRUE(isNear(at(75, 20), {0, 0, 192, 192}, 4)) << "the alpha counts and the colour does not";
}

TEST_F(EffectsTest, AMaskAppliesAfterTheFilterAndBeforeTheOpacity) {
    load("<div style='width:100px;filter:drop-shadow(50px 0 #0000ff);opacity:0.5;"
         "mask:linear-gradient(to right, #000 75%, transparent 0)'>"
         "<div style='background:#ff0000'></div></div>");
    EXPECT_TRUE(isNear(at(20, 20), {128, 0, 0, 128}));
    EXPECT_TRUE(isNear(at(60, 20), {0, 0, 128, 128}));
    EXPECT_TRUE(isNear(at(80, 20), kNothing)) << "the shadow is masked too";
}

TEST_F(EffectsTest, AConicMaskCutsASector) {
    load("<div style='background:#ff0000;mask-image:conic-gradient(#000 25%, transparent 0)'></div>");
    EXPECT_TRUE(isNear(at(30, 10), kRed));
    EXPECT_TRUE(isNear(at(30, 30), kNothing));
    EXPECT_TRUE(isNear(at(10, 10), kNothing));
}

TEST_F(EffectsTest, AMaskThatIsNotThereHidesTheElement) {
    load("<div style='background:#ff0000;mask-image:url(unity:missing)'></div>");
    EXPECT_TRUE(isNear(at(20, 20), kNothing));
}

TEST_F(EffectsTest, ATextureOfTheHostIsAMask) {
    // The upper half of it is transparent.
    const xgu_texture_id texture = xgu_texture_create(2, 2);
    const std::vector<uint8_t> lower = {0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 0, 0, 0, 0, 0};
    ASSERT_EQ(xgu_texture_set_pixels(texture, lower.data(), static_cast<uint32_t>(lower.size())), XGU_OK);
    load("<div style='width:100px;background:#0000ff'></div>"
         "<div style='background:#ff0000;mask:url(unity:shape) center / 100% 100% no-repeat'></div>"
         "<div style='left:50px;backdrop-filter:invert(1);mask:url(unity:shape) 0 0 / 100% 100% no-repeat'></div>");
    EXPECT_TRUE(isNear(at(20, 35), kBlue));
    ASSERT_EQ(xgu_view_set_texture(view_, "shape", texture), XGU_OK);
    tick(1.0);
    EXPECT_TRUE(isNear(at(20, 35), kRed));
    EXPECT_TRUE(isNear(at(20, 5), kBlue));
    EXPECT_TRUE(isNear(at(70, 35), {255, 255, 0, 255}));
    EXPECT_TRUE(isNear(at(70, 5), kBlue));

    // New contents show without the page doing anything.
    const std::vector<uint8_t> none(16, 0);
    ASSERT_EQ(xgu_texture_set_pixels(texture, none.data(), static_cast<uint32_t>(none.size())), XGU_OK);
    tick(2.0);
    EXPECT_TRUE(isNear(at(20, 35), kBlue));
    EXPECT_TRUE(isNear(at(70, 35), kBlue));
}

TEST_F(EffectsTest, ATextureOfTheHostUnderAFilter) {
    const xgu_texture_id texture = xgu_texture_create(2, 2);
    const auto fill = [texture](uint8_t r, uint8_t g, uint8_t b) {
        std::vector<uint8_t> pixels;
        for (int i = 0; i < 4; ++i) {
            pixels.insert(pixels.end(), {r, g, b, 255});
        }
        ASSERT_EQ(xgu_texture_set_pixels(texture, pixels.data(), static_cast<uint32_t>(pixels.size())), XGU_OK);
    };
    fill(255, 0, 0);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_OK);
    load("<div style='filter:invert(1) drop-shadow(50px 0 1px #0000ff)'>"
         "<img src='unity:map' width=40 height=40 style='display:block'></div>"
         "<div style='left:10px;top:10px;width:20px;height:20px;backdrop-filter:invert(1)'></div>");
    EXPECT_TRUE(isNear(at(5, 5), {0, 255, 255, 255}));
    EXPECT_TRUE(isNear(at(20, 20), kRed));
    EXPECT_TRUE(isNear(at(70, 20), kBlue));
    fill(0, 0, 255);
    tick(1.0);
    EXPECT_TRUE(isNear(at(5, 5), {255, 255, 0, 255}));
    EXPECT_TRUE(isNear(at(20, 20), kBlue));
    EXPECT_TRUE(isNear(at(70, 20), kBlue));
}

TEST_F(EffectsTest, AnEnlargedImageThatRepeatsOneWayHasSharpEdges) {
    const xgu_texture_id texture = xgu_texture_create(2, 2);
    const std::vector<uint8_t> all(16, 255);
    ASSERT_EQ(xgu_texture_set_pixels(texture, all.data(), 16), XGU_OK);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_OK);
    load("<div style='background:url(unity:map) 0 0 / 20px 20px repeat-x'></div>");
    EXPECT_TRUE(isNear(at(30, 0), kWhite));
    EXPECT_TRUE(isNear(at(30, 19), kWhite));
    EXPECT_TRUE(isNear(at(30, 20), kNothing));
}

// --- conic-gradient -------------------------------------------------------------------

TEST_F(EffectsTest, AConicGradientStartsAtTheTopAndGoesClockwise) {
    load("<div style='background:conic-gradient(#ff0000 25%, #00ff00 0 50%, #0000ff 0 270deg, #ffffff 0)'></div>"
         "<div style='left:50px;background:conic-gradient(from 90deg at 10px 10px, #ff0000 90deg, #0000ff 0)'></div>");
    EXPECT_TRUE(isNear(at(30, 10), kRed));
    EXPECT_TRUE(isNear(at(30, 30), kGreen));
    EXPECT_TRUE(isNear(at(10, 30), kBlue));
    EXPECT_TRUE(isNear(at(10, 10), kWhite));
    EXPECT_TRUE(isNear(at(80, 30), kRed));
    EXPECT_TRUE(isNear(at(80, 5), kBlue));
    EXPECT_TRUE(isNear(at(55, 30), kBlue));
}

TEST_F(EffectsTest, ARadialGradientHasACentre) {
    load("<div style='width:100px;height:100px;"
         "background:radial-gradient(circle at 20px 80%, #ff0000 20%, #0000ff 0)'></div>");
    EXPECT_TRUE(isNear(at(20, 80), kRed));
    EXPECT_TRUE(isNear(at(50, 50), kBlue));
}

// --- animation and the style API --------------------------------------------------------

TEST_F(EffectsTest, AFilterBlendsFunctionByFunction) {
    load("<style>#box{background:#ff0000;transition:filter 1s linear}"
         "#box.on{filter:brightness(0) opacity(0.5)}</style><div id='box'></div>");
    tick(0.0);
    run("document.getElementById('box').className = 'on'");
    tick(0.0);
    tick(0.5);
    EXPECT_TRUE(isNear(at(20, 20), {96, 0, 0, 191}, 5)) << "half as bright, at three quarters";
    tick(1.0);
    EXPECT_TRUE(isNear(at(20, 20), {0, 0, 0, 128}));
}

TEST_F(EffectsTest, ScriptsReadTheEffectsBack) {
    load("<div id='box' style='font-size:10px;color:#00ff00;filter:blur(1em) brightness(50%) drop-shadow(1px 2px);"
         "clip-path:circle(50% at left 5px);mask:conic-gradient(red, blue) no-repeat;"
         "backdrop-filter:hue-rotate(0.25turn)'></div>");
    const auto expect = [this](const std::string& property, const std::string& value) {
        EXPECT_EQ(xgu_view_execute_js(view_,
                                      ("const is = getComputedStyle(document.getElementById('box'))." + property +
                                       "; if (is !== '" + value + "') throw new Error(is)")
                                          .c_str(),
                                      nullptr),
                  XGU_OK)
            << property;
    };
    expect("filter", "blur(10px) brightness(0.5) drop-shadow(rgb(0, 255, 0) 1px 2px 0px)");
    expect("clipPath", "circle(50% at 0% 5px)");
    expect("maskImage", "conic-gradient(from 0deg, rgb(255, 0, 0) 0%, rgb(0, 0, 255) 100%)");
    run("document.getElementById('box').style.maskImage = 'linear-gradient(red 1em, blue, lime calc(50% + 2px))'");
    expect("maskImage", "linear-gradient(180deg, rgb(255, 0, 0) 10px, rgb(0, 0, 255), rgb(0, 255, 0) calc(50% + 2px))");
    run("document.getElementById('box').style.maskImage = ''; "
        "document.getElementById('box').style.mask = 'conic-gradient(red, blue) no-repeat'");
    expect("webkitMaskRepeat", "no-repeat");
    expect("backdropFilter", "hue-rotate(90deg)");
    run("document.getElementById('box').style.webkitFilter = 'none';"
        "document.getElementById('box').style.clipPath = 'inset(1px 2px round 3px)'");
    expect("filter", "none");
    expect("clipPath", "inset(1px 2px round 3px)");
}
