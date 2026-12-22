// Every longhand, one row each. PropertyTable.h says what the parts of a row are,
// PropertyRows.h has the kinds of rows, and CONTRIBUTING.md says how to add a property.

#include "css/PropertyTable.h"

#include "css/PropertyRows.h"
#include "dom/Element.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace xgu::css {
namespace {

using namespace rows;

// --- the words ----------------------------------------------------------------------

constexpr Word<Display> kDisplays[] = {
    {"block", Display::Block}, {"inline", Display::Inline}, {"inline-block", Display::InlineBlock},
    {"flex", Display::Flex}, {"inline-flex", Display::InlineFlex}, {"grid", Display::Grid},
    {"inline-grid", Display::InlineGrid}, {"none", Display::None}, {"contents", Display::Contents}};
constexpr Word<PositionType> kPositions[] = {
    {"static", PositionType::Static}, {"relative", PositionType::Relative}, {"absolute", PositionType::Absolute},
    {"fixed", PositionType::Fixed}};
constexpr Word<BoxSizing> kBoxSizings[] = {
    {"content-box", BoxSizing::ContentBox}, {"border-box", BoxSizing::BorderBox}};
constexpr Word<Overflow> kOverflows[] = {
    {"visible", Overflow::Visible}, {"hidden", Overflow::Hidden}, {"scroll", Overflow::Scroll},
    {"auto", Overflow::Auto}, {"clip", Overflow::Hidden}};
constexpr Word<VerticalAlign> kVerticalAligns[] = {
    {"baseline", VerticalAlign::Baseline}, {"top", VerticalAlign::Top}, {"middle", VerticalAlign::Middle},
    {"bottom", VerticalAlign::Bottom}};
constexpr Word<BorderStyle> kBorderStyles[] = {
    {"none", BorderStyle::None}, {"hidden", BorderStyle::Hidden}, {"solid", BorderStyle::Solid},
    {"dashed", BorderStyle::Dashed}, {"dotted", BorderStyle::Dotted}, {"double", BorderStyle::Double}};
// auto is the focus ring of the platform; it is drawn solid.
constexpr Word<BorderStyle> kOutlineStyles[] = {
    {"none", BorderStyle::None}, {"auto", BorderStyle::Auto}, {"solid", BorderStyle::Solid},
    {"dashed", BorderStyle::Dashed}, {"dotted", BorderStyle::Dotted}, {"double", BorderStyle::Double}};

constexpr Word<FlexDirection> kFlexDirections[] = {
    {"row", FlexDirection::Row}, {"row-reverse", FlexDirection::RowReverse}, {"column", FlexDirection::Column},
    {"column-reverse", FlexDirection::ColumnReverse}};
constexpr Word<FlexWrap> kFlexWraps[] = {
    {"nowrap", FlexWrap::NoWrap}, {"wrap", FlexWrap::Wrap}, {"wrap-reverse", FlexWrap::WrapReverse}};
constexpr Word<Justify> kJustifyContents[] = {
    {"normal", Justify::Normal}, {"flex-start", Justify::FlexStart}, {"start", Justify::FlexStart},
    {"left", Justify::FlexStart}, {"flex-end", Justify::FlexEnd}, {"end", Justify::FlexEnd},
    {"right", Justify::FlexEnd}, {"center", Justify::Center}, {"stretch", Justify::Stretch},
    {"space-between", Justify::SpaceBetween}, {"space-around", Justify::SpaceAround},
    {"space-evenly", Justify::SpaceEvenly}};
// Auto is `normal` for a container and `auto` for an item; what it means depends on
// the container.
constexpr Word<Align> kAlignItems[] = {
    {"normal", Align::Auto}, {"auto", Align::Auto}, {"flex-start", Align::FlexStart}, {"start", Align::FlexStart},
    {"self-start", Align::FlexStart}, {"flex-end", Align::FlexEnd}, {"end", Align::FlexEnd},
    {"self-end", Align::FlexEnd}, {"center", Align::Center}, {"stretch", Align::Stretch},
    {"baseline", Align::Baseline}};
constexpr Word<Align> kAlignSelfs[] = {
    {"auto", Align::Auto}, {"normal", Align::Auto}, {"flex-start", Align::FlexStart}, {"start", Align::FlexStart},
    {"self-start", Align::FlexStart}, {"flex-end", Align::FlexEnd}, {"end", Align::FlexEnd},
    {"self-end", Align::FlexEnd}, {"center", Align::Center}, {"stretch", Align::Stretch},
    {"baseline", Align::Baseline}};
constexpr Word<Align> kAlignContents[] = {
    {"normal", Align::Auto}, {"flex-start", Align::FlexStart}, {"start", Align::FlexStart},
    {"flex-end", Align::FlexEnd}, {"end", Align::FlexEnd}, {"center", Align::Center}, {"stretch", Align::Stretch},
    {"space-between", Align::SpaceBetween}, {"space-around", Align::SpaceAround},
    {"space-evenly", Align::SpaceEvenly}};
constexpr Word<Align> kJustifyItems[] = {
    {"normal", Align::Auto}, {"legacy", Align::Auto}, {"flex-start", Align::FlexStart}, {"start", Align::FlexStart},
    {"self-start", Align::FlexStart}, {"left", Align::FlexStart}, {"flex-end", Align::FlexEnd},
    {"end", Align::FlexEnd}, {"self-end", Align::FlexEnd}, {"right", Align::FlexEnd}, {"center", Align::Center},
    {"stretch", Align::Stretch}, {"baseline", Align::Baseline}};
constexpr Word<Align> kJustifySelfs[] = {
    {"auto", Align::Auto}, {"normal", Align::Auto}, {"flex-start", Align::FlexStart}, {"start", Align::FlexStart},
    {"self-start", Align::FlexStart}, {"left", Align::FlexStart}, {"flex-end", Align::FlexEnd},
    {"end", Align::FlexEnd}, {"self-end", Align::FlexEnd}, {"right", Align::FlexEnd}, {"center", Align::Center},
    {"stretch", Align::Stretch}, {"baseline", Align::Baseline}};

constexpr Word<ObjectFit> kObjectFits[] = {
    {"fill", ObjectFit::Fill}, {"contain", ObjectFit::Contain}, {"cover", ObjectFit::Cover},
    {"none", ObjectFit::None}, {"scale-down", ObjectFit::ScaleDown}};
constexpr Word<Visibility> kVisibilities[] = {
    {"visible", Visibility::Visible}, {"hidden", Visibility::Hidden}, {"collapse", Visibility::Collapse}};
constexpr Word<PointerEvents> kPointerEvents[] = {{"auto", PointerEvents::Auto}, {"none", PointerEvents::None}};
constexpr Word<ScrollbarWidth> kScrollbarWidths[] = {
    {"auto", ScrollbarWidth::Auto}, {"thin", ScrollbarWidth::Thin}, {"none", ScrollbarWidth::None}};

constexpr Word<FontStyle> kFontStyles[] = {
    {"normal", FontStyle::Normal}, {"italic", FontStyle::Italic}, {"oblique", FontStyle::Oblique}};
constexpr Word<TextAlign> kTextAligns[] = {
    {"start", TextAlign::Start}, {"left", TextAlign::Left}, {"right", TextAlign::Right},
    {"center", TextAlign::Center}, {"justify", TextAlign::Justify}, {"end", TextAlign::Right}};
constexpr Word<TextTransform> kTextTransforms[] = {
    {"none", TextTransform::None}, {"uppercase", TextTransform::Uppercase}, {"lowercase", TextTransform::Lowercase},
    {"capitalize", TextTransform::Capitalize}};
constexpr Word<WhiteSpace> kWhiteSpaces[] = {
    {"normal", WhiteSpace::Normal}, {"nowrap", WhiteSpace::NoWrap}, {"pre", WhiteSpace::Pre},
    {"pre-wrap", WhiteSpace::PreWrap}, {"pre-line", WhiteSpace::PreLine}};
constexpr Word<TextOverflow> kTextOverflows[] = {
    {"clip", TextOverflow::Clip}, {"ellipsis", TextOverflow::Ellipsis}};

constexpr Word<AnimationDirection> kDirections[] = {
    {"normal", AnimationDirection::Normal}, {"reverse", AnimationDirection::Reverse},
    {"alternate", AnimationDirection::Alternate}, {"alternate-reverse", AnimationDirection::AlternateReverse}};
constexpr Word<AnimationFillMode> kFillModes[] = {
    {"none", AnimationFillMode::None}, {"forwards", AnimationFillMode::Forwards},
    {"backwards", AnimationFillMode::Backwards}, {"both", AnimationFillMode::Both}};
// --- the parts that only one property has -------------------------------------------

std::string layerImage(const ImageLayer& layer, const LengthContext&) { return imageText(layer); }
std::string layerSize(const ImageLayer& layer, const LengthContext& lengths) { return sizeText(layer.size, lengths); }
std::string layerRepeat(const ImageLayer& layer, const LengthContext&) { return repeatText(layer.repeat); }
std::string layerPosition(const ImageLayer& layer, const LengthContext& lengths) {
    return lengthText(layer.position[0], lengths) + " " + lengthText(layer.position[1], lengths);
}

void applyGridFlow(const CssValue& value, StyleBuilder& builder) {
    const auto has = [&value](std::string_view word) {
        return std::any_of(value.items.begin(), value.items.end(),
                           [word](const CssValue& item) { return keywordIs(item, word); });
    };
    GridContainerStyle& grid = writable(builder.style.grid);
    grid.columnFlow = has("column");
    grid.dense = has("dense");
}

void applyZIndex(const CssValue& value, StyleBuilder& builder) {
    builder.style.zIndexAuto = value.isKeyword();
    // 2147483647, the z-index of everything that has to be on top, is rounded up by a
    // float and would come out negative.
    builder.style.zIndex =
        value.isKeyword() ? 0 : static_cast<int>(std::clamp(value.length.value, -2147483648.0f, 2147483520.0f));
}

void applyContent(const CssValue& value, StyleBuilder& builder) {
    ComputedStyle& style = builder.style;
    style.contentText.clear();
    style.contentUsesAttr = false;
    if (value.type != ValueType::List) {
        style.content = keywordIs(value, "none") ? ContentKind::None : ContentKind::Normal;
        return;
    }
    style.content = ContentKind::Text;
    for (const CssValue& item : value.items) {
        if (item.type == ValueType::String) {
            style.contentText += item.text;
            continue;
        }
        style.contentUsesAttr = true;
        if (const std::string* text = builder.element.getAttribute(item.items.front().keyword)) {
            style.contentText += *text;
        }
    }
}

std::string contentText(const S& style, const LengthContext&) {
    if (style.content != ContentKind::Text) {
        return style.content == ContentKind::None ? "none" : "normal";
    }
    std::string text = "\"";
    for (const char c : style.contentText) {
        if (c == '"' || c == '\\') {
            text += '\\';
        }
        text += c;
    }
    return text + '"';
}

void applyScrollbarColor(const CssValue& value, StyleBuilder& builder) {
    ComputedStyle& style = builder.style;
    style.scrollbarColorAuto = value.type != ValueType::List || value.items.size() != 2;
    if (!style.scrollbarColorAuto) {
        // currentcolor is the element's own, and inherited as that colour.
        style.scrollbarThumbColor = value.items[0].isColor() ? value.items[0].color : style.color;
        style.scrollbarTrackColor = value.items[1].isColor() ? value.items[1].color : style.color;
    }
}

// Shown for as long as either end is, or a menu would vanish at the start of its
// fade instead of at the end.
void blendVisibility(const S& from, const S& to, float t, S& out) {
    if (t > 0.0f && t < 1.0f && (from.visibility == Visibility::Visible || to.visibility == Visibility::Visible)) {
        out.visibility = Visibility::Visible;
    } else {
        out.visibility = t < 0.5f ? from.visibility : to.visibility;
    }
}

// computeStyle() applies this one and `color` before the others. A percentage or an
// em is one of the parent's size, which `lengths` has until then.
void applyFontSize(const CssValue& value, StyleBuilder& builder) {
    const float parentSize = builder.parent.fontSize;
    builder.style.fontSize = value.length.isPercent()
                                 ? parentSize * value.length.value / 100.0f
                                 : resolveAgainst(value.length, parentSize, builder.lengths, builder.style.fontSize);
}

void applyLineHeight(const CssValue& value, StyleBuilder& builder) {
    ComputedStyle& style = builder.style;
    style.lineHeightFactor = 0.0f;
    if (value.isKeyword()) {
        style.lineHeight = -1.0f;
    } else if (value.length.unit == LengthUnit::Number) {
        style.lineHeightFactor = value.length.value;
        style.lineHeight = 0.0f; // the factor decides when all declarations are through
    } else {
        style.lineHeight = resolveAgainst(value.length, style.fontSize, builder.lengths);
    }
}

void applyDecorationLine(const CssValue& value, StyleBuilder& builder) {
    uint8_t lines = kDecorationNone;
    for (const CssValue& item : value.items) {
        if (keywordIs(item, "underline")) lines |= kDecorationUnderline;
        if (keywordIs(item, "overline")) lines |= kDecorationOverline;
        if (keywordIs(item, "line-through")) lines |= kDecorationLineThrough;
    }
    builder.style.textDecorationLine = lines;
}

template <typename Format> std::string transitionsText(const S& style, const char* initial, Format format) {
    return style.transitions.empty() ? initial : listText(style.transitions, format);
}
std::string transitionTarget(const TransitionSpec& spec) {
    return spec.all ? std::string("all") : std::string(propertyName(spec.property));
}

// --- the table ----------------------------------------------------------------------

constexpr uint8_t kTextLayout = kText | kLayout;

template <typename... Places> struct Table {
    constexpr explicit Table(const Row<Places>&... row) : rows{row...} {}
    PropertyRow rows[sizeof...(Places)];
};

// In the order of PropertyId.
constexpr Table kTable(
    // box
    keywords<In<&S::display>, kDisplays>(Id::Display, "display", kBoxes),
    keywords<In<&S::position>, kPositions>(Id::Position, "position", kLayout | kPaintSubtree),
    length<In<&S::inset, kTop>, kAuto | kNegative>(Id::Top, "top", kLayout),
    length<In<&S::inset, kRight>, kAuto | kNegative>(Id::Right, "right", kLayout),
    length<In<&S::inset, kBottom>, kAuto | kNegative>(Id::Bottom, "bottom", kLayout),
    length<In<&S::inset, kLeft>, kAuto | kNegative>(Id::Left, "left", kLayout),
    row<All<In<&S::zIndexAuto>, In<&S::zIndex>>>(Id::ZIndex, "z-index", kPaintSubtree)
        .parsedBy(normalizeZIndex)
        .appliedBy(applyZIndex)
        .writtenBy([](const S& s, const LengthContext&) { return s.zIndexAuto ? "auto" : std::to_string(s.zIndex); }),
    length<In<&S::width>, kAuto | kFitContent>(Id::Width, "width", kLayout),
    length<In<&S::height>, kAuto | kFitContent>(Id::Height, "height", kLayout),
    length<In<&S::minWidth>, kAuto>(Id::MinWidth, "min-width", kLayout),
    length<In<&S::minHeight>, kAuto>(Id::MinHeight, "min-height", kLayout),
    length<In<&S::maxWidth>, kNone>(Id::MaxWidth, "max-width", kLayout),
    length<In<&S::maxHeight>, kNone>(Id::MaxHeight, "max-height", kLayout),
    length<In<&S::margin, kTop>, kAuto | kNegative>(Id::MarginTop, "margin-top", kLayout),
    length<In<&S::margin, kRight>, kAuto | kNegative>(Id::MarginRight, "margin-right", kLayout),
    length<In<&S::margin, kBottom>, kAuto | kNegative>(Id::MarginBottom, "margin-bottom", kLayout),
    length<In<&S::margin, kLeft>, kAuto | kNegative>(Id::MarginLeft, "margin-left", kLayout),
    length<In<&S::padding, kTop>>(Id::PaddingTop, "padding-top", kLayout),
    length<In<&S::padding, kRight>>(Id::PaddingRight, "padding-right", kLayout),
    length<In<&S::padding, kBottom>>(Id::PaddingBottom, "padding-bottom", kLayout),
    length<In<&S::padding, kLeft>>(Id::PaddingLeft, "padding-left", kLayout),
    lineWidth<In<&S::borderWidth, kTop>>(Id::BorderTopWidth, "border-top-width", kLayout),
    lineWidth<In<&S::borderWidth, kRight>>(Id::BorderRightWidth, "border-right-width", kLayout),
    lineWidth<In<&S::borderWidth, kBottom>>(Id::BorderBottomWidth, "border-bottom-width", kLayout),
    lineWidth<In<&S::borderWidth, kLeft>>(Id::BorderLeftWidth, "border-left-width", kLayout),
    keywords<In<&S::borderStyle, kTop>, kBorderStyles>(Id::BorderTopStyle, "border-top-style", kPaint),
    keywords<In<&S::borderStyle, kRight>, kBorderStyles>(Id::BorderRightStyle, "border-right-style", kPaint),
    keywords<In<&S::borderStyle, kBottom>, kBorderStyles>(Id::BorderBottomStyle, "border-bottom-style", kPaint),
    keywords<In<&S::borderStyle, kLeft>, kBorderStyles>(Id::BorderLeftStyle, "border-left-style", kPaint),
    lineColor<In<&S::borderColor, kTop>>(Id::BorderTopColor, "border-top-color", kPaint),
    lineColor<In<&S::borderColor, kRight>>(Id::BorderRightColor, "border-right-color", kPaint),
    lineColor<In<&S::borderColor, kBottom>>(Id::BorderBottomColor, "border-bottom-color", kPaint),
    lineColor<In<&S::borderColor, kLeft>>(Id::BorderLeftColor, "border-left-color", kPaint),
    length<In<&S::borderRadius, kTopLeft>>(Id::BorderTopLeftRadius, "border-top-left-radius", kPaint),
    length<In<&S::borderRadius, kTopRight>>(Id::BorderTopRightRadius, "border-top-right-radius", kPaint),
    length<In<&S::borderRadius, kBottomRight>>(Id::BorderBottomRightRadius, "border-bottom-right-radius", kPaint),
    length<In<&S::borderRadius, kBottomLeft>>(Id::BorderBottomLeftRadius, "border-bottom-left-radius", kPaint),
    keywords<In<&S::boxSizing>, kBoxSizings>(Id::BoxSizing, "box-sizing", kLayout),
    row<In<&S::aspectRatio>>(Id::AspectRatio, "aspect-ratio", kLayout)
        .parsedBy(normalizeAspectRatio)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.aspectRatio = value.isLength() ? value.length.value : 0.0f;
        })
        .writtenBy([](const S& s, const LengthContext&) {
            return s.aspectRatio > 0.0f ? numberText(s.aspectRatio) : "auto";
        }),
    keywords<In<&S::overflowX>, kOverflows>(Id::OverflowX, "overflow-x", kLayout | kPaintSubtree),
    keywords<In<&S::overflowY>, kOverflows>(Id::OverflowY, "overflow-y", kLayout | kPaintSubtree),
    keywords<In<&S::verticalAlign>, kVerticalAligns>(Id::VerticalAlign, "vertical-align", kLayout),

    // flexbox
    keywords<In<&S::flexDirection>, kFlexDirections>(Id::FlexDirection, "flex-direction", kLayout),
    keywords<In<&S::flexWrap>, kFlexWraps>(Id::FlexWrap, "flex-wrap", kLayout),
    keywords<In<&S::justifyContent>, kJustifyContents>(Id::JustifyContent, "justify-content", kLayout),
    keywords<In<&S::alignItems>, kAlignItems>(Id::AlignItems, "align-items", kLayout),
    keywords<In<&S::alignSelf>, kAlignSelfs>(Id::AlignSelf, "align-self", kLayout),
    keywords<In<&S::alignContent>, kAlignContents>(Id::AlignContent, "align-content", kLayout),
    number<In<&S::flexGrow>>(Id::FlexGrow, "flex-grow", kLayout),
    number<In<&S::flexShrink>>(Id::FlexShrink, "flex-shrink", kLayout),
    length<In<&S::flexBasis>, kAuto>(Id::FlexBasis, "flex-basis", kLayout).still(),
    length<In<&S::rowGap>>(Id::RowGap, "row-gap", kLayout),
    length<In<&S::columnGap>>(Id::ColumnGap, "column-gap", kLayout),

    // grid
    keywords<In<&S::justifyItems>, kJustifyItems>(Id::JustifyItems, "justify-items", kLayout),
    keywords<In<&S::justifySelf>, kJustifySelfs>(Id::JustifySelf, "justify-self", kLayout),
    gridTracks<InGrid<&GridContainerStyle::columns>>(Id::GridTemplateColumns, "grid-template-columns"),
    gridTracks<InGrid<&GridContainerStyle::rows>>(Id::GridTemplateRows, "grid-template-rows"),
    row<InGrid<&GridContainerStyle::areas>>(Id::GridTemplateAreas, "grid-template-areas", kLayout)
        .parsedBy(normalizeGridAreas)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            parseGridAreas(value.items, writable(builder.style.grid).areas);
        })
        .writtenBy([](const S& s, const LengthContext&) { return gridAreasText(s.gridStyle().areas); }),
    gridSizes<InGrid<&GridContainerStyle::autoColumns>>(Id::GridAutoColumns, "grid-auto-columns"),
    gridSizes<InGrid<&GridContainerStyle::autoRows>>(Id::GridAutoRows, "grid-auto-rows"),
    row<All<InGrid<&GridContainerStyle::columnFlow>, InGrid<&GridContainerStyle::dense>>>(
        Id::GridAutoFlow, "grid-auto-flow", kLayout)
        .parsedBy(normalizeGridFlow)
        .appliedBy(applyGridFlow)
        .writtenBy([](const S& s, const LengthContext&) {
            return std::string(s.gridStyle().columnFlow ? "column" : "row") + (s.gridStyle().dense ? " dense" : "");
        }),
    gridLine<InPlacement<&GridPlacement::columnStart>>(Id::GridColumnStart, "grid-column-start"),
    gridLine<InPlacement<&GridPlacement::columnEnd>>(Id::GridColumnEnd, "grid-column-end"),
    gridLine<InPlacement<&GridPlacement::rowStart>>(Id::GridRowStart, "grid-row-start"),
    gridLine<InPlacement<&GridPlacement::rowEnd>>(Id::GridRowEnd, "grid-row-end"),

    // painting
    color<In<&S::backgroundColor>>(Id::BackgroundColor, "background-color", kPaint),
    background<Id::BackgroundImage, normalizeBackgroundImage, layerImage, LayerImages>("background-image"),
    background<Id::BackgroundSize, normalizeBackgroundSize, layerSize, InLayers<&ImageLayer::size>>("background-size"),
    background<Id::BackgroundPosition, normalizePosition, layerPosition, InLayers<&ImageLayer::position>>(
        "background-position"),
    background<Id::BackgroundRepeat, normalizeRepeat, layerRepeat, InLayers<&ImageLayer::repeat>>("background-repeat"),
    mask<normalizeMaskImage, layerImage, All<In<&S::mask, &ImageLayer::image>, In<&S::mask, &ImageLayer::gradient>>>(
        Id::MaskImage, "mask-image")
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            setImage(builder.style.mask, value, builder.style, builder.lengths);
        }),
    mask<normalizeBackgroundSize, layerSize, In<&S::mask, &ImageLayer::size>>(Id::MaskSize, "mask-size")
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.mask.size = toBackgroundSize(value);
        }),
    mask<normalizePosition, layerPosition, In<&S::mask, &ImageLayer::position>>(Id::MaskPosition, "mask-position")
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.mask.position = {value.items[0].length, value.items[1].length};
        }),
    mask<normalizeRepeat, layerRepeat, In<&S::mask, &ImageLayer::repeat>>(Id::MaskRepeat, "mask-repeat")
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.mask.repeat = toBackgroundRepeat(value);
        }),
    row<In<&S::clipPath>>(Id::ClipPath, "clip-path", kPaintSubtree)
        .parsedBy(normalizeClipPath)
        .parsedAsList(normalizeClipPathList)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.clipPath = toClipPath(value, builder.lengths);
        })
        .blendedBy([](const S& from, const S& to, float t, S& out) {
            out.clipPath = blendClipPath(from.clipPath, to.clipPath, t);
        })
        .writtenBy([](const S& s, const LengthContext& lengths) { return clipPathText(s.clipPath, lengths); }),
    filter<In<&S::filter>>(Id::Filter, "filter"),
    filter<In<&S::backdropFilter>>(Id::BackdropFilter, "backdrop-filter"),
    keywords<In<&S::objectFit>, kObjectFits>(Id::ObjectFit, "object-fit", kPaint),
    color<In<&S::color>>(Id::Color, "color", kPaint)
        .inherits()
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.color = value.isColor() ? value.color : builder.parent.color;
        }),
    number<In<&S::opacity>>(Id::Opacity, "opacity", kPaintSubtree).parsedBy(normalizeOpacity),
    row<In<&S::boxShadow>>(Id::BoxShadow, "box-shadow", kPaint)
        .parsedAsList(normalizeBoxShadow)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.boxShadow = toBoxShadows(value, builder.lengths, builder.style.color);
        })
        .writtenBy([](const S& s, const LengthContext&) { return boxShadowText(s.boxShadow); }),
    lineWidth<In<&S::outlineWidth>>(Id::OutlineWidth, "outline-width", kPaint),
    keywords<In<&S::outlineStyle>, kOutlineStyles>(Id::OutlineStyle, "outline-style", kPaint),
    lineColor<In<&S::outlineColor>>(Id::OutlineColor, "outline-color", kPaint),
    pixels<In<&S::outlineOffset>>(Id::OutlineOffset, "outline-offset", kPaint).parsedBy(normalizeOutlineOffset),
    keywords<In<&S::visibility>, kVisibilities>(Id::Visibility, "visibility", kPaint)
        .inherits()
        .blendedBy(blendVisibility),
    // The text is that of a box without a size; js/v8/ComputedStyleText.cpp knows the box.
    row<Transforms>(Id::Transform, "transform", kPaintSubtree)
        .parsedBy(normalizeTransform)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.transformOperations = toTransform(value, builder.lengths);
            builder.style.transform = composeTransform(builder.style.transformOperations);
        })
        .blendedBy([](const S& from, const S& to, float t, S& out) {
            out.transformOperations = blendTransform(from.transformOperations, to.transformOperations, t);
            out.transform = composeTransform(out.transformOperations);
        })
        .writtenBy([](const S& s, const LengthContext&) { return transformText(s.transform, 0.0f, 0.0f); }),
    row<In<&S::transformOrigin>>(Id::TransformOrigin, "transform-origin", kPaintSubtree)
        .parsedBy(normalizeTransformOrigin)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.transformOrigin = {value.items[0].length, value.items[1].length};
        })
        .writtenBy([](const S& s, const LengthContext& lengths) {
            return lengthText(s.transformOrigin[0], lengths) + " " + lengthText(s.transformOrigin[1], lengths);
        }),
    keywords<In<&S::pointerEvents>, kPointerEvents>(Id::PointerEvents, "pointer-events", kNoChange).inherits(),
    row<In<&S::cursor>>(Id::Cursor, "cursor", kNoChange)
        .inherits()
        .parsedBy(normalizeKeyword)
        .parsedAsList([](const std::vector<Group>& groups, CssValue& out, std::string&) {
            // The keyword at the end is the fallback for the url() images before it.
            return !groups.back().empty() && normalizeKeyword(groups.back(), out);
        })
        .appliedBy([](const CssValue& value, StyleBuilder& builder) { builder.style.cursor = value.keyword; })
        .writtenBy([](const S& s, const LengthContext&) { return s.cursor.empty() ? "auto" : s.cursor.string(); }),
    keywords<In<&S::scrollbarWidth>, kScrollbarWidths>(Id::ScrollbarWidth, "scrollbar-width", kPaint),
    row<All<In<&S::scrollbarColorAuto>, In<&S::scrollbarThumbColor>, In<&S::scrollbarTrackColor>>>(
        Id::ScrollbarColor, "scrollbar-color", kPaint)
        .inherits()
        .parsedBy(normalizeScrollbarColor)
        .appliedBy(applyScrollbarColor)
        .writtenBy([](const S& s, const LengthContext&) {
            return s.scrollbarColorAuto ? "auto"
                                        : colorText(s.scrollbarThumbColor) + " " + colorText(s.scrollbarTrackColor);
        }),
    // Another text of a ::before or ::after makes other boxes: StyleEngine sees to it.
    row<All<In<&S::content>, In<&S::contentText>, In<&S::contentUsesAttr>>>(Id::Content, "content", kNoChange)
        .parsedBy(normalizeContent)
        .appliedBy(applyContent)
        .writtenBy(contentText),

    // text
    row<In<&S::fontFamily>>(Id::FontFamily, "font-family", kTextLayout)
        .inherits()
        .parsedAsList([](const std::vector<Group>& groups, CssValue& out, std::string&) {
            return normalizeFontFamily(groups, out);
        })
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.fontFamily = toFontFamilies(value);
        })
        .writtenBy([](const S& s, const LengthContext&) {
            return listText(s.fontFamily, [](const std::string& family) {
                return family.find(' ') == std::string::npos ? family : "\"" + family + "\"";
            });
        }),
    pixels<FontSize>(Id::FontSize, "font-size", kTextLayout)
        .inherits()
        .with(&PropertyRow::nonNegative, true)
        .parsedBy(normalizeFontSize)
        .appliedBy(applyFontSize)
        .blendedBy([](const S& from, const S& to, float t, S& out) {
            FontSize::set(out, lerp(from.fontSize, to.fontSize, t));
        }),
    row<In<&S::fontWeight>>(Id::FontWeight, "font-weight", kTextLayout)
        .inherits()
        .parsedBy(normalizeFontWeight)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.fontWeight = static_cast<int>(value.length.value);
        })
        .writtenBy([](const S& s, const LengthContext&) { return std::to_string(s.fontWeight); }),
    keywords<In<&S::fontStyle>, kFontStyles>(Id::FontStyle, "font-style", kTextLayout).inherits(),
    row<All<In<&S::lineHeight>, In<&S::lineHeightFactor>>>(Id::LineHeight, "line-height", kTextLayout)
        .inherits()
        .with(&PropertyRow::nonNegative, true)
        .parsedBy(normalizeLineHeight)
        .appliedBy(applyLineHeight)
        .writtenBy([](const S& s, const LengthContext&) {
            return s.lineHeight >= 0.0f ? pixelText(s.lineHeight) : "normal";
        }),
    pixels<In<&S::letterSpacing>>(Id::LetterSpacing, "letter-spacing", kTextLayout)
        .inherits()
        .parsedBy(normalizeLetterSpacing)
        .writtenBy([](const S& s, const LengthContext&) {
            return s.letterSpacing == 0.0f ? "normal" : pixelText(s.letterSpacing);
        }),
    keywords<In<&S::textAlign>, kTextAligns>(Id::TextAlign, "text-align", kTextLayout).inherits(),
    row<In<&S::textDecorationLine>>(Id::TextDecorationLine, "text-decoration-line", kText)
        .parsedBy(normalizeDecorationLine)
        .appliedBy(applyDecorationLine)
        .writtenBy([](const S& s, const LengthContext&) { return decorationText(s.textDecorationLine); }),
    // Counts only where there is a line, see ComputedStyle::diff().
    lineColor<In<&S::textDecorationColor>>(Id::TextDecorationColor, "text-decoration-color", kNoChange).still(),
    row<In<&S::textShadow>>(Id::TextShadow, "text-shadow", kText)
        .inherits()
        .parsedAsList(normalizeTextShadow)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            builder.style.textShadow = toTextShadows(value, builder.lengths);
        })
        .writtenBy([](const S& s, const LengthContext&) { return textShadowText(s.textShadow, s.color); }),
    keywords<In<&S::textTransform>, kTextTransforms>(Id::TextTransform, "text-transform", kTextLayout).inherits(),
    keywords<In<&S::whiteSpace>, kWhiteSpaces>(Id::WhiteSpace, "white-space", kTextLayout).inherits(),
    keywords<In<&S::textOverflow>, kTextOverflows>(Id::TextOverflow, "text-overflow", kTextLayout),

    // animation
    timing<Id::Transition, In<&S::transitions>>("transition")
        .parsedAsList(normalizeTransition)
        .writtenBy([](const S& s, const LengthContext&) {
            return transitionsText(s, "all 0s ease 0s", [](const TransitionSpec& spec) {
                return transitionTarget(spec) + " " + secondsText(spec.durationSeconds) + " " +
                       timingText(spec.timing) + " " + secondsText(spec.delaySeconds);
            });
        }),
    timing<Id::TransitionProperty, In<&S::transitions>>("transition-property")
        .writtenBy([](const S& s, const LengthContext&) { return transitionsText(s, "all", transitionTarget); }),
    timing<Id::TransitionDuration, In<&S::transitions>>("transition-duration")
        .writtenBy([](const S& s, const LengthContext&) {
            return transitionsText(s, "0s",
                                   [](const TransitionSpec& spec) { return secondsText(spec.durationSeconds); });
        }),
    timing<Id::TransitionTimingFunction, In<&S::transitions>>("transition-timing-function")
        .writtenBy([](const S& s, const LengthContext&) {
            return transitionsText(s, "ease", [](const TransitionSpec& spec) { return timingText(spec.timing); });
        }),
    timing<Id::TransitionDelay, In<&S::transitions>>("transition-delay")
        .writtenBy([](const S& s, const LengthContext&) {
            return transitionsText(s, "0s", [](const TransitionSpec& spec) { return secondsText(spec.delaySeconds); });
        }),
    // The whole of it has no text yet, only its longhands do.
    timing<Id::Animation, In<&S::animation>>("animation")
        .parsedAsList(normalizeAnimation)
        .writtenBy([](const S&, const LengthContext&) { return std::string(); }),
    timing<Id::AnimationName, In<&S::animation>>("animation-name")
        .writtenBy([](const S& s, const LengthContext&) {
            return s.animation.name.empty() ? "none" : s.animation.name.string();
        }),
    timing<Id::AnimationDuration, In<&S::animation>>("animation-duration")
        .writtenBy([](const S& s, const LengthContext&) { return secondsText(s.animation.durationSeconds); }),
    timing<Id::AnimationTimingFunction, In<&S::animation>>("animation-timing-function")
        .writtenBy([](const S& s, const LengthContext&) { return timingText(s.animation.timing); }),
    timing<Id::AnimationDelay, In<&S::animation>>("animation-delay")
        .writtenBy([](const S& s, const LengthContext&) { return secondsText(s.animation.delaySeconds); }),
    timing<Id::AnimationIterationCount, In<&S::animation>>("animation-iteration-count")
        .writtenBy([](const S& s, const LengthContext&) {
            return s.animation.iterations < 0.0f ? "infinite" : numberText(s.animation.iterations);
        }),
    timing<Id::AnimationDirection, In<&S::animation>>("animation-direction")
        .writtenBy([](const S& s, const LengthContext&) { return wordFor<kDirections>(s.animation.direction); }),
    timing<Id::AnimationFillMode, In<&S::animation>>("animation-fill-mode")
        .writtenBy([](const S& s, const LengthContext&) { return wordFor<kFillModes>(s.animation.fill); }));

