#include "input/SpatialNavigation.h"

#include "css/ComputedStyle.h"
#include "dom/Element.h"
#include "dom/FormControls.h"
#include "html/HtmlTags.h"
#include "input/ElementGeometry.h"
#include "input/HitTester.h"
#include "layout/LayoutBox.h"
#include "layout/LayoutEngine.h"
#include "paint/BoxGeometry.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace xgu::input {
namespace {

using dom::Element;
using layout::LayoutBox;
using layout::Rect;

constexpr const char* kNames[] = {"up", "down", "left", "right"};

// How far one step scrolls, as a share of the container: what is read goes on where the
// eye was. Whatever a step of this size would show is near enough to get the focus.
constexpr float kScrollShare = 0.5f;
// Boxes that touch may overlap by a rounding error.
constexpr float kTolerance = 0.5f;

bool isVertical(Direction direction) { return direction == Direction::Up || direction == Direction::Down; }

// A rectangle as the direction sees it: `along` grows the way the focus moves.
struct Span {
    float begin = 0.0f;
    float end = 0.0f;
    float size() const { return end - begin; }
};
struct Oriented {
    Span along;
    Span across;
};

Oriented orient(const Rect& rect, Direction direction) {
    const Span x{rect.x, rect.right()};
    const Span y{rect.y, rect.bottom()};
    switch (direction) {
    case Direction::Up:
        return {{-y.end, -y.begin}, x};
    case Direction::Down:
        return {y, x};
    case Direction::Left:
        return {{-x.end, -x.begin}, y};
    case Direction::Right:
        break;
    }
    return {x, y};
}

float overlap(const Span& a, const Span& b) { return std::min(a.end, b.end) - std::max(a.begin, b.begin); }

// Past the origin; or beginning inside of it and ending past it, as the neighbour of a
// button does that grows while it has the focus.
bool liesAhead(const Oriented& origin, const Oriented& box) {
    return box.along.begin >= origin.along.end - kTolerance ||
           (box.along.begin >= origin.along.begin && box.along.end > origin.along.end &&
            overlap(origin.across, box.across) > 0.0f);
}

// The distance function of the draft, with its weights.
float distance(const Oriented& origin, const Oriented& box, Direction direction) {
    constexpr float kAlignWeight = 5.0f;
    const float acrossWeight = isVertical(direction) ? 2.0f : 30.0f;
    const float shared = overlap(origin.across, box.across);
    const float gapAlong = std::max(0.0f, -overlap(origin.along, box.along));
    const float gapAcross = std::max(0.0f, -shared);
    const float size = origin.across.size();
    const bool aligned = shared > 0.0f;
    const float displacement = (gapAcross + (aligned ? 0.0f : size * 0.5f)) * acrossWeight;
    const float alignment = aligned && size > 0.0f ? std::min(shared / size, 1.0f) * kAlignWeight : 0.0f;
    const float area = aligned ? shared * std::max(0.0f, overlap(origin.along, box.along)) : 0.0f;
    return std::hypot(gapAlong, gapAcross) + displacement - alignment - std::sqrt(area);
}

// The part of `rect` inside of `clip`. Nothing when they only touch, unless the
// rectangle has no size to begin with.
std::optional<Rect> clip(const Rect& rect, const Rect& clip) {
    const float left = std::max(rect.x, clip.x);
    const float top = std::max(rect.y, clip.y);
    const float width = std::min(rect.right(), clip.right()) - left;
    const float height = std::min(rect.bottom(), clip.bottom()) - top;
    if (width < 0.0f || height < 0.0f || (width == 0.0f && rect.width > 0.0f) ||
        (height == 0.0f && rect.height > 0.0f)) {
        return std::nullopt;
    }
    return Rect{left, top, width, height};
}

bool contains(const Rect& outer, const Rect& inner) {
    return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() &&
           inner.bottom() <= outer.bottom();
}

// The side of `rect` that a step in this direction enters it by.
Rect entryEdge(const Rect& rect, Direction direction) {
    switch (direction) {
    case Direction::Up:
        return {rect.x, rect.bottom(), rect.width, 0.0f};
    case Direction::Down:
        return {rect.x, rect.y, rect.width, 0.0f};
    case Direction::Left:
        return {rect.right(), rect.y, 0.0f, rect.height};
    case Direction::Right:
        break;
    }
    return {rect.x, rect.y, 0.0f, rect.height};
}

// The innermost box the element is in.
LayoutBox* boxAround(const Element& element) {
    if (LayoutBox* box = element.layoutBox()) {
        return box->parent();
    }
    for (const Element* parent = element.parentElement(); parent; parent = parent->parentElement()) {
        if (LayoutBox* box = parent->layoutBox()) {
            return box;
        }
    }
    return nullptr;
}

bool scrolls(const LayoutBox& box) {
    return !box.isAnonymous() && (box.scrollsHorizontally() || box.scrollsVertically());
}

Rect paddingInView(const LayoutBox& box) {
    const SkRect mapped = paint::mapRect(boxToView(box), paint::toSkRect(box.paddingBox()));
    return {mapped.x(), mapped.y(), mapped.width(), mapped.height()};
}

// What the boxes from `box` up to `until` leave of a rectangle of the view.
std::optional<Rect> clipBy(std::optional<Rect> rect, const LayoutBox* box, const LayoutBox* until) {
    for (; rect && box && box != until; box = box->parent()) {
        const css::ComputedStyle* style = box->style();
        if (!box->isAnonymous() && style && style->clipsOverflow()) {
            rect = clip(*rect, paddingInView(*box));
        }
    }
    return rect;
}

// Whether nothing under `box` shows anywhere in `rect`. Only for the plain case, a
// backdrop or a panel; "no" where that takes more than a look.
bool coversAll(const LayoutBox& box, const Rect& rect) {
    const css::ComputedStyle* style = box.style();
    if (box.isAnonymous() || !style || style->hasBorderRadius() || !style->clipPath.empty()) {
        return false;
    }
    const SkMatrix matrix = boxToView(box);
    const SkRect mapped = paint::mapRect(matrix, paint::toSkRect(box.borderBox()));
    const std::optional<Rect> seen =
        matrix.rectStaysRect()
            ? clipBy(Rect{mapped.x(), mapped.y(), mapped.width(), mapped.height()}, box.parent(), nullptr)
            : std::nullopt;
    return seen && contains(*seen, rect);
}

class Finder {
public:
    Finder(layout::LayoutEngine& layout, const std::vector<Element*>& candidates, Direction direction)
        : root_(*layout.root()), view_{0.0f, 0.0f, layout.viewportWidth(), layout.viewportHeight()},
          candidates_(candidates), direction_(direction) {}

