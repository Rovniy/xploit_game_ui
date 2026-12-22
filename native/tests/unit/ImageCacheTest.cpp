#include "core/AssetLoader.h"
#include "core/Runtime.h"
#include "paint/ImageCache.h"
#include "render/RenderSystem.h"

#include "TestDirectory.h"
#include "TestImages.h"

#include <xploit_game_ui/xgu.h>

#include <include/core/SkBitmap.h>
#include <include/core/SkStream.h>
#include <include/encode/SkPngEncoder.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using xgu::paint::ImageCache;

namespace {

class ImageCacheTest : public ::testing::Test {
protected:
    void SetUp() override {
        directory_ = xgu::test::testDirectory("xgu_image_cache_test");
        for (const char* root : {"a", "b"}) {
            std::filesystem::create_directories(directory_ / root);
        }
        a_ = std::make_unique<xgu::FileAssetLoader>(rootOf("a"));
        b_ = std::make_unique<xgu::FileAssetLoader>(rootOf("b"));
        cache().clear();
    }

    void TearDown() override {
        cache().setBudget(ImageCache::kDefaultBudgetBytes);
        cache().clear();
        xgu::test::removeTestDirectory(directory_);
    }

    static ImageCache& cache() { return ImageCache::instance(); }
    std::string rootOf(const char* name) const { return (directory_ / name).string(); }

    void writeImage(const std::string& relative, SkColor colour, int size = 64) {
        SkBitmap bitmap;
        bitmap.allocPixels(SkImageInfo::MakeN32Premul(size, size));
        bitmap.eraseColor(colour);
        SkFILEWStream stream((directory_ / relative).string().c_str());
        ASSERT_TRUE(stream.isValid());
        ASSERT_TRUE(SkPngEncoder::Encode(&stream, bitmap.pixmap(), SkPngEncoder::Options{}));
    }

    static SkColor colourOf(const sk_sp<SkImage>& image) {
        SkColor4f pixel{};
        const SkImageInfo info = SkImageInfo::Make(1, 1, kRGBA_F32_SkColorType, kUnpremul_SkAlphaType);
        if (!image || !image->readPixels(nullptr, info, &pixel, sizeof(pixel), 0, 0)) {
            return SK_ColorTRANSPARENT;
        }
        return pixel.toSkColor();
    }

    std::filesystem::path directory_;
    std::unique_ptr<xgu::FileAssetLoader> a_;
    std::unique_ptr<xgu::FileAssetLoader> b_;
};

} // namespace

TEST_F(ImageCacheTest, TheSamePathUnderAnotherRootIsAnotherImage) {
    writeImage("a/icon.png", SK_ColorRED);
    writeImage("b/icon.png", SK_ColorBLUE);
    EXPECT_EQ(colourOf(cache().get(*a_, "", "icon.png")), SK_ColorRED);
    EXPECT_EQ(colourOf(cache().get(*b_, "", "icon.png")), SK_ColorBLUE);
    EXPECT_EQ(cache().size(), 2u);
}

TEST_F(ImageCacheTest, ImagesCarryMipmaps) {
    writeImage("a/icon.png", SK_ColorRED);
    const sk_sp<SkImage> image = cache().get(*a_, "", "icon.png");
    ASSERT_TRUE(image);
    EXPECT_TRUE(image->hasMipmaps());
    EXPECT_EQ(cache().get(*a_, "", "icon.png"), image);
}

TEST_F(ImageCacheTest, TheLeastRecentlyUsedGoesWhenTheBudgetIsSpent) {
    for (const char* name : {"a/1.png", "a/2.png", "a/3.png"}) {
        writeImage(name, SK_ColorRED);
    }
    ASSERT_TRUE(cache().get(*a_, "", "1.png"));
    cache().setBudget(cache().bytes() * 5 / 2); // two of them fit, three do not
    ASSERT_TRUE(cache().get(*a_, "", "2.png"));
    ASSERT_TRUE(cache().get(*a_, "", "1.png")); // used again, so "2" is the older one
    ASSERT_TRUE(cache().get(*a_, "", "3.png"));
    EXPECT_EQ(cache().size(), 2u);

    // Only what is still cached can be had without its file.
    for (const char* name : {"1.png", "2.png", "3.png"}) {
        std::filesystem::remove(directory_ / "a" / name);
    }
    EXPECT_TRUE(cache().get(*a_, "", "1.png"));
    EXPECT_TRUE(cache().get(*a_, "", "3.png"));
    EXPECT_FALSE(cache().get(*a_, "", "2.png"));
}

