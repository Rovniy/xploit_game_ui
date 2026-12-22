#include "text/InlineContent.h"

#include "core/Log.h"
#include "dom/Document.h"
#include "dom/TextControl.h"
#include "text/FontManager.h"

#include <include/core/SkCanvas.h>
#include <include/core/SkFontStyle.h>
#include <include/core/SkPaint.h>
#include <include/core/SkFontMetrics.h>
#include <include/core/SkTypeface.h>
#include <modules/skparagraph/include/ParagraphBuilder.h>
#include <modules/skparagraph/include/ParagraphStyle.h>
#include <modules/skparagraph/include/TextStyle.h>
// Not part of the public interface: the only way to move a line.
#include <modules/skparagraph/src/ParagraphImpl.h>
#include <modules/skparagraph/src/ParagraphPainterImpl.h>
#include <modules/skparagraph/src/TextLine.h>

#include <algorithm>
#include <cmath>
#include <limits>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace xgu::text {
namespace {

using namespace skia::textlayout;

bool isHtmlSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

SkColor toSkColor(const css::Color& color) { return static_cast<SkColor>(color.toArgb()); }

SkFontStyle toSkFontStyle(const css::StyleValues& style) {
    const SkFontStyle::Slant slant = style.fontStyle == css::FontStyle::Normal ? SkFontStyle::kUpright_Slant
                                                                              : SkFontStyle::kItalic_Slant;
    return SkFontStyle(style.fontWeight, SkFontStyle::kNormal_Width, slant);
}

std::vector<SkString> toFontFamilies(const css::StyleValues& style) {
    std::vector<SkString> families;
    for (const std::string& family : style.fontFamily) {
        families.emplace_back(family.c_str());
    }
    if (families.empty()) {
        families.emplace_back(FontManager::instance().defaultFamily().c_str());
    }
    return families;
}

// Without the line height, which placeLines() takes care of. The colour is for the
// shadows; the letters get theirs in paint().
TextStyle toTextStyle(const css::StyleValues& style) {
    TextStyle textStyle;
    textStyle.setColor(toSkColor(style.color));
    textStyle.setFontSize(style.fontSize);
    textStyle.setFontStyle(toSkFontStyle(style));
    textStyle.setLetterSpacing(style.letterSpacing);
    textStyle.setFontFamilies(toFontFamilies(style));
    if (style.textDecorationLine != css::kDecorationNone) {
        int decoration = TextDecoration::kNoDecoration;
        if (style.textDecorationLine & css::kDecorationUnderline) decoration |= TextDecoration::kUnderline;
        if (style.textDecorationLine & css::kDecorationOverline) decoration |= TextDecoration::kOverline;
        if (style.textDecorationLine & css::kDecorationLineThrough) decoration |= TextDecoration::kLineThrough;
        textStyle.setDecoration(static_cast<TextDecoration>(decoration));
        textStyle.setDecorationColor(toSkColor(style.textDecorationColor));
    }
    // skparagraph paints the shadows in the order they were added, each on top of
    // the one before; CSS puts the first one on top, so they go in reversed.
    for (auto shadow = style.textShadow.rbegin(); shadow != style.textShadow.rend(); ++shadow) {
        const css::Color color = shadow->resolvedColor(style.color);
        if (color.isTransparent()) {
            continue;
        }
        // CSS blur radius is roughly two standard deviations, as for box-shadow.
        textStyle.addShadow(TextShadow(toSkColor(color), SkPoint::Make(shadow->offsetX, shadow->offsetY),
                                       shadow->blur / 2.0f));
    }
    return textStyle;
}

TextAlign toTextAlign(css::TextAlign align) {
    switch (align) {
    case css::TextAlign::Left:
    case css::TextAlign::Start:
        return TextAlign::kLeft;
    case css::TextAlign::Right:
        return TextAlign::kRight;
    case css::TextAlign::Center:
        return TextAlign::kCenter;
    case css::TextAlign::Justify:
        return TextAlign::kJustify;
    }
    return TextAlign::kLeft;
}

// Case mapping for every script, not just ASCII: a menu in Greek or Cyrillic is
// uppercased like an English one. Windows maps one code unit to one code unit,
// so a sharp s stays as it is.
void mapCase(std::u16string& text, size_t start, size_t length, bool upper) {
    if (length == 0) {
        return;
    }
    std::wstring mapped(length, L'\0');
    const int written = LCMapStringEx(LOCALE_NAME_INVARIANT,
                                      (upper ? LCMAP_UPPERCASE : LCMAP_LOWERCASE) | LCMAP_LINGUISTIC_CASING,
                                      reinterpret_cast<const wchar_t*>(text.data() + start), static_cast<int>(length),
                                      mapped.data(), static_cast<int>(length), nullptr, nullptr, 0);
    if (written == static_cast<int>(length)) {
        std::copy(mapped.begin(), mapped.end(), text.begin() + static_cast<ptrdiff_t>(start));
    }
}

PlaceholderAlignment toPlaceholderAlignment(css::VerticalAlign align) {
    switch (align) {
    case css::VerticalAlign::Baseline:
        return PlaceholderAlignment::kBaseline;
    case css::VerticalAlign::Top:
        return PlaceholderAlignment::kTop;
    case css::VerticalAlign::Middle:
        return PlaceholderAlignment::kMiddle;
    case css::VerticalAlign::Bottom:
        return PlaceholderAlignment::kBottom;
    }
    return PlaceholderAlignment::kBaseline;
}

// What stands in the text of a paragraph for a placeholder: U+FFFC in UTF-8.
constexpr size_t kPlaceholderBytes = 3;

ParagraphImpl& implementationOf(Paragraph& paragraph) { return static_cast<ParagraphImpl&>(paragraph); }

size_t utf16Units(std::string_view utf8) {
    size_t units = 0;
    for (const char c : utf8) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte & 0xC0) == 0x80) {
            continue; // continuation byte
        }
        units += byte >= 0xF0 ? 2 : 1; // outside the BMP takes a surrogate pair
    }
    return units;
}