    NavigationStep fromElement(Element& focused);
    NavigationStep fromNowhere(const std::optional<Rect>& lost);
    bool isInSight(const Element& element) const {
        const std::optional<Rect> shown = shownPart(element);
        return shown && isReachable(element, *shown);
    }

private:
    // One container, or the view itself for null.
    std::optional<NavigationStep> searchIn(LayoutBox* container, const Rect& origin, const Element* skip);
    std::optional<NavigationStep> scroll(LayoutBox& container) const;

    std::optional<Rect> shownPart(const Element& element) const {
        const std::optional<Rect> rect = clipBy(boundingClientRect(element), boxAround(element), nullptr);
        return rect ? clip(*rect, view_) : std::nullopt;
    }
    std::optional<Rect> shownPart(const LayoutBox* container) const {
        const std::optional<Rect> rect =
            container ? clipBy(paddingInView(*container), container->parent(), nullptr) : view_;
        return rect ? clip(*rect, view_) : std::nullopt;
    }
    // Whether the pointer would reach the element somewhere in `shown`.
    bool isReachable(const Element& element, const Rect& shown) const;
    bool isReachableOnceScrolled(Element& element) const;

    LayoutBox& root_;
    Rect view_;
    const std::vector<Element*>& candidates_;
    Direction direction_;
};

bool Finder::isReachable(const Element& element, const Rect& shown) const {
    static constexpr float kShares[] = {0.5f, 0.1f, 0.9f}; // the centre first, which mostly settles it
    for (const float down : kShares) {
        for (const float across : kShares) {
            const HitResult result = hitTest(root_, shown.x + shown.width * across, shown.y + shown.height * down);
            Element* hit = result.element;
            if (hit && element.contains(*hit)) {
                return true;
            }
            // A checkbox that the page draws itself lies under its label, or has no size.
            for (Element* label = hit; label; label = label->parentElement()) {
                if (label->knownTag() == html::HtmlTag::Label && dom::labelledControl(*label) == &element) {
                    return true;
                }
            }
            // What the element is in lies behind it: the point was between two lines of a link.
            if (shown.isEmpty() || (hit && !hit->contains(element) && coversAll(*result.box, shown))) {
                return false;
            }
        }
    }
    return false;
}

bool Finder::isReachableOnceScrolled(Element& element) const {
    struct Offset {
        LayoutBox* box;
        float left;
        float top;
    };
    std::vector<Offset> offsets;
    for (LayoutBox* box = boxAround(element); box; box = box->parent()) {
        if (scrolls(*box)) {
            offsets.push_back({box, box->scrollLeft(), box->scrollTop()});
        }
    }
    scrollIntoView(element, ScrollAlignment::Nearest, ScrollAlignment::Nearest);
    const std::optional<Rect> shown = shownPart(element);
    const bool reachable = shown && isReachable(element, *shown);
    for (const Offset& offset : offsets) {
        offset.box->setScroll(offset.left, offset.top);
    }
    return reachable;
}

std::optional<NavigationStep> Finder::scroll(LayoutBox& container) const {
    const Rect extent = container.paddingBox();
    float left = container.scrollLeft();
    float top = container.scrollTop();
    switch (direction_) {
    case Direction::Up:
        top -= extent.height * kScrollShare;
        break;
    case Direction::Down:
        top += extent.height * kScrollShare;
        break;
    case Direction::Left:
        left -= extent.width * kScrollShare;
        break;
    case Direction::Right:
        left += extent.width * kScrollShare;
        break;
    }
    left = std::clamp(left, 0.0f, container.maxScrollLeft());
    top = std::clamp(top, 0.0f, container.maxScrollTop());
    const bool moves = isVertical(direction_) ? container.scrollsVertically() && top != container.scrollTop()
                                              : container.scrollsHorizontally() && left != container.scrollLeft();
    if (!moves) {
        return std::nullopt;
    }
    return NavigationStep{nullptr, &container.owner(), left, top};
}

std::optional<NavigationStep> Finder::searchIn(LayoutBox* container, const Rect& origin, const Element* skip) {
    const std::optional<Rect> seen = shownPart(container);
    if (!seen) {
        return std::nullopt;
    }
    struct Found {
        Element* element;
        Rect rect;
        float distance;
    };
    std::vector<Found> found;
    const Oriented from = orient(origin, direction_);
    for (Element* element : candidates_) {
        const LayoutBox* around = boxAround(*element);
        const LayoutBox* outer = around;
        while (outer && outer != container) {
            outer = outer->parent();
        }
        if (element == skip || outer != container) {
            continue;
        }
        const std::optional<Rect> rect = clipBy(boundingClientRect(*element), around, container);
        const Oriented to = rect ? orient(*rect, direction_) : Oriented{};
        if (rect && liesAhead(from, to)) {
            found.push_back({element, *rect, distance(from, to, direction_)});
        }
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const Found& a, const Found& b) { return a.distance < b.distance; });

