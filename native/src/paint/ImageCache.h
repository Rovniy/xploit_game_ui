#pragma once

#include <include/core/SkImage.h>
#include <include/core/SkRefCnt.h>

#include <cstddef>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace xgu {
class HostTexture;
class IAssetLoader;
} // namespace xgu

namespace xgu::dom {
class Document;
}

namespace xgu::paint {

// Decoded images, keyed by the UI root and the path they were loaded from: two
// views may have the same "img/icon.png" under different roots. The ones used
// longest ago go when the decoded pixels outgrow the budget, but never one that
// somebody still holds: the pictures of the last frame are held by its Painter, and
// without them every frame would decode anew what the one before it threw out.
//
// Decoding is synchronous on first use: UI images are small and the runtime
// thread owns both layout and paint, so a background decoder would only add
// ordering problems for the MVP (Stage 10 revisits this).
class ImageCache {
public:
    static constexpr size_t kDefaultBudgetBytes = 256u * 1024u * 1024u;

    static ImageCache& instance();

    // Resolves `reference` against `baseRelative` through `loader`, decodes it
    // and caches the result. Returns nullptr when the path is refused, missing
    // or not a supported format; the failure is cached too, so a broken <img>
    // is not retried on every frame. Images carry mipmaps: UI art is usually
    // drawn smaller than it was made, and aliases without them.
    sk_sp<SkImage> get(const IAssetLoader& loader, std::string_view baseRelative, std::string_view reference);

    // Already-resolved root-relative path.
    sk_sp<SkImage> getResolved(const IAssetLoader& loader, const std::string& resolvedPath);
    // The picture of a data: URL, which belongs to no UI root.
    sk_sp<SkImage> getData(std::string_view url);

    // Forgets what could not be loaded from `root`; a new document tries again.
    void forgetFailures(const std::string& root);
    // Forgets everything from `root`, so a reload sees the files as they are now.
    void evict(const std::string& root);
    void clear();

    // Lets go of what is over the budget. For after the last holder of an image let go.
    void dropUnused();

    void setBudget(size_t bytes);
    size_t budget() const;
    size_t size() const;
    size_t bytes() const;
    // What the decoded pixels of an image take, with its mipmaps.
    static size_t bytesOf(const SkImage& image);

private:
    struct Entry {
        std::string key;
        sk_sp<SkImage> image; // null means "tried and failed"
        size_t bytes = 0;
    };
    using Entries = std::list<Entry>;

    ImageCache() = default;

    // Keeps what was decoded (or that nothing was) under `key`, and returns it.
    sk_sp<SkImage> remember(const std::string& key, sk_sp<SkImage> image);
    // mutex_ held by the caller.
    void erase(Entries::iterator entry);
    void trim();
    template <typename Predicate>
    void eraseFrom(const std::string& root, Predicate matches);

    // Finds a key without a copy of it, which for a data: URL is long.
    struct KeyHash {
        using is_transparent = void;
        size_t operator()(std::string_view key) const { return std::hash<std::string_view>{}(key); }
    };

    mutable std::mutex mutex_;
    Entries entries_; // most recently used first
    std::unordered_map<std::string, Entries::iterator, KeyHash, std::equal_to<>> index_;
    size_t bytes_ = 0;
    size_t budget_ = kDefaultBudgetBytes;
};

// What a src attribute or a url() shows.
struct ImageSource {
    sk_sp<SkImage> image; // null when there is nothing to show
    // Set when the image only stands for a texture of the host.
    std::shared_ptr<HostTexture> texture;

    explicit operator bool() const { return image != nullptr; }
};

// A file under the UI root, the picture of a data: URL, or for "unity:name" a
// texture of the host.
ImageSource findImage(const dom::Document& document, const std::string& reference);

} // namespace xgu::paint
