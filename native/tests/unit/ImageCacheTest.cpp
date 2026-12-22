#include "core/AssetLoader.h"
#include "core/Runtime.h"
#include "js/v8/V8Runtime.h"
#include "paint/ImageCache.h"
#include "paint/KeptPicture.h"
#include "render/RenderSystem.h"

#include "TestDirectory.h"
#include "TestImages.h"

#include <xploit_game_ui/xgu.h>

#include <include/core/SkBitmap.h>
#include <include/core/SkStream.h>
#include <include/encode/SkPngEncoder.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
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

// While it is there, the threads of the cache wait for files that do not come, and
// everything else they are asked for waits behind those.
class BusyThreads {
public:
    BusyThreads() {
        for (int i = 0; i < 16; ++i) {
            const std::string name = std::to_string(i) + ".png";
            EXPECT_TRUE(ImageCache::instance().getLater(*files_, "", name).pending);
        }
    }
    ~BusyThreads() { release(); }
    void release() {
        {
            std::lock_guard lock(files_->mutex);
            files_->there = true;
        }
        files_->changed.notify_all();
    }

private:
    struct Files final : xgu::IAssetLoader {
        std::optional<std::string> resolve(std::string_view, std::string_view reference) const override {
            return std::string(reference);
        }
        std::optional<std::string> read(std::string_view) const override {
            std::unique_lock lock(mutex);
            changed.wait(lock, [this] { return there; });
            return std::nullopt;
        }
        bool exists(std::string_view) const override { return true; }
        const std::string& root() const override { return name; }

        const std::string name = "slow";
        mutable std::mutex mutex;
        mutable std::condition_variable changed;
        bool there = false;
    };
    std::shared_ptr<Files> files_ = std::make_shared<Files>();
};

// Pages on the runtime thread, whose pictures the threads of the cache decode.
class ImageThreadsTest : public ImageCacheTest {
protected:
    void SetUp() override {
        ImageCacheTest::SetUp();
        xgu_shutdown(); // an earlier test may have left the single-threaded one
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.log_fn = [](void* user, int, const char* message) {
            auto* test = static_cast<ImageThreadsTest*>(user);
            std::lock_guard lock(test->logMutex_);
            test->logs_.emplace_back(message);
        };
        init.log_user = this;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();
    }
    void TearDown() override {
        xgu_shutdown();
        xgu_set_log_callback(nullptr, nullptr);
        ImageCacheTest::TearDown();
    }

