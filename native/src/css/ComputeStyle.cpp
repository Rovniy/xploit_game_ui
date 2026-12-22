// The style of one element: which declarations apply to it, and what they make of
// its ComputedStyle. When it is computed, and for whom, is in StyleEngine.cpp.

#include "css/StyleEngine.h"

#include "css/ValueConversion.h"
#include "dom/Element.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <utility>

namespace xgu::css {
namespace {

enum class GlobalKeyword : uint8_t { None, Inherit, Initial };

// What a global keyword comes down to for this property. `revert` would go back
// to the user-agent sheet; for a game page `unset` is close enough.
GlobalKeyword globalKeyword(PropertyId property, const CssValue& value) {
    if (!value.isKeyword()) {
        return GlobalKeyword::None;
    }
    if (keywordIs(value, "inherit")) return GlobalKeyword::Inherit;
    if (keywordIs(value, "initial")) return GlobalKeyword::Initial;
    if (keywordIs(value, "unset") || keywordIs(value, "revert")) {
        return propertyIsInherited(property) ? GlobalKeyword::Inherit : GlobalKeyword::Initial;
    }
    return GlobalKeyword::None;
}

// Only a calc() can still come out negative here: a plain value was checked when
// it was parsed, but a calc() has no value before the cascade.
bool allowsNegative(PropertyId property) {
    switch (property) {
    case PropertyId::Width:
    case PropertyId::Height:
    case PropertyId::MinWidth:
    case PropertyId::MinHeight:
    case PropertyId::MaxWidth:
    case PropertyId::MaxHeight:
    case PropertyId::PaddingTop:
    case PropertyId::PaddingRight:
    case PropertyId::PaddingBottom:
    case PropertyId::PaddingLeft:
    case PropertyId::BorderTopWidth:
    case PropertyId::BorderRightWidth:
    case PropertyId::BorderBottomWidth:
    case PropertyId::BorderLeftWidth:
    case PropertyId::OutlineWidth:
    case PropertyId::BorderTopLeftRadius:
    case PropertyId::BorderTopRightRadius:
    case PropertyId::BorderBottomRightRadius:
    case PropertyId::BorderBottomLeftRadius:
    case PropertyId::FlexBasis:
    case PropertyId::RowGap:
    case PropertyId::ColumnGap:
    case PropertyId::FontSize:
    case PropertyId::LineHeight:
        return false;
    default:
        return true;
    }
}

constexpr float kMediumBorder = 3.0f;

// Initial values that ComputedStyle::initial() cannot hold: `currentcolor` is
// the element's own, and a `medium` border only counts once it has a style.
void setDependentInitial(PropertyId property, ComputedStyle& style) {
    switch (property) {
    case PropertyId::BorderTopWidth:
    case PropertyId::BorderRightWidth:
    case PropertyId::BorderBottomWidth:
    case PropertyId::BorderLeftWidth:
        style.borderWidth[static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopWidth)] =
            kMediumBorder;
        break;
    case PropertyId::BorderTopColor:
    case PropertyId::BorderRightColor:
    case PropertyId::BorderBottomColor:
    case PropertyId::BorderLeftColor:
        style.borderColor[static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopColor)] =
            style.color;
        break;
    case PropertyId::TextDecorationColor:
        style.textDecorationColor = style.color;
        break;
    case PropertyId::OutlineWidth:
        style.outlineWidth = kMediumBorder;
        break;
    case PropertyId::OutlineColor:
        style.outlineColor = style.color;
        break;
    default:
        break;
    }
}

// Computes the custom properties one element declares. They may refer to each
// other in any order, and to themselves by mistake.
class CustomPropertyResolver {
public:
    CustomPropertyResolver(const std::vector<const Declaration*>& cascade,
                           const std::shared_ptr<const CustomProperties>& inherited)
        : inherited_(inherited), level_(std::make_shared<CustomProperties>()) {
        for (const Declaration* declaration : cascade) {
            if (declaration->property != PropertyId::Custom) {
                continue;
            }
            const auto same = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& entry) {
                return entry.declaration->name == declaration->name;
            });
            if (same != entries_.end()) {
                same->declaration = declaration; // the later one wins
            } else {
                entries_.push_back(Entry{declaration});
            }
        }
        // `--x: inherit` is the same as not declaring it.
        std::erase_if(entries_, [](const Entry& entry) {
            const std::string& text = entry.declaration->value.text;
            return text == "inherit" || text == "unset" || text == "revert";
        });
    }

    // `previous` is what the element had before. The same object again tells what is
    // below at a glance that nothing changed, however many properties there are.
    std::shared_ptr<const CustomProperties> resolve(const std::shared_ptr<const CustomProperties>& previous) {
        if (entries_.empty()) {
            return inherited_;
        }
        level_->parent = inherited_;
        // References into this vector are handed out below, so it must not grow.
        level_->own.resize(entries_.size());
        for (size_t i = 0; i < entries_.size(); ++i) {
            compute(i, 0);
        }
        if (previous && previous->parent == inherited_ && previous->own == level_->own) {
            return previous;
        }
        return level_;
    }

