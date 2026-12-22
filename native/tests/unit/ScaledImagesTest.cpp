// The pictures that the software provider keeps in the size they are shown in. What
// matters is that nobody can tell: neither from a picture that was drawn before, nor from
// one that is drawn in parts.

#include "render/skia/HostImageCanvas.h"
#include "render/skia/ScaledImages.h"

#include <include/core/SkBitmap.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkImage.h>
#include <include/core/SkImageInfo.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPicture.h>
#include <include/core/SkPictureRecorder.h>
#include <include/effects/SkImageFilters.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>

using xgu::render::ScaledImages;

namespace {

constexpr int kSize = 600;
constexpr size_t kPlenty = size_t{64} << 20;
const SkSamplingOptions kMipmaps(SkFilterMode::kLinear, SkMipmapMode::kLinear);

sk_sp<SkImage> picture(int width, int height, bool translucent) {
    SkBitmap bitmap;
    bitmap.allocPixels(SkImageInfo::MakeN32Premul(width, height));
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int alpha = translucent ? 40 + (x * 7 + y * 3) % 200 : 255;
            *bitmap.getAddr32(x, y) = SkPreMultiplyColor(SkColorSetARGB(alpha, x * 5 % 256, y * 3 % 256, (x ^ y) % 256));
        }
    }
    bitmap.setImmutable();
    return bitmap.asImage()->withDefaultMipmaps();
}

SkBitmap drawn(const std::function<void(SkCanvas&)>& draw) {
    SkBitmap bitmap;
    bitmap.allocPixels(SkImageInfo::Make(kSize, kSize, kRGBA_8888_SkColorType, kPremul_SkAlphaType));
    bitmap.eraseColor(SkColorSetARGB(255, 30, 60, 90));
    SkCanvas canvas(bitmap);
    draw(canvas);
    return bitmap;
}

// The largest difference of a channel.
int difference(const SkBitmap& a, const SkBitmap& b) {
    int largest = 0;
    const auto* first = static_cast<const uint8_t*>(a.getPixels());
    const auto* second = static_cast<const uint8_t*>(b.getPixels());
    for (size_t i = 0; i < a.computeByteSize(); ++i) {
        largest = std::max(largest, std::abs(first[i] - second[i]));
    }
    return largest;
}

bool tryToDraw(ScaledImages& images, SkCanvas& canvas, const sk_sp<SkImage>& image, const SkRect& target,
               const SkPaint* paint = nullptr) {
    return images.draw(canvas, *image, SkRect::Make(image->bounds()), target, kMipmaps, paint,
                       SkCanvas::kFast_SrcRectConstraint);
}

void draw(ScaledImages& images, SkCanvas& canvas, const sk_sp<SkImage>& image, const SkRect& target,
          const SkPaint* paint = nullptr) {
    EXPECT_TRUE(tryToDraw(images, canvas, image, target, paint));
}

} // namespace

TEST(ScaledImagesTest, LooksLikeThePictureDrawnTheUsualWay) {
    for (const bool translucent : {false, true}) {
        const sk_sp<SkImage> image = picture(700, 500, translucent);
        for (const SkRect& target : {SkRect::MakeXYWH(10, 20, 560, 400), SkRect::MakeXYWH(10.3f, 20.6f, 123.4f, 77.7f),
                                     SkRect::MakeXYWH(-100, -50, 700, 500), SkRect::MakeXYWH(5, 5, 2100, 1500)}) {
            for (const float scale : {1.0f, 1.25f}) {
                ScaledImages images(kRGBA_8888_SkColorType, kPlenty);
                SkPaint paint;
                paint.setAlpha(200);
                const SkBitmap kept = drawn([&](SkCanvas& canvas) {
                    canvas.scale(scale, scale);
                    draw(images, canvas, image, target, &paint);
                });
                const SkBitmap usual = drawn([&](SkCanvas& canvas) {
                    canvas.scale(scale, scale);
                    canvas.drawImageRect(image, target, kMipmaps, &paint);
                });
                // Half a step of the grid between the pixels, and one rounding more.
                EXPECT_LE(difference(kept, usual), 3) << target.x() << " " << target.width() << " x" << scale;
            }
        }
    }
}

