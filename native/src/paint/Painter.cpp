#include "paint/Painter.h"

#include "core/HostTexture.h"
#include "core/Log.h"
#include "css/ComputedStyle.h"
#include "dom/Document.h"
#include "css/SelectorMatcher.h"
#include "dom/Element.h"
#include "dom/TextControl.h"
#include "layout/LayoutEngine.h"
#include "paint/BoxGeometry.h"
#include "paint/ImageCache.h"

#include <include/core/SkBlurTypes.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkColor.h>
#include <include/core/SkMaskFilter.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPath.h>
#include <include/core/SkPathBuilder.h>
#include <include/core/SkPictureRecorder.h>
#include <include/core/SkSamplingOptions.h>
#include <include/core/SkTileMode.h>
#include <include/effects/SkDashPathEffect.h>
#include <include/effects/SkGradient.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace xgu::paint {
namespace {

using css::ComputedStyle;
using layout::BoxKind;
using layout::LayoutBox;
using layout::Rect;

SkColor toSkColor(const css::Color& color) { return static_cast<SkColor>(color.toArgb()); }

// Icons are usually drawn smaller than the file; without mipmaps they shimmer.
const SkSamplingOptions kImageSampling(SkFilterMode::kLinear, SkMipmapMode::kLinear);

bool hasBackground(const ComputedStyle& style) {
    return !style.backgroundColor.isTransparent() || style.backgroundGradient.valid() || !style.backgroundImage.empty();
}

std::array<float, 4> borderWidths(const LayoutBox& box) {
    return {box.borderEdge(css::kTop), box.borderEdge(css::kRight), box.borderEdge(css::kBottom),
            box.borderEdge(css::kLeft)};
}

Rect fromDevice(const SkIRect& rect) {
    return Rect{static_cast<float>(rect.left()), static_cast<float>(rect.top()), static_cast<float>(rect.width()),
                static_cast<float>(rect.height())};
}

SkIRect toDevice(const Rect& rect) {
    return SkIRect::MakeXYWH(static_cast<int>(rect.x), static_cast<int>(rect.y), static_cast<int>(rect.width),
                             static_cast<int>(rect.height));
}

} // namespace

Painter::Painter(dom::Document& document, layout::LayoutEngine& layout)
    : document_(document), layout_(layout) {}

render::DisplayList Painter::paint(int widthPx, int heightPx, float dpr, uint64_t frameId, bool fullDamage) {
    render::DisplayList list;
    if (widthPx <= 0 || heightPx <= 0 || dpr <= 0.0f) {
        return list;
    }
    // A page whose root is hidden shows nothing, which has to be painted once.
    const bool hasRoot = layout_.root() != nullptr;
    const bool rootCameOrWent = hasRoot != hadRoot_;
    hadRoot_ = hasRoot;
    // Boxes that are gone left their pixels behind. After the whole tree was
    // replaced nothing per box can be trusted, so that frame redraws everything.
    damage_ = toDevice(layout_.takeRemovedBounds());
    damageEverything_ = layout_.takeRebuiltTree() || fullDamage || rootCameOrWent;
    hostImages_.clear();

    SkPictureRecorder recorder;
    SkCanvas* canvas = recorder.beginRecording(SkRect::MakeIWH(widthPx, heightPx));
    canvas->clear(SK_ColorTRANSPARENT);
    canvas->scale(dpr, dpr); // the tree below is in CSS pixels
    paintInto(*canvas);

    list.picture = recorder.finishRecordingAsPicture();
    const SkIRect whole = SkIRect::MakeWH(widthPx, heightPx);
    if (damageEverything_) {
        list.dirtyPx = whole;
    } else if (!damage_.isEmpty()) {
        // One pixel of slack absorbs the rounding of anti-aliased edges.
        damage_.outset(1, 1);
        if (!damage_.intersect(whole)) {
            damage_ = SkIRect::MakeEmpty();
        }
        list.dirtyPx = damage_;
    }
    list.sizePx = SkISize::Make(widthPx, heightPx);
    list.devicePixelRatio = dpr;
    list.frameId = frameId;
    for (render::HostImage& image : hostImages_) {
        image.boundsPx.outset(1, 1);
        if (image.boundsPx.intersect(whole)) {
            list.hostImages.push_back(std::move(image));
        }
    }
    hostImages_.clear();
    return list;
}

void Painter::paintInto(SkCanvas& canvas) {
    LayoutBox* root = layout_.root();
    if (!root || !root->style()) {
        return;
    }
    damageSubtree_ = false;
    invisible_ = false;
    // As in a browser, the root element's background fills the view whatever the
    // size of its box, and <body> lends its own when the root has none.
    canvasBackground_ = nullptr;
    if (hasBackground(*root->style())) {
        canvasBackground_ = root;
    } else if (const dom::Element* body = document_.body()) {
        const LayoutBox* box = body->layoutBox();
        if (box && box->style() && hasBackground(*box->style())) {
            canvasBackground_ = box;
        }
    }
    const dom::Element* lender = canvasBackground_ ? &canvasBackground_->owner() : nullptr;
    if (std::exchange(canvasBackgroundOwner_, lender) != lender) {
        damageEverything_ = true;
    }
    paintCanvasBackground(canvas);
    paintStackingContext(canvas, *root);
    canvasBackground_ = nullptr;
}

