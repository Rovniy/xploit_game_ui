#pragma once

#include <include/core/SkRect.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace xgu::render {

// The parts of a surface that changed, in device pixels: a few rectangles instead of
// one around them all, which for two small changes in opposite corners would be the
// whole surface. Few, because the picture is replayed for each of them.
class DamageRegion {
public:
    static constexpr size_t kMaxRects = 8;

    DamageRegion() = default;
    DamageRegion(const SkIRect& rect) { add(rect); }

    bool isEmpty() const { return rects_.empty(); }
    // None is empty. Two may overlap, where one rectangle would be much larger.
    const std::vector<SkIRect>& rects() const { return rects_; }

    SkIRect bounds() const {
        SkIRect all = SkIRect::MakeEmpty();
        for (const SkIRect& rect : rects_) {
            all.join(rect);
        }
        return all;
    }

    // How many pixels are painted, those in two rectangles twice.
    int64_t area() const {
        int64_t sum = 0;
        for (const SkIRect& rect : rects_) {
            sum += areaOf(rect);
        }
        return sum;
    }

    bool contains(int x, int y) const {
        return std::any_of(rects_.begin(), rects_.end(), [&](const SkIRect& rect) { return rect.contains(x, y); });
    }

    void add(SkIRect rect) {
        if (rect.isEmpty()) {
            return;
        }
        for (;;) {
            const auto other = std::find_if(rects_.begin(), rects_.end(), [&rect](const SkIRect& candidate) {
                return costOfJoining(rect, candidate) <= 0;
            });
            if (other == rects_.end()) {
                break;
            }
            rect.join(*other); // larger now, which may bring others within reach
            rects_.erase(other);
        }
        rects_.push_back(rect);
        if (rects_.size() > kMaxRects) {
            joinCheapestPair();
        }
    }

    void add(const DamageRegion& other) {
        for (const SkIRect& rect : other.rects_) {
            add(rect);
        }
    }

private:
    static int64_t areaOf(const SkIRect& rect) { return int64_t{rect.width()} * rect.height(); }

    // Negative when one rectangle is the better choice, because it saves a replay: it may
    // take in three tenths and 4096 pixels more than the two. Chosen by measuring. With
    // less, dozens of small changes cost more on Direct3D 12 than all of them in one.
    static int64_t costOfJoining(const SkIRect& a, const SkIRect& b) {
        SkIRect both = a;
        both.join(b);
        const int64_t apart = areaOf(a) + areaOf(b);
        return areaOf(both) - apart - apart * 3 / 10 - 4096;
    }

    void joinCheapestPair() {
        std::pair<size_t, size_t> cheapest{0, 1};
        int64_t lowest = INT64_MAX;
        for (size_t a = 0; a < rects_.size(); ++a) {
            for (size_t b = a + 1; b < rects_.size(); ++b) {
                if (const int64_t cost = costOfJoining(rects_[a], rects_[b]); cost < lowest) {
                    lowest = cost;
                    cheapest = {a, b};
                }
            }
        }
        SkIRect joined = rects_[cheapest.first];
        joined.join(rects_[cheapest.second]);
        rects_.erase(rects_.begin() + static_cast<std::ptrdiff_t>(cheapest.second));
        rects_.erase(rects_.begin() + static_cast<std::ptrdiff_t>(cheapest.first));
        add(joined);
    }

    std::vector<SkIRect> rects_;
};

} // namespace xgu::render
