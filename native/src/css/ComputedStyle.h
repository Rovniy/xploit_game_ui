#pragma once

#include "core/Atom.h"
#include "core/RefCounted.h"
#include "css/Animation.h"
#include "css/CssValue.h"
#include "css/Grid.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace xgu::css {

enum class Display : uint8_t { Block, Inline, InlineBlock, Flex, InlineFlex, None, Contents, Grid, InlineGrid };
enum class PositionType : uint8_t { Static, Relative, Absolute, Fixed };
enum class BoxSizing : uint8_t { ContentBox, BorderBox };
enum class Overflow : uint8_t { Visible, Hidden, Scroll, Auto };

enum class GradientKind : uint8_t { None, Linear, Radial, Conic };

struct GradientStop {
    Color color;
    // Px or per cent of the gradient line, or auto: spread evenly between the
    // neighbours. A conic one has the per cent of the circle.
    Length position = Length::automatic();

    bool operator==(const GradientStop& other) const {
        return color == other.color && position == other.position;
    }
};

// A gradient in `background-image` or `mask-image`. Angles follow CSS: 0deg
// points up and the angle grows clockwise, so 180deg (the default of a linear
// one) runs top to bottom. A conic one starts at its angle.
struct Gradient {
    GradientKind kind = GradientKind::None;
    float angleDegrees = 180.0f;
    // Radial and conic: per cent of the box, or px.
    std::array<Length, 2> center{Length::percent(50.0f), Length::percent(50.0f)};
    std::vector<GradientStop> stops;

    // Two stops is the least that paints anything.
    bool valid() const { return kind != GradientKind::None && stops.size() >= 2; }

    // Where the stops of a valid gradient are on a line of `length` px, as shares of
    // it. They never go backwards, and may be below 0 or above 1.
    std::vector<float> positions(float length) const;

    bool operator==(const Gradient& other) const {
        return kind == other.kind && angleDegrees == other.angleDegrees && center == other.center &&
               stops == other.stops;
    }
};
enum class Visibility : uint8_t { Visible, Hidden, Collapse };
enum class ScrollbarWidth : uint8_t { Auto, Thin, None };
// content: normal and none show nothing; Text is a string, an empty one too.
enum class ContentKind : uint8_t { Normal, None, Text };
// Auto is for outline-style only, and drawn solid.
enum class BorderStyle : uint8_t { None, Hidden, Solid, Dashed, Dotted, Double, Auto };
enum class FlexDirection : uint8_t { Row, RowReverse, Column, ColumnReverse };
enum class FlexWrap : uint8_t { NoWrap, Wrap, WrapReverse };
// Normal and Stretch are flex-start in a flex container; in a grid they stretch
// the tracks sized auto.
enum class Justify : uint8_t { FlexStart, FlexEnd, Center, SpaceBetween, SpaceAround, SpaceEvenly, Normal, Stretch };
enum class Align : uint8_t { Auto, FlexStart, FlexEnd, Center, Stretch, Baseline, SpaceBetween, SpaceAround, SpaceEvenly };
enum class TextAlign : uint8_t { Start, Left, Right, Center, Justify };
enum class TextTransform : uint8_t { None, Uppercase, Lowercase, Capitalize };
enum class WhiteSpace : uint8_t { Normal, NoWrap, Pre, PreWrap, PreLine };
enum class TextOverflow : uint8_t { Clip, Ellipsis };
enum class FontStyle : uint8_t { Normal, Italic, Oblique };
enum class BackgroundRepeat : uint8_t { Repeat, NoRepeat, RepeatX, RepeatY };
enum class BackgroundSizeKind : uint8_t { Auto, Cover, Contain, Explicit };
enum class PointerEvents : uint8_t { Auto, None };
enum class ObjectFit : uint8_t { Fill, Contain, Cover, None, ScaleDown };
// Where an atomic inline (an image, a button) sits on its line.
enum class VerticalAlign : uint8_t { Baseline, Top, Middle, Bottom };

enum TextDecorationLine : uint8_t {
    kDecorationNone = 0,
    kDecorationUnderline = 1 << 0,
    kDecorationOverline = 1 << 1,
    kDecorationLineThrough = 1 << 2,
};