void Painter::paintStackingContext(SkCanvas& canvas, LayoutBox& box) {
    const ComputedStyle* style = box.style();
    if (!style || style->display == css::Display::None) {
        return;
    }

    const bool hasTransform = !style->transform.identity;
    const bool hasOpacity = style->opacity < 1.0f;
    const bool wasInvisible = invisible_;
    SkAutoCanvasRestore restore(&canvas, hasTransform || hasOpacity);
    if (hasTransform) {
        canvas.concat(transformMatrix(box));
    }
    if (style->opacity <= 0.0f) {
        invisible_ = true;
    } else if (hasOpacity && !invisible_) {
        // The layer has to hold everything inside: descendants overflow, and
        // shadows reach past the box.
        const SkRect bounds = subtreeBounds(box);
        canvas.saveLayerAlphaf(&bounds, style->opacity);
    }
    paintBoxAndDescendants(canvas, box, false, true);
    invisible_ = wasInvisible;
}

namespace {

// Puts the canvas into the content of `box`, which is somewhere in `context`.
void enterContent(SkCanvas& canvas, const LayoutBox& context, const LayoutBox* box) {
    if (!box || box == &context) {
        return;
    }
    enterContent(canvas, context, box->parent());
    if (!box->isAnonymous() && box->style()->clipsOverflow()) {
        canvas.clipRRect(paddingBoxRRect(*box), true);
        canvas.translate(-box->scrollLeft(), -box->scrollTop());
    }
}

} // namespace

void Painter::paintStacked(SkCanvas& canvas, const LayoutBox& context, const StackedBox& stacked) {
    SkAutoCanvasRestore restore(&canvas, true);
    enterContent(canvas, context, stacked.box->parent());
    const bool wasDamagingSubtree = damageSubtree_;
    damageSubtree_ = damageSubtree_ || stacked.damaged;
    if (createsStackingContext(*stacked.box)) {
        paintStackingContext(canvas, *stacked.box);
    } else {
        paintBoxAndDescendants(canvas, *stacked.box);
    }
    damageSubtree_ = wasDamagingSubtree;
}

void Painter::paintBoxAndDescendants(SkCanvas& canvas, LayoutBox& box, bool repaint, bool isContext) {
    const ComputedStyle* style = box.style();
    if (!style || style->display == css::Display::None) {
        return;
    }
    // Before anything in here is painted, which answers the dirty bits it reads.
    const std::vector<StackedBox> stacked = isContext ? stackedBoxes(box) : std::vector<StackedBox>();

    const bool wasDamagingSubtree = damageSubtree_;
    if (dom::Element* element = box.element()) {
        const uint16_t dirty = element->dirtyBits();
        repaint = repaint || (dirty & (dom::kDirtyPaintSelf | dom::kDirtyPaintChildren)) != 0;
        damageSubtree_ = damageSubtree_ || (dirty & dom::kDirtyPaintChildren) != 0;
        // Painting is what these bits were asking for, so they are answered now.
        element->clearDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
    } else if (text::InlineContent* content = box.inlineContent()) {
        // Inline elements have no box to look at their bits for them.
        content->forEachInlineElement([&repaint](dom::Element& inlineElement) {
            repaint = repaint || (inlineElement.dirtyBits() & (dom::kDirtyPaintSelf | dom::kDirtyPaintChildren)) != 0;
            inlineElement.clearDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
        });
    }
    if (box.takeRepaint()) {
        repaint = true;
    }
    if (&box == canvasBackground_ && (repaint || damageSubtree_)) {
        damageEverything_ = true; // it fills the view, wherever the box itself is
    }

    if (trackDamage(canvas, box, repaint || damageSubtree_)) {
        if (box.isAnonymous()) {
            paintInlineContent(canvas, box);
        } else {
            paintDecorations(canvas, box);
        }
    }

    // overflow: hidden clips every descendant (including out-of-flow ones, a
    // documented deviation). An anonymous box borrows the style of its
    // container, which has clipped already.
    const bool clips = !box.isAnonymous() && style->clipsOverflow();
    {
        SkAutoCanvasRestore restore(&canvas, clips);
        if (clips) {
            canvas.clipRRect(paddingBoxRRect(box), true);
            // Scrolling is a translation of the content inside the clip, so
            // nothing below has to know the box scrolls.
            canvas.translate(-box.scrollLeft(), -box.scrollTop());
        }
        auto next = stacked.begin();
        for (; next != stacked.end() && next->order < 0; ++next) {
            paintStacked(canvas, box, *next);
        }
        paintChildren(canvas, box, repaint);
        for (; next != stacked.end(); ++next) {
            paintStacked(canvas, box, *next);
        }
    }
    if (clips && !invisible_ && isVisible(box)) {
        // The bars sit on top of the content and do not scroll with it.
        paintScrollbars(canvas, box);
    }
    damageSubtree_ = wasDamagingSubtree;
}

