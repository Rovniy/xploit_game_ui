#include "css/Animation.h"

#include "css/Blend.h"
#include "css/ComputedStyle.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace xgu::css {
namespace {

// Solves the cubic Bézier for y at the given x, the way CSS easing works.
// Newton first, bisection as a fallback, which is what browsers do.
float solveBezier(float x, float x1, float y1, float x2, float y2) {
    const auto curve = [](float a, float b, float t) {
        const float inverse = 1.0f - t;
        return 3.0f * inverse * inverse * t * a + 3.0f * inverse * t * t * b + t * t * t;
    };
    const auto slope = [](float a, float b, float t) {
        const float inverse = 1.0f - t;
        return 3.0f * inverse * inverse * a + 6.0f * inverse * t * (b - a) + 3.0f * t * t * (1.0f - b);
    };

    float t = x;
    for (int i = 0; i < 8; ++i) {
        const float error = curve(x1, x2, t) - x;
        if (std::fabs(error) < 1e-4f) {
            return curve(y1, y2, t);
        }
        const float derivative = slope(x1, x2, t);
        if (std::fabs(derivative) < 1e-6f) {
            break;
        }
        t -= error / derivative;
    }
    float low = 0.0f;
    float high = 1.0f;
    t = x;
    for (int i = 0; i < 24; ++i) {
        const float value = curve(x1, x2, t);
        if (std::fabs(value - x) < 1e-4f) {
            break;
        }
        if (value > x) {
            high = t;
        } else {
            low = t;
        }
        t = (low + high) * 0.5f;
    }
    return curve(y1, y2, t);
}

// Does `copy` to each layer of the background that both have.
template <typename Copy>
void copyLayers(const StyleValues& from, StyleValues& out, Copy copy) {
    const size_t count = std::min(from.backgroundCount(), out.backgroundCount());
    for (size_t i = 0; i < count; ++i) {
        copy(out.backgroundLayer(i), from.backgroundLayer(i));
    }
}

} // namespace

float TimingFunction::evaluate(float t) const {
    t = std::clamp(t, 0.0f, 1.0f);
    switch (kind) {
    case TimingKind::Linear:
        return t;
    case TimingKind::Ease:
        return solveBezier(t, 0.25f, 0.1f, 0.25f, 1.0f);
    case TimingKind::EaseIn:
        return solveBezier(t, 0.42f, 0.0f, 1.0f, 1.0f);
    case TimingKind::EaseOut:
        return solveBezier(t, 0.0f, 0.0f, 0.58f, 1.0f);
    case TimingKind::EaseInOut:
        return solveBezier(t, 0.42f, 0.0f, 0.58f, 1.0f);
    case TimingKind::CubicBezier:
        return solveBezier(t, x1, y1, x2, y2);
    }
    return t;
}

const std::vector<PropertyId>& animatableProperties() {
    static const std::vector<PropertyId> properties = {
        PropertyId::Opacity,        PropertyId::Color,          PropertyId::BackgroundColor,
        PropertyId::Width,          PropertyId::Height,         PropertyId::MinWidth,
        PropertyId::MinHeight,      PropertyId::MaxWidth,       PropertyId::MaxHeight,
        PropertyId::Top,            PropertyId::Right,          PropertyId::Bottom,
        PropertyId::Left,           PropertyId::MarginTop,      PropertyId::MarginRight,
        PropertyId::MarginBottom,   PropertyId::MarginLeft,     PropertyId::PaddingTop,
        PropertyId::PaddingRight,   PropertyId::PaddingBottom,  PropertyId::PaddingLeft,
        PropertyId::BorderTopWidth, PropertyId::BorderRightWidth, PropertyId::BorderBottomWidth,
        PropertyId::BorderLeftWidth, PropertyId::BorderTopColor, PropertyId::BorderRightColor,
        PropertyId::BorderBottomColor, PropertyId::BorderLeftColor, PropertyId::BorderTopLeftRadius,
        PropertyId::BorderTopRightRadius, PropertyId::BorderBottomRightRadius,
        PropertyId::BorderBottomLeftRadius, PropertyId::FontSize, PropertyId::LetterSpacing,
        PropertyId::Transform,      PropertyId::FlexGrow,       PropertyId::FlexShrink,
        PropertyId::RowGap,         PropertyId::ColumnGap,      PropertyId::Visibility,
        PropertyId::Filter,         PropertyId::BackdropFilter, PropertyId::ClipPath,
        PropertyId::OutlineWidth,   PropertyId::OutlineColor,   PropertyId::OutlineOffset,
    };
    return properties;
}

