#include "core/AssetLoader.h"

#include "core/Log.h"

#include <windows.h>

#include <algorithm>
#include <exception>
#include <filesystem>
#include <memory>
#include <utility>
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

// UTF-8 as the system takes it. Nullopt for bytes that are not UTF-8 (a
// stylesheet saved as Latin-1, say).
std::optional<std::wstring> toWide(std::string_view utf8) {
    const int length = static_cast<int>(utf8.size());
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), length, nullptr, 0);
    if (size <= 0) {
        return std::nullopt;
    }
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), length, wide.data(), size);
    return wide;
}

// The full path, in the form that has no length limit: a game in a deep folder
// passes the 260 characters of MAX_PATH easily.
std::optional<std::wstring> toFullPath(const std::wstring& path) {
    std::wstring full(MAX_PATH, L'\0');
    DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(full.size()), full.data(), nullptr);
    if (length > full.size()) { // then it is the size needed, the end of the string included
        full.resize(length);
        length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(full.size()), full.data(), nullptr);
    }
    if (length == 0 || length >= full.size()) {
        return std::nullopt;
    }
    full.resize(length);
    if (full.starts_with(L"\\\\?\\")) {
        return full;
    }
    if (full.starts_with(L"\\\\.\\")) {
        return std::nullopt; // a device, which "con" and "nul" name on older versions of Windows
    }
    return full.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + full.substr(2) : L"\\\\?\\" + full;
}

struct HandleCloser {
    using pointer = HANDLE;
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using UniqueHandle = std::unique_ptr<HANDLE, HandleCloser>;

UniqueHandle open(const std::wstring& path, DWORD access, DWORD flags) {
    const HANDLE handle = CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, flags, nullptr);
    return UniqueHandle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

// Where an open file really is, whatever links led to it. With the name of the
// device and not a drive letter, which not every volume has. Empty when the
// file system cannot tell.
std::wstring finalPath(HANDLE handle, DWORD form) {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetFinalPathNameByHandleW(handle, path.data(), static_cast<DWORD>(path.size()),
                                                       VOLUME_NAME_NT | form);
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(length + 1u);
    }
}

// Whether `file` is inside `directory`. Both are open, so nothing can put a
// link in the way between this check and the reading.
bool isInside(HANDLE file, HANDLE directory) {
    // Not every network file system knows the normalized form.
    for (const DWORD form : {FILE_NAME_NORMALIZED, FILE_NAME_OPENED}) {
        const std::wstring path = finalPath(file, form);
        std::wstring parent = finalPath(directory, form);
        if (path.empty() || parent.empty()) {
            continue;
        }
        if (parent.back() != L'\\') { // the root of a volume has one already
            parent.push_back(L'\\');
        }
        const int length = static_cast<int>(parent.size());
        return path.size() > parent.size() &&
               CompareStringOrdinal(path.data(), length, parent.data(), length, TRUE) == CSTR_EQUAL;
    }
    return false;
}

struct OpenResult {
    UniqueHandle file; // null when it is missing or outside
    bool outside = false;
};