void Painter::paintScrollbars(SkCanvas& canvas, LayoutBox& box) {
    if (!box.scrollsHorizontally() && !box.scrollsVertically()) {
        return;
    }
    const Rect padding = box.paddingBox();
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(SkColorSetARGB(0x80, 0xC0, 0xC8, 0xD4));

    // One plain thumb, no track and no buttons. A game UI that wants a styled
    // scrollbar builds it out of elements; this is only so overflow is visible.
    constexpr float kThickness = 4.0f;
    constexpr float kMinThumb = 16.0f;
    if (box.scrollsVertically()) {
        const float ratio = padding.height / box.scrollHeight();
        const float thumb = std::max(kMinThumb, padding.height * ratio);
        const float travel = padding.height - thumb;
        const float offset = box.maxScrollTop() > 0.0f ? travel * (box.scrollTop() / box.maxScrollTop()) : 0.0f;
        canvas.drawRoundRect(
            SkRect::MakeXYWH(padding.right() - kThickness - 1.0f, padding.y + offset, kThickness, thumb),
            kThickness * 0.5f, kThickness * 0.5f, paint);
    }
    if (box.scrollsHorizontally()) {
        const float ratio = padding.width / box.scrollWidth();
        const float thumb = std::max(kMinThumb, padding.width * ratio);
        const float travel = padding.width - thumb;
        const float offset = box.maxScrollLeft() > 0.0f ? travel * (box.scrollLeft() / box.maxScrollLeft()) : 0.0f;
        canvas.drawRoundRect(
            SkRect::MakeXYWH(padding.x + offset, padding.bottom() - kThickness - 1.0f, thumb, kThickness),
            kThickness * 0.5f, kThickness * 0.5f, paint);
    }
}

SkRect Painter::paintedBounds(const LayoutBox& box) const {
    const ComputedStyle* style = box.style();
    if (!style || !isVisible(box)) {
        return SkRect::MakeEmpty();
    }
    const SkRect border = toSkRect(box.borderBox());
    if (box.isAnonymous()) {
        const text::InlineContent* content = box.inlineContent();
        if (!content || content->empty()) {
            return SkRect::MakeEmpty();
        }
        const text::InlineContent::Outsets outsets = content->paintOutsets(box.borderBox().width, box.borderBox().height);
        return SkRect::MakeLTRB(border.left() - outsets.left, border.top() - outsets.top,
                                border.right() + outsets.right, border.bottom() + outsets.bottom);
    }

    const bool insetShadow = std::any_of(style->boxShadow.begin(), style->boxShadow.end(),
                                         [](const css::BoxShadow& shadow) { return shadow.inset; });
    SkRect bounds = SkRect::MakeEmpty();
    if (hasBackground(*style) || style->hasVisibleBorder() || insetShadow || box.kind() == BoxKind::Replaced ||
        box.scrollsHorizontally() || box.scrollsVertically()) {
        bounds = border;
    }
    if (&box == canvasBackground_) {
        bounds.join(SkRect::MakeWH(layout_.viewportWidth(), layout_.viewportHeight()));
    }
    for (const css::BoxShadow& shadow : style->boxShadow) {
        if (!shadow.inset && !shadow.color.isTransparent()) {
            // A blur of b fades out over b pixels on both sides of the edge, and
            // Skia draws the tail of it a little further.
            const float reach = shadow.spread + shadow.blur * 1.5f;
            bounds.join(border.makeOutset(reach, reach).makeOffset(shadow.offsetX, shadow.offsetY));
        }
    }
    return bounds;
}

SkRect Painter::subtreeBounds(const LayoutBox& box) const {
    SkRect inside = SkRect::MakeEmpty();
    const auto add = [&](const LayoutBox& child) {
        const ComputedStyle* style = child.style();
        if (!style || style->display == css::Display::None) {
            return;
        }
        const SkRect bounds = subtreeBounds(child);
        inside.join(child.isAnonymous() || style->transform.identity ? bounds
                                                                     : transformMatrix(child).mapRect(bounds));
    };
    for (const std::unique_ptr<LayoutBox>& child : box.children()) {
        add(*child);
    }
    for (const std::unique_ptr<LayoutBox>& child : box.atomicInlines()) {
        add(*child);
    }
    if (!inside.isEmpty() && !box.isAnonymous() && box.style() && box.style()->clipsOverflow()) {
        inside = toSkRect(box.paddingBox());
    }
    SkRect bounds = paintedBounds(box);
    bounds.join(inside);
    return bounds;
}

