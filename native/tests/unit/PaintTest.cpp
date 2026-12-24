// Stage 5: painting the laid-out box tree.
//
// The assertions probe pixels instead of comparing whole images, so they do not
// depend on which fonts the machine has installed. Whole-image comparisons live
// in GoldenImageTest.cpp, whose fixtures deliberately contain no text.

#include "TestImages.h"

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
    uint8_t r = 0, g = 0, b = 0, a = 0;

    bool operator==(const Pixel& other) const {
        return r == other.r && g == other.g && b == other.b && a == other.a;
    }
};

std::ostream& operator<<(std::ostream& stream, const Pixel& pixel) {
    return stream << "rgba(" << +pixel.r << ", " << +pixel.g << ", " << +pixel.b << ", " << +pixel.a << ")";
}

// One painted frame, addressable in top-down pixel coordinates.
class Frame {
public:
    Frame() = default;
    Frame(const uint8_t* data, uint32_t width, uint32_t height) : data_(data), width_(width), height_(height) {}

    Pixel at(uint32_t x, uint32_t y) const {
        if (!data_ || x >= width_ || y >= height_) {
            return Pixel{};
        }
        // The pixel buffer is bottom-up (Unity convention).
        const uint8_t* p = data_ + (static_cast<size_t>(height_ - 1 - y) * width_ + x) * 4u;
        return Pixel{p[0], p[1], p[2], p[3]};
    }

    // Counts pixels differing from `background` inside the rectangle. That is how
    // the tests detect "something was drawn here" without knowing the font.
    uint32_t inkIn(uint32_t x, uint32_t y, uint32_t width, uint32_t height, const Pixel& background) const {
        uint32_t count = 0;
        for (uint32_t row = y; row < y + height; ++row) {
            for (uint32_t column = x; column < x + width; ++column) {
                if (!(at(column, row) == background)) {
                    ++count;
                }
            }
        }
        return count;
    }

private:
    const uint8_t* data_ = nullptr;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
};

constexpr Pixel kTransparent{0, 0, 0, 0};
constexpr Pixel kRed{255, 0, 0, 255};
constexpr Pixel kBlue{0, 0, 255, 255};
constexpr Pixel kGreen{0, 128, 0, 255};

class PaintTest : public ::testing::Test {
protected:
    void SetUp() override {
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();
    }

    void TearDown() override {
        if (view_ != XGU_INVALID_VIEW) {
            xgu_view_release_pixels(view_);
        }
        xgu_views_destroy_all();
    }

    // Loads the markup, paints it and returns the frame. The pixels stay valid
    // until the next call or until the fixture is torn down.
    Frame paint(const std::string& html, uint32_t width = 200, uint32_t height = 120) {
        if (view_ != XGU_INVALID_VIEW) {
            xgu_view_release_pixels(view_);
            xgu_view_destroy(view_);
            view_ = XGU_INVALID_VIEW;
        }
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = width;
        desc.height = height;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "paint-test";
        view_ = xgu_view_create(&desc);
        EXPECT_NE(view_, XGU_INVALID_VIEW);
        // Every fixture starts from a transparent page with no default margin, so
        // a probe outside the painted boxes is a clean zero.
        const std::string page =
            "<style>html,body{margin:0;width:100%;height:100%;background:transparent}</style>" + html;
        EXPECT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);

        const void* data = nullptr;
        uint32_t size = 0, w = 0, h = 0;
        if (!xgu_view_acquire_pixels(view_, &data, &size, &w, &h, nullptr)) {
            ADD_FAILURE() << "no frame was painted";
            return Frame();
        }
        return Frame(static_cast<const uint8_t*>(data), w, h);
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
};

} // namespace

TEST_F(PaintTest, BackgroundFillsTheBorderBox) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:20px;top:10px;width:60px;height:30px;
                                             background:#ff0000"></div>)html");
    EXPECT_EQ(frame.at(50, 25), kRed) << "inside the box";
    EXPECT_EQ(frame.at(20, 10), kRed) << "top-left corner is inclusive";
    EXPECT_EQ(frame.at(79, 39), kRed) << "bottom-right corner is inclusive";
    EXPECT_EQ(frame.at(19, 25), kTransparent) << "one pixel left of the box";
    EXPECT_EQ(frame.at(80, 25), kTransparent) << "one pixel right of the box";
    EXPECT_EQ(frame.at(50, 40), kTransparent) << "one pixel below the box";
}

TEST_F(PaintTest, BorderRadiusRoundsTheCorners) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:0;top:0;width:60px;height:60px;
                                             background:#ff0000;border-radius:20px"></div>)html");
    EXPECT_EQ(frame.at(30, 30), kRed) << "the middle is still filled";
    EXPECT_EQ(frame.at(1, 1), kTransparent) << "the corner is cut away";
    EXPECT_EQ(frame.at(58, 1), kTransparent);
    EXPECT_EQ(frame.at(1, 58), kTransparent);
    EXPECT_EQ(frame.at(58, 58), kTransparent);
    EXPECT_EQ(frame.at(30, 1), kRed) << "the middle of an edge is not cut";
}

