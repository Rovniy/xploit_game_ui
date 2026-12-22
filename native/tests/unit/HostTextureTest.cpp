// Textures of the host in a page: <img src="unity:name"> and url(unity:name), drawn
// with the contents of the moment by the software provider. The D3D12 side of it is
// in D3D12ProviderTest.

#include "core/HostTexture.h"
#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Rgba = std::array<uint8_t, 4>;

constexpr Rgba kNothing{0, 0, 0, 0};
constexpr Rgba kRed{255, 0, 0, 255};
constexpr Rgba kGreen{0, 255, 0, 255};
constexpr Rgba kBlue{0, 0, 255, 255};
constexpr Rgba kWhite{255, 255, 255, 255};
constexpr uint32_t kSize = 64;

class HostTextureTest : public ::testing::Test {
protected:
    void SetUp() override {
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();
        view_ = createView();
    }

    void TearDown() override { xgu_views_destroy_all(); }

    static xgu_view_id createView() {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = kSize;
        desc.height = kSize;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "host-texture-test";
        return xgu_view_create(&desc);
    }

    // The page without margins and gaps between its elements.
    static void load(xgu_view_id view, const std::string& body) {
        const std::string html = "<style>html,body{margin:0} img,div{display:block}</style>" + body;
        ASSERT_EQ(xgu_view_load_html(view, html.c_str(), nullptr), XGU_OK);
    }
    void load(const std::string& body) { load(view_, body); }

    void tick() { xgu_tick(time_ += 1.0 / 60.0); }

    // `rows` from the top, one colour each, as a person would describe the picture.
    static void fill(xgu_texture_id texture, uint32_t width, const std::vector<Rgba>& rows) {
        std::vector<uint8_t> pixels;
        for (auto row = rows.rbegin(); row != rows.rend(); ++row) {
            for (uint32_t x = 0; x < width; ++x) {
                pixels.insert(pixels.end(), row->begin(), row->end());
            }
        }
        ASSERT_EQ(xgu_texture_set_pixels(texture, pixels.data(), static_cast<uint32_t>(pixels.size())), XGU_OK);
    }

    static xgu_texture_id solid(uint32_t width, uint32_t height, const Rgba& colour) {
        const xgu_texture_id texture = xgu_texture_create(width, height);
        fill(texture, width, std::vector<Rgba>(height, colour));
        return texture;
    }

    void read(xgu_view_id view) {
        const void* data = nullptr;
        uint32_t size = 0;
        if (xgu_view_acquire_pixels(view, &data, &size, nullptr, nullptr, nullptr)) {
            pixels_[view].assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
            xgu_view_release_pixels(view);
        }
    }

    // From the top left corner of the newest frame.
    Rgba pixel(uint32_t x, uint32_t y, xgu_view_id view = XGU_INVALID_VIEW) {
        view = view == XGU_INVALID_VIEW ? view_ : view;
        read(view);
        Rgba out{};
        const std::vector<uint8_t>& pixels = pixels_[view];
        if (pixels.size() == size_t{kSize} * kSize * 4) {
            std::memcpy(out.data(), &pixels[((kSize - 1 - y) * size_t{kSize} + x) * 4], 4);
        }
        return out;
    }

    uint64_t recordedFrames() const {
        xgu_frame_stats stats{};
        stats.struct_size = sizeof(stats);
        EXPECT_TRUE(xgu_view_get_stats(view_, &stats));
        return stats.frames_published;
    }

    std::string request() const {
        const char* name = nullptr;
        return xgu_view_poll_texture_request(view_, &name) ? name : "";
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    std::unordered_map<xgu_view_id, std::vector<uint8_t>> pixels_;
    double time_ = 0.0;
};

} // namespace

TEST(HostTextureNames, OnlyTheUnitySchemeNamesATexture) {
    using xgu::HostTextureNames;
    EXPECT_EQ(HostTextureNames::nameIn("unity:minimap"), "minimap");
    EXPECT_EQ(HostTextureNames::nameIn("unity://minimap"), "minimap");
    EXPECT_EQ(HostTextureNames::nameIn(" Unity:icons/sword.png\n"), "icons/sword.png");
    EXPECT_EQ(HostTextureNames::nameIn("unity:Health%20Bar"), "Health Bar");
    EXPECT_EQ(HostTextureNames::nameIn("unity:50% off"), "50% off");
    for (const char* other :
         {"", "  ", "unity", "unity:", "minimap", "unity/minimap.png", "img/unity:x", "data:unity:x"}) {
        EXPECT_FALSE(HostTextureNames::nameIn(other)) << other;
    }
}