bool Painter::trackDamage(SkCanvas& canvas, LayoutBox& box, bool repaint) {
    // The bounds are recorded even on a frame that redraws everything: without
    // that, the next frame would see every box as brand new and damage the whole
    // surface again.
    SkIRect device = SkIRect::MakeEmpty();
    SkRect mapped = SkRect::MakeEmpty();
    const SkRect local = invisible_ ? SkRect::MakeEmpty() : paintedBounds(box);
    if (!local.isEmpty()) {
        // The canvas already carries the device scale, every ancestor transform
        // and every clip, so mapping through it gives exactly where this lands.
        mapped = canvas.getTotalMatrix().mapRect(local);
        device = mapped.roundOut();
        if (!device.intersect(canvas.getDeviceClipBounds())) {
            device = SkIRect::MakeEmpty();
        }
    }

    // Compared before clipping: a box can move inside a clip it fills.
    const Rect position{mapped.left(), mapped.top(), mapped.width(), mapped.height()};
    const bool moved = !box.hasPaintedBefore() || !(position == box.lastPaintedPosition()) ||
                       !(fromDevice(device) == box.lastPaintedBounds());
    if (!damageEverything_ && (repaint || moved)) {
        if (box.hasPaintedBefore()) {
            // Both where it was and where it is now have to be redrawn.
            damage_.join(toDevice(box.lastPaintedBounds()));
        }
        damage_.join(device);
    }
    box.markPainted(position, fromDevice(device));
    return !device.isEmpty();
}

void Painter::noteHostImage(const SkCanvas& canvas, const ImageSource& source, const SkRect& area) {
    if (!source.texture) {
        return;
    }
    SkIRect device = canvas.getTotalMatrix().mapRect(area).roundOut();
    if (!device.intersect(canvas.getDeviceClipBounds())) {
        return;
    }
    const auto known = std::find_if(hostImages_.begin(), hostImages_.end(), [&source](const render::HostImage& image) {
        return image.texture == source.texture;
    });
    if (known != hostImages_.end()) {
        known->boundsPx.join(device);
    } else {
        hostImages_.push_back({source.texture, device});
    }
}

void Painter::paintCanvasBackground(SkCanvas& canvas) {
    if (!canvasBackground_ || !isVisible(*canvasBackground_)) {
        return;
    }
    const Rect view{0.0f, 0.0f, layout_.viewportWidth(), layout_.viewportHeight()};
    const SkRRect area = SkRRect::MakeRect(toSkRect(view));
    paintBackground(canvas, *canvasBackground_, view, area, area);
}

void Painter::paintBackground(SkCanvas& canvas, const LayoutBox& box, const Rect& area, const SkRRect& outer,
                              const SkRRect& inner) {
    const ComputedStyle& style = *box.style();
    if (!style.backgroundColor.isTransparent()) {
        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setColor(toSkColor(style.backgroundColor));
        canvas.drawRRect(outer, paint);
    }
    if (area.isEmpty()) {
        return;
    }
    // Images and gradients paint over the padding box, inside the border, as CSS
    // says for the default background-origin.
    if (style.backgroundGradient.valid()) {
        paintBackgroundGradient(canvas, style, area, inner);
    }
    if (!style.backgroundImage.empty()) {
        paintBackgroundImage(canvas, box, area, inner);
    }
}

void Painter::paintDecorations(SkCanvas& canvas, LayoutBox& box) {
    const ComputedStyle& style = *box.style();
    if (box.borderBox().isEmpty() || !isVisible(box)) {
        return; // visibility: hidden still lays out and still clips
    }
    paintOuterShadows(canvas, box);
    const SkRRect inner = paddingBoxRRect(box);
    if (&box != canvasBackground_) {
        paintBackground(canvas, box, box.paddingBox(), borderBoxRRect(box), inner);
    }
    paintInsetShadows(canvas, box);
    paintBorders(canvas, style, borderWidths(box), borderBoxRRect(box), inner);
    if (box.kind() == BoxKind::Replaced) {
        paintReplaced(canvas, box);
    }
}

void Painter::paintInlineContent(SkCanvas& canvas, LayoutBox& box) {
    text::InlineContent* content = box.inlineContent();
    if (!content || !isVisible(box)) {
        return;
    }
    const Rect& frame = box.borderBox();
    if (content->hasInlineElements()) {
        paintInlineDecorations(canvas, box);
    }
    paintTextControl(canvas, box, *content, frame, true);
    content->paint(&canvas, frame.x, frame.y);
    paintTextControl(canvas, box, *content, frame, false);
}