constexpr auto& kRows = kTable.rows;
constexpr size_t kRowCount = std::size(kRows);

constexpr bool isComplete() {
    for (size_t i = 0; i < kRowCount; ++i) {
        const PropertyRow& row = kRows[i];
        if (row.id != static_cast<Id>(i + 1) || row.name.empty() || (!row.parse && !row.parseList) || !row.apply ||
            !row.same || !row.copy || !row.text) {
            return false;
        }
    }
    return true;
}

static_assert(kRowCount == static_cast<size_t>(Id::Custom) - 1, "a longhand of PropertyId has no row in kTable");
static_assert(isComplete(), "a row of kTable is not in the place of its PropertyId, or lacks a part");

// All that a change of the property brings with it: other boxes need a layout, and
// what is laid out or shaped again is drawn again.
constexpr uint8_t consequencesOf(const PropertyRow& row) {
    uint8_t changes = row.changes;
    if (changes & kBoxes) {
        changes |= kLayout;
    }
    if (changes & (kLayout | kText)) {
        changes |= kPaint;
    }
    return row.inherited ? changes | kInherited : changes;
}

template <size_t Index> constexpr uint8_t kConsequences = consequencesOf(kRows[Index]);

// The functions below are called for every element that gets a style. They are folds
// over the types of the table, which leave the code that one would write by hand for
// all properties: no calls through pointers, and nothing for a row that is skipped.
constexpr auto kIndices = std::make_index_sequence<kRowCount>();

