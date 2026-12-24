#pragma once

#include "dom/BoxProvider.h"
#include "layout/LayoutBox.h"
#include "render/DamageRegion.h"

#include <memory>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

namespace xgu::dom {
class Document;
class Element;
class Node;
} // namespace xgu::dom

namespace xgu::layout {

// Builds the box tree from the styled DOM and runs Yoga over it.
//
// Block containers are laid out as column flex containers (documented deviation
// in docs/css-support.md); each run of inline content in a block becomes one
// anonymous InlineContext box measured through skparagraph.
//
// Work is proportional to what changed. The DOM says where the changes are
// (kDirtyLayoutTree, kDirtyLayout, kDirtyText), only those boxes are rebuilt,
// restyled or reshaped, Yoga reuses what it measured for the rest, and frames
// are read back only from the nodes it touched.
class LayoutEngine final : public dom::BoxProvider {
public:
    explicit LayoutEngine(dom::Document& document);
    ~LayoutEngine();

    // Brings the box tree up to date with the DOM and lays it out for the given
    // viewport (CSS px). Returns right away when nothing changed, so it is safe
    // to call every frame and before every geometry read.
    void layout(float viewportWidth, float viewportHeight, float devicePixelRatio = 1.0f);

    LayoutBox* root() const { return root_.get(); }
    // Box of an element, or nullptr when it generates none (display:none).
    LayoutBox* boxFor(const dom::Element& element) const override;
    std::vector<Rect> inlineRectsFor(const dom::Element& element) const override;
    // The anonymous boxes that may hold the text of an inline element.
    std::vector<LayoutBox*> inlineBoxesFor(const dom::Element& element) const;

    float viewportWidth() const { return viewportWidth_; }
    float viewportHeight() const { return viewportHeight_; }

    // Rounds a rectangle to whole device pixels, edge by edge.
    Rect snapToPixels(const Rect& rect) const { return snap(rect.x, rect.y, rect.width, rect.height, false); }

    // Called by the measure callback for every text box Yoga asks about.
    void noteMeasured(LayoutBox& box) { measured_.push_back(&box); }
    // Called by the measure callback of the leaf of a grid: runs the grid.
    YGSize measureGrid(LayoutBox& box, float width, YGMeasureMode widthMode, float height, YGMeasureMode heightMode);
    // Tells one layout() from the next.
    uint32_t pass() const { return pass_; }

    // Forces a full rebuild on the next layout() call.
    void invalidateTree() { treeDirty_ = true; }

    // A box with a calc() of a percentage and px forgets it as it goes away.
    void forgetMixed(LayoutBox* box) { mixedBoxes_.erase(box); }

    // What boxes that no longer exist left on the surface, in device pixels,
    // since the last call. The painter has to redraw it: nobody else remembers.
    render::DamageRegion takeRemovedBounds() { return std::exchange(removedBounds_, {}); }
    // True once after the whole tree was replaced, or after rem, vw or vh have come to
    // mean something else: a corner in rem looks different in a box that stays as it is.
    bool takeWholeTreeChanged() { return std::exchange(wholeTreeChanged_, false); }

private:
    // --- building -------------------------------------------------------------
    std::unique_ptr<LayoutBox> makeBox(BoxKind kind, dom::Element& element);
    std::unique_ptr<LayoutBox> buildBox(dom::Element& element);
    void buildChildren(dom::Element& element, LayoutBox& box);
    // Builds the children again, keeping the boxes that can stay: adding a row
    // to a list costs one row.
    void rebuildChildren(LayoutBox& box);
    // Puts what a text holds into formerAtomics_.
    void takeBoxesInText(LayoutBox& holder);
    // Former boxes of the children of the box rebuildChildren() is working on.
    struct FormerBoxes {
        std::vector<std::unique_ptr<LayoutBox>> boxes;
        size_t cursor = 0;
    };
    std::unique_ptr<LayoutBox> reuseBox(dom::Element& element, const LayoutBox& parent, FormerBoxes& former);
    void buildInlineRun(dom::Element& container, size_t begin, size_t end, LayoutBox& parent);
    void addChildBox(dom::Element& child, LayoutBox& parent);
    void noteRemoved(const LayoutBox& box);
    void updateIntrinsicSize(LayoutBox& box);

