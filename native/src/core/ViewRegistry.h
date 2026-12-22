#pragma once

#include "core/View.h"

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace xgu {

using ViewId = uint64_t;

// Slot table with generation counters. Ids are {index:32, generation:32}; a
// destroyed slot bumps its generation so stale ids resolve to nullptr.
class ViewRegistry {
public:
    static constexpr ViewId kInvalid = 0;

    ViewId add(std::unique_ptr<View> view);
    std::unique_ptr<View> remove(ViewId id);
    std::vector<std::unique_ptr<View>> removeAll();

    // Returns nullptr for stale/unknown ids. The pointer stays valid only while
    // the caller holds the registry mutex (see withView) or owns the view.
    View* resolve(ViewId id) const;

    // Keeps a view alive for a thread other than the runtime thread, without holding
    // the registry's lock for as long as the work takes. Empty for stale ids.
    class Pin {
    public:
        Pin() = default;
        Pin(ViewRegistry& registry, View& view) : registry_(&registry), view_(&view) {}
        Pin(Pin&& other) noexcept : registry_(other.registry_), view_(std::exchange(other.view_, nullptr)) {}
        Pin& operator=(Pin&&) = delete;
        ~Pin() {
            if (view_) {
                registry_->unpin(*view_);
            }
        }

        explicit operator bool() const { return view_ != nullptr; }
        View& operator*() const { return *view_; }

    private:
        ViewRegistry* registry_ = nullptr;
        View* view_ = nullptr;
    };
    Pin pin(ViewId id);
    // For a view that has been removed, before it is deleted: returns when the last
    // pin is gone. There can be no new one.
    void waitUntilUnpinned(const View& view);

    // Runs `fn(view)` under the registry lock; returns false for stale ids.
    bool withView(ViewId id, const std::function<void(View&)>& fn);
    void forEach(const std::function<void(ViewId, View&)>& fn);

    size_t size() const;

    static uint32_t indexOf(ViewId id) { return static_cast<uint32_t>(id & 0xFFFFFFFFu); }
    static uint32_t generationOf(ViewId id) { return static_cast<uint32_t>(id >> 32); }
    static ViewId makeId(uint32_t index, uint32_t generation) {
        return (static_cast<ViewId>(generation) << 32) | static_cast<ViewId>(index);
    }

    std::recursive_mutex& mutex() { return mutex_; }

private:
    struct Slot {
        std::unique_ptr<View> view;
        uint32_t generation = 1;
    };

    View* resolveLocked(ViewId id) const;
    void unpin(const View& view);

    mutable std::recursive_mutex mutex_;
    std::vector<const View*> pinned_; // one entry for each pin
    std::condition_variable_any unpinned_;
    std::vector<Slot> slots_;
    std::vector<uint32_t> freeList_;
};

} // namespace xgu