// Sides in CSS order: top, right, bottom, left.
enum Side : uint8_t { kTop = 0, kRight = 1, kBottom = 2, kLeft = 3 };
// Corners: top-left, top-right, bottom-right, bottom-left.
enum Corner : uint8_t { kTopLeft = 0, kTopRight = 1, kBottomRight = 2, kBottomLeft = 3 };

struct BoxShadow {
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float blur = 0.0f;
    float spread = 0.0f;
    Color color = Color::black();
    bool inset = false;

    bool operator==(const BoxShadow& other) const {
        return offsetX == other.offsetX && offsetY == other.offsetY && blur == other.blur &&
               spread == other.spread && color == other.color && inset == other.inset;
    }
};

// One text-shadow layer. Unlike box-shadow there is no spread and no inset.
struct TextShadow {
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float blur = 0.0f;
    Color color = Color::black();
    // No colour was given: the shadow takes the `color` of whatever text it is
    // painted under, which differs from element to element as it is inherited.
    bool currentColor = true;

    bool operator==(const TextShadow& other) const {
        return offsetX == other.offsetX && offsetY == other.offsetY && blur == other.blur && color == other.color &&
               currentColor == other.currentColor;
    }
    bool operator!=(const TextShadow& other) const { return !(*this == other); }

    Color resolvedColor(const Color& textColor) const { return currentColor ? textColor : color; }
};

// 2D affine transform as [a c e; b d f]; identity when `identity` is true.
//
// A percentage in translate() is a share of the border box, which only layout
// knows, so it stays a coefficient: for a W x H border box the translation is
// (e + ew * W + eh * H, f + fw * W + fh * H).
struct Transform {
    float a = 1.0f, b = 0.0f, c = 0.0f, d = 1.0f, e = 0.0f, f = 0.0f;
    float ew = 0.0f, eh = 0.0f, fw = 0.0f, fh = 0.0f;
    bool identity = true;

    void multiply(const Transform& other); // this = this * other
    bool operator==(const Transform& other) const {
        return identity == other.identity && a == other.a && b == other.b && c == other.c && d == other.d &&
               e == other.e && f == other.f && ew == other.ew && eh == other.eh && fw == other.fw &&
               fh == other.fh;
    }
};

enum class TransformKind : uint8_t { Translate, Scale, Rotate, Skew, Matrix };

// One function of a `transform` list. Painting only needs the composed matrix;
// the list is kept because an animation has to blend function by function: the
// matrices of rotate(0deg) and rotate(360deg) are the same.
struct TransformOperation {
    TransformKind kind = TransformKind::Translate;
    // Translate: px. Scale: factors. Rotate: degrees in x. Skew: degrees.
    float x = 0.0f;
    float y = 0.0f;
    // Translate only: the percentage part, 0.5 for 50%.
    float xPercent = 0.0f;
    float yPercent = 0.0f;
    Transform matrix; // Matrix only

    bool operator==(const TransformOperation& other) const {
        return kind == other.kind && x == other.x && y == other.y && xPercent == other.xPercent &&
               yPercent == other.yPercent && (kind != TransformKind::Matrix || matrix == other.matrix);
    }
};

Transform composeTransform(const std::vector<TransformOperation>& operations);

struct BackgroundSize {
    BackgroundSizeKind kind = BackgroundSizeKind::Auto;
    Length width = Length::automatic();
    Length height = Length::automatic();

    bool operator==(const BackgroundSize& other) const {
        return kind == other.kind && width == other.width && height == other.height;
    }
};

// What `background-image` or `mask-image` shows, and where.
struct ImageLayer {
    std::string image; // resolved url, empty for none
    Gradient gradient;
    BackgroundRepeat repeat = BackgroundRepeat::Repeat;
    BackgroundSize size;
    std::array<Length, 2> position{Length::percent(0.0f), Length::percent(0.0f)};

    bool empty() const { return image.empty() && !gradient.valid(); }
    bool operator==(const ImageLayer& other) const {
        return image == other.image && gradient == other.gradient && repeat == other.repeat && size == other.size &&
               position == other.position;
    }
};

