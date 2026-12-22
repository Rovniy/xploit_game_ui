#include "paint/ImageCache.h"

#include "core/AssetLoader.h"
#include "core/DataUrl.h"
#include "core/HostTexture.h"
#include "core/Log.h"
#include "dom/Document.h"

#include <include/codec/SkCodec.h>
#include <include/core/SkData.h>

#include <algorithm>
#include <iterator>
#include <system_error>
#include <utility>

namespace xgu::paint {
namespace {

// No root contains a line break, so no two pairs share a key.
std::string keyFor(const std::string& root, const std::string& path) { return root + '\n' + path; }

// A data: URL without its tabs and line breaks, which are no part of a URL. So no key
// of one has the line break that every key of a file has, and none is forgotten with
// a root.
std::string withoutBreaks(std::string_view url) {
    std::string result;
    for (const char c : url) {
        if (c != '\t' && c != '\n' && c != '\r') {
            result.push_back(c);
        }
    }
    return result;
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

PendingImage::PendingImage(std::string key, std::string name, Read read)
    : key_(std::move(key)), name_(std::move(name)), viewId_(Log::currentViewId()), read_(std::move(read)) {}

PendingImage::~PendingImage() = default;

SkISize PendingImage::open() {
    std::unique_lock lock(mutex_);
    if (stage_ != Stage::Asked) {
        changed_.wait(lock, [this] { return stage_ >= Stage::Opened; });
        return size_;
    }
    stage_ = Stage::Opening;
    lock.unlock();
    std::unique_ptr<SkCodec> codec;
    try {
        const LogViewScope logScope(viewId_);
        if (const std::optional<std::string> bytes = read_()) {
            codec = SkCodec::MakeFromData(SkData::MakeWithCopy(bytes->data(), bytes->size()));
            if (!codec) {
                XGU_LOG_ERROR("image: \"%s\" is not a supported format (PNG, JPEG and WebP are)", name_.c_str());
            }
        }
    } catch (...) {
        logException("reading an image"); // or those who wait would wait for ever
    }
    lock.lock();
    read_ = nullptr;
    codec_ = std::move(codec);
    size_ = codec_ ? codec_->dimensions() : SkISize::MakeEmpty();
    stage_ = Stage::Opened;
    changed_.notify_all();
    return size_;
}

bool PendingImage::decode() {
    open();
    std::unique_lock lock(mutex_);
    if (stage_ != Stage::Opened) {
        changed_.wait(lock, [this] { return stage_ == Stage::Done; });
        return false;
    }
    stage_ = Stage::Decoding;
    const std::unique_ptr<SkCodec> codec = std::move(codec_);
    lock.unlock();
    sk_sp<SkImage> image;
    try {
        const LogViewScope logScope(viewId_);
        if (codec) {
            auto [decoded, result] = codec->getImage();
            if (result == SkCodec::kSuccess && decoded) {
                image = decoded->withDefaultMipmaps();
                if (!image) {
                    image = std::move(decoded);
                }
            } else {
                XGU_LOG_ERROR("image: cannot decode \"%s\" (codec result %d)", name_.c_str(),
                              static_cast<int>(result));
            }
        }
    } catch (...) {
        logException("decoding an image");
    }
    lock.lock();
    image_ = std::move(image);
    stage_ = Stage::Done;
    done_.store(true, std::memory_order_release);
    changed_.notify_all();
    return true;
}

sk_sp<SkImage> PendingImage::image() {
    std::lock_guard lock(mutex_);
    return image_;
}

sk_sp<SkImage> ImageCache::get(const IAssetLoader& loader, std::string_view baseRelative,
                               std::string_view reference) {
    const std::optional<Found> found = find(loader, baseRelative, reference);
    if (!found) {
        return nullptr;
    }
    return found->pending ? finish(*found->pending) : found->image;
}

ImageCache::Later ImageCache::getLater(const IAssetLoader& loader, std::string_view baseRelative,
                                       std::string_view reference) {
    const std::optional<Found> found = find(loader, baseRelative, reference);
    if (!found) {
        return {};
    }
    if (!found->pending) {
        return {found->image, nullptr};
    }
    if (!found->pending->done() && leaveToThreads(loader, found->pending)) {
        return {nullptr, found->pending};
    }
    return {finish(*found->pending), nullptr};
}

SkISize ImageCache::sizeOf(const IAssetLoader& loader, std::string_view baseRelative, std::string_view reference) {
    const std::optional<Found> found = find(loader, baseRelative, reference);
    if (!found) {
        return SkISize::MakeEmpty();
    }
    if (!found->pending) {
        return found->size;
    }
    const SkISize size = found->pending->open();
    if (size.isEmpty()) {
        finish(*found->pending); // there is nothing to decode, only to remember
    } else {
        leaveToThreads(loader, found->pending); // who asks for the size shows it next
    }
    return size;
}

std::optional<ImageCache::Found> ImageCache::find(const IAssetLoader& loader, std::string_view baseRelative,
                                                  std::string_view reference) {
    if (reference.empty()) {
        return std::nullopt;
    }
    if (isDataUrl(reference)) {
        std::string cleaned;
        if (reference.find_first_of("\t\n\r") != std::string_view::npos) {
            cleaned = withoutBreaks(reference);
            reference = cleaned;
        }
        return findKey(reference, [reference] { // the URL is its own key: it is the picture
            std::string url(reference);
            std::string name = describeDataUrl(url);
            auto read = [url, name]() -> std::optional<std::string> {
                std::optional<DataUrl> data = parseDataUrl(url);
                if (!data) {
                    XGU_LOG_ERROR("image: \"%s\" is not a valid data: URL", name.c_str());
                    return std::nullopt;
                }
                return std::move(data->bytes);
            };
            return std::make_shared<PendingImage>(std::move(url), std::move(name), std::move(read));
        });
    }
    const std::optional<std::string> path = loader.resolve(baseRelative, reference);
    if (!path) {
        XGU_LOG_ERROR("image: \"%.*s\" was rejected (outside the UI root)", static_cast<int>(reference.size()),
                      reference.data());
        return std::nullopt;
    }
    const std::string key = keyFor(loader.root(), *path);
    return findKey(key, [&] {
        const auto readFrom = [path = *path](const IAssetLoader& files) {
            std::optional<std::string> bytes = files.read(path);
            if (!bytes) {
                XGU_LOG_ERROR("image: cannot read \"%s\"", path.c_str());
            }
            return bytes;
        };
        PendingImage::Read read;
        if (std::shared_ptr<const IAssetLoader> shared = loader.weak_from_this().lock()) {
            read = [shared = std::move(shared), readFrom] { return readFrom(*shared); };
        } else {
            read = [&loader, readFrom] { return readFrom(loader); };
        }
        return std::make_shared<PendingImage>(key, *path, std::move(read));
    });
}

template <typename Start>
ImageCache::Found ImageCache::findKey(std::string_view key, const Start& start) {
    std::lock_guard lock(mutex_);
    if (const auto it = index_.find(key); it != index_.end()) {
        entries_.splice(entries_.begin(), entries_, it->second);
        const Entry& entry = *it->second;
        return {entry.image, entry.size, entry.pending};
    }
    Entry entry;
    entry.key = key;
    entry.pending = start();
    entries_.push_front(std::move(entry));
    index_[entries_.front().key] = entries_.begin();
    return {nullptr, SkISize::MakeEmpty(), entries_.front().pending};
}

sk_sp<SkImage> ImageCache::finish(PendingImage& pending) {
    const bool decodedHere = pending.decode();
    sk_sp<SkImage> image = pending.image();
    if (!decodedHere) {
        return image;
    }
    const SkISize size = pending.open();
    std::lock_guard lock(mutex_);
    // It may have been forgotten since, and asked for anew.
    if (const auto it = index_.find(pending.key_); it != index_.end() && it->second->pending.get() == &pending) {
        Entry& entry = *it->second;
        entry.image = image;
        entry.bytes = image ? bytesOf(*image) : 0;
        entry.size = size;
        entry.pending.reset(); // the caller holds it too
        bytes_ += entry.bytes;
        trim();
    }
    return image;
}

bool ImageCache::leaveToThreads(const IAssetLoader& loader, const std::shared_ptr<PendingImage>& pending) {
    if (loader.weak_from_this().expired()) {
        return false; // nothing says how long it lives
    }
    {
        std::lock_guard lock(queueMutex_);
        if (!onDecoded_) {
            return false;
        }
        if (std::exchange(pending->queued_, true)) {
            return true;
        }
        queue_.push_back(pending);
        if (threads_.empty()) {
            // The game needs its processors too.
            const unsigned count = std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u);
            try {
                for (unsigned i = 0; i < count; ++i) {
                    threads_.emplace_back([this] { work(); });
                }
            } catch (const std::system_error&) { // no thread to be had, or fewer
                if (threads_.empty()) {
                    queue_.pop_back();
                    pending->queued_ = false;
                    return false;
                }
            }
        }
    }
    queueChanged_.notify_one();
    return true;
}

void ImageCache::work() {
    for (;;) {
        std::shared_ptr<PendingImage> next;
        std::function<void()> onDecoded;
        {
            std::unique_lock lock(queueMutex_);
            queueChanged_.wait(lock, [this] { return !onDecoded_ || !queue_.empty(); });
            if (!onDecoded_) {
                return;
            }
            next = std::move(queue_.front());
            queue_.pop_front();
            onDecoded = onDecoded_;
        }
        try {
            finish(*next);
            next.reset(); // or a picture nobody shows would not go when the budget is spent
            onDecoded();
        } catch (...) {
            logException("decoding an image"); // out of memory; the game goes on
        }
    }
}

void ImageCache::startThreads(std::function<void()> onDecoded) {
    std::lock_guard lock(queueMutex_);
    onDecoded_ = std::move(onDecoded);
}

void ImageCache::stopThreads() {
    std::vector<std::thread> threads;
    {
        std::lock_guard lock(queueMutex_);
        onDecoded_ = nullptr;
        for (const std::shared_ptr<PendingImage>& pending : queue_) {
            pending->queued_ = false;
        }
        queue_.clear();
        threads.swap(threads_);
    }
    queueChanged_.notify_all();
    for (std::thread& thread : threads) {
        thread.join();
    }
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
    eraseFrom(root, [](const Entry& entry) { return !entry.image && !entry.pending; });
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

namespace {

// For a page without files, which can show a data: URL all the same.
class NoFiles final : public IAssetLoader {
public:
    std::optional<std::string> resolve(std::string_view, std::string_view) const override { return std::nullopt; }
    std::optional<std::string> read(std::string_view) const override { return std::nullopt; }
    bool exists(std::string_view) const override { return false; }
    const std::string& root() const override { return root_; }

private:
    std::string root_;
};

// Null when there is no place to look for the picture.
const IAssetLoader* loaderFor(const dom::Document& document, const std::string& reference) {
    static const std::shared_ptr<const NoFiles> noFiles = std::make_shared<const NoFiles>();
    const IAssetLoader* loader = document.assetLoader();
    return loader || !isDataUrl(reference) ? loader : noFiles.get();
}

ImageSource hostImage(const dom::Document& document, const std::string& name) {
    std::shared_ptr<HostTexture> texture = document.hostTextures() ? document.hostTextures()->find(name) : nullptr;
    sk_sp<SkImage> placeholder = texture ? texture->placeholder() : nullptr;
    return {std::move(placeholder), std::move(texture), nullptr};
}

} // namespace

ImageSource findImage(const dom::Document& document, const std::string& reference) {
    if (const std::optional<std::string> name = HostTextureNames::nameIn(reference)) {
        return hostImage(document, *name);
    }
    const IAssetLoader* loader = loaderFor(document, reference);
    return {loader ? ImageCache::instance().get(*loader, document.url(), reference) : nullptr, nullptr, nullptr};
}

ImageSource findImageLater(const dom::Document& document, const std::string& reference) {
    if (const std::optional<std::string> name = HostTextureNames::nameIn(reference)) {
        return hostImage(document, *name);
    }
    const IAssetLoader* loader = loaderFor(document, reference);
    if (!loader) {
        return {};
    }
    ImageCache::Later found = ImageCache::instance().getLater(*loader, document.url(), reference);
    return {std::move(found.image), nullptr, std::move(found.pending)};
}

SkISize findImageSize(const dom::Document& document, const std::string& reference) {
    if (const std::optional<std::string> name = HostTextureNames::nameIn(reference)) {
        const sk_sp<SkImage> image = hostImage(document, *name).image;
        return image ? image->dimensions() : SkISize::MakeEmpty();
    }
    const IAssetLoader* loader = loaderFor(document, reference);
    return loader ? ImageCache::instance().sizeOf(*loader, document.url(), reference) : SkISize::MakeEmpty();
}

} // namespace xgu::paint
