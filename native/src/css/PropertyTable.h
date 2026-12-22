#pragma once

#include "css/ComputedStyle.h"
#include "css/Properties.h"
#include "css/ValueConversion.h"
#include "css/ValueParser.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace xgu::dom {
class Element;
}

namespace xgu::css {

// What has to be done again when a property has changed.
enum Change : uint8_t {
    kNoChange = 0,
    kPaint = 1 << 0,        // the element is drawn
    kPaintSubtree = 1 << 1, // with everything in it: it is composited, ordered or clipped with it
    kText = 1 << 2,         // the text in it is shaped, and drawn
    kLayout = 1 << 3,       // a layout pass, and drawn
    kBoxes = 1 << 4,        // the element has other boxes, which need a layout
    kInherited = 1 << 5,    // the children take the value over; not for a row, which has `inherited`
};

// A style while the declarations of one element are applied to it.
struct StyleBuilder {
    ComputedStyle& style;
    const ComputedStyle& parent;
    // For attr(). The style of a ::before is built with the element it belongs to.
    const dom::Element& element;
    const LengthContext& lengths;
    // Put together when all declarations are through.
    TimingParts timing;
    BackgroundParts backgrounds;
    // The value as it is in the declaration, which outlives the builder. What
    // `apply` is given may be a copy without its calc().
    const CssValue* declared = nullptr;
};

// All there is to know about a longhand. The rows are in PropertyTable.cpp, which
// does not compile when a property has none or when one lacks a part.
struct PropertyRow {
    PropertyId id = PropertyId::Invalid;
    std::string_view name;
    uint8_t changes = kNoChange; // Change bits
    bool inherited = false;
    // A calc() that comes out below 0 counts as 0. A plain value is checked by
    // `parse`, but a calc() has no value before the cascade.
    bool nonNegative = false;

    // Is this a value of the property? Brings it into the form that `apply` knows.
    // `parse` takes a value without a comma, and is all that most properties have;
    // `parseList` takes any, and may remark in `note` on what is not followed.
    bool (*parse)(const Group& components, CssValue& out) = nullptr;
    bool (*parseList)(const std::vector<Group>& groups, CssValue& out, std::string& note) = nullptr;
    // Writes such a value into the style.
    void (*apply)(const CssValue& value, StyleBuilder& builder) = nullptr;
    // After `initial`, for a value that ComputedStyle::initial() cannot hold. Null for most.
    void (*initial)(StyleValues& style) = nullptr;
    bool (*same)(const StyleValues& a, const StyleValues& b) = nullptr;
    void (*copy)(const StyleValues& from, StyleValues& to) = nullptr;
    // Null for a property that jumps from value to value.
    void (*blend)(const StyleValues& from, const StyleValues& to, float t, StyleValues& out) = nullptr;
    // For getComputedStyle(), as far as the style alone can tell.
    std::string (*text)(const StyleValues& style, const LengthContext& lengths) = nullptr;
};

// The row of a longhand; an empty one, without any function, for anything else.
const PropertyRow& propertyRow(PropertyId id);
// Those with a `blend`, for `transition: all`.
const std::vector<PropertyId>& animatableProperties();

// All rows at once: what a child takes from its parent, what `initial` of the rows
// writes, and the Change bits of every property that differs.
void copyInherited(const StyleValues& from, StyleValues& to);
void setInitials(StyleValues& style);
uint8_t changesBetween(const StyleValues& before, const StyleValues& after);

} // namespace xgu::css
