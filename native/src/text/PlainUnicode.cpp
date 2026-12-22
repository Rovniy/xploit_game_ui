#include "text/PlainUnicode.h"

#include <include/private/base/SkTArray.h>
#include <modules/skunicode/include/SkUnicode.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace xgu::text {
namespace {

// Characters that ICU's line breaking (UAX #14) treats alike.
enum Class : uint16_t {
    kSpace = 1 << 0,
    kLetter = 1 << 1, // and the signs that behave like one
    kDigit = 1 << 2,
    kQuote = 1 << 3,
    kOpen = 1 << 4,
    kClose = 1 << 5,
    kBrace = 1 << 6, // the closing one
    kExclamation = 1 << 7,
    kInfix = 1 << 8,
    kSlash = 1 << 9,
    kHyphen = 1 << 10,
    kPrefix = 1 << 11,
    kBar = 1 << 12,
};

constexpr uint16_t classOf(char c) {
    switch (c) {
    case ' ': return kSpace;
    case '"': case '\'': return kQuote;
    case '(': case '[': case '{': return kOpen;
    case ')': case ']': return kClose;
    case '}': return kBrace;
    case '!': case '?': return kExclamation;
    case ',': case '.': case ':': case ';': return kInfix;
    case '/': return kSlash;
    case '-': return kHyphen;
    case '$': case '%': case '+': case '\\': return kPrefix;
    case '|': return kBar;
    default: break;
    }
    if (c >= '0' && c <= '9') {
        return kDigit;
    }
    return c > ' ' && c < 0x7F ? kLetter : 0; // 0: not printable ASCII
}

// What must not follow a character for the simple rule to hold: that a line breaks
// between words, after the spaces and nowhere else. "and/or" breaks after the slash,
// "( a" does not break after the space. PlainUnicodeTest compares this with ICU.
constexpr uint16_t exceptionsAfter(uint16_t before) {
    switch (before) {
    case kSpace: return kExclamation | kClose | kBrace | kInfix | kSlash;
    case kOpen: return kSpace;
    case kPrefix: case kClose: case kInfix: return kPrefix | kOpen;
    case kHyphen: return kLetter | kPrefix | kOpen;
    case kExclamation: case kSlash: case kBar: case kBrace: return kLetter | kDigit | kPrefix | kOpen;
    default: return 0;
    }
}

struct Entry {
    uint16_t own = 0;
    uint16_t exceptions = 0;
};

constexpr std::array<Entry, 128> kAscii = [] {
    std::array<Entry, 128> table{};
    for (size_t c = 0; c < table.size(); ++c) {
        const uint16_t own = classOf(static_cast<char>(c));
        table[c] = Entry{own, exceptionsAfter(own)};
    }
    return table;
}();

// Letters written from left to right that are a character of their own and that nothing
// but a space breaks: those of two bytes in UTF-8, without the signs, the combining
// marks and the numbers among them.
constexpr bool isLetterOfTwoBytes(uint32_t c) {
    return (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) || // Latin
           (c >= 0x388 && c <= 0x3FF && c != 0x3F6) ||            // Greek
           (c >= 0x400 && c <= 0x481) || (c >= 0x48A && c <= 0x52F); // Cyrillic
}

// The character at `at`, and how many bytes it has; a class of 0 is one for ICU.
struct Next {
    Entry entry;
    int bytes = 1;
};
Next readAt(const char* text, int at, int length) {
    const auto first = static_cast<unsigned char>(text[at]);
    if (first < 0x80) {
        return Next{kAscii[first], 1};
    }
    if ((first & 0xE0) == 0xC0 && at + 1 < length) {
        const auto second = static_cast<unsigned char>(text[at + 1]);
        if ((second & 0xC0) == 0x80 && isLetterOfTwoBytes((first & 0x1Fu) << 6 | (second & 0x3Fu))) {
            return Next{Entry{kLetter, exceptionsAfter(kLetter)}, 2};
        }
    }
    return Next{};
}

bool isPlain(const char* text, int length) {
    for (int i = 0; i < length;) {
        const Next next = readAt(text, i, length);
        if (next.entry.own == 0) {
            return false;
        }
        i += next.bytes;
    }
    return length > 0;
}

bool breaksOnlyBetweenWords(const char* text, int length) {
    uint16_t exceptions = 0;
    for (int i = 0; i < length;) {
        const Next next = readAt(text, i, length);
        if (next.entry.own == 0 || (next.entry.own & exceptions) != 0) {
            return false;
        }
        exceptions = next.entry.exceptions;
        i += next.bytes;
    }
    return length > 0;
}

class PlainUnicode final : public SkUnicode {
public:
    explicit PlainUnicode(sk_sp<SkUnicode> icu) : icu_(std::move(icu)) {}