TEST(ScaledImagesTest, TheSecondTimeAndInPartsItIsTheSameToTheBit) {
    const sk_sp<SkImage> image = picture(900, 700, true);
    const SkRect target = SkRect::MakeXYWH(3.4f, 7.7f, 590, 580);
    ScaledImages images(kRGBA_8888_SkColorType, kPlenty);
    const auto whole = [&](SkCanvas& canvas) { draw(images, canvas, image, target); };
    const SkBitmap first = drawn(whole);
    images.beginFrame();
    EXPECT_EQ(difference(first, drawn(whole)), 0) << "what was kept";

    ScaledImages others(kRGBA_8888_SkColorType, kPlenty);
    const SkBitmap parts = drawn([&](SkCanvas& canvas) {
        for (int y = 0; y < kSize; y += 130) {
            for (int x = 0; x < kSize; x += 170) {
                SkAutoCanvasRestore restore(&canvas, true);
                canvas.clipIRect(SkIRect::MakeXYWH(x, y, 170, 130));
                draw(others, canvas, image, target);
            }
        }
    });
    EXPECT_EQ(difference(first, parts), 0) << "one part after the other, as the damage of several frames";
}

TEST(ScaledImagesTest, OnlyWhatIsSeenIsMadeAndOnlyOnce) {
    const sk_sp<SkImage> map = picture(1000, 1000, false);
    ScaledImages images(kRGBA_8888_SkColorType, kPlenty);
    const auto corner = [&](SkCanvas& canvas) {
        canvas.clipIRect(SkIRect::MakeWH(100, 100));
        draw(images, canvas, map, SkRect::MakeWH(8000, 8000));
    };
    drawn(corner);
    const size_t one = images.bytes();
    EXPECT_GT(one, 0u);
    EXPECT_LE(one, size_t{256 * 256 * 4});
    drawn(corner);
    EXPECT_EQ(images.bytes(), one);

    // Boxes in a row are at the same fraction of a pixel, but for the rounding.
    ScaledImages icons(kRGBA_8888_SkColorType, kPlenty);
    const sk_sp<SkImage> icon = picture(128, 128, true);
    drawn([&](SkCanvas& canvas) {
        for (int i = 0; i < 9; ++i) {
            draw(icons, canvas, icon, SkRect::MakeXYWH(10.1f, 0.1f + static_cast<float>(i) * 64.0f, 56, 56));
        }
    });
    EXPECT_LE(icons.bytes(), size_t{58 * 58 * 4});
}

TEST(ScaledImagesTest, WhatIsNoLongerDrawnIsLetGo) {
    constexpr size_t kBudget = size_t{100 * 100 * 4 * 5};
    ScaledImages images(kRGBA_8888_SkColorType, kBudget);
    const sk_sp<SkImage> used = picture(200, 200, false);
    for (int i = 0; i < 40; ++i) {
        images.beginFrame();
        const sk_sp<SkImage> other = picture(200, 200, false);
        drawn([&](SkCanvas& canvas) {
            draw(images, canvas, used, SkRect::MakeWH(100, 100));
            draw(images, canvas, other, SkRect::MakeWH(100, 100));
        });
    }
    images.beginFrame();
    EXPECT_LE(images.bytes(), kBudget);
    const size_t before = images.bytes();
    drawn([&](SkCanvas& canvas) { draw(images, canvas, used, SkRect::MakeWH(100, 100)); });
    EXPECT_EQ(images.bytes(), before) << "the one in use is still there";
}

