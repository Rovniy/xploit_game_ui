#include "text/ShapedTexts.h"

#include "text/FontManager.h"

#include <include/core/SkFont.h>
#include <include/core/SkFontMetrics.h>
#include <include/core/SkFontStyle.h>
#include <include/core/SkTypeface.h>
#include <modules/skparagraph/include/FontCollection.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <utility>

namespace xgu::text {
namespace {

using namespace skia::textlayout;

SkColor toSkColor(const css::Color& color) { return static_cast<SkColor>(color.toArgb()); }

void mix(size_t& hash, size_t value) { hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2); }

size_t hashOf(const css::StyleValues& style) {
    size_t hash = std::hash<float>()(style.fontSize);
    mix(hash, static_cast<size_t>(style.fontWeight));
    mix(hash, std::hash<float>()(style.letterSpacing));
    mix(hash, std::hash<float>()(style.lineHeight));
    for (const std::string& family : style.fontFamily) {
        mix(hash, std::hash<std::string>()(family));
    }
    return hash;
}

size_t hashOf(std::string_view text, const TextSetting& setting) {
    size_t hash = std::hash<std::string_view>()(text);
    mix(hash, std::hash<const void*>()(setting.base.get()));
    for (const TextSetting::Run& run : setting.runs) {
        mix(hash, run.length);
        mix(hash, std::hash<const void*>()(run.style.get()));
    }
    return hash;
}

} // namespace

FontBox measureFont(const SkFont& font, float pixelRatio) {
    SkFont deviceFont = font;
    deviceFont.setSize(font.getSize() * pixelRatio);
    SkFontMetrics metrics;
    deviceFont.getMetrics(&metrics);
    FontBox box;
    box.ascent = std::round(-metrics.fAscent) / pixelRatio;
    box.descent = std::round(metrics.fDescent) / pixelRatio;
    box.lineGap = std::round(std::max(0.0f, metrics.fLeading)) / pixelRatio;
    box.xHeight = metrics.fXHeight / pixelRatio;
    box.face = font.getTypeface() ? font.getTypeface()->uniqueID() : 0;
    return box;
}

void Extent::unite(const Extent& other) {
    above = std::max(above, other.above);
    below = std::max(below, other.below);
}

ShapingStyle::ShapingStyle(const css::StyleValues& style)
    : families(style.fontFamily),
      fontSize(style.fontSize),
      fontWeight(style.fontWeight),
      fontStyle(style.fontStyle),
      letterSpacing(style.letterSpacing),
      lineHeight(style.lineHeight),
      decorationLine(style.textDecorationLine),
      decorationColor(style.textDecorationColor),
      shadows(style.textShadow) {
    std::vector<SkString> names;
    for (const std::string& family : families) {
        names.emplace_back(family.c_str());
    }
    if (names.empty()) {
        names.emplace_back(FontManager::instance().defaultFamily().c_str());
    }
    skia.setFontFamilies(std::move(names));
    skia.setFontSize(fontSize);
    skia.setFontStyle(SkFontStyle(fontWeight, SkFontStyle::kNormal_Width,
                                  fontStyle == css::FontStyle::Normal ? SkFontStyle::kUpright_Slant
                                                                      : SkFontStyle::kItalic_Slant));
    skia.setLetterSpacing(letterSpacing);
    if (decorationLine != css::kDecorationNone) {
        int decoration = TextDecoration::kNoDecoration;
        if (decorationLine & css::kDecorationUnderline) decoration |= TextDecoration::kUnderline;
        if (decorationLine & css::kDecorationOverline) decoration |= TextDecoration::kOverline;
        if (decorationLine & css::kDecorationLineThrough) decoration |= TextDecoration::kLineThrough;
        skia.setDecoration(static_cast<TextDecoration>(decoration));
        skia.setDecorationColor(toSkColor(decorationColor));
    }
    for (css::TextShadow& shadow : shadows) {
        shadow.color = shadow.resolvedColor(style.color);
        shadow.currentColor = false;
    }
    // skparagraph paints the shadows in the order they were added, each on top of
    // the one before; CSS puts the first one on top, so they go in reversed.
    for (auto shadow = shadows.rbegin(); shadow != shadows.rend(); ++shadow) {
        if (shadow->color.isTransparent()) {
            continue;
        }
        // CSS blur radius is roughly two standard deviations, as for box-shadow.
        skia.addShadow(TextShadow(toSkColor(shadow->color), SkPoint::Make(shadow->offsetX, shadow->offsetY),
                                  shadow->blur / 2.0f));
    }
}