    bool getBidiRegions(const char utf8[], int utf8Units, TextDirection dir,
                        std::vector<BidiRegion>* results) override {
        if (dir == TextDirection::kLTR && isPlain(utf8, utf8Units)) {
            results->emplace_back(0, static_cast<Position>(utf8Units), BidiLevel{0});
            return true;
        }
        return icu_->getBidiRegions(utf8, utf8Units, dir, results);
    }

    bool computeCodeUnitFlags(char utf8[], int utf8Units, bool replaceTabs,
                              skia_private::TArray<CodeUnitFlags, true>* results) override {
        if (!breaksOnlyBetweenWords(utf8, utf8Units)) {
            return icu_->computeCodeUnitFlags(utf8, utf8Units, replaceTabs, results);
        }
        results->clear();
        results->reserve(utf8Units + 1);
        bool afterSpace = true; // ICU counts both ends of the text as places to break at
        for (int i = 0; i < utf8Units; ++i) {
            int flags = kNoCodeUnitFlag;
            if ((utf8[i] & 0xC0) != 0x80) { // not the second byte of a letter
                const bool space = utf8[i] == ' ';
                flags = kGraphemeStart;
                if (afterSpace && (!space || i == 0)) {
                    flags |= kSoftLineBreakBefore;
                }
                if (space) {
                    flags |= kPartOfIntraWordBreak | kPartOfWhiteSpaceBreak;
                }
                afterSpace = space;
            }
            results->push_back(static_cast<CodeUnitFlags>(flags));
        }
        results->push_back(static_cast<CodeUnitFlags>(kGraphemeStart | kSoftLineBreakBefore));
        return true;
    }
    bool computeCodeUnitFlags(char16_t utf16[], int utf16Units, bool replaceTabs,
                              skia_private::TArray<CodeUnitFlags, true>* results) override {
        return icu_->computeCodeUnitFlags(utf16, utf16Units, replaceTabs, results);
    }

    // Everything else is asked for less often, or per character.
    SkString toUpper(const SkString& text) override { return icu_->toUpper(text); }
    SkString toUpper(const SkString& text, const char* locale) override { return icu_->toUpper(text, locale); }
    bool isControl(SkUnichar c) override { return icu_->isControl(c); }
    bool isWhitespace(SkUnichar c) override { return icu_->isWhitespace(c); }
    bool isSpace(SkUnichar c) override { return icu_->isSpace(c); }
    bool isTabulation(SkUnichar c) override { return icu_->isTabulation(c); }
    bool isHardBreak(SkUnichar c) override { return icu_->isHardBreak(c); }
    bool isEmoji(SkUnichar c) override { return icu_->isEmoji(c); }
    bool isEmojiComponent(SkUnichar c) override { return icu_->isEmojiComponent(c); }
    bool isEmojiModifierBase(SkUnichar c) override { return icu_->isEmojiModifierBase(c); }
    bool isEmojiModifier(SkUnichar c) override { return icu_->isEmojiModifier(c); }
    bool isRegionalIndicator(SkUnichar c) override { return icu_->isRegionalIndicator(c); }
    bool isIdeographic(SkUnichar c) override { return icu_->isIdeographic(c); }
    std::unique_ptr<SkBidiIterator> makeBidiIterator(const uint16_t text[], int count,
                                                     SkBidiIterator::Direction direction) override {
        return icu_->makeBidiIterator(text, count, direction);
    }
    std::unique_ptr<SkBidiIterator> makeBidiIterator(const char text[], int count,
                                                     SkBidiIterator::Direction direction) override {
        return icu_->makeBidiIterator(text, count, direction);
    }
    std::unique_ptr<SkBreakIterator> makeBreakIterator(const char locale[], BreakType type) override {
        return icu_->makeBreakIterator(locale, type);
    }
    std::unique_ptr<SkBreakIterator> makeBreakIterator(BreakType type) override {
        return icu_->makeBreakIterator(type);
    }
    bool getWords(const char utf8[], int utf8Units, const char* locale, std::vector<Position>* results) override {
        return icu_->getWords(utf8, utf8Units, locale, results);
    }
    bool getUtf8Words(const char utf8[], int utf8Units, const char* locale,
                      std::vector<Position>* results) override {
        return icu_->getUtf8Words(utf8, utf8Units, locale, results);
    }
    bool getSentences(const char utf8[], int utf8Units, const char* locale,
                      std::vector<Position>* results) override {
        return icu_->getSentences(utf8, utf8Units, locale, results);
    }
    void reorderVisual(const BidiLevel levels[], int count, int32_t logicalFromVisual[]) override {
        icu_->reorderVisual(levels, count, logicalFromVisual);
    }

private:
    const sk_sp<SkUnicode> icu_;
};

} // namespace

sk_sp<SkUnicode> withPlainTextFastPath(sk_sp<SkUnicode> icu) {
    return icu ? sk_make_sp<PlainUnicode>(std::move(icu)) : nullptr;
}

} // namespace xgu::text
