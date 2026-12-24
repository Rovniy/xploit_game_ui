#pragma once

#include "css/ComputedStyle.h"
#include "dom/Element.h"
#include "layout/GridLayout.h"
#include "layout/Rect.h"
#include "text/InlineContent.h"

#include <yoga/Yoga.h>

#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace xgu::paint {
struct KeptPicture;
struct KeptRuns;
}

namespace xgu::layout {

enum class BoxKind : uint8_t {
    Block,         // block container, laid out as a column flex line
    Flex,          // flex container
    Grid,          // grid container: its items are laid out on their own
    InlineContext, // anonymous box holding an inline formatting context
    InlineElement, // in an InlineContext: an inline element that is painted apart from its text
    Replaced,      // <img> and friends: intrinsic size, no children
};

// One box of the layout tree. Owned by its parent; the root is owned by
// LayoutEngine.
//
// A box keeps its element alive and reads the element's style live, so a script
// that removes nodes between two layouts leaves stale boxes behind but never a
// dangling pointer.
class LayoutBox {
public:
    // `element` is the element the box belongs to; for an anonymous inline box,
    // the one whose children it shows, or the inline element that it paints. `units` is what rem and the viewport
    // units mean; it belongs to the layout engine and outlives the box.
    LayoutBox(BoxKind kind, dom::Element& element, YGConfigRef config, const css::LengthContext& units);
    ~LayoutBox();

    LayoutBox(const LayoutBox&) = delete;
    LayoutBox& operator=(const LayoutBox&) = delete;

    BoxKind kind() const { return kind_; }
    // Not the box of an element, for which Element::layoutBox() stays null. Yoga knows
    // nothing of an InlineElement: its frame is around what its text came to.
    bool isAnonymous() const { return kind_ == BoxKind::InlineContext || kind_ == BoxKind::InlineElement; }
    // Null for anonymous boxes.
    dom::Element* element() const { return isAnonymous() ? nullptr : owner_.get(); }
    // The element whose style applies and whose children are laid out here.
    dom::Element& owner() const { return *owner_; }
    const css::ComputedStyle* style() const { return owner_->computedStyle(); }
    // Resolves the lengths of this box's style.
    css::LengthContext lengthContext() const;

    YGNodeRef yogaNode() const { return yogaNode_; }

    LayoutBox* parent() const { return parent_; }
    const std::vector<std::unique_ptr<LayoutBox>>& children() const { return children_; }
    LayoutBox& addChild(std::unique_ptr<LayoutBox> child);
    // Hands the children over so they can be given back with addChild(). Yoga
    // keeps the old list until syncLayoutChildren() replaces it in one go, and
    // what it measured for the children that stay remains valid.
    std::vector<std::unique_ptr<LayoutBox>> takeChildren() { return std::exchange(children_, {}); }
    void syncLayoutChildren();

    // Frames in document coordinates (CSS px), filled after layout.
    const Rect& borderBox() const { return borderBox_; }
    Rect paddingBox() const;
    Rect contentBox() const;
    void setBorderBox(const Rect& rect) { borderBox_ = rect; }

    // Edge sizes resolved by Yoga.
    float borderEdge(css::Side side) const { return borderEdges_[side]; }
    float paddingEdge(css::Side side) const { return paddingEdges_[side]; }
    void setEdges(const std::array<float, 4>& border, const std::array<float, 4>& padding) {
        borderEdges_ = border;
        paddingEdges_ = padding;
    }

    // Everything the box and its descendants cover, in document coordinates,
    // without transforms and without what a scroll container hides.
    const Rect& overflowRect() const { return overflowRect_; }
    void setOverflowRect(const Rect& rect) { overflowRect_ = rect; }

    // --- inline formatting context -------------------------------------------
    text::InlineContent* inlineContent() const { return inlineContent_.get(); }
    text::InlineContent& ensureInlineContent(const std::shared_ptr<text::ShapedTexts>& texts);
    // The children of owner() an anonymous box shows: [begin, end).
    size_t inlineBegin() const { return inlineBegin_; }
    size_t inlineEnd() const { return inlineEnd_; }
    void setInlineRange(size_t begin, size_t end) {
        inlineBegin_ = begin;
        inlineEnd_ = end;
    }

