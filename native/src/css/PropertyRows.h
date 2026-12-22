#pragma once

// What the rows of PropertyTable.cpp are made of, and for that file alone: where the
// style keeps a value, and the kinds of properties of which there are several.

#include "css/Blend.h"
#include "css/PropertyTable.h"
#include "css/PropertyValues.h"
#include "css/ValueText.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace xgu::css::rows {

using S = StyleValues;
using Id = PropertyId;

// --- where the style keeps a value --------------------------------------------------

template <auto Step, auto... Rest, typename Object> constexpr auto& walk(Object& object) {
    if constexpr (sizeof...(Rest) > 0) {
        return walk<Rest...>(walk<Step>(object));
    } else if constexpr (std::is_member_object_pointer_v<decltype(Step)>) {
        return object.*Step;
    } else {
        return object[Step];
    }
}

// A member, or a member or an element of one: In<&S::inset, kTop>.
template <auto... Path> struct In {
    static const auto& get(const S& style) { return walk<Path...>(style); }
    static auto& edit(S& style) { return walk<Path...>(style); }
    static bool same(const S& a, const S& b) { return get(a) == get(b); }
    static void copy(const S& from, S& to) { edit(to) = get(from); }
};

// A member of the grid styles, which elements share, and most have none of.
template <auto Shared, auto Member> struct InShared {
    static const auto& get(const S& style) { return valueOf(style.*Shared).*Member; }
    static auto& edit(S& style) { return writable(style.*Shared).*Member; }
    static bool same(const S& a, const S& b) { return a.*Shared == b.*Shared || get(a) == get(b); }
    static void copy(const S& from, S& to) { edit(to) = get(from); }
};
template <auto Member> using InGrid = InShared<&S::grid, Member>;
template <auto Member> using InPlacement = InShared<&S::gridPlacement, Member>;

// Several of them for one property.
template <typename... Places> struct All {
    static bool same(const S& a, const S& b) { return (Places::same(a, b) && ...); }
    static void copy(const S& from, S& to) { (Places::copy(from, to), ...); }
};

// Members of each layer of the background, as far as both styles have it.
template <auto... Members> struct InLayers {
    static bool same(const S& a, const S& b) {
        const auto sameLayer = [](const ImageLayer& x, const ImageLayer& y) {
            return ((x.*Members == y.*Members) && ...);
        };
        return sameLayer(a.background, b.background) &&
               std::equal(a.lowerBackgrounds.begin(), a.lowerBackgrounds.end(), b.lowerBackgrounds.begin(),
                          b.lowerBackgrounds.end(), sameLayer);
    }
    static void copy(const S& from, S& to) {
        for (size_t i = 0; i < std::min(from.backgroundCount(), to.backgroundCount()); ++i) {
            ((to.backgroundLayer(i).*Members = from.backgroundLayer(i).*Members), ...);
        }
    }
};
// The images decide how many layers there are.
struct LayerImages : InLayers<&ImageLayer::image, &ImageLayer::gradient> {
    static void copy(const S& from, S& to) {
        to.setBackgroundCount(from.backgroundCount());
        InLayers::copy(from, to);
    }
};

// A line height that is a factor follows the font size.
struct FontSize : In<&S::fontSize> {
    static void set(S& style, float size) {
        style.fontSize = size;
        if (style.lineHeightFactor > 0.0f) {
            style.lineHeight = style.lineHeightFactor * size;
        }
    }
    static void copy(const S& from, S& to) { set(to, from.fontSize); }
};

struct Transforms {
    // The matrices are at hand, and differ for most lists that do. But two lists may
    // share one, and a transition goes from function to function.
    static bool same(const S& a, const S& b) {
        return a.transform == b.transform && a.transformOperations == b.transformOperations;
    }
    static void copy(const S& from, S& to) {
        to.transformOperations = from.transformOperations;
        to.transform = from.transform;
    }
};

// --- the kinds of rows --------------------------------------------------------------

// A row under construction. It remembers its place for the functions that go through
// all rows: a call through one of the pointers would not be inlined.
template <typename Place> struct Row : PropertyRow {
    constexpr Row inherits() const { return with(&PropertyRow::inherited, true); }
    constexpr Row still() const { return with(&PropertyRow::blend, nullptr); }
    constexpr Row startsAs(decltype(initial) function) const { return with(&PropertyRow::initial, function); }
    constexpr Row parsedBy(decltype(parse) function) const { return with(&PropertyRow::parse, function); }
    constexpr Row parsedAsList(decltype(parseList) function) const { return with(&PropertyRow::parseList, function); }
    constexpr Row appliedBy(decltype(apply) function) const { return with(&PropertyRow::apply, function); }
    constexpr Row blendedBy(decltype(blend) function) const { return with(&PropertyRow::blend, function); }
    constexpr Row writtenBy(decltype(text) function) const { return with(&PropertyRow::text, function); }

    template <typename Part> constexpr Row with(Part PropertyRow::*part, std::type_identity_t<Part> value) const {
        Row result = *this;
        result.*part = value;
        return result;
    }
};

