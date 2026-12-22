#include "paint/ImageCache.h"

#include "core/AssetLoader.h"
#include "core/DataUrl.h"
#include "core/HostTexture.h"
#include "core/Log.h"
#include "dom/Document.h"

#include <include/codec/SkCodec.h>
#include <include/core/SkData.h>

#include <iterator>
#include <utility>

namespace xgu::paint {
namespace {

// No root contains a line break, so no two pairs share a key.
std::string keyFor(const std::string& root, const std::string& path) { return root + '\n' + path; }

// PNG, JPEG or WebP bytes as an image with mipmaps; null, with an error in the
// log that names `what`, when they are not one.
sk_sp<SkImage> decodeImage(const std::string& bytes, const std::string& what) {
    sk_sp<SkData> data = SkData::MakeWithCopy(bytes.data(), bytes.size());
    std::unique_ptr<SkCodec> codec = SkCodec::MakeFromData(std::move(data));
    if (!codec) {
        XGU_LOG_ERROR("image: \"%s\" is not a supported format (PNG, JPEG and WebP are)", what.c_str());
        return nullptr;
    }
    auto [decoded, result] = codec->getImage();
    if (result != SkCodec::kSuccess || !decoded) {
        XGU_LOG_ERROR("image: cannot decode \"%s\" (codec result %d)", what.c_str(), static_cast<int>(result));
        return nullptr;
    }
    sk_sp<SkImage> withMipmaps = decoded->withDefaultMipmaps();
    return withMipmaps ? std::move(withMipmaps) : std::move(decoded);
}

} // namespace

size_t ImageCache::bytesOf(const SkImage& image) {
    const size_t base = image.imageInfo().computeMinByteSize();
    return image.hasMipmaps() ? base + base / 3 : base;
}

ImageCache& ImageCache::instance() {
    static ImageCache* cache = new ImageCache(); // outlives static destructors
    return *cache;
}

sk_sp<SkImage> ImageCache::get(const IAssetLoader& loader, std::string_view baseRelative,
                               std::string_view reference) {
    if (reference.empty()) {
        return nullptr;
    }
    if (isDataUrl(reference)) {
        return getData(reference);
    }
    const std::optional<std::string> resolved = loader.resolve(baseRelative, reference);
    if (!resolved) {
        XGU_LOG_ERROR("image: \"%.*s\" was rejected (outside the UI root)", static_cast<int>(reference.size()),
                      reference.data());
        return nullptr;
    }
    return getResolved(loader, *resolved);
}

sk_sp<SkImage> ImageCache::getResolved(const IAssetLoader& loader, const std::string& resolvedPath) {
    const std::string key = keyFor(loader.root(), resolvedPath);
    {
        std::lock_guard lock(mutex_);
        if (const auto it = index_.find(key); it != index_.end()) {
            entries_.splice(entries_.begin(), entries_, it->second);
            return it->second->image;
        }
    }

    sk_sp<SkImage> image;
    if (const std::optional<std::string> bytes = loader.read(resolvedPath)) {
        image = decodeImage(*bytes, resolvedPath);
    } else {
        XGU_LOG_ERROR("image: cannot read \"%s\"", resolvedPath.c_str());
    }
    return remember(key, std::move(image));
}

sk_sp<SkImage> ImageCache::getData(std::string_view url) {
    // The URL is its own key: it is the picture. It loses its tabs and line
    // breaks, as URLs do, so no key of a data: URL has the line break that
    // every key of a file has, and none is forgotten with a root.
    std::string withoutBreaks;
    if (url.find_first_of("\t\n\r") != std::string_view::npos) {
        for (const char c : url) {
            if (c != '\t' && c != '\n' && c != '\r') {
                withoutBreaks.push_back(c);
            }
        }
        url = withoutBreaks;
    }
    {
        std::lock_guard lock(mutex_);
        if (const auto it = index_.find(url); it != index_.end()) {
            entries_.splice(entries_.begin(), entries_, it->second);
            return it->second->image;
        }
    }
    sk_sp<SkImage> image;
    if (const std::optional<DataUrl> data = parseDataUrl(url)) {
        image = decodeImage(data->bytes, describeDataUrl(url));
    } else {
        XGU_LOG_ERROR("image: \"%s\" is not a valid data: URL", describeDataUrl(url).c_str());
    }
    return remember(std::string(url), std::move(image));
}

sk_sp<SkImage> ImageCache::remember(const std::string& key, sk_sp<SkImage> image) {
    std::lock_guard lock(mutex_);
    if (const auto it = index_.find(key); it != index_.end()) {
        erase(it->second);
    }
    entries_.push_front(Entry{key, image, image ? bytesOf(*image) : 0});
    index_[key] = entries_.begin();
    bytes_ += entries_.front().bytes;
    trim();
    return image;
}

void ImageCache::erase(Entries::iterator entry) {
    bytes_ -= entry->bytes;
    index_.erase(entry->key);
    entries_.erase(entry);
}

void ImageCache::trim() {
    for (auto next = entries_.end(); bytes_ > budget_ && next != entries_.begin();) {
        const auto entry = std::prev(next);
        // The newest image stays even when it is over the budget on its own. An image
        // that is held elsewhere would free nothing, and a failure takes no room.
        if (entry == entries_.begin() || !entry->image || !entry->image->unique()) {
            next = entry;
        } else {
            erase(entry);
        }
    }
}

void ImageCache::dropUnused() {
    std::lock_guard lock(mutex_);
    trim();
}

template <typename Predicate>
void ImageCache::eraseFrom(const std::string& root, Predicate matches) {
    const std::string prefix = keyFor(root, {});
    for (auto it = entries_.begin(); it != entries_.end();) {
        const auto entry = it++;
        if (entry->key.starts_with(prefix) && matches(*entry)) {
            erase(entry);
        }
    }
}

void ImageCache::forgetFailures(const std::string& root) {
    std::lock_guard lock(mutex_);
    eraseFrom(root, [](const Entry& entry) { return !entry.image; });
}

void ImageCache::evict(const std::string& root) {
    std::lock_guard lock(mutex_);
    eraseFrom(root, [](const Entry&) { return true; });
}

void ImageCache::clear() {
    std::lock_guard lock(mutex_);
    index_.clear();
    entries_.clear();
    bytes_ = 0;
}

void ImageCache::setBudget(size_t bytes) {
    std::lock_guard lock(mutex_);
    budget_ = bytes;
    trim();
}

size_t ImageCache::budget() const {
    std::lock_guard lock(mutex_);
    return budget_;
}

size_t ImageCache::size() const {
    std::lock_guard lock(mutex_);
    return entries_.size();
}

size_t ImageCache::bytes() const {
    std::lock_guard lock(mutex_);
    return bytes_;
}

ImageSource findImage(const dom::Document& document, const std::string& reference) {
    if (const std::optional<std::string> name = HostTextureNames::nameIn(reference)) {
        std::shared_ptr<HostTexture> texture =
            document.hostTextures() ? document.hostTextures()->find(*name) : nullptr;
        sk_sp<SkImage> placeholder = texture ? texture->placeholder() : nullptr;
        return {std::move(placeholder), std::move(texture)};
    }
    if (isDataUrl(reference)) {
        return {ImageCache::instance().getData(reference), nullptr};
    }
    const IAssetLoader* loader = document.assetLoader();
    return {loader ? ImageCache::instance().get(*loader, document.url(), reference) : nullptr, nullptr};
}

} // namespace xgu::paint
