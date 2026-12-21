#pragma once

// CanvasRenderingContext2D of a <canvas>: a bitmap in memory that the page draws
// into with Skia's CPU rasteriser on the runtime thread, and the state of the
// context. Painting takes a snapshot of the bitmap, which a later drawing does
// not change, so the frame that shows it is never torn.

#include "css/CssValue.h"
#include "dom/Canvas.h"

#include <include/core/SkMatrix.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPath.h>
#include <include/core/SkPathBuilder.h>
#include <include/core/SkRefCnt.h>
#include <include/core/SkSurface.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace xgu::dom {
class Element;
}

namespace xgu::paint {

class Canvas2D final : public dom::CanvasContext {
public:
    // A bitmap with a longer side or more pixels is not made: the canvas draws
    // nothing, and says so once. 8192 by 8192 is 256 MB.
    static constexpr int kMaxSide = 16384;
    static constexpr int64_t kMaxArea = int64_t{8192} * 8192;

    // globalCompositeOperation, in the order of the spec.
    enum class Composite : uint8_t {
        SourceOver,
        SourceIn,
        SourceOut,
        SourceAtop,
        DestinationOver,
        DestinationIn,
        DestinationOut,
        DestinationAtop,
        Lighter,
        Copy,
        Xor,
        Multiply,
        Screen,
        Overlay,
        Darken,
        Lighten,
        ColorDodge,
        ColorBurn,
        HardLight,
        SoftLight,
        Difference,
        Exclusion,
        Hue,
        Saturation,
        Color,
        Luminosity,
    };
    static std::optional<Composite> compositeFromName(std::string_view name);
    static std::string_view compositeName(Composite composite);

    enum class LineCap : uint8_t { Butt, Round, Square };
    enum class LineJoin : uint8_t { Round, Bevel, Miter };
    enum class FillRule : uint8_t { NonZero, EvenOdd };

    // fillStyle or strokeStyle.
    struct Style {
        css::Color color = css::Color::black();
    };

    // What save() keeps and restore() brings back, besides the clip, which the
    // SkCanvas of the bitmap keeps.
    struct State {
        SkMatrix transform; // identity
        Style fill;
        Style stroke;
        float lineWidth = 1.0f;
        LineCap lineCap = LineCap::Butt;
        LineJoin lineJoin = LineJoin::Miter;
        float miterLimit = 10.0f;
        std::vector<float> lineDash; // always of even length
        float lineDashOffset = 0.0f;
        float globalAlpha = 1.0f;
        Composite composite = Composite::SourceOver;
        css::Color shadowColor = css::Color::transparent();
        float shadowBlur = 0.0f;
        float shadowOffsetX = 0.0f;
        float shadowOffsetY = 0.0f;
        bool imageSmoothingEnabled = true;
    };

    explicit Canvas2D(dom::Element& canvas);
    ~Canvas2D() override;

    // dom::CanvasContext
    sk_sp<SkImage> snapshot() override;
    void reset(dom::CanvasSize size) override;

    dom::Element& element() const { return element_; }
    dom::CanvasSize size() const { return size_; }
    // False when the canvas is empty or too large: nothing it draws shows.
    bool hasBitmap() const { return surface_ != nullptr; }

    // --- state ---------------------------------------------------------------
    // The bindings change the current state in place.
    State& state() { return states_.back(); }
    const State& state() const { return states_.back(); }
    void save();
    void restore();
    // ctx.reset(): a transparent bitmap, the first state, no path.
    void resetContext();

    // --- transformations -------------------------------------------------------
    void scale(float x, float y);
    void rotate(float radians);
    void translate(float x, float y);
    void transform(float a, float b, float c, float d, float e, float f);
    void setTransform(float a, float b, float c, float d, float e, float f);
    void resetTransform() { state().transform.reset(); }

    // --- rectangles ------------------------------------------------------------
    void clearRect(float x, float y, float width, float height);
    void fillRect(float x, float y, float width, float height);
    void strokeRect(float x, float y, float width, float height);

    // --- the current path ------------------------------------------------------
    // The points are put through the transformation when they are added, as the
    // spec has it, so the path is kept in the coordinates of the bitmap.
    void beginPath();
    void closePath();
    void moveTo(float x, float y);
    void lineTo(float x, float y);
    void quadraticCurveTo(float cpx, float cpy, float x, float y);
    void bezierCurveTo(float cp1x, float cp1y, float cp2x, float cp2y, float x, float y);
    // False for a negative radius, which a browser reports as an IndexSizeError.
    bool arcTo(float x1, float y1, float x2, float y2, float radius);
    void rect(float x, float y, float width, float height);
    bool arc(float x, float y, float radius, float startAngle, float endAngle, bool counterclockwise);
    bool ellipse(float x, float y, float radiusX, float radiusY, float rotation, float startAngle, float endAngle,
                 bool counterclockwise);

    void fill(FillRule rule);
    void stroke();
    void clip(FillRule rule);
    // The point is in the coordinates of the bitmap, untouched by the transformation.
    bool isPointInPath(float x, float y, FillRule rule) const;
    bool isPointInStroke(float x, float y) const;

    // The path as it is now, in the coordinates of the bitmap.
    SkPath path() const { return path_.snapshot(); }

private:
    void allocate(dom::CanvasSize size);
    void changed();
    SkPaint paintFor(const Style& style) const;
    SkPaint strokePaint() const;
    // Draws through the layer that shadows and the composite operations that
    // touch the whole bitmap need, with the transformation set.
    template <typename Shape> void draw(SkPaint paint, Shape&& shape);
    // Adds a path made in the coordinates of the user, continuing the subpath.
    void extend(const SkPath& user, const SkMatrix& matrix);
    // The last point of the path, where the next segment starts.
    std::optional<SkPoint> currentPoint() const;
    bool ensureSubpath(float x, float y);

    dom::Element& element_;
    dom::CanvasSize size_;
    sk_sp<SkSurface> surface_;
    std::vector<State> states_; // never empty; the last is the current one
    SkPathBuilder path_;
    SkPoint subpathStart_ = {0.0f, 0.0f};
    bool closed_ = false;
    bool drawn_ = false;
    bool warnedTooLarge_ = false;
};

} // namespace xgu::paint