    // Atomic inlines (an <img>, a button, an inline-block) inside this inline
    // formatting context. They are NOT Yoga children: a node with a measure
    // function may not have any, so the paragraph positions them instead.
    //
    // An InlineElement is in this list too and has one of its own, with what is
    // painted with it: the atomic inlines in it, and what is positioned in it.
    LayoutBox& addAtomicInline(std::unique_ptr<LayoutBox> box);
    const std::vector<std::unique_ptr<LayoutBox>>& atomicInlines() const { return atomicInlines_; }
    std::vector<std::unique_ptr<LayoutBox>> takeAtomicInlines() { return std::exchange(atomicInlines_, {}); }
    // The box of the text that this one is in, itself included. Null outside of a text.
    LayoutBox* textBox();
    const LayoutBox* textBox() const { return const_cast<LayoutBox*>(this)->textBox(); }

    // --- detached layout ------------------------------------------------------
    // Yoga lays a tree out as a whole. A box that takes part in its parent's
    // paint order but not in its layout, such as an atomic inline or a fixed
    // box, hangs off a root node of its own that stands for its containing block.
    void detachLayout(YGConfigRef config);
    YGNodeRef layoutRoot() const { return layoutRoot_; }

    // Whether the percentages in its height, its min-height and its max-height count.
    // They are `auto` in a box whose height follows from its content. Unknown when it
    // has none, or when they always count.
    std::optional<bool> percentHeights() const { return percentHeights_; }
    void setPercentHeights(std::optional<bool> count) { percentHeights_ = count; }
    // One of the three as it counts.
    css::Length usedHeight(const css::Length& height) const {
        return percentHeights_ == false && height.isRelative() ? css::Length::automatic() : height;
    }

    // How a minimum and a maximum in per cent go to Yoga. Along the parent, the width in a
    // flex row and the height in a column or a block, Yoga takes such a percentage of the
    // box around the parent.
    enum class LimitsAs : uint8_t {
        Percent,
        // Of what the parent has, along it. Where its size has something to do with this
        // box that would come back, and it stays a percentage.
        Points,
        // The parent is as wide as its content. A minimum does not make it wider.
        MaximumOnly,
    };
    struct Limits {
        LimitsAs width = LimitsAs::Percent;
        LimitsAs height = LimitsAs::Percent;
        bool operator==(const Limits&) const = default;
        bool hasPoints() const { return width == LimitsAs::Points || height == LimitsAs::Points; }
    };
    // Unknown when there are none in per cent.
    const std::optional<Limits>& limits() const { return limits_; }
    void setLimits(std::optional<Limits> limits) { limits_ = limits; }

    // Whether its flex-basis is not auto and yet counts as `content`, because the flex
    // container is as large along it as what is in it.
    bool basisIsContent() const { return basisIsContent_; }
    void setBasisIsContent(bool content) { basisIsContent_ = content; }

    // --- grid -----------------------------------------------------------------
    // Yoga has no grid. The node of a grid container has one leaf in place of its
    // items, whose measure function runs the grid; the items hang off roots of
    // their own, sized to their areas. Its absolutely positioned children stay
    // children of the node, after the leaf.
    YGNodeRef gridNode() const { return gridNode_; }
    // What the last layout of the grid came to: null before there was one.
    const GridOutput* gridLayout() const { return gridLayout_.get(); }
    void setGridLayout(GridOutput output) { gridLayout_ = std::make_unique<GridOutput>(std::move(output)); }
    // The area of a grid item, from the content box of its grid.
    const std::optional<Rect>& gridArea() const { return gridArea_; }
    void setGridArea(const Rect& area) { gridArea_ = area; }
    // What its grid found out about the size of an item, kept until something in
    // the item changes: an item of an inventory is not laid out again because
    // another one changed.
    struct GridItemSizes {
        std::optional<float> maxContentWidth;
        struct Height {
            float width = 0.0f; // of the area
            int across = 0;     // how the item is aligned in it, a YGAlign
            float height = 0.0f;
        };
        std::vector<Height> heights;
    };
    GridItemSizes& gridItemSizes() { return gridItemSizes_; }
    // What a grid measured on an axis whose size it was not given. A grid laid
    // out at that size is as big as its tracks, not given a size from outside.
    struct GridMeasured {
        std::optional<float> width;
        std::optional<float> height;
    };
    GridMeasured& gridMeasured() { return gridMeasured_; }
    // Set while the items are laid out as somebody measured the grid, and not in the
    // areas of its last layout.
    bool gridItemsAreTried() const { return gridItemsAreTried_; }
    void setGridItemsAreTried(bool tried) { gridItemsAreTried_ = tried; }

