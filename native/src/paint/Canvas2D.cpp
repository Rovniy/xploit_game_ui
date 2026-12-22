#include "paint/Canvas2D.h"

#include "core/Log.h"
#include "dom/Document.h"
#include "dom/Element.h"

#include <include/core/SkBlendMode.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkClipOp.h>
#include <include/core/SkColor.h>
#include <include/core/SkImageInfo.h>
#include <include/core/SkPathUtils.h>
#include <include/core/SkPixmap.h>
#include <include/core/SkRect.h>
#include <include/effects/SkDashPathEffect.h>
#include <include/effects/SkImageFilters.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace xgu::paint {
namespace {

float degrees(float radians) {
    return radians * 180.0f / std::numbers::pi_v<float>;
}

constexpr size_t kMaxMipmappedBytes = 64u * 1024u * 1024u;

struct CompositeInfo {
    std::string_view name;
    SkBlendMode mode;
};

constexpr std::array<CompositeInfo, 26> kComposites = {{
    {"source-over", SkBlendMode::kSrcOver},
    {"source-in", SkBlendMode::kSrcIn},
    {"source-out", SkBlendMode::kSrcOut},
    {"source-atop", SkBlendMode::kSrcATop},
    {"destination-over", SkBlendMode::kDstOver},
    {"destination-in", SkBlendMode::kDstIn},
    {"destination-out", SkBlendMode::kDstOut},
    {"destination-atop", SkBlendMode::kDstATop},
    {"lighter", SkBlendMode::kPlus},
    {"copy", SkBlendMode::kSrc},
    {"xor", SkBlendMode::kXor},
    {"multiply", SkBlendMode::kMultiply},
    {"screen", SkBlendMode::kScreen},
    {"overlay", SkBlendMode::kOverlay},
    {"darken", SkBlendMode::kDarken},
    {"lighten", SkBlendMode::kLighten},
    {"color-dodge", SkBlendMode::kColorDodge},
    {"color-burn", SkBlendMode::kColorBurn},
    {"hard-light", SkBlendMode::kHardLight},
    {"soft-light", SkBlendMode::kSoftLight},
    {"difference", SkBlendMode::kDifference},
    {"exclusion", SkBlendMode::kExclusion},
    {"hue", SkBlendMode::kHue},
    {"saturation", SkBlendMode::kSaturation},
    {"color", SkBlendMode::kColor},
    {"luminosity", SkBlendMode::kLuminosity},
}};

SkBlendMode blendOf(Canvas2D::Composite composite) {
    return kComposites[static_cast<size_t>(composite)].mode;
}

// These change the bitmap outside the shape too: there the source is
// transparent, and "source-in" makes the destination transparent as well.
bool touchesEverything(Canvas2D::Composite composite) {
    using C = Canvas2D::Composite;
    return composite == C::SourceIn || composite == C::SourceOut || composite == C::DestinationIn ||
           composite == C::DestinationAtop || composite == C::Copy;
}

SkPathFillType fillTypeOf(Canvas2D::FillRule rule) {
    return rule == Canvas2D::FillRule::EvenOdd ? SkPathFillType::kEvenOdd : SkPathFillType::kWinding;
}

} // namespace

std::optional<Canvas2D::Composite> Canvas2D::compositeFromName(std::string_view name) {
    for (size_t i = 0; i < kComposites.size(); ++i) {
        if (kComposites[i].name == name) {
            return static_cast<Composite>(i);
        }
    }
    return std::nullopt;
}

std::string_view Canvas2D::compositeName(Composite composite) {
    return kComposites[static_cast<size_t>(composite)].name;
}

Canvas2D::Canvas2D(dom::Element& canvas, RefPtr<MemoryAccount> memory)
    : element_(canvas), states_(1), charge_(std::move(memory)) {
    allocate(dom::canvasSize(canvas));
    charge();
}

Canvas2D::~Canvas2D() = default;

void Canvas2D::allocate(dom::CanvasSize size) {
    size_ = size;
    surface_ = nullptr;
    drawn_ = false;
    drawnArea_ = SkIRect::MakeEmpty();
    if (size.width <= 0 || size.height <= 0) {
        return;
    }
    if (size.width > kMaxSide || size.height > kMaxSide || int64_t{size.width} * size.height > kMaxArea) {
        if (!warnedTooLarge_) {
            warnedTooLarge_ = true;
            XGU_LOG_WARNING("<canvas> of %d by %d pixels is larger than the engine draws (%d on a side, %lld "
                            "pixels): it stays empty",
                            size.width, size.height, kMaxSide, static_cast<long long>(kMaxArea));
        }
        return;
    }
    surface_ = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(size.width, size.height));
    if (surface_) {
        surface_->getCanvas()->clear(SK_ColorTRANSPARENT);
    }
}

