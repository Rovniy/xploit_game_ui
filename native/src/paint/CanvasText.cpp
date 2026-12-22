#include "paint/CanvasText.h"

#include "css/StyleSheet.h"
#include "text/FontManager.h"

#include <include/core/SkFont.h>
#include <include/core/SkFontMetrics.h>
#include <include/core/SkFontStyle.h>
#include <include/core/SkTypeface.h>
#include <modules/skparagraph/include/FontCollection.h>
#include <modules/skparagraph/include/Paragraph.h>
#include <modules/skparagraph/include/ParagraphBuilder.h>
#include <modules/skparagraph/include/ParagraphStyle.h>
#include <modules/skparagraph/include/TextStyle.h>
#include <modules/skunicode/include/SkUnicode.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace xgu::paint {
namespace {

using namespace skia::textlayout;

// Lines kept by a shaper. A page that draws more different lines than this in
// a frame shapes some of them again.
constexpr size_t kKeptLines = 256;
// Wider than any line, which never wraps.
constexpr float kUnboundedWidth = 1.0e6f;

bool isGlobalKeyword(const css::CssValue& value) {
    return value.isKeyword("inherit") || value.isKeyword("initial") || value.isKeyword("unset") ||
           value.isKeyword("revert");
}

// A size as the getter writes it: 10px, 13.5px.
std::string pixels(float value) {
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%.4f", static_cast<double>(value));
    std::string text = buffer;
    text.erase(text.find_last_not_of('0') + 1);
    if (text.back() == '.') {
        text.pop_back();
    }
    return text + "px";
}

// Families as the getter writes them: a name that was quoted stays quoted.
std::string familiesText(const css::CssValue& value, std::vector<std::string>& names) {
    std::string text;
    for (const css::CssValue& entry : value.items) {
        if (entry.items.empty()) {
            continue;
        }
        const css::CssValue& name = entry.items.front();
        const bool quoted = name.type == css::ValueType::String;
        names.push_back(quoted ? name.text : name.keyword.string());
        text += (text.empty() ? "" : ", ") + (quoted ? "\"" + name.text + "\"" : names.back());
    }
    return text;
}

float resolve(const css::Length& length, const LengthSource& lengths, float fallback) {
    return length.isPx() ? length.value : css::resolveLength(length, lengths(), fallback);
}

float resolveSize(const css::CssValue& value, const LengthSource& lengths) {
    if (!value.isLength()) {
        return -1.0f;
    }
    if (value.length.isPercent()) {
        return lengths().fontSize * value.length.value / 100.0f;
    }
    return resolve(value.length, lengths, -1.0f);
}

int16_t readInt16(const uint8_t* bytes) {
    return static_cast<int16_t>((bytes[0] << 8) | bytes[1]);
}

// The em square of the font, from the typographic ascender and descender of its
// OS/2 table, or else from its ascent and descent, as a browser takes it.
void setEmSquare(const SkTypeface* typeface, float size, float ascent, float descent, ShapedLine& line) {
    float up = ascent;
    float down = descent;
    uint8_t bytes[4];
    if (typeface &&
        typeface->getTableData(SkSetFourByteTag('O', 'S', '/', '2'), 68, sizeof(bytes), bytes) == sizeof(bytes)) {
        const float typoAscender = readInt16(bytes);
        const float typoDescender = readInt16(bytes + 2);
        if (typoAscender > 0.0f || typoDescender < 0.0f) {
            up = typoAscender;
            down = -typoDescender;
        }
    }
    const float height = up + down;
    line.emAscent = height > 0.0f ? size * up / height : size;
    line.emDescent = size - line.emAscent;
}

} // namespace

std::optional<CanvasFont> parseCanvasFont(std::string_view value, const LengthSource& lengths) {
    css::DeclarationBlock block;
    if (!css::parseDeclaration("font", value, block) || block.empty()) {
        return std::nullopt;
    }
    CanvasFont font;
    const css::CssValue* family = nullptr;
    const css::CssValue* size = nullptr;
    for (const css::Declaration& declaration : block) {
        const css::CssValue& item = declaration.value;
        if (item.type == css::ValueType::Raw || isGlobalKeyword(item)) {
            return std::nullopt;
        }
        switch (declaration.property) {
        case css::PropertyId::FontStyle:
            font.italic = item.isKeyword("italic") || item.isKeyword("oblique");
            break;
        case css::PropertyId::FontWeight:
            font.weight = static_cast<int>(std::clamp(item.length.value, 1.0f, 1000.0f));
            break;
        case css::PropertyId::FontSize:
            size = &item;
            break;
        case css::PropertyId::FontFamily:
            family = &item;
            break;
        default:
            break;
        }
    }
    if (!size || !family) {
        return std::nullopt;
    }
    font.size = resolveSize(*size, lengths);
    if (!(font.size >= 0.0f)) {
        return std::nullopt;
    }
    font.families.clear();
    const std::string families = familiesText(*family, font.families);
    if (font.families.empty()) {
        return std::nullopt;
    }
    font.text.clear();
    if (font.italic) {
        font.text = "italic ";
    }
    if (font.weight == 700) {
        font.text += "bold ";
    } else if (font.weight != 400) {
        font.text += std::to_string(font.weight) + " ";
    }
    font.text += pixels(font.size) + " " + families;
    return font;
}