bool isAnimatable(PropertyId property) {
    static const std::array<bool, kPropertyCount> flags = [] {
        std::array<bool, kPropertyCount> result{};
        for (const PropertyId id : animatableProperties()) {
            result[static_cast<size_t>(id)] = true;
        }
        return result;
    }();
    return flags[static_cast<size_t>(property)];
}

bool blendProperty(PropertyId property, const StyleValues& from, const StyleValues& to, float t, StyleValues& out) {
    switch (property) {
    case PropertyId::Opacity:
        out.opacity = lerp(from.opacity, to.opacity, t);
        return true;
    case PropertyId::Color:
        out.color = blendColor(from.color, to.color, t);
        return true;
    case PropertyId::BackgroundColor:
        out.backgroundColor = blendColor(from.backgroundColor, to.backgroundColor, t);
        return true;
    case PropertyId::Width:
        out.width = blendLength(from.width, to.width, t);
        return true;
    case PropertyId::Height:
        out.height = blendLength(from.height, to.height, t);
        return true;
    case PropertyId::MinWidth:
        out.minWidth = blendLength(from.minWidth, to.minWidth, t);
        return true;
    case PropertyId::MinHeight:
        out.minHeight = blendLength(from.minHeight, to.minHeight, t);
        return true;
    case PropertyId::MaxWidth:
        out.maxWidth = blendLength(from.maxWidth, to.maxWidth, t);
        return true;
    case PropertyId::MaxHeight:
        out.maxHeight = blendLength(from.maxHeight, to.maxHeight, t);
        return true;
    case PropertyId::Top:
        out.inset[kTop] = blendLength(from.inset[kTop], to.inset[kTop], t);
        return true;
    case PropertyId::Right:
        out.inset[kRight] = blendLength(from.inset[kRight], to.inset[kRight], t);
        return true;
    case PropertyId::Bottom:
        out.inset[kBottom] = blendLength(from.inset[kBottom], to.inset[kBottom], t);
        return true;
    case PropertyId::Left:
        out.inset[kLeft] = blendLength(from.inset[kLeft], to.inset[kLeft], t);
        return true;
    case PropertyId::MarginTop:
        out.margin[kTop] = blendLength(from.margin[kTop], to.margin[kTop], t);
        return true;
    case PropertyId::MarginRight:
        out.margin[kRight] = blendLength(from.margin[kRight], to.margin[kRight], t);
        return true;
    case PropertyId::MarginBottom:
        out.margin[kBottom] = blendLength(from.margin[kBottom], to.margin[kBottom], t);
        return true;
    case PropertyId::MarginLeft:
        out.margin[kLeft] = blendLength(from.margin[kLeft], to.margin[kLeft], t);
        return true;
    case PropertyId::PaddingTop:
        out.padding[kTop] = blendLength(from.padding[kTop], to.padding[kTop], t);
        return true;
    case PropertyId::PaddingRight:
        out.padding[kRight] = blendLength(from.padding[kRight], to.padding[kRight], t);
        return true;
    case PropertyId::PaddingBottom:
        out.padding[kBottom] = blendLength(from.padding[kBottom], to.padding[kBottom], t);
        return true;
    case PropertyId::PaddingLeft:
        out.padding[kLeft] = blendLength(from.padding[kLeft], to.padding[kLeft], t);
        return true;
    case PropertyId::BorderTopWidth:
        out.borderWidth[kTop] = lerp(from.borderWidth[kTop], to.borderWidth[kTop], t);
        return true;
    case PropertyId::BorderRightWidth:
        out.borderWidth[kRight] = lerp(from.borderWidth[kRight], to.borderWidth[kRight], t);
        return true;
    case PropertyId::BorderBottomWidth:
        out.borderWidth[kBottom] = lerp(from.borderWidth[kBottom], to.borderWidth[kBottom], t);
        return true;
    case PropertyId::BorderLeftWidth:
        out.borderWidth[kLeft] = lerp(from.borderWidth[kLeft], to.borderWidth[kLeft], t);
        return true;
    case PropertyId::BorderTopColor:
        out.borderColor[kTop] = blendColor(from.borderColor[kTop], to.borderColor[kTop], t);
        return true;
    case PropertyId::BorderRightColor:
        out.borderColor[kRight] = blendColor(from.borderColor[kRight], to.borderColor[kRight], t);
        return true;
    case PropertyId::BorderBottomColor:
        out.borderColor[kBottom] = blendColor(from.borderColor[kBottom], to.borderColor[kBottom], t);
        return true;
    case PropertyId::BorderLeftColor:
        out.borderColor[kLeft] = blendColor(from.borderColor[kLeft], to.borderColor[kLeft], t);
        return true;
    case PropertyId::OutlineWidth:
        out.outlineWidth = lerp(from.outlineWidth, to.outlineWidth, t);
        return true;
    case PropertyId::OutlineColor:
        out.outlineColor = blendColor(from.outlineColor, to.outlineColor, t);
        return true;
    case PropertyId::OutlineOffset:
        out.outlineOffset = lerp(from.outlineOffset, to.outlineOffset, t);
        return true;
    case PropertyId::BorderTopLeftRadius:
        out.borderRadius[kTopLeft] = blendLength(from.borderRadius[kTopLeft], to.borderRadius[kTopLeft], t);
        return true;
    case PropertyId::BorderTopRightRadius:
        out.borderRadius[kTopRight] = blendLength(from.borderRadius[kTopRight], to.borderRadius[kTopRight], t);
        return true;
    case PropertyId::BorderBottomRightRadius:
        out.borderRadius[kBottomRight] = blendLength(from.borderRadius[kBottomRight], to.borderRadius[kBottomRight], t);
        return true;
    case PropertyId::BorderBottomLeftRadius:
        out.borderRadius[kBottomLeft] = blendLength(from.borderRadius[kBottomLeft], to.borderRadius[kBottomLeft], t);
        return true;
    case PropertyId::FontSize:
        out.fontSize = lerp(from.fontSize, to.fontSize, t);
        if (out.lineHeightFactor > 0.0f) {
            out.lineHeight = out.lineHeightFactor * out.fontSize;
        }
        return true;
    case PropertyId::LetterSpacing:
        out.letterSpacing = lerp(from.letterSpacing, to.letterSpacing, t);
        return true;
    case PropertyId::Transform:
        out.transformOperations = blendTransform(from.transformOperations, to.transformOperations, t);
        out.transform = composeTransform(out.transformOperations);
        return true;
    case PropertyId::Filter:
        out.filter = blendFilter(from.filter, to.filter, t);
        return true;
    case PropertyId::BackdropFilter:
        out.backdropFilter = blendFilter(from.backdropFilter, to.backdropFilter, t);
        return true;
    case PropertyId::ClipPath:
        out.clipPath = blendClipPath(from.clipPath, to.clipPath, t);
        return true;
    case PropertyId::FlexGrow:
        out.flexGrow = lerp(from.flexGrow, to.flexGrow, t);
        return true;
    case PropertyId::FlexShrink:
        out.flexShrink = lerp(from.flexShrink, to.flexShrink, t);
        return true;
    case PropertyId::RowGap:
        out.rowGap = blendLength(from.rowGap, to.rowGap, t);
        return true;
    case PropertyId::ColumnGap:
        out.columnGap = blendLength(from.columnGap, to.columnGap, t);
        return true;
    case PropertyId::Visibility:
        // Shown for as long as either end is, or a menu would vanish at the start
        // of its fade instead of at the end.
        if (t > 0.0f && t < 1.0f && (from.visibility == Visibility::Visible || to.visibility == Visibility::Visible)) {
            out.visibility = Visibility::Visible;
        } else {
            out.visibility = t < 0.5f ? from.visibility : to.visibility;
        }
        return true;
    default:
        return false;
    }
}