void Canvas2D::charge() {
    const size_t bitmap = surface_ ? surface_->imageInfo().computeMinByteSize() : 0;
    charge_.set(static_cast<int64_t>(bitmap + mipmappedBytes_));
}

void Canvas2D::changed(SkIRect area) {
    if (!area.intersect(SkIRect::MakeWH(size_.width, size_.height))) {
        return;
    }
    drawn_ = true;
    drawnArea_.join(area);
    element_.markDirty(dom::kDirtyPaintCanvas);
}

sk_sp<SkImage> Canvas2D::snapshot() {
    // Skia hands out the same image until the next drawing, which copies first.
    return surface_ && drawn_ ? surface_->makeImageSnapshot() : nullptr;
}

void Canvas2D::reset(dom::CanvasSize size) {
    const bool showed = drawn_;
    states_.assign(1, State());
    path_.clear();
    allocate(size);
    if (showed) {
        element_.markDirty(dom::kDirtyPaintSelf); // the picture it showed is gone
    }
    charge();
}

void Canvas2D::resetContext() {
    reset(size_);
}

// --- state ------------------------------------------------------------------

void Canvas2D::save() {
    states_.push_back(states_.back());
    if (surface_) {
        surface_->getCanvas()->save();
    }
}

void Canvas2D::restore() {
    if (states_.size() <= 1) {
        return;
    }
    states_.pop_back();
    if (surface_) {
        surface_->getCanvas()->restore();
    }
}

// --- transformations ----------------------------------------------------------

void Canvas2D::scale(float x, float y) {
    state().transform.preScale(x, y);
}

void Canvas2D::rotate(float radians) {
    state().transform.preRotate(degrees(radians));
}

void Canvas2D::translate(float x, float y) {
    state().transform.preTranslate(x, y);
}

void Canvas2D::transform(float a, float b, float c, float d, float e, float f) {
    state().transform.preConcat(SkMatrix::MakeAll(a, c, e, b, d, f, 0.0f, 0.0f, 1.0f));
}

void Canvas2D::setTransform(float a, float b, float c, float d, float e, float f) {
    state().transform = SkMatrix::MakeAll(a, c, e, b, d, f, 0.0f, 0.0f, 1.0f);
}

// --- drawing ------------------------------------------------------------------

SkPaint Canvas2D::paintFor(const Style& style) const {
    SkPaint paint;
    paint.setAntiAlias(true);
    if (style.pattern) {
        SkMatrix drawn = state().transform;
        drawn.preConcat(style.pattern->transform());
        paint.setShader(style.pattern->shader(sampling(drawn.getMinScale() < 1.0f)));
        paint.setAlphaf(state().globalAlpha);
        return paint;
    }
    if (style.gradient) {
        if (sk_sp<SkShader> shader = style.gradient->shader()) {
            paint.setShader(std::move(shader));
            paint.setAlphaf(state().globalAlpha);
        } else {
            paint.setColor(SK_ColorTRANSPARENT); // a gradient that paints nothing
        }
        return paint;
    }
    const css::Color color = style.color;
    paint.setColor(
        SkColorSetARGB(static_cast<U8CPU>(std::lround(color.a * state().globalAlpha)), color.r, color.g, color.b));
    return paint;
}

SkPaint Canvas2D::strokePaint() const {
    const State& current = state();
    SkPaint paint = paintFor(current.stroke);
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(current.lineWidth);
    paint.setStrokeMiter(current.miterLimit);
    paint.setStrokeCap(current.lineCap == LineCap::Round    ? SkPaint::kRound_Cap
                       : current.lineCap == LineCap::Square ? SkPaint::kSquare_Cap
                                                            : SkPaint::kButt_Cap);
    paint.setStrokeJoin(current.lineJoin == LineJoin::Round   ? SkPaint::kRound_Join
                        : current.lineJoin == LineJoin::Bevel ? SkPaint::kBevel_Join
                                                              : SkPaint::kMiter_Join);
    if (!current.lineDash.empty()) {
        paint.setPathEffect(SkDashPathEffect::Make(current.lineDash, current.lineDashOffset));
    }
    return paint;
}