    const Span shown = orient(*seen, direction_).along;
    for (const Found& candidate : found) {
        const std::optional<Rect> visible = clip(candidate.rect, *seen);
        if (visible && isReachable(*candidate.element, *visible)) {
            return NavigationStep{candidate.element};
        }
        const bool near = orient(candidate.rect, direction_).along.begin < shown.end + shown.size() * kScrollShare;
        if (container && near && !contains(*seen, candidate.rect) &&
            isReachableOnceScrolled(*candidate.element)) {
            return NavigationStep{candidate.element};
        }
    }
    return container ? scroll(*container) : std::nullopt;
}

NavigationStep Finder::fromElement(Element& focused) {
    const std::optional<Rect> shown = shownPart(focused);
    if (shown && !isReachable(focused, *shown)) {
        return fromNowhere(std::nullopt); // a window has opened over it
    }
    // What is inside of the element comes first: the text of a panel that scrolls, the
    // buttons on a card.
    if (LayoutBox* own = focused.layoutBox()) {
        if (const std::optional<Rect> inside = shownPart(own)) {
            if (const auto step = searchIn(own, entryEdge(*inside, direction_), &focused)) {
                return *step;
            }
        }
    }
    // Scrolled out of sight, it is no place to start from: the step begins at the edge
    // of what is seen, and may lead back to the element.
    const Element* skip = shown ? &focused : nullptr;
    std::optional<Rect> origin = shown;
    for (LayoutBox* box = boxAround(focused); box; box = box->parent()) {
        const std::optional<Rect> seen = scrolls(*box) ? shownPart(box) : std::nullopt;
        if (!seen) {
            continue;
        }
        if (const auto step = searchIn(box, origin.value_or(entryEdge(*seen, direction_)), skip)) {
            return *step;
        }
        if (!origin) {
            origin = seen;
        }
    }
    return searchIn(nullptr, origin.value_or(entryEdge(view_, direction_)), skip).value_or(NavigationStep{});
}

NavigationStep Finder::fromNowhere(const std::optional<Rect>& lost) {
    if (lost) {
        if (const auto step = searchIn(nullptr, *lost, nullptr)) {
            return *step;
        }
    }
    for (Element* element : candidates_) {
        if (isInSight(*element)) {
            return NavigationStep{element};
        }
    }
    // Nothing to focus: a page of text in the middle of the view can still be read.
    const Element* middle = hitTest(root_, view_.width * 0.5f, view_.height * 0.5f).element;
    for (LayoutBox* box = middle ? (middle->layoutBox() ? middle->layoutBox() : boxAround(*middle)) : nullptr; box;
         box = box->parent()) {
        if (const auto step = scrolls(*box) ? scroll(*box) : std::nullopt) {
            return *step;
        }
    }
    return {};
}

} // namespace

const char* directionName(Direction direction) { return kNames[static_cast<size_t>(direction)]; }

std::optional<Direction> directionNamed(std::string_view name) {
    const auto found = std::find(std::begin(kNames), std::end(kNames), name);
    return found == std::end(kNames) ? std::nullopt
                                     : std::optional(static_cast<Direction>(found - std::begin(kNames)));
}

NavigationStep findNavigationStep(layout::LayoutEngine& layout, const std::vector<Element*>& candidates,
                                  const NavigationStart& start, Direction direction) {
    if (!layout.root()) {
        return {};
    }
    Finder finder(layout, candidates, direction);
    if (!start.focused && std::find(candidates.begin(), candidates.end(), start.left) != candidates.end() &&
        finder.isInSight(*start.left)) {
        return NavigationStep{start.left};
    }
    return start.focused ? finder.fromElement(*start.focused) : finder.fromNowhere(start.lost);
}

} // namespace xgu::input