enum class FilterKind : uint8_t {
    Blur,
    Brightness,
    Contrast,
    Grayscale,
    HueRotate,
    Invert,
    Opacity,
    Saturate,
    Sepia,
    DropShadow,
};

// One function of `filter` or `backdrop-filter`.
struct FilterOperation {
    FilterKind kind = FilterKind::Blur;
    // Blur and DropShadow: the standard deviation in px. HueRotate: degrees. The
    // others: a factor.
    float amount = 0.0f;
    // DropShadow only.
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    Color color = Color::transparent();

    bool operator==(const FilterOperation& other) const {
        return kind == other.kind && amount == other.amount && offsetX == other.offsetX && offsetY == other.offsetY &&
               color == other.color;
    }
};

enum class ClipShape : uint8_t { None, Inset, Circle, Ellipse, Polygon };

// `clip-path`, as the lengths of its shape in a fixed order, so that two of the
// same shape can be blended one by one:
//   Inset    top, right, bottom, left, and the radii from the top left corner on
//   Circle   the radius, x, y
//   Ellipse  the radii along x and y, x, y
//   Polygon  x, y of every point
// A radius is `auto` for closest-side and `none` for farthest-side.
struct ClipPath {
    ClipShape shape = ClipShape::None;
    bool evenOdd = false; // Polygon only
    std::vector<Length> lengths;

    bool empty() const { return shape == ClipShape::None; }
    bool operator==(const ClipPath& other) const {
        return shape == other.shape && evenOdd == other.evenOdd && lengths == other.lengths;
    }
};

struct CustomProperty {
    Atom name;         // with the leading "--"
    std::string value; // var() already substituted
    // False for a cycle or a reference to nothing: var() then uses its fallback.
    bool valid = true;

    bool operator==(const CustomProperty& other) const {
        return name == other.name && value == other.value && valid == other.valid;
    }
};

// The custom properties an element sees: its own on top of the parent's, so an
// element that declares none shares the parent's object.
struct CustomProperties {
    std::shared_ptr<const CustomProperties> parent;
    std::vector<CustomProperty> own;

    // Null when the property is not set, or not valid.
    const std::string* find(const Atom& name) const;
    static bool equal(const CustomProperties* a, const CustomProperties* b);
};

// The resolved values themselves, kept in a plain struct so a style can be
// copied (ComputedStyle is ref-counted and therefore non-copyable).
struct StyleValues {
    // --- box ---
    Display display = Display::Inline;
    PositionType position = PositionType::Static;
    // A positioned box is a block. Whether it would be part of a line if it were not
    // positioned says where it stands without insets.
    bool wouldBeInline = false;
    std::array<Length, 4> inset{Length::automatic(), Length::automatic(), Length::automatic(), Length::automatic()};
    bool zIndexAuto = true;
    int zIndex = 0;
    Length width = Length::automatic();
    Length height = Length::automatic();
    Length minWidth = Length::automatic();
    Length minHeight = Length::automatic();
    Length maxWidth = Length::none();
    Length maxHeight = Length::none();
    std::array<Length, 4> margin{Length::zero(), Length::zero(), Length::zero(), Length::zero()};
    std::array<Length, 4> padding{Length::zero(), Length::zero(), Length::zero(), Length::zero()};
    std::array<float, 4> borderWidth{0.0f, 0.0f, 0.0f, 0.0f}; // used width (0 when style is none)
    std::array<BorderStyle, 4> borderStyle{BorderStyle::None, BorderStyle::None, BorderStyle::None, BorderStyle::None};
    std::array<Color, 4> borderColor{Color::black(), Color::black(), Color::black(), Color::black()};
    std::array<Length, 4> borderRadius{Length::zero(), Length::zero(), Length::zero(), Length::zero()};
    BoxSizing boxSizing = BoxSizing::ContentBox;
    float aspectRatio = 0.0f; // width / height, 0 for auto
    Overflow overflowX = Overflow::Visible;
    Overflow overflowY = Overflow::Visible;
    VerticalAlign verticalAlign = VerticalAlign::Baseline;