SkIRect Canvas2D::pixelsOf(const SkRect& bounds, const SkPaint& paint) const {
    // Further away than any bitmap is large, but nothing that overflows when it is moved.
    constexpr int kFar = 1 << 24;
    const SkIRect everywhere = SkIRect::MakeLTRB(-kFar, -kFar, kFar, kFar);
    if (!paint.canComputeFastBounds()) {
        return everywhere;
    }
    SkRect outset; // by the width of a line and its corners
    const SkRect mapped = state().transform.mapRect(paint.computeFastBounds(bounds, &outset));
    if (!mapped.isFinite()) {
        return everywhere;
    }
    // A line thinner than a pixel is drawn as wide as one.
    SkIRect pixels = mapped.makeOutset(1.0f, 1.0f).roundOut();
    return pixels.intersect(everywhere) ? pixels : SkIRect::MakeEmpty();
}

template <typename Shape> void Canvas2D::draw(SkPaint paint, const SkRect& bounds, Shape&& shape) {
    if (!surface_) {
        return;
    }
    SkCanvas& canvas = *surface_->getCanvas();
    const State& current = state();
    const bool shadow = current.shadowColor.a > 0 &&
                        (current.shadowBlur > 0.0f || current.shadowOffsetX != 0.0f || current.shadowOffsetY != 0.0f);
    const bool everything = touchesEverything(current.composite);
    // The layer is made without the transformation: the offsets of a shadow are
    // in the pixels of the bitmap, whatever the transformation.
    canvas.resetMatrix();
    const SkIRect clip = canvas.getDeviceClipBounds();
    const SkIRect covered = pixelsOf(bounds, paint);
    SkIRect touched = covered;
    if (!shadow && !everything) {
        paint.setBlendMode(blendOf(current.composite));
        canvas.setMatrix(current.transform);
        shape(canvas, paint);
    } else {
        SkPaint layer;
        layer.setBlendMode(blendOf(current.composite));
        if (shadow) {
            const css::Color color = current.shadowColor;
            const float sigma = current.shadowBlur * 0.5f;
            sk_sp<SkImageFilter> filter = SkImageFilters::DropShadow(current.shadowOffsetX, current.shadowOffsetY, sigma,
                                                                     sigma, color.toArgb(), nullptr);
            touched = filter->filterBounds(covered, SkMatrix::I(), SkImageFilter::kForward_MapDirection);
            layer.setImageFilter(std::move(filter));
        }
        // No larger than the shape: a blur costs as much as the layer has pixels, and a
        // small shape is often drawn on a large bitmap.
        const SkRect needed = SkRect::Make(covered);
        canvas.saveLayer(everything ? nullptr : &needed, &layer);
        canvas.setMatrix(current.transform);
        shape(canvas, paint);
        canvas.restore();
    }
    if (everything) {
        touched = clip;
    }
    if (touched.intersect(clip)) {
        changed(touched);
    }
}

void Canvas2D::clearRect(float x, float y, float width, float height) {
    if (!surface_ || width == 0.0f || height == 0.0f) {
        return;
    }
    // Not through draw(): the shadow, the alpha and the composite operation do
    // not count, the transformation and the clip do.
    SkCanvas& canvas = *surface_->getCanvas();
    canvas.setMatrix(state().transform);
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setBlendMode(SkBlendMode::kClear);
    const SkRect rect = SkRect::MakeXYWH(x, y, width, height).makeSorted();
    canvas.drawRect(rect, paint);
    SkIRect touched = pixelsOf(rect, paint);
    if (touched.intersect(canvas.getDeviceClipBounds())) {
        changed(touched);
    }
}

void Canvas2D::fillRect(float x, float y, float width, float height) {
    if (width == 0.0f || height == 0.0f) {
        return;
    }
    const SkRect rect = SkRect::MakeXYWH(x, y, width, height).makeSorted();
    draw(paintFor(state().fill), rect, [&](SkCanvas& canvas, const SkPaint& paint) { canvas.drawRect(rect, paint); });
}

void Canvas2D::strokeRect(float x, float y, float width, float height) {
    // A rectangle without width or height strokes a line, as in a browser.
    SkPathBuilder outline;
    if (width == 0.0f && height == 0.0f) {
        return;
    }
    if (width == 0.0f || height == 0.0f) {
        outline.moveTo(x, y).lineTo(x + width, y + height);
    } else {
        outline.addRect(SkRect::MakeXYWH(x, y, width, height).makeSorted());
    }
    strokeUserPath(outline.detach());
}

// --- pixels -------------------------------------------------------------------

