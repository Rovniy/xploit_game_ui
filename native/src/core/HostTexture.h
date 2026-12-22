#pragma once

#include "core/ViewSurface.h"

#include <include/core/SkImage.h>
#include <include/core/SkRefCnt.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xgu {

using HostTextureId = uint64_t;

// A picture of the host that pages show, as in <img src="unity:minimap">. The size
// is fixed, the contents are new whenever the host says so.
//
// A display list is recorded on the runtime thread and may be painted many times,
// so it carries a placeholder of the same size, and whoever paints the list puts
// the contents of that moment in its place. New contents therefore cost the page
// nothing: no style, no layout, no recording.
class HostTexture {
public:
    // Takes the GPU half of a texture nobody uses any more. The last one to let go
    // may be any thread, and only the submission thread can free it.
    using Retire = std::function<void(std::unique_ptr<ViewSurface>)>;

    HostTexture(HostTextureId id, uint32_t width, uint32_t height, Retire retire);
    ~HostTexture();

    HostTexture(const HostTexture&) = delete;
    HostTexture& operator=(const HostTexture&) = delete;

    HostTextureId id() const { return id_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }

    // Stands for the contents in a display list; transparent when it is drawn itself.
    const sk_sp<SkImage>& placeholder() const { return placeholder_; }

    // Contents in main memory. Any thread.
    void setPixels(sk_sp<SkImage> image);
    sk_sp<SkImage> pixels() const;

    // Contents on the GPU, created by the provider. The caller holds the device mutex
    // of the render system.
    ViewSurface* surface() const { return surface_.get(); }
    // Returns the surface it replaces.
    std::unique_ptr<ViewSurface> setSurface(std::unique_ptr<ViewSurface> surface);
    // The texture the host draws into, or null. Any thread: the host asks every
    // frame and must not wait for one that is being painted.
    void* nativeTexture() const { return nativeTexture_.load(std::memory_order_acquire); }

private:
    const HostTextureId id_;
    const uint32_t width_;
    const uint32_t height_;
    const Retire retire_;
    const sk_sp<SkImage> placeholder_;
    mutable std::mutex pixelsMutex_;
    sk_sp<SkImage> pixels_;
    std::unique_ptr<ViewSurface> surface_;
    std::atomic<void*> nativeTexture_{nullptr};
};

// Every texture of the process. Any thread.
class HostTextures {
public:
    std::shared_ptr<HostTexture> create(uint32_t width, uint32_t height, HostTexture::Retire retire);
    // Null for an id that was never given out or has been removed.
    std::shared_ptr<HostTexture> find(HostTextureId id) const;
    // The id is void from now on. Pages and frames that still show the texture keep it.
    bool remove(HostTextureId id);
    void removeAll();
    // Removed ones that something still shows as well.
    std::vector<std::shared_ptr<HostTexture>> alive() const;

private:
    struct Entry {
        std::shared_ptr<HostTexture> owner; // null once removed
        std::weak_ptr<HostTexture> texture;
    };

    mutable std::mutex mutex_;
    std::unordered_map<HostTextureId, Entry> entries_;
    HostTextureId lastId_ = 0;
};

// The names under which the page of one view knows textures. Any thread.
class HostTextureNames {
public:
    // "minimap" for "unity:minimap", nullopt for a reference to anything else.
    // "unity://minimap" is the same, and %-escapes are decoded.
    static std::optional<std::string> nameIn(std::string_view reference);

    // Null takes the name away.
    void set(const std::string& name, std::shared_ptr<HostTexture> texture);
    // Null when the name has no texture. The first time that is also a request the
    // host can take.
    std::shared_ptr<HostTexture> find(const std::string& name);

    // Names that got or lost a texture since the last call; the boxes that show
    // them have to be laid out again.
    bool changed() const { return hasChanges_.load(std::memory_order_acquire); }
    std::unordered_set<std::string> takeChanged();

    // A name the page shows and nobody has set. Each one comes once per document.
    bool takeRequest(std::string& name);
    void forgetRequests();

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::shared_ptr<HostTexture>> textures_;
    std::unordered_set<std::string> changed_;
    std::atomic<bool> hasChanges_{false};
    std::unordered_set<std::string> requested_;
    std::vector<std::string> requests_; // not taken yet
};

} // namespace xgu
