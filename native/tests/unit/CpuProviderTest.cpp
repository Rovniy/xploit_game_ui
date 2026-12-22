// The software provider's two buffers: what the host borrowed stays readable and
// unchanged, and copying only the damage never leaves old pixels behind.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include "TestImages.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kSize = 40;
constexpr uint32_t kHalf = kSize / 2;

struct Colour {
    const char* css;
    std::array<uint8_t, 4> rgba;
};

constexpr Colour kColours[] = {
    {"#ff0000", {255, 0, 0, 255}},     {"#00ff00", {0, 255, 0, 255}},   {"#0000ff", {0, 0, 255, 255}},
    {"#ffffff", {255, 255, 255, 255}}, {"#ff00ff", {255, 0, 255, 255}},
};

// The colour of each of the four boxes, in reading order.
using Boxes = std::array<int, 4>;

class CpuProviderTest : public ::testing::Test {
protected:
    void SetUp() override {
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();

        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = kSize;
        desc.height = kSize;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "cpu-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);

        std::string html = "<style>html,body{margin:0} div{position:absolute;width:20px;height:20px;"
                           "background-color:#ff0000}</style>";
        for (int i = 0; i < 4; ++i) {
            html += "<div id=\"b" + std::to_string(i) + "\" style=\"left:" + std::to_string(i % 2 * 20) +
                    "px;top:" + std::to_string(i / 2 * 20) + "px\"></div>";
        }
        ASSERT_EQ(xgu_view_load_html(view_, html.c_str(), nullptr), XGU_OK);
    }

    void TearDown() override { xgu_views_destroy_all(); }

    // Recolours one box and draws the frame. Painting a box the colour it has
    // would change nothing, and then there is no frame, so it takes the next one.
    void paint(int box, int colour) {
        if (boxes_[static_cast<size_t>(box)] == colour) {
            colour = (colour + 1) % static_cast<int>(std::size(kColours));
        }
        const std::string script = "document.getElementById('b" + std::to_string(box) +
                                   "').style.backgroundColor = '" + kColours[colour].css + "';";
        ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK);
        xgu_tick(time_ += 1.0 / 60.0);
        boxes_[static_cast<size_t>(box)] = colour;
    }

    const uint8_t* acquire() {
        const void* data = nullptr;
        return xgu_view_acquire_pixels(view_, &data, nullptr, &width_, nullptr, nullptr)
                   ? static_cast<const uint8_t*>(data)
                   : nullptr;
    }

    // Every pixel of a kSize x kSize buffer, which is stored bottom-up.
    static int wrongPixels(const uint8_t* data, const Boxes& boxes) {
        int wrong = 0;
        for (uint32_t y = 0; y < kSize; ++y) {
            for (uint32_t x = 0; x < kSize; ++x) {
                const uint8_t* pixel = data + ((kSize - 1 - y) * kSize + x) * 4;
                const int box = boxes[(y / kHalf) * 2 + x / kHalf];
                wrong += std::equal(pixel, pixel + 4, kColours[box].rgba.begin()) ? 0 : 1;
            }
        }
        return wrong;
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    Boxes boxes_{};
    uint32_t width_ = 0;
    double time_ = 0.0;
};

} // namespace

TEST_F(CpuProviderTest, EveryFrameIsCompleteWhateverTheHostTakes) {
    for (int step = 0; step < 40; ++step) {
        paint((step * 3 + step / 5) % 4, (step * 2 + 1) % 5);
        if (step % 3 == 1) {
            continue; // this frame is never looked at, so both buffers fall behind
        }
        const uint8_t* pixels = acquire();
        ASSERT_NE(pixels, nullptr) << "step " << step;
        ASSERT_EQ(wrongPixels(pixels, boxes_), 0) << "step " << step;
        if (step % 4 == 0) { // a slow host: more frames come while it is reading
            const Boxes borrowed = boxes_;
            paint(step % 3, 2);
            paint(3, step % 5);
            ASSERT_EQ(wrongPixels(pixels, borrowed), 0) << "step " << step << ": what is borrowed must not change";
            xgu_view_release_pixels(view_);
            pixels = acquire();
            ASSERT_NE(pixels, nullptr) << "the release brings the newest frame";
            ASSERT_EQ(wrongPixels(pixels, boxes_), 0) << "step " << step;
        }
        xgu_view_release_pixels(view_);
    }
}

