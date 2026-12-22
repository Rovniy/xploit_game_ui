#include "css/ComputedStyle.h"

#include <algorithm>
#include <cmath>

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
    color = parent.color;
    fontFamily = parent.fontFamily;
    fontSize = parent.fontSize;
    fontWeight = parent.fontWeight;
    fontStyle = parent.fontStyle;
    lineHeight = parent.lineHeight;
    lineHeightFactor = parent.lineHeightFactor;
    letterSpacing = parent.letterSpacing;
    textAlign = parent.textAlign;
    textShadow = parent.textShadow;
    textTransform = parent.textTransform;
    whiteSpace = parent.whiteSpace;
    visibility = parent.visibility;
    pointerEvents = parent.pointerEvents;
    cursor = parent.cursor;
    scrollbarColorAuto = parent.scrollbarColorAuto;
    scrollbarThumbColor = parent.scrollbarThumbColor;
    scrollbarTrackColor = parent.scrollbarTrackColor;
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
    Diff result;
    const auto outOfFlow = [](const ComputedStyle& style) {
        return style.position == PositionType::Absolute || style.position == PositionType::Fixed;
    };

    result.boxes = before.display != after.display || outOfFlow(before) != outOfFlow(after) ||
                   (before.position == PositionType::Fixed) != (after.position == PositionType::Fixed);

    const bool boxModelChanged =
        result.boxes || before.position != after.position || before.inset != after.inset ||
        before.width != after.width || before.height != after.height || before.minWidth != after.minWidth ||
        before.minHeight != after.minHeight || before.maxWidth != after.maxWidth ||
        before.maxHeight != after.maxHeight || before.margin != after.margin || before.padding != after.padding ||
        before.borderWidth != after.borderWidth || before.boxSizing != after.boxSizing ||
        before.overflowX != after.overflowX || before.overflowY != after.overflowY ||
        before.flexDirection != after.flexDirection || before.flexWrap != after.flexWrap ||
        before.justifyContent != after.justifyContent || before.alignItems != after.alignItems ||
        before.alignSelf != after.alignSelf || before.alignContent != after.alignContent ||
        before.flexGrow != after.flexGrow || before.flexShrink != after.flexShrink ||
        before.flexBasis != after.flexBasis || before.rowGap != after.rowGap ||
        before.columnGap != after.columnGap || before.aspectRatio != after.aspectRatio ||
        before.verticalAlign != after.verticalAlign || before.justifyItems != after.justifyItems ||
        before.justifySelf != after.justifySelf || !sameValue(before.grid, after.grid) ||
        !sameValue(before.gridPlacement, after.gridPlacement);

    const bool textMetricsChanged =
        before.fontSize != after.fontSize || before.fontWeight != after.fontWeight ||
        before.fontStyle != after.fontStyle || before.fontFamily != after.fontFamily ||
        before.lineHeight != after.lineHeight || before.letterSpacing != after.letterSpacing ||
        before.textAlign != after.textAlign || before.textTransform != after.textTransform ||
        before.whiteSpace != after.whiteSpace || before.textOverflow != after.textOverflow;

    result.layout = boxModelChanged || textMetricsChanged;

    // The letters take their colour when they are painted, so another one is no text
    // change. The paragraph does carry the colours of its lines and of its shadows,
    // some of which are that of the text.
    const bool colorChanged = before.color != after.color;
    const bool shadowColorChanged =
        colorChanged && std::any_of(after.textShadow.begin(), after.textShadow.end(),
                                    [](const TextShadow& shadow) { return shadow.currentColor; });
    result.text = textMetricsChanged || before.textDecorationLine != after.textDecorationLine ||
                  (after.textDecorationLine != kDecorationNone &&
                   before.textDecorationColor != after.textDecorationColor) ||
                  before.textShadow != after.textShadow || shadowColorChanged;

    result.paint = result.layout || result.text || colorChanged || before.backgroundColor != after.backgroundColor ||
                   !(before.background == after.background) || before.lowerBackgrounds != after.lowerBackgrounds ||
                   before.boxShadow != after.boxShadow || before.visibility != after.visibility ||
                   before.outlineWidth != after.outlineWidth || before.outlineStyle != after.outlineStyle ||
                   before.outlineColor != after.outlineColor || before.outlineOffset != after.outlineOffset ||
                   before.scrollbarWidth != after.scrollbarWidth ||
                   before.scrollbarColorAuto != after.scrollbarColorAuto ||
                   before.scrollbarThumbColor != after.scrollbarThumbColor ||
                   before.scrollbarTrackColor != after.scrollbarTrackColor ||
                   before.borderColor != after.borderColor || before.borderStyle != after.borderStyle ||
                   before.borderRadius != after.borderRadius || before.objectFit != after.objectFit;

    result.paintSubtree = before.opacity != after.opacity || !(before.transform == after.transform) ||
                          before.transformOrigin != after.transformOrigin || before.zIndex != after.zIndex ||
                          before.zIndexAuto != after.zIndexAuto || before.position != after.position ||
                          before.overflowX != after.overflowX || before.overflowY != after.overflowY ||
                          before.filter != after.filter || before.backdropFilter != after.backdropFilter ||
                          !(before.mask == after.mask) || !(before.clipPath == after.clipPath) ||
                          (after.clipsOverflow() && before.borderRadius != after.borderRadius);

    result.inheritedChanged =
        before.color != after.color || before.fontFamily != after.fontFamily || before.fontSize != after.fontSize ||
        before.fontWeight != after.fontWeight || before.fontStyle != after.fontStyle ||
        before.lineHeight != after.lineHeight || before.lineHeightFactor != after.lineHeightFactor ||
        before.letterSpacing != after.letterSpacing ||
        before.textAlign != after.textAlign || before.textTransform != after.textTransform ||
        before.textShadow != after.textShadow || before.whiteSpace != after.whiteSpace ||
        before.visibility != after.visibility || before.pointerEvents != after.pointerEvents ||
        before.cursor != after.cursor || before.scrollbarColorAuto != after.scrollbarColorAuto ||
        before.scrollbarThumbColor != after.scrollbarThumbColor ||
        before.scrollbarTrackColor != after.scrollbarTrackColor ||
        !CustomProperties::equal(before.customProperties.get(), after.customProperties.get());

    return result;
}

} // namespace xgu::css