namespace {

// The part of a rectangle at (x, y) that lies on a bitmap of `size`; empty when
// none does.
SkIRect onBitmap(int64_t x, int64_t y, uint32_t width, uint32_t height, dom::CanvasSize size) {
    const int64_t left = std::max<int64_t>(x, 0);
    const int64_t top = std::max<int64_t>(y, 0);
    const int64_t right = std::min<int64_t>(x + width, size.width);
    const int64_t bottom = std::min<int64_t>(y + height, size.height);
    if (left >= right || top >= bottom) {
        return SkIRect::MakeEmpty();
    }
    return SkIRect::MakeLTRB(static_cast<int>(left), static_cast<int>(top), static_cast<int>(right),
                             static_cast<int>(bottom));
}

SkImageInfo unpremultipliedRgba(int width, int height) {
    return SkImageInfo::Make(width, height, kRGBA_8888_SkColorType, kUnpremul_SkAlphaType);
}

} // namespace

void Canvas2D::readPixels(int64_t x, int64_t y, uint32_t width, uint32_t height, uint8_t* rgba) const {
    const SkIRect part = onBitmap(x, y, width, height, size_);
    if (!surface_ || part.isEmpty()) {
        return;
    }
    const size_t rowBytes = size_t{width} * 4;
    uint8_t* first = rgba + static_cast<size_t>(part.top() - y) * rowBytes + static_cast<size_t>(part.left() - x) * 4;
    surface_->readPixels(unpremultipliedRgba(part.width(), part.height()), first, rowBytes, part.left(), part.top());
}

void Canvas2D::writePixels(const uint8_t* rgba, size_t rowBytes, uint32_t width, uint32_t height, int64_t x,
                           int64_t y) {
    const SkIRect part = onBitmap(x, y, width, height, size_);
    if (!surface_ || part.isEmpty()) {
        return;
    }
    const uint8_t* first =
        rgba + static_cast<size_t>(part.top() - y) * rowBytes + static_cast<size_t>(part.left() - x) * 4;
    surface_->writePixels(SkPixmap(unpremultipliedRgba(part.width(), part.height()), first, rowBytes), part.left(),
                          part.top());
    changed(part);
}

// --- text ---------------------------------------------------------------------

std::shared_ptr<const ShapedLine> Canvas2D::shapeText(std::string_view text) {
    // Every ASCII space is a space: a line has no breaks, as in a browser.
    std::string line(text);
    for (char& c : line) {
        if (c == '\t' || c == '\n' || c == '\f' || c == '\r') {
            c = ' ';
        }
    }
    const State& now = state();
    const TextSpacing spacing{now.letterSpacing.resolve(now.font.size), now.wordSpacing.resolve(now.font.size)};
    // The engine has no direction of CSS, so inherit is ltr.
    return shaper_.shape(element_.document()->fonts(), line, now.font, now.direction == Direction::Rtl, spacing);
}

float Canvas2D::textStart(float width) const {
    const bool rightToLeft = state().direction == Direction::Rtl;
    switch (state().textAlign) {
    case TextAlign::Start:
        return rightToLeft ? -width : 0.0f;
    case TextAlign::End:
        return rightToLeft ? 0.0f : -width;
    case TextAlign::Left:
        return 0.0f;
    case TextAlign::Right:
        return -width;
    case TextAlign::Center:
        return -width / 2.0f;
    }
    return 0.0f;
}

float Canvas2D::baselineHeight(const ShapedLine& line) const {
    switch (state().textBaseline) {
    case TextBaseline::Top:
        return line.emAscent;
    case TextBaseline::Hanging:
        return line.hanging;
    case TextBaseline::Middle:
        return (line.emAscent - line.emDescent) / 2.0f;
    case TextBaseline::Alphabetic:
        return 0.0f;
    case TextBaseline::Ideographic:
        return line.ideographic;
    case TextBaseline::Bottom:
        return -line.emDescent;
    }
    return 0.0f;
}