private:
    static constexpr int kNoCycle = std::numeric_limits<int>::max();
    static constexpr int kMaxDepth = 128;

    struct Entry {
        const Declaration* declaration = nullptr;
        int depth = -1; // in the chain being computed, -1 when not in it
        bool done = false;
    };

    void compute(size_t index, int depth) {
        Entry& entry = entries_[index];
        if (entry.done) {
            return;
        }
        entry.depth = depth;
        CustomProperty& result = level_->own[index];
        result.name = entry.declaration->name;
        const std::string& text = entry.declaration->value.text;
        if (text == "initial") {
            result.valid = false;
        } else if (!containsVariables(text)) {
            result.value = text;
        } else {
            std::string value;
            result.valid = substituteVariables(
                text, [this, depth](const Atom& name) { return lookup(name, depth + 1); }, value);
            // Everything on a cycle is invalid, whatever its fallbacks say.
            if (cycleStart_ <= depth) {
                result.valid = false;
                if (cycleStart_ == depth) {
                    cycleStart_ = kNoCycle;
                }
            }
            if (result.valid) {
                const size_t first = value.find_first_not_of(' ');
                const size_t last = value.find_last_not_of(' ');
                result.value = first == std::string::npos ? std::string() : value.substr(first, last - first + 1);
            }
        }
        entry.depth = -1;
        entry.done = true;
    }

    const std::string* lookup(const Atom& name, int depth) {
        for (size_t i = 0; i < entries_.size(); ++i) {
            Entry& entry = entries_[i];
            if (entry.declaration->name != name) {
                continue;
            }
            if (entry.depth >= 0) {
                cycleStart_ = std::min(cycleStart_, entry.depth);
                return nullptr;
            }
            if (depth > kMaxDepth) {
                return nullptr;
            }
            compute(i, depth);
            return level_->own[i].valid ? &level_->own[i].value : nullptr;
        }
        return inherited_ ? inherited_->find(name) : nullptr;
    }

    std::shared_ptr<const CustomProperties> inherited_;
    std::shared_ptr<CustomProperties> level_;
    std::vector<Entry> entries_;
    int cycleStart_ = kNoCycle;
};

// "64", "64px" and "50%" as HTML reads a width or height attribute.
std::optional<Length> parseDimension(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || (text.front() >= '\t' && text.front() <= '\r'))) {
        text.remove_prefix(1);
    }
    float value = 0.0f;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed);
    if (error != std::errc() || !std::isfinite(value) || value < 0.0f) {
        return std::nullopt;
    }
    const bool isPercent = end != text.data() + text.size() && *end == '%';
    return isPercent ? Length::percent(value) : Length::px(value);
}

bool setsContent(const DeclarationBlock& block) {
    return std::any_of(block.begin(), block.end(),
                       [](const Declaration& declaration) { return declaration.property == PropertyId::Content; });
}

// The size an <img> has been given in the markup, as declarations.
void addDimensions(const dom::Element& element, DeclarationBlock& out) {
    static const std::pair<PropertyId, Atom> attributes[] = {{PropertyId::Width, Atom("width")},
                                                             {PropertyId::Height, Atom("height")}};
    for (const auto& [property, name] : attributes) {
        const std::string* text = element.getAttribute(name);
        if (const std::optional<Length> length = text ? parseDimension(*text) : std::nullopt) {
            out.push_back(Declaration{property, CssValue::makeLength(*length), false, Atom()});
        }
    }
}

} // namespace