// Opens what `relative` names under `root` and follows links, as the system
// does, but only to places inside the root.
OpenResult openInside(const std::wstring& root, const std::wstring& relative, DWORD access, DWORD flags) {
    const std::optional<std::wstring> path = toFullPath(root + relative);
    OpenResult result;
    if (path) {
        result.file = open(*path, access, flags);
    }
    if (!result.file) {
        return result;
    }
    // The root is opened each time: it may be a link itself, and one that
    // somebody points elsewhere while the game runs.
    const std::optional<std::wstring> rootPath = toFullPath(root);
    const UniqueHandle directory = rootPath ? open(*rootPath, FILE_READ_ATTRIBUTES, FILE_FLAG_BACKUP_SEMANTICS) : nullptr;
    if (!directory || !isInside(result.file.get(), directory.get())) {
        result.file.reset();
        result.outside = true;
    }
    return result;
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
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

std::string FileAssetLoader::decodePercent(std::string_view text) {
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
    // A "scheme:" prefix (http:, file:, data:, javascript: ...).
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
        } else if (part.find(':') != std::string_view::npos) {
            return std::nullopt; // a drive, or a stream inside a file ("a.txt:hidden")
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

std::string FileAssetLoader::toFileUrl(std::string_view relativePath) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out = "file:///";
    for (const char c : toForwardSlashes(relativePath)) {
        const auto byte = static_cast<unsigned char>(c);
        // The path percent-encode set of the URL standard, and % itself: this is a
        // file name, in which a % is a character and not an escape.
        if (byte <= 0x20 || byte >= 0x7F || c == '"' || c == '#' || c == '%' || c == '<' || c == '>' || c == '?' ||
            c == '`' || c == '{' || c == '}') {
            out += '%';
            out += kHex[byte >> 4];
            out += kHex[byte & 15];
        } else {
            out += c;
        }
    }
    return out;
}

namespace {

bool startsWithIgnoringCase(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (size_t i = 0; i < prefix.size(); ++i) {
        const char a = text[i] >= 'A' && text[i] <= 'Z' ? static_cast<char>(text[i] - 'A' + 'a') : text[i];
        if (a != prefix[i]) {
            return false;
        }
    }
    return true;
}

// "file:///UI/x.png" and "file://localhost/UI/x.png" -> "UI/x.png". Nullopt for
// a file URL of another host, or one without a path.
std::optional<std::string> pathOfFileUrl(std::string_view url) {
    std::string_view rest = url.substr(5); // after "file:"
    if (rest.substr(0, 2) != "//") {
        return std::nullopt;
    }
    rest.remove_prefix(2);
    const size_t slash = rest.find('/');
    if (slash == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view host = rest.substr(0, slash);
    if (!host.empty() && !(host.size() == 9 && startsWithIgnoringCase(host, "localhost"))) {
        return std::nullopt;
    }
    return std::string(rest.substr(slash + 1));
}

} // namespace

std::optional<std::string> FileAssetLoader::resolve(std::string_view baseRelative, std::string_view reference) const {
    // Without the query and the fragment. The URLs of a page have the root as
    // theirs, and so does a path from the root. One slash goes: "//server/share"
    // and "file:////server" stay what they are, and the checks below turn them
    // down. What is left is decoded before the checks, so that an escaped
    // "%2e%2e/", "%2F" or "C%3A/" meets them too.
    const std::string raw = toForwardSlashes(reference.substr(0, reference.find_first_of("?#")));
    bool fromRoot = false;
    std::string path;
    if (startsWithIgnoringCase(raw, "file:")) {
        const std::optional<std::string> inRoot = pathOfFileUrl(raw);
        if (!inRoot) {
            XGU_LOG_WARNING("asset loader: rejected \"%.*s\", which is not a file of the UI root",
                            static_cast<int>(reference.size()), reference.data());
            return std::nullopt;
        }
        path = toForwardSlashes(decodePercent(*inRoot));
        fromRoot = true;
    } else if (!raw.empty() && raw[0] == '/') {
        path = toForwardSlashes(decodePercent(std::string_view(raw).substr(1)));
        fromRoot = true;
    } else {
        path = toForwardSlashes(decodePercent(raw));
    }
    if (path.empty()) {
        return std::nullopt; // the root itself
    }
    if (isNonRelative(path) || path.find(':') != std::string::npos || path.find('\0') != std::string::npos) {
        XGU_LOG_WARNING("asset loader: rejected non-relative reference \"%.*s\"", static_cast<int>(reference.size()),
                        reference.data());
        return std::nullopt;
    }
    // Directory of the base document, if any.
    std::string base = fromRoot ? std::string() : toForwardSlashes(baseRelative);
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

std::wstring FileAssetLoader::rootPrefix() const {
    // With the slash, or "C:" would be the current directory of that drive.
    return toWide(root_.empty() ? "./" : root_ + "/").value_or(std::wstring());
}

bool FileAssetLoader::leadsOutside(std::string_view relativePath) const {
    const std::optional<std::string> normalized = normalize(relativePath);
    const std::optional<std::wstring> relative = normalized ? toWide(*normalized) : std::nullopt;
    return relative &&
           openInside(rootPrefix(), *relative, FILE_READ_ATTRIBUTES, FILE_FLAG_BACKUP_SEMANTICS).outside;
}

std::optional<std::string> FileAssetLoader::linkOutside(std::string_view directory) const {
    if (leadsOutside(directory)) {
        return std::string(directory);
    }
    const std::filesystem::path top = rootPrefix() + toWide(directory).value_or(std::wstring());
    std::error_code error;
    // Does not go into links.
    std::filesystem::recursive_directory_iterator entry(
        top, std::filesystem::directory_options::skip_permission_denied, error);
    for (; !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error)) {
        const std::filesystem::file_type type = entry->symlink_status(error).type();
        if (type != std::filesystem::file_type::symlink && type != std::filesystem::file_type::junction) {
            continue;
        }
        const std::u8string name = entry->path().lexically_relative(top).generic_u8string();
        std::string path = std::string(directory) + "/" + std::string(name.begin(), name.end());
        if (leadsOutside(path)) {
            return path;
        }
    }
    return std::nullopt;
}

bool FileAssetLoader::exists(std::string_view relativePath) const {
    const std::optional<std::string> normalized = normalize(relativePath);
    const std::optional<std::wstring> relative = normalized ? toWide(*normalized) : std::nullopt;
    // Without FILE_FLAG_BACKUP_SEMANTICS a directory does not open.
    return relative && openInside(rootPrefix(), *relative, FILE_READ_ATTRIBUTES, FILE_ATTRIBUTE_NORMAL).file;
}

std::optional<std::string> FileAssetLoader::read(std::string_view relativePath) const {
    const std::optional<std::string> normalized = normalize(relativePath);
    if (!normalized || normalized->empty()) {
        return std::nullopt;
    }
    const std::optional<std::wstring> relative = toWide(*normalized);
    if (!relative) {
        XGU_LOG_ERROR("asset loader: \"%s\" is not valid UTF-8; save the file that names it as UTF-8",
                      normalized->c_str());
        return std::nullopt;
    }
    const OpenResult opened = openInside(rootPrefix(), *relative, GENERIC_READ, FILE_FLAG_SEQUENTIAL_SCAN);
    if (opened.outside) {
        XGU_LOG_ERROR("asset loader: \"%s\" is not read: a link leads out of the UI root there", normalized->c_str());
        return std::nullopt;
    }
    if (!opened.file) {
        return std::nullopt;
    }
    LARGE_INTEGER size{};
    GetFileSizeEx(opened.file.get(), &size); // a hint: the file may grow while it is read
    std::string contents;
    try {
        // One byte more, so that the end is found before the buffer has to grow.
        contents.resize(static_cast<size_t>(size.QuadPart) + 1);
    } catch (const std::exception&) { // or the page would fail here again in every frame
        XGU_LOG_ERROR("asset loader: \"%s\" (%lld MB) does not fit into memory", normalized->c_str(),
                      size.QuadPart >> 20);
        return std::nullopt;
    }
    size_t length = 0;
    for (;;) {
        if (length == contents.size()) {
            contents.resize(length * 2);
        }
        const auto wanted = static_cast<DWORD>(std::min<size_t>(contents.size() - length, 1u << 30));
        DWORD count = 0;
        if (!ReadFile(opened.file.get(), contents.data() + length, wanted, &count, nullptr)) {
            return std::nullopt;
        }
        if (count == 0) {
            break;
        }
        length += count;
    }
    contents.resize(length);
    if (contents.starts_with("\xEF\xBB\xBF")) {
        contents.erase(0, 3);
    }
    return contents;
}

} // namespace xgu