TEST_F(HostTextureTest, AnImageShowsTheTextureUpright) {
    const xgu_texture_id texture = xgu_texture_create(4, 4);
    ASSERT_NE(texture, XGU_INVALID_TEXTURE);
    fill(texture, 4, {kRed, kRed, kBlue, kBlue});
    ASSERT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_OK);
    load("<img src='unity:map' style='width:40px;height:40px'>");
    EXPECT_EQ(pixel(20, 5), kRed);
    EXPECT_EQ(pixel(20, 35), kBlue);
    EXPECT_EQ(pixel(50, 5), kNothing);
    EXPECT_EQ(xgu_view_shows_texture(view_, texture), 1);
}

TEST_F(HostTextureTest, NewContentsAreDrawnWithoutRecordingThePage) {
    const xgu_texture_id texture = solid(8, 8, kRed);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_OK);
    load("<img src='unity:map' style='width:40px;height:40px'>"
         "<div style='position:absolute;left:10px;top:10px;width:10px;height:10px;background:#0000ff'></div>"
         "<div style='width:20px;height:10px;background:#00ff00'></div>");
    ASSERT_EQ(pixel(30, 30), kRed);
    const uint64_t recorded = recordedFrames();

    fill(texture, 8, std::vector<Rgba>(8, kWhite));
    EXPECT_EQ(pixel(30, 30), kWhite);
    EXPECT_EQ(pixel(15, 15), kBlue) << "what lies on the picture is still on it";
    EXPECT_EQ(pixel(5, 45), kGreen);
    EXPECT_EQ(pixel(60, 60), kNothing);
    EXPECT_EQ(recordedFrames(), recorded);

    tick();
    EXPECT_EQ(recordedFrames(), recorded) << "the page itself has nothing to do";
}

TEST_F(HostTextureTest, TheSizeOfTheTextureIsTheSizeOfTheImage) {
    load("<img id=i src='unity:map'><div style='width:10px;height:10px;background:#00ff00'></div>");
    EXPECT_EQ(pixel(5, 5), kGreen) << "no texture yet, so the image takes no room";

    ASSERT_EQ(xgu_view_set_texture(view_, "map", solid(30, 20, kRed)), XGU_OK);
    tick();
    EXPECT_EQ(pixel(29, 19), kRed);
    EXPECT_EQ(pixel(31, 5), kNothing);
    EXPECT_EQ(pixel(5, 25), kGreen);

    ASSERT_EQ(xgu_view_set_texture(view_, "map", solid(10, 40, kBlue)), XGU_OK);
    tick();
    EXPECT_EQ(pixel(5, 35), kBlue);
    EXPECT_EQ(pixel(15, 5), kNothing);
    EXPECT_EQ(pixel(5, 45), kGreen);

    ASSERT_EQ(xgu_view_set_texture(view_, "map", XGU_INVALID_TEXTURE), XGU_OK);
    tick();
    EXPECT_EQ(pixel(5, 5), kGreen);
    EXPECT_EQ(pixel(5, 25), kNothing);
}

TEST_F(HostTextureTest, OneAttributeKeepsTheProportions) {
    ASSERT_EQ(xgu_view_set_texture(view_, "map", solid(10, 5, kRed)), XGU_OK);
    load("<img src='unity:map' width=40>");
    EXPECT_EQ(pixel(39, 19), kRed);
    EXPECT_EQ(pixel(39, 21), kNothing);
}

TEST_F(HostTextureTest, AScriptCanChooseTheTexture) {
    ASSERT_EQ(xgu_view_set_texture(view_, "portraits/ann", solid(8, 8, kRed)), XGU_OK);
    ASSERT_EQ(xgu_view_set_texture(view_, "portraits/bob", solid(8, 8, kBlue)), XGU_OK);
    load("<img id=i width=20 height=20>");
    EXPECT_EQ(pixel(10, 10), kNothing);
    for (const auto& [name, colour] : {std::pair{"ann", kRed}, std::pair{"bob", kBlue}}) {
        const std::string script = "document.getElementById('i').src = 'unity:portraits/" + std::string(name) + "'";
        ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK);
        tick();
        EXPECT_EQ(pixel(10, 10), colour) << name;
    }
}