StyleEngine::CascadeContents StyleEngine::collectCascade(const dom::Element& element, const DeclarationBlock* extra,
                                                        PseudoElement pseudo) {
    candidates_.clear();
    matches_.clear();
    cascade_.clear();
    attributes_.clear();
    if (pseudo == PseudoElement::None) {
        pseudoContent_ = 0;
    }

    index_.collect(element, above_.empty() ? nullptr : &above_.back(), candidates_);
    for (const StyleRule* rule : candidates_) {
        const PseudoElement target = rule->selector.pseudoElement;
        if (target != pseudo) {
            // The element's own cascade finds out which of its pseudo-elements a
            // rule gives content: `*::before { box-sizing: border-box }` alone
            // makes none, and is in nearly every page.
            const auto bit = static_cast<uint8_t>(1u << static_cast<unsigned>(target));
            if (pseudo == PseudoElement::None && (pseudoContent_ & bit) == 0 && setsContent(*rule->declarations) &&
                matcher_.matchesOriginatingElement(element, rule->selector)) {
                pseudoContent_ |= bit;
            }
            continue;
        }
        if (matcher_.matchesOriginatingElement(element, rule->selector)) {
            matches_.push_back(Match{rule->layerOrder,
                                     (static_cast<uint64_t>(rule->selector.specificity) << 32) | rule->order, rule});
        }
    }
    std::sort(matches_.begin(), matches_.end(), [](const Match& a, const Match& b) {
        return a.layer != b.layer ? a.layer < b.layer : a.key < b.key;
    });

    // From the weakest to the strongest: the user agent's rules, the attributes that
    // stand for style, the author's rules layer by layer, the style attribute, the
    // keyframes of an animation, and then everything !important, where the layers
    // count the other way round and the user agent has the last word.
    CascadeContents contents;
    bool important = false;
    const auto add = [&](const Declaration& declaration) {
        contents.custom = contents.custom || declaration.property == PropertyId::Custom;
        contents.variables = contents.variables || (declaration.value.type == ValueType::Raw &&
                                                    declaration.property != PropertyId::Custom);
        cascade_.push_back(&declaration);
    };
    const auto addNormal = [&](const DeclarationBlock& block) {
        for (const Declaration& declaration : block) {
            if (declaration.important) {
                important = true;
            } else {
                add(declaration);
            }
        }
    };
    const auto addImportant = [&](const DeclarationBlock& block) {
        for (const Declaration& declaration : block) {
            if (declaration.important) {
                add(declaration);
            }
        }
    };
    const DeclarationBlock* inlineStyle = pseudo == PseudoElement::None ? element.inlineStyle() : nullptr;

    if (element.knownTag() == html::HtmlTag::Img && pseudo == PseudoElement::None) {
        addDimensions(element, attributes_);
    }
    const auto author = std::find_if(matches_.begin(), matches_.end(), [](const Match& match) {
        return match.rule->origin != Origin::UserAgent;
    });
    std::for_each(matches_.begin(), author, [&](const Match& match) { addNormal(*match.rule->declarations); });
    addNormal(attributes_);
    std::for_each(author, matches_.end(), [&](const Match& match) { addNormal(*match.rule->declarations); });
    if (inlineStyle) {
        addNormal(*inlineStyle);
    }
    if (extra) {
        for (const Declaration& declaration : *extra) {
            add(declaration);
        }
    }
    if (important) {
        for (auto end = matches_.end(); end != author;) {
            const auto begin = std::partition_point(author, end, [&](const Match& match) {
                return match.layer < std::prev(end)->layer;
            });
            std::for_each(begin, end, [&](const Match& match) { addImportant(*match.rule->declarations); });
            end = begin;
        }
        if (inlineStyle) {
            addImportant(*inlineStyle);
        }
        std::for_each(matches_.begin(), author, [&](const Match& match) { addImportant(*match.rule->declarations); });
    }
    return contents;
}

const StyleEngine::Substituted& StyleEngine::parseSubstituted(std::string_view name, const std::string& text) {
    std::string key;
    key.reserve(name.size() + 1 + text.size());
    key.append(name).push_back(':');
    key += text;
    if (const auto known = substituted_.find(key); known != substituted_.end()) {
        return known->second;
    }
    // Values that scripts animate through a variable are never the same again.
    constexpr size_t kMaxEntries = 4096;
    if (substituted_.size() >= kMaxEntries) {
        substituted_.clear();
    }
    Substituted entry;
    auto block = std::make_shared<DeclarationBlock>();
    std::vector<std::string> problems;
    parseDeclaration(name, text, *block, &problems);
    if (!problems.empty()) {
        entry.problem = std::move(problems.front());
    }
    entry.block = std::move(block);
    return substituted_.emplace(std::move(key), std::move(entry)).first->second;
}

