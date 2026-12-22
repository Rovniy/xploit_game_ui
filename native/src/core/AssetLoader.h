#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace xgu {

// Resolves and reads the files a document may touch (HTML, CSS, scripts,
// images, fonts). Every path is confined to one UI root directory: JavaScript
// never gets arbitrary filesystem access (see docs/architecture.md).
// Any thread may read through it. ImageCache reads a picture on another thread when a
// shared_ptr owns the loader, which its view may outlive then.
class IAssetLoader : public std::enable_shared_from_this<IAssetLoader> {
public:
    virtual ~IAssetLoader() = default;

    // Resolves `reference` (e.g. "./images/x.png") against `baseRelative` (the
    // document's path relative to the root, e.g. "UI/Menu/index.html").
    // Returns the resolved root-relative path with forward slashes, or nullopt
    // when the reference escapes the root or is not a path of it.
    // A reference is a URL, so "my%20icon.png?v=2" names the file "my icon.png".
    // A path from the root ("/img/x.png") and a URL of the root, which is what
    // a page's URLs are ("file:///img/x.png"), start at the root.
    virtual std::optional<std::string> resolve(std::string_view baseRelative, std::string_view reference) const = 0;

    // Reads a root-relative path. Returns nullopt when missing or unreadable.
    // A UTF-8 byte order mark is dropped: none of the parsers expects one.
    virtual std::optional<std::string> read(std::string_view relativePath) const = 0;

    virtual bool exists(std::string_view relativePath) const = 0;
    virtual const std::string& root() const = 0;
};

// Reads from a directory on disk. Rejects absolute paths, drive letters, UNC
// paths, URL schemes, streams of a file ("a.txt:b"), any ".." that would leave
// the root, and links inside the root that lead out of it.
class FileAssetLoader final : public IAssetLoader {
public:
    explicit FileAssetLoader(std::string root);

    std::optional<std::string> resolve(std::string_view baseRelative, std::string_view reference) const override;
    std::optional<std::string> read(std::string_view relativePath) const override;
    bool exists(std::string_view relativePath) const override;
    const std::string& root() const override { return root_; }

    // True for a file or a directory that is there, but outside of the root,
    // which a link inside the root leads to. For what is not read through here.
    bool leadsOutside(std::string_view relativePath) const;
    // The directory itself or the first link in it, at any depth, that leads outside.
    std::optional<std::string> linkOutside(std::string_view directory) const;

    // Normalises "a/./b/../c" to "a/c"; rejects escapes and colons. Exposed for tests.
    static std::optional<std::string> normalize(std::string_view path);
    // True for absolute paths, drive letters, UNC paths and "scheme:" references.
    static bool isNonRelative(std::string_view reference);
    // Turns a file path into a reference resolve() gives back unchanged, for the
    // host's own paths: "UI/C#/menu.html" is a directory, not a fragment.
    static std::string toReference(std::string_view path);
    // "my%20icon" -> "my icon". A % that starts no escape stays as it is.
    static std::string decodePercent(std::string_view text);
    // The URL a page sees for a root-relative path: "UI/My Menu/index.html" ->
    // "file:///UI/My%20Menu/index.html". The root is the root of the URLs.
    static std::string toFileUrl(std::string_view relativePath);

private:
    std::wstring rootPrefix() const;

    std::string root_;
};

} // namespace xgu