template <typename... Places, size_t... I>
void copyInheritedRows(const Table<Places...>&, std::index_sequence<I...>, const S& from, S& to) {
    const auto copy = [&]<typename Place, bool Inherited>() {
        if constexpr (Inherited) {
            Place::copy(from, to);
        }
    };
    (copy.template operator()<Places, kRows[I].inherited>(), ...);
}

template <uint8_t Consequences, typename... Places, size_t... I>
bool sameRows(const Table<Places...>&, std::index_sequence<I...>, const S& a, const S& b) {
    return ((kConsequences<I> != Consequences || Places::same(a, b)) && ...);
}

// Compares the properties that have the same consequences, up to the first that
// differs, and none when the consequences are known already.
template <uint8_t Consequences> void compareRows(const S& before, const S& after, uint8_t& changes) {
    if ((changes & Consequences) != Consequences && !sameRows<Consequences>(kTable, kIndices, before, after)) {
        changes |= Consequences;
    }
}

} // namespace

const PropertyRow& propertyRow(PropertyId id) {
    static constexpr PropertyRow kNone;
    const size_t index = static_cast<size_t>(id) - 1; // Invalid wraps round
    return index < kRowCount ? kRows[index] : kNone;
}

const std::vector<PropertyId>& animatableProperties() {
    static const std::vector<PropertyId> properties = [] {
        std::vector<PropertyId> result;
        for (const PropertyRow& row : kRows) {
            if (row.blend) {
                result.push_back(row.id);
            }
        }
        return result;
    }();
    return properties;
}

void copyInherited(const StyleValues& from, StyleValues& to) { copyInheritedRows(kTable, kIndices, from, to); }

void setInitials(StyleValues& style) {
    [&]<size_t... I>(std::index_sequence<I...>) {
        ((kRows[I].initial ? kRows[I].initial(style) : void()), ...);
    }(kIndices);
}

uint8_t changesBetween(const StyleValues& before, const StyleValues& after) {
    // From the most far-reaching on, which spares most of the others.
    uint8_t changes = kNoChange;
    [&]<size_t... I>(std::index_sequence<I...>) {
        (compareRows<static_cast<uint8_t>(sizeof...(I) - I)>(before, after, changes), ...);
    }(std::make_index_sequence<2 * kInherited - 1>());
    return changes;
}

} // namespace xgu::css
