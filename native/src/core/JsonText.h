#pragma once

#include <string>
#include <string_view>

namespace xgu {

// Appends UTF-8 text as a JSON string, quotes included. What the page and the host say to
// each other they write themselves; this is for the little that the engine has to say.
void appendJsonString(std::string& out, std::string_view text);

} // namespace xgu
