// The geometry that painting and hit testing share.

#include "paint/BoxGeometry.h"

#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <string>

using namespace xgu;

namespace {

std::string describe(const SkRect& rect) {
    return std::to_string(rect.fLeft) + ", " + std::to_string(rect.fTop) + ", " + std::to_string(rect.fRight) + ", " +
           std::to_string(rect.fBottom);
}

// To the bit, except that one NaN is as good as another.
bool same(const SkRect& a, const SkRect& b) {
    const auto equal = [](float x, float y) {
        return (std::isnan(x) && std::isnan(y)) || std::bit_cast<uint32_t>(x) == std::bit_cast<uint32_t>(y);
    };
    return equal(a.fLeft, b.fLeft) && equal(a.fTop, b.fTop) && equal(a.fRight, b.fRight) && equal(a.fBottom, b.fBottom);
}

void expectSkiasAnswer(const SkMatrix& matrix, const SkRect& rect) {
    const SkRect expected = matrix.mapRect(rect);
    const SkRect actual = paint::mapRect(matrix, rect);
    EXPECT_TRUE(same(actual, expected)) << describe(rect) << " became " << describe(actual) << " instead of "
                                        << describe(expected);
}

} // namespace

TEST(BoxGeometryTest, MapRectGivesWhatSkiaGives) {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> scale(-4.0f, 4.0f);
    std::uniform_real_distribution<float> length(-3000.0f, 3000.0f);
    for (int i = 0; i < 20000; ++i) {
        // The edges come in any order: a rectangle may be inside out.
        const SkRect rect = SkRect::MakeLTRB(length(random), length(random), length(random), length(random));
        SkMatrix matrix = SkMatrix::Translate(length(random), length(random));
        if (i % 4 != 0) {
            matrix.preScale(scale(random), i % 4 == 1 ? 1.0f : scale(random));
        }
        ASSERT_TRUE(matrix.isScaleTranslate());
        expectSkiasAnswer(matrix, rect);
    }
}

TEST(BoxGeometryTest, MapRectGivesWhatSkiaGivesForNumbersThatAreNone) {
    constexpr float kInfinity = std::numeric_limits<float>::infinity();
    constexpr std::array<float, 8> kValues = {0.0f,       -0.0f,
                                              1.0f,       -3.5f,
                                              kInfinity,  -kInfinity,
                                              3.0e38f,    std::numeric_limits<float>::quiet_NaN()};
    for (const SkMatrix& matrix : {SkMatrix::I(), SkMatrix::Translate(5.0f, -2.0f), SkMatrix::Scale(2.0f, -3.0f),
                                   SkMatrix::Scale(0.0f, 1.0f), SkMatrix::Translate(kInfinity, 1.0f)}) {
        for (const float left : kValues) {
            for (const float right : kValues) {
                expectSkiasAnswer(matrix, SkRect::MakeLTRB(left, right, right, left));
                expectSkiasAnswer(matrix, SkRect::MakeLTRB(left, 1.0f, right, 2.0f));
            }
        }
    }
}

TEST(BoxGeometryTest, MapRectTakesEveryOtherMatrixToSkia) {
    const SkRect rect = SkRect::MakeXYWH(10.0f, 20.0f, 30.0f, 40.0f);
    SkMatrix perspective;
    perspective.setPerspX(0.001f);
    SkMatrix skewed;
    skewed.setSkewX(0.5f);
    for (const SkMatrix& matrix : {SkMatrix::RotateDeg(30.0f), SkMatrix::RotateDeg(90.0f), perspective, skewed}) {
        ASSERT_FALSE(matrix.isScaleTranslate());
        expectSkiasAnswer(matrix, rect);
        EXPECT_FALSE(same(paint::mapRect(matrix, rect), rect));
    }
}
