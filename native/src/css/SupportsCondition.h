#pragma once

#include <optional>
#include <string_view>

namespace xgu::css {

// Whether the condition of an @supports holds: "(display: grid) and (not
// (selector(:has(a))))". A declaration is supported when the parser takes it, and a
// selector when the matcher knows all of it. Anything the engine has not heard of,
// as font-tech(), is not supported. Nothing when the text is no condition at all; a
// rule with one is left out, whatever it says.
std::optional<bool> supportsCondition(std::string_view text);

// Whether the parser takes the value for the property, a shorthand or a custom one
// too. The value stands alone: with an !important it is none.
bool supportsDeclaration(std::string_view property, std::string_view value);

} // namespace xgu::css