void Painter::paintInlineDecorations(SkCanvas& canvas, LayoutBox& box) {
    text::InlineContent& content = *box.inlineContent();
    const Rect& origin = box.borderBox();
    content.forEachInlineElement([&](dom::Element& element) {
        const ComputedStyle* style = element.computedStyle();
        if (!style || style->visibility != css::Visibility::Visible ||
            (style->backgroundColor.isTransparent() && !style->backgroundGradient.valid() &&
             !style->hasVisibleBorder())) {
            return;
        }
        const std::vector<Rect> lines = content.rectsForElement(element);
        for (size_t i = 0; i < lines.size(); ++i) {
            const Rect frame = layout_.snapToPixels(
                Rect{origin.x + lines[i].x, origin.y + lines[i].y, lines[i].width, lines[i].height});
            // An element broken over lines is cut, not repeated: only the first
            // piece has a left border and only the last one a right one.
            std::array<float, 4> widths = style->borderWidth;
            widths[css::kLeft] = i == 0 ? widths[css::kLeft] : 0.0f;
            widths[css::kRight] = i + 1 == lines.size() ? widths[css::kRight] : 0.0f;
            const css::LengthContext context = box.lengthContext();
            const SkRRect outer = roundedRect(frame, *style, context, nullptr);
            const SkRRect inner = roundedRect(frame, *style, context, widths.data());
            if (!style->backgroundColor.isTransparent()) {
                SkPaint paint;
                paint.setAntiAlias(true);
                paint.setColor(toSkColor(style->backgroundColor));
                canvas.drawRRect(outer, paint);
            }
            if (style->backgroundGradient.valid()) {
                paintBackgroundGradient(canvas, *style, frame, inner);
            }
            paintBorders(canvas, *style, widths, outer, inner);
        }
    });
}

void Painter::paintTextControl(SkCanvas& canvas, LayoutBox& box, text::InlineContent& content, const Rect& frame,
                               bool beforeText) {
    // The control is the parent element of this anonymous inline box.
    LayoutBox* parent = box.parent();
    dom::Element* element = parent ? parent->element() : nullptr;
    dom::TextControl* control = element ? element->textControl() : nullptr;
    if (!control || !control->acceptsText()) {
        return;
    }
    const css::ElementStateProvider* state = document_.elementStateProvider();
    if (!state || !state->isFocused(*element)) {
        return; // no caret and no selection unless the field has focus
    }

    if (beforeText) {
        // The selection highlight goes behind the glyphs.
        if (!control->hasSelection() || control->showingPlaceholder()) {
            return;
        }
        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setColor(SkColorSetARGB(0x66, 0x5A, 0xC8, 0xFA));
        for (const Rect& rect : content.rectsForRange(control->selectionStart(), control->selectionEnd())) {
            canvas.drawRect(toSkRect(layout_.snapToPixels(
                                Rect{frame.x + rect.x, frame.y + rect.y, rect.width, rect.height})),
                            paint);
        }
        return;
    }

    // The caret goes on top, and only when nothing is selected. A read-only field has
    // none.
    if (control->hasSelection() || !control->isEditable()) {
        return;
    }
    const Rect caret = control->showingPlaceholder() ? content.caretRect(0) : content.caretRect(control->caret());
    SkPaint paint;
    paint.setColor(toSkColor(box.style()->color));
    const Rect row = layout_.snapToPixels(Rect{frame.x + caret.x, frame.y + caret.y, caret.width, caret.height});
    canvas.drawRect(SkRect::MakeXYWH(frame.x + caret.x, row.y, std::max(1.0f, caret.width), row.height), paint);
}

void Painter::paintOuterShadows(SkCanvas& canvas, const LayoutBox& box) {
    const ComputedStyle& style = *box.style();
    const SkRRect border = borderBoxRRect(box);
    // The first shadow of the list is the one on top.
    for (auto shadow = style.boxShadow.rbegin(); shadow != style.boxShadow.rend(); ++shadow) {
        if (shadow->inset || shadow->color.isTransparent()) {
            continue;
        }
        SkRRect shape = border;
        if (shadow->spread != 0.0f) {
            shape.outset(shadow->spread, shadow->spread);
        }
        shape.offset(shadow->offsetX, shadow->offsetY);

        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setColor(toSkColor(shadow->color));
        if (shadow->blur > 0.0f) {
            // CSS blur radius is roughly two standard deviations.
            paint.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, shadow->blur / 2.0f));
        }
        // The shadow is not drawn under the box itself.
        SkAutoCanvasRestore restore(&canvas, true);
        canvas.clipRRect(border, SkClipOp::kDifference, true);
        canvas.drawRRect(shape, paint);
    }
}

