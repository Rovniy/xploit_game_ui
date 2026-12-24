#include "text/InlineContent.h"

#include "core/Log.h"
#include "dom/Document.h"
#include "dom/TextControl.h"
#include "text/FontManager.h"

#include <include/core/SkCanvas.h>
#include <include/core/SkPaint.h>
#include <include/core/SkFontMetrics.h>
#include <include/core/SkTypeface.h>
#include <modules/skparagraph/include/FontCollection.h>
#include <modules/skparagraph/include/ParagraphBuilder.h>
#include <modules/skparagraph/include/ParagraphCache.h>
#include <modules/skparagraph/include/ParagraphStyle.h>
#include <modules/skparagraph/include/TextStyle.h>
// Not part of the public interface: the only way to move a line, and to paint a part of one.
#include <modules/skparagraph/src/Decorations.h>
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

// Whether the blanks at the end of a line are there. Elsewhere they collapse.
bool keepsBlanks(const css::ComputedStyle& style) {
    return style.whiteSpace == css::WhiteSpace::Pre || style.whiteSpace == css::WhiteSpace::PreWrap;
}

SkColor toSkColor(const css::Color& color) { return static_cast<SkColor>(color.toArgb()); }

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

// The rectangle around all of them, which are one at least.
layout::Rect boundsOf(const std::vector<layout::Rect>& rects) {
    float left = rects.front().x;
    float top = rects.front().y;
    float right = rects.front().right();
    float bottom = rects.front().bottom();
    for (const layout::Rect& rect : rects) {
        left = std::min(left, rect.x);
        top = std::min(top, rect.y);
        right = std::max(right, rect.right());
        bottom = std::max(bottom, rect.bottom());
    }
    return layout::Rect{left, top, right - left, bottom - top};
}

// TextLine::paint() for the letters whose style `belongs`: it has no way to leave out the
// others, nor their shadows and the lines under them.
template <typename Belongs>
void paintPart(TextLine& line, ParagraphPainter& painter, float x, float y, const Belongs& belongs) {
    struct Piece {
        const TextStyle* style = nullptr;
        TextLine::ClipContext context;
    };
    std::vector<Piece> pieces;
    line.iterateThroughVisualRuns(false, [&](const Run* run, SkScalar runOffset, TextRange range, SkScalar* runWidth) {
        if (run->isPlaceholder()) {
            *runWidth = run->advance().fX;
            return true;
        }
        *runWidth = line.iterateThroughSingleRunByStyles(
            TextLine::TextAdjustment::GlyphCluster, run, runOffset, range, StyleType::kForeground,
            [&](TextRange, const TextStyle& style, const TextLine::ClipContext& context) {
                if (belongs(style)) {
                    pieces.push_back({&style, context});
                }
            });
        return true;
    });

    const SkPoint origin = SkPoint::Make(x + line.offset().fX, y + line.offset().fY);
    const float baseline = std::floor(line.baseline() + 0.5f);
    const auto draw = [&](const Piece& piece, const auto& drawBlob) {
        SkTextBlobBuilder builder;
        piece.context.run->copyTo(builder, piece.context.pos, piece.context.size);
        const sk_sp<SkTextBlob> blob = builder.make();
        if (!blob) {
            return;
        }
        if (piece.context.clippingNeeded) { // a part of a ligature
            painter.save();
            painter.clipRect(line.extendHeight(piece.context).makeOffset(origin.fX, origin.fY));
        }
        drawBlob(blob, origin.fX + piece.context.fTextShift, origin.fY + baseline);
        if (piece.context.clippingNeeded) {
            painter.restore();
        }
    };
    for (const Piece& piece : pieces) {
        for (const TextShadow& shadow : piece.style->getShadows()) {
            draw(piece, [&](const sk_sp<SkTextBlob>& blob, float left, float top) {
                painter.drawTextShadow(blob, left + shadow.fOffset.x(), top + shadow.fOffset.y(), shadow.fColor,
                                       static_cast<SkScalar>(shadow.fBlurSigma));
            });
        }
    }
    for (const Piece& piece : pieces) {
        draw(piece, [&](const sk_sp<SkTextBlob>& blob, float left, float top) {
            painter.drawTextBlob(blob, left, top, piece.style->getForegroundPaintOrID());
        });
    }
    for (const Piece& piece : pieces) {
        if (piece.style->getDecorationType() == TextDecoration::kNoDecoration) {
            continue;
        }
        painter.save();
        painter.translate(origin.fX, origin.fY);
        Decorations().paint(&painter, *piece.style, piece.context, std::floor(0.5f - line.sizes().rawAscent()));
        painter.restore();
    }
}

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

