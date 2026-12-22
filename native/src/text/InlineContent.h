#pragma once

#include "core/RefCounted.h"
#include "css/ComputedStyle.h"
#include "dom/Element.h"
#include "layout/Rect.h"

#include <modules/skparagraph/include/Paragraph.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class SkCanvas;
class SkFont;

namespace xgu::layout {
class LayoutBox;
}

namespace xgu::text {

class DocumentFonts;

// What a child element contributes to the inline formatting context it is in.
enum class InlineRole : uint8_t {
    Hidden,    // nothing at all
    Text,      // its text flows with the rest
    Atomic,    // one indivisible box: an image, a button, an inline-block
    OutOfFlow, // positioned; the text closes up as if it were not there
};
InlineRole inlineRole(const dom::Element& element);

// A hole in the text. Either an atomic inline, whose box the layout engine
// measures, or the horizontal padding, border and margin of an inline element.
struct InlinePlaceholder {
    layout::LayoutBox* box = nullptr; // null for the edge of an inline element
    float width = 0.0f;
    float height = 0.0f;
    // From the top of the hole to the baseline of what is in it.
    float baseline = 0.0f;
    css::VerticalAlign align = css::VerticalAlign::Baseline;
    // Filled after layout: position relative to the paragraph origin, and the
    // line it is on, or -1 when the ellipsis cut it off.
    float x = 0.0f;
    float y = 0.0f;
    int line = -1;
    float drop = 0.0f; // from its top to the baseline of the line
};

// The text of one inline formatting context: the runs collected from a block's
// inline children. skparagraph shapes the text, breaks it into lines and paints
// it; how high the lines are and where their baselines sit follows CSS, which
// skparagraph does not (see placeLines).
class InlineContent {
public:
    // `fonts` are those of the document. `pixelRatio` is the number of device pixels in
    // a CSS px: fonts are measured in whole device pixels.
    InlineContent(DocumentFonts& fonts, float pixelRatio);
    ~InlineContent();

    // What the collected children need from the layout engine.
    struct Delegate {
        // The box of an atomic inline, or null to leave it out.
        std::function<layout::LayoutBox*(dom::Element&)> atomicInline;
        // A positioned element found inside the text.
        std::function<void(dom::Element&)> outOfFlow;
    };

    // Rebuilds the runs from the children [begin, end) of `container`, whose
    // style supplies the text properties. `context` resolves the units of inline
    // padding and margins.
    void build(dom::Element& container, size_t begin, size_t end, const css::LengthContext& context,
               const Delegate& delegate);

    // Builds from one literal string, with no white-space collapsing: the value
    // of a text control is shown exactly as it is.
    void buildLiteral(dom::Element& control, std::string utf8);

    // A text control is never empty: it keeps the height of a line.
    bool empty() const { return text_.empty() && placeholders_.empty() && !literal_; }
    const std::string& text() const { return text_; }

    // Lays the paragraph out at `width` (in CSS px) and returns its size.
    struct Size {
        float width = 0.0f;
        float height = 0.0f;
    };
    Size layout(float width);

    // The least width the text fits into: its longest word, the widest box in it,
    // or the longest line when it does not wrap.
    float minContentWidth();

    // Baselines of the first and the last line, measured from the top.
    struct Baselines {
        float first = 0.0f;
        float last = 0.0f;
    };
    Baselines baselinesAt(float width);
    // What baselinesAt() returned for this width, unless the content or a box in
    // it has changed since.
    std::optional<Baselines> knownBaselines(float width) const {
        return baselineWidth_ == width ? std::optional<Baselines>(baselines_) : std::nullopt;
    }

    // Paints the last laid-out paragraph.
    void paint(SkCanvas* canvas, float x, float y);

    // --- caret and selection geometry, in UTF-16 code units -----------------
    // Boxes covering [start, end), relative to the paragraph origin.
    std::vector<layout::Rect> rectsForRange(size_t start, size_t end);
    // A one-pixel-wide caret box at `offset`.
    layout::Rect caretRect(size_t offset);
    // Offset nearest to a point given relative to the paragraph origin.
    size_t offsetAtPoint(float x, float y);

    // --- inline elements ----------------------------------------------------
    // Inline elements have no box of their own; the paragraph knows where their
    // text landed. Everything is relative to the paragraph origin.
    //
    // The innermost inline element whose text is under the point, or null.
    dom::Element* elementAtPoint(float x, float y);
    // One rectangle per line the element's content occupies, padding included.
    std::vector<layout::Rect> rectsForElement(const dom::Element& element);
    bool hasInlineElements() const { return !elements_.empty(); }
    bool contains(const dom::Element& element) const;
    // Every inline element in the text, parents before their children.
    template <typename Visitor>
    void forEachInlineElement(Visitor visitor) {
        for (const InlineElement& inlineElement : elements_) {
            visitor(*inlineElement.element);
        }
    }

    const std::vector<InlinePlaceholder>& placeholders() const { return placeholders_; }
    // Updates the room reserved for an atomic inline after it was measured.
    void setPlaceholder(const layout::LayoutBox& box, float width, float height, float baseline,
                        css::VerticalAlign align);

