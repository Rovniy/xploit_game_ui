#include "paint/Painter.h"

#include "core/HostTexture.h"
#include "core/Log.h"
#include "css/Blend.h"
#include "css/ComputedStyle.h"
#include "dom/Document.h"
#include "css/SelectorMatcher.h"
#include "dom/Element.h"
#include "dom/TextControl.h"
#include "layout/LayoutEngine.h"
#include "layout/Scrollbars.h"
#include "paint/BoxGeometry.h"
#include "paint/ImageCache.h"
#include "paint/KeptPicture.h"

#include <include/core/SkBBHFactory.h>
#include <include/core/SkBlurTypes.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkColor.h>
#include <include/core/SkColorFilter.h>
#include <include/core/SkImageFilter.h>
#include <include/core/SkMaskFilter.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPath.h>
#include <include/core/SkPathBuilder.h>
#include <include/core/SkPictureRecorder.h>
#include <include/core/SkSamplingOptions.h>
#include <include/core/SkTileMode.h>
#include <include/effects/SkDashPathEffect.h>
#include <include/effects/SkGradient.h>
#include <include/effects/SkImageFilters.h>
#include <include/utils/SkNoDrawCanvas.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <utility>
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

// A smaller one costs more to keep and to look up than to record again.
constexpr uint32_t kBoxesWorthAPicture = 2;
// From here on a picture gets an index, for the frames that redraw a part of it.
constexpr uint32_t kBoxesWorthAnIndex = 24;
// What a stacking context paints apart is kept in runs of this many, when there are
// enough of them.
constexpr size_t kBoxesInARun = 32;
constexpr size_t kBoxesWorthARun = 8;

// Whether a box would be recorded as it was the last time, wherever it is by now: the
// bit of its children stands for what is applied around it, as an opacity.
bool looksTheSame(const LayoutBox& box) {
    constexpr uint16_t kLooksDifferent = dom::kDirtyPaintSelf | dom::kDirtyPaintCanvas | dom::kDirtyPaintBelow;
    const dom::Element* element = box.element();
    return element && box.paintReach() && (element->dirtyBits() & kLooksDifferent) == 0;
}

// The text a box shows: that of its lines, or the part of them that an inline element has
// which is painted apart.
struct TextPart {
    const LayoutBox* text = nullptr;
    text::InlineContent* content = nullptr;
    int part = text::InlineContent::kText;
};

TextPart textPartOf(const LayoutBox& box) {
    TextPart result;
    result.text = box.textBox();
    result.content = result.text ? result.text->inlineContent() : nullptr;
    result.part = result.content ? result.content->partOf(box) : text::InlineContent::kText;
    return result;
}

// isVisible(), but an inline element may be hidden in a text that is not, and the other way
// round.
bool shows(const LayoutBox& box) {
    const TextPart shown = box.isAnonymous() ? textPartOf(box) : TextPart{};
    return shown.content && shown.content->hasInlineElements() ? shown.content->isVisible(shown.part) : isVisible(box);
}

bool hasBackground(const ComputedStyle& style) {
    return !style.backgroundColor.isTransparent() || style.hasBackgroundImage();
}

std::array<float, 4> borderWidths(const LayoutBox& box) {
    return {box.borderEdge(css::kTop), box.borderEdge(css::kRight), box.borderEdge(css::kBottom),
            box.borderEdge(css::kLeft)};
}

Rect fromDevice(const SkIRect& rect) {
    return Rect{static_cast<float>(rect.left()), static_cast<float>(rect.top()), static_cast<float>(rect.width()),
                static_cast<float>(rect.height())};
}

Rect fromSkRect(const SkRect& rect) { return Rect{rect.left(), rect.top(), rect.width(), rect.height()}; }

SkIRect toDevice(const Rect& rect) {
    return SkIRect::MakeXYWH(static_cast<int>(rect.x), static_cast<int>(rect.y), static_cast<int>(rect.width),
                             static_cast<int>(rect.height));
}

// Four rows for red, green, blue and alpha; the last column is a constant.
using ColorMatrix = std::array<float, 20>;

// From the colours as they are to those of `full`, which mixes the three channels.
ColorMatrix mixTowards(const std::array<float, 9>& full, float amount) {
    ColorMatrix result{};
    for (size_t row = 0; row < 3; ++row) {
        for (size_t column = 0; column < 3; ++column) {
            const float identity = row == column ? 1.0f : 0.0f;
            result[row * 5 + column] = identity + (full[row * 3 + column] - identity) * amount;
        }
    }
    result[18] = 1.0f;
    return result;
}

// Every channel on its own: factor * value + constant.
ColorMatrix scaleChannels(float factor, float constant, float alpha = 1.0f) {
    return {factor, 0, 0, 0, constant, 0, factor, 0, 0, constant, 0, 0, factor, 0, constant, 0, 0, 0, alpha, 0};
}

// The matrices of the Filter Effects specification.
ColorMatrix colorMatrix(const css::FilterOperation& operation) {
    constexpr std::array<float, 9> kGray = {0.2126f, 0.7152f, 0.0722f, 0.2126f, 0.7152f,
                                            0.0722f, 0.2126f, 0.7152f, 0.0722f};
    constexpr std::array<float, 9> kSepia = {0.393f, 0.769f, 0.189f, 0.349f, 0.686f, 0.168f, 0.272f, 0.534f, 0.131f};
    const float amount = operation.amount;
    switch (operation.kind) {
    case css::FilterKind::Brightness:
        return scaleChannels(amount, 0.0f);
    case css::FilterKind::Contrast:
        return scaleChannels(amount, 0.5f - 0.5f * amount);
    case css::FilterKind::Invert:
        return scaleChannels(1.0f - 2.0f * amount, amount);
    case css::FilterKind::Opacity:
        return scaleChannels(1.0f, 0.0f, amount);
    case css::FilterKind::Grayscale:
        return mixTowards(kGray, amount);
    case css::FilterKind::Saturate:
        return mixTowards(kGray, 1.0f - amount);
    case css::FilterKind::Sepia:
        return mixTowards(kSepia, amount);
    case css::FilterKind::HueRotate: {
        const float radians = amount * 3.14159265358979323846f / 180.0f;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        return mixTowards({0.213f + c * 0.787f - s * 0.213f, 0.715f - c * 0.715f - s * 0.715f,
                           0.072f - c * 0.072f + s * 0.928f, 0.213f - c * 0.213f + s * 0.143f,
                           0.715f + c * 0.285f + s * 0.140f, 0.072f - c * 0.072f - s * 0.283f,
                           0.213f - c * 0.213f - s * 0.787f, 0.715f - c * 0.715f + s * 0.715f,
                           0.072f + c * 0.928f + s * 0.072f},
                          1.0f);
    }
    case css::FilterKind::Blur:
    case css::FilterKind::DropShadow:
        break; // no colours to change
    }
    return scaleChannels(1.0f, 0.0f);
}

// One function after the other, the first one applied to `input` (null for what is
// drawn). Returns `input` when none of them changes anything.
sk_sp<SkImageFilter> makeFilter(const std::vector<css::FilterOperation>& operations,
                                sk_sp<SkImageFilter> input = nullptr) {
    for (const css::FilterOperation& operation : operations) {
        switch (operation.kind) {
        case css::FilterKind::Blur:
            if (operation.amount > 0.0f) {
                input = SkImageFilters::Blur(operation.amount, operation.amount, std::move(input));
            }
            break;
        case css::FilterKind::DropShadow:
            input = SkImageFilters::DropShadow(operation.offsetX, operation.offsetY, operation.amount,
                                               operation.amount, toSkColor(operation.color), std::move(input));
            break;
        default:
            input = SkImageFilters::ColorFilter(SkColorFilters::Matrix(colorMatrix(operation).data()),
                                                std::move(input));
            break;
        }
    }
    return input;
}