TEST(ScaledImagesTest, LeavesTheRestToSkia) {
    ScaledImages images(kRGBA_8888_SkColorType, kPlenty);
    const sk_sp<SkImage> image = picture(64, 64, false);
    drawn([&](SkCanvas& canvas) {
        canvas.save();
        canvas.rotate(10);
        EXPECT_FALSE(tryToDraw(images, canvas, image, SkRect::MakeWH(100, 100))) << "turned";
        canvas.restore();
        canvas.scale(-1, 1);
        EXPECT_FALSE(tryToDraw(images, canvas, image, SkRect::MakeXYWH(-200, 0, 100, 100))) << "mirrored";
    });
    drawn([&](SkCanvas& canvas) {
        const sk_sp<SkImage> script = SkImages::RasterFromPixmapCopy([&] {
            SkPixmap pixels;
            EXPECT_TRUE(image->peekPixels(&pixels));
            return pixels;
        }());
        EXPECT_FALSE(tryToDraw(images, canvas, script, SkRect::MakeWH(100, 100))) << "without mipmaps, as of a canvas";
        EXPECT_FALSE(tryToDraw(images, canvas, image, SkRect::MakeWH(1e6f, 1e6f))) << "enormous";
        SkPaint plus;
        plus.setBlendMode(SkBlendMode::kPlus);
        EXPECT_FALSE(tryToDraw(images, canvas, image, SkRect::MakeWH(100, 100), &plus));
    });
    EXPECT_EQ(images.bytes(), 0u);
}

// The painter keeps a picture of what does not change, and puts it into that of the frame.
TEST(ScaledImagesTest, APictureInsideThePictureIsDrawnTheSameWay) {
    const sk_sp<SkImage> image = picture(700, 500, true);
    const auto icons = [&image](SkCanvas& canvas) {
        for (int i = 0; i < 20; ++i) {
            canvas.drawImageRect(image, SkRect::MakeXYWH(static_cast<float>(i) * 25.0f, 10.3f, 70.6f, 50.0f), kMipmaps);
        }
    };
    const auto shown = [&icons](bool nested, size_t& bytes) {
        SkPictureRecorder recorder;
        icons(*recorder.beginRecording(kSize, kSize));
        const sk_sp<SkPicture> inside = recorder.finishRecordingAsPicture();
        SkCanvas& page = *recorder.beginRecording(kSize, kSize);
        page.translate(0.0f, 20.0f);
        if (nested) {
            page.drawPicture(inside);
        } else {
            icons(page);
        }
        xgu::render::DisplayList frame;
        frame.picture = recorder.finishRecordingAsPicture();
        frame.sizePx = SkISize::Make(kSize, kSize);
        ScaledImages images(kRGBA_8888_SkColorType, kPlenty);
        const SkBitmap bitmap = drawn([&](SkCanvas& canvas) { drawFrame(canvas, frame, frame.sizePx, true, {}, &images); });
        bytes = images.bytes();
        return bitmap;
    };
    size_t flat = 0;
    size_t nested = 0;
    EXPECT_EQ(difference(shown(false, flat), shown(true, nested)), 0);
    EXPECT_GT(flat, 0u);
    EXPECT_EQ(nested, flat);
}

TEST(ScaledImagesTest, ABlurAtTheEdgeOfTheDamageSeesWhatIsBeyondIt) {
    const sk_sp<SkImage> image = picture(700, 700, false);
    SkPictureRecorder recorder;
    SkCanvas& page = *recorder.beginRecording(kSize, kSize);
    SkPaint blur;
    blur.setImageFilter(SkImageFilters::Blur(8, 8, nullptr));
    page.saveLayer(nullptr, &blur);
    page.drawImageRect(image, SkRect::MakeWH(kSize, kSize), kMipmaps);
    page.restore();
    xgu::render::DisplayList frame;
    frame.picture = recorder.finishRecordingAsPicture();
    frame.sizePx = SkISize::Make(kSize, kSize);

    const auto paint = [&frame](SkCanvas& canvas) {
        ScaledImages images(kRGBA_8888_SkColorType, kPlenty);
        drawFrame(canvas, frame, frame.sizePx, false, [](xgu::HostTexture&) { return sk_sp<SkImage>(); }, &images);
    };
    const SkBitmap whole = drawn(paint);
    // The damage ends where a tile of the picture does.
    frame.damage = SkIRect::MakeWH(256, kSize);
    const SkBitmap half = drawn(paint);
    int largest = 0;
    for (int y = 0; y < kSize; ++y) {
        const auto* a = static_cast<const uint8_t*>(whole.getAddr(0, y));
        const auto* b = static_cast<const uint8_t*>(half.getAddr(0, y));
        for (int i = 0; i < 256 * 4; ++i) {
            largest = std::max(largest, std::abs(a[i] - b[i]));
        }
    }
    EXPECT_LE(largest, 2);
}
