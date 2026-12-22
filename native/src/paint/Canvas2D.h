#pragma once

// CanvasRenderingContext2D of a <canvas>: a bitmap in memory that the page draws
// into with Skia's CPU rasteriser on the runtime thread, and the state of the
// context. Painting takes a snapshot of the bitmap, which a later drawing does
// not change, so the frame that shows it is never torn.

#include "core/MemoryAccount.h"
#include "css/CssValue.h"
#include "dom/Canvas.h"
#include "paint/CanvasPath.h"
#include "paint/CanvasText.h"
#include "paint/CanvasStyle.h"

#include <include/core/SkMatrix.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPath.h>
#include <include/core/SkRefCnt.h>
#include <include/core/SkImage.h>
#include <include/core/SkRect.h>
#include <include/core/SkSamplingOptions.h>
#include <include/core/SkSurface.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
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
    enum class Smoothing : uint8_t { Low, Medium, High };
    enum class TextAlign : uint8_t { Start, End, Left, Right, Center };
    enum class TextBaseline : uint8_t { Top, Hanging, Middle, Alphabetic, Ideographic, Bottom };
    enum class Direction : uint8_t { Ltr, Rtl, Inherit };

    using Style = CanvasStyle;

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
        Smoothing imageSmoothingQuality = Smoothing::Low;
        CanvasFont font;
        TextAlign textAlign = TextAlign::Start;
        TextBaseline textBaseline = TextBaseline::Alphabetic;
        Direction direction = Direction::Inherit;
        CanvasSpacing letterSpacing;
        CanvasSpacing wordSpacing;
    };

    // What measureText gives, in the units of the page; see TextMetrics in the
    // HTML standard for what each one is.
    struct TextMetrics {
        float width = 0.0f;
        float actualBoundingBoxLeft = 0.0f;
        float actualBoundingBoxRight = 0.0f;
        float fontBoundingBoxAscent = 0.0f;
        float fontBoundingBoxDescent = 0.0f;
        float actualBoundingBoxAscent = 0.0f;
        float actualBoundingBoxDescent = 0.0f;
        float emHeightAscent = 0.0f;
        float emHeightDescent = 0.0f;
        float hangingBaseline = 0.0f;
        float alphabeticBaseline = 0.0f;
        float ideographicBaseline = 0.0f;
    };

    // `memory` is told how much the bitmap takes.
    explicit Canvas2D(dom::Element& canvas, RefPtr<MemoryAccount> memory = nullptr);
    ~Canvas2D() override;

    // dom::CanvasContext
    sk_sp<SkImage> snapshot() override;
    SkIRect takeDrawn() override { return std::exchange(drawnArea_, SkIRect::MakeEmpty()); }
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

    // --- pictures ----------------------------------------------------------------
    // drawImage: the part `source` of `image`, in its pixels, into `destination`,
    // in the units of the page. Rectangles of any sign; a source that reaches out
    // of the picture is cut, and the destination with it.
    void drawImage(const sk_sp<SkImage>& image, SkRect source, SkRect destination);
    // How pictures and patterns are sampled now; `shrinks` when the picture is
    // drawn smaller than it is, which takes mipmaps at `high` as well.
    SkSamplingOptions sampling(bool shrinks = false) const;

    // --- pixels ------------------------------------------------------------------
    // RGBA without premultiplied alpha, row by row, in the pixels of the bitmap.
    // What lies outside it reads as transparent black and is not written. The
    // transformation, the clip, globalAlpha and the composite operation do not
    // count, as in a browser.
    void readPixels(int64_t x, int64_t y, uint32_t width, uint32_t height, uint8_t* rgba) const;
    void writePixels(const uint8_t* rgba, size_t rowBytes, uint32_t width, uint32_t height, int64_t x, int64_t y);

    // --- text --------------------------------------------------------------------
    // One line at (x, y), placed by textAlign and textBaseline; a line wider than
    // maxWidth is squeezed to it, and a maxWidth that is not above 0 draws nothing.
    void fillText(std::string_view text, float x, float y, std::optional<float> maxWidth);
    void strokeText(std::string_view text, float x, float y, std::optional<float> maxWidth);
    TextMetrics measureText(std::string_view text);

    // --- paths ---------------------------------------------------------------
    // The current path, in the coordinates of the bitmap: its points are put
    // through state().transform as they are added.
    CanvasPath& currentPath() { return path_; }
    void beginPath() { path_.clear(); }

    // The current path, or a Path2D, which the transformation moves.
    void fill(FillRule rule);
    void fill(const Path2D& path, FillRule rule);
    void stroke();
    void stroke(const Path2D& path);
    void clip(FillRule rule);
    void clip(const Path2D& path, FillRule rule);
    // The point is in the coordinates of the bitmap, untouched by the transformation.
    bool isPointInPath(float x, float y, FillRule rule) const;
    bool isPointInPath(const Path2D& path, float x, float y, FillRule rule) const;
    bool isPointInStroke(float x, float y) const;
    bool isPointInStroke(const Path2D& path, float x, float y) const;

private:
    void allocate(dom::CanvasSize size);
    void charge();
    // Something in `area` of the bitmap, which may reach out of it, has changed.
    void changed(SkIRect area);
    // The pixels that a shape with these bounds, in the units of the page, can touch,
    // whether they are on the bitmap or not.
    SkIRect pixelsOf(const SkRect& bounds, const SkPaint& paint) const;
    SkPaint paintFor(const Style& style) const;
    SkPaint strokePaint() const;
    // Draws through the layer that shadows and the composite operations that
    // touch the whole bitmap need, with the transformation set. `bounds` is around the
    // shape, without the width of a line.
    template <typename Shape> void draw(SkPaint paint, const SkRect& bounds, Shape&& shape);
    // A path in the coordinates of the page, which the transformation moves.
    void fillUserPath(SkPath path, FillRule rule);
    void strokeUserPath(const SkPath& path);
    void clipDevicePath(SkPath path, FillRule rule);
    bool userStrokeContains(const SkPath& path, float x, float y) const;
    std::shared_ptr<const ShapedLine> shapeText(std::string_view text);
    // Where the line starts, from x, for textAlign.
    float textStart(float width) const;
    // How far the line of textBaseline lies above the alphabetic baseline.
    float baselineHeight(const ShapedLine& line) const;
    void drawText(std::string_view text, float x, float y, std::optional<float> maxWidth, bool stroke);
    // `image` with mipmaps, made once for a picture that is drawn again.
    sk_sp<SkImage> withMipmaps(const sk_sp<SkImage>& image);

    dom::Element& element_;
    dom::CanvasSize size_;
    sk_sp<SkSurface> surface_;
    std::vector<State> states_; // never empty; the last is the current one
    CanvasPath path_;
    TextShaper shaper_;
    std::unordered_map<uint32_t, sk_sp<SkImage>> mipmapped_; // by the id of the picture
    size_t mipmappedBytes_ = 0;
    MemoryCharge charge_;
    bool drawn_ = false;
    SkIRect drawnArea_ = SkIRect::MakeEmpty(); // since the frame that showed it last
    bool warnedTooLarge_ = false;
};

} // namespace xgu::paint