// A gradient that fills `frame`.
sk_sp<SkShader> gradientShader(const css::Gradient& gradient, const Rect& frame) {
    const bool linear = gradient.kind == css::GradientKind::Linear;
    const bool radial = gradient.kind == css::GradientKind::Radial;
    const auto offset = [&](size_t axis, float extent) {
        const css::Length& length = gradient.center[axis];
        return linear ? extent * 0.5f : css::resolveAgainst(length, extent, css::LengthContext{}, length.value);
    };
    const float x = offset(0, frame.width);
    const float y = offset(1, frame.height);
    const SkPoint centre = SkPoint::Make(frame.x + x, frame.y + y);
    // The CSS gradient line runs through the centre at `angle`, with 0deg
    // pointing up and growing clockwise, and is long enough that the corners
    // land exactly on its ends.
    const float radians = gradient.angleDegrees * 3.14159265358979323846f / 180.0f;
    const float dirX = std::sin(radians);
    const float dirY = -std::cos(radians);
    const float halfLength = (std::fabs(frame.width * dirX) + std::fabs(frame.height * dirY)) * 0.5f;
    // farthest-corner, which is what an unqualified radial-gradient means.
    const float radius = std::hypot(std::max(std::fabs(x), std::fabs(frame.width - x)),
                                    std::max(std::fabs(y), std::fabs(frame.height - y)));

    std::vector<float> positions = gradient.positions(linear ? halfLength * 2.0f : radius);
    std::vector<css::Color> stops;
    stops.reserve(gradient.stops.size());
    for (const css::GradientStop& stop : gradient.stops) {
        stops.push_back(stop.color);
    }
    if (radial && positions.front() < 0.0f) {
        // The circles start at the centre, with the colour that has been reached there.
        const auto inside = std::find_if(positions.begin(), positions.end(), [](float p) { return p > 0.0f; });
        const size_t next = static_cast<size_t>(inside - positions.begin());
        if (inside != positions.end()) {
            const float before = positions[next - 1];
            stops[next - 1] = css::blendColor(stops[next - 1], stops[next], -before / (*inside - before));
        }
        positions[next - 1] = 0.0f;
        positions.erase(positions.begin(), positions.begin() + static_cast<ptrdiff_t>(next - 1));
        stops.erase(stops.begin(), stops.begin() + static_cast<ptrdiff_t>(next - 1));
    }
    // Skia takes shares from 0 to 1, so a stop outside of them moves an end of the line.
    const bool movesEnds = linear || radial;
    const float start = movesEnds ? std::min(0.0f, positions.front()) : 0.0f;
    const float end = movesEnds ? std::max(1.0f, positions.back()) : 1.0f;
    std::vector<SkColor4f> colors;
    colors.reserve(stops.size());
    for (size_t i = 0; i < stops.size(); ++i) {
        colors.push_back(SkColor4f::FromColor(toSkColor(stops[i])));
        positions[i] = std::clamp((positions[i] - start) / (end - start), 0.0f, 1.0f);
    }

    SkGradient::Interpolation interpolation;
    interpolation.fInPremul = SkGradient::Interpolation::InPremul::kYes; // "transparent" is not black
    const SkGradient description(SkGradient::Colors(SkSpan<const SkColor4f>(colors),
                                                    SkSpan<const float>(positions), SkTileMode::kClamp),
                                 interpolation);
    if (radial) {
        return SkShaders::RadialGradient(centre, radius * end, description);
    }
    if (!linear) {
        // Skia starts on the right, CSS at the top. Both go clockwise.
        const SkMatrix turn = SkMatrix::RotateDeg(gradient.angleDegrees - 90.0f, centre);
        return SkShaders::SweepGradient(centre, description, &turn);
    }
    const float toStart = halfLength * (1.0f - 2.0f * start);
    const float toEnd = halfLength * (2.0f * end - 1.0f);
    const SkPoint ends[2] = {
        SkPoint::Make(centre.fX - dirX * toStart, centre.fY - dirY * toStart),
        SkPoint::Make(centre.fX + dirX * toEnd, centre.fY + dirY * toEnd),
    };
    return SkShaders::LinearGradient(ends, description);
}

void drawGradient(SkCanvas& canvas, const css::Gradient& gradient, const Rect& frame, const SkRRect& clip) {
    if (sk_sp<SkShader> shader = gradientShader(gradient, frame)) {
        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setShader(std::move(shader));
        canvas.drawRRect(clip, paint);
    }
}

// The image of a layer, and where its first copy goes.
struct PlacedImage {
    ImageSource source;
    SkRect target = SkRect::MakeEmpty();
    bool repeatsX = false;
    bool repeatsY = false;

    // The part of `area` that the copies of the image cover.
    SkRect covered(const SkRect& area) const {
        return SkRect::MakeLTRB(repeatsX ? area.left() : std::max(area.left(), target.left()),
                                repeatsY ? area.top() : std::max(area.top(), target.top()),
                                repeatsX ? area.right() : std::min(area.right(), target.right()),
                                repeatsY ? area.bottom() : std::min(area.bottom(), target.bottom()));
    }
    // Only meant for what is covered; the edges would fade out with a decal.
    sk_sp<SkShader> shader() const {
        const SkImage& image = *source.image;
        SkMatrix local = SkMatrix::Translate(target.x(), target.y());
        local.preScale(target.width() / static_cast<float>(image.width()),
                       target.height() / static_cast<float>(image.height()));
        return image.makeShader(repeatsX ? SkTileMode::kRepeat : SkTileMode::kClamp,
                                repeatsY ? SkTileMode::kRepeat : SkTileMode::kClamp, kImageSampling, &local);
    }
};

// Nothing when there is no image, or none of it is left to see.
std::optional<PlacedImage> placeImage(ImageSource source, const css::ImageLayer& layer,
                                      const css::LengthContext& context, const Rect& area) {
    if (!source.image) {
        return std::nullopt;
    }
    PlacedImage placed;
    placed.source = std::move(source);
    const float imageWidth = static_cast<float>(placed.source.image->width());
    const float imageHeight = static_cast<float>(placed.source.image->height());
    if (imageWidth <= 0.0f || imageHeight <= 0.0f) {
        return std::nullopt;
    }

    // background-size
    float drawWidth = imageWidth;
    float drawHeight = imageHeight;
    switch (layer.size.kind) {
    case css::BackgroundSizeKind::Cover:
    case css::BackgroundSizeKind::Contain: {
        const float scaleX = area.width / imageWidth;
        const float scaleY = area.height / imageHeight;
        const float scale = layer.size.kind == css::BackgroundSizeKind::Cover ? std::max(scaleX, scaleY)
                                                                              : std::min(scaleX, scaleY);
        drawWidth = imageWidth * scale;
        drawHeight = imageHeight * scale;
        break;
    }
    case css::BackgroundSizeKind::Explicit: {
        const css::Length& width = layer.size.width;
        const css::Length& height = layer.size.height;
        drawWidth = width.isRelative() ? css::resolveAgainst(width, area.width, context)
                                       : css::resolveLength(width, context, imageWidth);
        if (height.isAuto()) {
            drawHeight = drawWidth * imageHeight / imageWidth;
        } else {
            drawHeight = height.isRelative() ? css::resolveAgainst(height, area.height, context)
                                             : css::resolveLength(height, context, imageHeight);
        }
        break;
    }
    case css::BackgroundSizeKind::Auto:
        break;
    }
    if (drawWidth <= 0.0f || drawHeight <= 0.0f) {
        return std::nullopt;
    }

    // background-position
    const auto position = [&](size_t index, float extent, float imageExtent) {
        const css::Length& length = layer.position[index];
        if (length.isRelative()) {
            return css::resolveAgainst(length, extent - imageExtent, context);
        }
        return css::resolveLength(length, context, 0.0f);
    };
    placed.target = SkRect::MakeXYWH(area.x + position(0, area.width, drawWidth),
                                     area.y + position(1, area.height, drawHeight), drawWidth, drawHeight);

    using css::BackgroundRepeat;
    placed.repeatsX = layer.repeat == BackgroundRepeat::Repeat || layer.repeat == BackgroundRepeat::RepeatX;
    placed.repeatsY = layer.repeat == BackgroundRepeat::Repeat || layer.repeat == BackgroundRepeat::RepeatY;
    return placed;
}

} // namespace