TEST_F(HostTextureTest, ABackgroundShowsTheTexture) {
    const xgu_texture_id texture = xgu_texture_create(10, 10);
    fill(texture, 10, {kRed, kRed, kRed, kRed, kRed, kBlue, kBlue, kBlue, kBlue, kBlue});
    ASSERT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_OK);
    load("<div style='width:40px;height:20px;background:url(unity:map)'></div>"
         "<div style='width:20px;height:20px;background:url(\"unity:map\") no-repeat;background-size:cover'></div>");
    // Repeated: 10 px high tiles.
    EXPECT_EQ(pixel(35, 2), kRed);
    EXPECT_EQ(pixel(35, 7), kBlue);
    EXPECT_EQ(pixel(35, 12), kRed);
    EXPECT_EQ(pixel(45, 2), kNothing);
    // Stretched once to 20 px.
    EXPECT_EQ(pixel(10, 24), kRed);
    EXPECT_EQ(pixel(10, 36), kBlue);

    fill(texture, 10, std::vector<Rgba>(10, kGreen));
    EXPECT_EQ(pixel(35, 2), kGreen);
    EXPECT_EQ(pixel(10, 36), kGreen);

    ASSERT_EQ(xgu_view_set_texture(view_, "map", solid(10, 10, kWhite)), XGU_OK);
    tick();
    EXPECT_EQ(pixel(35, 2), kWhite);
    EXPECT_EQ(pixel(10, 36), kWhite);
}

TEST_F(HostTextureTest, ABoxOfAPseudoElementShowsATextureThatComesLater) {
    load("<style>p { margin: 0 } p::before, p::after { content: ''; display: block; width: 20px; height: 20px }"
         "p::before { background: url(unity:map) }"
         "p::after { background: #ffffff; mask: url(unity:map) }</style><p></p>");
    EXPECT_EQ(pixel(10, 10), kNothing);
    EXPECT_EQ(pixel(10, 30), kNothing);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", solid(20, 20, kRed)), XGU_OK);
    tick();
    EXPECT_EQ(pixel(10, 10), kRed);
    EXPECT_EQ(pixel(10, 30), kWhite);
}

TEST_F(HostTextureTest, ItIsClippedAndBlendedLikeAnyImage) {
    ASSERT_EQ(xgu_view_set_texture(view_, "map", solid(8, 8, kWhite)), XGU_OK);
    load("<img src='unity:map' style='width:40px;height:40px;border-radius:50%'>"
         "<div style='opacity:0.5'><img src='unity:map' style='width:20px;height:20px'></div>");
    EXPECT_EQ(pixel(1, 1), kNothing);
    EXPECT_EQ(pixel(20, 20), kWhite);
    EXPECT_NEAR(pixel(10, 50)[3], 128, 1);
}

TEST_F(HostTextureTest, ASmallImageAveragesTheTexture) {
    std::vector<Rgba> rows;
    for (int i = 0; i < 64; ++i) {
        rows.push_back(i % 2 ? kWhite : Rgba{0, 0, 0, 255});
    }
    const xgu_texture_id texture = xgu_texture_create(64, 64);
    fill(texture, 64, rows);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_OK);
    load("<img src='unity:map' width=8 height=8>");
    for (uint32_t y = 1; y < 7; ++y) {
        EXPECT_NEAR(pixel(4, y)[0], 128, 3) << y;
    }
}

TEST_F(HostTextureTest, OnlyWhatIsOnTheScreenCountsAsShown) {
    const xgu_texture_id texture = solid(8, 8, kRed);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_OK);
    load("<div id=menu style='display:none'><img src='unity:map'></div>"
         "<div style='position:absolute;left:0;top:200px'><img src='unity:map'></div>");
    EXPECT_EQ(xgu_view_shows_texture(view_, texture), 0);
    ASSERT_EQ(xgu_view_execute_js(view_, "document.getElementById('menu').style.display = 'block'", nullptr), XGU_OK);
    tick();
    EXPECT_EQ(xgu_view_shows_texture(view_, texture), 1);
    ASSERT_EQ(xgu_view_execute_js(view_, "document.getElementById('menu').style.opacity = '0'", nullptr), XGU_OK);
    tick();
    EXPECT_EQ(xgu_view_shows_texture(view_, texture), 0);
}