// A line is never laid out wider than this; skparagraph works in floats and
// loses pixels far away from the origin.
constexpr float kUnboundedWidth = 1.0e6f;

// Widths are whole multiples of this, like in a browser, and a paragraph gets
// one more than it was measured with: what the layout does to a width on the way
// back must not wrap the last word.
constexpr float kWidthUnit = 1.0f / 64.0f;

float roundWidthUp(float width) { return std::ceil(width / kWidthUnit - 1.0e-3f) * kWidthUnit; }

} // namespace

InlineRole inlineRole(const dom::Element& element) {
    const css::ComputedStyle* style = element.computedStyle();
    if (!style || style->display == css::Display::None) {
        return InlineRole::Hidden;
    }
    if (style->position == css::PositionType::Absolute || style->position == css::PositionType::Fixed) {
        return InlineRole::OutOfFlow;
    }
    const bool flows = style->display == css::Display::Inline || style->display == css::Display::Contents;
    if (flows && element.knownTag() != html::HtmlTag::Img && element.knownTag() != html::HtmlTag::Canvas &&
        !element.isTextControl()) {
        return InlineRole::Text;
    }
    return InlineRole::Atomic;
}

std::string applyTextTransform(std::string_view text, css::TextTransform transform) {
    if (transform == css::TextTransform::None || text.empty()) {
        return std::string(text);
    }
    std::u16string units = dom::utf8ToUtf16(text);
    if (transform == css::TextTransform::Capitalize) {
        bool atWordStart = true;
        for (size_t i = 0; i < units.size(); ++i) {
            const char16_t c = units[i];
            const bool space = c < 0x80 && isHtmlSpace(static_cast<char>(c));
            if (atWordStart && !space) {
                mapCase(units, i, 1, true);
            }
            atWordStart = space;
        }
    } else {
        mapCase(units, 0, units.size(), transform == css::TextTransform::Uppercase);
    }
    return dom::utf16ToUtf8(units);
}

std::string processWhiteSpace(std::string_view text, css::WhiteSpace mode, bool trimLeading, bool trimTrailing) {
    const bool collapse = mode == css::WhiteSpace::Normal || mode == css::WhiteSpace::NoWrap ||
                          mode == css::WhiteSpace::PreLine;
    const bool keepNewlines = mode == css::WhiteSpace::Pre || mode == css::WhiteSpace::PreWrap ||
                              mode == css::WhiteSpace::PreLine;
    if (!collapse) {
        return std::string(text);
    }

    std::string result;
    result.reserve(text.size());
    bool pendingSpace = trimLeading;
    for (char c : text) {
        if (isHtmlSpace(c)) {
            if (keepNewlines && c == '\n') {
                while (!result.empty() && result.back() == ' ') {
                    result.pop_back();
                }
                result.push_back('\n');
                pendingSpace = true;
                continue;
            }
            pendingSpace = true;
            continue;
        }
        if (pendingSpace && !result.empty()) {
            result.push_back(' ');
        } else if (pendingSpace && !trimLeading) {
            result.push_back(' ');
        }
        pendingSpace = false;
        result.push_back(c);
    }
    if (pendingSpace && !trimTrailing && (!result.empty() || !trimLeading)) {
        result.push_back(' ');
    }
    return result;
}

InlineContent::InlineContent(DocumentFonts& fonts, float pixelRatio) : fonts_(fonts), pixelRatio_(pixelRatio) {}
InlineContent::~InlineContent() = default;

bool InlineContent::wraps() const {
    if (literal_) {
        return containerStyle_ && containerStyle_->whiteSpace == css::WhiteSpace::PreWrap;
    }
    return !containerStyle_ || (containerStyle_->whiteSpace != css::WhiteSpace::NoWrap &&
                                containerStyle_->whiteSpace != css::WhiteSpace::Pre);
}

void InlineContent::addText(dom::Element& source, std::string_view text) {
    Item item;
    item.start = text_.size();
    item.length = text.size();
    item.source = &source;
    item.style = source.computedStyleRef();
    text_ += text;
    items_.push_back(std::move(item));
}

void InlineContent::addEdge(dom::Element& source, float width) {
    InlinePlaceholder edge;
    edge.width = width;
    Item item;
    item.placeholder = static_cast<int>(placeholders_.size());
    item.source = &source;
    item.style = source.computedStyleRef();
    placeholders_.push_back(edge);
    items_.push_back(std::move(item));
}

