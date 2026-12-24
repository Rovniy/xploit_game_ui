#include "css/ComputedStyle.h"

#include "css/PropertyTable.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace xgu::css {
namespace {

constexpr float kDegreesToRadians = 3.14159265358979323846f / 180.0f;

Transform toMatrix(const TransformOperation& operation) {
    Transform result;
    result.identity = false;
    switch (operation.kind) {
    case TransformKind::Translate:
        result.e = operation.x;
        result.f = operation.y;
        result.ew = operation.xPercent;
        result.fh = operation.yPercent;
        break;
    case TransformKind::Scale:
        result.a = operation.x;
        result.d = operation.y;
        break;
    case TransformKind::Rotate: {
        const float radians = operation.x * kDegreesToRadians;
        result.a = std::cos(radians);
        result.b = std::sin(radians);
        result.c = -result.b;
        result.d = result.a;
        break;
    }
    case TransformKind::Skew:
        result.c = std::tan(operation.x * kDegreesToRadians);
        result.b = std::tan(operation.y * kDegreesToRadians);
        break;
    case TransformKind::Matrix:
        result = operation.matrix;
        break;
    }
    return result;
}

} // namespace

std::vector<float> Gradient::positions(float length) const {
    std::vector<float> result(stops.size());
    const size_t last = stops.size() - 1;
    float furthest = -std::numeric_limits<float>::infinity();
    size_t placed = 0; // the last stop that has its place
    for (size_t i = 0; i <= last; ++i) {
        const Length& position = stops[i].position;
        if (position.isAuto() && i != 0 && i != last) {
            continue;
        }
        float share = i == 0 ? 0.0f : 1.0f;
        if (!position.isAuto()) {
            const float px = position.isMixed() ? position.offset : position.isPercent() ? 0.0f : position.value;
            share = (position.isRelative() ? position.value / 100.0f : 0.0f) + (length > 0.0f ? px / length : 0.0f);
        }
        furthest = std::max(furthest, share);
        result[i] = furthest;
        // Those in between are spread evenly.
        for (size_t j = placed + 1; j < i; ++j) {
            result[j] = result[placed] + (furthest - result[placed]) * static_cast<float>(j - placed) /
                                             static_cast<float>(i - placed);
        }
        placed = i;
    }
    return result;
}

Transform composeTransform(const std::vector<TransformOperation>& operations) {
    Transform result;
    for (const TransformOperation& operation : operations) {
        result.multiply(toMatrix(operation));
    }
    return result;
}

const std::string* CustomProperties::find(const Atom& name) const {
    for (const CustomProperties* level = this; level; level = level->parent.get()) {
        for (const CustomProperty& property : level->own) {
            if (property.name == name) {
                return property.valid ? &property.value : nullptr;
            }
        }
    }
    return nullptr;
}

bool CustomProperties::equal(const CustomProperties* a, const CustomProperties* b) {
    while (a != b) {
        if (!a || !b || !(a->own == b->own)) {
            return false;
        }
        a = a->parent.get();
        b = b->parent.get();
    }
    return true;
}

void Transform::multiply(const Transform& other) {
    if (other.identity) {
        return;
    }
    if (identity) {
        *this = other;
        return;
    }
    const float na = a * other.a + c * other.b;
    const float nb = b * other.a + d * other.b;
    const float nc = a * other.c + c * other.d;
    const float nd = b * other.c + d * other.d;
    const float ne = a * other.e + c * other.f + e;
    const float nf = b * other.e + d * other.f + f;
    const float nextEw = a * other.ew + c * other.fw + ew;
    const float nextEh = a * other.eh + c * other.fh + eh;
    const float nextFw = b * other.ew + d * other.fw + fw;
    const float nextFh = b * other.eh + d * other.fh + fh;
    a = na;
    b = nb;
    c = nc;
    d = nd;
    e = ne;
    f = nf;
    ew = nextEw;
    eh = nextEh;
    fw = nextFw;
    fh = nextFh;
    identity = false;
}

bool ComputedStyle::hasVisibleBorder() const {
    for (int i = 0; i < 4; ++i) {
        if (borderWidth[static_cast<size_t>(i)] > 0.0f &&
            borderStyle[static_cast<size_t>(i)] != BorderStyle::None &&
            borderStyle[static_cast<size_t>(i)] != BorderStyle::Hidden &&
            !borderColor[static_cast<size_t>(i)].isTransparent()) {
            return true;
        }
    }
    return false;
}

bool ComputedStyle::hasBorderRadius() const {
    for (const Length& radius : borderRadius) {
        if (!radius.isZero()) {
            return true;
        }
    }
    return false;
}

void ComputedStyle::inheritFrom(const ComputedStyle& parent) {
    copyInherited(parent, *this);
    customProperties = parent.customProperties;
}

const ComputedStyle& ComputedStyle::initial() {
    static const ComputedStyle* style = [] {
        auto* result = new ComputedStyle();
        result->fontFamily = {"Segoe UI", "Arial", "sans-serif"};
        return result;
    }();
    return *style;
}

ComputedStyle::Diff ComputedStyle::diff(const ComputedStyle& before, const ComputedStyle& after) {
    // What each property says for itself, and then what depends on two of them.
    unsigned changes = changesBetween(before, after);

    const auto outOfFlow = [](const ComputedStyle& style) {
        return style.position == PositionType::Absolute || style.position == PositionType::Fixed;
    };
    if (outOfFlow(before) != outOfFlow(after) || before.wouldBeInline != after.wouldBeInline ||
        (before.position == PositionType::Fixed) != (after.position == PositionType::Fixed)) {
        changes |= kBoxes;
    }
    // The letters take their colour when they are painted, so another one is no text
    // change. The paragraph does carry the colours of its lines and of its shadows,
    // some of which are that of the text.
    if (after.textDecorationLine != kDecorationNone && before.textDecorationColor != after.textDecorationColor) {
        changes |= kText;
    }
    if (before.color != after.color &&
        std::any_of(after.textShadow.begin(), after.textShadow.end(),
                    [](const TextShadow& shadow) { return shadow.currentColor; })) {
        changes |= kText;
    }
    if (after.clipsOverflow() && before.borderRadius != after.borderRadius) {
        changes |= kPaintSubtree; // the corners clip the content
    }
    if (!CustomProperties::equal(before.customProperties.get(), after.customProperties.get())) {
        changes |= kInherited;
    }

    Diff result;
    result.boxes = (changes & kBoxes) != 0;
    result.boxesInText = before.leavesItsText() != after.leavesItsText();
    result.layout = (changes & (kBoxes | kLayout)) != 0;
    result.text = (changes & kText) != 0;
    result.paint = (changes & (kBoxes | kLayout | kText | kPaint)) != 0;
    result.paintSubtree = (changes & kPaintSubtree) != 0;
    result.inheritedChanged = (changes & kInherited) != 0;
    return result;
}

} // namespace xgu::css
