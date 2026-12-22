#pragma once

#include <include/core/SkCanvas.h>
#include <include/core/SkImage.h>
#include <include/core/SkRect.h>
#include <include/core/SkRefCnt.h>
#include <include/core/SkSamplingOptions.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace xgu::render {

// The pictures of a page in the size and the format in which the software provider draws
// them. Scaling with mipmaps is by far the most expensive thing Skia does on the CPU, and
// a page shows the same picture in the same size in one frame after another, so it is
// scaled once and copied from then on.
//
// A picture is kept in tiles, and only those that were drawn are made: a small change in
// front of a large background, or a corner of a map, costs no more than what it shows.
//
// Every scaled picture goes this way, the first time too. Whether it was kept already must
// not show in the pixels.
class ScaledImages {
public:
    // Tiles that take more than `budget` bytes are let go, the oldest first, but none that
    // the last frames have drawn.
    ScaledImages(SkColorType format, size_t budget) : format_(format), budget_(budget) {}

    void beginFrame();

    // Draws what SkCanvas::drawImageRect would. False when that is the way to draw it: when
    // the picture is turned, or belongs to a script, which has another one in every frame.
    // May be called from several threads at once.
    bool draw(SkCanvas& canvas, const SkImage& image, const SkRect& source, const SkRect& target,
              const SkSamplingOptions& sampling, const SkPaint* paint, SkCanvas::SrcRectConstraint constraint);

    size_t bytes() const;

private:
    struct Key {
        uint32_t image = 0;
        uint32_t flags = 0;
        std::array<float, 4> source{};
        std::array<int32_t, 4> target{}; // from the corner of the first tile
        std::array<int32_t, 2> tile{};

        bool operator==(const Key& other) const = default;
    };
    struct KeyHash {
        size_t operator()(const Key& key) const;
    };
    struct Tile {
        std::once_flag once;
        std::atomic<bool> claimed{false}; // by the thread that makes the picture
        std::atomic<bool> made{false};
        sk_sp<SkImage> image; // null when there was no memory for it
        size_t bytes = 0;
        uint64_t lastFrame = 0;
    };

    std::shared_ptr<Tile> find(const Key& key, size_t bytes);

    const SkColorType format_;
    const size_t budget_;
    mutable std::mutex mutex_; // guards what follows, but not the pictures in the tiles
    std::unordered_map<Key, std::shared_ptr<Tile>, KeyHash> tiles_;
    size_t bytes_ = 0;
    uint64_t frame_ = 0;
};

} // namespace xgu::render
