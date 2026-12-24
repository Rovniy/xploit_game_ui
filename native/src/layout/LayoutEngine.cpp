#include "layout/LayoutEngine.h"

#include "core/Log.h"
#include "core/AssetLoader.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/TextControl.h"
#include "layout/GridLayout.h"
#include "paint/ImageCache.h"

#include <yoga/YGConfig.h>
#include <yoga/YGNode.h>
#include <yoga/YGNodeLayout.h>
#include <yoga/YGNodeStyle.h>
#include <yoga/algorithm/Baseline.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>

namespace xgu::layout {
namespace {

using css::ComputedStyle;
using css::Length;
using css::LengthUnit;

constexpr YGEdge kEdges[4] = {YGEdgeTop, YGEdgeRight, YGEdgeBottom, YGEdgeLeft};

// Applies a CSS length to a Yoga setter trio (points / percent / auto). Yoga
// has no calc(), so a percentage with px added becomes points of `basis`. A size
// does not, see applyStyle().
template <typename SetPoint, typename SetPercent, typename SetAuto>
void applyLength(const Length& length, float basis, bool mayBeNegative, float fontSize, float rootFontSize,
                 float viewportWidth, float viewportHeight, SetPoint setPoint, SetPercent setPercent, SetAuto setAuto) {
    switch (length.unit) {
    case LengthUnit::Auto:
        setAuto();
        return;
    case LengthUnit::None:
        setPoint(YGUndefined);
        return;
    case LengthUnit::Percent:
        setPercent(length.value);
        return;
    case LengthUnit::Mixed: {
        const float points = length.value / 100.0f * basis + length.offset;
        setPoint(mayBeNegative ? points : std::max(0.0f, points));
        return;
    }
    default: {
        css::LengthContext context;
        context.fontSize = fontSize;
        context.rootFontSize = rootFontSize;
        context.viewportWidth = viewportWidth;
        context.viewportHeight = viewportHeight;
        setPoint(css::resolveLength(length, context, 0.0f));
        return;
    }
    }
}

YGFlexDirection toYogaDirection(const ComputedStyle& style) {
    if (!style.isFlexContainer()) {
        // Block containers stack their children vertically.
        return YGFlexDirectionColumn;
    }
    switch (style.flexDirection) {
    case css::FlexDirection::Row:
        return YGFlexDirectionRow;
    case css::FlexDirection::RowReverse:
        return YGFlexDirectionRowReverse;
    case css::FlexDirection::Column:
        return YGFlexDirectionColumn;
    case css::FlexDirection::ColumnReverse:
        return YGFlexDirectionColumnReverse;
    }
    return YGFlexDirectionColumn;
}

YGJustify toYogaJustify(css::Justify justify) {
    switch (justify) {
    case css::Justify::FlexEnd:
        return YGJustifyFlexEnd;
    case css::Justify::Center:
        return YGJustifyCenter;
    case css::Justify::SpaceBetween:
        return YGJustifySpaceBetween;
    case css::Justify::SpaceAround:
        return YGJustifySpaceAround;
    case css::Justify::SpaceEvenly:
        return YGJustifySpaceEvenly;
    case css::Justify::FlexStart:
        break;
    }
    return YGJustifyFlexStart;
}

YGAlign toYogaAlign(css::Align align, YGAlign fallback) {
    switch (align) {
    case css::Align::FlexStart:
        return YGAlignFlexStart;
    case css::Align::FlexEnd:
        return YGAlignFlexEnd;
    case css::Align::Center:
        return YGAlignCenter;
    case css::Align::Stretch:
        return YGAlignStretch;
    case css::Align::Baseline:
        return YGAlignBaseline;
    case css::Align::SpaceBetween:
        return YGAlignSpaceBetween;
    case css::Align::SpaceAround:
        return YGAlignSpaceAround;
    case css::Align::SpaceEvenly:
        return YGAlignSpaceEvenly;
    case css::Align::Auto:
        break;
    }
    return fallback;
}

YGPositionType toYogaPosition(css::PositionType position) {
    switch (position) {
    case css::PositionType::Relative:
        return YGPositionTypeRelative;
    case css::PositionType::Absolute:
    case css::PositionType::Fixed:
        return YGPositionTypeAbsolute;
    case css::PositionType::Static:
        break;
    }
    return YGPositionTypeStatic;
}

YGOverflow toYogaOverflow(css::Overflow overflow) {
    switch (overflow) {
    case css::Overflow::Hidden:
        return YGOverflowHidden;
    case css::Overflow::Scroll:
    case css::Overflow::Auto:
        return YGOverflowScroll;
    case css::Overflow::Visible:
        break;
    }
    return YGOverflowVisible;
}

void measureAtomicInlines(LayoutBox& inlineBox, float available);

// Calls visit(box) for what is laid out on its own in a text, or in an inline element that
// is painted apart from it: the atomic inlines, and what is positioned in such an element.
template <typename Visit> void forEachBoxInText(const LayoutBox& holder, const Visit& visit) {
    for (const std::unique_ptr<LayoutBox>& child : holder.atomicInlines()) {
        if (child->kind() == BoxKind::InlineElement) {
            forEachBoxInText(*child, visit);
        } else {
            visit(*child);
        }
    }
}

LayoutEngine& engineOf(const LayoutBox& box) {
    return *static_cast<LayoutEngine*>(YGConfigGetContext(YGNodeGetConfig(box.yogaNode())));
}

// Which line of a box the text next to it lines up with.
enum class Line : uint8_t { First, Last };

// The baseline of a text box that is `width` wide. The last measurement may
// have been for another width, where another word or a box of another height is
// on that line.
float baselineAt(LayoutBox& box, float width, Line line) {
    text::InlineContent& content = *box.inlineContent();
    std::optional<text::InlineContent::Baselines> baselines = content.knownBaselines(width);
    if (!baselines) {
        engineOf(box).noteMeasured(box);
        measureAtomicInlines(box, width);
        baselines = content.baselinesAt(width);
    }
    return line == Line::First ? baselines->first : baselines->last;
}

LayoutBox& boxOf(YGNodeConstRef node) { return *static_cast<LayoutBox*>(YGNodeGetContext(node)); }

bool isAlignedToBaseline(YGNodeConstRef item, YGNodeConstRef container) {
    const YGAlign own = YGNodeStyleGetAlignSelf(item);
    return (own == YGAlignAuto ? YGNodeStyleGetAlignItems(container) : own) == YGAlignBaseline;
}

// Where the baseline of a box is, from the top of its border box. Negative when
// there is no text in it. The node has to be laid out: it may be a copy, so the
// geometry comes from the node and not from the box.
float baselineOf(YGNodeConstRef node, Line line) {
    LayoutBox& box = boxOf(node);
    if (const text::InlineContent* content = box.inlineContent()) {
        return content->empty() ? -1.0f : baselineAt(box, YGNodeLayoutGetWidth(node), line);
    }
    const size_t count = YGNodeGetChildCount(node);
    const auto childAt = [node](size_t index) { return YGNodeGetChild(const_cast<YGNodeRef>(node), index); };

    if (box.kind() == BoxKind::Flex) {
        // The first item decides, or the first one that is aligned to a baseline.
        // Without text in it, it stands on the baseline.
        const YGFlexDirection direction = YGNodeStyleGetFlexDirection(node);
        const bool row = direction == YGFlexDirectionRow || direction == YGFlexDirectionRowReverse;
        YGNodeRef item = nullptr;
        for (size_t i = 0; i < count; ++i) {
            YGNodeRef child = childAt(i);
            if (YGNodeStyleGetPositionType(child) == YGPositionTypeAbsolute) {
                continue;
            }
            const bool aligned = row && isAlignedToBaseline(child, node);
            if (!item || aligned) {
                item = child;
            }
            if (!row || aligned) {
                break;
            }
        }
        if (!item) {
            return -1.0f;
        }
        const float baseline = baselineOf(item, Line::First);
        return YGNodeLayoutGetTop(item) + (baseline >= 0.0f ? baseline : YGNodeLayoutGetHeight(item));
    }

    for (size_t i = 0; i < count; ++i) {
        YGNodeRef child = childAt(line == Line::First ? i : count - 1 - i);
        if (YGNodeStyleGetPositionType(child) == YGPositionTypeAbsolute) {
            continue;
        }
        const float baseline = baselineOf(child, line);
        if (baseline >= 0.0f) {
            return YGNodeLayoutGetTop(child) + baseline;
        }
    }
    return -1.0f;
}

bool hasTag(const LayoutBox& box, html::HtmlTag tag) { return !box.isAnonymous() && box.owner().knownTag() == tag; }

// A button and a field keep what is in them halfway between top and bottom.
bool centresContent(const LayoutBox& box) {
    return box.kind() == BoxKind::Block && (hasTag(box, html::HtmlTag::Button) || hasTag(box, html::HtmlTag::Input));
}

bool isOutOfFlow(const ComputedStyle& style);

// Whether a box without a width is as wide as its content in a block, where others get
// all the room there is.
bool keepsItsWidth(const LayoutBox& box) {
    return box.kind() == BoxKind::Replaced || hasTag(box, html::HtmlTag::Button) || box.style()->width.isFitContent();
}

// Some lengths along the width of the same container. An `auto` counts for nothing.
struct SumOfLengths {
    float percent = 0.0f;
    float pixels = 0.0f;

    void add(const Length& length, const css::LengthContext& context) {
        if (length.isRelative()) {
            percent += length.value;
            pixels += length.offset;
        } else if (!length.isAuto()) {
            pixels += css::resolveLength(length, context);
        }
    }
    Length total() const {
        return percent == 0.0f  ? Length::px(pixels)
               : pixels == 0.0f ? Length::percent(percent)
                                : Length::mixed(percent, pixels);
    }
};

// In a block an auto margin gets what the width leaves, and nothing beside a box that
// takes all there is. Above and below a box it is 0, and so it is in a line. Yoga knows
// only the auto margins of a flex item: they share the room, and the item is as wide as
// its content.
void resolveAutoMargins(const LayoutBox& box, Length& width, std::array<Length, 4>& margin) {
    const ComputedStyle& style = *box.style();
    const auto clear = [&margin](css::Side side) {
        margin[side] = margin[side].isAuto() ? Length::zero() : margin[side];
    };
    clear(css::kTop);
    clear(css::kBottom);
    if (!margin[css::kLeft].isAuto() && !margin[css::kRight].isAuto()) {
        return;
    }
    const bool fromHeight = style.aspectRatio > 0.0f && !style.height.isAuto();
    const bool fills = width.isAuto() && !keepsItsWidth(box) && !fromHeight;
    if (box.parent()->isAnonymous() || (fills && style.maxWidth.isNone())) {
        clear(css::kLeft);
        clear(css::kRight);
        return;
    }
    if (!fills) {
        return;
    }
    // As wide as the block, until the maximum stops it and leaves something to share.
    const css::LengthContext context = box.lengthContext();
    SumOfLengths taken;
    for (const css::Side side : {css::kLeft, css::kRight}) {
        taken.add(margin[side], context);
        if (style.boxSizing == css::BoxSizing::ContentBox) {
            taken.add(style.padding[side], context);
            taken.pixels += style.borderWidth[side];
        }
    }
    width = SumOfLengths{100.0f - taken.percent, -taken.pixels}.total();
}

// The baseline of an atomic inline that was laid out on its own, from the top of
// its border box.
float atomicBaseline(const LayoutBox& box) {
    YGNodeConstRef node = box.yogaNode();
    const float height = YGNodeLayoutGetHeight(node);
    const bool scrolls = hasTag(box, html::HtmlTag::Textarea) ||
                         (box.kind() == BoxKind::Block && box.style() && box.style()->clipsOverflow() &&
                          !centresContent(box));
    if (!scrolls) {
        const float baseline = baselineOf(node, box.kind() == BoxKind::Block ? Line::Last : Line::First);
        if (baseline >= 0.0f) {
            return baseline;
        }
        if (hasTag(box, html::HtmlTag::Button)) { // the room where the text would be
            return height - YGNodeLayoutGetPadding(node, YGEdgeBottom) - YGNodeLayoutGetBorder(node, YGEdgeBottom);
        }
    }
    return height + YGNodeLayoutGetMargin(node, YGEdgeBottom);
}

// Anything wider stands for "as wide as it wants to be".
constexpr float kUnboundedWidth = 1.0e6f;

// Lays the atomic inlines of a paragraph out on their own, so it knows how much
// room to leave for each. `available` is the width of the line: a percentage
// resolves against it and an automatic width shrinks to fit it.
void measureAtomicInlines(LayoutBox& inlineBox, float available) {
    text::InlineContent* content = inlineBox.inlineContent();
    if (!content) {
        return;
    }
    forEachBoxInText(inlineBox, [&](LayoutBox& child) {
        if (child.style() && isOutOfFlow(*child.style())) {
            return;
        }
        YGNodeStyleSetWidthAuto(child.layoutRoot()); // it may have been out of the flow
        YGNodeStyleSetHeightAuto(child.layoutRoot());
        YGNodeCalculateLayout(child.layoutRoot(), available >= kUnboundedWidth ? YGUndefined : available, YGUndefined,
                              YGDirectionLTR);
        YGNodeRef node = child.yogaNode();
        const float top = YGNodeLayoutGetMargin(node, YGEdgeTop);
        const float width = YGNodeLayoutGetMargin(node, YGEdgeLeft) + YGNodeLayoutGetWidth(node) +
                            YGNodeLayoutGetMargin(node, YGEdgeRight);
        const float height = top + YGNodeLayoutGetHeight(node) + YGNodeLayoutGetMargin(node, YGEdgeBottom);
        // Text lines up with the text around it; anything else stands on it.
        content->setPlaceholder(child, width, height, top + atomicBaseline(child),
                                child.style() ? child.style()->verticalAlign : css::VerticalAlign::Baseline);
    });
}

// The smallest and the largest extent of the content box that the style allows.
// `offered` is what Yoga has cut a percentage down to; it knows the container.
struct Limits {
    float least = 0.0f;
    float most = std::numeric_limits<float>::infinity();