bool ShapingStyle::matches(const css::StyleValues& style) const {
    return fontSize == style.fontSize && fontWeight == style.fontWeight && fontStyle == style.fontStyle &&
           letterSpacing == style.letterSpacing && lineHeight == style.lineHeight &&
           decorationLine == style.textDecorationLine &&
           (decorationLine == css::kDecorationNone || decorationColor == style.textDecorationColor) &&
           families == style.fontFamily &&
           std::equal(shadows.begin(), shadows.end(), style.textShadow.begin(), style.textShadow.end(),
                      [&style](const css::TextShadow& own, const css::TextShadow& other) {
                          return own.offsetX == other.offsetX && own.offsetY == other.offsetY &&
                                 own.blur == other.blur && own.color == other.resolvedColor(style.color);
                      });
}

RefPtr<const ShapingStyle> ShapedTexts::styleFor(const css::StyleValues& style) {
    checkFonts();
    const size_t hash = hashOf(style);
    const auto [begin, end] = styles_.equal_range(hash);
    for (auto known = begin; known != end; ++known) {
        if (known->second->matches(style)) {
            return known->second;
        }
    }
    RefPtr<ShapingStyle> made = makeRef<ShapingStyle>(style);
    const std::vector<sk_sp<SkTypeface>> faces =
        fonts_.fontCollection()->findTypefaces(made->skia.getFontFamilies(), made->skia.getFontStyle());
    made->font = measureFont(SkFont(faces.empty() ? nullptr : faces.front(), made->fontSize), pixelRatio_);
    styles_.emplace(hash, made);
    return made;
}

// Another font may stand for the same family now, one of the document or one of the
// process. What is shown keeps what it has until it is shaped again.
void ShapedTexts::checkFonts() {
    const uint32_t generation = fonts_.generation();
    if (generation != fontGeneration_) {
        fontGeneration_ = generation;
        dropDownTo(0, 0);
        styles_.clear();
    }
}

void ShapedTexts::park(std::string text, TextSetting setting, ShapedText shaped) {
    if (text.size() > kKeptBytes || shaped.fontGeneration != fonts_.generation()) {
        return;
    }
    checkFonts();
    bytes_ += text.size();
    const size_t hash = hashOf(text, setting);
    parked_.push_front(Parked{hash, std::move(text), std::move(setting), std::move(shaped)});
    byHash_.emplace(hash, parked_.begin());
    dropDownTo(kMostTexts, kMostBytes);
}

ShapedText ShapedTexts::take(std::string_view text, const TextSetting& setting) {
    checkFonts();
    const size_t hash = hashOf(text, setting);
    // Not equal_range(), which walks past all of them: a list has some texts hundreds of times.
    for (auto known = byHash_.find(hash); known != byHash_.end() && known->first == hash; ++known) {
        const Place place = known->second;
        if (place->text == text && place->setting == setting) {
            ShapedText shaped = std::move(place->shaped);
            bytes_ -= place->text.size();
            byHash_.erase(known);
            parked_.erase(place);
            return shaped;
        }
    }
    ShapedText unknown;
    size_t& missed = missedLately_[hash % missedLately_.size()];
    unknown.common = missed == hash;
    missed = hash;
    return unknown;
}

void ShapedTexts::drop(Place place) {
    auto known = byHash_.find(place->hash);
    while (known->second != place) {
        ++known;
    }
    byHash_.erase(known);
    bytes_ -= place->text.size();
    parked_.erase(place);
}

void ShapedTexts::dropDownTo(size_t texts, size_t bytes) {
    while (!parked_.empty() && (parked_.size() > texts || bytes_ > bytes)) {
        drop(std::prev(parked_.end()));
    }
}

void ShapedTexts::trim() {
    dropDownTo(kKeptTexts, kKeptBytes);
    // An animated font size leaves a style behind in every frame.
    if (styles_.size() > stylesBeforePurge_) {
        std::erase_if(styles_, [](const auto& known) { return known.second->refCount() == 1; });
        stylesBeforePurge_ = std::max<size_t>(64, 2 * styles_.size());
    }
}

} // namespace xgu::text
