#include "layout/Scrollbars.h"

#include "css/ComputedStyle.h"
#include "layout/LayoutBox.h"

#include <algorithm>

namespace xgu::layout {
namespace {

constexpr float kMinThumb = 16.0f;
// The thumb is thin, so the pointer gets a strip of this width along the edge.
constexpr float kGrabWidth = 12.0f;

} // namespace

Scrollbars scrollbarsOf(const LayoutBox& box) {
    Scrollbars bars;
    const css::ComputedStyle* style = box.style();
    if (!style || style->scrollbarWidth == css::ScrollbarWidth::None ||
        (!box.scrollsVertically() && !box.scrollsHorizontally())) {
        return bars;
    }
    const bool thin = style->scrollbarWidth == css::ScrollbarWidth::Thin;
    const auto thickness = [&](uint8_t bar) {
        const bool active = (box.activeScrollbars() & bar) != 0;
        return thin ? (active ? 6.0f : 2.0f) : (active ? 8.0f : 4.0f);
    };
    const Rect padding = box.paddingBox();
    // One pixel from the edge, and not wider than the box: it is painted without a clip.
    if (box.scrollsVertically()) {
        const float size = std::min(thickness(LayoutBox::kScrollbarVertical), std::max(0.0f, padding.width - 1.0f));
        const float length = std::min(padding.height, std::max(kMinThumb, padding.height * padding.height /
                                                                              std::max(1.0f, box.scrollHeight())));
        ScrollbarPart part;
        part.track = Rect{padding.right() - size - 1.0f, padding.y, size, padding.height};
        part.travel = padding.height - length;
        const float offset = box.maxScrollTop() > 0.0f ? part.travel * (box.scrollTop() / box.maxScrollTop()) : 0.0f;
        part.thumb = Rect{part.track.x, padding.y + offset, size, length};
        const float grab = std::min(kGrabWidth, padding.width * 0.5f);
        part.grab = Rect{padding.right() - grab, part.thumb.y, grab, length};
        bars.vertical = part;
    }
    if (box.scrollsHorizontally()) {
        const float size = std::min(thickness(LayoutBox::kScrollbarHorizontal), std::max(0.0f, padding.height - 1.0f));
        const float length = std::min(padding.width, std::max(kMinThumb, padding.width * padding.width /
                                                                             std::max(1.0f, box.scrollWidth())));
        ScrollbarPart part;
        part.track = Rect{padding.x, padding.bottom() - size - 1.0f, padding.width, size};
        part.travel = padding.width - length;
        const float offset =
            box.maxScrollLeft() > 0.0f ? part.travel * (box.scrollLeft() / box.maxScrollLeft()) : 0.0f;
        part.thumb = Rect{padding.x + offset, part.track.y, length, size};
        const float grab = std::min(kGrabWidth, padding.height * 0.5f);
        part.grab = Rect{part.thumb.x, padding.bottom() - grab, length, grab};
        bars.horizontal = part;
    }
    return bars;
}

} // namespace xgu::layout