    float clamp(float value) const { return std::max(least, std::min(value, most)); }
};

Limits contentLimits(YGNodeConstRef node, YGValue least, YGValue most, float offered, YGMeasureMode mode,
                     YGEdge start, YGEdge end) {
    const float edges = YGNodeStyleGetBoxSizing(node) == YGBoxSizingBorderBox
                            ? YGNodeLayoutGetPadding(node, start) + YGNodeLayoutGetPadding(node, end) +
                                  YGNodeLayoutGetBorder(node, start) + YGNodeLayoutGetBorder(node, end)
                            : 0.0f;
    Limits limits;
    if (least.unit == YGUnitPoint) {
        limits.least = std::max(0.0f, least.value - edges);
    }
    if (most.unit == YGUnitPoint) {
        limits.most = std::max(0.0f, most.value - edges);
    } else if (most.unit == YGUnitPercent && mode != YGMeasureModeUndefined) {
        limits.most = offered;
    }
    return limits;
}

// An image has the size of its picture, however much room there is: only the style
// makes it larger or smaller. One given side decides the other, so it is never
// distorted unless the page sets both.
YGSize measureReplaced(const LayoutBox& box, YGNodeConstRef node, float width, YGMeasureMode widthMode, float height,
                       YGMeasureMode heightMode) {
    const Limits across = contentLimits(node, YGNodeStyleGetMinWidth(node), YGNodeStyleGetMaxWidth(node), width,
                                        widthMode, YGEdgeLeft, YGEdgeRight);
    const Limits down = contentLimits(node, YGNodeStyleGetMinHeight(node), YGNodeStyleGetMaxHeight(node), height,
                                      heightMode, YGEdgeTop, YGEdgeBottom);
    float resultWidth = box.intrinsicWidth();
    float resultHeight = box.intrinsicHeight();
    const bool hasRatio = resultWidth > 0.0f && resultHeight > 0.0f;
    const float ratio = hasRatio ? resultWidth / resultHeight : 0.0f;
    const bool givenWidth = widthMode == YGMeasureModeExactly;
    const bool givenHeight = heightMode == YGMeasureModeExactly;
    if (givenWidth) {
        resultWidth = across.clamp(width);
    }
    if (givenHeight) {
        resultHeight = down.clamp(height);
    }
    if (hasRatio && givenWidth != givenHeight) {
        (givenWidth ? resultHeight : resultWidth) = givenWidth ? resultWidth / ratio : resultHeight * ratio;
    } else if (hasRatio && !givenWidth) {
        // Both sides are free: they shrink, or else grow, together.
        float scale = std::min(across.most / resultWidth, down.most / resultHeight);
        if (scale >= 1.0f) {
            scale = std::max(1.0f, std::max(across.least / resultWidth, down.least / resultHeight));
        }
        resultWidth *= scale;
        resultHeight *= scale;
    }
    return YGSize{across.clamp(resultWidth), down.clamp(resultHeight)};
}

// Measure callback for inline formatting contexts and replaced boxes.
YGSize measureBox(YGNodeConstRef node, float width, YGMeasureMode widthMode, float height,
                  YGMeasureMode heightMode) {
    auto* box = static_cast<LayoutBox*>(YGNodeGetContext(node));
    if (!box) {
        return YGSize{0.0f, 0.0f};
    }
    if (box->kind() == BoxKind::Replaced) {
        return measureReplaced(*box, node, width, widthMode, height, heightMode);
    }

    text::InlineContent* content = box->inlineContent();
    if (!content || content->empty()) {
        return YGSize{0.0f, 0.0f};
    }
    engineOf(*box).noteMeasured(*box);
    float available = width;
    if (widthMode == YGMeasureModeUndefined || std::isnan(available)) {
        available = kUnboundedWidth;
    }
    measureAtomicInlines(*box, available);
    text::InlineContent::Size size = content->layout(available);
    if (widthMode == YGMeasureModeAtMost && box->style() && !box->style()->clipsOverflow()) {
        // A box that fits its content does not go below the longest word.
        const float least = content->minContentWidth();
        available = std::max(available, least);
        measureAtomicInlines(*box, available);
        size = content->layout(available);
    }
    return YGSize{widthMode == YGMeasureModeExactly ? width : size.width,
                  heightMode == YGMeasureModeExactly ? height : size.height};
}

// Measure callback for the leaf that stands for the items of a grid.
YGSize measureGridNode(YGNodeConstRef node, float width, YGMeasureMode widthMode, float height,
                       YGMeasureMode heightMode) {
    auto* box = static_cast<LayoutBox*>(YGNodeGetContext(node));
    if (!box || !box->style()) {
        return YGSize{0.0f, 0.0f};
    }
    return engineOf(*box).measureGrid(*box, width, widthMode, height, heightMode);
}

// Frees a copy made by YGNodeClone() and what was copied below it. The children
// Yoga had no reason to copy still belong to the original.
void freeCopy(YGNodeRef node) {
    for (size_t i = 0; i < YGNodeGetChildCount(node); ++i) {
        YGNodeRef child = YGNodeGetChild(node, i);
        if (YGNodeGetOwner(child) == node) {
            freeCopy(child);
        }
    }
    YGNodeFinalize(node);
}

// The first baseline of a box with boxes in it, at a size Yoga is trying out.
// Negative when it has none.
float nestedBaseline(YGNodeConstRef node, float width, float height) {
    // While Yoga measures it does not say where the children are: they still have
    // the places of the last layout, or none at all. So a copy is laid out at this
    // size, and the tree itself stays as Yoga left it.
    LayoutBox& box = boxOf(node);
    const uint32_t pass = engineOf(box).pass();
    for (const LayoutBox::MeasuredBaseline& known : box.measuredBaselines(pass)) {
        if (known.width == width && known.height == height) {
            return known.value;
        }
    }
    if (!YGNodeIsDirty(node) && YGNodeLayoutGetWidth(node) == width && YGNodeLayoutGetHeight(node) == height) {
        const float baseline = baselineOf(node, Line::First);
        box.measuredBaselines(pass).push_back(LayoutBox::MeasuredBaseline{width, height, baseline});
        return baseline;
    }
    YGNodeRef copy = YGNodeClone(node);
    for (const YGEdge edge : kEdges) {
        // Percentages have been resolved against a parent the copy does not have.
        YGNodeStyleSetPadding(copy, edge, YGNodeLayoutGetPadding(node, edge));
        YGNodeStyleSetMargin(copy, edge, 0.0f);
        YGNodeStyleSetPosition(copy, edge, YGUndefined);
    }
    YGNodeStyleSetBoxSizing(copy, YGBoxSizingBorderBox);
    YGNodeStyleSetMinWidth(copy, YGUndefined);
    YGNodeStyleSetMinHeight(copy, YGUndefined);
    YGNodeStyleSetMaxWidth(copy, YGUndefined);
    YGNodeStyleSetMaxHeight(copy, YGUndefined);
    YGNodeStyleSetAspectRatio(copy, YGUndefined);
    YGNodeStyleSetWidth(copy, width);
    YGNodeStyleSetHeight(copy, height);
    YGNodeCalculateLayout(copy, width, height, YGDirectionLTR);
    const float baseline = baselineOf(copy, Line::First);
    freeCopy(copy);
    box.measuredBaselines(pass).push_back(LayoutBox::MeasuredBaseline{width, height, baseline});
    return baseline;
}

// Baseline callback, for every item of a row that aligns something to a baseline.
float baselineBox(YGNodeConstRef node, float width, float height) {
    LayoutBox& box = boxOf(node);
    float baseline = -1.0f;
    if (const text::InlineContent* content = box.inlineContent()) {
        baseline = content->empty() ? -1.0f : baselineAt(box, width, Line::First);
    } else if (YGNodeGetChildCount(node) > 0) {
        baseline = nestedBaseline(node, width, height);
    }
    if (baseline < 0.0f) {
        baseline = height; // without text in it, it stands on the baseline
    }

    YGNodeRef row = YGNodeGetOwner(const_cast<YGNodeRef>(node));
    if (!row || isAlignedToBaseline(node, row)) {
        return baseline;
    }
    // Yoga makes room above and below the common baseline for every item, also
    // for one that is not aligned to it. Such an item is as good as any height
    // when it seems to share the baseline of the others.
    float reach = 0.0f;
    for (size_t i = 0; i < YGNodeGetChildCount(row); ++i) {
        YGNodeRef item = YGNodeGetChild(row, i);
        if (item != node && YGNodeStyleGetPositionType(item) != YGPositionTypeAbsolute &&
            isAlignedToBaseline(item, row)) {
            reach = std::max(reach, YGNodeLayoutGetMargin(item, YGEdgeTop) +
                                        facebook::yoga::calculateBaseline(facebook::yoga::resolveRef(item)));
        }
    }
    return std::clamp(reach - YGNodeLayoutGetMargin(node, YGEdgeTop), 0.0f, std::max(0.0f, height));
}

bool isReplaced(const dom::Element& element) {
    return element.knownTag() == html::HtmlTag::Img || element.knownTag() == html::HtmlTag::Canvas;
}

// A child of a grid container that has a place in the grid: text, or an
// element that is not positioned out of it.
bool isGridItem(const LayoutBox& box) {
    return box.parent() && box.parent()->kind() == BoxKind::Grid &&
           (box.isAnonymous() || (box.style() && !isOutOfFlow(*box.style())));
}

bool isOutOfFlow(const ComputedStyle& style) {
    return style.position == css::PositionType::Absolute || style.position == css::PositionType::Fixed;
}

// The box whose padding box an absolutely positioned one is placed in. Null when that is
// the view, as it is for a fixed one.
const LayoutBox* containingBlockOf(const LayoutBox& box) {
    if (box.style()->position == css::PositionType::Fixed) {
        return nullptr;
    }
    const LayoutBox* around = box.parent();
    while (around &&
           (around->kind() == BoxKind::InlineContext || !around->style() || !around->style()->isPositioned())) {
        around = around->parent();
    }
    return around;
}

// Whether a box is positioned in an inline element of the text it stands in, so that it
// has its place as soon as the text has. LayoutEngine::layoutFixed() sees to the others
// that are laid out on their own.
bool isPlacedWithText(const LayoutBox& box) {
    if (!box.parent() || box.parent()->kind() != BoxKind::InlineElement || !box.style() || !isOutOfFlow(*box.style())) {
        return false;
    }
    const LayoutBox* container = containingBlockOf(box);
    return container && container->kind() == BoxKind::InlineElement && container->textBox() == box.textBox();
}

// Whether what is in `before` is painted in the same place among the others as what is in
// `after`: in the same inline elements that are painted apart, up to the text itself.
bool isHeldAlike(const LayoutBox& before, const LayoutBox& after) {
    const LayoutBox* a = &before;
    const LayoutBox* b = &after;
    while (a->kind() == BoxKind::InlineElement && b->kind() == BoxKind::InlineElement && &a->owner() == &b->owner()) {
        a = a->parent();
        b = b->parent();
    }
    return a->kind() == BoxKind::InlineContext && b->kind() == BoxKind::InlineContext;
}

// The kind of box an element that is not replaced makes. A text control shows
// its value, whatever its display says.
BoxKind containerKind(const dom::Element& element, const ComputedStyle& style) {
    if (style.isGridContainer() && !element.isTextControl()) {
        return BoxKind::Grid;
    }
    return style.isFlexContainer() ? BoxKind::Flex : BoxKind::Block;
}

// The items of a grid, in the order of the tree.
std::vector<LayoutBox*> gridItemsOf(const LayoutBox& grid) {
    std::vector<LayoutBox*> items;
    for (const std::unique_ptr<LayoutBox>& child : grid.children()) {
        if (isGridItem(*child)) {
            items.push_back(child.get());
        }
    }
    return items;
}

// How an item sits in its area. Normal stretches it, except an image, which
// keeps its proportions unless the item itself asks for stretch.
struct ItemAlignment {
    YGAlign across = YGAlignStretch;
    YGJustify down = YGJustifyFlexStart;
    bool stretchesDown = true;
};

ItemAlignment alignmentOf(const LayoutBox& item, const ComputedStyle& grid) {
    const ComputedStyle* style = item.isAnonymous() ? nullptr : item.style();
    const bool replaced = item.kind() == BoxKind::Replaced;
    css::Align justify = style ? style->justifySelf : css::Align::Auto;
    if (justify == css::Align::Auto) {
        justify = grid.justifyItems;
    }
    css::Align align = style ? style->alignSelf : css::Align::Auto;
    if (align == css::Align::Auto) {
        align = replaced ? css::Align::FlexStart : grid.alignItems;
    }
    if (align == css::Align::Auto) {
        align = css::Align::Stretch; // normal
    }
    if (justify == css::Align::Auto) {
        justify = replaced ? css::Align::FlexStart : css::Align::Stretch;
    }
    if (justify == css::Align::Stretch && style && style->width.isFitContent()) {
        justify = css::Align::FlexStart;
    }
    ItemAlignment result;
    switch (justify) {
    case css::Align::FlexEnd:
        result.across = YGAlignFlexEnd;
        break;
    case css::Align::Center:
        result.across = YGAlignCenter;
        break;
    case css::Align::Stretch:
        result.across = YGAlignStretch;
        break;
    default:
        result.across = YGAlignFlexStart;
        break;
    }
    const bool mayStretch = !style || (style->height.isAuto() && !style->height.isFitContent() &&
                                       !style->margin[css::kTop].isAuto() && !style->margin[css::kBottom].isAuto());
    result.stretchesDown = align == css::Align::Stretch && mayStretch;
    result.down = align == css::Align::FlexEnd  ? YGJustifyFlexEnd
                  : align == css::Align::Center ? YGJustifyCenter
                                                : YGJustifyFlexStart;
    return result;
}

bool isRow(const ComputedStyle& style) {
    return style.flexDirection == css::FlexDirection::Row || style.flexDirection == css::FlexDirection::RowReverse;
}

// Whether Yoga looks for the height of a box with none in hand. Anywhere else it has
// that of a box further out in hand, and takes the percentages from it meanwhile.
bool isMeasuredFreely(const LayoutBox& box) {
    const LayoutBox& parent = *box.parent();
    if (box.style()->position == css::PositionType::Absolute || parent.isAnonymous()) {
        return true;
    }
    const bool column = parent.kind() == BoxKind::Block || (parent.kind() == BoxKind::Flex && !isRow(*parent.style()));
    return column && toYogaOverflow(parent.style()->overflowX) == YGOverflowScroll;
}

bool isBasisContent(const LayoutBox& box);

// Whether the style gives a height that counts: not where a flex-basis stands for the
// content, which takes its place.
bool hasHeightInStyle(const LayoutBox& box) {
    const Length& height = box.style()->height;
    return !height.isAuto() && !height.isRelative() &&
           !(isBasisContent(box) && !isRow(*box.parent()->style()));
}

// Whether two insets give an absolutely positioned box its size along one axis.
bool isBetweenInsets(const ComputedStyle& style, css::Side start, css::Side end) {
    const Length& size = start == css::kLeft ? style.width : style.height;
    return size.isAuto() && !size.isFitContent() && !style.inset[start].isAuto() && !style.inset[end].isAuto();
}

// Whether a box has a height that does not follow from what is in it, so that there
// is something to take a percentage of.
bool hasGivenHeight(const LayoutBox& box) {
    const LayoutBox* parent = box.parent();
    if (!parent) {
        return true; // the root is as high as the view
    }
    const ComputedStyle& style = *box.style();
    const Length& height = style.height;
    if (style.aspectRatio > 0.0f || hasHeightInStyle(box)) {
        return true;
    }
    if (isOutOfFlow(style)) {
        return !height.isAuto() || isBetweenInsets(style, css::kTop, css::kBottom);
    }
    if (isGridItem(box)) {
        return !height.isAuto() || alignmentOf(box, *parent->style()).stretchesDown;
    }
    if (parent->isAnonymous()) {
        return false; // in a line
    }
    const bool given = hasGivenHeight(*parent);
    if (height.isRelative() && given) {
        return true;
    }
    if (parent->kind() != BoxKind::Flex) {
        return false;
    }
    if (isRow(*parent->style())) {
        // Stretched, it is as high as the row, once the row has its height.
        const css::Align align = style.alignSelf == css::Align::Auto ? parent->style()->alignItems : style.alignSelf;
        return (align == css::Align::Stretch || align == css::Align::Auto) && box.kind() != BoxKind::Replaced &&
               !height.isFitContent() && !style.margin[css::kTop].isAuto() && !style.margin[css::kBottom].isAuto() &&
               (given || isMeasuredFreely(*parent));
    }
    // In a column it is as high as the column leaves it, when it grows or shrinks to that.
    const bool shrinks = style.flexShrink > 0.0f && (style.clipsOverflow() || !style.minHeight.isAuto());
    return given && (style.flexGrow > 0.0f || !style.flexBasis.isAuto() || shrinks);
}

// Whether percentages in the height of a box count. In a line Yoga decides.
bool percentHeightsCount(const LayoutBox& box) {
    const LayoutBox* parent = box.parent();
    return !parent || isOutOfFlow(*box.style()) || isGridItem(box) || parent->isAnonymous() || hasGivenHeight(*parent);
}

bool isFlexRow(const LayoutBox& box) { return box.kind() == BoxKind::Flex && isRow(*box.style()); }

// What decides about the width of a box. A share of it that goes to something inside
// must not come back to it: the box would keep the width it once had.
enum class WidthFrom : uint8_t {
    Around, // its style and the boxes around it
    Both,   // it begins with what its content needs, and gets a part of the room that is left
    Content,
};

WidthFrom widthFrom(const LayoutBox& box) {
    const LayoutBox* parent = box.parent();
    if (!parent) {
        return WidthFrom::Around;
    }
    const ComputedStyle& style = *box.style();
    const bool isAuto = style.width.isAuto();
    if (!isAuto && !style.width.isRelative()) {
        return WidthFrom::Around;
    }
    if (isOutOfFlow(style)) {
        return !isAuto || isBetweenInsets(style, css::kLeft, css::kRight) ? WidthFrom::Around : WidthFrom::Content;
    }
    if (parent->isAnonymous()) { // in a line
        return isAuto ? WidthFrom::Content : WidthFrom::Both;
    }
    if (isAuto && style.aspectRatio > 0.0f) {
        return WidthFrom::Both;
    }
    const WidthFrom around = widthFrom(*parent);
    if (around == WidthFrom::Content || !isAuto) {
        return around;
    }
    const ComputedStyle& outer = *parent->style();
    const bool hasAutoMargin = style.margin[css::kLeft].isAuto() || style.margin[css::kRight].isAuto();
    if (isGridItem(box)) {
        if (hasAutoMargin || alignmentOf(box, outer).across != YGAlignStretch) {
            return WidthFrom::Content;
        }
        const std::vector<css::GridTrackSize>& columns = outer.gridStyle().columns.tracks;
        const auto isIntrinsic = [](const css::GridTrackSize& size) { return size.max.isIntrinsic(); };
        return columns.empty() || std::any_of(columns.begin(), columns.end(), isIntrinsic) ? WidthFrom::Both : around;
    }
    if (isFlexRow(*parent)) {
        if (!style.flexBasis.isAuto()) {
            return around;
        }
        if (style.flexGrow <= 0.0f) {
            return WidthFrom::Content;
        }
        // The only one that grows gets what the others leave, whatever it begins with.
        const auto growsToo = [&box](const std::unique_ptr<LayoutBox>& child) {
            return child.get() != &box && !child->isAnonymous() && child->style() && child->style()->flexGrow > 0.0f &&
                   !isOutOfFlow(*child->style());
        };
        const bool only = std::none_of(parent->children().begin(), parent->children().end(), growsToo);
        return only && style.flexShrink > 0.0f ? around : WidthFrom::Both;
    }
    bool stretched = !keepsItsWidth(box);
    if (parent->kind() == BoxKind::Flex) {
        const css::Align align = style.alignSelf == css::Align::Auto ? outer.alignItems : style.alignSelf;
        stretched = (align == css::Align::Stretch || align == css::Align::Auto) && !hasAutoMargin &&
                    box.kind() != BoxKind::Replaced && !style.width.isFitContent();
    }
    return stretched ? around : WidthFrom::Content;
}

// The same of its height: whether only the style and the boxes around it decide. Less
// than hasGivenHeight(), which is about what CSS takes a percentage of.
bool isHeightFromAround(const LayoutBox& box) {
    const LayoutBox* parent = box.parent();
    if (!parent) {
        return true;
    }
    const ComputedStyle& style = *box.style();
    if (hasHeightInStyle(box)) {
        return true;
    }
    const bool isAuto = !style.height.isRelative();
    if (isOutOfFlow(style)) {
        return !isAuto || isBetweenInsets(style, css::kTop, css::kBottom);
    }
    if (parent->isAnonymous()) {
        return false;
    }
    if (isAuto && style.aspectRatio > 0.0f) {
        return widthFrom(box) == WidthFrom::Around;
    }
    const ComputedStyle& outer = *parent->style();
    const bool hasAutoMargin = style.margin[css::kTop].isAuto() || style.margin[css::kBottom].isAuto();
    if (isGridItem(box)) {
        // A row that gets a share of the room is never lower than what is in it.
        const std::vector<css::GridTrackSize>& rows = outer.gridStyle().rows.tracks;
        const auto isPoints = [](const css::GridBreadth& size) {
            return size.kind == css::GridSizeKind::Length && !size.length.isRelative();
        };
        return (!isAuto || (alignmentOf(box, outer).stretchesDown && !hasAutoMargin)) && !rows.empty() &&
               std::all_of(rows.begin(), rows.end(), [&isPoints](const css::GridTrackSize& size) {
                   return isPoints(size.min) && isPoints(size.max);
               });
    }
    if (!isHeightFromAround(*parent)) {
        return false;
    }
    if (!isAuto) {
        return true;
    }
    if (parent->kind() != BoxKind::Flex) {
        return false;
    }
    if (!isRow(outer)) {
        return !style.flexBasis.isAuto();
    }
    const css::Align align = style.alignSelf == css::Align::Auto ? outer.alignItems : style.alignSelf;
    return (align == css::Align::Stretch || align == css::Align::Auto) && !hasAutoMargin &&
           box.kind() != BoxKind::Replaced && !style.height.isFitContent() && outer.flexWrap == css::FlexWrap::NoWrap;
}

// How the limits in per cent go to Yoga, if the box has any.
std::optional<LayoutBox::Limits> limitsOf(const LayoutBox& box) {
    const ComputedStyle& style = *box.style();
    const bool ofWidth = style.minWidth.isRelative() || style.maxWidth.isRelative();
    const bool ofHeight = style.minHeight.isRelative() || style.maxHeight.isRelative();
    if (!ofWidth && !ofHeight) {
        return std::nullopt;
    }
    LayoutBox::Limits limits;
    const LayoutBox* parent = box.parent();
    if (!parent || parent->isAnonymous() || parent->kind() == BoxKind::Grid || isOutOfFlow(style)) {
        return limits; // not part of the tree of its parent, or not in its flow
    }
    const bool row = isFlexRow(*parent);
    if (ofWidth) {
        const WidthFrom from = widthFrom(*parent);
        if (from == WidthFrom::Content) {
            limits.width = LayoutBox::LimitsAs::MaximumOnly;
        } else if (row && from == WidthFrom::Around) {
            limits.width = LayoutBox::LimitsAs::Points;
        }
    }
    if (ofHeight && !row && isHeightFromAround(*parent)) {
        limits.height = LayoutBox::LimitsAs::Points;
    }
    return limits;
}

// Whether the flex-basis of an item is what its content needs, though the style says
// something else. A share of a container that is as large as its content is that, and
// Yoga would take it of the box around the container: `flex: 1` would make 0 of the item
// and of the container. In a row a basis of 0px is no better.
bool isBasisContent(const LayoutBox& box) {
    const LayoutBox* parent = box.parent();
    if (!parent || parent->kind() != BoxKind::Flex || box.isAnonymous() || !box.style()) {
        return false;
    }
    const ComputedStyle& style = *box.style();
    const Length& basis = style.flexBasis;
    if (basis.isAuto() || isOutOfFlow(style)) {
        return false;
    }
    if (isFlexRow(*parent)) {
        return (basis.isRelative() || basis.value <= 0.0f) && widthFrom(*parent) == WidthFrom::Content;
    }
    // A length in a column is a minimum then, unless the item may be lower than its content.
    if (!basis.isRelative() && (style.clipsOverflow() || !style.minHeight.isAuto())) {
        return false;
    }
    const LayoutBox* outer = parent->parent();
    const ComputedStyle& column = *parent->style();
    const bool beginsWithContent = outer && outer->kind() == BoxKind::Flex && !isFlexRow(*outer) && !isOutOfFlow(column) &&
                                   column.height.isAuto() && column.flexBasis.isAuto() && column.flexGrow <= 0.0f;
    return beginsWithContent || !hasGivenHeight(*parent);
}

// The content box along the main axis as Yoga calculated it, not rounded to device
// pixels: two halves of the rounded size may be more than there is. Undefined before the
// first layout.
float mainContentSize(const LayoutBox& box) {
    YGNodeConstRef node = box.yogaNode();
    const auto edge = [node](YGEdge side) { return YGNodeLayoutGetPadding(node, side) + YGNodeLayoutGetBorder(node, side); };
    const bool row = isFlexRow(box);
    const float outer = row ? YGNodeLayoutGetWidth(node) : YGNodeLayoutGetHeight(node);
    const float edges = row ? edge(YGEdgeLeft) + edge(YGEdgeRight) : edge(YGEdgeTop) + edge(YGEdgeBottom);
    return std::isnan(outer) ? outer : std::max(0.0f, outer - edges);
}

float outerWidth(YGNodeConstRef node) {
    return YGNodeLayoutGetMargin(node, YGEdgeLeft) + YGNodeLayoutGetWidth(node) +
           YGNodeLayoutGetMargin(node, YGEdgeRight);
}

float outerHeight(YGNodeConstRef node) {
    return YGNodeLayoutGetMargin(node, YGEdgeTop) + YGNodeLayoutGetHeight(node) +
           YGNodeLayoutGetMargin(node, YGEdgeBottom);
}

Rect unite(const Rect& a, const Rect& b) {
    if (a.isEmpty()) {
        return b;
    }
    if (b.isEmpty()) {
        return a;
    }
    const float left = std::min(a.x, b.x);
    const float top = std::min(a.y, b.y);
    return Rect{left, top, std::max(a.right(), b.right()) - left, std::max(a.bottom(), b.bottom()) - top};
}

} // namespace

LayoutEngine::LayoutEngine(dom::Document& document)
    : document_(document), texts_(std::make_shared<text::ShapedTexts>(document.fonts(), devicePixelRatio_)) {
    config_ = YGConfigNew();
    YGConfigSetUseWebDefaults(config_, true);
    // Without it Yoga works a flex-basis out once and keeps it until the style changes:
    // 50% of the width that a container had, or the size of the content from a layout
    // that only asked for that.
    YGConfigSetExperimentalFeatureEnabled(config_, YGExperimentalFeatureWebFlexBasis, true);
    YGConfigSetContext(config_, this);
    // Yoga rounds the positions of the whole tree after every run, including the
    // parts it did not touch, so a partial layout would drift away from a full
    // one. It is turned off here and snap() rounds absolute coordinates instead.
    YGConfigSetPointScaleFactor(config_, 0.0f);
}

LayoutEngine::~LayoutEngine() {
    for (LayoutBox* box : mixedBoxes_) {
        box->setMixedBasis(std::nullopt); // no need to be told one by one
    }
    mixedBoxes_.clear();
    root_.reset();
    if (config_) {
        YGConfigFree(config_);
        config_ = nullptr;
    }
}

// --- building ------------------------------------------------------------------

std::unique_ptr<LayoutBox> LayoutEngine::makeBox(BoxKind kind, dom::Element& element) {
    auto box = std::make_unique<LayoutBox>(kind, element, config_, units_);
    boxesChanged_ = true;
    if (kind == BoxKind::InlineContext || kind == BoxKind::Replaced) {
        YGNodeSetMeasureFunc(box->yogaNode(), &measureBox);
    }
    if (kind == BoxKind::Grid) {
        YGNodeSetMeasureFunc(box->gridNode(), &measureGridNode);
    }
    YGNodeSetBaselineFunc(box->yogaNode(), &baselineBox);
    return box;
}

std::unique_ptr<LayoutBox> LayoutEngine::buildBox(dom::Element& element) {
    const ComputedStyle* style = element.computedStyle();
    if (!style || style->display == css::Display::None) {
        return nullptr;
    }
    if (isReplaced(element)) {
        std::unique_ptr<LayoutBox> box = makeBox(BoxKind::Replaced, element);
        updateIntrinsicSize(*box);
        return box;
    }
    std::unique_ptr<LayoutBox> box = makeBox(containerKind(element, *style), element);
    buildChildren(element, *box);
    box->syncLayoutChildren();
    return box;
}

void LayoutEngine::updateIntrinsicSize(LayoutBox& box) {
    static const Atom widthAttribute("width");
    static const Atom heightAttribute("height");
    static const Atom srcAttribute("src");

    const dom::Element& element = box.owner();
    const ComputedStyle& style = *box.style();
    float width = 0.0f;
    float height = 0.0f;
    const auto isGiven = [](const Length& length) { return !length.isAuto() && !length.isRelative(); };
    const dom::Element* parent = element.parentElement();
    const bool mayShrink = parent && parent->computedStyle() && parent->computedStyle()->isFlexContainer();
    if (element.knownTag() == html::HtmlTag::Canvas) {
        // The size of its bitmap, which the attributes give.
        const dom::CanvasSize size = dom::canvasSize(element);
        width = static_cast<float>(size.width);
        height = static_cast<float>(size.height);
    } else if (isGiven(style.width) && isGiven(style.height) && !mayShrink) {
        // Nobody will ask for the size of the picture, so it is not decoded before
        // it is painted. An item of a flex container shrinks down to that size.
        const css::LengthContext context = box.lengthContext();
        width = css::resolveLength(style.width, context);
        height = css::resolveLength(style.height, context);
    } else {
        const std::string* source = element.getAttribute(srcAttribute);
        const SkISize size = source ? paint::findImageSize(document_, *source) : SkISize::MakeEmpty();
        if (!size.isEmpty()) {
            width = static_cast<float>(size.width());
            height = static_cast<float>(size.height());
        } else {
            // The proportions the page expects, until there is a picture.
            const auto number = [&element](const Atom& name) {
                const std::string* value = element.getAttribute(name);
                return value ? std::max(0.0f, static_cast<float>(std::atof(value->c_str()))) : 0.0f;
            };
            width = number(widthAttribute);
            height = number(heightAttribute);
        }
    }
    if (width != box.intrinsicWidth() || height != box.intrinsicHeight()) {
        box.setIntrinsicSize(width, height);
        YGNodeMarkDirty(box.yogaNode());
    }
}

void LayoutEngine::addChildBox(dom::Element& child, LayoutBox& parent) {
    if (std::unique_ptr<LayoutBox> kept = reuseBox(child, parent, formerChildren_)) {
        parent.addChild(std::move(kept));
        return;
    }
    std::unique_ptr<LayoutBox> box = buildBox(child);
    if (!box) {
        return;
    }
    if (child.computedStyle()->position == css::PositionType::Fixed) {
        // Painted where it is in the tree, but laid out against the viewport.
        box->detachLayout(config_);
    } else if (parent.kind() == BoxKind::Grid && !isOutOfFlow(*child.computedStyle())) {
        box->detachLayout(config_); // laid out in its area
    }
    parent.addChild(std::move(box));
}

void LayoutEngine::buildChildren(dom::Element& element, LayoutBox& box) {
    const ComputedStyle* style = element.computedStyle();
    if (!style) {
        return;
    }

    if (element.isTextControl()) {
        // A text control shows its own value, not DOM children. Its box is an
        // inline formatting context built from that value (or the placeholder).
        std::unique_ptr<LayoutBox> inlineBox = makeBox(BoxKind::InlineContext, element);
        rebuildText(*inlineBox);
        box.addChild(std::move(inlineBox));
        return;
    }

    // Every run of inline-level children becomes one anonymous box, between the
    // boxes of its block-level siblings. In a flex or grid container only bare
    // text is wrapped: an element is an item of its own whatever its display says.
    const bool inFlex = box.kind() == BoxKind::Flex || box.kind() == BoxKind::Grid;
    constexpr size_t kNone = static_cast<size_t>(-1);
    size_t runBegin = kNone;
    const auto closeRun = [&](size_t end) {
        if (runBegin != kNone) {
            buildInlineRun(element, runBegin, end, box);
            runBegin = kNone;
        }
    };
    // ::before and ::after count as the first and the last child.
    const size_t count = element.boxChildCount();
    for (size_t i = 0; i < count; ++i) {
        dom::Node* node = element.boxChildAt(i);
        if (node->isText()) {
            runBegin = runBegin == kNone ? i : runBegin;
            continue;
        }
        if (!node->isElement()) {
            continue;
        }
        auto& child = static_cast<dom::Element&>(*node);
        const ComputedStyle* childStyle = child.computedStyle();
        if (!childStyle || childStyle->display == css::Display::None) {
            continue;
        }
        if (isOutOfFlow(*childStyle)) {
            // The text on both sides of a positioned element is one paragraph,
            // so an open run picks it up; see buildInlineRun.
            if (runBegin == kNone) {
                addChildBox(child, box);
            }
            continue;
        }
        if (childStyle->display == css::Display::Contents) {
            closeRun(i);
            buildChildren(child, box); // the element itself generates no box
            continue;
        }
        if (!inFlex && childStyle->isInlineLevel()) {
            runBegin = runBegin == kNone ? i : runBegin;
            continue;
        }
        closeRun(i);
        addChildBox(child, box);
    }
    closeRun(count);
}

void LayoutEngine::buildInlineRun(dom::Element& container, size_t begin, size_t end, LayoutBox& parent) {
    std::unique_ptr<LayoutBox> inlineBox = makeBox(BoxKind::InlineContext, container);
    inlineBox->setInlineRange(begin, end);

    // The text itself, and in it the inline elements that are painted apart.
    std::vector<LayoutBox*> holders{inlineBox.get()};
    const auto addBox = [&](dom::Element& element) -> LayoutBox* {
        if (std::unique_ptr<LayoutBox> kept = reuseBox(element, parent, formerAtomics_)) {
            if (!isHeldAlike(*kept->parent(), *holders.back())) {
                element.markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
            }
            return &holders.back()->addAtomicInline(std::move(kept));
        }
        std::unique_ptr<LayoutBox> box = buildBox(element);
        if (!box) {
            return nullptr;
        }
        box->detachLayout(config_);
        return &holders.back()->addAtomicInline(std::move(box));
    };
    text::InlineContent::Delegate delegate;
    delegate.atomicInline = addBox;
    delegate.outOfFlow = [&](dom::Element& element) {
        if (holders.size() > 1) {
            addBox(element); // painted with the element it is in, see layoutOutOfFlow()
        } else {
            addChildBox(element, parent);
        }
    };
    delegate.beginApart = [&](dom::Element& element) {
        holders.push_back(&holders.back()->addAtomicInline(makeBox(BoxKind::InlineElement, element)));
        return holders.back();
    };
    delegate.endApart = [&] { holders.pop_back(); };
    inlineBox->ensureInlineContent(texts_)
        .build(container, begin, end, inlineBox->lengthContext(), delegate);

    // White space between blocks is not worth a box. A positioned one may be all there is in
    // an inline element.
    bool hasBoxes = false;
    forEachBoxInText(*inlineBox, [&hasBoxes](const LayoutBox&) { hasBoxes = true; });
    if (hasBoxes || !inlineBox->inlineContent()->empty()) {
        if (parent.kind() == BoxKind::Grid) {
            inlineBox->detachLayout(config_); // an item of the grid
        }
        parent.addChild(std::move(inlineBox));
    }
}

void LayoutEngine::noteRemoved(const LayoutBox& box) {
    if (box.hasPaintedBefore()) {
        const Rect& painted = box.lastPaintedBounds();
        removedBounds_.add(SkRect::MakeXYWH(painted.x, painted.y, painted.width, painted.height).roundOut());
    }
    for (const std::unique_ptr<LayoutBox>& child : box.children()) {
        noteRemoved(*child);
    }
    for (const std::unique_ptr<LayoutBox>& child : box.atomicInlines()) {
        noteRemoved(*child);
    }
}

std::unique_ptr<LayoutBox> LayoutEngine::reuseBox(dom::Element& element, const LayoutBox& parent, FormerBoxes& former) {
    LayoutBox* existing = element.layoutBox();
    if (former.boxes.empty() || !existing) {
        return nullptr;
    }
    // Between an atomic inline and the parent is the box of the text it was in.
    const bool atomic = &former == &formerAtomics_;
    const LayoutBox* container = existing->parent();
    while (atomic && container && container->isAnonymous()) {
        container = container->parent();
    }
    if (container != &parent) {
        return nullptr;
    }
    const ComputedStyle* style = element.computedStyle();
    if (!style || style->display == css::Display::None) {
        return nullptr;
    }
    const BoxKind kind = isReplaced(element) ? BoxKind::Replaced : containerKind(element, *style);
    const bool detached = atomic || style->position == css::PositionType::Fixed ||
                          (parent.kind() == BoxKind::Grid && !isOutOfFlow(*style));
    if (existing->kind() != kind || (existing->layoutRoot() != nullptr) != detached) {
        return nullptr;
    }
    // Children rarely change places, so the next one is nearly always the one
    // that is wanted.
    for (size_t tried = 0; tried < former.boxes.size(); ++tried) {
        const size_t index = (former.cursor + tried) % former.boxes.size();
        if (former.boxes[index].get() == existing) {
            if (index < former.cursor) {
                // It comes after a former successor now, so it is painted over
                // different things without having moved.
                element.markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
            }
            former.cursor = std::max(former.cursor, index + 1);
            return std::move(former.boxes[index]);
        }
    }
    return nullptr;
}

void LayoutEngine::takeBoxesInText(LayoutBox& holder) {
    for (std::unique_ptr<LayoutBox>& child : holder.takeAtomicInlines()) {
        if (child->kind() == BoxKind::InlineElement) {
            takeBoxesInText(*child);
            holder.addAtomicInline(std::move(child)); // made anew with the text it is in
        } else {
            formerAtomics_.boxes.push_back(std::move(child));
        }
    }
}

void LayoutEngine::rebuildChildren(LayoutBox& box) {
    if (box.kind() == BoxKind::Replaced) {
        return; // whatever an <img> has inside is not shown
    }
    formerChildren_.boxes = box.takeChildren();
    for (const std::unique_ptr<LayoutBox>& child : formerChildren_.boxes) {
        takeBoxesInText(*child); // none but in a box of text
    }
    buildChildren(box.owner(), box);
    box.syncLayoutChildren();
    // The atomics first: the boxes they were in are still there for them to name.
    for (FormerBoxes* former : {&formerAtomics_, &formerChildren_}) {
        for (const std::unique_ptr<LayoutBox>& leftover : former->boxes) {
            if (leftover) {
                noteRemoved(*leftover);
            }
        }
        *former = {};
    }
    // What has gone was painted with the boxes around it, and may have had no part in
    // where they are.
    for (LayoutBox* around = &box; around; around = around->parent()) {
        around->forgetPaintReach();
    }
    document_.noteHitAreas();
    boxesChanged_ = true;
    heightsMayDiffer_ = true;
}

// --- updating --------------------------------------------------------------------

LayoutBox* LayoutEngine::nearestBox(const dom::Element& element) const {
    for (const dom::Element* current = &element; current; current = current->parentElement()) {
        const ComputedStyle* style = current->computedStyle();
        if (!style || style->display == css::Display::None) {
            // Not displayed, so there is nothing to update. It may still have a
            // box from before it was hidden.
            return nullptr;
        }
        if (LayoutBox* box = current->layoutBox()) {
            return box;
        }
    }
    return nullptr;
}

void LayoutEngine::requestText(const dom::Element& element) {
    LayoutBox* box = nearestBox(element);
    if (!box) {
        return;
    }
    // The style of a container reaches all of its text; an inline element is in
    // one paragraph.
    const bool isContainer = box->element() == &element;
    bool found = false;
    for (const std::unique_ptr<LayoutBox>& child : box->children()) {
        if (child->isAnonymous() &&
            (isContainer || &child->owner() == &element || child->inlineContent()->contains(element))) {
            child->request(LayoutBox::kPendingText);
            found = true;
        }
    }
    // There was no text worth a box until now: an inline element may have gained
    // padding, or blank text started to count.
    const bool blankCounts = box->style()->whiteSpace == css::WhiteSpace::Pre ||
                             box->style()->whiteSpace == css::WhiteSpace::PreWrap;
    if (isContainer ? blankCounts && !element.isTextControl() : !found) {
        box->request(LayoutBox::kPendingChildren);
    }
}

void LayoutEngine::collectDirty(dom::Node& node) {
    const uint16_t dirty = node.dirtyBits();
    if ((dirty & dom::kDirtyLayoutMask) == 0) {
        return;
    }
    node.clearDirty(dom::kDirtyLayoutMask);
    if (node.isElement()) {
        auto& element = static_cast<dom::Element&>(node);
        if (dirty & dom::kDirtyLayoutTree) {
            if (LayoutBox* box = nearestBox(element)) {
                box->request(LayoutBox::kPendingChildren);
            }
        }
        if (dirty & dom::kDirtyLayout) {
            if (LayoutBox* box = element.layoutBox()) {
                box->request(LayoutBox::kPendingStyle);
            } else {
                requestText(element); // the padding of an inline element is in its text
            }
        }
        if (dirty & dom::kDirtyText) {
            requestText(element);
        }
    } else if ((dirty & dom::kDirtyText) && node.parentElement()) {
        requestText(*node.parentElement());
    }
    // New nodes arrive with their own flags, below a parent that only says its
    // boxes are out of date.
    if (dirty & (dom::kDirtyLayoutChildren | dom::kDirtyLayoutTree)) {
        if (node.isElement()) {
            const auto& element = static_cast<const dom::Element&>(node);
            const size_t count = element.boxChildCount(); // with ::before and ::after
            for (size_t i = 0; i < count; ++i) {
                collectDirty(*element.boxChildAt(i));
            }
            return;
        }
        for (dom::Node* child = node.firstChild(); child; child = child->nextSibling()) {
            collectDirty(*child);
        }
    }
}

void LayoutEngine::rebuildText(LayoutBox& box) {
    YGNodeMarkDirty(box.yogaNode());
    dom::Element& owner = box.owner();
    text::InlineContent& content = box.ensureInlineContent(texts_);
    if (owner.isTextControl()) {
        content.buildLiteral(owner, dom::utf16ToUtf8(owner.ensureTextControl().displayText()));
        return;
    }
    // The boxes inside the text are still the right ones, or the tree would
    // have been rebuilt, so they are only looked up here.
    std::vector<LayoutBox*> holders{&box};
    text::InlineContent::Delegate delegate;
    delegate.atomicInline = [&holders](dom::Element& element) -> LayoutBox* {
        LayoutBox* existing = element.layoutBox();
        return existing && existing->parent() == holders.back() ? existing : nullptr;
    };
    delegate.beginApart = [&holders](dom::Element& element) -> LayoutBox* {
        const std::vector<std::unique_ptr<LayoutBox>>& boxes = holders.back()->atomicInlines();
        const auto existing =
            std::find_if(boxes.begin(), boxes.end(), [&element](const std::unique_ptr<LayoutBox>& child) {
                return child->kind() == BoxKind::InlineElement && &child->owner() == &element;
            });
        return existing == boxes.end() ? nullptr : holders.emplace_back(existing->get());
    };
    delegate.endApart = [&holders] { holders.pop_back(); };
    content.build(owner, box.inlineBegin(), box.inlineEnd(), box.lengthContext(), delegate);
}

void LayoutEngine::refresh(LayoutBox& box, bool restyleAll) {
    update(box, restyleAll);
    if (!YGNodeIsDirty(box.yogaNode())) {
        return;
    }
    // What is inside has been through this already, so its sizes are up to date.
    box.setMinContentWidth(std::nullopt);
    box.gridItemSizes() = {};
    if (box.kind() == BoxKind::Flex && box.style()) {
        for (const std::unique_ptr<LayoutBox>& item : box.children()) {
            limitShrinking(*item);
        }
    }
}

namespace {

std::optional<float> fixedLength(const Length& length, const css::LengthContext& context) {
    if (length.isAuto() || length.isNone() || length.isRelative()) {
        return std::nullopt;
    }
    return css::resolveLength(length, context, 0.0f);
}

// Padding and border on both sides; a percentage is not known yet.
float horizontalEdges(const ComputedStyle& style, const css::LengthContext& context) {
    return fixedLength(style.padding[css::kLeft], context).value_or(0.0f) +
           fixedLength(style.padding[css::kRight], context).value_or(0.0f) + style.borderWidth[css::kLeft] +
           style.borderWidth[css::kRight];
}

// What `width`, `min-width` or `max-width` make the border box.
std::optional<float> borderBoxWidth(const Length& length, const ComputedStyle& style, const css::LengthContext& context) {
    std::optional<float> width = fixedLength(length, context);
    if (width) {
        const float edges = horizontalEdges(style, context);
        width = style.boxSizing == css::BoxSizing::BorderBox ? std::max(*width, edges) : *width + edges;
    }
    return width;
}

// Whether what is inside looks different when the box gets another size, even where it
// stays: under a mask, or cut along a line that goes with the box.
bool shapesItsInside(const ComputedStyle& style) {
    const auto isRound = [](const Length& radius) { return radius.value != 0.0f || radius.isMixed(); };
    return !style.mask.empty() || !style.clipPath.empty() ||
           (style.clipsOverflow() && std::any_of(style.borderRadius.begin(), style.borderRadius.end(), isRound));
}

// A child that has a place among its siblings.
bool isInFlow(const LayoutBox& box) {
    const ComputedStyle* style = box.style();
    return style && (box.isAnonymous() || (style->display != css::Display::None && !isOutOfFlow(*style)));
}

// A positioned box that stands where it would be in the flow, on one axis at least.
bool hasPlaceInFlow(const LayoutBox& box) {
    const ComputedStyle* style = box.isAnonymous() ? nullptr : box.style();
    return style && isOutOfFlow(*style) &&
           ((style->inset[css::kTop].isAuto() && style->inset[css::kBottom].isAuto()) ||
            (style->inset[css::kLeft].isAuto() && style->inset[css::kRight].isAuto()));
}

} // namespace

float LayoutEngine::minContentWidth(LayoutBox& box) {
    if (const std::optional<float> known = box.minContentWidth()) {
        return *known;
    }
    const ComputedStyle& style = *box.style();
    const css::LengthContext context = box.lengthContext();
    float width = 0.0f;
    if (box.isAnonymous()) {
        text::InlineContent* content = box.inlineContent();
        if (content && !content->empty() && !style.clipsOverflow()) {
            forEachBoxInText(box, [&](LayoutBox& atomic) {
                if (isInFlow(atomic)) {
                    width = std::max(width, outerMinWidth(atomic));
                }
            });
            noteMeasured(box);
            measureAtomicInlines(box, std::max(width, 1.0f));
            width = std::max(width, content->minContentWidth());
        }
    } else {
        if (box.kind() == BoxKind::Replaced) {
            width = box.intrinsicWidth();
            if (box.intrinsicHeight() > 0.0f) {
                float height = fixedLength(style.height, context).value_or(box.intrinsicHeight());
                height = std::min(height, fixedLength(style.maxHeight, context).value_or(height));
                height = std::max(height, fixedLength(style.minHeight, context).value_or(height));
                width *= height / box.intrinsicHeight();
            }
        } else if (box.kind() == BoxKind::Grid && !style.clipsOverflow()) {
            width = runGrid(box, std::nullopt, std::nullopt, true, repeatRoom(box, false), repeatRoom(box, true)).width;
        } else if (!style.clipsOverflow()) {
            const bool inOneLine =
                box.kind() == BoxKind::Flex && isRow(style) && style.flexWrap == css::FlexWrap::NoWrap;
            const float gap = fixedLength(style.columnGap, context).value_or(0.0f);
            bool first = true;
            for (const std::unique_ptr<LayoutBox>& child : box.children()) {
                if (!isInFlow(*child)) {
                    continue;
                }
                const float outer = outerMinWidth(*child);
                width = inOneLine ? width + outer + (first ? 0.0f : gap) : std::max(width, outer);
                first = false;
            }
        }
        width += horizontalEdges(style, context);
    }
    box.setMinContentWidth(width);
    return width;
}

float LayoutEngine::outerMinWidth(LayoutBox& box) {
    if (box.isAnonymous()) {
        return minContentWidth(box);
    }
    const ComputedStyle& style = *box.style();
    const css::LengthContext context = box.lengthContext();
    float width = 0.0f;
    if (const std::optional<float> own = borderBoxWidth(style.width, style, context)) {
        width = *own;
    } else if (box.kind() != BoxKind::Replaced || (!style.width.isRelative() && !style.maxWidth.isRelative())) {
        width = minContentWidth(box);
    }
    if (const std::optional<float> most = borderBoxWidth(style.maxWidth, style, context)) {
        width = std::min(width, *most);
    }
    if (const std::optional<float> least = borderBoxWidth(style.minWidth, style, context)) {
        width = std::max(width, *least);
    }
    return width + fixedLength(style.margin[css::kLeft], context).value_or(0.0f) +
           fixedLength(style.margin[css::kRight], context).value_or(0.0f);
}

void LayoutEngine::limitShrinking(LayoutBox& item) {
    if (!isInFlow(item)) {
        return;
    }
    const ComputedStyle& style = *item.style();
    YGNodeRef node = item.yogaNode();
    const bool isText = item.isAnonymous();
    float shrink = isText ? 1.0f : style.flexShrink;
    float least = YGUndefined;
    if (isRow(*item.parent()->style())) {
        if (isText) {
            least = minContentWidth(item);
        } else if (!style.clipsOverflow() && !style.width.isRelative() &&
                   style.flexShrink > 0.0f && (style.flexBasis.isAuto() || item.basisIsContent())) {
            // Not with a flex-basis: Yoga would start from the limit instead of
            // the basis, and "flex: 1" would no longer mean equal shares.
            const css::LengthContext context = item.lengthContext();
            least = minContentWidth(item);
            least = std::min(least, borderBoxWidth(style.width, style, context).value_or(least));
            least = std::min(least, borderBoxWidth(style.maxWidth, style, context).value_or(least));
            if (style.boxSizing == css::BoxSizing::ContentBox) {
                least = std::max(0.0f, least - horizontalEdges(style, context));
            }
            const YGValue most = YGNodeStyleGetMaxWidth(node);
            if (style.maxWidth.isRelative() && most.unit == YGUnitPoint) {
                least = std::min(least, most.value);
            }
        }
    } else if (isText || item.kind() == BoxKind::Replaced ||
               (!style.clipsOverflow() &&
                (item.basisIsContent() || (item.usedHeight(style.height).isAuto() && style.flexBasis.isAuto())))) {
        // The height follows from the width, which is not known yet. The size
        // the item starts from is the one its content has.
        if (isText || item.usedHeight(style.minHeight).isAuto()) {
            shrink = 0.0f;
        }
    }
    YGNodeStyleSetFlexShrink(node, shrink);
    if (isText || style.minWidth.isAuto()) {
        YGNodeStyleSetMinWidth(node, least);
    }
}

bool LayoutEngine::expectsAnotherRoom(const LayoutBox& box) const {
    if (!box.mixedBasis() || !box.mixedBasis()->ofRoom) {
        return false;
    }
    const std::optional<float>& before = box.mixedBasis()->expectedRoom;
    const std::optional<float> now =
        expectedContentSize(*box.parent(), box.limits()->width == LayoutBox::LimitsAs::Points);
    return before.has_value() != now.has_value() ||
           (now && std::abs(*now - *before) >= LayoutBox::MixedBasis::kNearAlong);
}

void LayoutEngine::update(LayoutBox& box, bool restyleAll) {
    const uint8_t pending = box.takePending();
    if (pending & LayoutBox::kPendingChildren) {
        rebuildChildren(box);
    } else if (!box.isAnonymous()) {
        bool emptied = false;
        for (const std::unique_ptr<LayoutBox>& child : box.children()) {
            if (child->isAnonymous() && child->takePending(LayoutBox::kPendingText)) {
                rebuildText(*child);
                emptied = emptied || child->inlineContent()->empty();
            }
        }
        if (emptied) {
            rebuildChildren(box); // text that is gone takes its box with it
        }
    }
    if (box.kind() == BoxKind::InlineContext) {
        bool changed = (pending & LayoutBox::kPendingStyle) != 0;
        // Only the edges of inline elements can be in units that changed; the
        // text itself asks for a rebuild when its style does.
        const bool unitsMatter = restyleAll && !changed && box.inlineContent()->hasInlineElements();
        if (unitsMatter) {
            rebuildText(box);
            changed = true;
        }
        if (changed) {
            // Text in a row may be squeezed and wrap, like any other flex item. In
            // a button that is too low for it, it starts at the top.
            const bool shrinks = box.parent()->kind() == BoxKind::Flex || centresContent(*box.parent());
            YGNodeStyleSetFlexShrink(box.yogaNode(), shrinks ? 1.0f : 0.0f);
        }
        forEachBoxInText(box, [&](LayoutBox& child) {
            // The style also says how the box is aligned in its line.
            changed = changed || child.isPending(LayoutBox::kPendingStyle);
            refresh(child, restyleAll);
            changed = changed || YGNodeIsDirty(child.layoutRoot());
        });
        if (changed) {
            YGNodeMarkDirty(box.yogaNode());
        }
        return;
    }
    // The height of a box around it may have been given, or no longer be.
    const bool percentsChanged =
        heightsMayDiffer_ && ((box.percentHeights() && *box.percentHeights() != percentHeightsCount(box)) ||
                              (box.limits() && (box.limits() != limitsOf(box) || expectsAnotherRoom(box))) ||
                              box.basisIsContent() != isBasisContent(box));
    if (restyleAll || (pending & LayoutBox::kPendingStyle) || percentsChanged) {
        heightsMayDiffer_ = true;
        const YGOverflow before = YGNodeStyleGetOverflow(box.yogaNode());
        applyStyle(box);
        if (before != YGNodeStyleGetOverflow(box.yogaNode())) {
            // Text that is cut off may get narrower than its longest word.
            for (const std::unique_ptr<LayoutBox>& child : box.children()) {
                if (child->isAnonymous()) {
                    YGNodeMarkDirty(child->yogaNode());
                }
            }
        }
        if (box.kind() == BoxKind::Replaced) {
            updateIntrinsicSize(box);
        }
    }
    for (const std::unique_ptr<LayoutBox>& child : box.children()) {
        refresh(*child, restyleAll);
    }
    if (box.kind() == BoxKind::Grid) {
        // The leaf of the grid has to be measured again when anything in an item
        // changed, or the style of the grid did.
        bool changed = restyleAll || (pending & LayoutBox::kPendingStyle) != 0;
        for (const std::unique_ptr<LayoutBox>& child : box.children()) {
            changed = changed || (isGridItem(*child) && YGNodeIsDirty(child->layoutRoot()));
        }
        if (changed) {
            YGNodeMarkDirty(box.gridNode());
        }
    }
}

std::optional<float> LayoutEngine::expectedContentSize(const LayoutBox& box, bool ofWidth) const {
    const LayoutBox* parent = box.parent();
    const ComputedStyle& style = *box.style();
    const css::LengthContext context = box.lengthContext();
    const Length& size = ofWidth ? style.width : style.height;
    const css::Side start = ofWidth ? css::kLeft : css::kTop;
    const css::Side end = ofWidth ? css::kRight : css::kBottom;
    std::optional<float> around; // what a percentage is a share of
    if (!parent) {
        around = ofWidth ? viewportWidth_ : viewportHeight_;
    } else if (!parent->isAnonymous() && parent->kind() != BoxKind::Grid && !isOutOfFlow(style)) {
        around = expectedContentSize(*parent, ofWidth);
    }
    // Empty for a percentage of something that is not known.
    const auto resolved = [&](const Length& length, const std::optional<float>& basis) -> std::optional<float> {
        if (length.isRelative() && !basis) {
            return std::nullopt;
        }
        return length.isAuto() || length.isNone() ? 0.0f : css::resolveAgainst(length, basis.value_or(0.0f), context);
    };
    const std::optional<float> acrossBasis = ofWidth ? around : std::nullopt; // a padding is a share of the width
    const std::optional<float> before = resolved(style.padding[start], acrossBasis);
    const std::optional<float> after = resolved(style.padding[end], acrossBasis);
    const std::optional<float> margins = [&]() -> std::optional<float> {
        const std::optional<float> first = resolved(style.margin[start], acrossBasis);
        const std::optional<float> second = resolved(style.margin[end], acrossBasis);
        return first && second ? std::optional<float>(*first + *second) : std::nullopt;
    }();
    if (!before || !after) {
        return std::nullopt;
    }
    const float edges = (*before + style.borderWidth[start]) + (*after + style.borderWidth[end]);
    std::optional<float> outer; // the border box
    const bool contentBox = style.boxSizing == css::BoxSizing::ContentBox;
    if (!size.isAuto()) {
        outer = resolved(size, around);
        if (outer && contentBox) {
            *outer += edges;
        }
    } else if (around && margins && (!parent || (ofWidth && !isFlexRow(*parent)))) {
        outer = *around - *margins;
    }
    if (!outer) {
        return std::nullopt;
    }
    const Length& most = ofWidth ? style.maxWidth : style.maxHeight;
    const Length& least = ofWidth ? style.minWidth : style.minHeight;
    for (const Length* limit : {&most, &least}) {
        if (limit->isAuto() || limit->isNone()) {
            continue;
        }
        std::optional<float> value = resolved(*limit, around);
        if (!value) {
            return std::nullopt;
        }
        *value += contentBox ? edges : 0.0f;
        outer = limit == &most ? std::min(*outer, *value) : std::max(*outer, *value);
    }
    return std::max(0.0f, *outer - edges);
}

void LayoutEngine::applyStyle(LayoutBox& box, bool again) {
    const ComputedStyle* style = box.style();
    YGNodeRef node = box.yogaNode();
    if (!style) {
        return;
    }

    const float fontSize = style->fontSize;
    // A percentage with px added is resolved here, against the frames of the last
    // layout; layout() runs again when they turn out to be others.
    const Rect basis = percentBasis(box);
    const Rect own = box.contentBox();
    const bool hasPercentHeight = style->height.isRelative() || style->minHeight.isRelative() || style->maxHeight.isRelative();
    box.setPercentHeights(hasPercentHeight ? std::optional<bool>(percentHeightsCount(box)) : std::nullopt);
    box.setLimits(limitsOf(box));
    const LayoutBox::Limits limits = box.limits().value_or(LayoutBox::Limits{});
    LayoutBox::MixedBasis used{.width = basis.width, .height = basis.height, .ownWidth = own.width, .ownHeight = own.height};
    if (limits.hasPoints()) {
        const bool ofWidth = limits.width == LayoutBox::LimitsAs::Points;
        used.ofRoom = true;
        used.expectedRoom = expectedContentSize(*box.parent(), ofWidth);
        used.room = mainContentSize(*box.parent());
        if (!again && used.expectedRoom) {
            used.room = *used.expectedRoom;
        } else if (std::isnan(used.room)) {
            used.room = ofWidth ? basis.width : basis.height;
        }
    }
    bool mixed = false;
    const auto apply = [&](const Length& value, float along, bool mayBeNegative, auto setPoint, auto setPercent,
                           auto setAuto) {
        mixed = mixed || value.isMixed();
        applyLength(value, along, mayBeNegative, fontSize, units_.rootFontSize, viewportWidth_, viewportHeight_,
                    setPoint, setPercent, setAuto);
    };
    const auto length = [&](const Length& value, float along, auto setPoint, auto setPercent, auto setAuto) {
        apply(value, along, false, setPoint, setPercent, setAuto);
    };
    // The percentage that makes the same of the size the container has. In points a
    // container that is as large as its content would be as large as the calc() makes
    // it, and that much less in every layout; a percentage is `auto` to such a one.
    const auto size = [&](const Length& value, float along, auto setPoint, auto setPercent, auto setAuto) {
        if (value.isMixed()) {
            mixed = true;
            const float points = std::max(0.0f, value.value / 100.0f * along + value.offset);
            setPercent(along > 0.0f ? points / along * 100.0f : 0.0f);
        } else {
            length(value, along, setPoint, setPercent, setAuto);
        }
    };
    const auto signedLength = [&](const Length& value, float along, auto setPoint, auto setPercent, auto setAuto) {
        apply(value, along, true, setPoint, setPercent, setAuto);
    };
    const auto limit = [&](const Length& value, LayoutBox::LimitsAs as, bool isMinimum, float along, auto setPoint,
                           auto setPercent) {
        if (value.isRelative() && as == LayoutBox::LimitsAs::Points) {
            // Two halves of a little less, so that they are never more than there is.
            const float room = isMinimum ? used.room - LayoutBox::MixedBasis::kNearAlong : used.room;
            setPoint(std::max(0.0f, value.value / 100.0f * room + value.offset));
        } else if (value.isRelative() && isMinimum && as == LayoutBox::LimitsAs::MaximumOnly) {
            setPoint(YGUndefined);
        } else {
            size(value, along, setPoint, setPercent, [&] { setPoint(YGUndefined); });
        }
    };

    YGNodeStyleSetDisplay(node, style->display == css::Display::None ? YGDisplayNone : YGDisplayFlex);
    YGNodeStyleSetFlexDirection(node, toYogaDirection(*style));
    YGNodeStyleSetPositionType(node, toYogaPosition(style->position));
    YGNodeStyleSetOverflow(node, toYogaOverflow(style->overflowX));
    YGNodeStyleSetBoxSizing(node, style->boxSizing == css::BoxSizing::BorderBox ? YGBoxSizingBorderBox
                                                                                : YGBoxSizingContentBox);

    if (style->isFlexContainer()) {
        YGNodeStyleSetFlexWrap(node, style->flexWrap == css::FlexWrap::Wrap          ? YGWrapWrap
                                     : style->flexWrap == css::FlexWrap::WrapReverse ? YGWrapWrapReverse
                                                                                     : YGWrapNoWrap);
        YGNodeStyleSetJustifyContent(node, toYogaJustify(style->justifyContent));
        YGNodeStyleSetAlignItems(node, toYogaAlign(style->alignItems, YGAlignStretch));
        YGNodeStyleSetAlignContent(node, toYogaAlign(style->alignContent, YGAlignStretch));
    } else {
        // Block container: children stretch across and never grow.
        YGNodeStyleSetAlignItems(node, YGAlignStretch);
        YGNodeStyleSetJustifyContent(node, centresContent(box) ? YGJustifyCenter : YGJustifyFlexStart);
        YGNodeStyleSetFlexWrap(node, YGWrapNoWrap);
    }

    // A block-level child of a block container does not grow or shrink, and an
    // image or a button does not stretch there either.
    const LayoutBox* parent = box.parent();
    const bool inFlexParent = parent && parent->kind() == BoxKind::Flex;
    // align-self says nothing in a block, which is a column to Yoga only, nor to a fixed box,
    // which hangs off a column of its own. runGrid() places the items of a grid.
    const bool alignsItself = inFlexParent && style->position != css::PositionType::Fixed;
    YGAlign alignSelf = alignsItself ? toYogaAlign(style->alignSelf, YGAlignAuto) : YGAlignAuto;
    if (!inFlexParent && keepsItsWidth(box)) {
        alignSelf = YGAlignFlexStart;
    } else if (inFlexParent && (isFlexRow(*parent) ? style->height : style->width).isFitContent()) {
        alignSelf = alignSelf == YGAlignAuto ? toYogaAlign(parent->style()->alignItems, YGAlignStretch) : alignSelf;
        alignSelf = alignSelf == YGAlignStretch ? YGAlignFlexStart : alignSelf;
    }
    YGNodeStyleSetAlignSelf(node, alignSelf);
    YGNodeStyleSetFlexGrow(node, inFlexParent ? style->flexGrow : 0.0f);
    YGNodeStyleSetFlexShrink(node, inFlexParent ? style->flexShrink : 0.0f);
    box.setBasisIsContent(isBasisContent(box));
    if (inFlexParent && !box.basisIsContent()) {
        const bool row = parent->style() && parent->style()->isFlexContainer() &&
                         (parent->style()->flexDirection == css::FlexDirection::Row ||
                          parent->style()->flexDirection == css::FlexDirection::RowReverse);
        size(
            style->flexBasis, row ? basis.width : basis.height, [&](float v) { YGNodeStyleSetFlexBasis(node, v); },
            [&](float v) { YGNodeStyleSetFlexBasisPercent(node, v); },
            [&] { YGNodeStyleSetFlexBasisAuto(node); });
    } else {
        YGNodeStyleSetFlexBasisAuto(node);
    }

    Length width = style->width;
    std::array<Length, 4> margin = style->margin;
    if (parent && !isOutOfFlow(*style) && (parent->kind() == BoxKind::Block || parent->isAnonymous())) {
        resolveAutoMargins(box, width, margin);
    } else if (isOutOfFlow(*style) && width.isFitContent() && !style->inset[css::kLeft].isAuto() &&
               !style->inset[css::kRight].isAuto()) {
        // Yoga gets the left inset only, see below, and would give the box all the width of its
        // container. Behind the box the margin moves nothing, it only takes room.
        const css::LengthContext context = box.lengthContext();
        SumOfLengths taken;
        taken.add(margin[css::kRight], context);
        taken.add(style->inset[css::kLeft], context);
        taken.add(style->inset[css::kRight], context);
        margin[css::kRight] = taken.total();
    }
    size(
        width, basis.width, [&](float v) { YGNodeStyleSetWidth(node, v); },
        [&](float v) { YGNodeStyleSetWidthPercent(node, v); }, [&] { YGNodeStyleSetWidthAuto(node); });
    // Yoga would begin with the height where the basis is the content.
    const bool isHighAsContent = box.basisIsContent() && !isFlexRow(*parent);
    size(
        isHighAsContent ? Length::automatic() : box.usedHeight(style->height), basis.height,
        [&](float v) { YGNodeStyleSetHeight(node, v); },
        [&](float v) { YGNodeStyleSetHeightPercent(node, v); }, [&] { YGNodeStyleSetHeightAuto(node); });
    limit(
        style->minWidth, limits.width, true, basis.width, [&](float v) { YGNodeStyleSetMinWidth(node, v); },
        [&](float v) { YGNodeStyleSetMinWidthPercent(node, v); });
    limit(
        isHighAsContent && style->minHeight.isAuto() && !style->flexBasis.isRelative() ? style->flexBasis
                                                                                       : box.usedHeight(style->minHeight),
        limits.height, true, basis.height,
        [&](float v) { YGNodeStyleSetMinHeight(node, v); }, [&](float v) { YGNodeStyleSetMinHeightPercent(node, v); });
    limit(
        style->maxWidth, limits.width, false, basis.width, [&](float v) { YGNodeStyleSetMaxWidth(node, v); },
        [&](float v) { YGNodeStyleSetMaxWidthPercent(node, v); });
    limit(
        box.usedHeight(style->maxHeight), limits.height, false, basis.height,
        [&](float v) { YGNodeStyleSetMaxHeight(node, v); }, [&](float v) { YGNodeStyleSetMaxHeightPercent(node, v); });

    for (int side = 0; side < 4; ++side) {
        const YGEdge edge = kEdges[side];
        const auto index = static_cast<size_t>(side);
        signedLength(
            margin[index], basis.width, [&](float v) { YGNodeStyleSetMargin(node, edge, v); },
            [&](float v) { YGNodeStyleSetMarginPercent(node, edge, v); },
            [&] { YGNodeStyleSetMarginAuto(node, edge); });
        length(
            style->padding[index], basis.width, [&](float v) { YGNodeStyleSetPadding(node, edge, v); },
            [&](float v) { YGNodeStyleSetPaddingPercent(node, edge, v); },
            [&] { YGNodeStyleSetPadding(node, edge, 0.0f); });
        YGNodeStyleSetBorder(node, edge, style->borderWidth[index]);
        if (style->isPositioned()) {
            // Both insets together would stretch the box, which an image and `fit-content`
            // resist: it stays at the first one.
            const bool isEnd = edge == YGEdgeRight || edge == YGEdgeBottom;
            const Length& along = edge == YGEdgeRight ? style->width : style->height;
            const bool overridden = isEnd && isOutOfFlow(*style) &&
                                    (along.isFitContent() || (along.isAuto() && box.kind() == BoxKind::Replaced)) &&
                                    !style->inset[edge == YGEdgeRight ? css::kLeft : css::kTop].isAuto();
            signedLength(
                overridden ? Length::automatic() : style->inset[index],
                edge == YGEdgeLeft || edge == YGEdgeRight ? basis.width : basis.height, [&](float v) { YGNodeStyleSetPosition(node, edge, v); },
                [&](float v) { YGNodeStyleSetPositionPercent(node, edge, v); },
                // Not "auto", which Yoga takes for an inset when the container is further out.
                [&] { YGNodeStyleSetPosition(node, edge, YGUndefined); });
        }
    }

    YGNodeStyleSetAspectRatio(node, style->aspectRatio > 0.0f ? style->aspectRatio : YGUndefined);

    used.ofParent = std::exchange(mixed, false);
    length(
        style->rowGap, own.height, [&](float v) { YGNodeStyleSetGap(node, YGGutterRow, v); },
        [&](float v) { YGNodeStyleSetGapPercent(node, YGGutterRow, v); },
        [&] { YGNodeStyleSetGap(node, YGGutterRow, 0.0f); });
    length(
        style->columnGap, own.width, [&](float v) { YGNodeStyleSetGap(node, YGGutterColumn, v); },
        [&](float v) { YGNodeStyleSetGapPercent(node, YGGutterColumn, v); },
        [&] { YGNodeStyleSetGap(node, YGGutterColumn, 0.0f); });

    used.ofOwn = mixed;
    if (used.ofParent || used.ofOwn || used.ofRoom) {
        box.setMixedBasis(used);
        mixedBoxes_.insert(&box);
    } else if (box.mixedBasis()) {
        box.setMixedBasis(std::nullopt);
        mixedBoxes_.erase(&box);
    }
}

Rect LayoutEngine::percentBasis(const LayoutBox& box) const {
    const Rect viewport{0.0f, 0.0f, viewportWidth_, viewportHeight_};
    const auto known = [&viewport](const Rect& rect) {
        return rect.width > 0.0f || rect.height > 0.0f ? rect : viewport;
    };
    const ComputedStyle* style = box.style();
    if (!style || style->position == css::PositionType::Fixed) {
        return viewport;
    }
    if (isGridItem(box) && box.gridArea()) {
        return known(Rect{0.0f, 0.0f, box.gridArea()->width, box.gridArea()->height});
    }
    if (style->position == css::PositionType::Absolute) {
        const LayoutBox* container = containingBlockOf(box);
        return container ? known(container->paddingBox()) : viewport;
    }
    const LayoutBox* reference = box.parent();
    if (reference && reference->kind() == BoxKind::InlineElement) {
        reference = reference->textBox();
    }
    return reference ? known(reference->contentBox()) : viewport;
}

bool LayoutEngine::hasOtherBasis(const LayoutBox& box, const LayoutBox::MixedBasis& used) const {
    const auto differ = [](float a, float b) { return std::abs(a - b) >= LayoutBox::MixedBasis::kNear; };
    if (used.ofParent) {
        const Rect basis = percentBasis(box);
        if (differ(used.width, basis.width) || differ(used.height, basis.height)) {
            return true;
        }
    }
    if (used.ofOwn) {
        const Rect own = box.contentBox();
        if (differ(used.ownWidth, own.width) || differ(used.ownHeight, own.height)) {
            return true;
        }
    }
    return used.ofRoom && std::abs(used.room - mainContentSize(*box.parent())) >= LayoutBox::MixedBasis::kNearAlong;
}

bool LayoutEngine::reapplyMixed() {
    // A copy: applying a style may take a box out of the set.
    const std::vector<LayoutBox*> boxes(mixedBoxes_.begin(), mixedBoxes_.end());
    bool changed = false;
    for (LayoutBox* box : boxes) {
        const std::optional<LayoutBox::MixedBasis>& used = box->mixedBasis();
        if (!used) {
            continue;
        }
        if (hasOtherBasis(*box, *used)) {
            applyStyle(*box, true);
            if (box->parent() && box->parent()->kind() == BoxKind::Flex) {
                limitShrinking(*box); // the style alone lets it get lower and narrower than its content
            }
            changed = true;
            // Nor are the heights right that a grid has seen its items at.
            for (LayoutBox* current = box; current; current = current->parent()) {
                current->gridItemSizes().heights.clear();
            }
            // A box laid out on its own, or inside one, is not part of the tree Yoga
            // lays out: what holds it has to be measured again.
            for (LayoutBox* current = box; current->parent(); current = current->parent()) {
                LayoutBox& holder = *current->parent();
                if (!current->layoutRoot()) {
                    continue;
                }
                if (isGridItem(*current)) {
                    YGNodeMarkDirty(holder.gridNode());
                } else if (LayoutBox* text = holder.isAnonymous() ? holder.textBox() : nullptr) {
                    YGNodeMarkDirty(text->yogaNode());
                }
            }
        }
    }
    return changed;
}

// --- grid ------------------------------------------------------------------------

GridOutput LayoutEngine::runGrid(LayoutBox& box, std::optional<float> width, std::optional<float> height,
                                 bool minContent, const GridRepeatRoom& columnRoom, const GridRepeatRoom& rowRoom) {
    // What the grid asks about an item, found by laying the item out in its root.
    class Sizer final : public GridItemSizer {
    public:
        Sizer(LayoutEngine& engine, std::vector<LayoutBox*> items, LayoutBox& box)
            : engine_(engine), items_(std::move(items)), box_(box), grid_(*box.style()) {}

        float minContentWidth(size_t item) override { return engine_.outerMinWidth(*items_[item]); }
        float maxContentWidth(size_t item) override {
            LayoutBox& box = *items_[item];
            LayoutBox::GridItemSizes& known = box.gridItemSizes();
            if (!known.maxContentWidth) {
                YGNodeStyleSetAlignSelf(box.yogaNode(), YGAlignFlexStart);
                YGNodeStyleSetFlexGrow(box.yogaNode(), 0.0f);
                YGNodeStyleSetFlexShrink(box.yogaNode(), 0.0f);
                YGNodeStyleSetWidthAuto(box.layoutRoot());
                YGNodeStyleSetHeightAuto(box.layoutRoot());
                YGNodeCalculateLayout(box.layoutRoot(), YGUndefined, YGUndefined, YGDirectionLTR);
                box_.setGridItemsAreTried(true);
                known.maxContentWidth = outerWidth(box.yogaNode());
            }
            return *known.maxContentWidth;
        }
        float heightAt(size_t item, float width) override {
            LayoutBox& box = *items_[item];
            const YGAlign across = alignmentOf(box, grid_).across;
            std::vector<LayoutBox::GridItemSizes::Height>& known = box.gridItemSizes().heights;
            for (const LayoutBox::GridItemSizes::Height& height : known) {
                if (height.width == width && height.across == static_cast<int>(across)) {
                    return height.height;
                }
            }
            YGNodeStyleSetAlignSelf(box.yogaNode(), across);
            YGNodeStyleSetFlexGrow(box.yogaNode(), 0.0f);
            YGNodeStyleSetFlexShrink(box.yogaNode(), 0.0f);
            YGNodeStyleSetWidth(box.layoutRoot(), width);
            YGNodeStyleSetHeightAuto(box.layoutRoot());
            YGNodeCalculateLayout(box.layoutRoot(), width, YGUndefined, YGDirectionLTR);
            box_.setGridItemsAreTried(true);
            const float height = outerHeight(box.yogaNode());
            if (known.size() >= 8) {
                known.erase(known.begin()); // the widths of a resize that is over
            }
            known.push_back({width, static_cast<int>(across), height});
            return height;
        }

    private:
        LayoutEngine& engine_;
        std::vector<LayoutBox*> items_;
        LayoutBox& box_; // of the grid
        const ComputedStyle& grid_;
    };

    GridInput input;
    input.style = box.style();
    input.context = box.lengthContext();
    input.width = width;
    input.height = height;
    input.minContent = minContent;
    input.columnRoom = columnRoom;
    input.rowRoom = rowRoom;
    std::vector<LayoutBox*> items = gridItemsOf(box);
    for (const LayoutBox* item : items) {
        // Text has the style of the grid, whose own grid-area means nothing here.
        input.items.push_back(item->isAnonymous() ? nullptr : item->style()->gridPlacement.get());
    }
    Sizer sizer(*this, std::move(items), box);
    return layoutGrid(input, sizer);
}

GridRepeatRoom LayoutEngine::repeatRoom(const LayoutBox& box, bool rows) const {
    GridRepeatRoom room;
    const ComputedStyle* style = box.style();
    if (!style) {
        return room;
    }
    const css::LengthContext context = box.lengthContext();
    const Rect basis = percentBasis(box);
    const float along = rows ? basis.height : basis.width;
    const css::Side start = rows ? css::kTop : css::kLeft;
    const css::Side end = rows ? css::kBottom : css::kRight;
    // Padding is a share of the width on both axes.
    const float edges = css::resolveAgainst(style->padding[start], basis.width, context) +
                        css::resolveAgainst(style->padding[end], basis.width, context) + style->borderWidth[start] +
                        style->borderWidth[end];
    const auto content = [&](const Length& length) -> std::optional<float> {
        if (length.isAuto() || length.isNone()) {
            return std::nullopt;
        }
        const float size = css::resolveAgainst(length, along, context);
        return std::max(0.0f, style->boxSizing == css::BoxSizing::BorderBox ? size - edges : size);
    };
    const std::optional<float> size = content(rows ? box.usedHeight(style->height) : style->width);
    const std::optional<float> most = content(rows ? box.usedHeight(style->maxHeight) : style->maxWidth);
    const std::optional<float> least = content(rows ? box.usedHeight(style->minHeight) : style->minWidth);
    if (size || most) {
        const float fit = size ? (most ? std::min(*size, *most) : *size) : *most;
        room.fitInto = least ? std::max(fit, *least) : fit;
    } else if (least && *least > 0.0f) {
        room.reach = least;
    }
    return room;
}

YGSize LayoutEngine::measureGrid(LayoutBox& box, float width, YGMeasureMode widthMode, float height,
                                 YGMeasureMode heightMode) {
    const bool widthGiven = widthMode == YGMeasureModeExactly;
    const std::optional<float> givenHeight =
        heightMode == YGMeasureModeExactly ? std::optional<float>(height) : std::nullopt;
    const GridRepeatRoom columnRoom = widthGiven ? GridRepeatRoom{width, std::nullopt} : repeatRoom(box, false);
    const GridRepeatRoom rowRoom = givenHeight ? GridRepeatRoom{givenHeight, std::nullopt} : repeatRoom(box, true);
    GridOutput output =
        runGrid(box, widthGiven ? std::optional<float>(width) : std::nullopt, givenHeight, false, columnRoom, rowRoom);
    if (!widthGiven && widthMode == YGMeasureModeAtMost && output.width > width) {
        // Too wide for the room it has: the tracks fit into it as far as they can.
        output = runGrid(box, std::max(0.0f, width), givenHeight, false, columnRoom, rowRoom);
    }
    const YGSize size{widthGiven ? width : output.width, givenHeight ? height : output.height};
    // At these sizes the grid is as big as its tracks, and not given a size.
    LayoutBox::GridMeasured& measured = box.gridMeasured();
    if (!widthGiven) {
        measured.width = size.width;
    }
    if (!givenHeight) {
        measured.height = size.height;
    }
    return size;
}

void LayoutEngine::layoutGridItems(LayoutBox& box) {
    YGNodeRef grid = box.gridNode();
    const std::vector<LayoutBox*> items = gridItemsOf(box);
    if (!YGNodeGetHasNewLayout(grid) && !box.gridItemsAreTried() && box.gridLayout() &&
        box.gridLayout()->areas.size() == items.size()) {
        return; // the items are where the last layout put them
    }
    YGNodeSetHasNewLayout(grid, false);
    const float width = YGNodeLayoutGetWidth(grid);
    const float height = YGNodeLayoutGetHeight(grid);
    // A size that is what the tracks made is no room to count repetitions in.
    const LayoutBox::GridMeasured& measured = box.gridMeasured();
    const auto room = [&](std::optional<float> tracks, float size, bool rows) {
        return tracks && std::abs(*tracks - size) < 0.5f ? repeatRoom(box, rows) : GridRepeatRoom{size, std::nullopt};
    };
    GridOutput output =
        runGrid(box, width, height, false, room(measured.width, width, false), room(measured.height, height, true));
    const ComputedStyle& style = *box.style();
    for (size_t i = 0; i < items.size() && i < output.areas.size(); ++i) {
        LayoutBox& item = *items[i];
        const Rect& area = output.areas[i];
        const ItemAlignment alignment = alignmentOf(item, style);
        YGNodeRef root = item.layoutRoot();
        YGNodeStyleSetAlignSelf(item.yogaNode(), alignment.across);
        // Stretched, it is as high as its area, even when its content is higher.
        YGNodeStyleSetFlexGrow(item.yogaNode(), alignment.stretchesDown ? 1.0f : 0.0f);
        YGNodeStyleSetFlexShrink(item.yogaNode(), alignment.stretchesDown ? 1.0f : 0.0f);
        YGNodeStyleSetJustifyContent(root, alignment.down);
        YGNodeStyleSetWidth(root, area.width);
        YGNodeStyleSetHeight(root, area.height);
        YGNodeCalculateLayout(root, area.width, area.height, YGDirectionLTR);
        item.setGridArea(area);
    }
    box.setGridItemsAreTried(false);
    box.setGridLayout(std::move(output));
}

// --- reading the result back -------------------------------------------------------

Rect LayoutEngine::snap(float x, float y, float width, float height, bool isText) const {
    // Both edges are rounded, not the size, so neighbours that touch keep
    // touching. Text stays where it is: its letters and lines add up from there,
    // and Skia puts each baseline on a whole pixel.
    if (isText) {
        return Rect{x, y, width, height};
    }
    const float scale = devicePixelRatio_;
    constexpr float kSlack = 1.0e-3f;
    const auto nearest = [scale](float value) { return std::floor(value * scale + 0.5f + kSlack) / scale; };
    const float left = nearest(x);
    const float top = nearest(y);
    return Rect{left, top, nearest(x + width) - left, nearest(y + height) - top};
}

LayoutEngine::Offset LayoutEngine::automaticMargins(const LayoutBox& box) const {
    if (box.isAnonymous() || !box.style() || !isOutOfFlow(*box.style())) {
        return {};
    }
    const ComputedStyle& style = *box.style();
    const auto isAuto = [&style](css::Side side) { return style.margin[side].isAuto(); };
    if (!isAuto(css::kLeft) && !isAuto(css::kTop)) {
        return {};
    }
    float width = viewportWidth_;
    float height = viewportHeight_;
    if (style.position == css::PositionType::Absolute) {
        const LayoutBox* container = containingBlockOf(box);
        YGNodeRef node = (container ? *container : *root_).yogaNode();
        if (container && container->kind() == BoxKind::InlineElement) {
            width = container->paddingBox().width;
            height = container->paddingBox().height;
        } else {
            width = YGNodeLayoutGetWidth(node) - YGNodeLayoutGetBorder(node, YGEdgeLeft) -
                    YGNodeLayoutGetBorder(node, YGEdgeRight);
            height = YGNodeLayoutGetHeight(node) - YGNodeLayoutGetBorder(node, YGEdgeTop) -
                     YGNodeLayoutGetBorder(node, YGEdgeBottom);
        }
    }

    const css::LengthContext context = box.lengthContext();
    const auto along = [&](css::Side start, css::Side end, float extent, float size) {
        if (!isAuto(start) || style.inset[start].isAuto() || style.inset[end].isAuto()) {
            return 0.0f;
        }
        const auto resolve = [&](const Length& length) { return css::resolveAgainst(length, extent, context); };
        const float room = extent - resolve(style.inset[start]) - resolve(style.inset[end]) - size;
        if (!isAuto(end)) {
            return std::max(0.0f, room - resolve(style.margin[end]));
        }
        // What is too wide starts at the left edge; what is too high is centred.
        return start == css::kLeft ? std::max(0.0f, room / 2.0f) : room / 2.0f;
    };
    return {along(css::kLeft, css::kRight, width, YGNodeLayoutGetWidth(box.yogaNode())),
            along(css::kTop, css::kBottom, height, YGNodeLayoutGetHeight(box.yogaNode()))};
}

LayoutEngine::Offset LayoutEngine::relativeShift(const LayoutBox& box, const LayoutBox& container) const {
    const ComputedStyle& style = *box.style();
    if (style.position != css::PositionType::Relative) {
        return {};
    }
    const auto along = [&](css::Side start, css::Side end, float extent) {
        const bool fromStart = !style.inset[start].isAuto();
        const Length& inset = style.inset[fromStart ? start : end];
        const float moved = inset.isAuto() ? 0.0f : css::resolveAgainst(inset, extent, box.lengthContext());
        return fromStart ? moved : -moved;
    };
    const Rect around = container.contentBox();
    Offset shift{along(css::kLeft, css::kRight, around.width), along(css::kTop, css::kBottom, around.height)};
    const Length& down = style.inset[style.inset[css::kTop].isAuto() ? css::kBottom : css::kTop];
    if (box.isAnonymous() && down.isRelative() && !hasGivenHeight(container)) {
        shift.y = 0.0f; // Yoga sees to that for the others
    }
    return shift;
}

LayoutEngine::Offset LayoutEngine::placeInFlow(const LayoutBox& child, const LayoutBox* before, LayoutBox* next) {
    const LayoutBox& block = *child.parent();
    YGNodeRef node = block.yogaNode();
    Offset place{YGNodeLayoutGetBorder(node, YGEdgeLeft) + YGNodeLayoutGetPadding(node, YGEdgeLeft),
                 YGNodeLayoutGetBorder(node, YGEdgeTop) + YGNodeLayoutGetPadding(node, YGEdgeTop)};
    if (before) {
        YGNodeRef above = before->yogaNode();
        place.y = YGNodeLayoutGetTop(above) + YGNodeLayoutGetHeight(above) + YGNodeLayoutGetMargin(above, YGEdgeBottom);
        if (!before->isAnonymous()) {
            // What `position: relative` moves it by does not move what follows.
            place.y -= relativeShift(*before, block).y;
        }
    } else if (next && centresContent(block)) {
        place.y = YGNodeLayoutGetTop(next->yogaNode()) - YGNodeLayoutGetMargin(next->yogaNode(), YGEdgeTop);
    }
    if (text::InlineContent* content = next ? next->inlineContent() : nullptr) {
        const std::optional<text::InlineContent::Place> found = content->placeOf(child.owner());
        const text::InlineContent::Place inText = found ? *found : content->placeAtStart();
        const float top = YGNodeLayoutGetTop(next->yogaNode());
        if (child.style()->wouldBeInline) {
            place = {YGNodeLayoutGetLeft(next->yogaNode()) + inText.x, top + inText.top};
        } else if (found) {
            place.y = top + inText.below;
        }
    }
    return place;
}

void LayoutEngine::transferFrames(LayoutBox& box, float parentX, float parentY) {
    YGNodeRef node = box.yogaNode();
    const Offset margins = automaticMargins(box);
    const float x = parentX + YGNodeLayoutGetLeft(node) + margins.x;
    const float y = parentY + YGNodeLayoutGetTop(node) + margins.y;
    if (!YGNodeGetHasNewLayout(node) && x == box.layoutX() && y == box.layoutY()) {
        return; // neither this box nor anything in it moved
    }
    YGNodeSetHasNewLayout(node, false);
    box.setLayoutPosition(x, y);

    const bool isText = box.kind() == BoxKind::InlineContext;
    const Rect borderBefore = box.borderBox();
    const Rect paddingBefore = box.paddingBox();
    const Rect overflowBefore = box.overflowRect();
    box.setBorderBox(snap(x, y, YGNodeLayoutGetWidth(node), YGNodeLayoutGetHeight(node), isText));
    box.setEdges({YGNodeLayoutGetBorder(node, YGEdgeTop), YGNodeLayoutGetBorder(node, YGEdgeRight),
                  YGNodeLayoutGetBorder(node, YGEdgeBottom), YGNodeLayoutGetBorder(node, YGEdgeLeft)},
                 {YGNodeLayoutGetPadding(node, YGEdgeTop), YGNodeLayoutGetPadding(node, YGEdgeRight),
                  YGNodeLayoutGetPadding(node, YGEdgeBottom), YGNodeLayoutGetPadding(node, YGEdgeLeft)});
    if (dom::Element* element = box.element(); element && !(borderBefore == box.borderBox()) && shapesItsInside(*box.style())) {
        element->markDirty(dom::kDirtyPaintChildren); // what is inside may stay where it is
    }

    // Yoga says "new layout" of all the children of a box that it went through, the ones
    // that stay as they were included. What was painted of those is still known.
    bool reachChanged = false;
    const auto transferInside = [&](LayoutBox& child, float childX, float childY) {
        transferFrames(child, childX, childY);
        reachChanged = reachChanged || !child.paintReach();
    };
    Rect content{}; // what is inside, wherever it reaches
    if (text::InlineContent* inlineContent = box.inlineContent();
        inlineContent && !(inlineContent->empty() && inlineContent->aparts().empty())) {
        const Rect frame = box.borderBox();
        const text::InlineContent::Size size = settleText(box);
        const bool reshaped = inlineContent->takeReshaped();
        if (reshaped) {
            box.requestRepaint(); // the box may be where it was, the glyphs are not
            reachChanged = true;
            if (inlineContent->hasInlineElements()) {
                document_.noteHitAreas(); // nor is a link among them
            }
        }
        content = unite(content, Rect{frame.x, frame.y, inlineContent->lineExtent(), size.height});
        const std::vector<text::InlineContent::Apart>& aparts = inlineContent->aparts();
        for (size_t i = 0; i < aparts.size(); ++i) {
            const Offset moved = relativeShift(*aparts[i].box, *box.parent());
            inlineContent->moveApart(i, moved.x, moved.y);
        }
        for (const text::InlinePlaceholder& placeholder : inlineContent->placeholders()) {
            if (placeholder.box) {
                const text::InlineContent::Apart apart = placeholder.apart < 0
                                                             ? text::InlineContent::Apart{}
                                                             : aparts[static_cast<size_t>(placeholder.apart)];
                transferInside(*placeholder.box, frame.x + placeholder.x + apart.shiftX,
                               frame.y + placeholder.y + apart.shiftY);
                content = unite(content, placeholder.box->overflowRect());
            }
        }
        if (!aparts.empty()) {
            content = unite(content, transferAparts(box, reshaped));
            reachChanged = true;
        }
    }
    if (box.kind() == BoxKind::Grid) {
        layoutGridItems(box);
        YGNodeRef grid = box.gridNode();
        const float gridX = x + YGNodeLayoutGetLeft(grid);
        const float gridY = y + YGNodeLayoutGetTop(grid);
        for (LayoutBox* item : gridItemsOf(box)) {
            const Rect area = item->gridArea().value_or(Rect{});
            transferInside(*item, gridX + area.x, gridY + area.y);
            content = unite(content, item->overflowRect());
        }
    }
    // Yoga puts a positioned child without insets at the start of a block. It belongs after
    // the box before it, or where it was found in the text, which is the box after it.
    std::vector<LayoutBox*> waiting;
    const LayoutBox* before = nullptr;
    const auto placeWaiting = [&](LayoutBox* next) {
        if (waiting.empty()) {
            return;
        }
        if (next && next->inlineContent()) {
            settleText(*next); // it may have been measured at another width since
        }
        for (LayoutBox* child : waiting) {
            const Offset place = placeInFlow(*child, before, next);
            const auto moved = [&](css::Side start, css::Side end, float to, YGEdge edge, float from) {
                const std::array<Length, 4>& inset = child->style()->inset;
                return inset[start].isAuto() && inset[end].isAuto()
                           ? to + YGNodeLayoutGetMargin(child->yogaNode(), edge) - from
                           : 0.0f;
            };
            transferInside(*child,
                           x + moved(css::kLeft, css::kRight, place.x, YGEdgeLeft, YGNodeLayoutGetLeft(child->yogaNode())),
                           y + moved(css::kTop, css::kBottom, place.y, YGEdgeTop, YGNodeLayoutGetTop(child->yogaNode())));
            content = unite(content, child->overflowRect());
        }
        waiting.clear();
    };
    for (const std::unique_ptr<LayoutBox>& child : box.children()) {
        if (child->layoutRoot()) {
            continue; // fixed, or a grid item: laid out on its own
        }
        const bool outOfFlow = YGNodeStyleGetPositionType(child->yogaNode()) == YGPositionTypeAbsolute;
        if (outOfFlow && box.kind() == BoxKind::Block && hasPlaceInFlow(*child)) {
            waiting.push_back(child.get());
            continue;
        }
        transferInside(*child, x, y);
        content = unite(content, child->overflowRect());
        if (!outOfFlow) {
            placeWaiting(child.get());
            before = child.get();
        }
    }
    placeWaiting(nullptr);

    // How far the content reaches past the padding box is what can be scrolled.
    // The anonymous box of a line has the style of its owner, which does the clipping.
    const ComputedStyle* style = box.isAnonymous() ? nullptr : box.style();
    if (style && style->clipsOverflow()) {
        const Rect padding = box.paddingBox();
        // Text that ends between two pixels does not make the box scroll.
        const Rect reach = snapToPixels(content);
        float right = reach.right() - padding.x;
        float bottom = reach.bottom() - padding.y;
        if (box.element()->isTextControl() && !content.isEmpty()) {
            right += box.paddingEdge(css::kRight) + 1.0f; // room for the caret after the last letter
            bottom += box.paddingEdge(css::kBottom);
        }
        if (box.setScrollSize(right, bottom)) {
            box.requestRepaint(); // the thumb has another size, or has come or gone
            reachChanged = true;
        }
        box.setOverflowRect(box.borderBox());
    } else {
        box.setScrollSize(0.0f, 0.0f);
        box.setOverflowRect(unite(box.borderBox(), content));
    }
    if (!(borderBefore == box.borderBox()) || !(paddingBefore == box.paddingBox()) ||
        (isText && !(overflowBefore == box.overflowRect()))) {
        document_.noteHitAreas();
        reachChanged = true;
    }
    if (reachChanged) {
        box.forgetPaintReach();
    }
}

text::InlineContent::Size LayoutEngine::settleText(LayoutBox& box) {
    // The last measurement is often a trial pass at another width. Left in place,
    // it would align the text, and the placeholders atomic inlines are positioned
    // from, to the trial width.
    const float width = box.borderBox().width;
    measureAtomicInlines(box, width);
    return box.inlineContent()->layout(width);
}

Rect LayoutEngine::transferAparts(LayoutBox& text, bool reshaped) {
    text::InlineContent& content = *text.inlineContent();
    const Rect origin = text.borderBox();
    const std::vector<text::InlineContent::Apart>& aparts = content.aparts();
    for (size_t i = 0; i < aparts.size(); ++i) {
        LayoutBox& box = *aparts[i].box;
        const ComputedStyle& style = *box.style();
        const Rect frame = content.frameOfApart(i);
        box.setBorderBox(snap(origin.x + frame.x, origin.y + frame.y, frame.width, frame.height, false));
        const css::LengthContext context = box.lengthContext();
        std::array<float, 4> padding{};
        for (size_t side = 0; side < padding.size(); ++side) {
            padding[side] = std::max(0.0f, css::resolveLength(style.padding[side], context, 0.0f));
        }
        box.setEdges(style.borderWidth, padding);
        box.forgetPaintReach();
        if (reshaped) {
            box.requestRepaint();
        }
    }
    // Each after those inside it, whose overflow is part of its own.
    Rect all{};
    for (size_t i = aparts.size(); i-- > 0;) {
        LayoutBox& box = *aparts[i].box;
        Rect inside = box.borderBox();
        for (const std::unique_ptr<LayoutBox>& child : box.atomicInlines()) {
            if (isPlacedWithText(*child)) {
                layoutOutOfFlow(*child);
            } else if (child->style() && isOutOfFlow(*child->style())) {
                continue; // its place is not known yet, see layoutFixed()
            }
            inside = unite(inside, child->overflowRect());
        }
        box.setOverflowRect(inside);
        all = unite(all, inside);
    }
    return all;
}

void LayoutEngine::collectFixed(LayoutBox& box) {
    if (box.layoutRoot() && box.parent() && box.style() && isOutOfFlow(*box.style())) {
        fixedBoxes_.push_back(&box);
    }
    for (const std::unique_ptr<LayoutBox>& child : box.children()) {
        collectFixed(*child);
    }
    for (const std::unique_ptr<LayoutBox>& child : box.atomicInlines()) {
        collectFixed(*child);
    }
}

void LayoutEngine::layoutFixed() {
    if (boxesChanged_) {
        fixedBoxes_.clear();
        collectFixed(*root_);
        boxesChanged_ = false;
    }
    for (LayoutBox* box : fixedBoxes_) {
        if (!box->style() || isPlacedWithText(*box)) {
            continue; // the latter follows from the style of what is around it
        }
        layoutOutOfFlow(*box);
        if (!box->paintReach()) {
            // The boxes around it may have no part in this layout.
            for (LayoutBox* around = box->parent(); around; around = around->parent()) {
                around->forgetPaintReach();
            }
        }
    }
}

void LayoutEngine::layoutOutOfFlow(LayoutBox& box) {
    const LayoutBox* container = containingBlockOf(box);
    const Rect around = container ? container->paddingBox() : Rect{0.0f, 0.0f, viewportWidth_, viewportHeight_};
    YGNodeStyleSetJustifyContent(box.layoutRoot(), YGJustifyFlexStart); // it may have been a grid item
    YGNodeStyleSetWidth(box.layoutRoot(), around.width);
    YGNodeStyleSetHeight(box.layoutRoot(), around.height);
    YGNodeCalculateLayout(box.layoutRoot(), around.width, around.height, YGDirectionLTR);
    // Without an offset on an axis the box stays where it would have been. In a flex
    // container and in a grid the start is the closest this engine gets to that.
    const LayoutBox& holder = *box.parent();
    Rect start = holder.contentBox();
    if (holder.kind() == BoxKind::InlineElement) {
        const LayoutBox& text = *holder.textBox();
        const text::InlineContent::Place place =
            text.inlineContent()->placeOf(box.owner()).value_or(text::InlineContent::Place{});
        const bool inLine = box.style()->wouldBeInline;
        start.x = text.borderBox().x + (inLine ? place.x : 0.0f);
        start.y = text.borderBox().y + (inLine ? place.top : place.below);
    } else if (holder.kind() == BoxKind::Block && hasPlaceInFlow(box)) {
        const std::vector<std::unique_ptr<LayoutBox>>& siblings = holder.children();
        const auto self = std::find_if(siblings.begin(), siblings.end(),
                                       [&box](const std::unique_ptr<LayoutBox>& child) { return child.get() == &box; });
        const auto inFlow = [](const std::unique_ptr<LayoutBox>& child) { return isInFlow(*child); };
        const auto next = std::find_if(self, siblings.end(), inFlow);
        const auto before = std::find_if(std::make_reverse_iterator(self), siblings.rend(), inFlow);
        if (next != siblings.end() && (*next)->inlineContent()) {
            settleText(**next);
        }
        const Offset place = placeInFlow(box, before == siblings.rend() ? nullptr : before->get(),
                                         next == siblings.end() ? nullptr : next->get());
        start.x = holder.layoutX() + place.x;
        start.y = holder.layoutY() + place.y;
    }
    const std::array<Length, 4>& inset = box.style()->inset;
    const bool placedX = !inset[css::kLeft].isAuto() || !inset[css::kRight].isAuto();
    const bool placedY = !inset[css::kTop].isAuto() || !inset[css::kBottom].isAuto();
    transferFrames(box, placedX ? around.x : start.x, placedY ? around.y : start.y);
}

void LayoutEngine::layout(float viewportWidth, float viewportHeight, float devicePixelRatio) {
    dom::Element* documentElement = document_.documentElement();
    if (!documentElement || !documentElement->computedStyle()) {
        root_.reset();
        texts_->trim();
        fixedBoxes_.clear();
        treeDirty_ = true;
        document_.noteHitAreas();
        return;
    }
    const float rootFontSize = documentElement->computedStyle()->fontSize;
    const bool unitsChanged = viewportWidth != viewportWidth_ || viewportHeight != viewportHeight_ ||
                              rootFontSize != units_.rootFontSize;
    const bool gridChanged = devicePixelRatio != devicePixelRatio_;
    const bool rebuild = treeDirty_ || !root_ || root_->element() != documentElement ||
                         (document_.dirtyBits() & dom::kDirtyLayoutTree) != 0;
    if (!rebuild && !unitsChanged && !gridChanged && (document_.dirtyBits() & dom::kDirtyLayoutMask) == 0) {
        return;
    }
    viewportWidth_ = viewportWidth;
    viewportHeight_ = viewportHeight;
    devicePixelRatio_ = devicePixelRatio > 0.0f ? devicePixelRatio : 1.0f;
    units_.rootFontSize = rootFontSize;
    units_.viewportWidth = viewportWidth;
    units_.viewportHeight = viewportHeight;
    wholeTreeChanged_ = wholeTreeChanged_ || unitsChanged;

    if (rebuild || gridChanged) {
        // Another pixel grid moves every edge, which is as good as a new tree.
        fixedBoxes_.clear();
        root_.reset();
    }
    if (gridChanged) {
        texts_ = std::make_shared<text::ShapedTexts>(document_.fonts(), devicePixelRatio_);
    }
    document_.clearDirty(dom::kDirtyLayoutMask);
    collectDirty(*documentElement);
    if (!root_) {
        root_ = buildBox(*documentElement);
        treeDirty_ = false;
        wholeTreeChanged_ = true;
        document_.noteHitAreas();
        removedBounds_ = {};
        if (!root_) {
            return;
        }
    }

    ++pass_;
    heightsMayDiffer_ = false;
    refresh(*root_, unitsChanged && !rebuild);
    // Yoga has no calc(): a percentage with px added goes in as what it makes of
    // the frames of the last layout. When the frames now are others, it goes in
    // again and the layout runs again, which settles in one more round nearly
    // always. One calc() inside another takes a round more for each.
    constexpr int kMostRounds = 32;
    for (int round = 1;; ++round) {
        YGNodeCalculateLayout(root_->yogaNode(), viewportWidth_, viewportHeight_, YGDirectionLTR);
        transferFrames(*root_, 0.0f, 0.0f);
        layoutFixed();
        if (round == kMostRounds || mixedBoxes_.empty() || !reapplyMixed()) {
            break;
        }
    }
    // Yoga may measure a box, find that its old frame still fits and leave it out
    // of the result. Its text has to go back to the width of that frame.
    for (size_t i = 0; i < measured_.size(); ++i) { // settling one may measure those inside it
        settleText(*measured_[i]);
    }
    measured_.clear();
    texts_->trim();
}

LayoutBox* LayoutEngine::boxFor(const dom::Element& element) const { return root_ ? element.layoutBox() : nullptr; }

std::vector<LayoutBox*> LayoutEngine::inlineBoxesFor(const dom::Element& element) const {
    std::vector<LayoutBox*> result;
    if (element.layoutBox()) {
        return result;
    }
    if (const LayoutBox* box = nearestBox(element)) {
        for (const std::unique_ptr<LayoutBox>& child : box->children()) {
            if (child->kind() == BoxKind::InlineContext) {
                result.push_back(child.get());
            }
        }
    }
    return result;
}

std::vector<Rect> LayoutEngine::inlineRectsFor(const dom::Element& element) const {
    for (const LayoutBox* box : inlineBoxesFor(element)) {
        std::vector<Rect> rects = box->inlineContent()->rectsForElement(element);
        if (rects.empty()) {
            continue;
        }
        for (Rect& rect : rects) {
            rect.x += box->borderBox().x;
            rect.y += box->borderBox().y;
        }
        return rects;
    }
    return {};
}

} // namespace xgu::layout
