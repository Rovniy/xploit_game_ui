#include "layout/LayoutBox.h"

#include "dom/Document.h"
#include "layout/LayoutEngine.h"
#include "paint/KeptPicture.h"

#include <algorithm>
#include <utility>

#include <yoga/YGNode.h>

namespace xgu::layout {

LayoutBox::LayoutBox(BoxKind kind, dom::Element& element, YGConfigRef config, const css::LengthContext& units)
    : kind_(kind), owner_(&element), units_(&units) {
    yogaNode_ = YGNodeNewWithConfig(config);
    YGNodeSetContext(yogaNode_, this);
    if (kind == BoxKind::Grid) {
        // Across the content box, and down it when the box has a height.
        gridNode_ = YGNodeNewWithConfig(config);
        YGNodeSetContext(gridNode_, this);
        YGNodeStyleSetFlexGrow(gridNode_, 1.0f);
        YGNodeStyleSetFlexShrink(gridNode_, 0.0f);
    }
    if (!isAnonymous()) {
        element.setLayoutBox(this);
        // A list that was scrolled stays scrolled when its boxes are rebuilt.
        // The range is not known yet; setScrollSize clamps the offset to it.
        scrollLeft_ = element.savedScrollLeft();
        scrollTop_ = element.savedScrollTop();
    }
}

LayoutBox::~LayoutBox() {
    if (mixedBasis_) {
        if (auto* engine = static_cast<LayoutEngine*>(YGConfigGetContext(YGNodeGetConfig(yogaNode_)))) {
            engine->forgetMixed(this);
        }
    }
    // All at once: removing them one by one searches the list every time.
    if (YGNodeGetChildCount(yogaNode_) > 0) {
        YGNodeRemoveAllChildren(yogaNode_);
    }
    children_.clear();
    atomicInlines_.clear();
    if (!isAnonymous() && owner_->layoutBox() == this) {
        owner_->setLayoutBox(nullptr);
    }
    YGNodeSetContext(yogaNode_, nullptr);
    YGNodeSetMeasureFunc(yogaNode_, nullptr);
    // Detach before freeing so Yoga does not touch a freed parent.
    if (YGNodeRef owner = YGNodeGetOwner(yogaNode_)) {
        YGNodeRemoveChild(owner, yogaNode_);
    }
    YGNodeFree(yogaNode_);
    if (gridNode_) {
        YGNodeSetContext(gridNode_, nullptr);
        YGNodeSetMeasureFunc(gridNode_, nullptr);
        YGNodeFree(gridNode_);
    }
    if (layoutRoot_) {
        YGNodeFree(layoutRoot_);
    }
}

void LayoutBox::detachLayout(YGConfigRef config) {
    if (layoutRoot_) {
        return;
    }
    layoutRoot_ = YGNodeNewWithConfig(config);
    YGNodeStyleSetPositionType(layoutRoot_, YGPositionTypeRelative);
    YGNodeStyleSetFlexDirection(layoutRoot_, YGFlexDirectionColumn);
    // Shrink to fit, as an inline-block does; a percentage still resolves
    // against the room the root was given.
    YGNodeStyleSetAlignItems(layoutRoot_, YGAlignFlexStart);
    YGNodeInsertChild(layoutRoot_, yogaNode_, 0);
}

LayoutBox& LayoutBox::addChild(std::unique_ptr<LayoutBox> child) {
    child->parent_ = this;
    LayoutBox& reference = *child;
    children_.push_back(std::move(child));
    return reference;
}

void LayoutBox::syncLayoutChildren() {
    std::vector<YGNodeRef> nodes;
    nodes.reserve(children_.size() + 1);
    if (gridNode_) {
        nodes.push_back(gridNode_);
        YGNodeMarkDirty(gridNode_); // other items, or the same ones in another order
    }
    for (const std::unique_ptr<LayoutBox>& child : children_) {
        if (!child->layoutRoot_) {
            nodes.push_back(child->yogaNode_);
        }
    }
    YGNodeSetChildren(yogaNode_, nodes.data(), nodes.size());
}

void LayoutBox::keepPicture(std::unique_ptr<paint::KeptPicture> picture) { keptPicture_ = std::move(picture); }

void LayoutBox::keepRuns(std::unique_ptr<paint::KeptRuns> runs) { keptRuns_ = std::move(runs); }

css::LengthContext LayoutBox::lengthContext() const {
    css::LengthContext context = *units_;
    if (const css::ComputedStyle* current = style()) {
        context.fontSize = current->fontSize;
    }
    return context;
}

Rect LayoutBox::paddingBox() const {
    return borderBox_.inset(borderEdges_[css::kTop], borderEdges_[css::kRight], borderEdges_[css::kBottom],
                            borderEdges_[css::kLeft]);
}

Rect LayoutBox::contentBox() const {
    return borderBox_.inset(borderEdges_[css::kTop] + paddingEdges_[css::kTop],
                            borderEdges_[css::kRight] + paddingEdges_[css::kRight],
                            borderEdges_[css::kBottom] + paddingEdges_[css::kBottom],
                            borderEdges_[css::kLeft] + paddingEdges_[css::kLeft]);
}

LayoutBox& LayoutBox::addAtomicInline(std::unique_ptr<LayoutBox> box) {
    box->parent_ = this;
    LayoutBox& reference = *box;
    atomicInlines_.push_back(std::move(box));
    return reference;
}

LayoutBox* LayoutBox::textBox() {
    LayoutBox* box = kind_ == BoxKind::InlineContext ? this : parent_;
    while (box && box->kind_ == BoxKind::InlineElement) {
        box = box->parent_;
    }
    return box && box->kind_ == BoxKind::InlineContext ? box : nullptr;
}

bool LayoutBox::setScrollSize(float width, float height) {
    const Rect padding = paddingBox();
    const float oldWidth = std::exchange(scrollWidth_, std::max(width, padding.width));
    const float oldHeight = std::exchange(scrollHeight_, std::max(height, padding.height));
    // The content may have shrunk under the current offset.
    setScroll(scrollLeft_, scrollTop_);
    return scrollWidth_ != oldWidth || scrollHeight_ != oldHeight;
}

float LayoutBox::maxScrollLeft() const { return std::max(0.0f, scrollWidth_ - paddingBox().width); }

float LayoutBox::maxScrollTop() const { return std::max(0.0f, scrollHeight_ - paddingBox().height); }

bool LayoutBox::setScroll(float left, float top) {
    const float clampedLeft = std::clamp(left, 0.0f, maxScrollLeft());
    const float clampedTop = std::clamp(top, 0.0f, maxScrollTop());
    if (clampedLeft == scrollLeft_ && clampedTop == scrollTop_) {
        return false;
    }
    scrollLeft_ = clampedLeft;
    scrollTop_ = clampedTop;
    owner_->saveScroll(scrollLeft_, scrollTop_);
    if (dom::Document* document = owner_->document()) {
        document->noteHitAreas(); // what is inside is somewhere else now
    }
    return true;
}

bool LayoutBox::scrollsHorizontally() const {
    const css::ComputedStyle* current = style();
    return current && (current->overflowX == css::Overflow::Scroll || current->overflowX == css::Overflow::Auto) &&
           maxScrollLeft() > 0.0f;
}

bool LayoutBox::scrollsVertically() const {
    const css::ComputedStyle* current = style();
    return current && (current->overflowY == css::Overflow::Scroll || current->overflowY == css::Overflow::Auto) &&
           maxScrollTop() > 0.0f;
}

text::InlineContent& LayoutBox::ensureInlineContent(const std::shared_ptr<text::ShapedTexts>& texts) {
    if (!inlineContent_) {
        inlineContent_ = std::make_unique<text::InlineContent>(texts);
    }
    return *inlineContent_;
}

} // namespace xgu::layout