void InlineContent::collect(dom::Element& parent, size_t begin, size_t end, const css::LengthContext& context,
                            const Delegate& delegate, bool& lastWasSpace) {
    const css::ComputedStyle& style = *parent.computedStyle();
    // The children boxes are made of: ::before and ::after are the first and last.
    const size_t count = parent.boxChildCount();
    for (size_t i = begin; i < end && i < count; ++i) {
        dom::Node* child = parent.boxChildAt(i);
        if (child->isText()) {
            const auto& data = static_cast<const dom::CharacterData*>(child)->data();
            std::string piece = applyTextTransform(data, style.textTransform);
            piece = processWhiteSpace(piece, style.whiteSpace, lastWasSpace, false);
            if (!piece.empty()) {
                lastWasSpace = isHtmlSpace(piece.back());
                addText(parent, piece);
            }
            continue;
        }
        if (!child->isElement()) {
            continue;
        }
        auto& element = static_cast<dom::Element&>(*child);
        switch (inlineRole(element)) {
        case InlineRole::Hidden:
            break;
        case InlineRole::OutOfFlow:
            if (delegate.outOfFlow) {
                delegate.outOfFlow(element);
            }
            break;
        case InlineRole::Atomic: {
            layout::LayoutBox* box = delegate.atomicInline ? delegate.atomicInline(element) : nullptr;
            if (!box) {
                break;
            }
            InlinePlaceholder placeholder;
            placeholder.box = box;
            Item item;
            item.placeholder = static_cast<int>(placeholders_.size());
            item.source = &element;
            item.style = element.computedStyleRef();
            placeholders_.push_back(placeholder);
            items_.push_back(std::move(item));
            lastWasSpace = false; // a box is not collapsible white space
            break;
        }
        case InlineRole::Text: {
            if (element.knownTag() == html::HtmlTag::Br) {
                addText(parent, "\n");
                lastWasSpace = true; // the next line starts without one
                break;
            }
            const css::ComputedStyle& childStyle = *element.computedStyle();
            css::LengthContext own = context;
            own.fontSize = childStyle.fontSize;
            const auto px = [&](const css::Length& length) {
                return std::max(0.0f, css::resolveLength(length, own, 0.0f));
            };
            const size_t index = elements_.size();
            elements_.emplace_back();
            InlineElement entry;
            entry.element = &element;
            entry.first = items_.size();
            entry.marginBefore = px(childStyle.margin[css::kLeft]);
            entry.marginAfter = px(childStyle.margin[css::kRight]);
            entry.paddingTop = px(childStyle.padding[css::kTop]) + childStyle.borderWidth[css::kTop];
            entry.paddingBottom = px(childStyle.padding[css::kBottom]) + childStyle.borderWidth[css::kBottom];
            const float before =
                entry.marginBefore + px(childStyle.padding[css::kLeft]) + childStyle.borderWidth[css::kLeft];
            const float after =
                entry.marginAfter + px(childStyle.padding[css::kRight]) + childStyle.borderWidth[css::kRight];
            if (before > 0.0f) {
                entry.hasEdgeBefore = true;
                addEdge(element, before);
            }
            collect(element, 0, element.boxChildCount(), context, delegate, lastWasSpace);
            if (after > 0.0f) {
                entry.hasEdgeAfter = true;
                addEdge(element, after);
            }
            entry.last = items_.size();
            elements_[index] = std::move(entry);
            break;
        }
        }
    }
}

void InlineContent::trimTrailingSpace() {
    // The space at the end of a block is dropped. Only an atomic inline stops
    // the search: the edge of an inline element is not content.
    for (auto item = items_.rbegin(); item != items_.rend(); ++item) {
        if (item->placeholder >= 0) {
            if (placeholders_[static_cast<size_t>(item->placeholder)].box) {
                return;
            }
            continue;
        }
        const css::WhiteSpace mode = item->style->whiteSpace;
        if (mode != css::WhiteSpace::Normal && mode != css::WhiteSpace::NoWrap) {
            return;
        }
        while (item->length > 0 && text_[item->start + item->length - 1] == ' ') {
            --item->length;
        }
        if (item->length > 0) {
            // Nothing but dropped spaces can follow in text_.
            text_.resize(item->start + item->length);
            return;
        }
    }
    text_.clear();
}

void InlineContent::build(dom::Element& container, size_t begin, size_t end, const css::LengthContext& context,
                          const Delegate& delegate) {
    text_.clear();
    items_.clear();
    elements_.clear();
    placeholders_.clear();
    literal_ = false;
    containerStyle_ = container.computedStyleRef();
    if (containerStyle_) {
        bool lastWasSpace = true; // leading white space of a block is dropped
        collect(container, begin, end, context, delegate, lastWasSpace);
        trimTrailingSpace();
    }
    invalidate();
}

void InlineContent::buildLiteral(dom::Element& control, std::string utf8) {
    containerStyle_ = control.computedStyleRef();
    text_.clear();
    items_.clear();
    elements_.clear();
    placeholders_.clear();
    literal_ = true;
    if (!utf8.empty()) {
        addText(control, utf8);
    }
    invalidate();
}