TEST_F(HostTextureTest, APageAsksForTheNamesItLacks) {
    ASSERT_EQ(xgu_view_set_texture(view_, "known", solid(8, 8, kRed)), XGU_OK);
    const char* page = "<img src='unity:known'><img src='unity:items/sword' width=10 height=10>"
                       "<div style='width:10px;height:10px;background:url(unity:frame)'></div>"
                       "<img src='unity:items/sword'><div style='display:none'><img src='unity:hidden'></div>";
    load(page);
    tick();
    EXPECT_EQ(request(), "items/sword");
    EXPECT_EQ(request(), "frame");
    EXPECT_EQ(request(), "") << "once each, and only what is shown";

    ASSERT_EQ(xgu_view_set_texture(view_, "frame", solid(8, 8, kGreen)), XGU_OK);
    tick();
    EXPECT_EQ(pixel(5, 25), kGreen);
    EXPECT_EQ(request(), "");

    load(page); // a new document asks again
    ASSERT_EQ(xgu_view_set_texture(view_, "items/sword", solid(8, 8, kBlue)), XGU_OK);
    EXPECT_EQ(request(), "") << "it has got its texture in the meantime";

    ASSERT_EQ(xgu_view_set_texture(view_, "items/sword", XGU_INVALID_TEXTURE), XGU_OK);
    tick();
    EXPECT_EQ(request(), "") << "taken away on purpose";
}

TEST_F(HostTextureTest, ViewsShareATexture) {
    const xgu_view_id other = createView();
    const xgu_texture_id texture = solid(8, 8, kRed);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_OK);
    ASSERT_EQ(xgu_view_set_texture(other, "radar", texture), XGU_OK);
    load("<img src='unity:map' width=20 height=20>");
    load(other, "<img src='unity:radar' width=40 height=40>");
    EXPECT_EQ(pixel(10, 10), kRed);
    EXPECT_EQ(pixel(30, 30, other), kRed);
    fill(texture, 8, std::vector<Rgba>(8, kBlue));
    EXPECT_EQ(pixel(10, 10), kBlue);
    EXPECT_EQ(pixel(30, 30), kNothing);
    EXPECT_EQ(pixel(30, 30, other), kBlue);
}

TEST_F(HostTextureTest, APageKeepsADestroyedTexture) {
    const xgu_texture_id texture = solid(8, 8, kRed);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_OK);
    load("<img src='unity:map' width=20 height=20>");
    ASSERT_EQ(xgu_texture_destroy(texture), XGU_OK);
    ASSERT_EQ(xgu_view_repaint(view_), XGU_OK);
    EXPECT_EQ(pixel(10, 10), kRed);
    ASSERT_EQ(xgu_view_set_texture(view_, "map", XGU_INVALID_TEXTURE), XGU_OK);
    tick();
    EXPECT_EQ(pixel(10, 10), kNothing);
}

TEST_F(HostTextureTest, WrongArgumentsAreRefused) {
    EXPECT_EQ(xgu_texture_create(0, 8), XGU_INVALID_TEXTURE);
    EXPECT_EQ(xgu_texture_create(8, 20000), XGU_INVALID_TEXTURE);
    const xgu_texture_id texture = xgu_texture_create(8, 8);
    const std::vector<uint8_t> pixels(8 * 8 * 4);
    EXPECT_EQ(xgu_texture_set_pixels(texture, pixels.data(), 8 * 8), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_texture_set_pixels(texture, nullptr, 8 * 8 * 4), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_texture_get_native(texture), nullptr) << "there is no device";
    EXPECT_EQ(xgu_view_set_texture(view_, "", texture), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_set_texture(0x1234567800000001ull, "map", texture), XGU_ERR_INVALID_VIEW);
    EXPECT_EQ(xgu_texture_destroy(texture), XGU_OK);
    EXPECT_EQ(xgu_texture_destroy(texture), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_texture_set_pixels(texture, pixels.data(), 8 * 8 * 4), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_set_texture(view_, "map", texture), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_shows_texture(view_, texture), 0);
}
