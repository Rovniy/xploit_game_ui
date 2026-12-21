#pragma once

// A path of a canvas: the current path of a CanvasRenderingContext2D, or a
// Path2D of the page.

#include "core/RefCounted.h"
#include "core/WrapperSlot.h"

#include <include/core/SkMatrix.h>
#include <include/core/SkPath.h>
#include <include/core/SkPathBuilder.h>
#include <include/core/SkPoint.h>

#include <array>
#include <optional>

namespace xgu::paint {

// The points of each call are put through a matrix when they are added. The
// current path of a context gets its transformation, as the spec has it, and is
// kept in the coordinates of the bitmap; a Path2D gets the identity and keeps
// those of the page.
class CanvasPath {
public:
    bool isEmpty() const { return path_.isEmpty(); }
    // The path, put through `matrix` when there is one.
    SkPath snapshot(const SkMatrix* matrix = nullptr) const { return path_.snapshot(matrix); }

    void clear();
    void closePath();
    void moveTo(const SkMatrix& matrix, float x, float y);
    void lineTo(const SkMatrix& matrix, float x, float y);
    void quadraticCurveTo(const SkMatrix& matrix, float cpx, float cpy, float x, float y);
    void bezierCurveTo(const SkMatrix& matrix, float cp1x, float cp1y, float cp2x, float cp2y, float x, float y);
    // False for a negative radius, which a browser reports as an IndexSizeError.
    bool arcTo(const SkMatrix& matrix, float x1, float y1, float x2, float y2, float radius);
    void rect(const SkMatrix& matrix, float x, float y, float width, float height);
    // The radii of the corners from the top left on, clockwise; none is negative.
    void roundRect(const SkMatrix& matrix, float x, float y, float width, float height,
                   const std::array<SkVector, 4>& radii);
    // False for a negative radius.
    bool ellipse(const SkMatrix& matrix, float x, float y, float radiusX, float radiusY, float rotation,
                 float startAngle, float endAngle, bool counterclockwise);
    // Path2D.addPath: the subpaths of `path`, put through `matrix`, after these.
    void addPath(const SkPath& path, const SkMatrix& matrix);

private:
    // The point the next segment starts from.
    std::optional<SkPoint> currentPoint() const;
    // "Ensure there is a subpath for (x, y)". True when the path was empty and
    // starts at the point now.
    bool ensureSubpath(const SkMatrix& matrix, float x, float y);
    // Adds a path made in the coordinates of the page to the last subpath.
    void extend(const SkPath& user, const SkMatrix& matrix);

    SkPathBuilder path_;
    SkPoint subpathStart_ = {0.0f, 0.0f};
    // The last subpath is closed, so the next one starts at subpathStart_.
    bool closed_ = false;
};

// A Path2D of a page: a path in its own coordinates, which the transformation
// of the context moves when it is drawn.
class Path2D final : public RefCounted {
public:
    CanvasPath path;

    WrapperSlot& wrapperSlot() { return wrapperSlot_; }

private:
    WrapperSlot wrapperSlot_;
};

} // namespace xgu::paint