// Only where the value is; the rest is said with the functions above.
template <typename Place> constexpr Row<Place> row(Id id, std::string_view name, uint8_t changes) {
    Row<Place> result;
    result.id = id;
    result.name = name;
    result.changes = changes;
    result.same = Place::same;
    result.copy = Place::copy;
    return result;
}

// One word of a list. Reading back gives the first word that has the value.
template <typename Enum> struct Word {
    std::string_view name;
    Enum value;
};

template <const auto& Words> const auto* findWord(const CssValue& value) {
    const std::string_view name = value.isKeyword() ? value.keyword.view() : std::string_view();
    const auto word = std::find_if(std::begin(Words), std::end(Words), [&](const auto& w) { return w.name == name; });
    return word == std::end(Words) ? nullptr : &*word;
}
template <const auto& Words, typename Enum> std::string wordFor(Enum value) {
    const auto word = std::find_if(std::begin(Words), std::end(Words), [&](const auto& w) { return w.value == value; });
    return word == std::end(Words) ? std::string() : std::string(word->name);
}

// One of the words, and an enum in the style.
template <typename Place, const auto& Words>
constexpr Row<Place> keywords(Id id, std::string_view name, uint8_t changes) {
    return row<Place>(id, name, changes)
        .parsedBy([](const Group& components, CssValue& out) {
            return components.size() == 1 && findWord<Words>(components.front()) && (out = components.front(), true);
        })
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            if (const auto* word = findWord<Words>(value)) {
                Place::edit(builder.style) = word->value;
            }
        })
        .writtenBy([](const S& style, const LengthContext&) { return wordFor<Words>(Place::get(style)); });
}

// What a length may be besides 0 and more.
enum LengthKind : uint8_t { kPositive = 0, kAuto = 1 << 0, kNone = 1 << 1, kNegative = 1 << 2, kFitContent = 1 << 3 };

// A length that layout resolves, so it keeps its unit.
template <typename Place, int Kind = kPositive>
constexpr Row<Place> length(Id id, std::string_view name, uint8_t changes) {
    return row<Place>(id, name, changes)
        .with(&PropertyRow::nonNegative, (Kind & kNegative) == 0)
        .parsedBy([](const Group& components, CssValue& out) {
            if ((Kind & kNone) != 0 && components.size() == 1 && components.front().isKeyword("none")) {
                out = CssValue::makeLength(Length::none());
                return true;
            }
            if ((Kind & kFitContent) != 0 && components.size() == 1 && components.front().isKeyword("fit-content")) {
                out = CssValue::makeLength(Length::fitContent());
                return true;
            }
            return components.size() == 1 &&
                   acceptsLength(components.front(), (Kind & kAuto) != 0, (Kind & kNegative) != 0) &&
                   (out = components.front(), true);
        })
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            Place::edit(builder.style) = value.isKeyword() ? Length::automatic() : value.length;
        })
        .blendedBy([](const S& from, const S& to, float t, S& out) {
            Place::edit(out) = blendLength(Place::get(from), Place::get(to), t);
        })
        .writtenBy([](const S& style, const LengthContext& lengths) { return lengthText(Place::get(style), lengths); });
}

template <typename Place> void blendNumber(const S& from, const S& to, float t, S& out) {
    Place::edit(out) = lerp(Place::get(from), Place::get(to), t);
}

// A length that is px as soon as it is computed.
template <typename Place> constexpr Row<Place> pixels(Id id, std::string_view name, uint8_t changes) {
    return row<Place>(id, name, changes)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            Place::edit(builder.style) = resolveLength(value.length, builder.lengths);
        })
        .blendedBy(blendNumber<Place>)
        .writtenBy([](const S& style, const LengthContext&) { return pixelText(Place::get(style)); });
}

// The width of a border or an outline. `medium` counts once there is a style.
template <typename Place> constexpr Row<Place> lineWidth(Id id, std::string_view name, uint8_t changes) {
    return pixels<Place>(id, name, changes)
        .with(&PropertyRow::nonNegative, true)
        .parsedBy(normalizeLineWidth)
        .startsAs([](S& style) { Place::edit(style) = kMediumLine; });
}

// A number from 0 on.
template <typename Place> constexpr Row<Place> number(Id id, std::string_view name, uint8_t changes) {
    return row<Place>(id, name, changes)
        .parsedBy(normalizeFactor)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            Place::edit(builder.style) = value.length.value;
        })
        .blendedBy(blendNumber<Place>)
        .writtenBy([](const S& style, const LengthContext&) { return numberText(Place::get(style)); });
}