void Canvas2D::drawText(std::string_view text, float x, float y, std::optional<float> maxWidth, bool stroke) {
    if (!std::isfinite(x) || !std::isfinite(y) || (maxWidth && !(*maxWidth > 0.0f))) {
        return;
    }
    const std::shared_ptr<const ShapedLine> line = shapeText(text);
    if (!line->blob) {
        return;
    }
    const float squeeze = maxWidth && line->width > *maxWidth ? *maxWidth / line->width : 1.0f;
    const float start = textStart(line->width);
    const float lift = baselineHeight(*line);
    // The width of a stroke is squeezed with the letters, so these bounds are never too small.
    const SkRect letters = line->blob->bounds().makeOffset(start, 0.0f);
    const SkRect bounds = SkRect::MakeLTRB(letters.left() * squeeze, letters.top(), letters.right() * squeeze,
                                           letters.bottom())
                              .makeOffset(x, y + lift);
    draw(stroke ? strokePaint() : paintFor(state().fill), bounds, [&](SkCanvas& canvas, const SkPaint& paint) {
        canvas.save();
        canvas.translate(x, y + lift);
        canvas.scale(squeeze, 1.0f);
        canvas.drawTextBlob(line->blob, start, 0.0f, paint);
        canvas.restore();
    });
}

void Canvas2D::fillText(std::string_view text, float x, float y, std::optional<float> maxWidth) {
    drawText(text, x, y, maxWidth, false);
}

void Canvas2D::strokeText(std::string_view text, float x, float y, std::optional<float> maxWidth) {
    drawText(text, x, y, maxWidth, true);
}

Canvas2D::TextMetrics Canvas2D::measureText(std::string_view text) {
    const std::shared_ptr<const ShapedLine> line = shapeText(text);
    const float start = textStart(line->width);
    const float lift = baselineHeight(*line);
    // Ink that is not there, of spaces, is a point where the line starts.
    const SkRect ink = line->ink.isEmpty() ? SkRect::MakeEmpty() : line->ink;
    TextMetrics metrics;
    metrics.width = line->width;
    metrics.actualBoundingBoxLeft = -(start + ink.left());
    metrics.actualBoundingBoxRight = start + ink.right();
    metrics.actualBoundingBoxAscent = -ink.top() - lift;
    metrics.actualBoundingBoxDescent = ink.bottom() + lift;
    metrics.fontBoundingBoxAscent = line->ascent - lift;
    metrics.fontBoundingBoxDescent = line->descent + lift;
    metrics.emHeightAscent = line->emAscent - lift;
    metrics.emHeightDescent = line->emDescent + lift;
    metrics.hangingBaseline = line->hanging - lift;
    metrics.alphabeticBaseline = -lift;
    metrics.ideographicBaseline = line->ideographic - lift;
    return metrics;
}

// --- pictures -----------------------------------------------------------------

SkSamplingOptions Canvas2D::sampling(bool shrinks) const {
    if (!state().imageSmoothingEnabled) {
        return SkSamplingOptions(SkFilterMode::kNearest);
    }
    switch (state().imageSmoothingQuality) {
    case Smoothing::Low:
        return SkSamplingOptions(SkFilterMode::kLinear);
    case Smoothing::Medium:
        return SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear);
    case Smoothing::High:
        // A cubic filter takes no mipmaps, so it would shimmer when shrinking.
        return shrinks ? SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear)
                       : SkSamplingOptions(SkCubicResampler::Mitchell());
    }
    return SkSamplingOptions(SkFilterMode::kLinear);
}

void Canvas2D::drawImage(const sk_sp<SkImage>& image, SkRect source, SkRect destination) {
    source.sort();
    destination.sort();
    if (!image || source.isEmpty() || destination.isEmpty()) {
        return;
    }
    SkRect inside = source;
    if (!inside.intersect(SkRect::MakeIWH(image->width(), image->height()))) {
        return;
    }
    const float scaleX = destination.width() / source.width();
    const float scaleY = destination.height() / source.height();
    destination = SkRect::MakeLTRB(destination.left() + (inside.left() - source.left()) * scaleX,
                                   destination.top() + (inside.top() - source.top()) * scaleY,
                                   destination.right() - (source.right() - inside.right()) * scaleX,
                                   destination.bottom() - (source.bottom() - inside.bottom()) * scaleY);
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setAlphaf(state().globalAlpha);
    SkMatrix drawn = state().transform;
    drawn.preScale(scaleX, scaleY);
    const SkSamplingOptions options = sampling(drawn.getMinScale() < 1.0f);
    const sk_sp<SkImage> shown = options.mipmap == SkMipmapMode::kNone ? image : withMipmaps(image);
    // Strict: a sprite of a sheet takes nothing of its neighbours. Skia samples
    // a part without mipmaps, so the whole picture is drawn as fast.
    const bool whole = inside == SkRect::MakeIWH(image->width(), image->height());
    const SkCanvas::SrcRectConstraint constraint =
        whole ? SkCanvas::kFast_SrcRectConstraint : SkCanvas::kStrict_SrcRectConstraint;
    draw(paint, destination, [&](SkCanvas& canvas, const SkPaint& with) {
        canvas.drawImageRect(shown, inside, destination, options, &with, constraint);
    });
}