Painter::Painter(dom::Document& document, layout::LayoutEngine& layout)
    : document_(document), layout_(layout), recorder_(std::make_unique<SkPictureRecorder>()),
      nowhere_(std::make_unique<SkNoDrawCanvas>(1, 1)) {}

Painter::~Painter() = default;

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
    damage_ = layout_.takeRemovedBounds();
    damageEverything_ = layout_.takeWholeTreeChanged() || fullDamage || rootCameOrWent;
    leavesOut_ = !damageEverything_;
    hostImages_.clear();
    backdrops_.clear();

    // The picture is replayed for each part of the damage, and the index lets a replay
    // skip what is outside of it.
    SkRTreeFactory index;
    SkPictureRecorder recorder;
    SkCanvas* canvas = recorder.beginRecording(SkRect::MakeIWH(widthPx, heightPx), &index);
    canvas->clear(SK_ColorTRANSPARENT);
    canvas->scale(dpr, dpr); // the tree below is in CSS pixels
    paintInto(*canvas);

    list.picture = recorder.finishRecordingAsPicture();
    keepPictures();
    list.backdrops = std::move(backdrops_);
    backdrops_.clear();
    const SkIRect whole = SkIRect::MakeWH(widthPx, heightPx);
    if (damageEverything_) {
        list.damage = whole;
    } else {
        render::DamageRegion visible;
        for (SkIRect rect : damage_.rects()) {
            rect.outset(1, 1); // absorbs the rounding of anti-aliased edges
            if (rect.intersect(whole)) {
                visible.add(rect);
            }
        }
        list.damage = list.withBackdrops(std::move(visible));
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
    recording_ = false;
    tracksOnly_ = false;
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
        leavesOut_ = false; // the former one paints its background itself now
    }
    space_ = {canvas.getTotalMatrix(), canvas.getDeviceClipBounds()};
    paintCanvasBackground(canvas);
    paintStackingContext(canvas, *root);
    canvasBackground_ = nullptr;
}

void Painter::paintStackingContext(SkCanvas& canvas, LayoutBox& box) {
    const ComputedStyle* style = box.style();
    if (!style || style->display == css::Display::None) {
        return;
    }

    const bool hasTransform = !box.isAnonymous() && !style->transform.identity;
    const bool hasOpacity = style->opacity < 1.0f;
    const bool hasClip = !style->clipPath.empty();
    const bool hasMask = !style->mask.empty();
    const bool wasInvisible = invisible_;
    const Inside around = std::exchange(inside_, {});
    // The box has its reach as if it had no filter and no transformation.
    const auto leave = [&](const sk_sp<SkImageFilter>& filter) {
        SkRect reach = toSkRect(box.painted().reach);
        if (filter && !reach.isEmpty()) {
            reach = filter->computeFastBounds(reach);
        }
        if (hasTransform) {
            reach = mapRect(transformMatrix(box), reach);
        }
        box.setPaintReach(fromSkRect(reach));
        inside_.reach = reach;
        inside_.join(around);
    };
    SkAutoCanvasRestore restore(&canvas, hasTransform || hasOpacity || hasClip || hasMask || !style->filter.empty());
    const SpaceScope spaceScope(*this);
    if (hasTransform) {
        const SkMatrix transform = transformMatrix(box);
        canvas.concat(transform);
        space_.matrix.preConcat(transform);
    }
    if (hasClip) {
        const SkPath outline = clipPathOutline(box);
        canvas.clipPath(outline, true);
        space_.narrow(outline.getBounds());
    }
    if (style->opacity <= 0.0f) {
        invisible_ = true;
    }
    if (invisible_) {
        const size_t firstOutline = outlines_.size();
        paintKept(canvas, box, true);
        outlines_.resize(firstOutline);
        invisible_ = wasInvisible;
        leave(makeFilter(style->filter));
        return;
    }

    if (!style->backdropFilter.empty() && isVisible(box)) {
        paintBackdrop(canvas, box);
    }
    // From the inside out: the filter, the mask, the opacity. The last two share a
    // layer, and without a mask so do the first and the last.
    if (hasMask) {
        const SkRRect area = borderBoxRRect(box);
        canvas.clipRRect(area, true);
        space_.narrow(area.getBounds());
        SkPaint group;
        group.setAlphaf(style->opacity);
        canvas.saveLayer(&area.rect(), &group);
    }
    const int masked = canvas.getSaveCount();
    sk_sp<SkImageFilter> filter = makeFilter(style->filter);
    if (filter) {
        if (hasOpacity && !hasMask) {
            filter = makeFilter({{css::FilterKind::Opacity, style->opacity}}, std::move(filter));
        }
        const SkRect bounds = subtreeBounds(box);
        SkPaint paint;
        paint.setImageFilter(filter);
        canvas.saveLayer(&bounds, &paint);
        filters_.push_back({filter, space_.matrix, space_.clip});
        // What the filter reads to fill the clip, which for a blur is more than that.
        space_.clip = filter->filterBounds(space_.clip, space_.matrix, SkImageFilter::kReverse_MapDirection);
        space_.narrow(bounds);
    } else if (hasOpacity && !hasMask) {
        // The layer has to hold everything inside: descendants overflow, and
        // shadows reach past the box.
        const SkRect bounds = subtreeBounds(box);
        canvas.saveLayerAlphaf(&bounds, style->opacity);
    }
    paintKept(canvas, box, true);
    if (filter) {
        filters_.pop_back();
    }
    leave(filter);
    if (hasMask) {
        canvas.restoreToCount(masked);
        SkPaint keep;
        keep.setBlendMode(SkBlendMode::kDstIn);
        canvas.saveLayer(nullptr, &keep);
        paintImageLayer(canvas, box, style->mask, box.borderBox(), SkRRect::MakeRect(toSkRect(box.borderBox())));
        canvas.restore();
    }
}

void Painter::paintInside(SkCanvas& canvas, LayoutBox& box, bool isContext) {
    const size_t firstOutline = outlines_.size();
    paintBoxAndDescendants(canvas, box, false, isContext);
    if (isContext) {
        paintOutlines(canvas, box, firstOutline);
    }
}

void Painter::paintKept(SkCanvas& canvas, LayoutBox& box, bool isContext) {
    // One that was no stacking context until now left what is stacked in it to the one
    // around.
    const bool looksAsBefore =
        leavesOut_ && !invisible_ && looksTheSame(box) && box.painted().isContext == isContext;
    KeptPicture* kept = box.keptPicture();
    if (kept && !looksAsBefore) {
        box.keepPicture(nullptr);
        kept = nullptr;
    }
    if (kept) {
        const bool stays = isWhereItWas(*kept) && (box.element()->dirtyBits() & dom::kDirtyPaintMask) == 0;
        if (drawKept(canvas, *kept, stays)) {
            inside_.join({toSkRect(box.painted().reach), box.wasOnSurface(), box.painted().boxes});
            return;
        }
        followKept(canvas, *kept, [&](SkCanvas& nowhere) { paintInside(nowhere, box, isContext); });
        if (!box.wasOnSurface()) {
            box.keepPicture(nullptr); // as leaveSurface() does
        }
        return;
    }
    // The second time that it looks the same, as many change in every frame. The boxes in
    // it get no picture of their own before one of them changes.
    if (!looksAsBefore || !isWorthKeeping(box.painted())) {
        paintInside(canvas, box, isContext);
        return;
    }
    const LayoutBox::Painted before = box.painted();
    std::unique_ptr<KeptPicture> picture =
        record(canvas, before, [&](SkCanvas& own) { paintInside(own, box, isContext); });
    if (!box.painted().leftOut) {
        box.keepPicture(std::move(picture));
    }
}

