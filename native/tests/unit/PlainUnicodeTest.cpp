// Text of ASCII and of Latin, Greek and Cyrillic letters does not go through ICU. What
// comes out has to be what ICU says: where a line may break, where a character starts,
// what is a space.

#include "text/PlainUnicode.h"

#include <include/private/base/SkTArray.h>
#include <modules/skunicode/include/SkUnicode.h>
#include <modules/skunicode/include/SkUnicode_icu.h>

#include <gtest/gtest.h>

#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace xgu;

namespace {

class PlainUnicodeTest : public ::testing::Test {
protected:
    const sk_sp<SkUnicode> icu_ = SkUnicodes::ICU::Make();
    const sk_sp<SkUnicode> fast_ = text::withPlainTextFastPath(icu_);

    // What a paragraph asks for, written down. A tab is replaced in the text itself.
    static std::string ask(SkUnicode& unicode, std::string text, SkUnicode::TextDirection direction) {
        skia_private::TArray<SkUnicode::CodeUnitFlags, true> flags;
        std::vector<SkUnicode::BidiRegion> regions;
        const int length = static_cast<int>(text.size());
        std::string answer = unicode.getBidiRegions(text.data(), length, direction, &regions) ? "" : "failed ";
        answer += unicode.computeCodeUnitFlags(text.data(), length, true, &flags) ? "" : "failed ";
        for (const SkUnicode::CodeUnitFlags flag : flags) {
            answer += std::to_string(static_cast<int>(flag)) + ' ';
        }
        for (const SkUnicode::BidiRegion& region : regions) {
            answer += '[' + std::to_string(region.start) + ',' + std::to_string(region.end) + ' ' +
                      std::to_string(static_cast<int>(region.level)) + ']';
        }
        return answer + text;
    }
    void compare(const std::string& text) {
        for (const auto direction : {SkUnicode::TextDirection::kLTR, SkUnicode::TextDirection::kRTL}) {
            ASSERT_EQ(ask(*fast_, text, direction), ask(*icu_, text, direction)) << '"' << text << '"';
        }
    }
};

TEST_F(PlainUnicodeTest, EveryPairOfCharactersBreaksAsInIcu) {
    ASSERT_TRUE(icu_);
    for (char first = ' '; first <= '~'; ++first) {
        for (char second = ' '; second <= '~'; ++second) {
            const std::string pair{first, second};
            compare(pair);
            compare("a" + pair + "a");
            if (HasFatalFailure()) {
                return;
            }
        }
    }
}

// One character for each of the thirteen kinds ICU tells apart in ASCII.
TEST_F(PlainUnicodeTest, WhatIsAroundAPairChangesNothing) {
    ASSERT_TRUE(icu_);
    constexpr std::string_view kKinds = " a0'()}!,/-$|";
    for (const char first : kKinds) {
        for (const char second : kKinds) {
            for (const char third : kKinds) {
                for (const char fourth : kKinds) {
                    compare({first, second, third, fourth});
                    if (HasFatalFailure()) {
                        return;
                    }
                }
            }
        }
    }
}

// Every character of two bytes, the ones that are left to ICU included: a combining
// mark, a Hebrew letter or a sign must not pass for a letter.
TEST_F(PlainUnicodeTest, EveryCharacterOfTwoBytesBreaksAsInIcu) {
    ASSERT_TRUE(icu_);
    constexpr std::string_view kKinds = " a0'()}!,/-$|";
    for (int c = 0x80; c < 0x800; ++c) {
        const std::string letter{static_cast<char>(0xC0 | c >> 6), static_cast<char>(0x80 | (c & 0x3F))};
        compare(letter);
        compare(letter + letter);
        for (const char kind : kKinds) {
            compare("a" + letter + kind + letter + "1");
            compare(std::string(1, kind) + " " + letter);
        }
        if (HasFatalFailure()) {
            return;
        }
    }
}

TEST_F(PlainUnicodeTest, LongTextsBreakAsInIcu) {
    ASSERT_TRUE(icu_);
    std::mt19937 random(11);
    // Mostly words, or nearly every text would hold a pair that is left to ICU.
    constexpr std::string_view kWords = "  abcXYZ0189";
    for (int i = 0; i < 20000 && !HasFatalFailure(); ++i) {
        std::string text(random() % 50, ' ');
        for (char& c : text) {
            c = random() % 12 == 0 ? static_cast<char>(' ' + random() % 95) : kWords[random() % kWords.size()];
        }
        if (i % 2 == 0) {
            text += "\xD0\x9F\xD1\x80\xD0\xB8 \xC3\xA9t\xC3\xA9" + text; // Cyrillic, then French
        }
        compare(text);
    }
}

TEST_F(PlainUnicodeTest, AnythingElseIsLeftToIcu) {
    ASSERT_TRUE(icu_);
    for (const char* text : {"", "a\nb", "a\tb", "\t", "a\r\nb", "a\x01z", "a\x7F", "\xD0\x9F\xD1\x80\xD0\xB8 1",
                             "a\xC2\xA0z", "abc \xD7\x90\xD7\x91 12", "\xE4\xB8\xAD\xE6\x96\x87 text", "e\xCC\x81 f",
                             "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD ok", "bad \xFF utf"}) {
        compare(text);
    }
}

} // namespace