TEST_F(PaintTest, BorderIsPaintedInsideTheBorderBox) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:10px;top:10px;width:60px;height:40px;
                                             background:#0000ff;border:5px solid #ff0000;
                                             box-sizing:border-box"></div>)html");
    EXPECT_EQ(frame.at(40, 12), kRed) << "top border";
    EXPECT_EQ(frame.at(40, 47), kRed) << "bottom border";
    EXPECT_EQ(frame.at(12, 30), kRed) << "left border";
    EXPECT_EQ(frame.at(67, 30), kRed) << "right border";
    EXPECT_EQ(frame.at(40, 30), kBlue) << "the background shows inside the border";
    EXPECT_EQ(frame.at(40, 9), kTransparent) << "the border does not spill outside";
}

TEST_F(PaintTest, OpacityBlendsTheWholeSubtree) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:0;top:0;width:60px;height:60px;
                                             background:#ff0000;opacity:0.5">
                                   <div style="width:20px;height:20px;background:#ff0000"></div>
                                 </div>)html");
    const Pixel outer = frame.at(50, 50);
    const Pixel overlapped = frame.at(10, 10);
    EXPECT_NEAR(outer.a, 128, 2) << "half transparent";
    EXPECT_EQ(overlapped, outer) << "opacity applies to the group, not to each box in it";
}

TEST_F(PaintTest, VisibilityHiddenPaintsNothing) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:0;top:0;width:60px;height:60px;
                                             background:#ff0000;visibility:hidden"></div>)html");
    EXPECT_EQ(frame.at(30, 30), kTransparent);
}

TEST_F(PaintTest, TransformMovesTheBox) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:0;top:0;width:20px;height:20px;
                                             background:#ff0000;transform:translate(40px, 30px)"></div>)html");
    EXPECT_EQ(frame.at(50, 40), kRed) << "drawn at the translated position";
    EXPECT_EQ(frame.at(10, 10), kTransparent) << "nothing left at the untransformed position";
}

TEST_F(PaintTest, OverflowHiddenClipsTheChild) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:0;top:0;width:40px;height:40px;
                                             overflow:hidden">
                                   <div style="width:100px;height:100px;background:#ff0000"></div>
                                 </div>)html");
    EXPECT_EQ(frame.at(20, 20), kRed) << "inside the clip";
    EXPECT_EQ(frame.at(45, 20), kTransparent) << "clipped horizontally";
    EXPECT_EQ(frame.at(20, 45), kTransparent) << "clipped vertically";
}

TEST_F(PaintTest, PositiveZIndexPaintsOverTreeOrder) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:0;top:0;width:60px;height:60px;
                                             background:#ff0000;z-index:2"></div>
                                 <div style="position:absolute;left:0;top:0;width:60px;height:60px;
                                             background:#0000ff;z-index:1"></div>)html");
    EXPECT_EQ(frame.at(30, 30), kRed) << "the higher z-index wins over the later sibling";
}

TEST_F(PaintTest, AMenuInALineIsOverTheButtonBeforeIt) {
    const char* button = "display:inline-block;position:relative;width:60px;height:30px;background:";
    const Frame frame = paint("<div style='font-size:0'><span style='" + std::string(button) + "#0000ff'></span>" +
                              "<div style='position:absolute;left:40px;top:10px;width:40px;height:40px;background:#ff0000'>" +
                              "</div><span style='" + button + "#008000'></span></div>");
    EXPECT_EQ(frame.at(20, 20), kBlue);
    EXPECT_EQ(frame.at(50, 20), kRed) << "the menu comes later in the document";
    EXPECT_EQ(frame.at(70, 20), kGreen) << "and the second button after the menu";
    EXPECT_EQ(frame.at(70, 40), kRed);
}

TEST_F(PaintTest, NegativeZIndexPaintsBetweenBackgroundAndContent) {
    // CSS 2.1 Appendix E: a stacking context paints its own background first,
    // then its negative z-index descendants, then its in-flow content.
    const Frame frame = paint(R"html(<div style="position:absolute;left:0;top:0;width:100px;height:60px;
                                             background:#008000;z-index:0">
                                   <div style="width:100px;height:30px;background:#0000ff"></div>
                                   <div style="position:absolute;left:0;top:0;width:100px;height:60px;
                                               background:#ff0000;z-index:-1"></div>
                                 </div>)html");
    EXPECT_EQ(frame.at(50, 15), kBlue) << "in-flow content stays above a negative z-index";
    EXPECT_EQ(frame.at(50, 45), kRed) << "but the negative z-index covers the parent's own background";
}

TEST_F(PaintTest, TextIsPaintedInsideItsBlock) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:10px;top:10px;width:120px;height:40px;
                                             background:#0000ff;color:#ff0000;font-size:20px">Hi</div>)html");
    ASSERT_EQ(frame.at(10, 10), kBlue) << "the block background is there to draw on";
    EXPECT_GT(frame.inkIn(10, 10, 120, 40, kBlue), 20u) << "glyphs were rasterised over the background";
    EXPECT_EQ(frame.inkIn(0, 0, 200, 10, kTransparent), 0u) << "no ink above the block";
    EXPECT_EQ(frame.inkIn(0, 50, 200, 70, kTransparent), 0u) << "no ink below the block";
}