void Painter::paintRuns(SkCanvas& canvas, LayoutBox& context, std::span<const StackedBox> boxes, size_t& next) {
    if (boxes.size() < kBoxesWorthARun) {
        for (const StackedBox& stacked : boxes) {
            paintStacked(canvas, context, stacked);
        }
        return;
    }
    if (!context.keptRuns()) {
        context.keepRuns(std::make_unique<KeptRuns>());
    }
    std::vector<KeptRun>& runs = context.keptRuns()->runs;
    for (; !boxes.empty(); ++next) {
        if (next >= runs.size()) {
            runs.resize(next + 1);
        }
        const size_t count = std::min(boxes.size(), kBoxesInARun);
        paintRun(canvas, context, boxes.first(count), runs[next]);
        boxes = boxes.subspan(count);
    }
}

void Painter::paintRun(SkCanvas& canvas, const LayoutBox& context, std::span<const StackedBox> boxes, KeptRun& run) {
    const auto paintEach = [&](SkCanvas& target) {
        for (const StackedBox& stacked : boxes) {
            paintStacked(target, context, stacked);
        }
    };
    const bool lookAsBefore =
        leavesOut_ && !invisible_ && std::all_of(boxes.begin(), boxes.end(), [](const StackedBox& stacked) {
            return !stacked.damaged && !stacked.clipped && stacked.box->paintReach() &&
                   (stacked.box->owner().dirtyBits() & dom::kDirtyPaintMask) == 0;
        });
    if (run.picture && !(lookAsBefore && std::equal(boxes.begin(), boxes.end(), run.boxes.begin(), run.boxes.end(),
                                                    [](const StackedBox& stacked, const LayoutBox* kept) {
                                                        return stacked.box == kept;
                                                    }))) {
        run = {};
    }
    if (run.picture) {
        if (drawKept(canvas, *run.picture, isWhereItWas(*run.picture))) {
            inside_.join({toSkRect(run.painted.reach), true, run.painted.boxes});
            return;
        }
        const Inside around = std::exchange(inside_, {});
        followKept(canvas, *run.picture, paintEach);
        if (!inside_.onSurface) {
            run = {}; // they are left out one by one from now on
        }
        inside_.join(around);
        return;
    }
    Inside before;
    if (lookAsBefore) {
        for (const StackedBox& stacked : boxes) {
            const LayoutBox::Painted& painted = stacked.box->painted();
            before.join({toSkRect(*stacked.box->paintReach()), true, painted.boxes, painted.live, painted.leftOut});
        }
    }
    const LayoutBox::Painted painted{fromSkRect(before.reach), before.boxes, before.live, before.leftOut};
    if (!lookAsBefore || !isWorthKeeping(painted)) {
        paintEach(canvas);
        return;
    }
    const Inside around = std::exchange(inside_, {});
    std::unique_ptr<KeptPicture> picture = record(canvas, painted, paintEach);
    if (!inside_.leftOut) {
        run.picture = std::move(picture);
        run.painted = painted;
        run.boxes.clear();
        for (const StackedBox& stacked : boxes) {
            run.boxes.push_back(stacked.box);
        }
    }
    inside_.join(around);
}

bool Painter::isWhereItWas(const KeptPicture& kept) const {
    // A filter around may have changed what the boxes reach.
    return kept.matrix == space_.matrix && kept.clip == space_.clip && !damageSubtree_ && filters_.empty();
}

bool Painter::isWorthKeeping(const LayoutBox::Painted& painted) const {
    return !recording_ && !tracksOnly_ && !painted.live && !painted.leftOut && painted.boxes >= kBoxesWorthAPicture &&
           KeptPicture::totalBytes() < KeptPicture::budget();
}

bool Painter::drawKept(SkCanvas& canvas, const KeptPicture& kept, bool stays) {
    if (tracksOnly_) {
        return false;
    }
    canvas.drawPicture(kept.picture);
    pictures_.insert(pictures_.end(), kept.images.begin(), kept.images.end());
    outlines_.insert(outlines_.end(), kept.outlines.begin(), kept.outlines.end());
    if (recording_) {
        keptInside_ += kept.picture->approximateBytesUsed();
    }
    if (stays) {
        for (const render::HostImage& image : kept.hostImages) {
            addHostImage(image);
        }
    }
    return stays;
}

template <typename Paint>
void Painter::followKept(SkCanvas& canvas, KeptPicture& kept, const Paint& paint) {
    const bool around = std::exchange(tracksOnly_, true);
    kept.hostImages = hostImagesOf([&] { paint(around ? canvas : *nowhere_); });
    tracksOnly_ = around;
    kept.matrix = space_.matrix;
    kept.clip = space_.clip;
}

template <typename Paint>
std::unique_ptr<KeptPicture> Painter::record(SkCanvas& canvas, const LayoutBox::Painted& before, const Paint& paint) {
    const size_t firstOutline = outlines_.size();
    const size_t firstImage = pictures_.size();
    SkRTreeFactory index;
    recording_ = true;
    keptInside_ = 0;
    SkCanvas& own =
        *recorder_->beginRecording(toSkRect(before.reach), before.boxes >= kBoxesWorthAnIndex ? &index : nullptr);
    std::vector<render::HostImage> hostImages = hostImagesOf([&] { paint(own); });
    sk_sp<SkPicture> picture = recorder_->finishRecordingAsPicture();
    recording_ = false;
    canvas.drawPicture(picture);

    const size_t bytes = picture->approximateBytesUsed();
    auto kept = std::make_unique<KeptPicture>(std::move(picture), bytes - std::min(bytes, keptInside_));
    kept->outlines.assign(outlines_.begin() + static_cast<std::ptrdiff_t>(firstOutline), outlines_.end());
    kept->images.assign(pictures_.begin() + static_cast<std::ptrdiff_t>(firstImage), pictures_.end());
    std::sort(kept->images.begin(), kept->images.end(),
              [](const sk_sp<SkImage>& a, const sk_sp<SkImage>& b) { return a.get() < b.get(); });
    kept->images.erase(std::unique(kept->images.begin(), kept->images.end()), kept->images.end());
    kept->hostImages = std::move(hostImages);
    kept->matrix = space_.matrix;
    kept->clip = space_.clip;
    return kept;
}