    // --- updating -------------------------------------------------------------
    // Walks the dirty part of the DOM and leaves requests on the boxes.
    void collectDirty(dom::Node& node);
    // The box that holds what `element` contributes: its own, or the one of the
    // nearest ancestor for an inline element.
    LayoutBox* nearestBox(const dom::Element& element) const;
    void requestText(const dom::Element& element);
    // Carries the requests out, from the root down.
    void refresh(LayoutBox& box, bool restyleAll);
    void update(LayoutBox& box, bool restyleAll);
    // Gives an item of a flex container the limits CSS has and Yoga has not:
    // "min-width: auto" and "min-height: auto" mean the size of the content.
    // applyStyle() takes them away again.
    void limitShrinking(LayoutBox& item);
    // The least width a box fits into without its content sticking out: the
    // longest word, the widest image. With `outer` as its parent sees it, with its
    // own width and margins. A box that clips its content asks for no room.
    float minContentWidth(LayoutBox& box);
    float outerMinWidth(LayoutBox& box);
    void rebuildText(LayoutBox& box);
    // With `again` after a round of the layout, whose frames say how large things are.
    void applyStyle(LayoutBox& box, bool again = false);
    // The width or the height that the content box of `box` is going to have, where the
    // styles of the boxes around it say it: the layout that starts from it needs no second
    // round. Empty where only a layout tells.
    std::optional<float> expectedContentSize(const LayoutBox& box, bool ofWidth) const;
    // Whether its limits in points were made of another size than its parent will have.
    bool expectsAnotherRoom(const LayoutBox& box) const;
    // What the percentages of a box are shares of, from the frames of the last
    // layout: the content box of its parent, the padding box of the containing
    // block of a positioned box, the viewport of a fixed one, and the viewport
    // too before there were any frames.
    Rect percentBasis(const LayoutBox& box) const;
    // Applies the style again to the boxes whose calc() of a percentage and px was
    // resolved against another size than their containing block has now. True
    // when there was one, and the layout has to run again.
    bool reapplyMixed();
    bool hasOtherBasis(const LayoutBox& box, const LayoutBox::MixedBasis& used) const;

    // --- reading the result back ----------------------------------------------
    void transferFrames(LayoutBox& box, float parentX, float parentY);
    // What "margin: auto" adds to the place of a positioned box: the room left
    // between its insets. Yoga has no such rule.
    struct Offset {
        float x = 0.0f;
        float y = 0.0f;
    };
    Offset automaticMargins(const LayoutBox& box) const;
    // How far `position: relative` moves a box, or an inline element, in `container`.
    Offset relativeShift(const LayoutBox& box, const LayoutBox& container) const;
    // Where a positioned child of a block would begin if it were in the flow, from the
    // border box of the block. `before` and `next` are the boxes around it that are in
    // the flow, or null; a text in `next` is laid out. An axis with an inset does not ask.
    Offset placeInFlow(const LayoutBox& child, const LayoutBox* before, LayoutBox* next);
    // Lays the text of a box out at the width the box ended up with.
    text::InlineContent::Size settleText(LayoutBox& box);
    // Gives the inline elements that are painted apart from `text` their frames, and what is
    // positioned in them its place. Returns what they cover.
    Rect transferAparts(LayoutBox& text, bool reshaped);
    // Lays out a positioned box that has a root of its own, once its containing block has
    // its frame: a fixed one, and one in an inline element that is painted apart.
    void layoutOutOfFlow(LayoutBox& box);
    void collectFixed(LayoutBox& box);
    // The grid at the size of its leaf: the areas, and each item laid out in its own.
    void layoutGridItems(LayoutBox& box);
    // Places the items and sizes the tracks. Without a width the grid is as wide
    // as its content wants; with `minContent` only the least width is wanted.
    GridOutput runGrid(LayoutBox& box, std::optional<float> width, std::optional<float> height, bool minContent,
                       const GridRepeatRoom& columnRoom, const GridRepeatRoom& rowRoom);
    // The room repeat(auto-fill) counts with on an axis whose size comes from the
    // tracks: the width or height of the grid, else its max, else its min.
    GridRepeatRoom repeatRoom(const LayoutBox& box, bool rows) const;
    void layoutFixed();
    Rect snap(float x, float y, float width, float height, bool isText) const;

    dom::Document& document_;
    // The boxes with a calc() of a percentage and px. Before root_, which empties it.
    std::unordered_set<LayoutBox*> mixedBoxes_;
    std::unique_ptr<LayoutBox> root_;
    YGConfigRef config_ = nullptr;
    float viewportWidth_ = 0.0f;
    float viewportHeight_ = 0.0f;
    float devicePixelRatio_ = 1.0f;
    std::shared_ptr<text::ShapedTexts> texts_;
    css::LengthContext units_; // what rem, vw and vh mean right now
    bool treeDirty_ = true;
    bool wholeTreeChanged_ = false;
    // Boxes came or went, so fixedBoxes_ is out of date.
    bool boxesChanged_ = false;
    // This layout has applied a style or built boxes, so further in a percentage of a
    // height may count that did not, or the other way round.
    bool heightsMayDiffer_ = false;
    std::vector<LayoutBox*> fixedBoxes_;
    std::vector<LayoutBox*> measured_;
    uint32_t pass_ = 0;
    FormerBoxes formerChildren_;
    FormerBoxes formerAtomics_; // and what else is laid out on its own, out of the texts among formerChildren_
    render::DamageRegion removedBounds_;
};

} // namespace xgu::layout
