#pragma once

#include "css/CssValue.h"

#include <include/core/SkRect.h>
#include <include/core/SkRefCnt.h>
#include <include/core/SkTextBlob.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace xgu::text {
class DocumentFonts;
}

// The text of a 2d context: its font, and lines shaped for fillText,
// strokeText and measureText.
namespace xgu::paint {

// The font of a context, from the CSS `font` shorthand, resolved.
struct CanvasFont {
    std::string text = "10px sans-serif"; // what `font` reads
    float size = 10.0f;                   // in the units of the page
    int weight = 400;
    bool italic = false;
    std::vector<std::string> families{"sans-serif"};
};

// What em, rem, % and vw are, asked for only when a value has such a unit: the
// answer takes a layout when the page has changed since the last one.
using LengthSource = std::function<css::LengthContext()>;

// `value` read as the CSS `font` shorthand, as a browser does for a canvas: em
// and % of the font size that `lengths` says, the line height dropped. Nullopt
// for what a browser ignores: no size or no family, a global keyword, var().
std::optional<CanvasFont> parseCanvasFont(std::string_view value, const LengthSource& lengths);

// letterSpacing or wordSpacing: what the getter reads, and the length, in px
// and in em of the font it is drawn with.
struct CanvasSpacing {
    std::string text = "0px";
    float px = 0.0f;
    float em = 0.0f;

    float resolve(float fontSize) const { return px + em * fontSize; }
};

// A CSS length, as a browser takes it for letterSpacing; nullopt for what is
// not one, `normal` and percentages included.
std::optional<CanvasSpacing> parseCanvasSpacing(std::string_view value, const LengthSource& lengths);

// One line, shaped. x runs from the start of the line to the right, and y down
// from the alphabetic baseline.
struct ShapedLine {
    sk_sp<SkTextBlob> blob; // null when there is nothing to draw
    float width = 0.0f;     // the advance
    SkRect ink = SkRect::MakeEmpty();
    // Of the first font of the list there is, up from the alphabetic baseline:
    // the font box, the em square, and the other baselines (ideographic is the
    // descent, so negative).
    float ascent = 0.0f;
    float descent = 0.0f;
    float emAscent = 0.0f;
    float emDescent = 0.0f;
    float hanging = 0.0f;
    float ideographic = 0.0f;
};

struct TextSpacing {
    float letter = 0.0f;
    float word = 0.0f;
};

// Shapes lines and keeps the last ones, so that labels drawn again in every
// frame are not shaped again.
class TextShaper {
public:
    // `fonts` are those of the document of the canvas. `text` is one line: the caller
    // has made every ASCII space a space.
    std::shared_ptr<const ShapedLine> shape(text::DocumentFonts& fonts, const std::string& text, const CanvasFont& font,
                                            bool rightToLeft, TextSpacing spacing);

private:
    std::shared_ptr<const ShapedLine> shapeNow(text::DocumentFonts& fonts, const std::string& text,
                                               const CanvasFont& font, bool rightToLeft, TextSpacing spacing) const;

    std::unordered_map<std::string, std::shared_ptr<const ShapedLine>> lines_;
    uint32_t generation_ = 0; // of the fonts the lines were shaped with
};

} // namespace xgu::paint