    // --- flex ---
    FlexDirection flexDirection = FlexDirection::Row;
    FlexWrap flexWrap = FlexWrap::NoWrap;
    Justify justifyContent = Justify::Normal;
    Align alignItems = Align::Stretch;
    Align alignSelf = Align::Auto;
    Align alignContent = Align::Stretch;
    float flexGrow = 0.0f;
    float flexShrink = 1.0f;
    Length flexBasis = Length::automatic();
    Length rowGap = Length::zero();
    Length columnGap = Length::zero();

    // --- grid ---
    // Auto is normal for justify-items, which stretches an item across its area,
    // and auto for justify-self, which takes justify-items of the container.
    Align justifyItems = Align::Auto;
    Align justifySelf = Align::Auto;
    std::shared_ptr<const GridContainerStyle> grid;     // null: every property initial
    std::shared_ptr<const GridPlacement> gridPlacement; // null: auto
    const GridContainerStyle& gridStyle() const { return valueOf(grid); }
    const GridPlacement& gridLines() const { return valueOf(gridPlacement); }

    // --- painting ---
    Color backgroundColor = Color::transparent();
    // The layers of background-image: the first is drawn on top, and most
    // elements have only that one.
    ImageLayer background;
    std::vector<ImageLayer> lowerBackgrounds; // the others, each under the one before
    ImageLayer mask;
    ClipPath clipPath;
    std::vector<FilterOperation> filter;
    std::vector<FilterOperation> backdropFilter;
    ObjectFit objectFit = ObjectFit::Fill;
    float opacity = 1.0f;
    std::vector<BoxShadow> boxShadow;
    // outline: drawn around the border box, and no part of layout.
    float outlineWidth = 3.0f; // used width, 0 when the style is none
    BorderStyle outlineStyle = BorderStyle::None;
    Color outlineColor = Color::black(); // currentcolor, which is the element's colour
    float outlineOffset = 0.0f;
    Visibility visibility = Visibility::Visible;
    Transform transform; // always the composition of transformOperations
    std::vector<TransformOperation> transformOperations;
    std::array<Length, 2> transformOrigin{Length::percent(50.0f), Length::percent(50.0f)};
    PointerEvents pointerEvents = PointerEvents::Auto;
    Atom cursor;
    ScrollbarWidth scrollbarWidth = ScrollbarWidth::Auto;
    // scrollbar-color, inherited: the engine's own colours while auto.
    bool scrollbarColorAuto = true;
    Color scrollbarThumbColor = Color::transparent();
    Color scrollbarTrackColor = Color::transparent();
    // What a ::before or ::after shows, with attr() already read from its
    // element. An element ignores its own content.
    ContentKind content = ContentKind::Normal;
    std::string contentText;
    bool contentUsesAttr = false;
    // A ::before or ::after with this style has a box.
    bool generatesPseudoBox() const { return content == ContentKind::Text && display != Display::None; }

    // --- animation ---
    // Usually empty, so the vector costs nothing for most elements.
    std::vector<TransitionSpec> transitions;
    AnimationSpec animation;

    // --- text (inherited) ---
    Color color = Color::black();
    std::vector<std::string> fontFamily;
    float fontSize = 16.0f;
    int fontWeight = 400;
    FontStyle fontStyle = FontStyle::Normal;
    // Resolved line height in px; <= 0 means "normal" (font metrics decide).
    float lineHeight = -1.0f;
    // Set when line-height was a plain number. Children inherit the number and
    // multiply it by their own font size; 0 means `lineHeight` is inherited.
    float lineHeightFactor = 0.0f;
    float letterSpacing = 0.0f;
    TextAlign textAlign = TextAlign::Start;
    uint8_t textDecorationLine = kDecorationNone;
    Color textDecorationColor = Color::black();
    // Painted in list order from the top: the first shadow is the topmost one.
    std::vector<TextShadow> textShadow;
    TextTransform textTransform = TextTransform::None;
    css::WhiteSpace whiteSpace = css::WhiteSpace::Normal;
    css::TextOverflow textOverflow = css::TextOverflow::Clip;

