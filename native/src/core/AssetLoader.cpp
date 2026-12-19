#include "core/AssetLoader.h"

#include "core/Log.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace xgu {
namespace {

std::string toForwardSlashes(std::string_view path) {
    std::string out(path);
    for (char& c : out) {
        if (c == '\\') {
            c = '/';
        }
    }
    return out;
}

bool isAsciiAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// std::filesystem::path from a UTF-8 string. Nullopt for bytes that are not
// UTF-8 (a stylesheet saved as Latin-1, say), where the path constructor would
// throw on the runtime thread.
std::optional<std::filesystem::path> toPath(std::string_view utf8) {
    const int length = static_cast<int>(utf8.size());
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), length, nullptr, 0);
    if (size <= 0) {
        return std::nullopt;
    }
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), length, wide.data(), size);
    return std::filesystem::path(std::move(wide));
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// The path of a URL reference: without the query and the fragment, and with the
// percent escapes decoded.
std::string decodeReference(std::string_view reference) {
    reference = reference.substr(0, reference.find_first_of("?#"));
    std::string out;
    out.reserve(reference.size());
    for (size_t i = 0; i < reference.size(); ++i) {
        if (reference[i] == '%' && i + 2 < reference.size()) {
            const int high = hexValue(reference[i + 1]);
            const int low = hexValue(reference[i + 2]);
            if (high >= 0 && low >= 0) {
                out.push_back(static_cast<char>(high * 16 + low));
                i += 2;
                continue;
            }
        }
        out.push_back(reference[i]);
    }
    return out;
}

} // namespace

FileAssetLoader::FileAssetLoader(std::string root) : root_(toForwardSlashes(root)) {
    while (root_.size() > 1 && root_.back() == '/') {
        root_.pop_back();
    }
}

std::string FileAssetLoader::toReference(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (const char c : path) {
        switch (c) {
        case '%':
            out += "%25";
            break;
        case '?':
            out += "%3F";
            break;
        case '#':
            out += "%23";
            break;
        default:
            out.push_back(c);
        }
    }
    return out;
}

bool FileAssetLoader::isNonRelative(std::string_view reference) {
    if (reference.empty()) {
        return true;
    }
    const std::string path = toForwardSlashes(reference);
    if (path[0] == '/') {
        return true; // absolute or UNC ("//server/share")
    }
    if (path.size() >= 2 && isAsciiAlpha(path[0]) && path[1] == ':') {
        return true; // drive letter
    }
    // A "scheme:" prefix (http:, file:, data:, javascript: ...). A colon may not
    // appear in a plain relative path on Windows anyway.
    const size_t colon = path.find(':');
    if (colon != std::string::npos) {
        const size_t slash = path.find('/');
        if (slash == std::string::npos || colon < slash) {
            return true;
        }
    }
    return false;
}

std::optional<std::string> FileAssetLoader::normalize(std::string_view path) {
    const std::string forward = toForwardSlashes(path);
    std::vector<std::string_view> parts;
    size_t start = 0;
    while (start <= forward.size()) {
        const size_t end = forward.find('/', start);
        const std::string_view part =
            std::string_view(forward).substr(start, (end == std::string::npos ? forward.size() : end) - start);
        if (part == "..") {
            if (parts.empty()) {
                return std::nullopt; // escapes the root
            }
            parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    std::string result;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            result.push_back('/');
        }
        result.append(parts[i]);
    }
    return result;
}

std::optional<std::string> FileAssetLoader::resolve(std::string_view baseRelative, std::string_view reference) const {
    // Decoded first, so an escaped "%2e%2e/" or "C%3A/" meets the same checks.
    const std::string path = decodeReference(reference);
    if (path.empty()) {
        return std::nullopt;
    }
    if (isNonRelative(path) || path.find('\0') != std::string::npos) {
        XGU_LOG_WARNING("asset loader: rejected non-relative reference \"%.*s\"", static_cast<int>(reference.size()),
                        reference.data());
        return std::nullopt;
    }
    // Directory of the base document, if any.
    std::string base = toForwardSlashes(baseRelative);
    const size_t lastSlash = base.rfind('/');
    base = lastSlash == std::string::npos ? std::string() : base.substr(0, lastSlash);

    const std::string combined = base.empty() ? path : base + "/" + path;
    std::optional<std::string> normalized = normalize(combined);
    if (!normalized) {
        XGU_LOG_WARNING("asset loader: reference \"%.*s\" escapes the UI root", static_cast<int>(reference.size()),
                        reference.data());
        return std::nullopt;
    }
    if (normalized->empty()) {
        return std::nullopt;
    }
    return normalized;
}

std::string FileAssetLoader::absolutePath(std::string_view relativePath) const {
    std::string result = root_;
    if (!result.empty() && !relativePath.empty()) {
        result.push_back('/');
    }
    result.append(relativePath);
    return result;
}

bool FileAssetLoader::exists(std::string_view relativePath) const {
    std::optional<std::string> normalized = normalize(relativePath);
    if (!normalized || normalized->empty()) {
        return false;
    }
    const std::optional<std::filesystem::path> full = toPath(absolutePath(*normalized));
    std::error_code ec;
    return full && std::filesystem::is_regular_file(*full, ec);
}

std::optional<std::string> FileAssetLoader::read(std::string_view relativePath) const {
    std::optional<std::string> normalized = normalize(relativePath);
    if (!normalized || normalized->empty()) {
        return std::nullopt;
    }
    const std::optional<std::filesystem::path> full = toPath(absolutePath(*normalized));
    if (!full) {
        XGU_LOG_ERROR("asset loader: \"%s\" is not valid UTF-8; save the file that names it as UTF-8",
                      normalized->c_str());
        return std::nullopt;
    }
    std::ifstream file(*full, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    std::string contents = buffer.str();
    if (contents.starts_with("\xEF\xBB\xBF")) {
        contents.erase(0, 3);
    }
    return contents;
}

} // namespace xgu
