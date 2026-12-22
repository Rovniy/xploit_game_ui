#pragma once

#include <include/core/SkImage.h>
#include <include/core/SkRefCnt.h>
#include <include/core/SkSize.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

class SkCodec;

namespace xgu {
class HostTexture;
class IAssetLoader;
} // namespace xgu

namespace xgu::dom {
class Document;
}

namespace xgu::paint {

// A picture that was asked for and is not decoded yet. Whoever needs it first does
// the work, a thread of the cache or the one that cannot go on without it, and
// others who need it meanwhile wait.
class PendingImage {
public:
    using Read = std::function<std::optional<std::string>()>;

    // `read` logs why there is nothing to read. `name` is for the messages.
    PendingImage(std::string key, std::string name, Read read);
    ~PendingImage();

    PendingImage(const PendingImage&) = delete;
    PendingImage& operator=(const PendingImage&) = delete;

    bool done() const { return done_.load(std::memory_order_acquire); }

private:
    friend class ImageCache;
    enum class Stage { Asked, Opening, Opened, Decoding, Done };

    // Reads the file as far as its size. Empty when it is no picture.
    SkISize open();
    // True for the call that decoded it.
    bool decode();
    sk_sp<SkImage> image();

    const std::string key_;
    const std::string name_;
    const uint64_t viewId_; // whose page asked, for the log
    std::atomic<bool> done_{false};
    bool queued_ = false; // guarded by ImageCache::queueMutex_

    std::mutex mutex_;
    std::condition_variable changed_;
    Stage stage_ = Stage::Asked;
    Read read_;
    std::unique_ptr<SkCodec> codec_; // from Opened to Decoding, null when it is no picture
    SkISize size_ = SkISize::MakeEmpty();
    sk_sp<SkImage> image_;
};

// Decoded images, keyed by the UI root and the path they were loaded from: two
// views may have the same "img/icon.png" under different roots. The ones used
// longest ago go when the decoded pixels outgrow the budget, but never one that
// somebody still holds: the pictures of the last frame are held by its Painter, and
// without them every frame would decode anew what the one before it threw out.
//
// Decoding takes most of the time in which a window opens: 40 ms and more for a
// background of 1920x1080. So a frame does not wait for it. It asks with getLater(),
// is thrown away when something was missing, and is recorded again once the threads
// of the cache have decoded that. Without those threads, in the single-threaded
// runtime, everything is decoded where it is asked for.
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

    struct Later {
        sk_sp<SkImage> image;
        std::shared_ptr<PendingImage> pending; // when the image is not there yet
    };
    // The same without waiting: what is not decoded yet is left to the threads.
    Later getLater(const IAssetLoader& loader, std::string_view baseRelative, std::string_view reference);

    // The size alone, which is at the start of a file. Empty when there is no picture.
    // One whose pixels turn out to be damaged keeps its size.
    SkISize sizeOf(const IAssetLoader& loader, std::string_view baseRelative, std::string_view reference);

    // From now on getLater() leaves the work to threads. `onDecoded` is called on one
    // of them after every picture.
    void startThreads(std::function<void()> onDecoded);
    // What they have not started on is decoded where it is asked for.
    void stopThreads();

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
        sk_sp<SkImage> image; // null without `pending` means "tried and failed"
        size_t bytes = 0;
        SkISize size = SkISize::MakeEmpty();   // once it is not pending
        std::shared_ptr<PendingImage> pending; // until it is decoded
    };
    using Entries = std::list<Entry>;

    ImageCache() = default;

    struct Found {
        sk_sp<SkImage> image;
        SkISize size = SkISize::MakeEmpty();
        std::shared_ptr<PendingImage> pending;
    };
    // What is known about a picture. Asks for one that is not. Nothing when the
    // reference is refused.
    std::optional<Found> find(const IAssetLoader& loader, std::string_view baseRelative, std::string_view reference);
    // `start` makes the PendingImage of an unknown key.
    template <typename Start>
    Found findKey(std::string_view key, const Start& start);
    // Decodes it, or waits for who does, and keeps the result.
    sk_sp<SkImage> finish(PendingImage& pending);
    // False when there are no threads.
    bool leaveToThreads(const IAssetLoader& loader, const std::shared_ptr<PendingImage>& pending);
    void work();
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

    // Never held together with mutex_.
    std::mutex queueMutex_;
    std::condition_variable queueChanged_;
    std::deque<std::shared_ptr<PendingImage>> queue_;
    std::vector<std::thread> threads_; // the first picture starts them
    std::function<void()> onDecoded_;  // null while there are none to start
};

// What a src attribute or a url() shows.
struct ImageSource {
    sk_sp<SkImage> image; // null when there is nothing to show
    // Set when the image only stands for a texture of the host.
    std::shared_ptr<HostTexture> texture;
    // Set when there may be an image later, see ImageCache::getLater.
    std::shared_ptr<PendingImage> pending;

    explicit operator bool() const { return image != nullptr; }
};

// A file under the UI root, the picture of a data: URL, or for "unity:name" a
// texture of the host.
ImageSource findImage(const dom::Document& document, const std::string& reference);
// The same without waiting for a picture to be decoded.
ImageSource findImageLater(const dom::Document& document, const std::string& reference);
// Its size, empty when there is nothing to show.
SkISize findImageSize(const dom::Document& document, const std::string& reference);

} // namespace xgu::paint
