#include "paint/CanvasPath.h"

#include <include/core/SkPathTypes.h>
#include <include/core/SkRRect.h>
#include <include/core/SkRect.h>

#include <cmath>
#include <numbers>
#include <utility>

namespace xgu::paint {
namespace {

constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;

float degrees(float radians) {
    return radians * 180.0f / std::numbers::pi_v<float>;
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

void CanvasPath::clear() {
    path_.reset();
    closed_ = false;
}

void CanvasPath::closePath() {
    if (!path_.isEmpty()) {
        path_.close();
        closed_ = true;
    }
}

std::optional<SkPoint> CanvasPath::currentPoint() const {
    if (path_.isEmpty()) {
        return std::nullopt;
    }
    return closed_ ? std::optional<SkPoint>(subpathStart_) : path_.getLastPt();
}

void CanvasPath::moveTo(const SkMatrix& matrix, float x, float y) {
    const SkPoint point = matrix.mapPoint({x, y});
    path_.moveTo(point);
    subpathStart_ = point;
    closed_ = false;
}

bool CanvasPath::ensureSubpath(const SkMatrix& matrix, float x, float y) {
    if (!path_.isEmpty()) {
        if (closed_) {
            // What comes after closePath() starts where that subpath started.
            path_.moveTo(subpathStart_);
            closed_ = false;
        }
        return false;
    }
    moveTo(matrix, x, y);
    return true;
}

void CanvasPath::lineTo(const SkMatrix& matrix, float x, float y) {
    ensureSubpath(matrix, x, y);
    path_.lineTo(matrix.mapPoint({x, y}));
}

void CanvasPath::quadraticCurveTo(const SkMatrix& matrix, float cpx, float cpy, float x, float y) {
    ensureSubpath(matrix, cpx, cpy);
    path_.quadTo(matrix.mapPoint({cpx, cpy}), matrix.mapPoint({x, y}));
}

void CanvasPath::bezierCurveTo(const SkMatrix& matrix, float cp1x, float cp1y, float cp2x, float cp2y, float x,
                               float y) {
    ensureSubpath(matrix, cp1x, cp1y);
    path_.cubicTo(matrix.mapPoint({cp1x, cp1y}), matrix.mapPoint({cp2x, cp2y}), matrix.mapPoint({x, y}));
}

void CanvasPath::extend(const SkPath& user, const SkMatrix& matrix) {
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

bool CanvasPath::arcTo(const SkMatrix& matrix, float x1, float y1, float x2, float y2, float radius) {
    if (ensureSubpath(matrix, x1, y1)) {
        return radius >= 0.0f;
    }
    if (radius < 0.0f) {
        return false;
    }
    const std::optional<SkMatrix> inverse = matrix.invert();
    const std::optional<SkPoint> last = currentPoint();
    if (!inverse || !last) {
        path_.lineTo(matrix.mapPoint({x1, y1}));
        return true;
    }
    // Made where the page draws: the radius is in its units.
    SkPathBuilder user;
    user.moveTo(inverse->mapPoint(*last));
    user.arcTo({x1, y1}, {x2, y2}, radius);
    extend(user.detach(), matrix);
    return true;
}

void CanvasPath::rect(const SkMatrix& matrix, float x, float y, float width, float height) {
    path_.moveTo(matrix.mapPoint({x, y}));
    path_.lineTo(matrix.mapPoint({x + width, y}));
    path_.lineTo(matrix.mapPoint({x + width, y + height}));
    path_.lineTo(matrix.mapPoint({x, y + height}));
    path_.close();
    subpathStart_ = matrix.mapPoint({x, y});
    closed_ = true;
}

void CanvasPath::roundRect(const SkMatrix& matrix, float x, float y, float width, float height,
                           const std::array<SkVector, 4>& radii) {
    // A rectangle drawn from its right or its bottom has its corners mirrored.
    std::array<SkVector, 4> corners = radii;
    float left = x;
    float top = y;
    if (width < 0.0f) {
        left += width;
        width = -width;
        std::swap(corners[0], corners[1]);
        std::swap(corners[3], corners[2]);
    }
    if (height < 0.0f) {
        top += height;
        height = -height;
        std::swap(corners[0], corners[3]);
        std::swap(corners[1], corners[2]);
    }
    // SkRRect makes radii that do not fit smaller as the spec does, all by the
    // same factor; its corners are in the same order.
    SkRRect shape;
    shape.setRectRadii(SkRect::MakeXYWH(left, top, width, height), corners.data());
    SkPathBuilder user;
    user.addRRect(shape);
    path_.addPath(user.detach(), matrix, SkPath::kAppend_AddPathMode);
    // The next subpath starts at (x, y).
    subpathStart_ = matrix.mapPoint({x, y});
    closed_ = true;
}

bool CanvasPath::ellipse(const SkMatrix& matrix, float x, float y, float radiusX, float radiusY, float rotation,
                         float startAngle, float endAngle, bool counterclockwise) {
    if (radiusX < 0.0f || radiusY < 0.0f) {
        return false;
    }
    // The start in [0, 2π), and the end moved with it.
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
    SkMatrix placed = matrix;
    placed.preTranslate(x, y);
    placed.preRotate(degrees(rotation));
    extend(user.detach(), placed);
    return true;
}

void CanvasPath::addPath(const SkPath& path, const SkMatrix& matrix) {
    if (path.isEmpty()) {
        return;
    }
    path_.addPath(path, matrix, SkPath::kAppend_AddPathMode);
    // The next segment starts at the end of the last subpath, or at its start
    // when it is closed.
    const SkSpan<const SkPoint> points = path.points();
    size_t point = 0;
    std::optional<SkPoint> lastMove;
    for (const SkPathVerb verb : path.verbs()) {
        switch (verb) {
        case SkPathVerb::kMove:
            lastMove = points[point];
            point += 1;
            break;
        case SkPathVerb::kLine:
            point += 1;
            break;
        case SkPathVerb::kQuad:
        case SkPathVerb::kConic:
            point += 2;
            break;
        case SkPathVerb::kCubic:
            point += 3;
            break;
        case SkPathVerb::kClose:
            break;
        }
    }
    if (lastMove) {
        subpathStart_ = matrix.mapPoint(*lastMove);
    }
    closed_ = !path.verbs().empty() && path.verbs().back() == SkPathVerb::kClose;
}

} // namespace xgu::paint