void Painter::paintBackdrop(SkCanvas& canvas, const LayoutBox& box) {
    const ComputedStyle& style = *box.style();
    const SkRect border = toSkRect(box.borderBox());
    SkMatrix toLocal;
    if (!makeFilter(style.backdropFilter) || !space_.matrix.invert(&toLocal)) {
        return;
    }
    const SkIRect device = deviceBounds(border);
    // What an ancestor clips away, or is outside of the view, has no pixels to read.
    SkRect area = toLocal.mapRect(SkRect::Make(space_.clip));
    if (device.isEmpty() || !area.intersect(border)) {
        return;
    }
    SkAutoCanvasRestore restore(&canvas, true);
    canvas.clipRRect(borderBoxRRect(box), true);
    // The result takes the place of what was there, instead of covering it: the page
    // may be translucent here. A clip blends the two where the element is
    // translucent or masked itself.
    if (style.opacity < 1.0f) {
        canvas.clipShader(SkShaders::Color(SkColor4f{0.0f, 0.0f, 0.0f, style.opacity}, nullptr));
    }
    if (!style.mask.empty()) {
        sk_sp<SkShader> mask;
        if (style.mask.gradient.valid()) {
            mask = gradientShader(style.mask.gradient, box.borderBox());
        } else if (const auto placed =
                       placeImage(find(style.mask.image), style.mask, box.lengthContext(), box.borderBox())) {
            mask = placed->shader();
            noteImage(placed->source, border);
            if (const SkRect covered = placed->covered(border); !covered.isEmpty()) {
                canvas.clipRect(covered, true);
            } else {
                mask = nullptr;
            }
        }
        if (!mask) {
            return;
        }
        canvas.clipShader(std::move(mask));
    }
    // Mirrored at the edges, as in a browser: what is next to the element does not
    // show in it.
    const sk_sp<SkImageFilter> filter =
        makeFilter(style.backdropFilter, SkImageFilters::Crop(area, SkTileMode::kMirror, nullptr));
    SkPaint replace;
    replace.setBlendMode(SkBlendMode::kSrc);
    canvas.saveLayer(SkCanvas::SaveLayerRec(&area, &replace, filter.get(), 0));
    canvas.restore();
    backdrops_.push_back(device);
}

void Painter::Space::narrow(const SkRect& bounds) {
    // As Skia has it for a canvas without pixels.
    if (bounds.isEmpty() || !clip.intersect(mapRect(matrix, bounds).roundOut())) {
        clip.setEmpty();
    }
}

void Painter::enterContent(SkCanvas& canvas, const LayoutBox& box) {
    const SkRRect inner = paddingBoxRRect(box);
    canvas.clipRRect(inner, true);
    space_.narrow(inner.getBounds());
    // Scrolling is a translation of the content inside the clip, so nothing in it has
    // to know that the box scrolls.
    canvas.translate(-box.scrollLeft(), -box.scrollTop());
    space_.matrix.preTranslate(-box.scrollLeft(), -box.scrollTop());
}

void Painter::enterContent(SkCanvas& canvas, const LayoutBox& context, const LayoutBox* box) {
    if (!box || box == &context) {
        return;
    }
    enterContent(canvas, context, box->parent());
    if (!box->isAnonymous() && box->style()->clipsOverflow()) {
        enterContent(canvas, *box);
    }
}

void Painter::paintOutlines(SkCanvas& canvas, const LayoutBox& context, size_t first) {
    // Last in the stacking context, as CSS 2.1 Appendix E has it: no sibling that
    // follows covers the ring of a focused element. Each is drawn where its box
    // is, inside what clips and scrolls it.
    for (size_t i = first; i < outlines_.size(); ++i) {
        const LayoutBox& box = *outlines_[i];
        SkAutoCanvasRestore restore(&canvas, true);
        const SpaceScope spaceScope(*this);
        if (&box != &context) {
            if (!context.isAnonymous() && context.style()->clipsOverflow()) {
                enterContent(canvas, context);
            }
            enterContent(canvas, context, box.parent());
        }
        paintOutline(canvas, box);
    }
    outlines_.resize(first);
}

void Painter::paintStacked(SkCanvas& canvas, const LayoutBox& context, const StackedBox& stacked) {
    const Inside around = std::exchange(inside_, {});
    {
        SkAutoCanvasRestore restore(&canvas, stacked.clipped);
        const SpaceScope spaceScope(*this);
        if (stacked.clipped) {
            enterContent(canvas, context, stacked.box->parent());
        }
        const bool isContext = createsStackingContext(*stacked.box);
        if (!isOffSurface(*stacked.box, isContext)) {
            const bool wasDamagingSubtree = damageSubtree_;
            damageSubtree_ = damageSubtree_ || stacked.damaged;
            if (isContext) {
                paintStackingContext(canvas, *stacked.box);
            } else {
                paintKept(canvas, *stacked.box, false);
            }
            damageSubtree_ = wasDamagingSubtree;
        }
    }
    const LayoutBox* outermost = nullptr;
    for (const LayoutBox* box = stacked.box->parent(); stacked.clipped && box && box != &context;
         box = box->parent()) {
        if (!box->isAnonymous() && box->style()->clipsOverflow()) {
            outermost = box;
            if (!inside_.reach.isEmpty()) {
                inside_.reach = toSkRect(box->paddingBox());
            }
        }
    }
    if (outermost) {
        hideInside(*outermost);
    }
    inside_.join(around);
}

void Painter::hideInside(const LayoutBox& box) {
    // Hidden by the box itself, and so wherever the box is.
    if (inside_.leftOut && space_.clip.contains(mapRect(space_.matrix, toSkRect(box.paddingBox())).roundOut())) {
        inside_.leftOut = false;
    }
}

bool Painter::isOffSurface(LayoutBox& box, bool isContext) {
    const dom::Element* element = box.element();
    if (!leavesOut_ || !element || !box.paintReach() || (element->dirtyBits() & dom::kDirtyPaintMask) != 0) {
        return false;
    }
    const SkRect reach = toSkRect(*box.paintReach());
    // As trackDamage() decides whether a box shows.
    const bool staysHidden = invisible_ && !box.wasOnSurface();
    if (!staysHidden && !reach.isEmpty() && mapRect(space_.matrix, reach).roundOut().intersect(space_.clip)) {
        return false;
    }
    if (box.wasOnSurface()) {
        leaveSurface(box, isContext);
    }
    inside_.reach.join(reach);
    inside_.live = inside_.live || box.painted().live;
    inside_.leftOut = inside_.leftOut || (!staysHidden && !reach.isEmpty());
    return true;
}

void Painter::leaveSurface(LayoutBox& box, bool isContext) {
    if (!damageEverything_) {
        damage_.add(toDevice(box.lastPaintedBounds()));
    }
    box.markPainted(box.lastPaintedPosition(), Rect{});
    box.setOnSurface(false);
    box.keepPicture(nullptr); // or a long list would keep all that was ever scrolled by
    box.keepRuns(nullptr);
    const auto leave = [&](LayoutBox& child) {
        if (isContext || !leavesTreeOrder(child)) { // or the context decides about it
            leaveSurface(child, isContext);
        }
    };
    for (const std::unique_ptr<LayoutBox>& atomic : box.atomicInlines()) {
        leave(*atomic);
    }
    for (const std::unique_ptr<LayoutBox>& child : box.children()) {
        leave(*child);
    }
}