void Painter::paintInsetShadows(SkCanvas& canvas, const LayoutBox& box) {
    const ComputedStyle& style = *box.style();
    for (auto shadow = style.boxShadow.rbegin(); shadow != style.boxShadow.rend(); ++shadow) {
        if (!shadow->inset || shadow->color.isTransparent()) {
            continue;
        }
        // The shadow is cast by a frame around the padding box: everything
        // outside the hole, blurred and clipped to the inside.
        const SkRRect inner = paddingBoxRRect(box);
        SkRRect hole = inner;
        hole.inset(shadow->spread, shadow->spread);
        hole.offset(shadow->offsetX, shadow->offsetY);
        const float reach = shadow->blur * 2.0f + std::fabs(shadow->spread) + std::fabs(shadow->offsetX) +
                            std::fabs(shadow->offsetY) + 1.0f;
        SkPathBuilder builder;
        builder.setFillType(SkPathFillType::kEvenOdd);
        builder.addRect(inner.rect().makeOutset(reach, reach));
        builder.addRRect(hole);

        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setColor(toSkColor(shadow->color));
        if (shadow->blur > 0.0f) {
            paint.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, shadow->blur / 2.0f));
        }
        SkAutoCanvasRestore restore(&canvas, true);
        canvas.clipRRect(inner, true);
        canvas.drawPath(builder.detach(), paint);
    }
}

void Painter::paintBackgroundGradient(SkCanvas& canvas, const ComputedStyle& style, const Rect& frame,
                                      const SkRRect& clip) {
    const css::Gradient& gradient = style.backgroundGradient;
    std::vector<SkColor4f> colors;
    std::vector<float> positions;
    colors.reserve(gradient.stops.size());
    positions.reserve(gradient.stops.size());
    for (const css::GradientStop& stop : gradient.stops) {
        colors.push_back(SkColor4f::FromColor(toSkColor(stop.color)));
        positions.push_back(std::clamp(stop.position, 0.0f, 1.0f));
    }

    SkGradient::Interpolation interpolation;
    interpolation.fInPremul = SkGradient::Interpolation::InPremul::kYes; // "transparent" is not black
    const SkGradient description(SkGradient::Colors(SkSpan<const SkColor4f>(colors),
                                                    SkSpan<const float>(positions), SkTileMode::kClamp),
                                 interpolation);
    sk_sp<SkShader> shader;
    if (gradient.kind == css::GradientKind::Radial) {
        const SkPoint centre = SkPoint::Make(frame.x + frame.width * 0.5f, frame.y + frame.height * 0.5f);
        // farthest-corner, which is what an unqualified radial-gradient means.
        const float radius = std::hypot(frame.width, frame.height) * 0.5f;
        shader = SkShaders::RadialGradient(centre, radius, description);
    } else {
        // The CSS gradient line runs through the centre at `angle`, with 0deg
        // pointing up and growing clockwise, and is long enough that the corners
        // land exactly on its ends.
        const float radians = gradient.angleDegrees * 3.14159265358979323846f / 180.0f;
        const float dirX = std::sin(radians);
        const float dirY = -std::cos(radians);
        const float halfLength =
            (std::fabs(frame.width * dirX) + std::fabs(frame.height * dirY)) * 0.5f;
        const SkPoint centre = SkPoint::Make(frame.x + frame.width * 0.5f, frame.y + frame.height * 0.5f);
        const SkPoint ends[2] = {
            SkPoint::Make(centre.fX - dirX * halfLength, centre.fY - dirY * halfLength),
            SkPoint::Make(centre.fX + dirX * halfLength, centre.fY + dirY * halfLength),
        };
        shader = SkShaders::LinearGradient(ends, description);
    }
    if (!shader) {
        return;
    }
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setShader(std::move(shader));
    canvas.drawRRect(clip, paint);
}