TEST_F(ImageCacheTest, AnImageOverTheBudgetStillWorks) {
    writeImage("a/big.png", SK_ColorRED);
    cache().setBudget(16);
    const sk_sp<SkImage> image = cache().get(*a_, "", "big.png");
    EXPECT_TRUE(image);
    EXPECT_EQ(cache().get(*a_, "", "big.png"), image) << "or it would be decoded for every frame";
}

TEST_F(ImageCacheTest, WhatSomebodyHoldsStaysHoweverSmallTheBudget) {
    for (const char* name : {"a/1.png", "a/2.png", "a/3.png", "a/4.png"}) {
        writeImage(name, SK_ColorRED);
    }
    sk_sp<SkImage> first = cache().get(*a_, "", "1.png");
    ASSERT_TRUE(first);
    EXPECT_FALSE(cache().get(*a_, "", "missing.png"));
    cache().setBudget(cache().bytes() * 3 / 2); // one fits, two do not
    const sk_sp<SkImage> second = cache().get(*a_, "", "2.png");
    ASSERT_TRUE(cache().get(*a_, "", "3.png"));
    EXPECT_EQ(cache().get(*a_, "", "1.png"), first);
    EXPECT_EQ(cache().get(*a_, "", "2.png"), second);
    cache().dropUnused();
    EXPECT_EQ(cache().size(), 3u) << "the two that are held, and that there is no missing.png";
    first = nullptr;
    cache().dropUnused();
    EXPECT_EQ(cache().size(), 2u) << "the older one goes as soon as nobody holds it";
    EXPECT_EQ(cache().get(*a_, "", "2.png"), second);
}

TEST_F(ImageCacheTest, ThePicturesOnTheScreenAreDecodedOnce) {
    static std::vector<std::string> logs;
    logs.clear();
    const auto capture = [](void*, int, const char* message) { logs.emplace_back(message ? message : ""); };
    xgu_init_desc init{};
    init.struct_size = sizeof(init);
    init.flags = XGU_INIT_SINGLE_THREADED;
    ASSERT_EQ(xgu_initialize(&init), XGU_OK);
    xgu_set_log_callback(capture, nullptr);
    xgu::Runtime::instance().render().setNoDevice();
    std::string body = "<style>html,body{margin:0} img{float:left;display:block;width:20px;height:20px}</style>"
                       "<body style=\"display:flex\">";
    for (int i = 0; i < 5; ++i) {
        const std::string name = std::to_string(i) + ".png";
        writeImage("a/" + name, SK_ColorRED);
        body += "<img src=\"" + name + "\">";
    }
    cache().setBudget(64 * 64 * 4 * 3); // two of them
    const std::string root = rootOf("a");
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = 100;
    desc.height = 20;
    desc.device_pixel_ratio = 1.0f;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    desc.ui_root = root.c_str();
    const xgu_view_id view = xgu_view_create(&desc);
    ASSERT_EQ(xgu_view_load_html(view, body.c_str(), "index.html"), XGU_OK);
    xgu_tick(1.0);
    EXPECT_EQ(cache().size(), 5u);
    for (int i = 0; i < 5; ++i) {
        std::filesystem::remove(directory_ / "a" / (std::to_string(i) + ".png"));
    }
    for (int frame = 0; frame < 4; ++frame) {
        ASSERT_EQ(xgu_view_repaint(view), XGU_OK);
    }
    const void* data = nullptr;
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &data, nullptr, nullptr, nullptr, nullptr));
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(static_cast<const uint8_t*>(data)[(10 * 100 + i * 20 + 10) * 4], 255) << "picture " << i;
    }
    xgu_view_release_pixels(view);
    EXPECT_EQ(std::count_if(logs.begin(), logs.end(),
                            [](const std::string& line) { return line.find("5 pictures on the screen") != std::string::npos; }),
              1)
        << "a warning, but not in every frame";

    // They go with the page.
    ASSERT_EQ(xgu_view_destroy(view), XGU_OK);
    cache().dropUnused();
    EXPECT_LE(cache().bytes(), cache().budget());
    xgu_set_log_callback(nullptr, nullptr);
    xgu_views_destroy_all();
}

