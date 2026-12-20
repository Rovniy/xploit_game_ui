#pragma once

#include "render/DisplayList.h"

#include <atomic>
#include <mutex>
#include <optional>

namespace xgu::render {

// Single-slot, latest-wins handoff from the runtime thread (producer) to the
// submission thread (consumer). Dropping an unconsumed frame is free because
// the picture is ref-counted.
class FrameMailbox {
public:
    void publish(DisplayList frame) {
        std::lock_guard lock(mutex_);
        // The texture is updated only inside dirtyPx, so a replaced frame must hand its
        // damage on; otherwise its region (e.g. a window that just opened) is never drawn.
        if (slot_ && slot_->valid() && frame.valid()) {
            if (slot_->sizePx != frame.sizePx || slot_->dirtyPx.isEmpty() || frame.dirtyPx.isEmpty()) {
                frame.dirtyPx = SkIRect::MakeEmpty(); // empty == full viewport
            } else {
                frame.dirtyPx.join(slot_->dirtyPx);
                frame.dirtyPx = frame.withBackdrops(frame.dirtyPx);
            }
        }
        // Kept only when it may have to be painted again without the runtime thread.
        last_ = frame.hostImages.empty() ? DisplayList{} : frame;
        slot_ = std::move(frame);
        pending_.store(true, std::memory_order_release);
    }

    // The texture has new contents: paints the newest frame again, only where it
    // shows the texture. False when it does not.
    bool refresh(const HostTexture& texture) {
        std::lock_guard lock(mutex_);
        const HostImage* shown = last_.find(texture);
        if (!shown) {
            return false;
        }
        if (slot_) {
            // Not painted yet, so it is the same frame; an empty rectangle is all of it.
            if (!slot_->dirtyPx.isEmpty()) {
                slot_->dirtyPx.join(shown->boundsPx);
                slot_->dirtyPx = slot_->withBackdrops(slot_->dirtyPx);
            }
            return true;
        }
        slot_ = last_;
        slot_->dirtyPx = slot_->withBackdrops(shown->boundsPx);
        pending_.store(true, std::memory_order_release);
        return true;
    }

    // Whether the newest frame shows the texture.
    bool shows(const HostTexture& texture) const {
        std::lock_guard lock(mutex_);
        return last_.find(texture) != nullptr;
    }

    std::optional<DisplayList> take() {
        std::lock_guard lock(mutex_);
        pending_.store(false, std::memory_order_release);
        std::optional<DisplayList> out = std::move(slot_);
        slot_.reset();
        return out;
    }

    bool hasPending() const { return pending_.load(std::memory_order_acquire); }

    void clear() {
        std::lock_guard lock(mutex_);
        slot_.reset();
        last_ = {};
        pending_.store(false, std::memory_order_release);
    }

private:
    mutable std::mutex mutex_;
    std::optional<DisplayList> slot_;
    DisplayList last_; // invalid when the newest frame shows no texture of the host
    std::atomic<bool> pending_{false};
};

} // namespace xgu::render