    // --- invalidation ---------------------------------------------------------
    // What the next layout has to do with this box. A new box needs its style.
    enum Pending : uint8_t {
        kPendingNone = 0,
        kPendingStyle = 1 << 0,    // copy the style into the Yoga node
        kPendingChildren = 1 << 1, // build the child boxes again
        kPendingText = 1 << 2,     // collect and shape the text again
    };
    void request(uint8_t pending) { pending_ = static_cast<uint8_t>(pending_ | pending); }
    bool isPending(uint8_t mask) const { return (pending_ & mask) != 0; }
    uint8_t takePending(uint8_t mask = 0xFF) {
        const uint8_t pending = pending_ & mask;
        pending_ = static_cast<uint8_t>(pending_ & ~mask);
        return pending;
    }

    // What its percentages with px added were resolved against, when it has any, and
    // its limits in points: Yoga gets what a calc() of the two makes of that, and it has
    // to be made again when the containing block turns out to be of another size.
    struct MixedBasis {
        // Not another size only because it was calculated on another way.
        static constexpr float kNear = 0.005f;
        static constexpr float kNearAlong = 0.0005f; // half of what is lost when frames are rounded to pixels

        bool ofParent = false; // whether it has any of the containing block
        float width = 0.0f;
        float height = 0.0f;
        bool ofOwn = false; // of its own content box, the gaps
        float ownWidth = 0.0f;
        float ownHeight = 0.0f;
        bool ofRoom = false; // of what the parent has along it, the limits
        float room = 0.0f;
        std::optional<float> expectedRoom; // before the layout, see LayoutEngine::expectedContentSize()
    };
    const std::optional<MixedBasis>& mixedBasis() const { return mixedBasis_; }
    void setMixedBasis(std::optional<MixedBasis> basis) { mixedBasis_ = basis; }

    // The position Yoga gave this box, before it was rounded to device pixels.
    // Lets a layout skip a subtree that neither changed nor moved.
    float layoutX() const { return layoutX_; }
    float layoutY() const { return layoutY_; }
    void setLayoutPosition(float x, float y) {
        layoutX_ = x;
        layoutY_ = y;
    }

    // The least width this box fits into, its own `width` aside; unknown after
    // anything in it has changed. See LayoutEngine::minContentWidth().
    std::optional<float> minContentWidth() const { return minContentWidth_; }
    void setMinContentWidth(std::optional<float> width) { minContentWidth_ = width; }

    // Where the first baseline of this box is at the sizes it was measured with,
    // for as long as the layout that asked goes on. See nestedBaseline().
    struct MeasuredBaseline {
        float width = 0.0f;
        float height = 0.0f;
        float value = 0.0f;
    };
    std::vector<MeasuredBaseline>& measuredBaselines(uint32_t pass) {
        if (baselinePass_ != pass) {
            baselinePass_ = pass;
            measuredBaselines_.clear();
        }
        return measuredBaselines_;
    }

    // --- damage ---------------------------------------------------------------
    // Asks for this box alone to be painted again. An anonymous box has no
    // element whose dirty bits could say so.
    void requestRepaint() { repaint_ = true; }
    bool takeRepaint() { return std::exchange(repaint_, false); }
    // Where this box landed the last time it was painted, in device pixels: the
    // whole of it, and the part that was visible through the clips around it.
    // The painter compares them with the new ones to work out what part of the
    // surface has to be redrawn.
    const Rect& lastPaintedPosition() const { return lastPaintedPosition_; }
    const Rect& lastPaintedBounds() const { return lastPaintedBounds_; }
    bool hasPaintedBefore() const { return paintedBefore_; }
    void markPainted(const Rect& position, const Rect& visible) {
        lastPaintedPosition_ = position;
        lastPaintedBounds_ = visible;
        paintedBefore_ = true;
    }

    // --- what painting found out ----------------------------------------------
    // Around everything that was painted with this box, in the coordinates its border
    // box is in: a list of a thousand rows is not walked to find the twenty that show.
    // Unknown after a layout has touched the box or anything in it; a change of a style
    // is told by the dirty bits. What leaves the tree order counts for the box that
    // paints it, see paint::stackedBoxes().
    const std::optional<Rect>& paintReach() const { return paintReach_; }
    void setPaintReach(const Rect& reach) { paintReach_ = reach; }
    void forgetPaintReach() { paintReach_.reset(); }
    // Whether any of it was on the surface.
    bool wasOnSurface() const { return onSurface_; }
    void setOnSurface(bool on) { onSurface_ = on; }
    // Whether something in here leaves the tree order. Good for as long as paintReach().
    bool hasStackedInside() const { return stackedInside_; }
    void setStackedInside(bool inside) { stackedInside_ = inside; }
    // What painting the inside of the box came to, good for as long as paintReach().
    struct Painted {
        Rect reach;         // as paintReach(), before a filter and a transformation of the box
        uint32_t boxes = 0; // that were drawn
        // Something in it reads the page behind it, which no picture has.
        bool live = false;
        // Something in it was not drawn because it is off the surface, or because a clip
        // around the box hides it.
        bool leftOut = false;
        bool isContext = false;    // so with what is stacked in it
        bool showsTexture = false; // of the host, in the box itself
    };
    const Painted& painted() const { return painted_; }
    void setPainted(const Painted& painted) { painted_ = painted; }
    // Null when there is none.
    paint::KeptPicture* keptPicture() const { return keptPicture_.get(); }
    void keepPicture(std::unique_ptr<paint::KeptPicture> picture);
    // Of what is stacked in the box.
    paint::KeptRuns* keptRuns() const { return keptRuns_.get(); }
    void keepRuns(std::unique_ptr<paint::KeptRuns> runs);

