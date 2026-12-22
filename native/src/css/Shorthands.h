#pragma once

#include "css/PropertyValues.h"
#include "css/StyleSheet.h"

#include <string>
#include <string_view>
#include <vector>

namespace xgu::css {

// Shorthand names the parser expands; everything else must be a longhand.
enum class Shorthand : uint8_t {
    None,
    Margin,
    Padding,
    BorderWidth,
    BorderStyle,
    BorderColor,
    BorderRadius,
    Border,
    BorderTop,
    BorderRight,
    BorderBottom,
    BorderLeft,
    Flex,
    FlexFlow,
    Gap,
    Inset,
    Overflow,
    Background,
    Mask,
    TextDecoration,
    Font,
    Outline,
    GridRow,
    GridColumn,
    GridArea,
    GridTemplate,
    PlaceItems,
    PlaceSelf,
    PlaceContent,
};

Shorthand shorthandFromName(std::string_view name);
std::vector<PropertyId> longhandsOf(Shorthand shorthand);
// Adds the longhands of a shorthand to `out`. False when the value is not valid.
// `note` gets a remark, as in normalizeGroups().
bool expandShorthand(Shorthand shorthand, const std::vector<Group>& groups, bool important, DeclarationBlock& out,
                     std::string& note);

void addDeclaration(DeclarationBlock& out, PropertyId property, CssValue value, bool important);

} // namespace xgu::css