TEST_F(PaintTest, TextShadowIsPaintedAtItsOffset) {
    // The shadow is pushed 40px down, out of the box, where nothing else paints.
    const Frame frame = paint(R"html(<div style="position:absolute;left:10px;top:10px;width:120px;height:30px;
                                             color:#ff0000;font-size:20px;text-shadow:0 40px 0 #0000ff">Hi</div>)html");
    uint32_t shadowInk = 0;
    for (uint32_t y = 40; y < 90; ++y) {
        for (uint32_t x = 0; x < 200; ++x) {
            const Pixel pixel = frame.at(x, y);
            if (pixel.a > 0) {
                EXPECT_EQ(pixel.r, 0) << "only the shadow colour down there, at " << x << "," << y;
                ++shadowInk;
            }
        }
    }
    EXPECT_GT(shadowInk, 20u) << "the shadow glyphs were rasterised";
    EXPECT_GT(frame.inkIn(10, 10, 120, 30, kTransparent), 20u) << "the text itself is still there";
}

TEST_F(PaintTest, FirstTextShadowIsOnTop) {
    const Frame frame = paint(R"html(<div style="position:absolute;left:10px;top:10px;width:120px;height:30px;
                                             color:#ff0000;font-size:20px;
                                             text-shadow:0 40px 0 #00ff00, 0 40px 0 #0000ff">Hi</div>)html");
    uint32_t green = 0;
    for (uint32_t y = 40; y < 90; ++y) {
        for (uint32_t x = 0; x < 200; ++x) {
            const Pixel pixel = frame.at(x, y);
            if (pixel.a == 255) {
                EXPECT_EQ(pixel.b, 0) << "the second shadow is covered by the first, at " << x << "," << y;
                green += pixel.g == 255 ? 1u : 0u;
            }
        }
    }
    EXPECT_GT(green, 10u);
}

TEST_F(PaintTest, TextAlignCentresInsideTheFinalBoxWidth) {
    // Regression: the paragraph used to keep the width of a Yoga trial measure
    // pass, so centred text was drawn far to the right of its box.
    const Frame frame = paint(R"html(<div style="position:absolute;left:0;top:0;width:200px;height:40px;
                                             background:#0000ff;color:#ff0000;font-size:20px;
                                             text-align:center">Hi</div>)html");
    EXPECT_GT(frame.inkIn(60, 0, 80, 40, kBlue), 20u) << "centred text lands in the middle third";
    EXPECT_EQ(frame.inkIn(0, 0, 60, 40, kBlue), 0u) << "nothing in the left third";
    EXPECT_EQ(frame.inkIn(140, 0, 60, 40, kBlue), 0u) << "nothing in the right third";
}

TEST_F(PaintTest, AtomicInlineIsPaintedWhereItWasLaidOut) {
    // Regression: a button inside a centred block is an atomic inline. Its own
    // background and its label have to coincide.
    const Frame frame = paint(R"html(<div style="position:absolute;left:0;top:0;width:200px;height:60px;
                                             text-align:center">
                                   <button style="padding:8px 16px;border:0;background:#0000ff;
                                                  color:#ff0000;font-size:20px">Go</button>
                                 </div>)html");
    ASSERT_GT(frame.inkIn(0, 0, 200, 60, kTransparent), 100u) << "the button background was painted";

    // Everything drawn sits in one band: the button. Find it, then check the
    // label is inside it rather than beside it.
    uint32_t firstRow = 60, lastRow = 0, firstColumn = 200, lastColumn = 0;
    for (uint32_t y = 0; y < 60; ++y) {
        for (uint32_t x = 0; x < 200; ++x) {
            if (frame.at(x, y).a != 0) {
                firstRow = std::min(firstRow, y);
                lastRow = std::max(lastRow, y);
                firstColumn = std::min(firstColumn, x);
                lastColumn = std::max(lastColumn, x);
            }
        }
    }
    ASSERT_LT(firstColumn, lastColumn);
    EXPECT_GT(frame.inkIn(firstColumn, firstRow, lastColumn - firstColumn + 1, lastRow - firstRow + 1, kBlue), 20u)
        << "the label is drawn over the button background, not beside it";
    EXPECT_NEAR(static_cast<int>((firstColumn + lastColumn) / 2), 100, 3) << "the button is centred in its block";
}

TEST_F(PaintTest, StyleChangeFromJavaScriptRepaints) {
    Frame frame = paint(R"html(<div id="box" style="position:absolute;left:0;top:0;width:60px;height:60px;
                                             background:#ff0000"></div>)html");
    ASSERT_EQ(frame.at(30, 30), kRed);

    ASSERT_EQ(xgu_view_execute_js(view_, "document.getElementById('box').style.background = '#0000ff';", nullptr),
              XGU_OK);
    xgu_view_release_pixels(view_);
    ASSERT_EQ(xgu_view_repaint(view_), XGU_OK);

    const void* data = nullptr;
    uint32_t size = 0, w = 0, h = 0;
    ASSERT_TRUE(xgu_view_acquire_pixels(view_, &data, &size, &w, &h, nullptr)) << "no frame after the style change";
    frame = Frame(static_cast<const uint8_t*>(data), w, h);
    EXPECT_EQ(frame.at(30, 30), kBlue);
}

TEST_F(PaintTest, DevicePixelRatioScalesTheRecording) {
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = 120;
    desc.height = 80;
    desc.device_pixel_ratio = 2.0f;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    const xgu_view_id view = xgu_view_create(&desc);
    ASSERT_NE(view, XGU_INVALID_VIEW);
    ASSERT_EQ(xgu_view_load_html(view,
                                 "<style>html,body{margin:0;background:transparent}</style>"
                                 "<div style=\"position:absolute;left:0;top:0;width:20px;height:20px;"
                                 "background:#ff0000\"></div>",
                                 nullptr),
              XGU_OK);
    const void* data = nullptr;
    uint32_t size = 0, w = 0, h = 0;
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &data, &size, &w, &h, nullptr));
    const Frame frame(static_cast<const uint8_t*>(data), w, h);
    // 20 CSS px at a device pixel ratio of 2 covers 40 device pixels.
    EXPECT_EQ(frame.at(39, 39), kRed);
    EXPECT_EQ(frame.at(41, 39), kTransparent);
    xgu_view_release_pixels(view);
    xgu_view_destroy(view);
}

TEST_F(PaintTest, ATranslucentBoxKeepsItsShadowAndWhatSticksOut) {
    const Frame frame = paint(
        "<div style='position:absolute;left:40px;top:40px;width:20px;height:20px;background:#0000ff;opacity:0.5;"
        "box-shadow:0 0 0 10px #ff0000'>"
        "<div style='position:absolute;left:60px;top:0;width:10px;height:10px;background:#00ff00'></div></div>");
    EXPECT_GT(frame.at(35, 50).a, 100) << "the shadow outside the border box";
    EXPECT_GT(frame.at(105, 45).a, 100) << "the child outside its parent";
    EXPECT_EQ(frame.at(50, 50).a, 128);
}

TEST_F(PaintTest, InsetShadowDarkensTheInsideOnly) {
    const Frame frame = paint(
        "<div style='position:absolute;left:20px;top:20px;width:60px;height:60px;background:#ffffff;"
        "box-shadow:inset 0 0 0 5px #ff0000'></div>");
    EXPECT_EQ(frame.at(22, 50), kRed);
    EXPECT_EQ(frame.at(50, 50), (Pixel{255, 255, 255, 255}));
    EXPECT_EQ(frame.at(18, 50), kTransparent);
}

TEST_F(PaintTest, TheFirstBoxShadowIsOnTop) {
    const Frame frame = paint(
        "<div style='position:absolute;left:40px;top:40px;width:20px;height:20px;"
        "box-shadow:0 0 0 5px #ff0000, 0 0 0 10px #0000ff'></div>");
    EXPECT_EQ(frame.at(37, 50), kRed);
    EXPECT_EQ(frame.at(32, 50), kBlue);
}

TEST_F(PaintTest, AnOutlineIsDrawnAroundTheBoxAndOverWhatFollows) {
    const Frame frame = paint(
        "<div style='position:absolute;left:20px;top:20px;width:40px;height:20px;"
        "outline:3px solid #ff0000;outline-offset:2px'></div>"
        "<div style='position:absolute;left:0;top:40px;width:100px;height:40px;background:#0000ff'></div>");
    EXPECT_EQ(frame.at(16, 30), kRed) << "past the offset";
    EXPECT_EQ(frame.at(18, 30), kTransparent) << "the offset";
    EXPECT_EQ(frame.at(21, 30), kTransparent) << "the box itself";
    EXPECT_EQ(frame.at(40, 43), kRed) << "over the box that comes after it";
    EXPECT_EQ(frame.at(40, 50), kBlue);
}

TEST_F(PaintTest, AnOutlineFollowsRoundCornersAndMayGoInside) {
    const Frame frame = paint(
        "<div style='position:absolute;left:20px;top:20px;width:60px;height:60px;border-radius:20px;"
        "outline:4px solid #ff0000'></div>"
        "<div style='position:absolute;left:120px;top:20px;width:40px;height:40px;background:#0000ff;"
        "outline:2px dashed #ff0000;outline-offset:-6px'></div>"
        "<div style='position:absolute;left:120px;top:70px;width:40px;height:40px;overflow:hidden'>"
        "<div style='margin:2px;height:20px;outline:4px solid #00ff00'></div></div>");
    EXPECT_EQ(frame.at(18, 50), kRed);
    EXPECT_EQ(frame.at(17, 17), kTransparent) << "the corner is round";
    EXPECT_EQ(frame.at(125, 40), kRed) << "inside the box";
    EXPECT_EQ(frame.at(121, 40), kBlue);
    EXPECT_EQ(frame.at(121, 80), (Pixel{0, 255, 0, 255})) << "drawn last, but where its box is";
    EXPECT_EQ(frame.at(119, 80), kTransparent) << "and clipped by the box around it";
}

TEST_F(PaintTest, BeforeAndAfterArePaintedLikeChildren) {
    const Frame frame = paint(
        "<style>#b::before { content: ''; position: absolute; left: 40px; top: 0; width: 20px; height: 20px;"
        " background: green } #b::after { content: ''; display: block; width: 30px; height: 10px;"
        " background: #ff0000 }</style>"
        "<div id='b' style='position:absolute;left:0;top:0;width:100px;height:50px'></div>");
    EXPECT_EQ(frame.at(45, 10), kGreen);
    EXPECT_EQ(frame.at(5, 5), kRed);
    EXPECT_EQ(frame.at(5, 15), kTransparent);
}

TEST_F(PaintTest, BackgroundLayersArePaintedFromTheLastUp) {
    // A blue picture of 4x4 pixels.
    const std::string blue = "url(data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+AAAABHNCSVQICAgIfAhkiAAAABVJREFUCJljZGD4/58BCTAxoAHCAgCB0wIGu+2eBAAAAABJRU5ErkJggg==)";
    const Frame frame = paint("<div style='width:100px;height:40px;background:" + blue +
                              " no-repeat 0 0 / 20px 20px, linear-gradient(#ff0000, #ff0000) #008000'></div>"
                              "<div style='width:100px;height:40px;background-image:linear-gradient(#ff0000, #ff0000), " +
                              blue + "'></div>");
    EXPECT_EQ(frame.at(5, 5), kBlue) << "the first layer is on top";
    EXPECT_EQ(frame.at(50, 30), kRed) << "the gradient under it";
    EXPECT_EQ(frame.at(5, 45), kRed) << "a gradient on top covers the picture";
}

TEST_F(PaintTest, ABackgroundThatOneCopyFillsKeepsItsEdges) {
    SkBitmap halves; // red on the left, blue on the right
    halves.allocPixels(SkImageInfo::MakeN32Premul(4, 4));
    halves.eraseColor(SK_ColorRED);
    halves.erase(SK_ColorBLUE, SkIRect::MakeXYWH(2, 0, 2, 4));
    // Nothing says no-repeat, but there is no second copy for the edges to run into.
    const Frame frame = paint("<div style='width:100px;height:50px;background:url(" + xgu::test::pngDataUrl(halves) +
                              ") 0 0 / cover'></div>");
    EXPECT_EQ(frame.at(0, 25), kRed);
    EXPECT_EQ(frame.at(99, 25), kBlue);
}

TEST_F(PaintTest, ScrollbarsTakeTheirWidthAndColoursFromCss) {
    const std::string scroller = "position:absolute;top:0;width:40px;height:100px;overflow:auto;";
    const std::string content = "<div style='height:300px'></div></div>";
    const Frame frame = paint("<div style='" + scroller + "left:0'>" + content +
                              "<div style='" + scroller + "left:50px;scrollbar-color:#ff0000 #0000ff'>" + content +
                              "<div style='" + scroller +
                              "left:100px;scrollbar-color:#ff0000 #0000ff;scrollbar-width:thin'>" + content +
                              "<div style='" + scroller +
                              "left:150px;scrollbar-color:#ff0000 #0000ff;scrollbar-width:none'>" + content);
    EXPECT_GT(frame.at(37, 10).a, 0) << "the thumb of the engine";
    EXPECT_EQ(frame.at(37, 80), kTransparent) << "with no track";
    EXPECT_EQ(frame.at(87, 10), kRed) << "the thumb";
    EXPECT_EQ(frame.at(87, 80), kBlue) << "the track";
    EXPECT_EQ(frame.at(84, 80), kTransparent) << "4px wide";
    EXPECT_EQ(frame.at(138, 10), kRed);
    EXPECT_EQ(frame.at(136, 80), kTransparent) << "thin is 2px wide";
    EXPECT_EQ(frame.at(187, 10), kTransparent) << "none draws nothing";
    EXPECT_EQ(frame.at(187, 80), kTransparent);
}

TEST_F(PaintTest, AScrollbarStaysInABoxThatIsNarrowerThanIt) {
    const std::string scroller = "position:absolute;left:20px;overflow:auto;scrollbar-color:#ff0000 #0000ff;";
    const Frame frame = paint("<div style='" + scroller + "top:20px;width:3px;height:40px'><div style='height:300px'></div></div>"
                              "<div style='" + scroller + "top:80px;width:40px;height:3px'><div style='width:300px;height:1px'>"
                              "</div></div>");
    // What is painted outside the box is not redrawn when the box changes.
    for (int along = 0; along < 40; ++along) {
        ASSERT_EQ(frame.at(19, 20 + along), kTransparent) << along;
        ASSERT_EQ(frame.at(20 + along, 79), kTransparent) << along;
    }
    EXPECT_GT(frame.at(21, 30).a, 0);
    EXPECT_GT(frame.at(30, 81).a, 0);
}

TEST_F(PaintTest, OneBorderSideFollowsTheRoundCorner) {
    const Frame frame = paint(
        "<div style='position:absolute;left:0;top:0;width:60px;height:60px;border-left:4px solid #ff0000;"
        "border-radius:20px'></div>");
    EXPECT_EQ(frame.at(1, 30), kRed);
    EXPECT_EQ(frame.at(0, 0), kTransparent) << "cut off by the radius";
    EXPECT_EQ(frame.at(30, 1), kTransparent) << "there is no top border";
}

TEST_F(PaintTest, BordersOfDifferentColoursMeetOnTheDiagonal) {
    const Frame frame = paint(
        "<div style='position:absolute;left:0;top:0;width:40px;height:40px;border:10px solid #ff0000;"
        "border-left-color:#0000ff'></div>");
    EXPECT_EQ(frame.at(30, 3), kRed);
    EXPECT_EQ(frame.at(3, 30), kBlue);
    EXPECT_EQ(frame.at(8, 3), kRed) << "above the diagonal";
    EXPECT_EQ(frame.at(3, 8), kBlue) << "below the diagonal";
}

TEST_F(PaintTest, ATriangleIsMadeOfBorders) {
    const Frame frame = paint(
        "<style>div { position: absolute; top: 0; border: 0 solid transparent }</style>"
        "<div style='left:0;border-width:0 10px 40px;border-bottom-color:#ff0000'></div>"
        "<div style='left:30px;border-width:10px 0 10px 30px;border-left-color:#0000ff'></div>"
        "<div style='left:70px;border-width:4px 10px 36px;border-color:#0000ff transparent #ff0000'></div>");
    EXPECT_EQ(frame.at(10, 8), kRed) << "up to the tip";
    EXPECT_EQ(frame.at(10, 36), kRed);
    EXPECT_EQ(frame.at(2, 38), kRed);
    EXPECT_EQ(frame.at(3, 20), kTransparent);
    EXPECT_EQ(frame.at(16, 20), kTransparent);
    EXPECT_EQ(frame.at(52, 10), kBlue) << "the same to the right";
    EXPECT_EQ(frame.at(52, 4), kTransparent);
    EXPECT_EQ(frame.at(80, 1), kBlue) << "two that touch";
    EXPECT_EQ(frame.at(80, 12), kRed);
}

TEST_F(PaintTest, AnInlineElementHasABackgroundAndABorder) {
    const Frame frame = paint(
        "<div style='position:absolute;left:10px;top:10px;width:180px;font-size:20px;line-height:20px'>"
        "<span style='background:#0000ff;color:#0000ff;padding:0 10px;border-left:5px solid #ff0000'>x</span></div>");
    EXPECT_EQ(frame.at(12, 20), kRed);
    EXPECT_EQ(frame.at(20, 20), kBlue) << "the padding";
}

TEST_F(PaintTest, TheBodyBackgroundFillsTheView) {
    const Frame frame = paint("<style>body{height:auto;background:#ff0000}</style><div style='height:10px'></div>");
    EXPECT_EQ(frame.at(100, 5), kRed);
    EXPECT_EQ(frame.at(199, 119), kRed);
}

TEST_F(PaintTest, TranslateInPercentIsRelativeToTheBox) {
    const Frame frame = paint(
        "<div style='position:absolute;left:100px;top:60px;width:40px;height:20px;background:#ff0000;"
        "transform:translate(-50%,-50%)'></div>");
    EXPECT_EQ(frame.at(81, 51), kRed);
    EXPECT_EQ(frame.at(118, 68), kRed);
    EXPECT_EQ(frame.at(121, 60), kTransparent);
    EXPECT_EQ(frame.at(78, 60), kTransparent);
}

TEST_F(PaintTest, RemIsTheRootFontSizeInEveryProperty) {
    // The radius used to be 1rem = 60px here, which turned the box into a circle.
    const Frame frame = paint(
        "<style>html{font-size:10px}</style>"
        "<div style='position:absolute;left:0;top:0;width:100px;height:100px;font-size:60px;border-radius:1rem;"
        "background:#ff0000'></div>");
    EXPECT_EQ(frame.at(0, 0), kTransparent);
    EXPECT_EQ(frame.at(5, 5), kRed);
}

TEST_F(PaintTest, ASpaceBetweenInlineElementsIsKept) {
    // Two boxes without any text, so the gap is the space and nothing else.
    const std::string box = "<span style=\"display:inline-block;width:20px;height:20px;background:#ff0000\"></span>";
    const auto redEnd = [](const Frame& frame) {
        uint32_t end = 0;
        for (uint32_t x = 0; x < 200; ++x) {
            end = frame.at(x, 10) == kRed ? x + 1 : end;
        }
        return end;
    };
    const std::string open = "<div style=\"font-size:20px;line-height:20px\">";
    EXPECT_EQ(redEnd(paint(open + box + box + "</div>")), 40u);
    const uint32_t apart = redEnd(paint(open + box + "\n  " + box + "</div>"));
    EXPECT_GT(apart, 42u);
    EXPECT_LT(apart, 55u);
    EXPECT_EQ(redEnd(paint(open + " " + box + " </div>")), 20u) << "the line does not start with a space";
    EXPECT_EQ(redEnd(paint(open + box + " <b> </b> " + box + "</div>")), apart) << "several spaces are one";
}

TEST_F(PaintTest, ZIndexReachesOutOfAPositionedParent) {
    const std::string page = R"html(<style>
        .card { position: relative; width: 100px; height: 40px; background: #0000ff }
        .tip { position: absolute; left: 10px; top: 20px; width: 40px; height: 40px; background: #ff0000; z-index: 5 }
      </style><div class="card"><div><div class="tip" id="tip"></div></div></div>
      <div class="card"><p style="position:relative;margin:0;width:100px;height:40px;background:#008000"></p></div>)html";
    const Frame frame = paint(page);
    EXPECT_EQ(frame.at(20, 30), kRed);
    EXPECT_EQ(frame.at(20, 50), kRed) << "over the next card and what is in it";
    EXPECT_EQ(frame.at(80, 50), kGreen);
}

TEST_F(PaintTest, WhatIsBetweenStillClipsAndScrolls) {
    const Frame frame = paint(R"html(<div id="list" style="width:100px;height:40px;overflow:auto">
        <div style="position:relative;height:200px"><i style="display:block;position:absolute;z-index:3;left:0;top:30px;
             width:50px;height:60px;background:#ff0000"></i></div></div>
        <script>document.getElementById('list').scrollTop = 20;</script>)html");
    EXPECT_EQ(frame.at(20, 5), kTransparent);
    EXPECT_EQ(frame.at(20, 15), kRed) << "scrolled up by 20 pixels";
    EXPECT_EQ(frame.at(20, 45), kTransparent) << "clipped by the list";
}

TEST_F(PaintTest, TextIsPaintedWhereTheLayoutPutsIt) {
    const std::string open = "<div style='position:absolute;left:0;top:0;width:200px;font-size:20px;";
    const Frame spaced = paint(open + "letter-spacing:60px'>HH</div>");
    EXPECT_GT(spaced.inkIn(0, 0, 10, 40, kTransparent), 0u) << "nothing in front of the first letter";
    const Frame high = paint(open + "line-height:100px'>H</div>");
    EXPECT_EQ(high.inkIn(0, 0, 200, 38, kTransparent), 0u);
    EXPECT_GT(high.inkIn(0, 40, 200, 20, kTransparent), 0u) << "in the middle of the line";
    EXPECT_EQ(high.inkIn(0, 62, 200, 38, kTransparent), 0u);
}

// --- inline elements that are painted apart from their text ---------------------------

namespace {

// 20 pixels of a line.
const std::string kGap = "<i style='display:inline-block;width:20px;height:10px'></i>";

// A text on a red ground that is positioned: what stays in the text is under it.
std::string overRed(const std::string& text) {
    return "<div style='position:absolute;inset:0;background:#ff0000'></div>"
           "<div style='font-size:20px;line-height:30px'>" +
           text + "</div>";
}

} // namespace

TEST_F(PaintTest, APositionedInlineElementIsOverWhatComesBeforeIt) {
    const std::string blue = "background:#0000ff;padding:0 10px";
    EXPECT_EQ(paint(overRed("<span style='" + blue + "'>x</span>")).at(5, 15), kRed) << "in the flow, as in a browser";
    EXPECT_EQ(paint(overRed("<span style='position:relative;" + blue + "'>x</span>")).at(5, 15), kBlue);
    EXPECT_EQ(paint(overRed("<span style='opacity:0.99;background:#00f;padding:0 10px'>x</span>")).at(5, 15).r, 3)
        << "a stacking context";
    // With letters and what is in it.
    const Frame frame = paint(overRed("<b>under</b> <span style='position:relative;color:#fff'>over<i style='display:"
                                      "inline-block;width:20px;height:10px;background:#008000'></i></span>"));
    EXPECT_GT(frame.inkIn(0, 0, 200, 30, kRed), 60u);
    uint32_t green = 0;
    for (uint32_t x = 0; x < 200; ++x) {
        green += frame.at(x, 16) == kGreen ? 1 : 0;
    }
    EXPECT_EQ(green, 20u);
    EXPECT_EQ(paint(overRed("<b>under</b>")).inkIn(0, 0, 200, 30, kRed), 0u);
}

TEST_F(PaintTest, ZIndexOrdersInlineElements) {
    const auto at = [this](const std::string& first, const std::string& second) {
        // The second one is moved over the first.
        return paint("<div style='position:relative;z-index:0;font-size:20px;line-height:30px'>"
                     "<span style='position:relative;background:#ff0000;" +
                     first + "'>" + kGap + "</span><span style='position:relative;left:-20px;background:#0000ff;" +
                     second + "'>" + kGap + "</span></div>")
            .at(10, 15);
    };
    EXPECT_EQ(at("", ""), kBlue);
    EXPECT_EQ(at("z-index:1", ""), kRed);
    EXPECT_EQ(at("z-index:1", "z-index:2"), kBlue);
    EXPECT_EQ(at("", "z-index:-1"), kRed);
}

TEST_F(PaintTest, OpacityCoversAnInlineElementAsOnePicture) {
    const Frame frame =
        paint("<div style='position:absolute;inset:0;background:#ffffff;font-size:20px;line-height:30px'>"
              "<span style='opacity:0.5;background:#ff0000;padding:0 20px'><i style='display:inline-block;"
              "width:20px;height:10px;background:#0000ff'></i></span></div>");
    const auto isNear = [](const Pixel& pixel, int r, int g, int b) {
        return std::abs(pixel.r - r) < 3 && std::abs(pixel.g - g) < 3 && std::abs(pixel.b - b) < 3;
    };
    EXPECT_TRUE(isNear(frame.at(10, 15), 255, 128, 128)) << frame.at(10, 15);
    EXPECT_TRUE(isNear(frame.at(30, 17), 128, 128, 255)) << frame.at(30, 17) << ": the ground does not shine through";
}

TEST_F(PaintTest, TheSameLettersInAndOutOfTheText) {
    // The part of a paragraph is painted another way than the whole of it.
    const std::string open = "<div style='width:180px;font-size:17px;text-shadow:2px 3px 2px #ff0000'>office <u style='"
                             "text-decoration:underline;";
    const std::string close = "'>affine <b>fjord</b> gq</u> jumps over <i>the</i> lines</div>";
    std::vector<uint32_t> plain;
    for (const char* style : {"", "position:relative"}) {
        const Frame frame = paint(open + style + close);
        std::vector<uint32_t> pixels;
        for (uint32_t y = 0; y < 120; ++y) {
            for (uint32_t x = 0; x < 200; ++x) {
                const Pixel pixel = frame.at(x, y);
                pixels.push_back((uint32_t{pixel.r} << 24) | (uint32_t{pixel.g} << 16) | (uint32_t{pixel.b} << 8) |
                                 pixel.a);
            }
        }
        if (plain.empty()) {
            plain = pixels;
            continue;
        }
        size_t others = 0;
        for (size_t i = 0; i < pixels.size(); ++i) {
            others += pixels[i] != plain[i] ? 1 : 0;
        }
        // Where the shadow of one part lies on the letters of the next.
        EXPECT_LT(others, 60u);
    }
}

TEST_F(PaintTest, InsetsMoveAnInlineElementAndNotTheTextAroundIt) {
    const std::string open = "<div style='font-size:20px;line-height:30px'><span style='background:#0000ff;";
    const std::string close = "'>" + kGap + "</span><span style='background:#ff0000'>" + kGap + "</span></div>";
    for (const char* moved : {"left:50px;top:40px", "right:-50px;bottom:-40px"}) {
        const Frame frame = paint(open + "position:relative;" + moved + close);
        EXPECT_EQ(frame.at(10, 15), kTransparent) << moved;
        EXPECT_EQ(frame.at(30, 15), kRed) << moved << ": it keeps its room";
        EXPECT_EQ(frame.at(60, 55), kBlue) << moved;
    }
    EXPECT_EQ(paint(open + "left:50px" + close).at(10, 15), kBlue) << "it is not positioned";
}

TEST_F(PaintTest, ATransformDoesNothingToAnInlineElement) {
    const std::string open = "<div style='font-size:20px;line-height:30px'><span style='background:#0000ff;";
    const std::string close = "'>" + kGap + "</span></div>";
    EXPECT_EQ(paint(open + "transform:translate(50px,40px)" + close).at(10, 15), kBlue) << "as in a browser";
    const Frame frame = paint(open + "position:relative;transform:translate(50px,40px)" + close);
    EXPECT_EQ(frame.at(10, 15), kBlue);
    EXPECT_EQ(frame.at(60, 55), kTransparent);
}

TEST_F(PaintTest, VisibilityCountsForEachInlineElement) {
    const std::string open = "<div style='font-size:20px;line-height:30px;";
    const Frame hidden = paint(open + "'><span style='visibility:hidden;text-decoration:underline;text-shadow:1px 1px "
                                      "#f00'>hidden</span></div>");
    EXPECT_EQ(hidden.inkIn(0, 0, 200, 30, kTransparent), 0u);
    const Frame shown = paint(open + "visibility:hidden'>hidden <b style='visibility:visible'>x</b></div>");
    EXPECT_EQ(shown.inkIn(0, 0, 40, 30, kTransparent), 0u);
    EXPECT_GT(shown.inkIn(40, 0, 100, 30, kTransparent), 0u);
}

TEST_F(PaintTest, TheLineUnderATextStopsAtABoxInIt) {
    const std::string open = "<div style='font-size:20px;line-height:30px;text-decoration:underline'>";
    const std::string gap = "<i style='display:inline-block;width:100px;height:10px'></i>";
    for (const std::string& line : {open + gap + "x</div>", open + gap + "x<b style='visibility:hidden'>y</b></div>"}) {
        const Frame frame = paint(line);
        EXPECT_EQ(frame.inkIn(0, 0, 98, 30, kTransparent), 0u);
        EXPECT_GT(frame.inkIn(100, 0, 20, 30, kTransparent), 0u);
    }
}