void InlineContent::setPlaceholder(const layout::LayoutBox& box, float width, float height, float baseline,
                                   css::VerticalAlign align) {
    for (InlinePlaceholder& placeholder : placeholders_) {
        if (placeholder.box != &box) {
            continue;
        }
        if (placeholder.width != width || placeholder.height != height || placeholder.baseline != baseline ||
            placeholder.align != align) {
            placeholder.width = width;
            placeholder.height = height;
            placeholder.baseline = baseline;
            placeholder.align = align;
            invalidate();
        }
        return;
    }
}

bool InlineContent::paintsNothing() const {
    // Inline elements may have a background, and the ellipsis is a letter of its own.
    if (literal_ || !elements_.empty() || !containerStyle_ ||
        containerStyle_->textOverflow == css::TextOverflow::Ellipsis) {
        return false;
    }
    return std::all_of(items_.begin(), items_.end(), [this](const Item& item) {
        if (item.placeholder >= 0) {
            return true;
        }
        const auto begin = text_.begin() + static_cast<std::ptrdiff_t>(item.start);
        return item.style && item.style->textDecorationLine == css::kDecorationNone &&
               std::all_of(begin, begin + static_cast<std::ptrdiff_t>(item.length), isHtmlSpace);
    });
}

InlineContent::Outsets InlineContent::paintOutsets(float boxWidth, float boxHeight) const {
    Outsets outsets;
    const auto grow = [&](const css::ComputedStyle& style) {
        // Italics, swashes, underlines and tight line heights all put ink
        // outside the line; a third of an em covers them.
        const float ink = style.fontSize * 0.35f;
        // With a line-height below the natural one the letters overflow it.
        const float tight = std::max(0.0f, (style.fontSize * 1.2f - style.usedLineHeight()) * 0.5f) + ink;
        outsets.left = std::max(outsets.left, ink);
        outsets.right = std::max(outsets.right, ink);
        outsets.top = std::max(outsets.top, tight);
        outsets.bottom = std::max(outsets.bottom, tight);
        for (const css::TextShadow& shadow : style.textShadow) {
            const float reach = shadow.blur * 1.5f; // as for box-shadow, see Painter
            outsets.left = std::max(outsets.left, reach - shadow.offsetX + ink);
            outsets.right = std::max(outsets.right, reach + shadow.offsetX + ink);
            outsets.top = std::max(outsets.top, reach - shadow.offsetY + tight);
            outsets.bottom = std::max(outsets.bottom, reach + shadow.offsetY + tight);
        }
    };
    for (const Item& item : items_) {
        if (item.placeholder < 0 && item.style) {
            grow(*item.style);
        }
    }
    for (const InlineElement& element : elements_) {
        outsets.top = std::max(outsets.top, element.paddingTop);
        outsets.bottom = std::max(outsets.bottom, element.paddingBottom);
    }
    outsets.right += std::max(0.0f, lineExtent_ - boxWidth);
    outsets.bottom += std::max(0.0f, paragraphHeight_ - boxHeight);
    return outsets;
}

void InlineContent::invalidate() {
    paragraph_.reset();
    laidOutWidth_ = -1.0f;
    naturalWidth_ = -1.0f;
    minContentWidth_ = -1.0f;
    baselineWidth_ = -1.0f;
    lines_.clear();
    dirty_ = true;
}

void InlineContent::ensureParagraph() {
    if ((paragraph_ && !dirty_) || !containerStyle_) {
        return;
    }
    sk_sp<FontCollection> fonts = fonts_.fontCollection();
    sk_sp<SkUnicode> unicode = FontManager::instance().unicode();
    if (!fonts || !unicode) {
        return;
    }

    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextAlign(toTextAlign(containerStyle_->textAlign));
    paragraphStyle.setTextStyle(toTextStyle(*containerStyle_));
    paragraphStyle.setReplaceTabCharacters(true);
    paragraphStyle.setApplyRoundingHack(false); // it drops the fraction of a width
    if (!literal_ && containerStyle_->whiteSpace == css::WhiteSpace::NoWrap &&
        containerStyle_->textOverflow == css::TextOverflow::Ellipsis) {
        paragraphStyle.setMaxLines(1);
        paragraphStyle.setEllipsis(SkString("\xE2\x80\xA6"));
    }

    std::unique_ptr<ParagraphBuilder> builder = ParagraphBuilder::make(paragraphStyle, fonts, unicode);
    if (!builder) {
        XGU_LOG_ERROR("text: ParagraphBuilder::make failed");
        return;
    }

    size_t position = 0;
    size_t byte = 0;
    const dom::Element* painted = nullptr; // the source of the text just before
    ParagraphPainter::PaintID paint = 0;
    for (Item& item : items_) {
        item.paragraphStart = position;
        item.byteStart = byte;
        if (item.placeholder >= 0) {
            const InlinePlaceholder& placeholder = placeholders_[static_cast<size_t>(item.placeholder)];
            builder->addPlaceholder(PlaceholderStyle(placeholder.width, placeholder.height,
                                                     toPlaceholderAlignment(placeholder.align), TextBaseline::kAlphabetic,
                                                     placeholder.baseline));
            item.paragraphLength = 1; // the object replacement character
            painted = nullptr;
        } else {
            const std::string_view piece = std::string_view(text_).substr(item.start, item.length);
            if (item.source.get() != painted) {
                painted = item.source.get();
                paint = static_cast<ParagraphPainter::PaintID>(&item - items_.data());
            }
            TextStyle textStyle = toTextStyle(*item.style);
            textStyle.setForegroundPaintID(paint); // see paint()
            builder->pushStyle(textStyle);
            builder->addText(piece.data(), piece.size());
            builder->pop();
            item.paragraphLength = utf16Units(piece);
        }
        position += item.paragraphLength;
        byte += item.placeholder >= 0 ? kPlaceholderBytes : item.length;
        item.byteEnd = byte;
    }

    paragraph_ = builder->Build();
    dirty_ = false;
    reshaped_ = true;
    laidOutWidth_ = -1.0f;
    naturalWidth_ = -1.0f;
    baselineWidth_ = -1.0f;
    lines_.clear();
    fontBoxes_.clear();
    reshapedLines_ = true;
}