void Painter::paintBackgroundImage(SkCanvas& canvas, const LayoutBox& box, const Rect& area, const SkRRect& clip) {
    const ComputedStyle& style = *box.style();
    const ImageSource source = findImage(document_, style.backgroundImage);
    const sk_sp<SkImage>& image = source.image;
    if (!image) {
        return;
    }
    const float imageWidth = static_cast<float>(image->width());
    const float imageHeight = static_cast<float>(image->height());
    if (imageWidth <= 0.0f || imageHeight <= 0.0f) {
        return;
    }

    const css::LengthContext context = box.lengthContext();

    // background-size
    float drawWidth = imageWidth;
    float drawHeight = imageHeight;
    switch (style.backgroundSize.kind) {
    case css::BackgroundSizeKind::Cover:
    case css::BackgroundSizeKind::Contain: {
        const float scaleX = area.width / imageWidth;
        const float scaleY = area.height / imageHeight;
        const float scale = style.backgroundSize.kind == css::BackgroundSizeKind::Cover ? std::max(scaleX, scaleY)
                                                                                       : std::min(scaleX, scaleY);
        drawWidth = imageWidth * scale;
        drawHeight = imageHeight * scale;
        break;
    }
    case css::BackgroundSizeKind::Explicit: {
        const css::Length& width = style.backgroundSize.width;
        const css::Length& height = style.backgroundSize.height;
        drawWidth = width.isPercent() ? width.value / 100.0f * area.width
                                      : css::resolveLength(width, context, imageWidth);
        if (height.isAuto()) {
            drawHeight = drawWidth * imageHeight / imageWidth;
        } else {
            drawHeight = height.isPercent() ? height.value / 100.0f * area.height
                                            : css::resolveLength(height, context, imageHeight);
        }
        break;
    }
    case css::BackgroundSizeKind::Auto:
        break;
    }
    if (drawWidth <= 0.0f || drawHeight <= 0.0f) {
        return;
    }

    // background-position
    const auto position = [&](size_t index, float extent, float imageExtent) {
        const css::Length& length = style.backgroundPosition[index];
        if (length.isPercent()) {
            return length.value / 100.0f * (extent - imageExtent);
        }
        return css::resolveLength(length, context, 0.0f);
    };
    const float x = area.x + position(0, area.width, drawWidth);
    const float y = area.y + position(1, area.height, drawHeight);

    SkAutoCanvasRestore restore(&canvas, true);
    canvas.clipRRect(clip, true);
    noteHostImage(canvas, source, clip.rect());

        if (style.backgroundRepeat == css::BackgroundRepeat::NoRepeat) {
        canvas.drawImageRect(image, SkRect::MakeXYWH(x, y, drawWidth, drawHeight), kImageSampling);
        return;
    }
    // Tiling: a shader repeats the scaled image across the padding box.
    const SkTileMode tileX = (style.backgroundRepeat == css::BackgroundRepeat::Repeat ||
                              style.backgroundRepeat == css::BackgroundRepeat::RepeatX)
                                 ? SkTileMode::kRepeat
                                 : SkTileMode::kDecal;
    const SkTileMode tileY = (style.backgroundRepeat == css::BackgroundRepeat::Repeat ||
                              style.backgroundRepeat == css::BackgroundRepeat::RepeatY)
                                 ? SkTileMode::kRepeat
                                 : SkTileMode::kDecal;
    SkMatrix local = SkMatrix::Translate(x, y);
    local.preScale(drawWidth / imageWidth, drawHeight / imageHeight);
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setShader(image->makeShader(tileX, tileY, kImageSampling, &local));
    canvas.drawRect(clip.rect(), paint);
}

void Painter::paintBorders(SkCanvas& canvas, const ComputedStyle& style, const std::array<float, 4>& widths,
                           const SkRRect& outer, const SkRRect& inner) {
    if (!style.hasVisibleBorder()) {
        return;
    }
    const auto visible = [&](size_t side) {
        return widths[side] > 0.0f && !style.borderColor[side].isTransparent() &&
               style.borderStyle[side] != css::BorderStyle::None && style.borderStyle[side] != css::BorderStyle::Hidden;
    };
    // A side of width zero takes no part; one that only has no colour does, as a
    // gap in the ring.
    int first = -1;
    bool oneColor = true;
    bool oneStyle = true;
    bool oneWidth = true;
    for (size_t side = 0; side < 4; ++side) {
        if (widths[side] <= 0.0f) {
            oneWidth = false;
            continue;
        }
        if (first < 0) {
            first = static_cast<int>(side);
        }
        const auto reference = static_cast<size_t>(first);
        oneColor = oneColor && visible(side) && style.borderColor[side] == style.borderColor[reference];
        oneStyle = oneStyle && style.borderStyle[side] == style.borderStyle[reference];
        oneWidth = oneWidth && widths[side] == widths[reference];
    }
    if (first < 0) {
        return;
    }
    const auto reference = static_cast<size_t>(first);

    SkPaint paint;
    paint.setAntiAlias(true);
    if (oneColor) {
        paint.setColor(toSkColor(style.borderColor[reference]));
        const css::BorderStyle line = style.borderStyle[reference];
        const float width = widths[reference];
        if (oneStyle && oneWidth && (line == css::BorderStyle::Dashed || line == css::BorderStyle::Dotted)) {
            SkRRect middle = outer;
            middle.inset(width * 0.5f, width * 0.5f);
            const bool dotted = line == css::BorderStyle::Dotted;
            // Round caps of zero length are dots.
            const float dash[2] = {dotted ? 0.0f : width * 3.0f, dotted ? width * 2.0f : width * 2.0f};
            paint.setStyle(SkPaint::kStroke_Style);
            paint.setStrokeWidth(width);
            paint.setStrokeCap(dotted ? SkPaint::kRound_Cap : SkPaint::kButt_Cap);
            paint.setPathEffect(SkDashPathEffect::Make(SkSpan<const SkScalar>(dash, 2), 0.0f));
            canvas.drawPath(SkPath::RRect(middle), paint);
            return;
        }
        if (oneStyle && oneWidth && line == css::BorderStyle::Double && width >= 3.0f) {
            const float third = width / 3.0f;
            SkRRect outerGap = outer;
            outerGap.inset(third, third);
            SkRRect innerGap = outer;
            innerGap.inset(width - third, width - third);
            canvas.drawDRRect(outer, outerGap, paint);
            canvas.drawDRRect(innerGap, inner, paint);
            return;
        }
        // The ring between the two outlines is the border, whatever the widths
        // of its sides and however round its corners are.
        canvas.drawDRRect(outer, inner, paint);
        return;
    }

    // Sides of different colours meet on the line through the outer and the inner
    // corner. Each side is cut out of the ring with a polygon that follows those
    // lines until two of them meet. The four cover the whole box then, which takes in
    // round corners, and sides that end in a point: a triangle made of borders.
    const SkRect frame = outer.rect();
    const float across = widths[css::kLeft] + widths[css::kRight];
    const float down = widths[css::kTop] + widths[css::kBottom];
    const float reach = std::min(across > 0.0f ? frame.width() / across : std::numeric_limits<float>::max(),
                                 down > 0.0f ? frame.height() / down : std::numeric_limits<float>::max());
    const auto corner = [&](bool right, bool bottom) {
        const float horizontal = widths[right ? css::kRight : css::kLeft];
        const float vertical = widths[bottom ? css::kBottom : css::kTop];
        return SkPoint::Make(right ? frame.right() - horizontal * reach : frame.left() + horizontal * reach,
                             bottom ? frame.bottom() - vertical * reach : frame.top() + vertical * reach);
    };
    const SkPoint outerCorners[4] = {{frame.left(), frame.top()},
                                     {frame.right(), frame.top()},
                                     {frame.right(), frame.bottom()},
                                     {frame.left(), frame.bottom()}};
    const SkPoint innerCorners[4] = {corner(false, false), corner(true, false), corner(true, true),
                                     corner(false, true)};
    SkPathBuilder ring;
    ring.setFillType(SkPathFillType::kEvenOdd);
    ring.addRRect(outer);
    ring.addRRect(inner);
    SkAutoCanvasRestore restore(&canvas, true);
    canvas.clipPath(ring.detach(), true);
    for (size_t side = 0; side < 4; ++side) {
        if (!visible(side)) {
            continue;
        }
        const size_t next = (side + 1) % 4; // top, right, bottom, left: clockwise from the top left corner
        const SkPoint points[4] = {outerCorners[side], outerCorners[next], innerCorners[next], innerCorners[side]};
        paint.setColor(toSkColor(style.borderColor[side]));
        canvas.drawPath(SkPath::Polygon(SkSpan<const SkPoint>(points, 4), true), paint);
    }
}

