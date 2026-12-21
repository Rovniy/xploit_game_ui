#include "paint/Canvas2D.h"

#include "core/Log.h"
#include "dom/Element.h"

#include <include/core/SkBlendMode.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkClipOp.h>
#include <include/core/SkColor.h>
#include <include/core/SkImageInfo.h>
#include <include/core/SkPathUtils.h>
#include <include/core/SkRect.h>
#include <include/effects/SkDashPathEffect.h>
#include <include/effects/SkImageFilters.h>

#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace xgu::paint {
namespace {

constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;

float degrees(float radians) {
    return radians * 180.0f / std::numbers::pi_v<float>;
}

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

// The end angle of an arc as the spec draws it from `start`, which is already
// in [0, 2π). A sweep of 2π or more is the whole ellipse.
float adjustedEnd(float start, float end, bool counterclockwise) {
    if (!counterclockwise && end - start >= kTwoPi) {
        return start + kTwoPi;
    }
    if (counterclockwise && start - end >= kTwoPi) {
        return start - kTwoPi;
    }
    if (!counterclockwise && start > end) {
        return start + (kTwoPi - std::fmod(start - end, kTwoPi));
    }
    if (counterclockwise && start < end) {
        return start - (kTwoPi - std::fmod(end - start, kTwoPi));
    }
    return end;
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

Canvas2D::Canvas2D(dom::Element& canvas) : element_(canvas), states_(1) {
    allocate(dom::canvasSize(canvas));
}

Canvas2D::~Canvas2D() = default;

void Canvas2D::allocate(dom::CanvasSize size) {
    size_ = size;
    surface_ = nullptr;
    drawn_ = false;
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

void Canvas2D::changed() {
    drawn_ = true;
    element_.markDirty(dom::kDirtyPaintSelf);
}

sk_sp<SkImage> Canvas2D::snapshot() {
    // Skia hands out the same image until the next drawing, which copies first.
    return surface_ && drawn_ ? surface_->makeImageSnapshot() : nullptr;
}

void Canvas2D::reset(dom::CanvasSize size) {
    const bool showed = drawn_;
    states_.assign(1, State());
    path_.reset();
    closed_ = false;
    allocate(size);
    if (showed) {
        element_.markDirty(dom::kDirtyPaintSelf); // the picture it showed is gone
    }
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

template <typename Shape> void Canvas2D::draw(SkPaint paint, Shape&& shape) {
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
            layer.setImageFilter(SkImageFilters::DropShadow(current.shadowOffsetX, current.shadowOffsetY, sigma, sigma,
                                                            color.toArgb(), nullptr));
        }
        canvas.saveLayer(nullptr, &layer);
        canvas.setMatrix(current.transform);
        shape(canvas, paint);
        canvas.restore();
    }
    changed();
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
    canvas.drawRect(SkRect::MakeXYWH(x, y, width, height).makeSorted(), paint);
    changed();
}

void Canvas2D::fillRect(float x, float y, float width, float height) {
    if (width == 0.0f || height == 0.0f) {
        return;
    }
    const SkRect rect = SkRect::MakeXYWH(x, y, width, height).makeSorted();
    draw(paintFor(state().fill), [&](SkCanvas& canvas, const SkPaint& paint) { canvas.drawRect(rect, paint); });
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
    const SkPath path = outline.detach();
    draw(strokePaint(), [&](SkCanvas& canvas, const SkPaint& paint) { canvas.drawPath(path, paint); });
}

// --- the current path ---------------------------------------------------------

void Canvas2D::beginPath() {
    path_.reset();
    closed_ = false;
}

void Canvas2D::closePath() {
    if (!path_.isEmpty()) {
        path_.close();
        closed_ = true;
    }
}

std::optional<SkPoint> Canvas2D::currentPoint() const {
    if (path_.isEmpty()) {
        return std::nullopt;
    }
    return closed_ ? std::optional<SkPoint>(subpathStart_) : path_.getLastPt();
}

void Canvas2D::moveTo(float x, float y) {
    const SkPoint point = state().transform.mapPoint({x, y});
    path_.moveTo(point);
    subpathStart_ = point;
    closed_ = false;
}

// "Ensure there is a subpath for (x, y)": a path without one starts at the point.
bool Canvas2D::ensureSubpath(float x, float y) {
    if (!path_.isEmpty()) {
        if (closed_) {
            // What comes after closePath() starts at the start of that subpath.
            path_.moveTo(subpathStart_);
            closed_ = false;
        }
        return false;
    }
    moveTo(x, y);
    return true;
}

void Canvas2D::lineTo(float x, float y) {
    ensureSubpath(x, y);
    path_.lineTo(state().transform.mapPoint({x, y}));
}

void Canvas2D::quadraticCurveTo(float cpx, float cpy, float x, float y) {
    ensureSubpath(cpx, cpy);
    const SkMatrix& matrix = state().transform;
    path_.quadTo(matrix.mapPoint({cpx, cpy}), matrix.mapPoint({x, y}));
}

void Canvas2D::bezierCurveTo(float cp1x, float cp1y, float cp2x, float cp2y, float x, float y) {
    ensureSubpath(cp1x, cp1y);
    const SkMatrix& matrix = state().transform;
    path_.cubicTo(matrix.mapPoint({cp1x, cp1y}), matrix.mapPoint({cp2x, cp2y}), matrix.mapPoint({x, y}));
}

void Canvas2D::extend(const SkPath& user, const SkMatrix& matrix) {
    const bool wasEmpty = path_.isEmpty();
    if (closed_) {
        path_.moveTo(subpathStart_);
        closed_ = false;
    }
    path_.addPath(user, matrix, SkPath::kExtend_AddPathMode);
    if (wasEmpty && user.countPoints() > 0) {
        subpathStart_ = matrix.mapPoint(user.points()[0]);
    }
}

bool Canvas2D::arcTo(float x1, float y1, float x2, float y2, float radius) {
    if (radius < 0.0f) {
        return false;
    }
    if (ensureSubpath(x1, y1)) {
        return true;
    }
    const SkMatrix& matrix = state().transform;
    const std::optional<SkMatrix> inverse = matrix.invert();
    const std::optional<SkPoint> last = currentPoint();
    if (!inverse || !last) {
        path_.lineTo(matrix.mapPoint({x1, y1}));
        return true;
    }
    // Made where the user draws: the radius is in those units.
    SkPathBuilder user;
    user.moveTo(inverse->mapPoint(*last));
    user.arcTo({x1, y1}, {x2, y2}, radius);
    extend(user.detach(), matrix);
    return true;
}

void Canvas2D::rect(float x, float y, float width, float height) {
    const SkMatrix& matrix = state().transform;
    path_.moveTo(matrix.mapPoint({x, y}));
    path_.lineTo(matrix.mapPoint({x + width, y}));
    path_.lineTo(matrix.mapPoint({x + width, y + height}));
    path_.lineTo(matrix.mapPoint({x, y + height}));
    path_.close();
    subpathStart_ = matrix.mapPoint({x, y});
    closed_ = true;
}

bool Canvas2D::arc(float x, float y, float radius, float startAngle, float endAngle, bool counterclockwise) {
    return ellipse(x, y, radius, radius, 0.0f, startAngle, endAngle, counterclockwise);
}

bool Canvas2D::ellipse(float x, float y, float radiusX, float radiusY, float rotation, float startAngle, float endAngle,
                       bool counterclockwise) {
    if (radiusX < 0.0f || radiusY < 0.0f) {
        return false;
    }
    // Start in [0, 2π), and the end moved with it.
    float start = std::fmod(startAngle, kTwoPi);
    if (start < 0.0f) {
        start += kTwoPi;
        if (start >= kTwoPi) {
            start -= kTwoPi;
        }
    }
    const float end = adjustedEnd(start, endAngle + (start - startAngle), counterclockwise);
    const float sweep = end - start;
    const SkRect oval = SkRect::MakeLTRB(-radiusX, -radiusY, radiusX, radiusY);
    SkPathBuilder user;
    if (std::fabs(sweep) >= kTwoPi - 1e-6f) {
        // Skia draws nothing for a sweep of 360 degrees: two halves.
        const float half = sweep > 0.0f ? 180.0f : -180.0f;
        user.arcTo(oval, degrees(start), half, true);
        user.arcTo(oval, degrees(start) + half, half, false);
    } else {
        user.arcTo(oval, degrees(start), degrees(sweep), true);
    }
    SkMatrix matrix = state().transform;
    matrix.preTranslate(x, y);
    matrix.preRotate(degrees(rotation));
    extend(user.detach(), matrix);
    return true;
}

void Canvas2D::fill(FillRule rule) {
    const std::optional<SkMatrix> inverse = state().transform.invert();
    if (!inverse || path_.isEmpty()) {
        return;
    }
    // Back where the user draws, so that a gradient lies where it was given.
    SkPath path = path_.snapshot(&*inverse);
    path.setFillType(fillTypeOf(rule));
    draw(paintFor(state().fill), [&](SkCanvas& canvas, const SkPaint& paint) { canvas.drawPath(path, paint); });
}

void Canvas2D::stroke() {
    const std::optional<SkMatrix> inverse = state().transform.invert();
    if (!inverse || path_.isEmpty()) {
        return;
    }
    // The width of the line and the dashes are in the units of the user.
    const SkPath path = path_.snapshot(&*inverse);
    draw(strokePaint(), [&](SkCanvas& canvas, const SkPaint& paint) { canvas.drawPath(path, paint); });
}

void Canvas2D::clip(FillRule rule) {
    if (!surface_) {
        return;
    }
    SkPath path = path_.snapshot();
    path.setFillType(fillTypeOf(rule));
    SkCanvas& canvas = *surface_->getCanvas();
    canvas.resetMatrix();
    canvas.clipPath(path, SkClipOp::kIntersect, true);
}

bool Canvas2D::isPointInPath(float x, float y, FillRule rule) const {
    SkPath path = path_.snapshot();
    path.setFillType(fillTypeOf(rule));
    return path.contains(x, y);
}

bool Canvas2D::isPointInStroke(float x, float y) const {
    const std::optional<SkMatrix> inverse = state().transform.invert();
    if (!inverse || path_.isEmpty()) {
        return false;
    }
    const SkPath outline = skpathutils::FillPathWithPaint(path_.snapshot(&*inverse), strokePaint());
    return outline.contains(inverse->mapPoint({x, y}));
}

} // namespace xgu::paint