sk_sp<SkImage> Canvas2D::withMipmaps(const sk_sp<SkImage>& image) {
    if (image->hasMipmaps()) {
        return image;
    }
    // Skia makes none of its own for a picture in memory. A canvas drawn on gets
    // a new id each time, so the map is emptied before it grows without end, or
    // holds more than a few large ones.
    if (const auto found = mipmapped_.find(image->uniqueID()); found != mipmapped_.end()) {
        return found->second;
    }
    const size_t bytes = image->imageInfo().computeMinByteSize() / 3 * 4;
    if (mipmapped_.size() >= 32 || mipmappedBytes_ + bytes > kMaxMipmappedBytes) {
        mipmapped_.clear();
        mipmappedBytes_ = 0;
    }
    sk_sp<SkImage> made = image->withDefaultMipmaps();
    if (!made) {
        return image;
    }
    mipmapped_.emplace(image->uniqueID(), made);
    mipmappedBytes_ += bytes;
    charge();
    return made;
}

// --- paths ------------------------------------------------------------------

void Canvas2D::fillUserPath(SkPath path, FillRule rule) {
    path.setFillType(fillTypeOf(rule));
    draw(paintFor(state().fill), path.getBounds(),
         [&](SkCanvas& canvas, const SkPaint& paint) { canvas.drawPath(path, paint); });
}

void Canvas2D::strokeUserPath(const SkPath& path) {
    // The width of the line and the dashes are in the units of the page.
    draw(strokePaint(), path.getBounds(),
         [&](SkCanvas& canvas, const SkPaint& paint) { canvas.drawPath(path, paint); });
}

void Canvas2D::fill(FillRule rule) {
    // Back where the page draws, so that a gradient lies where it was given.
    const std::optional<SkMatrix> inverse = state().transform.invert();
    if (inverse && !path_.isEmpty()) {
        fillUserPath(path_.snapshot(&*inverse), rule);
    }
}

void Canvas2D::fill(const Path2D& path, FillRule rule) {
    if (!path.path.isEmpty()) {
        fillUserPath(path.path.snapshot(), rule);
    }
}

void Canvas2D::stroke() {
    const std::optional<SkMatrix> inverse = state().transform.invert();
    if (inverse && !path_.isEmpty()) {
        strokeUserPath(path_.snapshot(&*inverse));
    }
}

void Canvas2D::stroke(const Path2D& path) {
    if (!path.path.isEmpty()) {
        strokeUserPath(path.path.snapshot());
    }
}

void Canvas2D::clipDevicePath(SkPath path, FillRule rule) {
    if (!surface_) {
        return;
    }
    path.setFillType(fillTypeOf(rule));
    SkCanvas& canvas = *surface_->getCanvas();
    canvas.resetMatrix();
    canvas.clipPath(path, SkClipOp::kIntersect, true);
}

void Canvas2D::clip(FillRule rule) {
    clipDevicePath(path_.snapshot(), rule);
}

void Canvas2D::clip(const Path2D& path, FillRule rule) {
    clipDevicePath(path.path.snapshot(&state().transform), rule);
}

bool Canvas2D::isPointInPath(float x, float y, FillRule rule) const {
    SkPath path = path_.snapshot();
    path.setFillType(fillTypeOf(rule));
    return path.contains(x, y);
}

bool Canvas2D::isPointInPath(const Path2D& path, float x, float y, FillRule rule) const {
    SkPath placed = path.path.snapshot(&state().transform);
    placed.setFillType(fillTypeOf(rule));
    return placed.contains(x, y);
}

bool Canvas2D::userStrokeContains(const SkPath& path, float x, float y) const {
    const std::optional<SkMatrix> inverse = state().transform.invert();
    if (!inverse || path.isEmpty()) {
        return false;
    }
    const SkPath outline = skpathutils::FillPathWithPaint(path, strokePaint());
    return outline.contains(inverse->mapPoint({x, y}));
}

bool Canvas2D::isPointInStroke(float x, float y) const {
    const std::optional<SkMatrix> inverse = state().transform.invert();
    return inverse && userStrokeContains(path_.snapshot(&*inverse), x, y);
}

bool Canvas2D::isPointInStroke(const Path2D& path, float x, float y) const {
    return userStrokeContains(path.path.snapshot(), x, y);
}

} // namespace xgu::paint