void copyProperty(PropertyId property, const StyleValues& from, StyleValues& out) {
    // For an animatable property, copying is a blend that has not started.
    if (blendProperty(property, from, from, 0.0f, out)) {
        return;
    }
    switch (property) {
    case PropertyId::Display:
        out.display = from.display;
        break;
    case PropertyId::Position:
        out.position = from.position;
        break;
    case PropertyId::ZIndex:
        out.zIndexAuto = from.zIndexAuto;
        out.zIndex = from.zIndex;
        break;
    case PropertyId::BorderTopStyle:
    case PropertyId::BorderRightStyle:
    case PropertyId::BorderBottomStyle:
    case PropertyId::BorderLeftStyle: {
        const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopStyle);
        out.borderStyle[side] = from.borderStyle[side];
        break;
    }
    case PropertyId::BoxSizing:
        out.boxSizing = from.boxSizing;
        break;
    case PropertyId::AspectRatio:
        out.aspectRatio = from.aspectRatio;
        break;
    case PropertyId::OverflowX:
        out.overflowX = from.overflowX;
        break;
    case PropertyId::OverflowY:
        out.overflowY = from.overflowY;
        break;
    case PropertyId::VerticalAlign:
        out.verticalAlign = from.verticalAlign;
        break;
    case PropertyId::FlexDirection:
        out.flexDirection = from.flexDirection;
        break;
    case PropertyId::FlexWrap:
        out.flexWrap = from.flexWrap;
        break;
    case PropertyId::JustifyContent:
        out.justifyContent = from.justifyContent;
        break;
    case PropertyId::AlignItems:
        out.alignItems = from.alignItems;
        break;
    case PropertyId::AlignSelf:
        out.alignSelf = from.alignSelf;
        break;
    case PropertyId::AlignContent:
        out.alignContent = from.alignContent;
        break;
    case PropertyId::JustifyItems:
        out.justifyItems = from.justifyItems;
        break;
    case PropertyId::JustifySelf:
        out.justifySelf = from.justifySelf;
        break;
    case PropertyId::GridTemplateColumns:
        writable(out.grid).columns = from.gridStyle().columns;
        break;
    case PropertyId::GridTemplateRows:
        writable(out.grid).rows = from.gridStyle().rows;
        break;
    case PropertyId::GridTemplateAreas:
        writable(out.grid).areas = from.gridStyle().areas;
        break;
    case PropertyId::GridAutoColumns:
        writable(out.grid).autoColumns = from.gridStyle().autoColumns;
        break;
    case PropertyId::GridAutoRows:
        writable(out.grid).autoRows = from.gridStyle().autoRows;
        break;
    case PropertyId::GridAutoFlow: {
        GridContainerStyle& grid = writable(out.grid);
        grid.columnFlow = from.gridStyle().columnFlow;
        grid.dense = from.gridStyle().dense;
        break;
    }
    case PropertyId::GridColumnStart:
        writable(out.gridPlacement).columnStart = from.gridLines().columnStart;
        break;
    case PropertyId::GridColumnEnd:
        writable(out.gridPlacement).columnEnd = from.gridLines().columnEnd;
        break;
    case PropertyId::GridRowStart:
        writable(out.gridPlacement).rowStart = from.gridLines().rowStart;
        break;
    case PropertyId::GridRowEnd:
        writable(out.gridPlacement).rowEnd = from.gridLines().rowEnd;
        break;
    case PropertyId::FlexBasis:
        out.flexBasis = from.flexBasis;
        break;
    case PropertyId::BackgroundImage:
        // The images decide how many layers there are.
        out.setBackgroundCount(from.backgroundCount());
        copyLayers(from, out, [](ImageLayer& to, const ImageLayer& layer) {
            to.image = layer.image;
            to.gradient = layer.gradient;
        });
        break;
    case PropertyId::BackgroundSize:
        copyLayers(from, out, [](ImageLayer& to, const ImageLayer& layer) { to.size = layer.size; });
        break;
    case PropertyId::BackgroundPosition:
        copyLayers(from, out, [](ImageLayer& to, const ImageLayer& layer) { to.position = layer.position; });
        break;
    case PropertyId::BackgroundRepeat:
        copyLayers(from, out, [](ImageLayer& to, const ImageLayer& layer) { to.repeat = layer.repeat; });
        break;
    case PropertyId::MaskImage:
        out.mask.image = from.mask.image;
        out.mask.gradient = from.mask.gradient;
        break;
    case PropertyId::MaskSize:
        out.mask.size = from.mask.size;
        break;
    case PropertyId::MaskPosition:
        out.mask.position = from.mask.position;
        break;
    case PropertyId::MaskRepeat:
        out.mask.repeat = from.mask.repeat;
        break;
    case PropertyId::ObjectFit:
        out.objectFit = from.objectFit;
        break;
    case PropertyId::BoxShadow:
        out.boxShadow = from.boxShadow;
        break;
    case PropertyId::OutlineWidth:
        out.outlineWidth = from.outlineWidth;
        break;
    case PropertyId::OutlineStyle:
        out.outlineStyle = from.outlineStyle;
        break;
    case PropertyId::OutlineColor:
        out.outlineColor = from.outlineColor;
        break;
    case PropertyId::OutlineOffset:
        out.outlineOffset = from.outlineOffset;
        break;
    case PropertyId::TransformOrigin:
        out.transformOrigin = from.transformOrigin;
        break;
    case PropertyId::PointerEvents:
        out.pointerEvents = from.pointerEvents;
        break;
    case PropertyId::Cursor:
        out.cursor = from.cursor;
        break;
    case PropertyId::ScrollbarWidth:
        out.scrollbarWidth = from.scrollbarWidth;
        break;
    case PropertyId::Content:
        out.content = from.content;
        out.contentText = from.contentText;
        out.contentUsesAttr = from.contentUsesAttr;
        break;
    case PropertyId::ScrollbarColor:
        out.scrollbarColorAuto = from.scrollbarColorAuto;
        out.scrollbarThumbColor = from.scrollbarThumbColor;
        out.scrollbarTrackColor = from.scrollbarTrackColor;
        break;
    case PropertyId::FontFamily:
        out.fontFamily = from.fontFamily;
        break;
    case PropertyId::FontWeight:
        out.fontWeight = from.fontWeight;
        break;
    case PropertyId::FontStyle:
        out.fontStyle = from.fontStyle;
        break;
    case PropertyId::LineHeight:
        out.lineHeight = from.lineHeight;
        out.lineHeightFactor = from.lineHeightFactor;
        break;
    case PropertyId::TextAlign:
        out.textAlign = from.textAlign;
        break;
    case PropertyId::TextDecorationLine:
        out.textDecorationLine = from.textDecorationLine;
        break;
    case PropertyId::TextDecorationColor:
        out.textDecorationColor = from.textDecorationColor;
        break;
    case PropertyId::TextShadow:
        out.textShadow = from.textShadow;
        break;
    case PropertyId::TextTransform:
        out.textTransform = from.textTransform;
        break;
    case PropertyId::WhiteSpace:
        out.whiteSpace = from.whiteSpace;
        break;
    case PropertyId::TextOverflow:
        out.textOverflow = from.textOverflow;
        break;
    case PropertyId::Transition:
    case PropertyId::TransitionProperty:
    case PropertyId::TransitionDuration:
    case PropertyId::TransitionTimingFunction:
    case PropertyId::TransitionDelay:
        out.transitions = from.transitions;
        break;
    case PropertyId::Animation:
    case PropertyId::AnimationName:
    case PropertyId::AnimationDuration:
    case PropertyId::AnimationTimingFunction:
    case PropertyId::AnimationDelay:
    case PropertyId::AnimationIterationCount:
    case PropertyId::AnimationDirection:
    case PropertyId::AnimationFillMode:
        out.animation = from.animation;
        break;
    default:
        break; // animatable, or not a property with a value of its own
    }
}

