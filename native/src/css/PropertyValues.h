#pragma once

#include "css/Properties.h"
#include "css/ValueParser.h"

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace xgu::css {

// Which values a longhand takes. The `normalize` functions return false for one
// that is not valid, and bring the others into the one form that the rest of the
// engine knows.

bool normalizeValue(PropertyId property, const Group& components, CssValue& out);
bool normalizeGroups(PropertyId property, const std::vector<Group>& groups, CssValue& out, std::string& note);
bool normalizeFontFamily(const std::vector<Group>& groups, CssValue& out);

bool isKeywordIn(const CssValue& value, std::initializer_list<std::string_view> allowed);
bool acceptsLength(const CssValue& value, bool allowAuto, bool allowNegative);
bool isGradientColor(const CssValue& value);

} // namespace xgu::css
