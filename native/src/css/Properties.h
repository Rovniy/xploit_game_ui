#pragma once

#include "core/Atom.h"

#include <cstdint>
#include <string_view>

namespace xgu::css {

// Longhand properties the engine supports. Shorthands are expanded at parse
// time, so the cascade only ever sees these.
//
// Scope note (docs/css-support.md): this is the subset a game UI needs, not all
// of CSS. Anything outside it is dropped with a warning when EnableDebug is on.
enum class PropertyId : uint8_t {
    Invalid = 0,

    // box
    Display,
    Position,
    Top,
    Right,
    Bottom,
    Left,
    ZIndex,
    Width,
    Height,
    MinWidth,
    MinHeight,
    MaxWidth,
    MaxHeight,
    MarginTop,
    MarginRight,
    MarginBottom,
    MarginLeft,
    PaddingTop,
    PaddingRight,
    PaddingBottom,
    PaddingLeft,
    BorderTopWidth,
    BorderRightWidth,
    BorderBottomWidth,
    BorderLeftWidth,
    BorderTopStyle,
    BorderRightStyle,
    BorderBottomStyle,
    BorderLeftStyle,
    BorderTopColor,
    BorderRightColor,
    BorderBottomColor,
    BorderLeftColor,
    BorderTopLeftRadius,
    BorderTopRightRadius,
    BorderBottomRightRadius,
    BorderBottomLeftRadius,
    BoxSizing,
    AspectRatio,
    OverflowX,
    OverflowY,
    VerticalAlign,

    // flexbox
    FlexDirection,
    FlexWrap,
    JustifyContent,
    AlignItems,
    AlignSelf,
    AlignContent,
    FlexGrow,
    FlexShrink,
    FlexBasis,
    RowGap,
    ColumnGap,

    // grid (the gaps and align-* above count too)
    JustifyItems,
    JustifySelf,
    GridTemplateColumns,
    GridTemplateRows,
    GridTemplateAreas,
    GridAutoColumns,
    GridAutoRows,
    GridAutoFlow,
    GridColumnStart,
    GridColumnEnd,
    GridRowStart,
    GridRowEnd,

    // painting
    BackgroundColor,
    BackgroundImage,
    BackgroundSize,
    BackgroundPosition,
    BackgroundRepeat,
    MaskImage,
    MaskSize,
    MaskPosition,
    MaskRepeat,
    ClipPath,
    Filter,
    BackdropFilter,
    ObjectFit,
    Color,
    Opacity,
    BoxShadow,
    OutlineWidth,
    OutlineStyle,
    OutlineColor,
    OutlineOffset,
    Visibility,
    Transform,
    TransformOrigin,
    PointerEvents,
    Cursor,
    ScrollbarWidth,
    ScrollbarColor,
    Content,

    // text (inherited)
    FontFamily,
    FontSize,
    FontWeight,
    FontStyle,
    LineHeight,
    LetterSpacing,
    TextAlign,
    TextDecorationLine,
    TextDecorationColor,
    TextShadow,
    TextTransform,
    WhiteSpace,
    TextOverflow,

    // Animation. The first of each group holds the whole value, because reading
    // it back has to give it in one piece; the others override a part of it.
    Transition,
    TransitionProperty,
    TransitionDuration,
    TransitionTimingFunction,
    TransitionDelay,
    Animation,
    AnimationName,
    AnimationDuration,
    AnimationTimingFunction,
    AnimationDelay,
    AnimationIterationCount,
    AnimationDirection,
    AnimationFillMode,

    // Every "--name": the declaration says which.
    Custom,

    Count,
};

constexpr size_t kPropertyCount = static_cast<size_t>(PropertyId::Count);

struct PropertyMeta {
    std::string_view name;
    bool inherited = false;
    // Changing this property needs a new layout pass (otherwise paint suffices).
    bool affectsLayout = true;
};

const PropertyMeta& propertyMeta(PropertyId id);
// Case-insensitive; returns PropertyId::Invalid for unknown names. Knows the
// -webkit- names of the properties that style sheets still write both ways.
PropertyId propertyFromName(std::string_view name);
std::string_view propertyName(PropertyId id);
bool propertyIsInherited(PropertyId id);
bool propertyAffectsLayout(PropertyId id);

} // namespace xgu::css