void StyleEngine::substituteCascade(const ComputedStyle& style,
                                    std::vector<std::shared_ptr<const DeclarationBlock>>& storage) {
    const auto lookup = [&style](const Atom& name) { return style.customProperty(name); };
    // The longhands of one shorthand follow each other, so the last result is
    // usually the next one too.
    const Declaration* previous = nullptr;
    const DeclarationBlock* parsed = nullptr;

    for (const Declaration*& slot : cascade_) {
        const Declaration& raw = *slot;
        if (raw.value.type != ValueType::Raw || raw.property == PropertyId::Custom) {
            continue;
        }
        const bool sameShorthand = previous && !raw.name.empty() && previous->name == raw.name &&
                                   previous->value.text == raw.value.text;
        if (!sameShorthand) {
            const std::string_view name = raw.name.empty() ? propertyName(raw.property) : raw.name.view();
            std::string text;
            std::string missing;
            static const auto nothing = std::make_shared<const DeclarationBlock>();
            std::string problem;
            if (!substituteVariables(raw.value.text, lookup, text, &missing)) {
                problem = missing.empty() ? "the value is too long" : missing + " is not set";
                storage.push_back(nothing);
            } else {
                const Substituted& result = parseSubstituted(name, text);
                problem = result.problem;
                storage.push_back(result.block);
            }
            if (!problem.empty()) {
                const std::string what = std::string(name) + ": " + raw.value.text;
                if (reportedVariables_.insert(what).second) {
                    warn(what + ": " + problem);
                }
            }
            parsed = storage.back().get();
        }
        previous = &raw;

        const auto match = std::find_if(parsed->begin(), parsed->end(), [&raw](const Declaration& declaration) {
            return declaration.property == raw.property && declaration.value.type != ValueType::Raw;
        });
        if (match != parsed->end()) {
            slot = &*match;
            continue;
        }
        // Too late to fall back to a weaker rule: the property counts as unset.
        static const CssValue unset = CssValue::makeKeyword(Atom("unset"));
        storage.push_back(
            std::make_shared<const DeclarationBlock>(1, Declaration{raw.property, unset, false, Atom()}));
        slot = &storage.back()->front();
    }
}

