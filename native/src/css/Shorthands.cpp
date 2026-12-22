#include "css/Shorthands.h"

#include "css/Grid.h"

#include <algorithm>
#include <array>
#include <utility>

namespace xgu::css {

void addDeclaration(DeclarationBlock& out, PropertyId property, CssValue value, bool important) {
    out.push_back(Declaration{property, std::move(value), important});
}

namespace {

// margin / padding / border-width: 1-4 values in TRBL order.
bool expandBox(DeclarationBlock& out, const std::vector<CssValue>& components, bool important, PropertyId top,
               PropertyId right, PropertyId bottom, PropertyId left) {
    if (components.empty() || components.size() > 4) {
        return false;
    }
    std::array<CssValue, 4> sides; // top right bottom left
    switch (components.size()) {
    case 1:
        sides = {components[0], components[0], components[0], components[0]};
        break;
    case 2:
        sides = {components[0], components[1], components[0], components[1]};
        break;
    case 3:
        sides = {components[0], components[1], components[2], components[1]};
        break;
    default:
        sides = {components[0], components[1], components[2], components[3]};
        break;
    }
    const PropertyId ids[4] = {top, right, bottom, left};
    for (int i = 0; i < 4; ++i) {
        CssValue normalized;
        if (!normalizeValue(ids[i], {sides[static_cast<size_t>(i)]}, normalized)) {
            return false;
        }
        addDeclaration(out, ids[i], std::move(normalized), important);
    }
    return true;
}

bool expandBorderSide(DeclarationBlock& out, const std::vector<CssValue>& components, bool important,
                      PropertyId widthId, PropertyId styleId, PropertyId colorId) {
    CssValue width = CssValue::makeLength(Length::px(3.0f)); // "medium"
    CssValue style = CssValue::makeKeyword(Atom("none"));
    CssValue color = CssValue::makeKeyword(Atom("currentcolor"));
    bool sawWidth = false, sawStyle = false, sawColor = false;

    for (const CssValue& component : components) {
        CssValue normalized;
        if (!sawStyle && normalizeValue(styleId, {component}, normalized)) {
            style = normalized;
            sawStyle = true;
            continue;
        }
        if (!sawWidth && normalizeValue(widthId, {component}, normalized)) {
            width = normalized;
            sawWidth = true;
            continue;
        }
        if (!sawColor && normalizeValue(colorId, {component}, normalized)) {
            color = normalized;
            sawColor = true;
            continue;
        }
        return false;
    }
    if (!sawWidth && !sawStyle && !sawColor) {
        return false;
    }
    addDeclaration(out, widthId, std::move(width), important);
    addDeclaration(out, styleId, std::move(style), important);
    addDeclaration(out, colorId, std::move(color), important);
    return true;
}

bool expandFlex(DeclarationBlock& out, const std::vector<CssValue>& components, bool important) {
    if (components.size() == 1 && isKeywordIn(components[0], {"none"})) {
        addDeclaration(out, PropertyId::FlexGrow, CssValue::makeNumber(0.0f), important);
        addDeclaration(out, PropertyId::FlexShrink, CssValue::makeNumber(0.0f), important);
        addDeclaration(out, PropertyId::FlexBasis, CssValue::makeKeyword(Atom("auto")), important);
        return true;
    }
    if (components.size() == 1 && isKeywordIn(components[0], {"auto", "initial"})) {
        const bool isAuto = components[0].isKeyword("auto");
        addDeclaration(out, PropertyId::FlexGrow, CssValue::makeNumber(isAuto ? 1.0f : 0.0f), important);
        addDeclaration(out, PropertyId::FlexShrink, CssValue::makeNumber(1.0f), important);
        addDeclaration(out, PropertyId::FlexBasis, CssValue::makeKeyword(Atom("auto")), important);
        return true;
    }

    float grow = 1.0f;
    float shrink = 1.0f;
    // Not 0px: in a container without a size of its own a percentage is the content.
    CssValue basis = CssValue::makeLength(Length::percent(0.0f));
    bool sawGrow = false, sawShrink = false, sawBasis = false;

    for (const CssValue& component : components) {
        if (component.isLength() && component.length.unit == LengthUnit::Number && !sawBasis) {
            if (!sawGrow) {
                grow = component.length.value;
                sawGrow = true;
                continue;
            }
            if (!sawShrink) {
                shrink = component.length.value;
                sawShrink = true;
                continue;
            }
        }
        CssValue normalized;
        if (!sawBasis && normalizeValue(PropertyId::FlexBasis, {component}, normalized)) {
            basis = normalized;
            sawBasis = true;
            continue;
        }
        return false;
    }
    if ((!sawGrow && !sawBasis) || grow < 0.0f || shrink < 0.0f) {
        return false;
    }
    addDeclaration(out, PropertyId::FlexGrow, CssValue::makeNumber(grow), important);
    addDeclaration(out, PropertyId::FlexShrink, CssValue::makeNumber(shrink), important);
    addDeclaration(out, PropertyId::FlexBasis, std::move(basis), important);
    return true;
}

// One layer of background or mask, its longhands normalised.
struct ImageLayerParts {
    CssValue color = CssValue::makeColor(Color::transparent());
    CssValue image = CssValue::makeKeyword(Atom("none"));
    CssValue repeat = CssValue::makeKeyword(Atom("repeat"));
    CssValue position;
    CssValue size = CssValue::makeKeyword(Atom("auto"));
};

// background: <color> || <image> || <repeat> || <position> [/ <size>]
// mask: the same without a colour
//
// Whatever is left out goes back to its initial value, as in any shorthand.
// Only the last layer of a background may have a colour.
bool parseImageLayer(const Group& components, bool mask, bool last, ImageLayerParts& parts) {
    const PropertyId imageId = mask ? PropertyId::MaskImage : PropertyId::BackgroundImage;
    CssValue& color = parts.color;
    CssValue& image = parts.image;
    CssValue& repeat = parts.repeat;
    bool hasColor = false;
    Group repeats;
    Group position;
    Group size;
    bool afterSlash = false;

    for (const CssValue& component : components) {
        CssValue normalized;
        if (component.isKeyword("/")) {
            afterSlash = true;
            continue;
        }
        if (!mask && normalizeValue(PropertyId::BackgroundColor, {component}, normalized)) {
            if (!last || hasColor) {
                return false;
            }
            color = std::move(normalized);
            hasColor = true;
            continue;
        }
        if (normalizeValue(imageId, {component}, normalized)) {
            image = std::move(normalized);
            continue;
        }
        if (normalizeValue(PropertyId::BackgroundRepeat, {component}, normalized)) {
            repeats.push_back(component);
            continue;
        }
        if (isKeywordIn(component, {"cover", "contain"}) ||
            (afterSlash && size.size() < 2 && acceptsLength(component, true, false))) {
            size.push_back(component);
            continue;
        }
        if (acceptsLength(component, false, true) ||
            isKeywordIn(component, {"left", "right", "top", "bottom", "center"})) {
            position.push_back(component);
            continue;
        }
        // The initial attachment, origin, clip and mode change nothing.
        if (mask ? !isKeywordIn(component, {"border-box", "alpha", "match-source", "add"})
                 : !isKeywordIn(component, {"scroll", "padding-box", "border-box"})) {
            return false;
        }
    }

    if (!repeats.empty() && !normalizeValue(PropertyId::BackgroundRepeat, repeats, repeat)) {
        return false;
    }
    if (position.empty()) {
        position = {CssValue::makeKeyword(Atom("left")), CssValue::makeKeyword(Atom("top"))};
    }
    if (!normalizeValue(PropertyId::BackgroundPosition, position, parts.position)) {
        return false;
    }
    return size.empty() || normalizeValue(PropertyId::BackgroundSize, size, parts.size);
}

// background and mask, one layer for each comma separated group. A mask takes
// the first only.
bool expandImageLayers(DeclarationBlock& out, const std::vector<Group>& groups, bool important, bool mask) {
    const size_t count = mask ? 1 : groups.size();
    std::vector<ImageLayerParts> layers(count);
    for (size_t i = 0; i < count; ++i) {
        if (!parseImageLayer(groups[i], mask, i + 1 == count, layers[i])) {
            return false;
        }
    }
    const auto add = [&](PropertyId id, CssValue ImageLayerParts::*part) {
        if (count == 1) {
            addDeclaration(out, id, std::move(layers.front().*part), important);
            return;
        }
        std::vector<CssValue> values;
        for (ImageLayerParts& layer : layers) {
            values.push_back(std::move(layer.*part));
        }
        addDeclaration(out, id, CssValue::makeLayers(std::move(values)), important);
    };
    if (!mask) {
        addDeclaration(out, PropertyId::BackgroundColor, std::move(layers.back().color), important);
    }
    add(mask ? PropertyId::MaskImage : PropertyId::BackgroundImage, &ImageLayerParts::image);
    add(mask ? PropertyId::MaskRepeat : PropertyId::BackgroundRepeat, &ImageLayerParts::repeat);
    add(mask ? PropertyId::MaskPosition : PropertyId::BackgroundPosition, &ImageLayerParts::position);
    add(mask ? PropertyId::MaskSize : PropertyId::BackgroundSize, &ImageLayerParts::size);
    return true;
}

// font: [<style> || <weight>] <size>[/<line-height>] <family>[, <family>]...
bool expandFont(DeclarationBlock& out, const std::vector<Group>& groups, bool important) {
    const Group& first = groups.front();
    CssValue style = CssValue::makeKeyword(Atom("normal"));
    CssValue weight = CssValue::makeNumber(400.0f);
    CssValue size;
    CssValue lineHeight = CssValue::makeKeyword(Atom("normal"));
    CssValue family;

    size_t i = 0;
    for (; i < first.size(); ++i) {
        CssValue normalized;
        if (first[i].isKeyword("normal")) {
            continue;
        }
        if (normalizeValue(PropertyId::FontStyle, {first[i]}, normalized)) {
            style = std::move(normalized);
        } else if (normalizeValue(PropertyId::FontWeight, {first[i]}, normalized)) {
            weight = std::move(normalized);
        } else {
            break;
        }
    }
    if (i >= first.size() || !normalizeValue(PropertyId::FontSize, {first[i]}, size)) {
        return false;
    }
    ++i;
    if (i + 1 < first.size() && first[i].isKeyword("/")) {
        if (!normalizeValue(PropertyId::LineHeight, {first[i + 1]}, lineHeight)) {
            return false;
        }
        i += 2;
    }
    std::vector<Group> families(groups);
    families.front().erase(families.front().begin(), families.front().begin() + static_cast<std::ptrdiff_t>(i));
    if (families.front().empty() || !normalizeFontFamily(families, family)) {
        return false;
    }
    addDeclaration(out, PropertyId::FontStyle, std::move(style), important);
    addDeclaration(out, PropertyId::FontWeight, std::move(weight), important);
    addDeclaration(out, PropertyId::FontSize, std::move(size), important);
    addDeclaration(out, PropertyId::LineHeight, std::move(lineHeight), important);
    addDeclaration(out, PropertyId::FontFamily, std::move(family), important);
    return true;
}

bool expandTextDecoration(DeclarationBlock& out, const std::vector<CssValue>& components, bool important) {
    std::vector<CssValue> lines;
    CssValue color = CssValue::makeKeyword(Atom("currentcolor"));
    for (const CssValue& component : components) {
        if (component.isColor() || component.isKeyword("currentcolor")) {
            color = component;
            continue;
        }
        if (isKeywordIn(component, {"none", "underline", "overline", "line-through"})) {
            lines.push_back(component);
            continue;
        }
        if (isKeywordIn(component, {"solid", "dashed", "dotted", "double", "wavy"})) {
            continue; // style is not rendered yet
        }
        return false;
    }
    if (lines.empty()) {
        lines.push_back(CssValue::makeKeyword(Atom("none")));
    }
    addDeclaration(out, PropertyId::TextDecorationLine, CssValue::makeList(lines), important);
    addDeclaration(out, PropertyId::TextDecorationColor, std::move(color), important);
    return true;
}

// The parts of a value between its slashes: grid-area: 1 / 2 / 3.
std::vector<Group> splitAtSlashes(const Group& components) {
    std::vector<Group> parts(1);
    for (const CssValue& component : components) {
        if (component.isKeyword("/")) {
            parts.emplace_back();
        } else {
            parts.back().push_back(component);
        }
    }
    return parts;
}

// What a grid line a shorthand leaves out is: the same name, or auto.
CssValue omittedGridLine(const Group& given) {
    return isGridLineName(given) ? gridLineValue(given) : gridLineValue({CssValue::makeKeyword(Atom("auto"))});
}

bool expandGridTemplate(const Group& components, bool important, DeclarationBlock& out) {
    const CssValue none = CssValue::makeList({CssValue::makeKeyword(Atom("none"))});
    if (components.size() == 1 && components.front().isKeyword("none")) {
        addDeclaration(out, PropertyId::GridTemplateRows, none, important);
        addDeclaration(out, PropertyId::GridTemplateColumns, none, important);
        addDeclaration(out, PropertyId::GridTemplateAreas, none, important);
        return true;
    }
    const std::vector<Group> parts = splitAtSlashes(components);
    const bool hasAreas = std::any_of(parts.front().begin(), parts.front().end(),
                                      [](const CssValue& value) { return value.type == ValueType::String; });
    if (parts.size() > 2 || (!hasAreas && parts.size() != 2) || parts.back().empty()) {
        return false;
    }
    CssValue rows;
    CssValue columns = none;
    CssValue areas = none;
    if (hasAreas) {
        // "a a" 40px "b c" / 1fr 2fr: each row of areas with its size, auto when
        // it has none.
        Group strings;
        Group sizes;
        for (size_t i = 0; i < parts.front().size(); ++i) {
            const CssValue& component = parts.front()[i];
            if (component.type == ValueType::String) {
                strings.push_back(component);
                const bool sized =
                    i + 1 < parts.front().size() && parts.front()[i + 1].type != ValueType::String &&
                    !(parts.front()[i + 1].type == ValueType::Function && parts.front()[i + 1].keyword.view() == "[");
                if (!sized) {
                    sizes.push_back(CssValue::makeKeyword(Atom("auto")));
                }
            } else if (strings.empty() && component.type != ValueType::Function) {
                return false; // a size before the first row
            } else {
                sizes.push_back(component);
            }
        }
        if (!normalizeValue(PropertyId::GridTemplateAreas, strings, areas) ||
            !normalizeValue(PropertyId::GridTemplateRows, sizes, rows)) {
            return false;
        }
    } else if (!normalizeValue(PropertyId::GridTemplateRows, parts.front(), rows)) {
        return false;
    }
    if (parts.size() == 2 && !normalizeValue(PropertyId::GridTemplateColumns, parts.back(), columns)) {
        return false;
    }
    addDeclaration(out, PropertyId::GridTemplateRows, std::move(rows), important);
    addDeclaration(out, PropertyId::GridTemplateColumns, std::move(columns), important);
    addDeclaration(out, PropertyId::GridTemplateAreas, std::move(areas), important);
    return true;
}

} // namespace

Shorthand shorthandFromName(std::string_view name) {
    if (name == "margin") return Shorthand::Margin;
    if (name == "padding") return Shorthand::Padding;
    if (name == "border-width") return Shorthand::BorderWidth;
    if (name == "border-style") return Shorthand::BorderStyle;
    if (name == "border-color") return Shorthand::BorderColor;
    if (name == "border-radius") return Shorthand::BorderRadius;
    if (name == "border") return Shorthand::Border;
    if (name == "border-top") return Shorthand::BorderTop;
    if (name == "border-right") return Shorthand::BorderRight;
    if (name == "border-bottom") return Shorthand::BorderBottom;
    if (name == "border-left") return Shorthand::BorderLeft;
    if (name == "flex") return Shorthand::Flex;
    if (name == "flex-flow") return Shorthand::FlexFlow;
    if (name == "gap" || name == "grid-gap")
        return Shorthand::Gap;
    if (name == "inset") return Shorthand::Inset;
    if (name == "overflow") return Shorthand::Overflow;
    if (name == "background") return Shorthand::Background;
    if (name == "mask" || name == "-webkit-mask") return Shorthand::Mask;
    if (name == "text-decoration") return Shorthand::TextDecoration;
    if (name == "font") return Shorthand::Font;
    if (name == "outline") return Shorthand::Outline;
    if (name == "grid-row")
        return Shorthand::GridRow;
    if (name == "grid-column")
        return Shorthand::GridColumn;
    if (name == "grid-area")
        return Shorthand::GridArea;
    if (name == "grid-template")
        return Shorthand::GridTemplate;
    if (name == "place-items")
        return Shorthand::PlaceItems;
    if (name == "place-self")
        return Shorthand::PlaceSelf;
    if (name == "place-content")
        return Shorthand::PlaceContent;
    return Shorthand::None;
}

// What a shorthand sets, for the cases that name no values of their own: the
// global keywords, var() and taking the shorthand out of an inline style.
std::vector<PropertyId> longhandsOf(Shorthand shorthand) {
    using enum PropertyId;
    switch (shorthand) {
    case Shorthand::Margin:
        return {MarginTop, MarginRight, MarginBottom, MarginLeft};
    case Shorthand::Padding:
        return {PaddingTop, PaddingRight, PaddingBottom, PaddingLeft};
    case Shorthand::BorderWidth:
        return {BorderTopWidth, BorderRightWidth, BorderBottomWidth, BorderLeftWidth};
    case Shorthand::BorderStyle:
        return {BorderTopStyle, BorderRightStyle, BorderBottomStyle, BorderLeftStyle};
    case Shorthand::BorderColor:
        return {BorderTopColor, BorderRightColor, BorderBottomColor, BorderLeftColor};
    case Shorthand::BorderRadius:
        return {BorderTopLeftRadius, BorderTopRightRadius, BorderBottomRightRadius, BorderBottomLeftRadius};
    case Shorthand::Border:
        return {BorderTopWidth,    BorderTopStyle,    BorderTopColor,    BorderRightWidth,
                BorderRightStyle,  BorderRightColor,  BorderBottomWidth, BorderBottomStyle,
                BorderBottomColor, BorderLeftWidth,   BorderLeftStyle,   BorderLeftColor};
    case Shorthand::BorderTop:
        return {BorderTopWidth, BorderTopStyle, BorderTopColor};
    case Shorthand::BorderRight:
        return {BorderRightWidth, BorderRightStyle, BorderRightColor};
    case Shorthand::BorderBottom:
        return {BorderBottomWidth, BorderBottomStyle, BorderBottomColor};
    case Shorthand::BorderLeft:
        return {BorderLeftWidth, BorderLeftStyle, BorderLeftColor};
    case Shorthand::Flex:
        return {FlexGrow, FlexShrink, FlexBasis};
    case Shorthand::FlexFlow:
        return {FlexDirection, FlexWrap};
    case Shorthand::Gap:
        return {RowGap, ColumnGap};
    case Shorthand::Inset:
        return {Top, Right, Bottom, Left};
    case Shorthand::Overflow:
        return {OverflowX, OverflowY};
    case Shorthand::Background:
        return {BackgroundColor, BackgroundImage, BackgroundRepeat, BackgroundPosition, BackgroundSize};
    case Shorthand::Mask:
        return {MaskImage, MaskRepeat, MaskPosition, MaskSize};
    case Shorthand::TextDecoration:
        return {TextDecorationLine, TextDecorationColor};
    case Shorthand::Font:
        return {FontStyle, FontWeight, FontSize, LineHeight, FontFamily};
    case Shorthand::Outline:
        return {OutlineWidth, OutlineStyle, OutlineColor};
    case Shorthand::GridRow:
        return {GridRowStart, GridRowEnd};
    case Shorthand::GridColumn:
        return {GridColumnStart, GridColumnEnd};
    case Shorthand::GridArea:
        return {GridRowStart, GridColumnStart, GridRowEnd, GridColumnEnd};
    case Shorthand::GridTemplate:
        return {GridTemplateRows, GridTemplateColumns, GridTemplateAreas};
    case Shorthand::PlaceItems:
        return {AlignItems, JustifyItems};
    case Shorthand::PlaceSelf:
        return {AlignSelf, JustifySelf};
    case Shorthand::PlaceContent:
        return {AlignContent, JustifyContent};
    case Shorthand::None:
        break;
    }
    return {};
}

bool expandShorthand(Shorthand shorthand, const std::vector<Group>& groups, bool important, DeclarationBlock& out,
                     std::string& note) {
    const Group& components = groups.front();
    if (groups.size() > 1 && shorthand != Shorthand::Font && shorthand != Shorthand::Background) {
        if (shorthand != Shorthand::Mask) {
            return false;
        }
        note = "only the first mask layer is used";
    }
    switch (shorthand) {
    case Shorthand::Margin:
        return expandBox(out, components, important, PropertyId::MarginTop, PropertyId::MarginRight,
                         PropertyId::MarginBottom, PropertyId::MarginLeft);
    case Shorthand::Padding:
        return expandBox(out, components, important, PropertyId::PaddingTop, PropertyId::PaddingRight,
                         PropertyId::PaddingBottom, PropertyId::PaddingLeft);
    case Shorthand::Inset:
        return expandBox(out, components, important, PropertyId::Top, PropertyId::Right, PropertyId::Bottom,
                         PropertyId::Left);
    case Shorthand::BorderWidth:
        return expandBox(out, components, important, PropertyId::BorderTopWidth, PropertyId::BorderRightWidth,
                         PropertyId::BorderBottomWidth, PropertyId::BorderLeftWidth);
    case Shorthand::BorderStyle:
        return expandBox(out, components, important, PropertyId::BorderTopStyle, PropertyId::BorderRightStyle,
                         PropertyId::BorderBottomStyle, PropertyId::BorderLeftStyle);
    case Shorthand::BorderColor:
        return expandBox(out, components, important, PropertyId::BorderTopColor, PropertyId::BorderRightColor,
                         PropertyId::BorderBottomColor, PropertyId::BorderLeftColor);
    case Shorthand::BorderRadius: {
        const auto slash = std::find_if(components.begin(), components.end(),
                                        [](const CssValue& component) { return component.isKeyword("/"); });
        if (slash != components.end()) {
            note = "elliptical corners are not supported, the radii before the '/' are used";
        }
        return expandBox(out, Group(components.begin(), slash), important, PropertyId::BorderTopLeftRadius,
                         PropertyId::BorderTopRightRadius, PropertyId::BorderBottomRightRadius,
                         PropertyId::BorderBottomLeftRadius);
    }
    case Shorthand::Border:
        return expandBorderSide(out, components, important, PropertyId::BorderTopWidth, PropertyId::BorderTopStyle,
                                PropertyId::BorderTopColor) &&
               expandBorderSide(out, components, important, PropertyId::BorderRightWidth,
                                PropertyId::BorderRightStyle, PropertyId::BorderRightColor) &&
               expandBorderSide(out, components, important, PropertyId::BorderBottomWidth,
                                PropertyId::BorderBottomStyle, PropertyId::BorderBottomColor) &&
               expandBorderSide(out, components, important, PropertyId::BorderLeftWidth,
                                PropertyId::BorderLeftStyle, PropertyId::BorderLeftColor);
    case Shorthand::BorderTop:
        return expandBorderSide(out, components, important, PropertyId::BorderTopWidth, PropertyId::BorderTopStyle,
                                PropertyId::BorderTopColor);
    case Shorthand::BorderRight:
        return expandBorderSide(out, components, important, PropertyId::BorderRightWidth,
                                PropertyId::BorderRightStyle, PropertyId::BorderRightColor);
    case Shorthand::BorderBottom:
        return expandBorderSide(out, components, important, PropertyId::BorderBottomWidth,
                                PropertyId::BorderBottomStyle, PropertyId::BorderBottomColor);
    case Shorthand::BorderLeft:
        return expandBorderSide(out, components, important, PropertyId::BorderLeftWidth,
                                PropertyId::BorderLeftStyle, PropertyId::BorderLeftColor);
    case Shorthand::Outline:
        return expandBorderSide(out, components, important, PropertyId::OutlineWidth, PropertyId::OutlineStyle,
                                PropertyId::OutlineColor);
    case Shorthand::Flex:
        return expandFlex(out, components, important);
    case Shorthand::FlexFlow: {
        bool ok = false;
        for (const CssValue& component : components) {
            CssValue normalized;
            if (normalizeValue(PropertyId::FlexDirection, {component}, normalized)) {
                addDeclaration(out, PropertyId::FlexDirection, std::move(normalized), important);
                ok = true;
            } else if (normalizeValue(PropertyId::FlexWrap, {component}, normalized)) {
                addDeclaration(out, PropertyId::FlexWrap, std::move(normalized), important);
                ok = true;
            } else {
                return false;
            }
        }
        return ok;
    }
    case Shorthand::GridRow:
    case Shorthand::GridColumn:
    case Shorthand::GridArea: {
        // row-start / column-start / row-end / column-end, as far as each goes.
        const std::vector<Group> parts = splitAtSlashes(components);
        const bool area = shorthand == Shorthand::GridArea;
        if (parts.size() > (area ? 4u : 2u)) {
            return false;
        }
        using enum PropertyId;
        const std::vector<PropertyId> targets =
            area                              ? std::vector{GridRowStart, GridColumnStart, GridRowEnd, GridColumnEnd}
            : shorthand == Shorthand::GridRow ? std::vector{GridRowStart, GridRowEnd}
                                              : std::vector{GridColumnStart, GridColumnEnd};
        std::vector<CssValue> values(targets.size());
        for (size_t i = 0; i < targets.size(); ++i) {
            if (i < parts.size()) {
                if (!normalizeValue(targets[i], parts[i], values[i])) {
                    return false;
                }
            } else {
                // An end repeats the name of its start, and column-start that of
                // row-start.
                values[i] = omittedGridLine(parts[area && i == 3 && parts.size() > 1 ? 1 : 0]);
            }
        }
        for (size_t i = 0; i < targets.size(); ++i) {
            addDeclaration(out, targets[i], std::move(values[i]), important);
        }
        return true;
    }
    case Shorthand::GridTemplate:
        return expandGridTemplate(components, important, out);
    case Shorthand::PlaceItems:
    case Shorthand::PlaceSelf:
    case Shorthand::PlaceContent: {
        using enum PropertyId;
        const PropertyId align = shorthand == Shorthand::PlaceItems  ? AlignItems
                                 : shorthand == Shorthand::PlaceSelf ? AlignSelf
                                                                     : AlignContent;
        const PropertyId justify = shorthand == Shorthand::PlaceItems  ? JustifyItems
                                   : shorthand == Shorthand::PlaceSelf ? JustifySelf
                                                                       : JustifyContent;
        if (components.empty() || components.size() > 2) {
            return false;
        }
        CssValue first;
        CssValue second;
        if (!normalizeValue(align, {components[0]}, first) ||
            !normalizeValue(justify, {components.size() > 1 ? components[1] : components[0]}, second)) {
            return false;
        }
        addDeclaration(out, align, std::move(first), important);
        addDeclaration(out, justify, std::move(second), important);
        return true;
    }
    case Shorthand::Gap: {
        if (components.empty() || components.size() > 2) {
            return false;
        }
        CssValue row;
        CssValue column;
        if (!normalizeValue(PropertyId::RowGap, {components[0]}, row)) {
            return false;
        }
        if (!normalizeValue(PropertyId::ColumnGap, {components.size() > 1 ? components[1] : components[0]}, column)) {
            return false;
        }
        addDeclaration(out, PropertyId::RowGap, std::move(row), important);
        addDeclaration(out, PropertyId::ColumnGap, std::move(column), important);
        return true;
    }
    case Shorthand::Overflow: {
        if (components.empty() || components.size() > 2) {
            return false;
        }
        CssValue x;
        CssValue y;
        if (!normalizeValue(PropertyId::OverflowX, {components[0]}, x)) {
            return false;
        }
        if (!normalizeValue(PropertyId::OverflowY, {components.size() > 1 ? components[1] : components[0]}, y)) {
            return false;
        }
        addDeclaration(out, PropertyId::OverflowX, std::move(x), important);
        addDeclaration(out, PropertyId::OverflowY, std::move(y), important);
        return true;
    }
    case Shorthand::Background:
        return expandImageLayers(out, groups, important, false);
    case Shorthand::Mask:
        return expandImageLayers(out, groups, important, true);
    case Shorthand::TextDecoration:
        return expandTextDecoration(out, components, important);
    case Shorthand::Font:
        return expandFont(out, groups, important);
    case Shorthand::None:
        break;
    }
    return false;
}

bool isShorthandName(std::string_view name) { return shorthandFromName(name) != Shorthand::None; }

std::vector<PropertyId> longhandsOf(std::string_view shorthand) { return longhandsOf(shorthandFromName(shorthand)); }

} // namespace xgu::css