// --- lines --------------------------------------------------------------------

InlineContent::FontBox InlineContent::measureFont(const SkFont& font) const {
    SkFont deviceFont = font;
    deviceFont.setSize(font.getSize() * pixelRatio_);
    SkFontMetrics metrics;
    deviceFont.getMetrics(&metrics);
    FontBox box;
    box.ascent = std::round(-metrics.fAscent) / pixelRatio_;
    box.descent = std::round(metrics.fDescent) / pixelRatio_;
    box.lineGap = std::round(std::max(0.0f, metrics.fLeading)) / pixelRatio_;
    box.xHeight = metrics.fXHeight / pixelRatio_;
    box.face = font.getTypeface() ? font.getTypeface()->uniqueID() : 0;
    return box;
}

const InlineContent::FontBox& InlineContent::fontBox(const RefPtr<css::ComputedStyle>& style) {
    for (const auto& known : fontBoxes_) {
        if (known.first == style) {
            return known.second;
        }
    }
    const std::vector<sk_sp<SkTypeface>> faces =
        fonts_.fontCollection()->findTypefaces(toFontFamilies(*style), toSkFontStyle(*style));
    fontBoxes_.emplace_back(style, measureFont(SkFont(faces.empty() ? nullptr : faces.front(), style->fontSize)));
    return fontBoxes_.back().second;
}

// Half of the room a line height leaves goes above the text and half below, and
// when it is less than the text needs, half of that is taken from either side.
InlineContent::Extent InlineContent::extentOf(const FontBox& font, float lineHeight) const {
    const float height = lineHeight >= 0.0f ? lineHeight : font.ascent + font.descent + font.lineGap;
    constexpr float kSlack = 1.0e-3f; // a whole number may come out just below it
    const float halfLeading = (height - font.ascent - font.descent) / 2.0f;
    const float above = font.ascent + std::floor(halfLeading * pixelRatio_ + kSlack) / pixelRatio_;
    return Extent{above, height - above};
}

InlineContent::Extent InlineContent::extentOf(const RefPtr<css::ComputedStyle>& style) {
    return extentOf(fontBox(style), style->lineHeight);
}

// With `line-height: normal` a line also makes room for the fonts that had to
// help out. A given line height is the same whatever the font.
void InlineContent::findFallbacks() {
    fallbacks_.clear();
    for (const Run& run : implementationOf(*paragraph_).runs()) {
        const TextRange range = run.textRange();
        if (run.isPlaceholder() || !run.font().getTypeface()) {
            continue;
        }
        const uint32_t face = run.font().getTypeface()->uniqueID();
        auto item = std::partition_point(items_.begin(), items_.end(),
                                         [&range](const Item& candidate) { return candidate.byteEnd <= range.start; });
        for (; item != items_.end() && item->byteStart < range.end; ++item) {
            if (item->placeholder < 0 && item->style->lineHeight < 0.0f && fontBox(item->style).face != face) {
                fallbacks_.push_back(Fallback{std::max(item->byteStart, range.start),
                                              std::min(item->byteEnd, range.end),
                                              extentOf(measureFont(run.font()), -1.0f)});
            }
        }
    }
}