std::optional<CanvasSpacing> parseCanvasSpacing(std::string_view value, const LengthSource& lengths) {
    // `normal` is a length of 0 to CSS, which the parser makes of it, and
    // nothing to a canvas.
    std::string word;
    for (const char c : value) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f') {
            word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    if (word == "normal") {
        return std::nullopt;
    }
    css::DeclarationBlock block;
    if (!css::parseDeclaration("letter-spacing", value, block) || block.size() != 1) {
        return std::nullopt;
    }
    const css::CssValue& item = block.front().value;
    if (!item.isLength() || item.length.isRelative()) {
        return std::nullopt;
    }
    CanvasSpacing spacing;
    spacing.text = css::serializeValue(item);
    if (item.length.unit == css::LengthUnit::Em) {
        spacing.em = item.length.value; // of the font it is drawn with
    } else {
        spacing.px = resolve(item.length, lengths, 0.0f);
    }
    return spacing;
}

std::shared_ptr<const ShapedLine> TextShaper::shape(text::DocumentFonts& fonts, const std::string& text,
                                                    const CanvasFont& font, bool rightToLeft, TextSpacing spacing) {
    const uint32_t generation = fonts.generation();
    if (generation != generation_) {
        lines_.clear();
        generation_ = generation;
    }
    std::string key = font.text;
    char numbers[64];
    std::snprintf(numbers, sizeof(numbers), "|%d|%a|%a|", rightToLeft ? 1 : 0, static_cast<double>(spacing.letter),
                  static_cast<double>(spacing.word));
    key += numbers;
    key += text;
    if (const auto found = lines_.find(key); found != lines_.end()) {
        return found->second;
    }
    if (lines_.size() >= kKeptLines) {
        lines_.clear();
    }
    std::shared_ptr<const ShapedLine> line = shapeNow(fonts, text, font, rightToLeft, spacing);
    lines_.emplace(std::move(key), line);
    return line;
}

std::shared_ptr<const ShapedLine> TextShaper::shapeNow(text::DocumentFonts& fonts, const std::string& text,
                                                       const CanvasFont& font, bool rightToLeft,
                                                       TextSpacing spacing) const {
    auto line = std::make_shared<ShapedLine>();
    text::FontManager& manager = text::FontManager::instance();
    const sk_sp<FontCollection> collection = fonts.fontCollection();
    std::vector<SkString> families;
    for (const std::string& family : font.families) {
        families.emplace_back(family.c_str());
    }
    families.emplace_back(manager.defaultFamily().c_str());
    const SkFontStyle style(font.weight, SkFontStyle::kNormal_Width,
                            font.italic ? SkFontStyle::kItalic_Slant : SkFontStyle::kUpright_Slant);

    // The first font there is sets the baselines, also for a line drawn in
    // another one.
    const std::vector<sk_sp<SkTypeface>> typefaces = collection->findTypefaces(families, style);
    const sk_sp<SkTypeface> first = typefaces.empty() ? collection->defaultFallback() : typefaces.front();
    SkFont primary(first, font.size);
    SkFontMetrics metrics;
    primary.getMetrics(&metrics);
    // Whole pixels, as a browser has them outside macOS.
    line->ascent = std::round(-metrics.fAscent);
    line->descent = std::round(metrics.fDescent);
    line->hanging = line->ascent * 0.8f;
    line->ideographic = -line->descent;
    setEmSquare(first.get(), font.size, line->ascent, line->descent, *line);
    if (text.empty() || font.size <= 0.0f) {
        return line;
    }

    TextStyle textStyle;
    textStyle.setFontFamilies(families);
    textStyle.setFontSize(font.size);
    textStyle.setFontStyle(style);
    textStyle.setLetterSpacing(spacing.letter);
    textStyle.setWordSpacing(spacing.word);
    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextStyle(textStyle);
    paragraphStyle.setTextDirection(rightToLeft ? TextDirection::kRtl : TextDirection::kLtr);
    paragraphStyle.setTextAlign(TextAlign::kLeft);
    paragraphStyle.setApplyRoundingHack(false);
    std::unique_ptr<ParagraphBuilder> builder = ParagraphBuilder::make(paragraphStyle, collection, manager.unicode());
    if (!builder) {
        return line;
    }
    builder->pushStyle(textStyle);
    builder->addText(text.data(), text.size());
    std::unique_ptr<Paragraph> paragraph = builder->Build();
    paragraph->layout(kUnboundedWidth);
    line->width = paragraph->getMaxIntrinsicWidth();

    SkTextBlobBuilder blob;
    std::vector<SkRect> bounds;
    paragraph->visit([&](int lineNumber, const Paragraph::VisitorInfo* info) {
        if (!info || lineNumber != 0 || info->count <= 0) {
            return;
        }
        const SkTextBlobBuilder::RunBuffer& run = blob.allocRunPos(info->font, info->count);
        std::memcpy(run.glyphs, info->glyphs, sizeof(SkGlyphID) * static_cast<size_t>(info->count));
        bounds.resize(static_cast<size_t>(info->count));
        // Measured as a browser on Windows measures, with the outset of
        // ClearType, though the canvas draws in grey as a browser does.
        SkFont measured = info->font;
        measured.setEdging(SkFont::Edging::kSubpixelAntiAlias);
        measured.getBounds({info->glyphs, static_cast<size_t>(info->count)}, bounds, nullptr);
        SkPoint* positions = run.points();
        for (int i = 0; i < info->count; ++i) {
            // The blob is drawn on the baseline the paragraph rounded, so y is
            // from there; skparagraph puts half of the letter spacing in front of
            // a letter, where a browser puts all of it after.
            positions[i] = {info->origin.x() + info->positions[i].x() - spacing.letter / 2.0f, info->positions[i].y()};
            SkRect glyph = bounds[static_cast<size_t>(i)];
            if (!glyph.isEmpty()) {
                glyph.offset(positions[i]);
                line->ink.join(glyph);
            }
        }
    });
    line->blob = blob.make();
    return line;
}

} // namespace xgu::paint