    // How far the painted text reaches past a box of the given size: shadows,
    // glyphs that lean out of their line, lines that do not wrap or do not fit.
    struct Outsets {
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
    };
    Outsets paintOutsets(float boxWidth, float boxHeight) const;
    // True when it only places boxes, with nothing but blanks between them.
    bool paintsNothing() const;
    // Width of the longest line of the last layout.
    float lineExtent() const { return lineExtent_; }

    // Invalidates the shaped paragraph (text or style changed).
    void invalidate();
    // True once after the paragraph was shaped again.
    bool takeReshaped() { return std::exchange(reshaped_, false); }

    // Length of the text in UTF-16 code units, which is what the paragraph and
    // the text controls count in.
    size_t utf16Length() const;

private:
    // The text and the holes in it, in document order.
    struct Item {
        size_t start = 0;  // byte range in text_, when it is text
        size_t length = 0;
        int placeholder = -1; // index into placeholders_ otherwise
        RefPtr<dom::Element> source;
        RefPtr<css::ComputedStyle> style;
        // Where the item starts in the paragraph, in UTF-16 units. A placeholder
        // takes one unit there, so this is not the offset in text_.
        size_t paragraphStart = 0;
        size_t paragraphLength = 0;
        // The same in UTF-8, which is what the lines count in.
        size_t byteStart = 0;
        size_t byteEnd = 0;
    };
    // An inline element covers the items [first, last).
    struct InlineElement {
        RefPtr<dom::Element> element;
        size_t first = 0;
        size_t last = 0;
        float marginBefore = 0.0f;
        float marginAfter = 0.0f;
        float paddingTop = 0.0f; // with the border; painted, but takes no room
        float paddingBottom = 0.0f;
        bool hasEdgeBefore = false; // the first item is the element's own edge
        bool hasEdgeAfter = false;
    };
    // The measures of a font that decide the height of a line, in whole pixels
    // like in a browser.
    struct FontBox {
        float ascent = 0.0f;
        float descent = 0.0f;
        float lineGap = 0.0f;
        float xHeight = 0.0f;
        uint32_t face = 0;
    };
    // How far something reaches above and below the baseline of its line.
    struct Extent {
        float above = 0.0f;
        float below = 0.0f;
        void unite(const Extent& other) {
            above = std::max(above, other.above);
            below = std::max(below, other.below);
        }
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
        float letterShift = 0.0f; // see placeLines()
        size_t byteStart = 0; // what is on it, the line break included
        size_t byteEnd = 0;
    };

    void collect(dom::Element& parent, size_t begin, size_t end, const css::LengthContext& context,
                 const Delegate& delegate, bool& lastWasSpace);
    void addText(dom::Element& source, std::string_view text);
    void addEdge(dom::Element& source, float width);
    void trimTrailingSpace();
    void ensureParagraph();
    bool wraps() const;
    std::vector<layout::Rect> rectsForItems(const InlineElement& element);

    FontBox measureFont(const SkFont& font) const;
    Extent extentOf(const FontBox& font, float lineHeight) const;
    const FontBox& fontBox(const RefPtr<css::ComputedStyle>& style);
    Extent extentOf(const RefPtr<css::ComputedStyle>& style);
    void findFallbacks();
    void placeLines();
    // Calls visitor(line index, rectangle) for the text in [start, end), UTF-16
    // units of the paragraph.
    template <typename Visitor>
    void forEachTextRect(size_t start, size_t end, Visitor visitor);

    std::string text_; // UTF-8, after white-space processing
    std::vector<Item> items_;
    std::vector<InlineElement> elements_;
    std::vector<InlinePlaceholder> placeholders_;
    std::vector<LineBox> lines_;
    std::vector<Fallback> fallbacks_;
    std::vector<std::pair<RefPtr<css::ComputedStyle>, FontBox>> fontBoxes_;
    RefPtr<css::ComputedStyle> containerStyle_;
    std::unique_ptr<skia::textlayout::Paragraph> paragraph_;
    float laidOutWidth_ = -1.0f;
    float naturalWidth_ = -1.0f;
    float minContentWidth_ = -1.0f;
    float baselineWidth_ = -1.0f;
    Baselines baselines_;
    float lineExtent_ = 0.0f;
    DocumentFonts& fonts_;
    const float pixelRatio_;
    float paragraphHeight_ = 0.0f;
    bool literal_ = false;
    bool dirty_ = true;
    bool reshaped_ = false;
    bool reshapedLines_ = true; // no fallbacks known for this paragraph yet
};

// White-space processing per CSS `white-space`. Returns the text that should be
// shaped; leading and trailing collapsible space is dropped on request.
std::string processWhiteSpace(std::string_view text, css::WhiteSpace mode, bool trimLeading, bool trimTrailing);

// Applies `text-transform`.
std::string applyTextTransform(std::string_view text, css::TextTransform transform);

} // namespace xgu::text
