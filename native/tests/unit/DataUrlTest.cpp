// data: URLs as the fetch standard reads them. Vite puts small files into a
// build as data: URLs, in CSS and in scripts.

#include "core/DataUrl.h"

#include <gtest/gtest.h>

#include <string>

using xgu::describeDataUrl;
using xgu::isDataUrl;
using xgu::parseDataUrl;

TEST(DataUrl, ReadsBase64AndPercentEncoding) {
    const auto png = parseDataUrl("data:image/png;base64,aGVsbG8=");
    ASSERT_TRUE(png);
    EXPECT_EQ(png->mediaType, "image/png");
    EXPECT_EQ(png->bytes, "hello");

    const auto text = parseDataUrl("data:,a%20b%2");
    ASSERT_TRUE(text);
    EXPECT_EQ(text->mediaType, "text/plain");
    EXPECT_EQ(text->bytes, "a b%2") << "a % that starts no escape stays";
}

TEST(DataUrl, IsAsForgivingAsBrowsersAre) {
    const auto svg = parseDataUrl("  DATA:Image/SVG+xml;charset=utf-8; BASE64 ,aGVs bG8\n");
    ASSERT_TRUE(svg);
    EXPECT_EQ(svg->mediaType, "image/svg+xml") << "lower case, without parameters";
    EXPECT_EQ(svg->bytes, "hello") << "white space in base64 and its padding left out";

    const auto css = parseDataUrl("data:text/css;base64,aGk%3D");
    ASSERT_TRUE(css);
    EXPECT_EQ(css->bytes, "hi") << "percent escapes are decoded before base64";

    const auto empty = parseDataUrl("data:;base64,");
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->mediaType, "text/plain");
    EXPECT_EQ(empty->bytes, "");
}

TEST(DataUrl, RefusesWhatIsNotOne) {
    EXPECT_FALSE(parseDataUrl("data:image/png;base64")) << "no comma";
    EXPECT_FALSE(parseDataUrl("data:;base64,a")) << "one character too many";
    EXPECT_FALSE(parseDataUrl("data:;base64,a*bc")) << "not base64";
    EXPECT_FALSE(parseDataUrl("data:;base64,a===")) << "too much padding";
    EXPECT_FALSE(parseDataUrl("img/a.png"));

    EXPECT_TRUE(isDataUrl(" Data:x"));
    EXPECT_FALSE(isDataUrl("dat"));
    EXPECT_FALSE(isDataUrl("img/data:x"));
}

TEST(DataUrl, ALongOneIsShortInTheLog) {
    const std::string url = "data:image/png;base64," + std::string(5000, 'A');
    EXPECT_EQ(describeDataUrl(url), url.substr(0, 40) + "... (5022 characters)");
    EXPECT_EQ(describeDataUrl("data:,x"), "data:,x");
}