bool propertyEquals(PropertyId property, const StyleValues& a, const StyleValues& b) {
    switch (property) {
    case PropertyId::Opacity:
        return a.opacity == b.opacity;
    case PropertyId::Color:
        return a.color == b.color;
    case PropertyId::BackgroundColor:
        return a.backgroundColor == b.backgroundColor;
    case PropertyId::Width:
        return a.width == b.width;
    case PropertyId::Height:
        return a.height == b.height;
    case PropertyId::MinWidth:
        return a.minWidth == b.minWidth;
    case PropertyId::MinHeight:
        return a.minHeight == b.minHeight;
    case PropertyId::MaxWidth:
        return a.maxWidth == b.maxWidth;
    case PropertyId::MaxHeight:
        return a.maxHeight == b.maxHeight;
    case PropertyId::Top:
        return a.inset[kTop] == b.inset[kTop];
    case PropertyId::Right:
        return a.inset[kRight] == b.inset[kRight];
    case PropertyId::Bottom:
        return a.inset[kBottom] == b.inset[kBottom];
    case PropertyId::Left:
        return a.inset[kLeft] == b.inset[kLeft];
    case PropertyId::MarginTop:
        return a.margin[kTop] == b.margin[kTop];
    case PropertyId::MarginRight:
        return a.margin[kRight] == b.margin[kRight];
    case PropertyId::MarginBottom:
        return a.margin[kBottom] == b.margin[kBottom];
    case PropertyId::MarginLeft:
        return a.margin[kLeft] == b.margin[kLeft];
    case PropertyId::PaddingTop:
        return a.padding[kTop] == b.padding[kTop];
    case PropertyId::PaddingRight:
        return a.padding[kRight] == b.padding[kRight];
    case PropertyId::PaddingBottom:
        return a.padding[kBottom] == b.padding[kBottom];
    case PropertyId::PaddingLeft:
        return a.padding[kLeft] == b.padding[kLeft];
    case PropertyId::BorderTopWidth:
        return a.borderWidth[kTop] == b.borderWidth[kTop];
    case PropertyId::BorderRightWidth:
        return a.borderWidth[kRight] == b.borderWidth[kRight];
    case PropertyId::BorderBottomWidth:
        return a.borderWidth[kBottom] == b.borderWidth[kBottom];
    case PropertyId::BorderLeftWidth:
        return a.borderWidth[kLeft] == b.borderWidth[kLeft];
    case PropertyId::BorderTopColor:
        return a.borderColor[kTop] == b.borderColor[kTop];
    case PropertyId::BorderRightColor:
        return a.borderColor[kRight] == b.borderColor[kRight];
    case PropertyId::BorderBottomColor:
        return a.borderColor[kBottom] == b.borderColor[kBottom];
    case PropertyId::BorderLeftColor:
        return a.borderColor[kLeft] == b.borderColor[kLeft];
    case PropertyId::OutlineWidth:
        return a.outlineWidth == b.outlineWidth;
    case PropertyId::OutlineColor:
        return a.outlineColor == b.outlineColor;
    case PropertyId::OutlineOffset:
        return a.outlineOffset == b.outlineOffset;
    case PropertyId::BorderTopLeftRadius:
        return a.borderRadius[kTopLeft] == b.borderRadius[kTopLeft];
    case PropertyId::BorderTopRightRadius:
        return a.borderRadius[kTopRight] == b.borderRadius[kTopRight];
    case PropertyId::BorderBottomRightRadius:
        return a.borderRadius[kBottomRight] == b.borderRadius[kBottomRight];
    case PropertyId::BorderBottomLeftRadius:
        return a.borderRadius[kBottomLeft] == b.borderRadius[kBottomLeft];
    case PropertyId::FontSize:
        return a.fontSize == b.fontSize;
    case PropertyId::LetterSpacing:
        return a.letterSpacing == b.letterSpacing;
    case PropertyId::Transform:
        // Not the matrices: rotate(0deg) and rotate(360deg) share one.
        return a.transformOperations == b.transformOperations;
    case PropertyId::Filter:
        return a.filter == b.filter;
    case PropertyId::BackdropFilter:
        return a.backdropFilter == b.backdropFilter;
    case PropertyId::ClipPath:
        return a.clipPath == b.clipPath;
    case PropertyId::FlexGrow:
        return a.flexGrow == b.flexGrow;
    case PropertyId::FlexShrink:
        return a.flexShrink == b.flexShrink;
    case PropertyId::RowGap:
        return a.rowGap == b.rowGap;
    case PropertyId::ColumnGap:
        return a.columnGap == b.columnGap;
    case PropertyId::Visibility:
        return a.visibility == b.visibility;
    default:
        return true; // not animatable, so never "changed" for our purposes
    }
}

} // namespace xgu::css
