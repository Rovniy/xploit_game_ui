#include "render/skia/ScaledImages.h"

#include <include/core/SkBitmap.h>
#include <include/core/SkImageInfo.h>
#include <include/core/SkMatrix.h>
#include <include/core/SkPaint.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>
#include <vector>

namespace xgu::render {
namespace {

// Low ones, for the threads that draw a frame divide it from the top down.
constexpr int kTileWidth = 256;
constexpr int kTileHeight = 64;
// How finely the place of a picture between two pixels is told apart. Boxes in a row end up
// at the same fraction but for the rounding, and are to share what was scaled.
constexpr float kSteps = 256.0f;
// Further out a float has no such steps left.
constexpr float kFarthest = 32768.0f;
// A tile that was drawn so many frames ago is still in use.
constexpr uint64_t kFramesInUse = 2;

} // namespace

size_t ScaledImages::KeyHash::operator()(const Key& key) const {
    size_t hash = key.image;
    const auto add = [&hash](size_t value) { hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2); };
    add(key.flags);
    for (const float value : key.source) add(std::hash<float>{}(value));
    for (const int32_t value : key.target) add(static_cast<size_t>(value));
    for (const int32_t value : key.tile) add(static_cast<size_t>(value));
    return hash;
}

void ScaledImages::beginFrame() {
    std::lock_guard lock(mutex_);
    ++frame_;
    if (bytes_ <= budget_) {
        return;
    }
    std::vector<std::pair<uint64_t, Key>> idle;
    for (const auto& [key, tile] : tiles_) {
        if (tile->lastFrame + kFramesInUse < frame_) {
            idle.emplace_back(tile->lastFrame, key);
        }
    }
    std::sort(idle.begin(), idle.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [lastFrame, key] : idle) {
        if (bytes_ <= budget_) {
            break;
        }
        const auto it = tiles_.find(key);
        bytes_ -= it->second->bytes;
        tiles_.erase(it);
    }
}

size_t ScaledImages::bytes() const {
    std::lock_guard lock(mutex_);
    return bytes_;
}

std::shared_ptr<ScaledImages::Tile> ScaledImages::find(const Key& key, size_t bytes) {
    std::lock_guard lock(mutex_);
    std::shared_ptr<Tile>& tile = tiles_[key];
    if (!tile) {
        tile = std::make_shared<Tile>();
        tile->bytes = bytes;
        bytes_ += bytes;
    }
    tile->lastFrame = frame_;
    return tile;
}

bool ScaledImages::draw(SkCanvas& canvas, const SkImage& image, const SkRect& source, const SkRect& target,
                        const SkSamplingOptions& sampling, const SkPaint* paint,
                        SkCanvas::SrcRectConstraint constraint) {
    // Only the pictures of files have mipmaps. A canvas and a texture of the game are
    // another picture whenever they have changed.
    if (!image.hasMipmaps() || sampling.mipmap == SkMipmapMode::kNone) {
        return false;
    }
    if (paint && (!paint->isSrcOver() || paint->getMaskFilter() || paint->getImageFilter())) {
        return false;
    }
    const SkMatrix matrix = canvas.getTotalMatrix();
    if (!matrix.isScaleTranslate() || matrix.getScaleX() <= 0.0f || matrix.getScaleY() <= 0.0f) {
        return false;
    }
    const SkRect exact = matrix.mapRect(target);
    if (!exact.isFinite() || std::max({-exact.left(), -exact.top(), exact.right(), exact.bottom()}) > kFarthest) {
        return false;
    }
    const SkIRect bounds = exact.roundOut();
    const auto steps = [](float from, int origin) {
        return static_cast<int32_t>(std::lround((from - static_cast<float>(origin)) * kSteps));
    };
    Key key;
    key.image = image.uniqueID();
    const bool smooth = paint && paint->isAntiAlias();
    key.flags = (smooth ? 1u : 0u) | (constraint == SkCanvas::kStrict_SrcRectConstraint ? 2u : 0u);
    key.source = {source.left(), source.top(), source.right(), source.bottom()};
    key.target = {steps(exact.left(), bounds.left()), steps(exact.top(), bounds.top()),
                  steps(exact.right(), bounds.left()), steps(exact.bottom(), bounds.top())};
    const SkRect placed = SkRect::MakeLTRB(static_cast<float>(key.target[0]) / kSteps,
                                           static_cast<float>(key.target[1]) / kSteps,
                                           static_cast<float>(key.target[2]) / kSteps,
                                           static_cast<float>(key.target[3]) / kSteps);

    SkIRect visible = bounds;
    if (!visible.intersect(canvas.getDeviceClipBounds())) {
        return true;
    }
    visible.offset(-bounds.left(), -bounds.top());

    SkAutoCanvasRestore restore(&canvas, true);
    canvas.resetMatrix();
    const auto make = [&](Tile& tile, const SkIRect& area) {
        SkBitmap bitmap;
        if (!bitmap.tryAllocPixels(SkImageInfo::Make(area.size(), format_, kPremul_SkAlphaType))) {
            return;
        }
        bitmap.eraseColor(SK_ColorTRANSPARENT);
        SkCanvas scaled(bitmap);
        scaled.translate(static_cast<float>(-area.left()), static_cast<float>(-area.top()));
        SkPaint edges;
        edges.setAntiAlias(smooth);
        scaled.drawImageRect(&image, source, placed, sampling, &edges, constraint);
        if (SkBitmap::ComputeIsOpaque(bitmap)) {
            bitmap.setAlphaType(kOpaque_SkAlphaType); // copied, not blended
        }
        bitmap.setImmutable();
        tile.image = bitmap.asImage();
    };
    const auto drawTile = [&](Tile& tile, const SkIRect& area) {
        // Waits for a thread that is at it, and does the work of one that has failed.
        std::call_once(tile.once, [&] {
            make(tile, area);
            tile.made = true;
        });
        const SkRect place = SkRect::Make(area.makeOffset(bounds.topLeft()));
        if (tile.image) {
            // Linear, for a layer that does not lie on whole pixels. On whole pixels, which
            // is the rule, Skia copies.
            canvas.drawImage(tile.image, place.left(), place.top(), SkSamplingOptions(SkFilterMode::kLinear), paint);
        } else {
            SkAutoCanvasRestore clip(&canvas, true);
            canvas.clipRect(place);
            canvas.setMatrix(matrix);
            canvas.drawImageRect(&image, source, target, sampling, paint, constraint);
        }
    };
    // Tiles that another thread is making. There is other work to do in the meantime.
    std::vector<std::pair<std::shared_ptr<Tile>, SkIRect>> later;
    for (int row = visible.top() / kTileHeight; row * kTileHeight < visible.bottom(); ++row) {
        for (int column = visible.left() / kTileWidth; column * kTileWidth < visible.right(); ++column) {
            const SkIRect area = SkIRect::MakeLTRB(column * kTileWidth, row * kTileHeight,
                                                   std::min((column + 1) * kTileWidth, bounds.width()),
                                                   std::min((row + 1) * kTileHeight, bounds.height()));
            key.tile = {column, row};
            std::shared_ptr<Tile> tile = find(key, static_cast<size_t>(area.width()) * area.height() * 4u);
            if (tile->made || !tile->claimed.exchange(true)) {
                drawTile(*tile, area);
            } else {
                later.emplace_back(std::move(tile), area);
            }
        }
    }
    for (const auto& [tile, area] : later) {
        drawTile(*tile, area);
    }
    return true;
}

} // namespace xgu::render
