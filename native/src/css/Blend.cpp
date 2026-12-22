#include "css/Blend.h"

#include <algorithm>
#include <cmath>

namespace xgu::css {
namespace {

uint8_t toChannel(float value) { return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 255.0f))); }

Transform blendMatrix(const Transform& a, const Transform& b, float t) {
    Transform result;
    result.a = lerp(a.a, b.a, t);
    result.b = lerp(a.b, b.b, t);
    result.c = lerp(a.c, b.c, t);
    result.d = lerp(a.d, b.d, t);
    result.e = lerp(a.e, b.e, t);
    result.f = lerp(a.f, b.f, t);
    result.ew = lerp(a.ew, b.ew, t);
    result.eh = lerp(a.eh, b.eh, t);
    result.fw = lerp(a.fw, b.fw, t);
    result.fh = lerp(a.fh, b.fh, t);
    result.identity = a.identity && b.identity;
    return result;
}

// The same functions with no effect: what `none` stands for in a blend.
TransformList neutral(TransformList operations) {
    for (TransformOperation& operation : operations) {
        const float value = operation.kind == TransformKind::Scale ? 1.0f : 0.0f;
        operation = TransformOperation{operation.kind, value, value, 0.0f, 0.0f, Transform{}};
    }
    return operations;
}

// The function that changes nothing, for the list that is shorter.
FilterOperation neutral(FilterKind kind) {
    FilterOperation operation;
    operation.kind = kind;
    const bool one = kind == FilterKind::Brightness || kind == FilterKind::Contrast || kind == FilterKind::Opacity ||
                     kind == FilterKind::Saturate;
    operation.amount = one ? 1.0f : 0.0f;
    return operation;
}

} // namespace

// A colour counts by how much of it there is. Otherwise "transparent", which is
// black with an alpha of zero, would darken whatever fades into it.
Color blendColor(const Color& a, const Color& b, float t) {
    const float alpha = lerp(a.a, b.a, t);
    if (alpha <= 0.0f) {
        return Color::rgba(0, 0, 0, 0);
    }
    const auto channel = [&](uint8_t from, uint8_t to) {
        return toChannel(lerp(static_cast<float>(from) * a.a, static_cast<float>(to) * b.a, t) / alpha);
    };
    return Color::rgba(channel(a.r, b.r), channel(a.g, b.g), channel(a.b, b.b), toChannel(alpha));
}

// Two lengths only blend when they are in the same unit, or when one of them is
// zero, which is the same in every unit; otherwise the value switches at the
// halfway point, which is what a browser does for non-interpolable pairs.
Length blendLength(const Length& a, const Length& b, float t) {
    if (a.unit == b.unit && !a.isAuto()) {
        return Length{lerp(a.value, b.value, t), a.unit, lerp(a.offset, b.offset, t)};
    }
    const auto isLength = [](const Length& length) { return !length.isAuto() && !length.isNone(); };
    if (isLength(a) && isLength(b) && !a.isMixed() && !b.isMixed() && (a.value == 0.0f || b.value == 0.0f)) {
        return Length{lerp(a.value, b.value, t), a.value == 0.0f ? b.unit : a.unit};
    }
    // px and per cent meet halfway as calc(), as in a browser: 50% to 20px goes
    // through calc(25% + 10px).
    const auto isLinear = [](const Length& length) {
        return length.unit == LengthUnit::Px || length.isPercent() || length.isMixed();
    };
    if (isLinear(a) && isLinear(b)) {
        const auto percentOf = [](const Length& length) { return length.isRelative() ? length.value : 0.0f; };
        const auto pxOf = [](const Length& length) { return length.isMixed() ? length.offset : length.isPercent() ? 0.0f : length.value; };
        return Length::mixed(lerp(percentOf(a), percentOf(b), t), lerp(pxOf(a), pxOf(b), t));
    }
    return t < 0.5f ? a : b;
}

TransformList blendTransform(const TransformList& a, const TransformList& b, float t) {
    if (a == b || t == 0.0f) {
        return a;
    }
    if (t == 1.0f) {
        return b;
    }
    if (a.empty()) {
        return blendTransform(neutral(b), b, t);
    }
    if (b.empty()) {
        return blendTransform(a, neutral(a), t);
    }
    const bool sameFunctions =
        std::equal(a.begin(), a.end(), b.begin(), b.end(),
                   [](const TransformOperation& x, const TransformOperation& y) { return x.kind == y.kind; });
    if (!sameFunctions) {
        // Entry by entry. Not the decomposition CSS asks for, which only shows
        // when the two lists also rotate by different angles.
        TransformOperation matrix;
        matrix.kind = TransformKind::Matrix;
        matrix.matrix = blendMatrix(composeTransform(a), composeTransform(b), t);
        return {matrix};
    }
    TransformList result(a.size());
    for (size_t i = 0; i < a.size(); ++i) {
        result[i].kind = a[i].kind;
        result[i].x = lerp(a[i].x, b[i].x, t);
        result[i].y = lerp(a[i].y, b[i].y, t);
        result[i].xPercent = lerp(a[i].xPercent, b[i].xPercent, t);
        result[i].yPercent = lerp(a[i].yPercent, b[i].yPercent, t);
        result[i].matrix = blendMatrix(a[i].matrix, b[i].matrix, t);
    }
    return result;
}

FilterList blendFilter(const FilterList& a, const FilterList& b, float t) {
    if (a == b || t == 0.0f) {
        return a;
    }
    if (t == 1.0f) {
        return b;
    }
    const size_t common = std::min(a.size(), b.size());
    for (size_t i = 0; i < common; ++i) {
        if (a[i].kind != b[i].kind) {
            return t < 0.5f ? a : b;
        }
    }
    FilterList result;
    for (size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
        const FilterOperation from = i < a.size() ? a[i] : neutral(b[i].kind);
        const FilterOperation to = i < b.size() ? b[i] : neutral(a[i].kind);
        FilterOperation operation;
        operation.kind = from.kind;
        operation.amount = lerp(from.amount, to.amount, t);
        if (operation.kind != FilterKind::HueRotate) {
            operation.amount = std::max(0.0f, operation.amount); // a curve may overshoot
        }
        operation.offsetX = lerp(from.offsetX, to.offsetX, t);
        operation.offsetY = lerp(from.offsetY, to.offsetY, t);
        operation.color = blendColor(from.color, to.color, t);
        result.push_back(operation);
    }
    return result;
}

ClipPath blendClipPath(const ClipPath& a, const ClipPath& b, float t) {
    if (a == b || t == 0.0f) {
        return a;
    }
    if (t == 1.0f) {
        return b;
    }
    if (a.shape != b.shape || a.evenOdd != b.evenOdd || a.lengths.size() != b.lengths.size()) {
        return t < 0.5f ? a : b;
    }
    ClipPath result = a;
    for (size_t i = 0; i < a.lengths.size(); ++i) {
        result.lengths[i] = blendLength(a.lengths[i], b.lengths[i], t);
    }
    return result;
}

} // namespace xgu::css
