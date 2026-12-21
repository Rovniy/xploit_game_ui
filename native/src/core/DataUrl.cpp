#include "core/DataUrl.h"

#include <cstdint>

namespace xgu {
namespace {

bool isAsciiWhitespace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

std::string_view trim(std::string_view text) {
    while (!text.empty() && isAsciiWhitespace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isAsciiWhitespace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lowered(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        c = lower(c);
    }
    return out;
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string percentDecode(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            const int high = hexValue(text[i + 1]);
            const int low = hexValue(text[i + 2]);
            if (high >= 0 && low >= 0) {
                out.push_back(static_cast<char>(high * 16 + low));
                i += 2;
                continue;
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

int base64Value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// The forgiving base64 decode of the infra standard.
std::optional<std::string> decodeBase64(std::string_view input) {
    std::string data;
    data.reserve(input.size());
    for (const char c : input) {
        if (!isAsciiWhitespace(c)) {
            data.push_back(c);
        }
    }
    if (data.size() % 4 == 0) {
        for (int i = 0; i < 2 && !data.empty() && data.back() == '='; ++i) {
            data.pop_back();
        }
    }
    if (data.size() % 4 == 1) {
        return std::nullopt;
    }
    std::string out;
    out.reserve(data.size() / 4 * 3 + 2);
    uint32_t buffer = 0;
    int bits = 0;
    for (const char c : data) {
        const int value = base64Value(c);
        if (value < 0) {
            return std::nullopt;
        }
        buffer = (buffer << 6) | static_cast<uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
        }
    }
    return out;
}

} // namespace

bool isDataUrl(std::string_view reference) {
    reference = trim(reference);
    return reference.size() >= 5 && lowered(reference.substr(0, 5)) == "data:";
}

std::optional<DataUrl> parseDataUrl(std::string_view url) {
    url = trim(url);
    if (!isDataUrl(url)) {
        return std::nullopt;
    }
    url.remove_prefix(5);
    const size_t comma = url.find(',');
    if (comma == std::string_view::npos) {
        return std::nullopt;
    }
    std::string_view meta = trim(url.substr(0, comma));
    const std::string_view body = url.substr(comma + 1);

    bool base64 = false;
    if (const size_t semicolon = meta.rfind(';'); semicolon != std::string_view::npos &&
                                                  lowered(trim(meta.substr(semicolon + 1))) == "base64") {
        base64 = true;
        meta = trim(meta.substr(0, semicolon));
    }
    DataUrl result;
    const std::string_view essence = trim(meta.substr(0, meta.find(';')));
    result.mediaType = essence.empty() ? "text/plain" : lowered(essence);

    std::string bytes = percentDecode(body);
    if (base64) {
        std::optional<std::string> decoded = decodeBase64(bytes);
        if (!decoded) {
            return std::nullopt;
        }
        bytes = std::move(*decoded);
    }
    result.bytes = std::move(bytes);
    return result;
}

std::string describeDataUrl(std::string_view url) {
    url = trim(url);
    constexpr size_t kShown = 40;
    if (url.size() <= kShown) {
        return std::string(url);
    }
    return std::string(url.substr(0, kShown)) + "... (" + std::to_string(url.size()) + " characters)";
}

} // namespace xgu
