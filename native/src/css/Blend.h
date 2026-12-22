#pragma once

#include "css/ComputedStyle.h"

#include <vector>

namespace xgu::css {

// What lies between two values of a style, `t` of the way from `a` to `b`: what a
// transition or an animation shows. A curve may overshoot, so `t` is not always
// between 0 and 1.

using TransformList = std::vector<TransformOperation>;
using FilterList = std::vector<FilterOperation>;

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
Color blendColor(const Color& a, const Color& b, float t);
Length blendLength(const Length& a, const Length& b, float t);
TransformList blendTransform(const TransformList& a, const TransformList& b, float t);
FilterList blendFilter(const FilterList& a, const FilterList& b, float t);
ClipPath blendClipPath(const ClipPath& a, const ClipPath& b, float t);

} // namespace xgu::css