// Puts the lines where CSS has them. skparagraph sizes a line by what is on it,
// in whole pixels; in CSS it is at least as high as a line of the block would be
// without any content, every inline element on it takes part with its own line
// height, and fractions add up from line to line.
void InlineContent::placeLines() {
    ParagraphImpl& paragraph = implementationOf(*paragraph_);
    const Extent strut = extentOf(containerStyle_);
    lines_.clear();
    paragraphHeight_ = 0.0f;
    for (InlinePlaceholder& placeholder : placeholders_) {
        placeholder.line = -1;
    }
    if (paragraph.lines().empty()) {
        lines_.push_back(LineBox{0.0f, strut.above + strut.below, strut.above, 0, 0});
        paragraphHeight_ = lines_.back().height;
        return;
    }

    size_t first = 0; // the first item that reaches into the line
    for (TextLine& line : paragraph.lines()) {
        const TextRange range = line.textWithNewlines();
        while (first < items_.size() && items_[first].byteEnd <= range.start) {
            ++first;
        }
        Extent extent = strut;
        float tallestAtTop = 0.0f;
        float tallestAtBottom = 0.0f;
        size_t last = first;
        for (; last < items_.size() && items_[last].byteStart < range.end; ++last) {
            const Item& item = items_[last];
            if (item.placeholder < 0) {
                if (item.length > 0) {
                    extent.unite(extentOf(item.style));
                }
                continue;
            }
            InlinePlaceholder& placeholder = placeholders_[static_cast<size_t>(item.placeholder)];
            placeholder.line = static_cast<int>(lines_.size());
            placeholder.drop = placeholder.baseline;
            if (!placeholder.box) {
                continue; // the edge of an inline element, which is counted below
            }
            switch (placeholder.align) {
            case css::VerticalAlign::Baseline:
                break;
            case css::VerticalAlign::Middle: {
                // The middle of the box is half an x above the baseline.
                const dom::Element* parent = item.source->parentElement();
                const RefPtr<css::ComputedStyle> style = parent ? parent->computedStyleRef() : nullptr;
                placeholder.drop = (placeholder.height + fontBox(style ? style : containerStyle_).xHeight) / 2.0f;
                break;
            }
            case css::VerticalAlign::Top:
                tallestAtTop = std::max(tallestAtTop, placeholder.height);
                continue;
            case css::VerticalAlign::Bottom:
                tallestAtBottom = std::max(tallestAtBottom, placeholder.height);
                continue;
            }
            extent.unite(Extent{placeholder.drop, placeholder.height - placeholder.drop});
        }
        for (const InlineElement& inlineElement : elements_) {
            if (inlineElement.first >= last) {
                break; // in document order, so the rest is further on
            }
            if (inlineElement.last > first && inlineElement.last > inlineElement.first) {
                extent.unite(extentOf(inlineElement.element->computedStyleRef()));
            }
        }
        for (const Fallback& fallback : fallbacks_) {
            if (fallback.byteStart < range.end && fallback.byteEnd > range.start) {
                extent.unite(fallback.extent);
            }
        }
        // These hang from an edge of the line, which grows at the other one.
        extent.below = std::max(extent.below, tallestAtTop - extent.above);
        extent.above = std::max(extent.above, tallestAtBottom - extent.below);

        LineBox box;
        box.top = paragraphHeight_;
        box.height = extent.above + extent.below;
        box.baseline = box.top + extent.above;
        box.byteStart = range.start;
        box.byteEnd = range.end;
        // skparagraph puts half of the letter spacing in front of a line, unless it
        // moved the line to the right or the centre; in CSS all of it follows the
        // letter.
        const TextAlign align = paragraph.paragraphStyle().getTextAlign();
        if ((align != TextAlign::kRight && align != TextAlign::kCenter) || line.width() >= laidOutWidth_) {
            box.letterShift = line.offset().fX;
        }
        // skparagraph rounds the baseline within the line before it paints.
        line.shiftVertically(box.baseline - std::floor(line.baseline() + 0.5f) - line.offset().fY);
        paragraphHeight_ += box.height;
        lines_.push_back(box);

        for (size_t i = first; i < last; ++i) {
            if (items_[i].placeholder < 0) {
                continue;
            }
            InlinePlaceholder& placeholder = placeholders_[static_cast<size_t>(items_[i].placeholder)];
            if (placeholder.box && placeholder.align == css::VerticalAlign::Top) {
                placeholder.y = box.top;
            } else if (placeholder.box && placeholder.align == css::VerticalAlign::Bottom) {
                placeholder.y = box.top + box.height - placeholder.height;
            } else {
                placeholder.y = box.baseline - placeholder.drop;
            }
        }
    }
}

template <typename Visitor>
void InlineContent::forEachTextRect(size_t start, size_t end, Visitor visitor) {
    if (lines_.empty() || text_.empty()) {
        return;
    }
    ParagraphImpl& paragraph = implementationOf(*paragraph_);
    paragraph.ensureUTF16Mapping();
    for (size_t i = 0; i < lines_.size(); ++i) {
        const size_t from = std::max(start, paragraph.getUTF16Index(lines_[i].byteStart));
        const size_t to = std::min(end, paragraph.getUTF16Index(lines_[i].byteEnd));
        if (from >= to) {
            continue;
        }
        for (const TextBox& box :
             paragraph.getRectsForRange(static_cast<unsigned>(from), static_cast<unsigned>(to), RectHeightStyle::kTight,
                                        RectWidthStyle::kTight)) {
            visitor(i, box.rect.makeOffset(-lines_[i].letterShift, 0.0f));
        }
    }
}

std::vector<layout::Rect> InlineContent::rectsForRange(size_t start, size_t end) {
    std::vector<layout::Rect> result;
    ensureParagraph();
    if (!paragraph_ || end <= start) {
        return result;
    }
    // As high as the line, so the lines of a selection touch.
    forEachTextRect(start, end, [&](size_t line, const SkRect& rect) {
        result.push_back(layout::Rect{rect.left(), lines_[line].top, rect.width(), lines_[line].height});
    });
    return result;
}

