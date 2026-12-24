#pragma once

#include "core/RefCounted.h"
#include "css/ComputedStyle.h"
#include "dom/Element.h"
#include "layout/Rect.h"
#include "text/ShapedTexts.h"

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

namespace xgu::layout {
class LayoutBox;
}

namespace xgu::text {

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
    int apart = -1;    // see InlineContent::Apart
};

// The text of one inline formatting context: the runs collected from a block's
// inline children. skparagraph shapes the text, breaks it into lines and paints
// it; how high the lines are and where their baselines sit follows CSS, which
// skparagraph does not (see placeLines).
class InlineContent {
public:
    // `texts` is where the box leaves its shaped text and may find the one of another.
    explicit InlineContent(std::shared_ptr<ShapedTexts> texts);
    ~InlineContent();

    // What the collected children need from the layout engine.
    struct Delegate {
        // The box of an atomic inline, or null to leave it out.
        std::function<layout::LayoutBox*(dom::Element&)> atomicInline;
        // A positioned element found inside the text.
        std::function<void(dom::Element&)> outOfFlow;
        // The box of an inline element that leaves its text, see ComputedStyle, or null
        // to leave it in. What is in the element is asked for before endApart().
        std::function<layout::LayoutBox*(dom::Element&)> beginApart;
        std::function<void()> endApart;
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

    // An inline element that takes its room in the lines like any other, and is painted
    // apart from them with what is in it: it is positioned, or has an effect such as
    // `opacity`. The functions below that take a `part` mean what belongs to the one with
    // that index, or with kText what belongs to none.
    struct Apart {
        layout::LayoutBox* box = nullptr;
        size_t element = 0; // the index in elements_
        int around = -1;    // the one it is in
        // How far `position: relative` moves it, together with those around it.
        float shiftX = 0.0f;
        float shiftY = 0.0f;
    };
    static constexpr int kText = -1;
    // In the order of the document, so each comes after the one around it.
    const std::vector<Apart>& aparts() const { return aparts_; }
    int partOf(const layout::LayoutBox& box) const;
    // Moves one from its place in the lines. The one around it has to be moved before.
    void moveApart(size_t index, float x, float y);
    // Around the lines of the element. An empty one has a place and no width.
    layout::Rect frameOfApart(size_t index);
    // Around everything that paint() may draw for it.
    layout::Rect reachOfApart(size_t index);

    // Whether any of it is there to be seen: `visibility` counts for each element.
    bool isVisible(int part = kText) const;

    // Paints the last laid-out paragraph.
    void paint(SkCanvas* canvas, float x, float y, int part = kText);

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
    dom::Element* elementAtPoint(float x, float y, int part = kText);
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
    template <typename Visitor> void forEachInlineElementOf(int part, Visitor visitor) {
        for (const InlineElement& inlineElement : elements_) {
            if (inlineElement.apart == part) {
                visitor(*inlineElement.element);
            }
        }
    }

    // --- positioned elements ------------------------------------------------
    // Where a positioned element that was found in the text would begin if it were part
    // of it, as the text was laid out last. Empty for any other element.
    struct Place {
        float x = 0.0f;
        float top = 0.0f;   // of its line
        float below = 0.0f; // where a block would begin: under the line, when something is on it
    };
    std::optional<Place> placeOf(const dom::Element& element);
    // The same for one right before the text.
    Place placeAtStart() { return placeAfter(0); }
    // All of them, in the order of the document.
    struct Positioned {
        RefPtr<dom::Element> element;
        size_t itemsBefore = 0;
        size_t boxesBefore = 0; // in LayoutBox::atomicInlines() of the text
        int apart = kText;
    };
    const std::vector<Positioned>& positioned() const { return positioned_; }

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

        void cover(const css::ComputedStyle& style);
    };
    Outsets paintOutsets(float boxWidth, float boxHeight) const;
    // True when it only places boxes, with nothing but blanks between them.
    bool paintsNothing() const;
    // Width of the longest line of the last layout.
    float lineExtent() const { return shaped_.lineExtent; }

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
        RefPtr<const ShapingStyle> shaping; // of a text, once it is shaped
        // Where the item starts in the paragraph, in UTF-16 units. A placeholder
        // takes one unit there, so this is not the offset in text_.
        size_t paragraphStart = 0;
        size_t paragraphLength = 0;
        // The same in UTF-8, which is what the lines count in.
        size_t byteStart = 0;
        size_t byteEnd = 0;
        int apart = kText;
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
        int apart = kText; // itself, when it is one
    };

    void collect(dom::Element& parent, size_t begin, size_t end, const css::LengthContext& context,
                 const Delegate& delegate, bool& lastWasSpace);
    // Where what follows the first `count` items begins.
    Place placeAfter(size_t count);
    void addText(dom::Element& source, std::string_view text);
    void addEdge(dom::Element& source, float width);
    void trimTrailingSpace();
    void ensureParagraph();
    void shape();
    void setWidth(float width);
    // Leaves the shaped text for another box. What it was made from goes with it.
    void park();
    bool wraps() const;
    std::vector<layout::Rect> rectsForItems(const InlineElement& element);

    Extent extentOf(const FontBox& font, float lineHeight) const;
    Extent extentOf(const ShapingStyle& style) const { return extentOf(style.font, style.lineHeight); }
    void findFallbacks();
    void placeLines();
    // Calls visitor(line index, rectangle) for the text in [start, end), UTF-16
    // units of the paragraph.
    // `blanks`: with those at the end of a line.
    template <typename Visitor>
    void forEachTextRect(size_t start, size_t end, Visitor visitor, bool blanks = true);

    std::string text_; // UTF-8, after white-space processing
    std::vector<Item> items_;
    std::vector<InlineElement> elements_;
    std::vector<InlinePlaceholder> placeholders_;
    size_t boxCount_ = 0; // in LayoutBox::atomicInlines() of the text
    std::vector<Apart> aparts_;
    int openApart_ = kText; // the one collect() is in
    std::vector<Positioned> positioned_;
    // They are asked for one after the other, and many of them are in one place.
    size_t lastPositioned_ = 0;
    size_t lastPlaceCount_ = static_cast<size_t>(-1); // the items before lastPlace_, once it is known
    Place lastPlace_;
    RefPtr<css::ComputedStyle> containerStyle_;
    const std::shared_ptr<ShapedTexts> texts_;
    TextSetting setting_;
    ShapedText shaped_; // empty until it is needed, and after invalidate()
    float baselineWidth_ = -1.0f;
    Baselines baselines_;
    bool literal_ = false;
    bool reshaped_ = false;
};

// White-space processing per CSS `white-space`. Returns the text that should be
// shaped; leading and trailing collapsible space is dropped on request.
std::string processWhiteSpace(std::string_view text, css::WhiteSpace mode, bool trimLeading, bool trimTrailing);

// Applies `text-transform`.
std::string applyTextTransform(std::string_view text, css::TextTransform transform);

} // namespace xgu::text