template <typename Place> constexpr Row<Place> color(Id id, std::string_view name, uint8_t changes) {
    return row<Place>(id, name, changes)
        .parsedBy(normalizeColor)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            Place::edit(builder.style) = value.isColor() ? value.color : builder.style.color;
        })
        .blendedBy([](const S& from, const S& to, float t, S& out) {
            Place::edit(out) = blendColor(Place::get(from), Place::get(to), t);
        })
        .writtenBy([](const S& style, const LengthContext&) { return colorText(Place::get(style)); });
}

// A colour that is `currentcolor` when nothing is declared.
template <typename Place> constexpr Row<Place> lineColor(Id id, std::string_view name, uint8_t changes) {
    return color<Place>(id, name, changes).startsAs([](S& style) { Place::edit(style) = style.color; });
}

template <typename Place> constexpr Row<Place> filter(Id id, std::string_view name) {
    return row<Place>(id, name, kPaintSubtree)
        .parsedBy(normalizeFilter)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            Place::edit(builder.style) = toFilter(value, builder.lengths, builder.style.color);
        })
        .blendedBy([](const S& from, const S& to, float t, S& out) {
            Place::edit(out) = blendFilter(Place::get(from), Place::get(to), t);
        })
        .writtenBy([](const S& style, const LengthContext&) { return filterText(Place::get(style)); });
}

template <typename Place> constexpr Row<Place> gridTracks(Id id, std::string_view name) {
    return row<Place>(id, name, kLayout)
        .parsedBy(normalizeGridTracks)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            parseGridTrackList(value.items, Place::edit(builder.style));
        })
        .writtenBy([](const S& style, const LengthContext& lengths) {
            return gridTrackListText(Place::get(style),
                                     [&](const Length& value) { return lengthText(value, lengths); });
        });
}

template <typename Place> constexpr Row<Place> gridSizes(Id id, std::string_view name) {
    return row<Place>(id, name, kLayout)
        .parsedBy(normalizeGridSizes)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            parseGridTrackSizes(value.items, Place::edit(builder.style));
        })
        .writtenBy([](const S& style, const LengthContext& lengths) {
            return gridTrackSizesText(Place::get(style),
                                      [&](const Length& value) { return lengthText(value, lengths); });
        });
}

template <typename Place> constexpr Row<Place> gridLine(Id id, std::string_view name) {
    return row<Place>(id, name, kLayout)
        .parsedBy(normalizeGridLine)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) {
            parseGridLine(value.items, Place::edit(builder.style));
        })
        .writtenBy([](const S& style, const LengthContext&) { return gridLineText(Place::get(style)); });
}

// One value for each layer, between commas.
template <auto Parse> bool normalizeLayers(const std::vector<Group>& groups, CssValue& out, std::string&) {
    std::vector<CssValue> layers(groups.size());
    for (size_t i = 0; i < groups.size(); ++i) {
        if (groups[i].empty() || !Parse(groups[i], layers[i])) {
            return false;
        }
    }
    out = layers.size() == 1 ? std::move(layers.front()) : CssValue::makeLayers(std::move(layers));
    return true;
}

template <auto Parse> bool normalizeFirstLayer(const std::vector<Group>& groups, CssValue& out, std::string& note) {
    if (groups.size() > 1) {
        note = "only the first mask layer is used";
    }
    return !groups.front().empty() && Parse(groups.front(), out);
}

using LayerText = std::string (*)(const ImageLayer& layer, const LengthContext& lengths);

// A longhand of the background: a value for each layer. How many there are is only
// known when all declarations are through, see BackgroundParts.
template <Id Property, auto Parse, LayerText Text, typename Place>
constexpr Row<Place> background(std::string_view name) {
    return row<Place>(Property, name, kPaint)
        .parsedBy(Parse)
        .parsedAsList(normalizeLayers<Parse>)
        .appliedBy([](const CssValue& value, StyleBuilder& builder) { builder.backgrounds[Property] = value; })
        .writtenBy([](const S& style, const LengthContext& lengths) {
            std::string text;
            for (size_t i = 0; i < style.backgroundCount(); ++i) {
                text += (i > 0 ? ", " : "") + Text(style.backgroundLayer(i), lengths);
            }
            return text;
        });
}

// The mask has one layer.
template <auto Parse, LayerText Text, typename Place> constexpr Row<Place> mask(Id id, std::string_view name) {
    return row<Place>(id, name, kPaintSubtree)
        .parsedBy(Parse)
        .parsedAsList(normalizeFirstLayer<Parse>)
        .writtenBy([](const S& style, const LengthContext& lengths) { return Text(style.mask, lengths); });
}

// `transition`, `animation` and their longhands, see TimingParts.
template <Id Property, typename Place> constexpr Row<Place> timing(std::string_view name) {
    return row<Place>(Property, name, kNoChange)
        .parsedAsList([](const std::vector<Group>& groups, CssValue& out, std::string&) {
            return normalizeTimingList(Property, groups, out);
        })
        .appliedBy([](const CssValue&, StyleBuilder& builder) { builder.timing.set(Property, builder.declared); });
}

} // namespace xgu::css::rows