RefPtr<ComputedStyle> StyleEngine::computeStyle(dom::Element& element, const ComputedStyle& parentStyle,
                                                const DeclarationBlock* extra, PseudoElement pseudo) {
    // 1. Everything starts at its initial value, except what is inherited.
    RefPtr<ComputedStyle> style = makeRef<ComputedStyle>();
    style->inheritFrom(parentStyle);

    // 2. The declarations that apply, in the order they win.
    const CascadeContents contents = collectCascade(element, extra, pseudo);
    std::vector<std::shared_ptr<const DeclarationBlock>> substituted; // keeps what cascade_ points to
    if (contents.custom) {
        const dom::Element* owner = pseudo == PseudoElement::None ? &element : element.pseudoElement(pseudo);
        const ComputedStyle* before = owner ? owner->computedStyle() : nullptr;
        style->customProperties = CustomPropertyResolver(cascade_, style->customProperties)
                                      .resolve(before ? before->customProperties : nullptr);
    }
    if (contents.variables) {
        substituteCascade(*style, substituted);
    }

    // 3. font-size and color come first, wherever they stand: every em depends on
    // the one and every currentcolor on the other.
    LengthContext context = lengthContext_;
    context.fontSize = parentStyle.fontSize;
    for (const Declaration* declaration : cascade_) {
        const PropertyId property = declaration->property;
        if (property != PropertyId::FontSize && property != PropertyId::Color) {
            continue;
        }
        const CssValue& value = declaration->value;
        if (const GlobalKeyword global = globalKeyword(property, value); global != GlobalKeyword::None) {
            copyProperty(property, global == GlobalKeyword::Inherit ? parentStyle : ComputedStyle::initial(), *style);
        } else if (property == PropertyId::Color) {
            // The only keyword left is currentcolor, which here is the parent's.
            style->color = value.isColor() ? value.color : parentStyle.color;
        } else if (containsCalc(value)) {
            // A percentage in a calc() is one of the parent's font size.
            const Length length = resolveCalc(value, context).length;
            style->fontSize = resolveAgainst(length, parentStyle.fontSize, context);
        } else if (value.isLength()) {
            style->fontSize = value.length.isPercent() ? parentStyle.fontSize * value.length.value / 100.0f
                                                       : resolveLength(value.length, context, style->fontSize);
        }
    }
    style->fontSize = std::max(1.0f, style->fontSize);
    context.fontSize = style->fontSize;
    style->borderWidth.fill(kMediumBorder);
    style->borderColor.fill(style->color);
    style->textDecorationColor = style->color;
    style->outlineWidth = kMediumBorder;
    style->outlineColor = style->color;

    const auto resolvePx = [&](const Length& length, float fallback = 0.0f) {
        return resolveLength(length, context, fallback);
    };

    // 4. Everything else; later declarations win.
    TimingParts timing;
    BackgroundParts backgrounds;
    for (const Declaration* declaration : cascade_) {
        const PropertyId property = declaration->property;
        if (property == PropertyId::FontSize || property == PropertyId::Color || property == PropertyId::Custom) {
            continue;
        }
        if (const GlobalKeyword global = globalKeyword(property, declaration->value); global != GlobalKeyword::None) {
            if (TimingParts::covers(property)) {
                timing.set(property, nullptr);
            }
            if (BackgroundParts::covers(property)) {
                backgrounds[property].reset();
            }
            if (global == GlobalKeyword::Inherit) {
                copyProperty(property, parentStyle, *style);
                explicitInherit_ = explicitInherit_ || !propertyIsInherited(property);
            } else {
                copyProperty(property, ComputedStyle::initial(), *style);
                setDependentInitial(property, *style);
            }
            continue;
        }
        CssValue resolved;
        if (containsCalc(declaration->value)) {
            resolved = resolveCalc(declaration->value, context);
            if ((declaration->value.isCalc() || isMinMax(declaration->value)) && !allowsNegative(property) &&
                !resolved.length.isMixed()) {
                resolved.length.value = std::max(0.0f, resolved.length.value);
            }
        }
        const CssValue& value = resolved.valid() ? resolved : declaration->value;

        switch (property) {
        case PropertyId::Display:
            style->display = toDisplay(value);
            break;
        case PropertyId::Position:
            style->position = toPosition(value);
            break;
        case PropertyId::Top:
            style->inset[kTop] = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::Right:
            style->inset[kRight] = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::Bottom:
            style->inset[kBottom] = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::Left:
            style->inset[kLeft] = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::ZIndex:
            if (keywordIs(value, "auto")) {
                style->zIndexAuto = true;
                style->zIndex = 0;
            } else {
                style->zIndexAuto = false;
                // 2147483647, the z-index of everything that has to be on top, is
                // rounded up by a float and would come out negative.
                style->zIndex = static_cast<int>(std::clamp(value.length.value, -2147483648.0f, 2147483520.0f));
            }
            break;
        case PropertyId::Width:
            style->width = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::Height:
            style->height = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::MinWidth:
            style->minWidth = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::MinHeight:
            style->minHeight = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::MaxWidth:
            style->maxWidth = value.isKeyword() ? Length::none() : value.length;
            break;
        case PropertyId::MaxHeight:
            style->maxHeight = value.isKeyword() ? Length::none() : value.length;
            break;
        case PropertyId::MarginTop:
        case PropertyId::MarginRight:
        case PropertyId::MarginBottom:
        case PropertyId::MarginLeft: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::MarginTop);
            style->margin[side] = value.isKeyword() ? Length::automatic() : value.length;
            break;
        }
        case PropertyId::PaddingTop:
        case PropertyId::PaddingRight:
        case PropertyId::PaddingBottom:
        case PropertyId::PaddingLeft: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::PaddingTop);
            style->padding[side] = value.length;
            break;
        }
        case PropertyId::BorderTopWidth:
        case PropertyId::BorderRightWidth:
        case PropertyId::BorderBottomWidth:
        case PropertyId::BorderLeftWidth: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopWidth);
            style->borderWidth[side] = std::max(0.0f, resolvePx(value.length));
            break;
        }
        case PropertyId::BorderTopStyle:
        case PropertyId::BorderRightStyle:
        case PropertyId::BorderBottomStyle:
        case PropertyId::BorderLeftStyle: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopStyle);
            style->borderStyle[side] = toBorderStyle(value);
            break;
        }
        case PropertyId::BorderTopColor:
        case PropertyId::BorderRightColor:
        case PropertyId::BorderBottomColor:
        case PropertyId::BorderLeftColor: {
            const size_t side = static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopColor);
            style->borderColor[side] = value.isColor() ? value.color : style->color;
            break;
        }
        case PropertyId::OutlineWidth:
            style->outlineWidth = std::max(0.0f, resolvePx(value.length));
            break;
        case PropertyId::OutlineStyle:
            style->outlineStyle = toBorderStyle(value);
            break;
        case PropertyId::OutlineColor:
            style->outlineColor = value.isColor() ? value.color : style->color;
            break;
        case PropertyId::OutlineOffset:
            style->outlineOffset = resolvePx(value.length);
            break;
        case PropertyId::BorderTopLeftRadius:
        case PropertyId::BorderTopRightRadius:
        case PropertyId::BorderBottomRightRadius:
        case PropertyId::BorderBottomLeftRadius: {
            const size_t corner =
                static_cast<size_t>(property) - static_cast<size_t>(PropertyId::BorderTopLeftRadius);
            style->borderRadius[corner] = value.length;
            break;
        }
        case PropertyId::BoxSizing:
            style->boxSizing = keywordIs(value, "border-box") ? BoxSizing::BorderBox : BoxSizing::ContentBox;
            break;
        case PropertyId::AspectRatio:
            style->aspectRatio = value.isLength() ? value.length.value : 0.0f;
            break;
        case PropertyId::OverflowX:
            style->overflowX = toOverflow(value);
            break;
        case PropertyId::OverflowY:
            style->overflowY = toOverflow(value);
            break;
        case PropertyId::VerticalAlign:
            style->verticalAlign = toVerticalAlign(value);
            break;

        case PropertyId::FlexDirection:
            style->flexDirection = toFlexDirection(value);
            break;
        case PropertyId::FlexWrap:
            style->flexWrap = keywordIs(value, "wrap")          ? FlexWrap::Wrap
                              : keywordIs(value, "wrap-reverse") ? FlexWrap::WrapReverse
                                                                 : FlexWrap::NoWrap;
            break;
        case PropertyId::JustifyContent:
            style->justifyContent = toJustify(value);
            break;
        case PropertyId::AlignItems:
            style->alignItems = toAlign(value);
            break;
        case PropertyId::AlignSelf:
            style->alignSelf = toAlign(value);
            break;
        case PropertyId::AlignContent:
            style->alignContent = toAlign(value);
            break;
        case PropertyId::FlexGrow:
            style->flexGrow = value.length.value;
            break;
        case PropertyId::FlexShrink:
            style->flexShrink = value.length.value;
            break;
        case PropertyId::FlexBasis:
            style->flexBasis = value.isKeyword() ? Length::automatic() : value.length;
            break;
        case PropertyId::RowGap:
            style->rowGap = value.length;
            break;
        case PropertyId::ColumnGap:
            style->columnGap = value.length;
            break;
        case PropertyId::JustifyItems:
            style->justifyItems = toAlign(value);
            break;
        case PropertyId::JustifySelf:
            style->justifySelf = toAlign(value);
            break;
        case PropertyId::GridTemplateColumns:
            parseGridTrackList(value.items, writable(style->grid).columns);
            break;
        case PropertyId::GridTemplateRows:
            parseGridTrackList(value.items, writable(style->grid).rows);
            break;
        case PropertyId::GridTemplateAreas:
            parseGridAreas(value.items, writable(style->grid).areas);
            break;
        case PropertyId::GridAutoColumns:
            parseGridTrackSizes(value.items, writable(style->grid).autoColumns);
            break;
        case PropertyId::GridAutoRows:
            parseGridTrackSizes(value.items, writable(style->grid).autoRows);
            break;
        case PropertyId::GridAutoFlow: {
            GridContainerStyle& grid = writable(style->grid);
            grid.columnFlow = std::any_of(value.items.begin(), value.items.end(),
                                          [](const CssValue& item) { return keywordIs(item, "column"); });
            grid.dense = std::any_of(value.items.begin(), value.items.end(),
                                     [](const CssValue& item) { return keywordIs(item, "dense"); });
            break;
        }
        case PropertyId::GridColumnStart:
            parseGridLine(value.items, writable(style->gridPlacement).columnStart);
            break;
        case PropertyId::GridColumnEnd:
            parseGridLine(value.items, writable(style->gridPlacement).columnEnd);
            break;
        case PropertyId::GridRowStart:
            parseGridLine(value.items, writable(style->gridPlacement).rowStart);
            break;
        case PropertyId::GridRowEnd:
            parseGridLine(value.items, writable(style->gridPlacement).rowEnd);
            break;

        case PropertyId::BackgroundColor:
            style->backgroundColor = value.isColor() ? value.color : style->color;
            break;
        case PropertyId::Transition:
        case PropertyId::TransitionProperty:
        case PropertyId::TransitionDuration:
        case PropertyId::TransitionTimingFunction:
        case PropertyId::TransitionDelay:
        case PropertyId::Animation:
        case PropertyId::AnimationName:
        case PropertyId::AnimationDuration:
        case PropertyId::AnimationTimingFunction:
        case PropertyId::AnimationDelay:
        case PropertyId::AnimationIterationCount:
        case PropertyId::AnimationDirection:
        case PropertyId::AnimationFillMode:
            timing.set(property, &declaration->value);
            break;
        case PropertyId::BackgroundImage:
        case PropertyId::BackgroundSize:
        case PropertyId::BackgroundPosition:
        case PropertyId::BackgroundRepeat:
            backgrounds[property] = value;
            break;
        case PropertyId::MaskImage:
            style->mask.image = value.type == ValueType::Url ? value.text : std::string();
            style->mask.gradient = value.type == ValueType::Function ? toGradient(value, *style, context) : Gradient{};
            break;
        case PropertyId::MaskRepeat:
            style->mask.repeat = toBackgroundRepeat(value);
            break;
        case PropertyId::ClipPath:
            style->clipPath = toClipPath(value, context);
            break;
        case PropertyId::Filter:
            style->filter = toFilter(value, context, style->color); // empty for `none`
            break;
        case PropertyId::BackdropFilter:
            style->backdropFilter = toFilter(value, context, style->color);
            break;
        case PropertyId::ObjectFit:
            style->objectFit = toObjectFit(value);
            break;
        case PropertyId::MaskSize:
            style->mask.size = toBackgroundSize(value);
            break;
        case PropertyId::MaskPosition:
            style->mask.position = {value.items[0].length, value.items[1].length};
            break;
        case PropertyId::Opacity:
            style->opacity = std::clamp(value.length.value, 0.0f, 1.0f);
            break;
        case PropertyId::BoxShadow:
            style->boxShadow = toBoxShadows(value, context, style->color); // empty for `none`
            break;
        case PropertyId::TextShadow:
            style->textShadow = keywordIs(value, "none") ? std::vector<TextShadow>() : toTextShadows(value, context);
            break;
        case PropertyId::Visibility:
            style->visibility = keywordIs(value, "hidden")     ? Visibility::Hidden
                                : keywordIs(value, "collapse") ? Visibility::Collapse
                                                               : Visibility::Visible;
            break;
        case PropertyId::Transform:
            style->transformOperations = toTransform(value, context); // empty for `none`
            style->transform = composeTransform(style->transformOperations);
            break;
        case PropertyId::TransformOrigin:
            style->transformOrigin = {value.items[0].length, value.items[1].length};
            break;
        case PropertyId::PointerEvents:
            style->pointerEvents = keywordIs(value, "none") ? PointerEvents::None : PointerEvents::Auto;
            break;
        case PropertyId::Cursor:
            style->cursor = value.keyword;
            break;
        case PropertyId::Content:
            style->contentText.clear();
            style->contentUsesAttr = false;
            if (value.type != ValueType::List) {
                style->content = keywordIs(value, "none") ? ContentKind::None : ContentKind::Normal;
                break;
            }
            style->content = ContentKind::Text;
            for (const CssValue& item : value.items) {
                if (item.type == ValueType::String) {
                    style->contentText += item.text;
                    continue;
                }
                // attr(): computeStyle gets the element of a pseudo-element.
                style->contentUsesAttr = true;
                if (const std::string* text = element.getAttribute(item.items.front().keyword)) {
                    style->contentText += *text;
                }
            }
            break;
        case PropertyId::ScrollbarWidth:
            style->scrollbarWidth = keywordIs(value, "none")   ? ScrollbarWidth::None
                                    : keywordIs(value, "thin") ? ScrollbarWidth::Thin
                                                               : ScrollbarWidth::Auto;
            break;
        case PropertyId::ScrollbarColor:
            style->scrollbarColorAuto = value.type != ValueType::List || value.items.size() != 2;
            if (!style->scrollbarColorAuto) {
                // currentcolor is the element's own, and inherited as that colour.
                style->scrollbarThumbColor = value.items[0].isColor() ? value.items[0].color : style->color;
                style->scrollbarTrackColor = value.items[1].isColor() ? value.items[1].color : style->color;
            }
            break;

        case PropertyId::FontFamily:
            style->fontFamily = toFontFamilies(value);
            break;
        case PropertyId::FontWeight:
            style->fontWeight = static_cast<int>(std::clamp(value.length.value, 1.0f, 1000.0f));
            break;
        case PropertyId::FontStyle:
            style->fontStyle = keywordIs(value, "italic")    ? FontStyle::Italic
                               : keywordIs(value, "oblique") ? FontStyle::Oblique
                                                             : FontStyle::Normal;
            break;
        case PropertyId::LineHeight:
            style->lineHeightFactor = 0.0f;
            if (keywordIs(value, "normal")) {
                style->lineHeight = -1.0f;
            } else if (value.length.unit == LengthUnit::Number) {
                style->lineHeightFactor = value.length.value;
                style->lineHeight = 0.0f; // the factor decides, see below
            } else if (value.length.isRelative()) {
                style->lineHeight = resolveAgainst(value.length, style->fontSize, context);
            } else {
                style->lineHeight = resolvePx(value.length, style->fontSize * 1.2f);
            }
            break;
        case PropertyId::LetterSpacing:
            style->letterSpacing = resolvePx(value.length);
            break;
        case PropertyId::TextAlign:
            style->textAlign = toTextAlign(value);
            break;
        case PropertyId::TextDecorationLine: {
            uint8_t lines = kDecorationNone;
            const auto apply = [&](const CssValue& item) {
                if (keywordIs(item, "underline")) lines |= kDecorationUnderline;
                if (keywordIs(item, "overline")) lines |= kDecorationOverline;
                if (keywordIs(item, "line-through")) lines |= kDecorationLineThrough;
            };
            if (value.type == ValueType::List) {
                for (const CssValue& item : value.items) {
                    apply(item);
                }
            } else {
                apply(value);
            }
            style->textDecorationLine = lines;
            break;
        }
        case PropertyId::TextDecorationColor:
            style->textDecorationColor = value.isColor() ? value.color : style->color;
            break;
        case PropertyId::TextTransform:
            style->textTransform = keywordIs(value, "uppercase")    ? TextTransform::Uppercase
                                   : keywordIs(value, "lowercase")  ? TextTransform::Lowercase
                                   : keywordIs(value, "capitalize") ? TextTransform::Capitalize
                                                                    : TextTransform::None;
            break;
        case PropertyId::WhiteSpace:
            style->whiteSpace = toWhiteSpace(value);
            break;
        case PropertyId::TextOverflow:
            style->textOverflow = keywordIs(value, "ellipsis") ? TextOverflow::Ellipsis : TextOverflow::Clip;
            break;

        case PropertyId::FontSize:
        case PropertyId::Color:
        case PropertyId::Custom:
        case PropertyId::Invalid:
        case PropertyId::Count:
            break;
        }
    }

    // 5. Used values that depend on other properties.
    if (backgrounds.any()) {
        applyBackgrounds(*style, backgrounds, context);
    }
    if (timing.any(PropertyId::Transition, PropertyId::TransitionDelay)) {
        style->transitions = toTransitions(timing);
    }
    if (timing.any(PropertyId::Animation, PropertyId::AnimationFillMode)) {
        style->animation = toAnimation(timing);
    }
    if (style->lineHeightFactor > 0.0f) {
        style->lineHeight = style->lineHeightFactor * style->fontSize;
    }
    for (size_t side = 0; side < 4; ++side) {
        if (style->borderStyle[side] == BorderStyle::None || style->borderStyle[side] == BorderStyle::Hidden) {
            style->borderWidth[side] = 0.0f;
        }
    }
    if (style->outlineStyle == BorderStyle::None) {
        style->outlineWidth = 0.0f;
    }
    // Absolutely positioned and floated boxes are blockified.
    if (style->position == PositionType::Absolute || style->position == PositionType::Fixed) {
        if (style->display == Display::Inline || style->display == Display::InlineBlock) {
            style->display = Display::Block;
        } else if (style->display == Display::InlineFlex) {
            style->display = Display::Flex;
        } else if (style->display == Display::InlineGrid) {
            style->display = Display::Grid;
        }
    }
    return style;
}

} // namespace xgu::css