void Painter::paintBoxAndDescendants(SkCanvas& canvas, LayoutBox& box, bool repaint, bool isContext) {
    const ComputedStyle* style = box.style();
    if (!style || style->display == css::Display::None) {
        return;
    }
    // Before anything in here is painted, which answers the dirty bits it reads.
    const std::vector<StackedBox> stacked = isContext ? stackedBoxes(box) : std::vector<StackedBox>();

    const bool wasDamagingSubtree = damageSubtree_;
    SkRect drawnByScript = SkRect::MakeEmpty();
    if (dom::Element* element = box.element()) {
        const uint16_t dirty = element->dirtyBits();
        if (dirty & dom::kDirtyPaintCanvas) {
            drawnByScript = takeDrawnByScript(box);
        }
        repaint = repaint || (dirty & (dom::kDirtyPaintSelf | dom::kDirtyPaintChildren)) != 0;
        damageSubtree_ = damageSubtree_ || (dirty & dom::kDirtyPaintChildren) != 0;
        // Painting is what these bits were asking for, so they are answered now.
        element->clearDirty(dom::kDirtyPaintMask);
    } else if (const TextPart shown = textPartOf(box); shown.content) {
        // Inline elements have no box to look at their bits for them.
        shown.content->forEachInlineElementOf(shown.part, [&](dom::Element& inlineElement) {
            repaint = repaint || (inlineElement.dirtyBits() & (dom::kDirtyPaintSelf | dom::kDirtyPaintChildren)) != 0;
            // An image in a text without parts asks for itself.
            damageSubtree_ = damageSubtree_ || (box.kind() == BoxKind::InlineElement &&
                                                (inlineElement.dirtyBits() & dom::kDirtyPaintChildren) != 0);
            inlineElement.clearDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
        });
        if (box.kind() == BoxKind::InlineElement) {
            box.owner().clearDirty(dom::kDirtyPaintMask);
        }
    }
    if (box.takeRepaint()) {
        repaint = true;
    }
    if (&box == canvasBackground_ && (repaint || damageSubtree_)) {
        damageEverything_ = true; // it fills the view, wherever the box itself is
    }

    const Inside around = std::exchange(inside_, {});
    const SkRect painted = paintedBounds(box);
    const bool shows = trackDamage(box, invisible_ ? SkRect::MakeEmpty() : painted, repaint || damageSubtree_);
    inside_.leftOut = !shows && !invisible_ && !painted.isEmpty();
    bool showsTexture = box.painted().showsTexture;
    if (shows) {
        inside_.onSurface = true;
        inside_.boxes = 1;
        if (!damageEverything_ && !drawnByScript.isEmpty()) {
            damage_.add(deviceBounds(drawnByScript));
        }
        // Or it is drawn from a picture already, its outline too. A texture of the host is
        // asked for its place again.
        if (!tracksOnly_ || showsTexture) {
            const size_t noted = texturesNoted_;
            if (box.isAnonymous()) {
                paintInlineContent(canvas, box);
            } else {
                paintDecorations(canvas, box);
            }
            showsTexture = texturesNoted_ != noted;
        }
        if (!tracksOnly_ && !box.isAnonymous() && style->hasOutline() && isVisible(box)) {
            outlines_.push_back(&box);
        }
    }

    // overflow: hidden clips every descendant (including out-of-flow ones, a
    // documented deviation). An anonymous box borrows the style of its
    // container, which has clipped already.
    const bool clips = !box.isAnonymous() && style->clipsOverflow();
    {
        SkAutoCanvasRestore restore(&canvas, clips);
        const SpaceScope spaceScope(*this);
        if (clips) {
            enterContent(canvas, box);
        }
        const auto above =
            std::partition_point(stacked.begin(), stacked.end(), [](const StackedBox& each) { return each.order < 0; });
        const size_t below = static_cast<size_t>(above - stacked.begin());
        size_t run = 0;
        paintRuns(canvas, box, std::span(stacked).first(below), run);
        paintChildren(canvas, box, repaint);
        paintRuns(canvas, box, std::span(stacked).subspan(below), run);
        if (KeptRuns* kept = box.keptRuns()) {
            kept->runs.resize(run);
        }
    }
    if (clips && !invisible_ && !tracksOnly_ && isVisible(box)) {
        // The bars sit on top of the content and do not scroll with it.
        paintScrollbars(canvas, box);
    }
    damageSubtree_ = wasDamagingSubtree;

    SkRect reach = clips && !inside_.reach.isEmpty() ? toSkRect(box.paddingBox()) : inside_.reach;
    reach.join(painted);
    inside_.live = inside_.live || (box.kind() != BoxKind::InlineContext && !style->backdropFilter.empty());
    box.setPaintReach(fromSkRect(reach));
    if (clips) {
        hideInside(box);
    }
    box.setPainted({fromSkRect(reach), inside_.boxes, inside_.live, inside_.leftOut, isContext, showsTexture});
    box.setOnSurface(inside_.onSurface);
    inside_.reach = reach;
    inside_.join(around);
}

void Painter::paintScrollbars(SkCanvas& canvas, LayoutBox& box) {
    const layout::Scrollbars bars = layout::scrollbarsOf(box);
    if (!bars.vertical && !bars.horizontal) {
        return;
    }
    const ComputedStyle& style = *box.style();
    SkPaint thumb;
    thumb.setAntiAlias(true);
    thumb.setColor(style.scrollbarColorAuto ? SkColorSetARGB(0x80, 0xC0, 0xC8, 0xD4)
                                            : toSkColor(style.scrollbarThumbColor));
    // A thumb over the content, on a track when scrollbar-color names one, and no
    // buttons.
    const bool hasTrack = !style.scrollbarColorAuto && !style.scrollbarTrackColor.isTransparent();
    SkPaint track;
    track.setAntiAlias(true);
    track.setColor(toSkColor(style.scrollbarTrackColor));
    const auto draw = [&canvas](const layout::Rect& rect, const SkPaint& paint) {
        const float radius = std::min(rect.width, rect.height) * 0.5f;
        canvas.drawRoundRect(toSkRect(rect), radius, radius, paint);
    };
    for (const std::optional<layout::ScrollbarPart>* part : {&bars.vertical, &bars.horizontal}) {
        if (*part && hasTrack) {
            draw((*part)->track, track);
        }
    }
    for (const std::optional<layout::ScrollbarPart>* part : {&bars.vertical, &bars.horizontal}) {
        if (*part) {
            draw((*part)->thumb, thumb);
        }
    }
}

