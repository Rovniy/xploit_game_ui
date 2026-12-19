#include "text/InlineContent.h"

#include "core/Log.h"
#include "dom/Document.h"
#include "dom/TextControl.h"
#include "text/FontManager.h"

#include <include/core/SkCanvas.h>
#include <include/core/SkFontStyle.h>
#include <include/core/SkPaint.h>
#include <modules/skparagraph/include/ParagraphBuilder.h>
#include <modules/skparagraph/include/ParagraphStyle.h>
#include <modules/skparagraph/include/TextStyle.h>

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

TextStyle toTextStyle(const css::StyleValues& style) {
    TextStyle textStyle;
    textStyle.setColor(toSkColor(style.color));
    textStyle.setFontSize(style.fontSize);
    textStyle.setFontStyle(toSkFontStyle(style));
    textStyle.setLetterSpacing(style.letterSpacing);

    std::vector<SkString> families;
    for (const std::string& family : style.fontFamily) {
        families.emplace_back(family.c_str());
    }
    if (families.empty()) {
        families.emplace_back(FontManager::instance().defaultFamily().c_str());
    }
    textStyle.setFontFamilies(families);

    if (style.lineHeight >= 0.0f && style.fontSize > 0.0f) {
        // Zero would mean the font's own height to skparagraph.
        textStyle.setHeight(std::max(style.lineHeight / style.fontSize, 0.001f));
        textStyle.setHeightOverride(true);
    }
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
    if (flows && element.knownTag() != html::HtmlTag::Img && !element.isTextControl()) {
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

InlineContent::InlineContent() = default;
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
    for (size_t i = begin; i < end && i < parent.childCount(); ++i) {
        dom::Node* child = parent.childAt(i);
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
            collect(element, 0, element.childCount(), context, delegate, lastWasSpace);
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
    dirty_ = true;
}

void InlineContent::ensureParagraph() {
    if ((paragraph_ && !dirty_) || !containerStyle_) {
        return;
    }
    sk_sp<FontCollection> fonts = FontManager::instance().fontCollection();
    sk_sp<SkUnicode> unicode = FontManager::instance().unicode();
    if (!fonts || !unicode) {
        return;
    }

    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextAlign(toTextAlign(containerStyle_->textAlign));
    paragraphStyle.setTextStyle(toTextStyle(*containerStyle_));
    paragraphStyle.setReplaceTabCharacters(true);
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
    for (Item& item : items_) {
        item.paragraphStart = position;
        if (item.placeholder >= 0) {
            const InlinePlaceholder& placeholder = placeholders_[static_cast<size_t>(item.placeholder)];
            builder->addPlaceholder(PlaceholderStyle(placeholder.width, placeholder.height,
                                                     toPlaceholderAlignment(placeholder.align), TextBaseline::kAlphabetic,
                                                     placeholder.baseline));
            item.paragraphLength = 1; // the object replacement character
        } else {
            const std::string_view piece = std::string_view(text_).substr(item.start, item.length);
            builder->pushStyle(toTextStyle(*item.style));
            builder->addText(piece.data(), piece.size());
            builder->pop();
            item.paragraphLength = utf16Units(piece);
        }
        position += item.paragraphLength;
    }

    paragraph_ = builder->Build();
    dirty_ = false;
    reshaped_ = true;
    laidOutWidth_ = -1.0f;
    naturalWidth_ = -1.0f;
    baselineWidth_ = -1.0f;
}

std::vector<layout::Rect> InlineContent::rectsForRange(size_t start, size_t end) {
    std::vector<layout::Rect> result;
    ensureParagraph();
    if (!paragraph_ || end <= start) {
        return result;
    }
    const std::vector<TextBox> boxes = paragraph_->getRectsForRange(
        static_cast<unsigned>(start), static_cast<unsigned>(end), RectHeightStyle::kMax, RectWidthStyle::kTight);
    result.reserve(boxes.size());
    for (const TextBox& box : boxes) {
        result.push_back(layout::Rect{box.rect.left(), box.rect.top(), box.rect.width(), box.rect.height()});
    }
    return result;
}

layout::Rect InlineContent::caretRect(size_t offset) {
    ensureParagraph();
    if (!paragraph_) {
        return layout::Rect{};
    }
    const float height = paragraph_->getHeight();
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
    if (!paragraph_) {
        return 0;
    }
    const PositionWithAffinity position = paragraph_->getGlyphPositionAtCoordinate(x, y);
    return static_cast<size_t>(std::max(0, position.position));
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
        bool solid = false;
    };
    std::vector<Line> lines;
    const auto add = [&lines](const layout::Rect& rect, bool solid) {
        if (!lines.empty()) {
            Line& line = lines.back();
            if (rect.y <= line.rect.bottom() && rect.bottom() >= line.rect.y && rect.right() >= line.rect.x) {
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
        lines.push_back(Line{rect, solid});
    };

    ensureParagraph();
    if (!paragraph_ || laidOutWidth_ < 0.0f) {
        return {};
    }
    for (size_t i = element.first; i < element.last && i < items_.size(); ++i) {
        const Item& item = items_[i];
        if (item.placeholder >= 0) {
            const InlinePlaceholder& placeholder = placeholders_[static_cast<size_t>(item.placeholder)];
            layout::Rect rect{placeholder.x, placeholder.y, placeholder.width, placeholder.height};
            if (i == element.first && element.hasEdgeBefore) {
                rect.x += element.marginBefore;
                rect.width -= element.marginBefore;
            } else if (i + 1 == element.last && element.hasEdgeAfter) {
                rect.width -= element.marginAfter;
            }
            add(rect, placeholder.box != nullptr);
            continue;
        }
        if (item.paragraphLength == 0) {
            continue;
        }
        const std::vector<TextBox> boxes = paragraph_->getRectsForRange(
            static_cast<unsigned>(item.paragraphStart),
            static_cast<unsigned>(item.paragraphStart + item.paragraphLength), RectHeightStyle::kTight,
            RectWidthStyle::kTight);
        for (const TextBox& box : boxes) {
            add(layout::Rect{box.rect.left(), box.rect.top(), box.rect.width(), box.rect.height()}, true);
        }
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
            minContentWidth_ = wraps() ? std::ceil(paragraph_->getMinIntrinsicWidth()) : lineExtent_;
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
            naturalWidth_ = std::ceil(paragraph_->getMaxIntrinsicWidth()) + 1.0f;
        }
        target = std::max(target, naturalWidth_);
    }
    if (laidOutWidth_ != target) {
        paragraph_->layout(target);
        laidOutWidth_ = target;
    }
    // A paragraph of nothing but line breaks has a longest line of -FLT_MAX.
    lineExtent_ = std::max(std::ceil(paragraph_->getLongestLine()), 0.0f);
    paragraphHeight_ = paragraph_->getHeight();

    // Record where the placeholders ended up so the boxes can be positioned.
    const std::vector<TextBox> boxes = paragraph_->getRectsForPlaceholders();
    for (size_t i = 0; i < placeholders_.size() && i < boxes.size(); ++i) {
        placeholders_[i].x = boxes[i].rect.left();
        placeholders_[i].y = boxes[i].rect.top();
    }
    for (size_t i = boxes.size(); i < placeholders_.size(); ++i) {
        // Behind the ellipsis. The box that cuts the text off cuts these off too.
        placeholders_[i].x = std::max(width, lineExtent_);
        placeholders_[i].y = 0.0f;
    }
    return Size{std::min(std::max(width, 0.0f), lineExtent_), paragraphHeight_};
}

float InlineContent::baselineAt(float width) {
    layout(width);
    if (!paragraph_) {
        return 0.0f;
    }
    baseline_ = paragraph_->getAlphabeticBaseline();
    baselineWidth_ = width;
    return baseline_;
}

void InlineContent::paint(SkCanvas* canvas, float x, float y) {
    if (!paragraph_ || !canvas || laidOutWidth_ < 0.0f) {
        return;
    }
    paragraph_->paint(canvas, x, y);
}

} // namespace xgu::text