layout::Rect InlineContent::caretRect(size_t offset) {
    ensureParagraph();
    if (!paragraph_) {
        return layout::Rect{};
    }
    const float height = lines_.empty() ? 0.0f : lines_.front().height;
    // Empty paragraph: the caret sits at the start of the (still measured) line.
    const size_t length = utf16Length();
    if (length == 0) {
        return layout::Rect{0.0f, 0.0f, 1.0f, height};
    }
    if (offset < length) {
        const std::vector<layout::Rect> boxes = rectsForRange(offset, offset + 1);
        if (!boxes.empty()) {
            return layout::Rect{boxes.front().x, boxes.front().y, 1.0f, boxes.front().height};
        }
    }
    // At (or past) the end: the right edge of the last glyph.
    const std::vector<layout::Rect> boxes = rectsForRange(length - 1, length);
    if (!boxes.empty()) {
        return layout::Rect{boxes.back().right(), boxes.back().y, 1.0f, boxes.back().height};
    }
    return layout::Rect{0.0f, 0.0f, 1.0f, height};
}

size_t InlineContent::offsetAtPoint(float x, float y) {
    ensureParagraph();
    if (!paragraph_ || text_.empty() || lines_.empty()) {
        return 0;
    }
    size_t index = 0;
    while (index + 1 < lines_.size() && y >= lines_[index + 1].top) {
        ++index;
    }
    ParagraphImpl& paragraph = implementationOf(*paragraph_);
    paragraph.ensureUTF16Mapping();
    x += lines_[index].letterShift;
    return static_cast<size_t>(std::max(0, paragraph.lines()[index].getGlyphPositionAtCoordinate(x).position));
}

dom::Element* InlineContent::elementAtPoint(float x, float y) {
    if (elements_.empty()) {
        return nullptr; // plain text belongs to the block, whatever is hit
    }
    // Children come after their parents, so the last match is the innermost.
    for (auto element = elements_.rbegin(); element != elements_.rend(); ++element) {
        for (const layout::Rect& rect : rectsForItems(*element)) {
            if (rect.contains(x, y)) {
                return element->element.get();
            }
        }
    }
    return nullptr;
}

bool InlineContent::contains(const dom::Element& element) const {
    return std::any_of(elements_.begin(), elements_.end(),
                       [&element](const InlineElement& candidate) { return candidate.element.get() == &element; });
}

std::vector<layout::Rect> InlineContent::rectsForElement(const dom::Element& element) {
    for (const InlineElement& candidate : elements_) {
        if (candidate.element.get() == &element) {
            return rectsForItems(candidate);
        }
    }
    return {};
}

std::vector<layout::Rect> InlineContent::rectsForItems(const InlineElement& element) {
    // One entry per line. The edges are holes of zero height on the baseline,
    // so a line only counts once it has text or a box in it.
    struct Line {
        layout::Rect rect;
        size_t index = 0;
        bool solid = false;
    };
    std::vector<Line> lines;
    const auto add = [&lines](size_t index, const layout::Rect& rect, bool solid) {
        if (!lines.empty()) {
            Line& line = lines.back();
            if (line.index == index) {
                const float left = std::min(line.rect.x, rect.x);
                const float right = std::max(line.rect.right(), rect.right());
                const float top = !line.solid ? rect.y : solid ? std::min(line.rect.y, rect.y) : line.rect.y;
                const float bottom = !line.solid ? rect.bottom()
                                     : solid     ? std::max(line.rect.bottom(), rect.bottom())
                                                 : line.rect.bottom();
                line.rect = layout::Rect{left, top, right - left, bottom - top};
                line.solid = line.solid || solid;
                return;
            }
        }
        lines.push_back(Line{rect, index, solid});
    };

    ensureParagraph();
    if (!paragraph_ || laidOutWidth_ < 0.0f) {
        return {};
    }
    for (size_t i = element.first; i < element.last && i < items_.size(); ++i) {
        const Item& item = items_[i];
        if (item.placeholder >= 0) {
            const InlinePlaceholder& placeholder = placeholders_[static_cast<size_t>(item.placeholder)];
            if (placeholder.line < 0) {
                continue; // cut off
            }
            layout::Rect rect{placeholder.x, placeholder.y, placeholder.width, placeholder.height};
            if (i == element.first && element.hasEdgeBefore) {
                rect.x += element.marginBefore;
                rect.width -= element.marginBefore;
            } else if (i + 1 == element.last && element.hasEdgeAfter) {
                rect.width -= element.marginAfter;
            }
            add(static_cast<size_t>(placeholder.line), rect, placeholder.box != nullptr);
            continue;
        }
        if (item.paragraphLength == 0) {
            continue;
        }
        // As high as the font, whatever the height of the line.
        const FontBox font = fontBox(item.style);
        forEachTextRect(item.paragraphStart, item.paragraphStart + item.paragraphLength,
                        [&](size_t line, const SkRect& rect) {
                            add(line,
                                layout::Rect{rect.left(), lines_[line].baseline - font.ascent, rect.width(),
                                             font.ascent + font.descent},
                                true);
                        });
    }

    std::vector<layout::Rect> result;
    for (const Line& line : lines) {
        if (line.solid) {
            result.push_back(layout::Rect{line.rect.x, line.rect.y - element.paddingTop, line.rect.width,
                                          line.rect.height + element.paddingTop + element.paddingBottom});
        }
    }
    return result;
}

