#pragma once

#include "core/RefCounted.h"
#include "css/ComputedStyle.h"

#include <modules/skparagraph/include/Paragraph.h>
#include <modules/skparagraph/include/TextStyle.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class SkFont;

namespace xgu::text {

class DocumentFonts;

// The measures of a font that decide the height of a line, in whole pixels
// like in a browser.
struct FontBox {
    float ascent = 0.0f;
    float descent = 0.0f;
    float lineGap = 0.0f;
    float xHeight = 0.0f;
    uint32_t face = 0;
};
FontBox measureFont(const SkFont& font, float pixelRatio);

// How far something reaches above and below the baseline of its line.
struct Extent {
    float above = 0.0f;
    float below = 0.0f;
    void unite(const Extent& other);
};

// What the setting of a text takes from the style of an element. Elements that agree
// in all of it share one object, so comparing two texts compares pointers.
struct ShapingStyle final : RefCounted {
    std::vector<std::string> families;
    float fontSize = 0.0f;
    int fontWeight = 0;
    css::FontStyle fontStyle = css::FontStyle::Normal;
    float letterSpacing = 0.0f;
    float lineHeight = 0.0f;
    uint8_t decorationLine = css::kDecorationNone;
    css::Color decorationColor;
    std::vector<css::TextShadow> shadows; // with their colours resolved

    skia::textlayout::TextStyle skia; // without the line height, see InlineContent::placeLines()
    FontBox font;

    explicit ShapingStyle(const css::StyleValues& style);
    bool matches(const css::StyleValues& style) const;
};

// Text that came from a font other than the one its style asks for.
struct Fallback {
    size_t byteStart = 0;
    size_t byteEnd = 0;
    Extent extent;
};

// A line, relative to the top of the paragraph.
struct LineBox {
    float top = 0.0f;
    float height = 0.0f;
    float baseline = 0.0f;
    float letterShift = 0.0f; // see InlineContent::placeLines()
    size_t byteStart = 0; // what is on it, the line break included
    size_t byteEnd = 0;
    size_t lettersEnd = 0; // without the blanks at its end
    float blanks = 0.0f;   // how wide those are, which may stick out of the box
};

// Everything besides the letters that decides how a text is set.
struct TextSetting {
    struct Run {
        size_t length = 0; // in bytes; 0 for a hole in the text
        RefPtr<const ShapingStyle> style;
        bool ownPaint = false; // begins with another element than the run before
        // The hole.
        float width = 0.0f;
        float height = 0.0f;
        float baseline = 0.0f;
        css::VerticalAlign align = css::VerticalAlign::Baseline;
        RefPtr<const ShapingStyle> around; // what it is centred on, with `middle`

        bool operator==(const Run& other) const = default;
    };
    // An inline element makes the lines it is on as high as its own line height.
    struct Element {
        size_t first = 0; // the runs [first, last)
        size_t last = 0;
        RefPtr<const ShapingStyle> style;

        bool operator==(const Element& other) const = default;
    };
    std::vector<Run> runs;
    std::vector<Element> elements;
    RefPtr<const ShapingStyle> base; // of the block, for the least height of a line
    css::TextAlign align = css::TextAlign::Start;
    bool wraps = true;
    bool ellipsis = false; // in the place of the letters that do not fit
    bool shrinks = false;  // the least width is nothing, as `text-overflow` says

    bool operator==(const TextSetting& other) const = default;
};

// A text that has been shaped, broken into lines and measured. The lines keep what they
// painted, so they have to stay where they are: whatever moves one is in TextSetting.
struct ShapedText {
    std::unique_ptr<skia::textlayout::Paragraph> paragraph;
    std::vector<LineBox> lines;
    std::vector<Fallback> fallbacks;
    bool fallbacksKnown = false;
    float laidOutWidth = -1.0f; // negative: not known, here and below
    float naturalWidth = -1.0f;
    float minContentWidth = -1.0f;
    float lineExtent = 0.0f;
    float height = 0.0f;
    uint32_t fontGeneration = 0;
    bool common = false; // there are more like it, so skparagraph should keep a copy
};

// The shaped texts of a document that no box shows any more. A page that writes a list
// anew has the same texts in new elements, and shaping them again would be most of
// what that costs. So a box leaves its text here, and the next one with the same text,
// set in the same way, takes it. A text is only ever in one place: laying it out at
// another width changes it.
//
// Between two layouts only the last few stay. While a layout runs there may be as
// many as the page had, because the old boxes go before the new ones are measured.
class ShapedTexts {
public:
    // `fonts` are those of the document. `pixelRatio` is the number of device pixels in
    // a CSS px: fonts are measured in whole device pixels.
    ShapedTexts(DocumentFonts& fonts, float pixelRatio) : fonts_(fonts), pixelRatio_(pixelRatio) {}

    DocumentFonts& fonts() const { return fonts_; }
    float pixelRatio() const { return pixelRatio_; }

    RefPtr<const ShapingStyle> styleFor(const css::StyleValues& style);

    void park(std::string text, TextSetting setting, ShapedText shaped);
    // Without a paragraph when there is none like it.
    ShapedText take(std::string_view text, const TextSetting& setting);

    // At the end of a layout: lets go of what was not taken, but for the last few.
    void trim();
    size_t parked() const { return parked_.size(); }

    // A shaped text takes about 15 KB, and 140 bytes more for every letter: what stays
    // is 4 MB at most.
    static constexpr size_t kKeptTexts = 128;
    static constexpr size_t kKeptBytes = 16 * 1024; // of the text itself
    static constexpr size_t kMostTexts = 4096;      // while a layout runs
    static constexpr size_t kMostBytes = 256 * 1024;

private:
    struct Parked {
        size_t hash = 0;
        std::string text;
        TextSetting setting;
        ShapedText shaped;
    };
    using Place = std::list<Parked>::iterator;

    void checkFonts();
    void drop(Place place);
    void dropDownTo(size_t texts, size_t bytes);

    DocumentFonts& fonts_;
    const float pixelRatio_;
    std::list<Parked> parked_; // the one that came last in front
    std::unordered_multimap<size_t, Place> byHash_;
    size_t bytes_ = 0;
    std::array<size_t, 256> missedLately_{}; // hashes, each in the place its last bits say
    std::unordered_multimap<size_t, RefPtr<ShapingStyle>> styles_;
    size_t stylesBeforePurge_ = 64;
    uint32_t fontGeneration_ = 0;
};

} // namespace xgu::text