    xgu_view_id show(const std::string& html) {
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
        EXPECT_EQ(xgu_view_load_html(view, ("<style>html,body{margin:0}</style>" + html).c_str(), "index.html"), XGU_OK);
        return view;
    }
    static uint64_t framesOf(xgu_view_id view) {
        xgu_frame_stats stats{};
        stats.struct_size = sizeof(stats);
        EXPECT_TRUE(xgu_view_get_stats(view, &stats));
        return stats.frames_published;
    }
    template <typename Condition>
    static bool tickUntil(const Condition& condition) {
        static double time = 0.0;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (!condition()) {
            if (std::chrono::steady_clock::now() > end) {
                return false;
            }
            xgu_tick(time += 1.0 / 60.0);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
    static SkColor centreOf(xgu_view_id view) {
        const void* data = nullptr;
        if (!xgu_view_acquire_pixels(view, &data, nullptr, nullptr, nullptr, nullptr)) {
            return SK_ColorTRANSPARENT;
        }
        const uint8_t* pixel = static_cast<const uint8_t*>(data) + (32 * 64 + 32) * 4;
        const SkColor colour = SkColorSetRGB(pixel[0], pixel[1], pixel[2]);
        xgu_view_release_pixels(view);
        return colour;
    }
    int logged(const std::string& text) {
        std::lock_guard lock(logMutex_);
        return static_cast<int>(std::count_if(logs_.begin(), logs_.end(), [&text](const std::string& line) {
            return line.find(text) != std::string::npos;
        }));
    }

    static constexpr const char* kMoving = "<style>@keyframes m{to{transform:translateX(30px)}}"
                                           "div{width:9px;height:9px;background:red;animation:m 1s infinite}</style><div>";

private:
    std::mutex logMutex_;
    std::vector<std::string> logs_;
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

TEST_F(ImageCacheTest, APictureThatIsNotRecordedAgainStillCounts) {
    static std::vector<std::string> logs;
    logs.clear();
    xgu_init_desc init{};
    init.struct_size = sizeof(init);
    init.flags = XGU_INIT_SINGLE_THREADED;
    ASSERT_EQ(xgu_initialize(&init), XGU_OK);
    xgu_set_log_callback([](void*, int, const char* message) { logs.emplace_back(message ? message : ""); }, nullptr);
    xgu::Runtime::instance().render().setNoDevice();
    std::string body = "<style>html,body{margin:0} img{display:block;width:20px;height:20px}</style>"
                       "<div id=\"other\">a</div><div style=\"display:flex\">";
    for (int i = 0; i < 5; ++i) {
        const std::string name = std::to_string(i) + ".png";
        writeImage("a/" + name, SK_ColorRED);
        body += "<img src=\"" + name + "\">";
    }
    const std::string root = rootOf("a");
    xgu_view_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.width = 100;
    desc.height = 60;
    desc.device_pixel_ratio = 1.0f;
    desc.format = XGU_FORMAT_RGBA8;
    desc.provider = XGU_PROVIDER_CPU;
    desc.ui_root = root.c_str();
    const xgu_view_id view = xgu_view_create(&desc);
    ASSERT_EQ(xgu_view_load_html(view, body.c_str(), "index.html"), XGU_OK);
    for (const char* colour : {"red", "green", "blue", "black"}) {
        const std::string script = std::string("document.getElementById('other').style.color = '") + colour + "'";
        ASSERT_EQ(xgu_view_execute_js(view, script.c_str(), nullptr), XGU_OK);
        xgu_tick(0.016);
        if (colour == std::string("blue")) { // the images are in a picture by now
            EXPECT_GT(xgu::paint::KeptPicture::totalBytes(), 0u);
            EXPECT_EQ(cache().size(), 5u);
            cache().setBudget(64 * 64 * 4 * 3); // two of them
        }
    }
    EXPECT_EQ(cache().size(), 5u) << "all of them are on the screen";
    EXPECT_EQ(std::count_if(logs.begin(), logs.end(),
                            [](const std::string& line) { return line.find("5 pictures on the screen") != std::string::npos; }),
              1);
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

TEST_F(ImageThreadsTest, APageWaitsForItsPicturesAndTheOthersGoOn) {
    writeImage("a/icon.png", SK_ColorRED);
    writeImage("a/back.png", SK_ColorBLUE);
    const xgu_view_id moving = show(kMoving);
    ASSERT_TRUE(tickUntil([&] { return framesOf(moving) > 0; }));

    BusyThreads busy;
    const xgu_view_id opened = show("<style>body{background:url(back.png)} img{width:40px;height:40px}</style>"
                                    "<img src=icon.png><script>let ticks = 0;"
                                    "(function next() { console.log('tick', ++ticks); requestAnimationFrame(next) })()"
                                    "</script>");
    const uint64_t before = framesOf(moving);
    EXPECT_TRUE(tickUntil([&] { return framesOf(moving) > before + 20; }));
    EXPECT_EQ(framesOf(opened), 0u) << "a frame without its pictures";
    EXPECT_EQ(logged("tick 5"), 0) << "the page moved on before it was seen";

    busy.release();
    ASSERT_TRUE(tickUntil([&] { return framesOf(opened) > 0; }));
    EXPECT_TRUE(tickUntil([&] { return centreOf(opened) == SK_ColorRED; }));
    EXPECT_TRUE(tickUntil([&] { return logged("tick 5") > 0; }));
}

TEST_F(ImageThreadsTest, APictureThatComesLaterDoesNotShowAsAHole) {
    writeImage("a/red.png", SK_ColorRED);
    writeImage("a/blue.png", SK_ColorBLUE);
    const xgu_view_id view = show("<img id=i src=red.png>");
    ASSERT_TRUE(tickUntil([&] { return centreOf(view) == SK_ColorRED; }));

    BusyThreads busy;
    const uint64_t before = framesOf(view);
    ASSERT_EQ(xgu_view_execute_js(view, "document.getElementById('i').src = 'blue.png'", nullptr), XGU_OK);
    for (int i = 0; i < 20; ++i) {
        xgu_tick(100.0 + i / 60.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(framesOf(view), before);
    busy.release();
    EXPECT_TRUE(tickUntil([&] { return framesOf(view) > before; }));
    EXPECT_TRUE(tickUntil([&] { return centreOf(view) == SK_ColorBLUE; }));
}

TEST_F(ImageThreadsTest, APageIsShownWithoutAPictureThatCannotBeDecoded) {
    std::ofstream(directory_ / "a/text.png") << "not a picture";
    const xgu_view_id view = show("<style>div{width:64px;height:64px;background:#00f url(text.png)}</style><div></div>"
                                  "<img src=missing.png>");
    EXPECT_TRUE(tickUntil([&] { return centreOf(view) == SK_ColorBLUE; }));
    EXPECT_EQ(logged("\"text.png\" is not a supported format"), 1);
    EXPECT_EQ(logged("cannot read \"missing.png\""), 1);
}

TEST_F(ImageThreadsTest, PicturesOverTheBudgetAreShownAllTheSame) {
    cache().setBudget(1);
    std::string page = "<style>img{float:left;width:20px;height:20px}</style>";
    for (int i = 0; i < 9; ++i) {
        const std::string name = "p" + std::to_string(i) + ".png";
        writeImage("a/" + name, SK_ColorRED);
        page += "<img src=" + name + ">";
    }
    const xgu_view_id view = show(page);
    EXPECT_TRUE(tickUntil([&] { return centreOf(view) == SK_ColorRED; }));
}

TEST_F(ImageThreadsTest, DecodeDoesNotHoldThePageUp) {
    writeImage("a/icon.png", SK_ColorRED);
    writeImage("a/other.png", SK_ColorRED);
    std::ofstream(directory_ / "a/text.png") << "not a picture";
    const xgu_view_id view = show(kMoving);
    ASSERT_TRUE(tickUntil([&] { return framesOf(view) > 0; }));

    BusyThreads busy;
    ASSERT_EQ(xgu_view_execute_js(view,
                                  "const decode = (src, next) => { const img = new Image(); img.src = src;"
                                  " img.decode().then(() => console.log('decoded', src, img.naturalWidth),"
                                  " e => console.log('refused', src, e.name)); next?.(img); };"
                                  "decode('icon.png'); decode('text.png'); decode('other.png', img => img.src = 'icon.png');"
                                  "Promise.resolve().then(() => console.log('the script goes on'));",
                                  nullptr),
              XGU_OK);
    EXPECT_TRUE(tickUntil([&] { return logged("the script goes on") == 1; }));
    const uint64_t before = framesOf(view);
    EXPECT_TRUE(tickUntil([&] { return framesOf(view) > before + 5; })) << "the page stands still";
    EXPECT_EQ(logged("decoded"), 0);
    EXPECT_EQ(logged("refused other.png EncodingError"), 1) << "the src has changed since";

    busy.release();
    EXPECT_TRUE(tickUntil([&] { return logged("decoded icon.png 64") == 1; }));
    EXPECT_TRUE(tickUntil([&] { return logged("refused text.png EncodingError") == 1; }));
}

TEST_F(ImageThreadsTest, OnlyAListenerWaitsForAPicture) {
    writeImage("a/icon.png", SK_ColorRED);
    writeImage("a/other.png", SK_ColorRED);
    BusyThreads busy;
    const xgu_view_id view = show("<img src=icon.png><script>onload = () => console.log('page loaded')</script>");
    EXPECT_TRUE(tickUntil([&] { return logged("page loaded") == 1; }));
    const xgu_view_id listening = show("<img src=other.png onload='console.log(\"picture\", this.naturalWidth)'>"
                                       "<script>onload = () => console.log('second loaded')</script>");
    EXPECT_TRUE(tickUntil([&] { return logged("second loaded") == 1; })) << "decoded on the page's thread then";
    EXPECT_EQ(logged("picture 64"), 1);
    EXPECT_EQ(framesOf(view), 0u);
    xgu_view_destroy(listening);
}

TEST_F(ImageThreadsTest, TheSizeIsThereBeforeThePicture) {
    const auto files = std::make_shared<xgu::FileAssetLoader>(rootOf("a"));
    writeImage("a/icon.png", SK_ColorRED, 48);
    BusyThreads busy;
    EXPECT_EQ(cache().sizeOf(*files, "", "icon.png"), SkISize::Make(48, 48));
    const std::shared_ptr<xgu::paint::PendingImage> pending = cache().getLater(*files, "", "icon.png").pending;
    EXPECT_TRUE(pending);
    cache().forgetFailures(files->root());
    EXPECT_EQ(cache().getLater(*files, "", "icon.png").pending, pending) << "it has not failed";
    EXPECT_EQ(colourOf(cache().get(*files, "", "icon.png")), SK_ColorRED) << "who cannot wait decodes it";
    EXPECT_FALSE(cache().getLater(*files, "", "icon.png").pending);
    EXPECT_TRUE(cache().sizeOf(*files, "", "none.png").isEmpty());
}

TEST_F(ImageThreadsTest, WhatWasForgottenMeanwhileIsReadAgain) {
    const auto files = std::make_shared<xgu::FileAssetLoader>(rootOf("a"));
    writeImage("a/icon.png", SK_ColorRED);
    BusyThreads busy;
    const std::shared_ptr<xgu::paint::PendingImage> old = cache().getLater(*files, "", "icon.png").pending;
    ASSERT_TRUE(old);
    EXPECT_EQ(cache().sizeOf(*files, "", "icon.png"), SkISize::Make(64, 64)); // has read the file
    writeImage("a/icon.png", SK_ColorGREEN);
    cache().evict(files->root());
    busy.release();
    EXPECT_TRUE(tickUntil([&] { return old->done(); }));
    EXPECT_EQ(colourOf(cache().get(*files, "", "icon.png")), SK_ColorGREEN);
}

TEST_F(ImageThreadsTest, ANewImageIsDecodedBeforeAnybodyShowsIt) {
    writeImage("a/icon.png", SK_ColorRED);
    show("<script>new Image().src = 'icon.png'</script>");
    ASSERT_TRUE(tickUntil([&] { return cache().bytes() > 0; }));
    EXPECT_EQ(colourOf(cache().getLater(xgu::FileAssetLoader(rootOf("a")), "", "icon.png").image), SK_ColorRED);
}

TEST_F(ImageThreadsTest, APageGoesOnUntilThePictureItListensForIsThere) {
    writeImage("a/icon.png", SK_ColorRED);
    const xgu_view_id view = show(std::string(kMoving) + "<script>var ticks = 0;"
                                  "(function next() { ++ticks; requestAnimationFrame(next) })()</script>");
    ASSERT_TRUE(tickUntil([&] { return framesOf(view) > 0; }));
    BusyThreads busy;
    ASSERT_EQ(xgu_view_execute_js(view, "const image = new Image(); const from = ticks;"
                                        "image.onload = () => console.log('came', image.complete, ticks > from + 5);"
                                        "image.src = 'icon.png'", nullptr), XGU_OK);
    const uint64_t before = framesOf(view);
    EXPECT_TRUE(tickUntil([&] { return framesOf(view) > before + 20; }));
    EXPECT_EQ(logged("came"), 0);
    busy.release();
    EXPECT_TRUE(tickUntil([&] { return logged("came true true") == 1; }));
}

TEST_F(ImageThreadsTest, APageAppearsAlthoughTheFrameAfterTheWaitFailed) {
    static std::atomic<int> frames;
    class ThrowsInTheSecondFrame final : public xgu::IJavaScriptRuntime {
    public:
        bool initialize() override { return true; }
        bool ready() const override { return true; }
        void evaluate(std::string_view, std::string_view) override {}
        void tick(double) override {}
        bool deliverResizeObservations() override {
            if (++frames == 2) {
                throw std::bad_alloc();
            }
            return false;
        }
        void deliverBridgeMessage(const xgu::BridgeMessage&) override {}
        void terminate() override {}
        void dispose() override {}
    };
    frames = 0;
    writeImage("a/icon.png", SK_ColorRED);
    BusyThreads busy;
    xgu::View::setJavaScriptRuntimeFactory([](xgu::View&) { return std::make_unique<ThrowsInTheSecondFrame>(); });
    const xgu_view_id view = show("<img src=icon.png>");
    EXPECT_TRUE(tickUntil([] { return frames == 1; }));
    xgu::View::setJavaScriptRuntimeFactory(&xgu::js::V8Runtime::create);
    EXPECT_EQ(framesOf(view), 0u);
    busy.release();
    EXPECT_TRUE(tickUntil([&] { return framesOf(view) > 0; }));
}

TEST_F(ImageCacheTest, AnExceptionOnAThreadCostsNoOtherPicture) {
    const auto files = std::make_shared<xgu::FileAssetLoader>(rootOf("a"));
    std::atomic<int> decoded{0};
    cache().startThreads([&decoded] {
        ++decoded;
        throw std::bad_alloc();
    });
    std::vector<std::shared_ptr<xgu::paint::PendingImage>> pending;
    for (int i = 0; i < 8; ++i) { // more than there are threads
        const std::string name = std::to_string(i) + ".png";
        writeImage("a/" + name, SK_ColorRED);
        pending.push_back(cache().getLater(*files, "", name).pending);
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (decoded < 8 && std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    cache().stopThreads();
    EXPECT_EQ(decoded, 8);
    EXPECT_EQ(colourOf(cache().getLater(*files, "", "7.png").image), SK_ColorRED);
}