InlineContent::InlineContent(std::shared_ptr<ShapedTexts> texts) : texts_(std::move(texts)) {}
InlineContent::~InlineContent() { park(); }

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
    item.apart = openApart_;
    text_ += text;
    items_.push_back(std::move(item));
}

void InlineContent::addEdge(dom::Element& source, float width) {
    InlinePlaceholder edge;
    edge.width = width;
    edge.apart = openApart_;
    Item item;
    item.placeholder = static_cast<int>(placeholders_.size());
    item.source = &source;
    item.style = source.computedStyleRef();
    item.apart = openApart_;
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
            positioned_.push_back({&element, items_.size(), boxCount_, openApart_});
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
            placeholder.apart = openApart_;
            Item item;
            item.placeholder = static_cast<int>(placeholders_.size());
            item.source = &element;
            item.style = element.computedStyleRef();
            item.apart = openApart_;
            placeholders_.push_back(placeholder);
            boxCount_ += openApart_ == kText ? 1 : 0;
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
            const int around = openApart_;
            layout::LayoutBox* apart =
                childStyle.leavesItsText() && delegate.beginApart ? delegate.beginApart(element) : nullptr;
            if (apart) {
                boxCount_ += around == kText ? 1 : 0;
                openApart_ = static_cast<int>(aparts_.size());
                aparts_.push_back({apart, index, around});
            }
            InlineElement entry;
            entry.apart = openApart_;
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
            if (apart) {
                openApart_ = around;
                delegate.endApart();
            }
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
    park();
    text_.clear();
    items_.clear();
    elements_.clear();
    placeholders_.clear();
    boxCount_ = 0;
    aparts_.clear();
    openApart_ = kText;
    positioned_.clear();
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
    park();
    containerStyle_ = control.computedStyleRef();
    text_.clear();
    items_.clear();
    elements_.clear();
    placeholders_.clear();
    boxCount_ = 0;
    aparts_.clear();
    openApart_ = kText;
    positioned_.clear();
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

bool InlineContent::isVisible(int part) const {
    const auto shows = [](const dom::Element& element) {
        const css::ComputedStyle* style = element.computedStyle();
        return style && style->visibility == css::Visibility::Visible;
    };
    return std::any_of(items_.begin(), items_.end(),
                       [&](const Item& item) { return item.apart == part && shows(*item.source); }) ||
           std::any_of(elements_.begin(), elements_.end(),
                       [&](const InlineElement& element) { return element.apart == part && shows(*element.element); });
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

// How far the letters of a style and their shadows reach out of a line.
void InlineContent::Outsets::cover(const css::ComputedStyle& style) {
    // Italics, swashes, underlines and tight line heights all put ink
    // outside the line; a third of an em covers them.
    const float ink = style.fontSize * 0.35f;
    // With a line-height below the natural one the letters overflow it.
    const float tight = std::max(0.0f, (style.fontSize * 1.2f - style.usedLineHeight()) * 0.5f) + ink;
    left = std::max(left, ink);
    right = std::max(right, ink);
    top = std::max(top, tight);
    bottom = std::max(bottom, tight);
    for (const css::TextShadow& shadow : style.textShadow) {
        const float reach = shadow.blur * 1.5f; // as for box-shadow, see Painter
        left = std::max(left, reach - shadow.offsetX + ink);
        right = std::max(right, reach + shadow.offsetX + ink);
        top = std::max(top, reach - shadow.offsetY + tight);
        bottom = std::max(bottom, reach + shadow.offsetY + tight);
    }
}

InlineContent::Outsets InlineContent::paintOutsets(float boxWidth, float boxHeight) const {
    Outsets outsets;
    for (const Item& item : items_) {
        if (item.placeholder < 0 && item.style) {
            outsets.cover(*item.style);
        }
    }
    for (const InlineElement& element : elements_) {
        outsets.top = std::max(outsets.top, element.paddingTop);
        outsets.bottom = std::max(outsets.bottom, element.paddingBottom);
    }
    if (!elements_.empty() && std::any_of(items_.begin(), items_.end(), [](const Item& item) {
            return item.placeholder < 0 && item.style && keepsBlanks(*item.style);
        })) {
        // They have the background of their element, wherever they end.
        for (const LineBox& line : shaped_.lines) {
            outsets.right = std::max(outsets.right, line.blanks);
        }
    }
    outsets.right += std::max(0.0f, shaped_.lineExtent - boxWidth);
    outsets.bottom += std::max(0.0f, shaped_.height - boxHeight);
    return outsets;
}

void InlineContent::invalidate() {
    shaped_ = {};
    baselineWidth_ = -1.0f;
    lastPlaceCount_ = static_cast<size_t>(-1);
}

void InlineContent::park() {
    if (shaped_.paragraph) {
        texts_->park(std::move(text_), std::move(setting_), std::move(shaped_));
    }
    shaped_ = {};
}

void InlineContent::ensureParagraph() {
    if (shaped_.paragraph || !containerStyle_) {
        return;
    }
    // Reads new font directories, which changes the generation, so it comes first.
    if (!texts_->fonts().fontCollection() || !FontManager::instance().unicode()) {
        return;
    }

    setting_.runs.clear();
    setting_.elements.clear();
    setting_.base = texts_->styleFor(*containerStyle_);
    setting_.align = containerStyle_->textAlign;
    setting_.wraps = wraps();
    setting_.ellipsis = !literal_ && containerStyle_->whiteSpace == css::WhiteSpace::NoWrap &&
                        containerStyle_->textOverflow == css::TextOverflow::Ellipsis;
    setting_.shrinks = containerStyle_->textOverflow == css::TextOverflow::Ellipsis;
    size_t position = 0;
    size_t byte = 0;
    const dom::Element* painted = nullptr; // the source of the text just before
    for (Item& item : items_) {
        item.paragraphStart = position;
        item.byteStart = byte;
        TextSetting::Run run;
        if (item.placeholder >= 0) {
            const InlinePlaceholder& placeholder = placeholders_[static_cast<size_t>(item.placeholder)];
            run.width = placeholder.width;
            run.height = placeholder.height;
            run.baseline = placeholder.baseline;
            run.align = placeholder.align;
            if (placeholder.box && placeholder.align == css::VerticalAlign::Middle) {
                const dom::Element* parent = item.source->parentElement();
                const css::ComputedStyle* style = parent ? parent->computedStyle() : nullptr;
                run.around = style ? texts_->styleFor(*style) : setting_.base;
            }
            item.paragraphLength = 1; // the object replacement character
            painted = nullptr;
        } else {
            item.shaping = texts_->styleFor(*item.style);
            run.length = item.length;
            run.style = item.shaping;
            run.ownPaint = item.source.get() != painted;
            item.paragraphLength = utf16Units(std::string_view(text_).substr(item.start, item.length));
            painted = item.source.get();
        }
        setting_.runs.push_back(std::move(run));
        position += item.paragraphLength;
        byte += item.placeholder >= 0 ? kPlaceholderBytes : item.length;
        item.byteEnd = byte;
    }
    for (const InlineElement& element : elements_) {
        setting_.elements.push_back({element.first, element.last, texts_->styleFor(*element.element->computedStyle())});
    }

    shaped_ = texts_->take(text_, setting_);
    if (!shaped_.paragraph) {
        shape();
    } else if (!placeholders_.empty()) {
        shaped_.lines.clear(); // the holes are placed with the lines
    }
    reshaped_ = true;
    baselineWidth_ = -1.0f;
}

void InlineContent::shape() {
    DocumentFonts& fonts = texts_->fonts();
    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextAlign(toTextAlign(setting_.align));
    paragraphStyle.setTextStyle(setting_.base->skia);
    paragraphStyle.setReplaceTabCharacters(true);
    paragraphStyle.setApplyRoundingHack(false); // it drops the fraction of a width
    if (setting_.ellipsis) {
        paragraphStyle.setMaxLines(1);
        paragraphStyle.setEllipsis(SkString("\xE2\x80\xA6"));
    }

    std::unique_ptr<ParagraphBuilder> builder =
        ParagraphBuilder::make(paragraphStyle, fonts.fontCollection(), FontManager::instance().unicode());
    if (!builder) {
        XGU_LOG_ERROR("text: ParagraphBuilder::make failed");
        return;
    }
    ParagraphPainter::PaintID paint = 0;
    for (size_t i = 0; i < items_.size(); ++i) {
        const TextSetting::Run& run = setting_.runs[i];
        if (!run.style) {
            builder->addPlaceholder(PlaceholderStyle(run.width, run.height, toPlaceholderAlignment(run.align),
                                                     TextBaseline::kAlphabetic, run.baseline));
            continue;
        }
        if (run.ownPaint) {
            paint = static_cast<ParagraphPainter::PaintID>(i);
        }
        TextStyle textStyle = run.style->skia;
        textStyle.setForegroundPaintID(paint); // see paint()
        builder->pushStyle(textStyle);
        builder->addText(text_.data() + items_[i].start, items_[i].length);
        builder->pop();
    }
    shaped_.paragraph = builder->Build();
    shaped_.fontGeneration = fonts.generation();
}

// --- lines --------------------------------------------------------------------

// Half of the room a line height leaves goes above the text and half below, and
// when it is less than the text needs, half of that is taken from either side.
Extent InlineContent::extentOf(const FontBox& font, float lineHeight) const {
    const float pixelRatio = texts_->pixelRatio();
    const float height = lineHeight >= 0.0f ? lineHeight : font.ascent + font.descent + font.lineGap;
    constexpr float kSlack = 1.0e-3f; // a whole number may come out just below it
    const float halfLeading = (height - font.ascent - font.descent) / 2.0f;
    const float above = font.ascent + std::floor(halfLeading * pixelRatio + kSlack) / pixelRatio;
    return Extent{above, height - above};
}

// With `line-height: normal` a line also makes room for the fonts that had to
// help out. A given line height is the same whatever the font.
void InlineContent::findFallbacks() {
    shaped_.fallbacks.clear();
    for (const Run& run : implementationOf(*shaped_.paragraph).runs()) {
        const TextRange range = run.textRange();
        if (run.isPlaceholder() || !run.font().getTypeface()) {
            continue;
        }
        const uint32_t face = run.font().getTypeface()->uniqueID();
        auto item = std::partition_point(items_.begin(), items_.end(),
                                         [&range](const Item& candidate) { return candidate.byteEnd <= range.start; });
        for (; item != items_.end() && item->byteStart < range.end; ++item) {
            if (item->placeholder < 0 && item->style->lineHeight < 0.0f && item->shaping->font.face != face) {
                shaped_.fallbacks.push_back(Fallback{std::max(item->byteStart, range.start),
                                              std::min(item->byteEnd, range.end),
                                              extentOf(measureFont(run.font(), texts_->pixelRatio()), -1.0f)});
            }
        }
    }
}

// Puts the lines where CSS has them. skparagraph sizes a line by what is on it,
// in whole pixels; in CSS it is at least as high as a line of the block would be
// without any content, every inline element on it takes part with its own line
// height, and fractions add up from line to line.
void InlineContent::placeLines() {
    ParagraphImpl& paragraph = implementationOf(*shaped_.paragraph);
    const Extent strut = extentOf(*setting_.base);
    lastPlaceCount_ = static_cast<size_t>(-1);
    shaped_.lines.clear();
    shaped_.height = 0.0f;
    for (InlinePlaceholder& placeholder : placeholders_) {
        placeholder.line = -1;
    }
    if (paragraph.lines().empty()) {
        shaped_.lines.push_back(LineBox{0.0f, strut.above + strut.below, strut.above, 0, 0});
        shaped_.height = shaped_.lines.back().height;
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
                    extent.unite(extentOf(*item.shaping));
                }
                continue;
            }
            InlinePlaceholder& placeholder = placeholders_[static_cast<size_t>(item.placeholder)];
            placeholder.line = static_cast<int>(shaped_.lines.size());
            placeholder.drop = placeholder.baseline;
            if (!placeholder.box) {
                continue; // the edge of an inline element, which is counted below
            }
            switch (placeholder.align) {
            case css::VerticalAlign::Baseline:
                break;
            case css::VerticalAlign::Middle:
                // The middle of the box is half an x above the baseline.
                placeholder.drop = (placeholder.height + setting_.runs[last].around->font.xHeight) / 2.0f;
                break;
            case css::VerticalAlign::Top:
                tallestAtTop = std::max(tallestAtTop, placeholder.height);
                continue;
            case css::VerticalAlign::Bottom:
                tallestAtBottom = std::max(tallestAtBottom, placeholder.height);
                continue;
            }
            extent.unite(Extent{placeholder.drop, placeholder.height - placeholder.drop});
        }
        for (const TextSetting::Element& element : setting_.elements) {
            if (element.first >= last) {
                break; // in document order, so the rest is further on
            }
            if (element.last > first && element.last > element.first) {
                extent.unite(extentOf(*element.style));
            }
        }
        for (const Fallback& fallback : shaped_.fallbacks) {
            if (fallback.byteStart < range.end && fallback.byteEnd > range.start) {
                extent.unite(fallback.extent);
            }
        }
        // These hang from an edge of the line, which grows at the other one.
        extent.below = std::max(extent.below, tallestAtTop - extent.above);
        extent.above = std::max(extent.above, tallestAtBottom - extent.below);

        LineBox box;
        box.top = shaped_.height;
        box.height = extent.above + extent.below;
        box.baseline = box.top + extent.above;
        box.byteStart = range.start;
        box.byteEnd = range.end;
        box.lettersEnd = line.trimmedText().end;
        box.blanks = line.spacesWidth();
        // skparagraph puts half of the letter spacing in front of a line, unless it
        // moved the line to the right or the centre; in CSS all of it follows the
        // letter.
        const TextAlign align = paragraph.paragraphStyle().getTextAlign();
        if ((align != TextAlign::kRight && align != TextAlign::kCenter) || line.width() >= shaped_.laidOutWidth) {
            box.letterShift = line.offset().fX;
        }
        // skparagraph rounds the baseline within the line before it paints.
        line.shiftVertically(box.baseline - std::floor(line.baseline() + 0.5f) - line.offset().fY);
        shaped_.height += box.height;
        shaped_.lines.push_back(box);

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
void InlineContent::forEachTextRect(size_t start, size_t end, Visitor visitor, bool blanks) {
    if (shaped_.lines.empty() || text_.empty()) {
        return;
    }
    ParagraphImpl& paragraph = implementationOf(*shaped_.paragraph);
    paragraph.ensureUTF16Mapping();
    for (size_t i = 0; i < shaped_.lines.size(); ++i) {
        const size_t from = std::max(start, paragraph.getUTF16Index(shaped_.lines[i].byteStart));
        const size_t lineEnd = blanks ? shaped_.lines[i].byteEnd : shaped_.lines[i].lettersEnd;
        const size_t to = std::min(end, paragraph.getUTF16Index(lineEnd));
        if (from >= to) {
            continue;
        }
        for (const TextBox& box :
             paragraph.getRectsForRange(static_cast<unsigned>(from), static_cast<unsigned>(to), RectHeightStyle::kTight,
                                        RectWidthStyle::kTight)) {
            visitor(i, box.rect.makeOffset(-shaped_.lines[i].letterShift, 0.0f));
        }
    }
}

std::vector<layout::Rect> InlineContent::rectsForRange(size_t start, size_t end) {
    std::vector<layout::Rect> result;
    ensureParagraph();
    if (!shaped_.paragraph || end <= start) {
        return result;
    }
    // As high as the line, so the lines of a selection touch.
    forEachTextRect(start, end, [&](size_t line, const SkRect& rect) {
        result.push_back(layout::Rect{rect.left(), shaped_.lines[line].top, rect.width(), shaped_.lines[line].height});
    });
    return result;
}

layout::Rect InlineContent::caretRect(size_t offset) {
    ensureParagraph();
    if (!shaped_.paragraph) {
        return layout::Rect{};
    }
    const float height = shaped_.lines.empty() ? 0.0f : shaped_.lines.front().height;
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
    if (!shaped_.paragraph || text_.empty() || shaped_.lines.empty()) {
        return 0;
    }
    size_t index = 0;
    while (index + 1 < shaped_.lines.size() && y >= shaped_.lines[index + 1].top) {
        ++index;
    }
    ParagraphImpl& paragraph = implementationOf(*shaped_.paragraph);
    paragraph.ensureUTF16Mapping();
    x += shaped_.lines[index].letterShift;
    return static_cast<size_t>(std::max(0, paragraph.lines()[index].getGlyphPositionAtCoordinate(x).position));
}

dom::Element* InlineContent::elementAtPoint(float x, float y, int part) {
    if (elements_.empty()) {
        return nullptr; // plain text belongs to the block, whatever is hit
    }
    // Children come after their parents, so the last match is the innermost.
    for (auto element = elements_.rbegin(); element != elements_.rend(); ++element) {
        if (element->apart != part) {
            continue;
        }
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
    if (!shaped_.paragraph || shaped_.laidOutWidth < 0.0f) {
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
        const FontBox& font = item.shaping->font;
        forEachTextRect(item.paragraphStart, item.paragraphStart + item.paragraphLength,
                        [&](size_t line, const SkRect& rect) {
                            add(line,
                                layout::Rect{rect.left(), shaped_.lines[line].baseline - font.ascent, rect.width(),
                                             font.ascent + font.descent},
                                true);
                        },
                        keepsBlanks(*item.style));
    }

    const Apart shift = element.apart == kText ? Apart{} : aparts_[static_cast<size_t>(element.apart)];
    std::vector<layout::Rect> result;
    for (const Line& line : lines) {
        if (line.solid) {
            result.push_back(layout::Rect{line.rect.x + shift.shiftX, line.rect.y - element.paddingTop + shift.shiftY,
                                          line.rect.width,
                                          line.rect.height + element.paddingTop + element.paddingBottom});
        }
    }
    return result;
}

int InlineContent::partOf(const layout::LayoutBox& box) const {
    const auto found =
        std::find_if(aparts_.begin(), aparts_.end(), [&box](const Apart& apart) { return apart.box == &box; });
    return found == aparts_.end() ? kText : static_cast<int>(found - aparts_.begin());
}

void InlineContent::moveApart(size_t index, float x, float y) {
    Apart& apart = aparts_[index];
    if (apart.around != kText) {
        x += aparts_[static_cast<size_t>(apart.around)].shiftX;
        y += aparts_[static_cast<size_t>(apart.around)].shiftY;
    }
    apart.shiftX = x;
    apart.shiftY = y;
}

layout::Rect InlineContent::frameOfApart(size_t index) {
    const Apart& apart = aparts_[index];
    const InlineElement& element = elements_[apart.element];
    if (const std::vector<layout::Rect> lines = rectsForItems(element); !lines.empty()) {
        return boundsOf(lines);
    }
    const Place place = placeAfter(element.first);
    layout::Rect frame{place.x + apart.shiftX, place.top + apart.shiftY, 0.0f, 0.0f};
    const auto line = std::find_if(shaped_.lines.begin(), shaped_.lines.end(),
                                   [&place](const LineBox& candidate) { return candidate.top == place.top; });
    if (line != shaped_.lines.end()) {
        const FontBox& font = setting_.elements[apart.element].style->font;
        frame.y = line->baseline - font.ascent - element.paddingTop + apart.shiftY;
        frame.height = font.ascent + font.descent + element.paddingTop + element.paddingBottom;
    }
    return frame;
}

layout::Rect InlineContent::reachOfApart(size_t index) {
    const int part = static_cast<int>(index);
    std::vector<layout::Rect> lines;
    for (const InlineElement& element : elements_) {
        if (element.apart == part) {
            const std::vector<layout::Rect> own = rectsForItems(element);
            lines.insert(lines.end(), own.begin(), own.end());
        }
    }
    if (lines.empty()) {
        return {};
    }
    Outsets outsets;
    for (const Item& item : items_) {
        if (item.apart == part && item.placeholder < 0 && item.style) {
            outsets.cover(*item.style);
        }
    }
    const layout::Rect frame = boundsOf(lines);
    return layout::Rect{frame.x - outsets.left, frame.y - outsets.top, frame.width + outsets.left + outsets.right,
                        frame.height + outsets.top + outsets.bottom};
}

std::optional<InlineContent::Place> InlineContent::placeOf(const dom::Element& element) {
    const size_t count = positioned_.size();
    for (size_t i = 1; i <= count; ++i) {
        const size_t index = (lastPositioned_ + i) % count;
        if (positioned_[index].element.get() != &element) {
            continue;
        }
        lastPositioned_ = index;
        if (lastPlaceCount_ != positioned_[index].itemsBefore) {
            lastPlace_ = placeAfter(positioned_[index].itemsBefore);
            lastPlaceCount_ = positioned_[index].itemsBefore;
        }
        Place place = lastPlace_;
        if (positioned_[index].apart != kText) {
            const Apart& moved = aparts_[static_cast<size_t>(positioned_[index].apart)];
            place = {place.x + moved.shiftX, place.top + moved.shiftY, place.below + moved.shiftY};
        }
        return place;
    }
    return std::nullopt;
}

InlineContent::Place InlineContent::placeAfter(size_t count) {
    ensureParagraph();
    if (!shaped_.paragraph || shaped_.lines.empty()) {
        return {};
    }
    const auto placeOn = [this](size_t line, float x) {
        return Place{x, shaped_.lines[line].top, shaped_.lines[line].top + shaped_.lines[line].height};
    };
    for (size_t i = std::min(count, items_.size()); i-- > 0;) {
        const Item& item = items_[i];
        if (item.placeholder >= 0) {
            const InlinePlaceholder& hole = placeholders_[static_cast<size_t>(item.placeholder)];
            if (hole.line >= 0) { // or it is cut off
                return placeOn(static_cast<size_t>(hole.line), hole.x + hole.width);
            }
            continue;
        }
        if (item.length > 0 && text_[item.start + item.length - 1] == '\n') {
            const auto next = std::find_if(shaped_.lines.begin(), shaped_.lines.end(),
                                           [&item](const LineBox& line) { return line.byteStart >= item.byteEnd; });
            const float top = next == shaped_.lines.end() ? shaped_.height : next->top;
            return Place{0.0f, top, top};
        }
        std::optional<Place> place;
        forEachTextRect(item.paragraphStart, item.paragraphStart + item.paragraphLength,
                        [&](size_t line, const SkRect& rect) { place = placeOn(line, rect.right()); });
        if (place) {
            return *place;
        }
    }
    // Nothing before it. The text may begin further to the right, with text-align.
    Place start;
    if (!items_.empty() && items_.front().placeholder >= 0) {
        start.x = placeholders_[static_cast<size_t>(items_.front().placeholder)].x;
    } else {
        bool first = true;
        forEachTextRect(0, 1, [&](size_t, const SkRect& rect) { start.x = std::exchange(first, false) ? rect.left() : start.x; });
    }
    return start;
}

// The paragraph counts in UTF-16 code units; the text is stored as UTF-8.
size_t InlineContent::utf16Length() const { return utf16Units(text_); }

float InlineContent::minContentWidth() {
    ensureParagraph();
    if (!shaped_.paragraph) {
        return 0.0f;
    }
    if (shaped_.minContentWidth < 0.0f) {
        if (setting_.shrinks) {
            shaped_.minContentWidth = 0.0f; // there is always something left to cut off
        } else {
            layout(kUnboundedWidth);
            shaped_.minContentWidth =
                setting_.wraps ? roundWidthUp(shaped_.paragraph->getMinIntrinsicWidth()) : shaped_.lineExtent;
        }
    }
    return shaped_.minContentWidth;
}

// The first time this is what shapes the text.
void InlineContent::setWidth(float width) {
    ParagraphCache* copies = shaped_.common && shaped_.laidOutWidth < 0.0f
                                 ? implementationOf(*shaped_.paragraph).fontCollection()->getParagraphCache()
                                 : nullptr;
    if (copies) {
        copies->turnOn(true);
    }
    shaped_.paragraph->layout(width);
    if (copies) {
        copies->turnOn(false);
    }
    shaped_.laidOutWidth = width;
    shaped_.lines.clear();
}

InlineContent::Size InlineContent::layout(float width) {
    ensureParagraph();
    if (!shaped_.paragraph) {
        return Size{0.0f, 0.0f};
    }
    float target = std::clamp(width, 0.0f, kUnboundedWidth);
    if (!setting_.wraps && !setting_.shrinks && !shaped_.paragraph->didExceedMaxLines()) {
        // Lines that do not wrap run out of the box instead of losing their end,
        // so the paragraph gets the width it needs. Never less than the box has:
        // centred text still has to be centred in it.
        if (shaped_.naturalWidth < 0.0f) {
            setWidth(kUnboundedWidth);
            shaped_.naturalWidth = roundWidthUp(shaped_.paragraph->getMaxIntrinsicWidth());
        }
        target = std::max(target, shaped_.naturalWidth);
    }
    target += kWidthUnit;
    // Lines that all fit are the same at any width, when they begin at the left. Most
    // texts of a game are like that, and each is measured at two or three widths.
    const bool fits = (setting_.align == css::TextAlign::Start || setting_.align == css::TextAlign::Left) &&
                      std::min(shaped_.laidOutWidth, target) >= shaped_.paragraph->getMaxIntrinsicWidth();
    if (shaped_.laidOutWidth != target && !fits) {
        setWidth(target);
    }
    if (shaped_.lines.empty()) {
        if (!shaped_.fallbacksKnown) {
            findFallbacks();
            shaped_.fallbacksKnown = true;
        }
        placeLines();
    }
    // A paragraph of nothing but line breaks has a longest line of -FLT_MAX.
    shaped_.lineExtent = std::max(roundWidthUp(shaped_.paragraph->getLongestLine()), 0.0f);

    // Record where the placeholders ended up so the boxes can be positioned.
    const std::vector<TextBox> boxes = shaped_.paragraph->getRectsForPlaceholders();
    for (size_t i = 0; i < placeholders_.size() && i < boxes.size(); ++i) {
        placeholders_[i].x = boxes[i].rect.left();
        if (placeholders_[i].line >= 0) {
            placeholders_[i].x -= shaped_.lines[static_cast<size_t>(placeholders_[i].line)].letterShift;
        }
    }
    for (size_t i = boxes.size(); i < placeholders_.size(); ++i) {
        // Behind the ellipsis. The box that cuts the text off cuts these off too.
        placeholders_[i].x = std::max(width, shaped_.lineExtent);
        placeholders_[i].y = 0.0f;
    }
    return Size{std::min(std::max(width, 0.0f), shaped_.lineExtent), shaped_.height};
}

InlineContent::Baselines InlineContent::baselinesAt(float width) {
    layout(width);
    if (!shaped_.paragraph) {
        return {};
    }
    baselines_ = Baselines{shaped_.lines.front().baseline, shaped_.lines.back().baseline};
    baselineWidth_ = width;
    return baselines_;
}

void InlineContent::paint(SkCanvas* canvas, float x, float y, int part) {
    if (!shaped_.paragraph || !canvas || shaped_.laidOutWidth < 0.0f) {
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
    if (part != kText) {
        x += aparts_[static_cast<size_t>(part)].shiftX;
        y += aparts_[static_cast<size_t>(part)].shiftY;
    }
    const auto belongs = [part](const Item& item) {
        const css::ComputedStyle* now = item.source->computedStyle();
        return item.apart == part && (!now || now->visibility == css::Visibility::Visible);
    };
    // The paragraph can paint itself when all of its letters belong, but it draws the line
    // of underlined text on through the holes in it, which a browser does not.
    const bool all =
        aparts_.empty() && std::all_of(items_.begin(), items_.end(), [&](const Item& item) {
            return item.placeholder >= 0 || (belongs(item) && (placeholders_.empty() || !item.style ||
                                                               item.style->textDecorationLine == css::kDecorationNone));
        });
    SkSpan<TextLine> lines = implementationOf(*shaped_.paragraph).lines();
    for (size_t i = 0; i < lines.size() && i < shaped_.lines.size(); ++i) {
        const float left = x - shaped_.lines[i].letterShift;
        if (all) {
            lines[i].paint(&painter, left, y + kHalfGoesDown);
            continue;
        }
        paintPart(lines[i], painter, left, y + kHalfGoesDown, [&](const TextStyle& style) {
            const ParagraphPainter::SkPaintOrID paint = style.getForegroundPaintOrID();
            const auto* item = std::get_if<ParagraphPainter::PaintID>(&paint);
            return item && belongs(items_[static_cast<size_t>(*item)]);
        });
    }
}

} // namespace xgu::text