TEST_F(ImageCacheTest, AFailureIsRememberedUntilTheNextDocument) {
    EXPECT_FALSE(cache().get(*a_, "", "late.png"));
    writeImage("a/late.png", SK_ColorRED);
    writeImage("a/kept.png", SK_ColorRED);
    const sk_sp<SkImage> kept = cache().get(*a_, "", "kept.png");
    EXPECT_FALSE(cache().get(*a_, "", "late.png")) << "not read again for every frame";
    cache().forgetFailures(b_->root());
    EXPECT_FALSE(cache().get(*a_, "", "late.png")) << "another root";
    cache().forgetFailures(a_->root());
    EXPECT_TRUE(cache().get(*a_, "", "late.png"));
    EXPECT_EQ(cache().get(*a_, "", "kept.png"), kept) << "only failures are forgotten";
}

TEST_F(ImageCacheTest, ADataUrlIsItsOwnPicture) {
    const std::string url = xgu::test::pngDataUrl(SK_ColorRED, 4, 4);
    const sk_sp<SkImage> image = cache().get(*a_, "", url);
    EXPECT_EQ(colourOf(image), SK_ColorRED);
    EXPECT_EQ(cache().get(*b_, "menu/index.html", url), image) << "the same picture under every root";
    std::string withBreaks = url;
    withBreaks.insert(40, "\n");
    withBreaks.insert(30, "\t");
    EXPECT_EQ(cache().get(*a_, "", withBreaks), image) << "tabs and line breaks are not part of a URL";
    EXPECT_EQ(cache().size(), 1u);

    cache().evict(a_->root());
    cache().evict(b_->root());
    EXPECT_EQ(cache().size(), 1u) << "no root owns it";
    EXPECT_FALSE(cache().get(*a_, "", "data:image/png;base64,bm90IGEgcGljdHVyZQ=="));
    EXPECT_FALSE(cache().get(*a_, "", "data:image/png;base64,*"));
}

TEST_F(ImageCacheTest, EvictForgetsOneRoot) {
    writeImage("a/icon.png", SK_ColorRED);
    writeImage("b/icon.png", SK_ColorRED);
    ASSERT_TRUE(cache().get(*a_, "", "icon.png"));
    ASSERT_TRUE(cache().get(*b_, "", "icon.png"));
    writeImage("a/icon.png", SK_ColorGREEN);
    writeImage("b/icon.png", SK_ColorGREEN);
    cache().evict(a_->root());
    EXPECT_EQ(colourOf(cache().get(*a_, "", "icon.png")), SK_ColorGREEN);
    EXPECT_EQ(colourOf(cache().get(*b_, "", "icon.png")), SK_ColorRED);
}

TEST_F(ImageCacheTest, AReloadShowsTheImageThatIsThereNow) {
    xgu_init_desc init{};
    init.struct_size = sizeof(init);
    init.flags = XGU_INIT_SINGLE_THREADED;
    ASSERT_EQ(xgu_initialize(&init), XGU_OK);
    xgu::Runtime::instance().render().setNoDevice();
    writeImage("a/icon.png", SK_ColorRED);

    const std::string root = rootOf("a");
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = 64;
    desc.height = 64;
    desc.device_pixel_ratio = 1.0f;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    desc.ui_root = root.c_str();
    const xgu_view_id view = xgu_view_create(&desc);
    ASSERT_EQ(xgu_view_load_html(view, "<style>html,body{margin:0} img{display:block;width:64px;height:64px}</style>"
                                       "<img src=\"icon.png\">",
                                 "index.html"),
              XGU_OK);
    const auto centre = [view] {
        const void* data = nullptr;
        EXPECT_TRUE(xgu_view_acquire_pixels(view, &data, nullptr, nullptr, nullptr, nullptr));
        const uint8_t* pixel = data ? static_cast<const uint8_t*>(data) + (32 * 64 + 32) * 4 : nullptr;
        const SkColor colour = pixel ? SkColorSetRGB(pixel[0], pixel[1], pixel[2]) : SK_ColorTRANSPARENT;
        xgu_view_release_pixels(view);
        return colour;
    };
    EXPECT_EQ(centre(), SK_ColorRED);

    writeImage("a/icon.png", SK_ColorBLUE);
    ASSERT_EQ(xgu_view_reload(view), XGU_OK);
    EXPECT_EQ(centre(), SK_ColorBLUE);
    xgu_views_destroy_all();
}