    // Null when neither the element nor an ancestor declares any.
    std::shared_ptr<const CustomProperties> customProperties;

    // The layers of the background, by their place in background-image.
    size_t backgroundCount() const { return 1 + lowerBackgrounds.size(); }
    const ImageLayer& backgroundLayer(size_t index) const {
        return index == 0 ? background : lowerBackgrounds[index - 1];
    }
    ImageLayer& backgroundLayer(size_t index) { return index == 0 ? background : lowerBackgrounds[index - 1]; }
    void setBackgroundCount(size_t count) { lowerBackgrounds.resize(count > 1 ? count - 1 : 0); }
    // A layer has a picture or a gradient.
    bool hasBackgroundImage() const {
        return !background.empty() || std::any_of(lowerBackgrounds.begin(), lowerBackgrounds.end(),
                                                  [](const ImageLayer& layer) { return !layer.empty(); });
    }
};

// Fully resolved style of one element. Immutable once produced by StyleEngine;
// shared through RefPtr so unchanged subtrees can keep their old instance.
class ComputedStyle : public RefCounted, public StyleValues {
public:
    ComputedStyle() = default;
    explicit ComputedStyle(const StyleValues& values) : StyleValues(values) {}

    void setValues(const StyleValues& values) { static_cast<StyleValues&>(*this) = values; }

    // --- helpers ---
    bool isDisplayNone() const { return display == Display::None; }
    bool isFlexContainer() const { return display == Display::Flex || display == Display::InlineFlex; }
    bool isGridContainer() const { return display == Display::Grid || display == Display::InlineGrid; }
    bool isInlineLevel() const {
        return display == Display::Inline || display == Display::InlineBlock || display == Display::InlineFlex ||
               display == Display::InlineGrid;
    }
    bool isPositioned() const { return position != PositionType::Static; }
    bool hasVisibleBorder() const;
    bool hasOutline() const {
        return outlineWidth > 0.0f && outlineStyle != BorderStyle::None && !outlineColor.isTransparent();
    }
    bool hasBorderRadius() const;
    // What is applied to an element and all that is in it as one picture.
    bool hasEffect() const {
        return opacity < 1.0f || !filter.empty() || !backdropFilter.empty() || !mask.empty() || !clipPath.empty();
    }
    bool createsStackingContext() const {
        return hasEffect() || !transform.identity || (isPositioned() && !zIndexAuto);
    }
    // Whether an inline element is painted apart from the text it stands in: over it, or
    // as a picture of its own. A transformation is for boxes and does nothing to it.
    bool leavesItsText() const { return display == Display::Inline && (isPositioned() || hasEffect()); }
    bool clipsOverflow() const { return overflowX != Overflow::Visible || overflowY != Overflow::Visible; }
    float usedLineHeight() const { return lineHeight >= 0.0f ? lineHeight : fontSize * 1.2f; }

    // The computed value of a custom property ("--accent"), or null.
    const std::string* customProperty(const Atom& name) const {
        return customProperties ? customProperties->find(name) : nullptr;
    }

    // Copies only the inherited properties from `parent`.
    void inheritFrom(const ComputedStyle& parent);

    // What changed between two styles, for invalidation.
    struct Diff {
        // The element generates different boxes, or takes part in its parent's
        // layout in another way: display, leaving or entering the flow.
        bool boxes = false;
        // The same, when it is an inline element in a text: see leavesItsText().
        bool boxesInText = false;
        bool layout = false; // needs a new layout pass
        bool text = false;   // the text it contains has to be shaped again
        bool paint = false;  // has to be redrawn
        // Everything inside has to be redrawn with it, because it is composited,
        // ordered or clipped together with the element.
        bool paintSubtree = false;
        bool inheritedChanged = false;
        bool any() const { return boxes || boxesInText || layout || text || paint || paintSubtree || inheritedChanged; }
    };
    static Diff diff(const ComputedStyle& before, const ComputedStyle& after);

    // The style every element starts from (CSS initial values).
    static const ComputedStyle& initial();
};

} // namespace xgu::css
