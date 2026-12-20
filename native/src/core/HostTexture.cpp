#include "core/HostTexture.h"

#include "core/AssetLoader.h"

#include <include/core/SkImageGenerator.h>
#include <include/core/SkImageInfo.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace xgu {
namespace {

// Has a size and no memory: the pixels are only made when something draws the
// placeholder itself, such as a tool that paints a page without a provider.
class EmptyGenerator final : public SkImageGenerator {
public:
    explicit EmptyGenerator(const SkImageInfo& info) : SkImageGenerator(info) {}

protected:
    bool onGetPixels(const SkImageInfo& info, void* pixels, size_t rowBytes, const Options&) override {
        std::memset(pixels, 0, info.computeByteSize(rowBytes));
        return true;
    }
};

sk_sp<SkImage> makePlaceholder(uint32_t width, uint32_t height) {
    return SkImages::DeferredFromGenerator(std::make_unique<EmptyGenerator>(
        SkImageInfo::MakeN32Premul(static_cast<int>(width), static_cast<int>(height))));
}

} // namespace

HostTexture::HostTexture(HostTextureId id, uint32_t width, uint32_t height, Retire retire)
    : id_(id), width_(width), height_(height), retire_(std::move(retire)),
      placeholder_(makePlaceholder(width, height)) {}

HostTexture::~HostTexture() {
    if (surface_ && retire_) {
        retire_(std::move(surface_));
    }
}

void HostTexture::setPixels(sk_sp<SkImage> image) {
    std::lock_guard lock(pixelsMutex_);
    pixels_ = std::move(image);
}

sk_sp<SkImage> HostTexture::pixels() const {
    std::lock_guard lock(pixelsMutex_);
    return pixels_;
}

std::unique_ptr<ViewSurface> HostTexture::setSurface(std::unique_ptr<ViewSurface> surface) {
    nativeTexture_.store(surface ? surface->hostTexture() : nullptr, std::memory_order_release);
    return std::exchange(surface_, std::move(surface));
}

std::shared_ptr<HostTexture> HostTextures::create(uint32_t width, uint32_t height, HostTexture::Retire retire) {
    std::lock_guard lock(mutex_);
    std::erase_if(entries_, [](const auto& entry) { return entry.second.texture.expired(); });
    const HostTextureId id = ++lastId_;
    auto texture = std::make_shared<HostTexture>(id, width, height, std::move(retire));
    entries_.emplace(id, Entry{texture, texture});
    return texture;
}

std::shared_ptr<HostTexture> HostTextures::find(HostTextureId id) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(id);
    return it == entries_.end() ? nullptr : it->second.owner;
}

bool HostTextures::remove(HostTextureId id) {
    std::shared_ptr<HostTexture> last; // let go of outside the lock
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(id);
    if (it == entries_.end() || !it->second.owner) {
        return false;
    }
    last = std::move(it->second.owner);
    it->second.owner.reset();
    return true;
}

void HostTextures::removeAll() {
    std::vector<std::shared_ptr<HostTexture>> last;
    std::lock_guard lock(mutex_);
    for (auto& [id, entry] : entries_) {
        if (entry.owner) {
            last.push_back(std::move(entry.owner));
            entry.owner.reset();
        }
    }
}

std::vector<std::shared_ptr<HostTexture>> HostTextures::alive() const {
    std::vector<std::shared_ptr<HostTexture>> textures;
    std::lock_guard lock(mutex_);
    for (const auto& [id, entry] : entries_) {
        if (std::shared_ptr<HostTexture> texture = entry.texture.lock()) {
            textures.push_back(std::move(texture));
        }
    }
    return textures;
}

std::optional<std::string> HostTextureNames::nameIn(std::string_view reference) {
    constexpr std::string_view kScheme = "unity:";
    constexpr std::string_view kSpace = " \t\r\n\f";
    const size_t start = reference.find_first_not_of(kSpace);
    if (start == std::string_view::npos) {
        return std::nullopt;
    }
    reference = reference.substr(start, reference.find_last_not_of(kSpace) - start + 1);
    const auto sameLetter = [](char a, char b) { return (a >= 'A' && a <= 'Z' ? a + ('a' - 'A') : a) == b; };
    if (reference.size() <= kScheme.size() ||
        !std::equal(kScheme.begin(), kScheme.end(), reference.begin(),
                    [&](char b, char a) { return sameLetter(a, b); })) {
        return std::nullopt;
    }
    reference.remove_prefix(kScheme.size());
    if (reference.starts_with("//")) {
        reference.remove_prefix(2);
    }
    return FileAssetLoader::decodePercent(reference);
}

void HostTextureNames::set(const std::string& name, std::shared_ptr<HostTexture> texture) {
    std::shared_ptr<HostTexture> previous; // let go of outside the lock
    std::lock_guard lock(mutex_);
    const auto it = textures_.find(name);
    if (it != textures_.end()) {
        if (it->second == texture) {
            return;
        }
        previous = std::move(it->second);
        if (texture) {
            it->second = std::move(texture);
        } else {
            textures_.erase(it);
            requested_.insert(name); // taken away on purpose, so do not ask for it
        }
    } else if (texture) {
        textures_.emplace(name, std::move(texture));
    } else {
        return;
    }
    changed_.insert(name);
    hasChanges_.store(true, std::memory_order_release);
}

std::shared_ptr<HostTexture> HostTextureNames::find(const std::string& name) {
    std::lock_guard lock(mutex_);
    if (const auto it = textures_.find(name); it != textures_.end()) {
        return it->second;
    }
    if (requested_.insert(name).second) {
        requests_.push_back(name);
    }
    return nullptr;
}

std::unordered_set<std::string> HostTextureNames::takeChanged() {
    std::lock_guard lock(mutex_);
    hasChanges_.store(false, std::memory_order_release);
    return std::exchange(changed_, {});
}

bool HostTextureNames::takeRequest(std::string& name) {
    std::lock_guard lock(mutex_);
    while (!requests_.empty()) {
        name = std::move(requests_.front());
        requests_.erase(requests_.begin());
        if (!textures_.contains(name)) {
            return true;
        }
    }
    return false;
}

void HostTextureNames::forgetRequests() {
    std::lock_guard lock(mutex_);
    requested_.clear();
    requests_.clear();
}

} // namespace xgu