// A host that takes over only the damage has the whole picture all the same.
TEST_F(CpuProviderTest, TheDamageOfWhatIsBorrowedIsAllThatTheHostHasMissed) {
    std::array<int32_t, 32> rects{};
    EXPECT_EQ(xgu_view_pixels_damage(view_, rects.data(), 8), 0u) << "nothing is borrowed";
    std::vector<uint8_t> copy(kSize * kSize * 4);
    const auto takeOver = [&](const uint8_t* pixels) {
        uint32_t taken = 0;
        const uint32_t count = xgu_view_pixels_damage(view_, rects.data(), 8);
        for (uint32_t i = 0; i < std::min(count, 8u); ++i) {
            const int32_t* rect = &rects[i * 4];
            for (int32_t y = rect[1]; y < rect[1] + rect[3]; ++y) {
                const size_t start = (static_cast<size_t>(y) * kSize + static_cast<size_t>(rect[0])) * 4;
                std::copy_n(pixels + start, static_cast<size_t>(rect[2]) * 4, copy.data() + start);
            }
            taken += static_cast<uint32_t>(rect[2] * rect[3]);
        }
        return taken;
    };
    for (int step = 0; step < 60; ++step) {
        if (const uint8_t* pixels = acquire()) {
            const uint32_t taken = takeOver(pixels);
            ASSERT_EQ(wrongPixels(copy.data(), boxes_), 0) << "step " << step;
            if (step == 0) {
                EXPECT_EQ(taken, kSize * kSize);
            } else if (step % 5 == 1 && step % 4 != 1) { // one frame since the last time
                EXPECT_LE(taken, (kHalf + 2) * (kHalf + 2)) << "step " << step << ": one box has changed";
            }
            if (step % 4 == 0) { // more frames come while the host is reading
                paint(step % 4, step % 5);
                paint(3, (step + 1) % 5);
            }
            xgu_view_release_pixels(view_);
        }
        for (int frames = step % 5 == 0 ? 1 : step % 3; frames > 0; --frames) {
            paint((step + frames * 3) % 4, (step * 2 + frames) % 5);
        }
    }
}

TEST_F(CpuProviderTest, TheHostGetsTheOrderOfColoursThatItAskedFor) {
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = 8;
    desc.height = 8;
    desc.device_pixel_ratio = 1.0f;
    desc.format = XGU_FORMAT_BGRA8;
    desc.provider = XGU_PROVIDER_CPU;
    const xgu_view_id view = xgu_view_create(&desc);
    ASSERT_EQ(xgu_view_load_html(view, "<body style='background:#ff8000'></body>", nullptr), XGU_OK);
    const void* data = nullptr;
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &data, nullptr, nullptr, nullptr, nullptr));
    const std::array<uint8_t, 4> bgra{0, 0x80, 0xFF, 0xFF};
    EXPECT_TRUE(std::equal(bgra.begin(), bgra.end(), static_cast<const uint8_t*>(data)));
    xgu_view_release_pixels(view);
}

TEST_F(CpuProviderTest, SeveralThreadsDrawTheSamePicture) {
    constexpr uint32_t kLarge = 700;
    std::string html = "<style>html,body{margin:0;background:linear-gradient(#204060,#602040)}"
                       "div{float:left;width:80px;height:60px;margin:5px;background:#ffffff40;color:#fff;"
                       "box-shadow:2px 3px 6px #000}div:nth-child(5n){filter:blur(2px)}"
                       "div:nth-child(7n){backdrop-filter:invert(1);height:200px}</style>";
    for (int i = 0; i < 60; ++i) {
        html += "<div>item " + std::to_string(i) + "</div>";
    }
    std::vector<uint8_t> drawn[2];
    for (int i = 0; i < 2; ++i) {
        xgu::Runtime::instance().render().setRasterThreads(i == 0 ? 1 : 4);
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = kLarge;
        desc.height = kLarge;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        const xgu_view_id view = xgu_view_create(&desc);
        ASSERT_EQ(xgu_view_load_html(view, html.c_str(), nullptr), XGU_OK);
        const void* data = nullptr;
        uint32_t size = 0;
        ASSERT_TRUE(xgu_view_acquire_pixels(view, &data, &size, nullptr, nullptr, nullptr));
        drawn[i].assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        xgu_view_release_pixels(view);
        xgu_view_destroy(view);
    }
    xgu::Runtime::instance().render().setRasterThreads(1);
    ASSERT_EQ(drawn[0].size(), drawn[1].size());
    int furthest = 0;
    for (size_t i = 0; i < drawn[0].size(); ++i) {
        furthest = std::max(furthest, std::abs(drawn[0][i] - drawn[1][i]));
    }
    EXPECT_LE(furthest, 6) << "a blur is rounded differently in a band";
}

TEST_F(CpuProviderTest, BorrowedPixelsOutliveAResize) {
    const uint8_t* pixels = acquire();
    ASSERT_NE(pixels, nullptr);
    const Boxes borrowed = boxes_;
    for (const uint32_t size : {64u, 128u, 16u}) {
        ASSERT_EQ(xgu_view_resize(view_, size, size, 1.0f), XGU_OK);
        xgu_tick(time_ += 1.0 / 60.0);
        // What the allocator hands out next would land on freed pixels.
        std::vector<std::vector<uint8_t>> churn(16, std::vector<uint8_t>(kSize * kSize * 4, 0x5A));
        ASSERT_EQ(wrongPixels(pixels, borrowed), 0);
        EXPECT_EQ(acquire(), nullptr) << "one at a time";
    }
    xgu_view_release_pixels(view_);
    ASSERT_NE(acquire(), nullptr);
    EXPECT_EQ(width_, 16u);
    xgu_view_release_pixels(view_);
}

TEST_F(CpuProviderTest, AFrameThatThrowsLeavesTheNextOneTheRightWayUp) {
    xgu::Runtime::instance().views().withView(view_, [](xgu::View& view) {
        view.mailbox().publish(xgu::test::frameThatThrows(kSize, kSize));
        EXPECT_FALSE(xgu::Runtime::instance().render().paintIfCpu(view));
    });
    paint(0, 1);
    paint(3, 2);
    const uint8_t* pixels = acquire();
    ASSERT_NE(pixels, nullptr);
    EXPECT_EQ(wrongPixels(pixels, boxes_), 0);
    xgu_view_release_pixels(view_);
}