// The paragraph counts in UTF-16 code units; the text is stored as UTF-8.
size_t InlineContent::utf16Length() const { return utf16Units(text_); }

float InlineContent::minContentWidth() {
    ensureParagraph();
    if (!paragraph_) {
        return 0.0f;
    }
    if (minContentWidth_ < 0.0f) {
        if (containerStyle_->textOverflow == css::TextOverflow::Ellipsis) {
            minContentWidth_ = 0.0f; // there is always something left to cut off
        } else {
            layout(kUnboundedWidth);
            minContentWidth_ = wraps() ? roundWidthUp(paragraph_->getMinIntrinsicWidth()) : lineExtent_;
        }
    }
    return minContentWidth_;
}

InlineContent::Size InlineContent::layout(float width) {
    ensureParagraph();
    if (!paragraph_) {
        return Size{0.0f, 0.0f};
    }
    float target = std::clamp(width, 0.0f, kUnboundedWidth);
    if (!wraps() && !paragraph_->didExceedMaxLines() && containerStyle_->textOverflow != css::TextOverflow::Ellipsis) {
        // Lines that do not wrap run out of the box instead of losing their end,
        // so the paragraph gets the width it needs. Never less than the box has:
        // centred text still has to be centred in it.
        if (naturalWidth_ < 0.0f) {
            paragraph_->layout(kUnboundedWidth);
            laidOutWidth_ = kUnboundedWidth;
            naturalWidth_ = roundWidthUp(paragraph_->getMaxIntrinsicWidth());
        }
        target = std::max(target, naturalWidth_);
    }
    target += kWidthUnit;
    if (laidOutWidth_ != target) {
        paragraph_->layout(target);
        laidOutWidth_ = target;
        lines_.clear();
    }
    if (lines_.empty()) {
        if (reshapedLines_) {
            findFallbacks();
            reshapedLines_ = false;
        }
        placeLines();
    }
    // A paragraph of nothing but line breaks has a longest line of -FLT_MAX.
    lineExtent_ = std::max(roundWidthUp(paragraph_->getLongestLine()), 0.0f);

    // Record where the placeholders ended up so the boxes can be positioned.
    const std::vector<TextBox> boxes = paragraph_->getRectsForPlaceholders();
    for (size_t i = 0; i < placeholders_.size() && i < boxes.size(); ++i) {
        placeholders_[i].x = boxes[i].rect.left();
        if (placeholders_[i].line >= 0) {
            placeholders_[i].x -= lines_[static_cast<size_t>(placeholders_[i].line)].letterShift;
        }
    }
    for (size_t i = boxes.size(); i < placeholders_.size(); ++i) {
        // Behind the ellipsis. The box that cuts the text off cuts these off too.
        placeholders_[i].x = std::max(width, lineExtent_);
        placeholders_[i].y = 0.0f;
    }
    return Size{std::min(std::max(width, 0.0f), lineExtent_), paragraphHeight_};
}

InlineContent::Baselines InlineContent::baselinesAt(float width) {
    layout(width);
    if (!paragraph_) {
        return {};
    }
    baselines_ = Baselines{lines_.front().baseline, lines_.back().baseline};
    baselineWidth_ = width;
    return baselines_;
}

void InlineContent::paint(SkCanvas* canvas, float x, float y) {
    if (!paragraph_ || !canvas || laidOutWidth_ < 0.0f) {
        return;
    }
    // Skia puts a baseline halfway between two pixels on the upper one, a browser
    // on the lower one.
    constexpr float kHalfGoesDown = 1.0f / 256.0f;
    // The paragraph knows the letters by the item they belong to, and they get the
    // colour that its element has now. Hovering a row or a theme for the whole page
    // would otherwise shape every text again, only to have the same letters in the
    // same places.
    class ColoringPainter final : public CanvasParagraphPainter {
    public:
        ColoringPainter(SkCanvas* canvas, const std::vector<Item>& items) : CanvasParagraphPainter(canvas), items_(items) {}
        void drawTextBlob(const sk_sp<SkTextBlob>& blob, SkScalar x, SkScalar y, const SkPaintOrID& paint) override {
            const PaintID* id = std::get_if<PaintID>(&paint);
            if (!id) {
                CanvasParagraphPainter::drawTextBlob(blob, x, y, paint);
                return;
            }
            const Item& item = items_[static_cast<size_t>(*id)];
            const css::ComputedStyle* now = item.source->computedStyle();
            SkPaint letters;
            letters.setColor(toSkColor((now ? now : item.style.get())->color));
            CanvasParagraphPainter::drawTextBlob(blob, x, y, letters);
        }

    private:
        const std::vector<Item>& items_;
    };
    ColoringPainter painter(canvas, items_);
    SkSpan<TextLine> lines = implementationOf(*paragraph_).lines();
    for (size_t i = 0; i < lines.size() && i < lines_.size(); ++i) {
        lines[i].paint(&painter, x - lines_[i].letterShift, y + kHalfGoesDown);
    }
}

} // namespace xgu::text