    // --- scrolling -----------------------------------------------------------
    // How far the content is scrolled, in CSS pixels. Applied when painting and
    // hit testing rather than baked into the frames, so scrolling never has to
    // run layout again.
    float scrollLeft() const { return scrollLeft_; }
    float scrollTop() const { return scrollTop_; }
    // Clamps to the scrollable range; returns true when the offset moved.
    bool setScroll(float left, float top);

    // Size of the content, at least the size of the padding box.
    float scrollWidth() const { return scrollWidth_; }
    float scrollHeight() const { return scrollHeight_; }
    // Returns true when the size has changed.
    bool setScrollSize(float width, float height);

    float maxScrollLeft() const;
    float maxScrollTop() const;
    // True when the style asks for scrolling and there is something to scroll.
    bool scrollsHorizontally() const;
    bool scrollsVertically() const;

    // The bars the pointer is over or drags; they are painted wider.
    static constexpr uint8_t kScrollbarVertical = 1;
    static constexpr uint8_t kScrollbarHorizontal = 2;
    uint8_t activeScrollbars() const { return activeScrollbars_; }
    void setActiveScrollbars(uint8_t bars) { activeScrollbars_ = bars; }

    // Intrinsic size of a replaced box (image, and later video).
    void setIntrinsicSize(float width, float height) {
        intrinsicWidth_ = width;
        intrinsicHeight_ = height;
    }
    float intrinsicWidth() const { return intrinsicWidth_; }
    float intrinsicHeight() const { return intrinsicHeight_; }

private:
    BoxKind kind_;
    bool repaint_ = false;
    RefPtr<dom::Element> owner_;
    const css::LengthContext* units_;
    YGNodeRef yogaNode_ = nullptr;
    YGNodeRef layoutRoot_ = nullptr;
    YGNodeRef gridNode_ = nullptr;
    std::unique_ptr<GridOutput> gridLayout_;
    std::optional<Rect> gridArea_;
    GridItemSizes gridItemSizes_;
    GridMeasured gridMeasured_;
    bool gridItemsAreTried_ = false;
    std::optional<MixedBasis> mixedBasis_;
    std::optional<bool> percentHeights_;
    std::optional<Limits> limits_;
    bool basisIsContent_ = false;
    LayoutBox* parent_ = nullptr;
    std::vector<std::unique_ptr<LayoutBox>> children_;
    Rect borderBox_;
    Rect overflowRect_;
    std::array<float, 4> borderEdges_{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<float, 4> paddingEdges_{0.0f, 0.0f, 0.0f, 0.0f};
    std::unique_ptr<text::InlineContent> inlineContent_;
    size_t inlineBegin_ = 0;
    size_t inlineEnd_ = 0;
    std::vector<std::unique_ptr<LayoutBox>> atomicInlines_;
    uint8_t pending_ = kPendingStyle;
    std::optional<float> minContentWidth_;
    std::vector<MeasuredBaseline> measuredBaselines_;
    uint32_t baselinePass_ = 0;
    float layoutX_ = 0.0f;
    float layoutY_ = 0.0f;
    float intrinsicWidth_ = 0.0f;
    float intrinsicHeight_ = 0.0f;
    float scrollLeft_ = 0.0f;
    float scrollTop_ = 0.0f;
    float scrollWidth_ = 0.0f;
    float scrollHeight_ = 0.0f;
    uint8_t activeScrollbars_ = 0;
    Rect lastPaintedPosition_;
    Rect lastPaintedBounds_;
    bool paintedBefore_ = false;
    bool onSurface_ = false;
    bool stackedInside_ = false;
    std::optional<Rect> paintReach_;
    Painted painted_;
    std::unique_ptr<paint::KeptPicture> keptPicture_;
    std::unique_ptr<paint::KeptRuns> keptRuns_;
};

} // namespace xgu::layout