void Painter::paintReplaced(SkCanvas& canvas, const LayoutBox& box) {
    static const Atom srcAttribute("src");
    const std::string* reference = box.owner().getAttribute(srcAttribute);
    const Rect content = box.contentBox();
    if (!reference || content.isEmpty()) {
        return;
    }
    const ImageSource source = findImage(document_, *reference);
    const sk_sp<SkImage>& image = source.image;
    if (!image) {
        return;
    }
    noteHostImage(canvas, source, toSkRect(content));
    const css::ObjectFit fit = box.style()->objectFit;
    float width = content.width;
    float height = content.height;
    if (fit != css::ObjectFit::Fill) {
        const float scaleX = content.width / static_cast<float>(image->width());
        const float scaleY = content.height / static_cast<float>(image->height());
        float scale = 1.0f;
        if (fit == css::ObjectFit::Cover) {
            scale = std::max(scaleX, scaleY);
        } else if (fit == css::ObjectFit::Contain) {
            scale = std::min(scaleX, scaleY);
        } else if (fit == css::ObjectFit::ScaleDown) {
            scale = std::min({1.0f, scaleX, scaleY});
        }
        width = static_cast<float>(image->width()) * scale;
        height = static_cast<float>(image->height()) * scale;
    }
    const bool overflows = width > content.width || height > content.height;
    const bool rounded = box.style()->hasBorderRadius();
    SkAutoCanvasRestore restore(&canvas, rounded || overflows);
    if (rounded) {
        canvas.clipRRect(paddingBoxRRect(box), true);
    }
    if (overflows) {
        canvas.clipRect(toSkRect(content), true);
    }
    canvas.drawImageRect(image,
                         SkRect::MakeXYWH(content.x + (content.width - width) * 0.5f,
                                          content.y + (content.height - height) * 0.5f, width, height),
                         kImageSampling);
}

void Painter::paintChildren(SkCanvas& canvas, LayoutBox& box, bool repaintText) {
    const auto paintChild = [&](LayoutBox& child) {
        if (child.isAnonymous()) {
            // Its style is the container's, and so is what makes it dirty.
            paintBoxAndDescendants(canvas, child, repaintText);
        } else if (!leavesTreeOrder(child)) {
            paintBoxAndDescendants(canvas, child);
        }
    };
    for (const std::unique_ptr<LayoutBox>& atomic : box.atomicInlines()) {
        paintChild(*atomic);
    }
    for (const std::unique_ptr<LayoutBox>& child : box.children()) {
        paintChild(*child);
    }
}

} // namespace xgu::paint
