#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace xgu {

// What a data: URL holds, read as the fetch standard reads one:
// "data:image/png;base64,iVBOR..." or "data:text/plain,a%20b".
struct DataUrl {
    std::string mediaType; // lowercase, without parameters; "text/plain" when none is given
    std::string bytes;
};

// True when `reference` is a data: URL, whatever its case.
bool isDataUrl(std::string_view reference);

// Nullopt for a URL that is not a data: URL, has no comma, or says base64 and
// is not.
std::optional<DataUrl> parseDataUrl(std::string_view url);

// A short name of a data: URL for the log, which may be megabytes long.
std::string describeDataUrl(std::string_view url);

} // namespace xgu