SkRect Painter::paintedBounds(const LayoutBox& box) const {
    const ComputedStyle* style = box.style();
    if (!style || !shows(box)) {
        return SkRect::MakeEmpty();
    }
    const SkRect border = toSkRect(box.borderBox());
    if (box.kind() == BoxKind::InlineElement) {
        const TextPart shown = textPartOf(box);
        SkRect bounds = shown.part < 0 ? SkRect::MakeEmpty()
                                       : toSkRect(shown.content->reachOfApart(static_cast<size_t>(shown.part)));
        bounds.offset(shown.text->borderBox().x, shown.text->borderBox().y);
        if (!style->backdropFilter.empty()) {
            bounds.join(border);
        }
        return bounds;
    }
    if (box.isAnonymous()) {
        const text::InlineContent* content = box.inlineContent();
        if (!content || content->empty() || content->paintsNothing()) {
            return SkRect::MakeEmpty();
        }
        const text::InlineContent::Outsets outsets = content->paintOutsets(box.borderBox().width, box.borderBox().height);
        return SkRect::MakeLTRB(border.left() - outsets.left, border.top() - outsets.top,
                                border.right() + outsets.right, border.bottom() + outsets.bottom);
    }

    const bool insetShadow = std::any_of(style->boxShadow.begin(), style->boxShadow.end(),
                                         [](const css::BoxShadow& shadow) { return shadow.inset; });
    SkRect bounds = SkRect::MakeEmpty();
    // The background that fills the view does not move or grow with its box; when it
    // changes, everything is redrawn.
    const bool background = hasBackground(*style) && &box != canvasBackground_;
    if (background || style->hasVisibleBorder() || insetShadow || !style->backdropFilter.empty() ||
        box.kind() == BoxKind::Replaced || box.scrollsHorizontally() || box.scrollsVertically()) {
        bounds = border;
    }
    for (const css::BoxShadow& shadow : style->boxShadow) {
        if (!shadow.inset && !shadow.color.isTransparent()) {
            // A blur of b fades out over b pixels on both sides of the edge, and
            // Skia draws the tail of it a little further.
            const float reach = shadow.spread + shadow.blur * 1.5f;
            bounds.join(border.makeOutset(reach, reach).makeOffset(shadow.offsetX, shadow.offsetY));
        }
    }
    if (style->hasOutline()) {
        const float reach = std::max(0.0f, style->outlineOffset + style->outlineWidth);
        bounds.join(border.makeOutset(reach, reach));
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
        SkRect bounds = subtreeBounds(child);
        if (child.kind() != BoxKind::InlineContext && !style->filter.empty() && !bounds.isEmpty()) {
            if (const sk_sp<SkImageFilter> filter = makeFilter(style->filter)) {
                bounds = filter->computeFastBounds(bounds);
            }
        }
        inside.join(child.isAnonymous() || style->transform.identity ? bounds
                                                                     : mapRect(transformMatrix(child), bounds));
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

SkIRect Painter::deviceBounds(const SkRect& area) const {
    // The matrix carries the device scale and every ancestor transform, so mapping
    // through it gives exactly where this lands.
    return visibleDeviceBounds(mapRect(space_.matrix, area));
}

SkIRect Painter::visibleDeviceBounds(const SkRect& mapped) const {
    SkIRect device = mapped.roundOut();
    if (!device.intersect(space_.clip)) {
        return SkIRect::MakeEmpty();
    }
    // A blur or a shadow takes it further, up to the clip around the filter.
    for (auto around = filters_.rbegin(); around != filters_.rend(); ++around) {
        device = around->filter->filterBounds(device, around->matrix, SkImageFilter::kForward_MapDirection);
        if (!device.intersect(around->clip)) {
            return SkIRect::MakeEmpty();
        }
    }
    return device;
}

bool Painter::trackDamage(LayoutBox& box, const SkRect& painted, bool repaint) {
    // The bounds are recorded even on a frame that redraws everything: without
    // that, the next frame would see every box as brand new and damage the whole
    // surface again.
    SkIRect device = SkIRect::MakeEmpty();
    SkRect mapped = SkRect::MakeEmpty();
    if (!painted.isEmpty()) {
        mapped = mapRect(space_.matrix, painted);
        device = visibleDeviceBounds(mapped);
    }

    // Compared before clipping: a box can move inside a clip it fills.
    const Rect position{mapped.left(), mapped.top(), mapped.width(), mapped.height()};
    const bool moved = !box.hasPaintedBefore() || !(position == box.lastPaintedPosition()) ||
                       !(fromDevice(device) == box.lastPaintedBounds());
    if (!damageEverything_ && (repaint || moved)) {
        if (box.hasPaintedBefore()) {
            // Both where it was and where it is now have to be redrawn.
            damage_.add(toDevice(box.lastPaintedBounds()));
        }
        damage_.add(device);
    }
    box.markPainted(position, fromDevice(device));
    return !device.isEmpty();
}

ImageSource Painter::find(const std::string& reference) {
    if (reference.empty()) {
        return {};
    }
    if (waitsForPictures_) {
        return findImage(document_, reference);
    }
    ImageSource source = findImageLater(document_, reference);
    if (source.pending) {
        missingPictures_.push_back(source.pending);
    }
    return source;
}

void Painter::noteImage(const ImageSource& source, const SkRect& area) {
    if (!source.texture) {
        pictures_.push_back(source.image);
        return;
    }
    ++texturesNoted_;
    const SkIRect device = deviceBounds(area);
    if (device.isEmpty()) {
        return;
    }
    addHostImage({source.texture, device});
}

void Painter::addHostImage(const render::HostImage& added) {
    const auto known = std::find_if(hostImages_.begin(), hostImages_.end(), [&added](const render::HostImage& image) {
        return image.texture == added.texture;
    });
    if (known != hostImages_.end()) {
        known->boundsPx.join(added.boundsPx);
    } else {
        hostImages_.push_back(added);
    }
}

template <typename Paint>
std::vector<render::HostImage> Painter::hostImagesOf(const Paint& paint) {
    std::vector<render::HostImage> around = std::exchange(hostImages_, {});
    paint();
    around.swap(hostImages_);
    for (const render::HostImage& image : around) {
        addHostImage(image);
    }
    return around;
}

void Painter::keepPictures() {
    heldPictures_.swap(pictures_);
    pictures_.clear();
    ImageCache& cache = ImageCache::instance();
    cache.dropUnused();
    if (warnedAboutPictures_ || cache.bytes() <= cache.budget()) {
        return;
    }
    // Other documents may share the cache, so this one counts its own.
    std::vector<const SkImage*> distinct;
    for (const sk_sp<SkImage>& picture : heldPictures_) {
        distinct.push_back(picture.get());
    }
    std::sort(distinct.begin(), distinct.end());
    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
    size_t bytes = 0;
    for (const SkImage* picture : distinct) {
        bytes += ImageCache::bytesOf(*picture);
    }
    if (bytes > cache.budget()) {
        constexpr double kMegabyte = 1024.0 * 1024.0;
        warnedAboutPictures_ = true;
        XGU_LOG_WARNING("image: the %zu pictures on the screen take %.0f MB decoded, more than the %.0f MB the engine "
                        "is meant to keep: make the files as large as they are shown",
                        distinct.size(), static_cast<double>(bytes) / kMegabyte,
                        static_cast<double>(cache.budget()) / kMegabyte);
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
    // says for the default background-origin. The last layer is at the bottom.
    for (size_t i = style.backgroundCount(); i-- > 0;) {
        paintImageLayer(canvas, box, style.backgroundLayer(i), area, inner);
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
    const TextPart shown = textPartOf(box);
    if (!shown.content || !shows(box)) {
        return;
    }
    const Rect& frame = shown.text->borderBox();
    if (shown.content->hasInlineElements()) {
        paintInlineDecorations(canvas, *shown.text, shown.part);
    }
    if (shown.text != &box) {
        shown.content->paint(&canvas, frame.x, frame.y, shown.part);
        return;
    }
    paintTextControl(canvas, box, *shown.content, frame, true);
    shown.content->paint(&canvas, frame.x, frame.y);
    paintTextControl(canvas, box, *shown.content, frame, false);
}

void Painter::paintInlineDecorations(SkCanvas& canvas, const LayoutBox& box, int part) {
    text::InlineContent& content = *box.inlineContent();
    const Rect& origin = box.borderBox();
    content.forEachInlineElementOf(part, [&](dom::Element& element) {
        const ComputedStyle* style = element.computedStyle();
        if (!style || style->visibility != css::Visibility::Visible ||
            (style->backgroundColor.isTransparent() && !style->hasBackgroundImage() && !style->hasVisibleBorder())) {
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
            for (size_t layer = style->backgroundCount(); layer-- > 0;) {
                if (const css::Gradient& gradient = style->backgroundLayer(layer).gradient; gradient.valid()) {
                    drawGradient(canvas, gradient, frame, inner);
                }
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

void Painter::paintImageLayer(SkCanvas& canvas, const LayoutBox& box, const css::ImageLayer& layer, const Rect& area,
                              const SkRRect& clip) {
    if (layer.gradient.valid()) {
        drawGradient(canvas, layer.gradient, area, clip);
    }
    const std::optional<PlacedImage> placed = placeImage(find(layer.image), layer, box.lengthContext(), area);
    if (!placed) {
        return;
    }
    SkAutoCanvasRestore restore(&canvas, true);
    canvas.clipRRect(clip, true);
    noteImage(placed->source, clip.rect());
    const SkRect covered = placed->covered(clip.rect());
    if (covered.isEmpty()) {
        return;
    }
    // One copy that reaches everywhere is not repeated, whatever the property says, and
    // most backgrounds do not say no-repeat. With a shader the colours of one edge would
    // run into the opposite one, and the software provider would be several times slower.
    // (`cover` may end a rounding error before the box does.)
    if (layer.repeat == css::BackgroundRepeat::NoRepeat || placed->target.makeOutset(0.01f, 0.01f).contains(covered)) {
        canvas.drawImageRect(placed->source.image, placed->target, kImageSampling);
        return;
    }
    // Tiling: a shader repeats the scaled image across the area.
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setShader(placed->shader());
    canvas.drawRect(covered, paint);
}

void Painter::paintBorders(SkCanvas& canvas, const ComputedStyle& style, const std::array<float, 4>& widths,
                           const SkRRect& outer, const SkRRect& inner) {
    if (style.hasVisibleBorder()) {
        paintRing(canvas, widths, style.borderStyle, style.borderColor, outer, inner);
    }
}

void Painter::paintOutline(SkCanvas& canvas, const LayoutBox& box) {
    const ComputedStyle& style = *box.style();
    const float width = style.outlineWidth;
    // Square corners stay square and round ones grow with the ring, as in a browser.
    SkRRect inner = borderBoxRRect(box);
    inner.outset(style.outlineOffset, style.outlineOffset);
    SkRRect outer = borderBoxRRect(box);
    outer.outset(style.outlineOffset + width, style.outlineOffset + width);
    if (outer.isEmpty()) {
        return;
    }
    const css::BorderStyle line = style.outlineStyle == css::BorderStyle::Auto ? css::BorderStyle::Solid
                                                                               : style.outlineStyle;
    std::array<css::BorderStyle, 4> styles;
    styles.fill(line);
    std::array<css::Color, 4> colors;
    colors.fill(style.outlineColor);
    paintRing(canvas, {width, width, width, width}, styles, colors, outer, inner);
}

void Painter::paintRing(SkCanvas& canvas, const std::array<float, 4>& widths,
                        const std::array<css::BorderStyle, 4>& styles, const std::array<css::Color, 4>& colors,
                        const SkRRect& outer, const SkRRect& inner) {
    const auto visible = [&](size_t side) {
        return widths[side] > 0.0f && !colors[side].isTransparent() && styles[side] != css::BorderStyle::None &&
               styles[side] != css::BorderStyle::Hidden;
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
        oneColor = oneColor && visible(side) && colors[side] == colors[reference];
        oneStyle = oneStyle && styles[side] == styles[reference];
        oneWidth = oneWidth && widths[side] == widths[reference];
    }
    if (first < 0) {
        return;
    }
    const auto reference = static_cast<size_t>(first);

    SkPaint paint;
    paint.setAntiAlias(true);
    if (oneColor) {
        paint.setColor(toSkColor(colors[reference]));
        const css::BorderStyle line = styles[reference];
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
        paint.setColor(toSkColor(colors[side]));
        canvas.drawPath(SkPath::Polygon(SkSpan<const SkPoint>(points, 4), true), paint);
    }
}

namespace {

// Where object-fit puts a picture of this size in the content box.
SkRect fittedRect(const LayoutBox& box, float imageWidth, float imageHeight) {
    const Rect content = box.contentBox();
    const css::ObjectFit fit = box.style()->objectFit;
    float width = content.width;
    float height = content.height;
    if (fit != css::ObjectFit::Fill) {
        const float scaleX = content.width / imageWidth;
        const float scaleY = content.height / imageHeight;
        float scale = 1.0f;
        if (fit == css::ObjectFit::Cover) {
            scale = std::max(scaleX, scaleY);
        } else if (fit == css::ObjectFit::Contain) {
            scale = std::min(scaleX, scaleY);
        } else if (fit == css::ObjectFit::ScaleDown) {
            scale = std::min({1.0f, scaleX, scaleY});
        }
        width = imageWidth * scale;
        height = imageHeight * scale;
    }
    return SkRect::MakeXYWH(content.x + (content.width - width) * 0.5f, content.y + (content.height - height) * 0.5f,
                            width, height);
}

} // namespace

SkRect Painter::takeDrawnByScript(const LayoutBox& box) const {
    dom::CanvasContext* context = box.owner().canvasContext();
    if (!context) {
        return SkRect::MakeEmpty();
    }
    // The bitmap is stretched to its box, which mixes each pixel with its neighbours.
    const SkIRect drawn = context->takeDrawn().makeOutset(1, 1);
    const dom::CanvasSize size = dom::canvasSize(box.owner());
    if (size.width <= 0 || size.height <= 0) {
        return SkRect::MakeEmpty();
    }
    const SkRect bitmap = SkRect::MakeIWH(size.width, size.height);
    SkRect shown = SkMatrix::RectToRectOrIdentity(bitmap, fittedRect(box, bitmap.width(), bitmap.height()))
                       .mapRect(SkRect::Make(drawn));
    return shown.intersect(toSkRect(box.contentBox())) ? shown : SkRect::MakeEmpty();
}

void Painter::paintReplaced(SkCanvas& canvas, const LayoutBox& box) {
    static const Atom srcAttribute("src");
    const Rect content = box.contentBox();
    if (content.isEmpty()) {
        return;
    }
    sk_sp<SkImage> image;
    SkSamplingOptions sampling = kImageSampling;
    if (box.owner().knownTag() == html::HtmlTag::Canvas) {
        // Drawn by a script into a bitmap without mipmaps, as in a browser.
        dom::CanvasContext* context = box.owner().canvasContext();
        image = context ? context->snapshot() : nullptr;
        sampling = SkSamplingOptions(SkFilterMode::kLinear);
    } else if (const std::string* reference = box.owner().getAttribute(srcAttribute)) {
        const ImageSource source = find(*reference);
        image = source.image;
        if (image) {
            noteImage(source, toSkRect(content));
        }
    }
    if (!image) {
        return;
    }
    const SkRect target = fittedRect(box, static_cast<float>(image->width()), static_cast<float>(image->height()));
    const bool overflows = target.width() > content.width || target.height() > content.height;
    const bool rounded = box.style()->hasBorderRadius();
    SkAutoCanvasRestore restore(&canvas, rounded || overflows);
    if (rounded) {
        canvas.clipRRect(paddingBoxRRect(box), true);
    }
    if (overflows) {
        canvas.clipRect(toSkRect(content), true);
    }
    canvas.drawImageRect(image, target, sampling);
}

void Painter::paintChildren(SkCanvas& canvas, LayoutBox& box, bool repaintText) {
    constexpr uint16_t kAsksForPaint = dom::kDirtyPaintSelf | dom::kDirtyPaintChildren;
    // The text of an element with display: contents is in here, but the element has no
    // box to look at its bits for it.
    const auto isOfAnother = [&box](const LayoutBox& child) {
        return child.isAnonymous() && !box.isAnonymous() && &child.owner() != &box.owner();
    };
    bool answered = false;
    const auto paintChild = [&](LayoutBox& child) {
        if (child.kind() == BoxKind::InlineElement) {
            return; // at its place in the stacking context
        }
        if (child.isAnonymous()) {
            // Its style is the container's, and so is what makes it dirty.
            const bool repaint = repaintText || (isOfAnother(child) && (child.owner().dirtyBits() & kAsksForPaint) != 0);
            answered = answered || (repaint && !repaintText);
            paintBoxAndDescendants(canvas, child, repaint);
        } else if (!leavesTreeOrder(child) && !isOffSurface(child, false)) {
            paintKept(canvas, child, false);
        }
    };
    for (const std::unique_ptr<LayoutBox>& atomic : box.atomicInlines()) {
        paintChild(*atomic);
    }
    for (const std::unique_ptr<LayoutBox>& child : box.children()) {
        paintChild(*child);
    }
    if (answered) {
        // Not before: one element may have several pieces of text in here.
        for (const std::unique_ptr<LayoutBox>& child : box.children()) {
            if (isOfAnother(*child)) {
                child->owner().clearDirty(kAsksForPaint);
            }
        }
    }
}

} // namespace xgu::paint
