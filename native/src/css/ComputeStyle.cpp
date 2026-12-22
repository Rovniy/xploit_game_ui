// The style of one element: which declarations apply to it, and what they make of
// its ComputedStyle. When it is computed, and for whom, is in StyleEngine.cpp.

#include "css/StyleEngine.h"

#include "css/PropertyTable.h"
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
GlobalKeyword globalKeyword(const PropertyRow& row, const CssValue& value) {
    if (!value.isKeyword()) {
        return GlobalKeyword::None;
    }
    if (keywordIs(value, "inherit")) return GlobalKeyword::Inherit;
    if (keywordIs(value, "initial")) return GlobalKeyword::Initial;
    if (keywordIs(value, "unset") || keywordIs(value, "revert")) {
        return row.inherited ? GlobalKeyword::Inherit : GlobalKeyword::Initial;
    }
    return GlobalKeyword::None;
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

    LengthContext context = lengthContext_;
    context.fontSize = parentStyle.fontSize;
    StyleBuilder builder{*style, parentStyle, element, context};
    const auto apply = [&](const Declaration& declaration) {
        const PropertyRow& row = propertyRow(declaration.property);
        if (const GlobalKeyword global = globalKeyword(row, declaration.value); global != GlobalKeyword::None) {
            if (TimingParts::covers(row.id)) {
                builder.timing.set(row.id, nullptr);
            }
            if (BackgroundParts::covers(row.id)) {
                builder.backgrounds[row.id].reset();
            }
            if (global == GlobalKeyword::Inherit) {
                row.copy(parentStyle, *style);
                explicitInherit_ = explicitInherit_ || !row.inherited;
            } else {
                row.copy(ComputedStyle::initial(), *style);
                if (row.initial) {
                    row.initial(*style);
                }
            }
            return;
        }
        builder.declared = &declaration.value;
        if (!containsCalc(declaration.value)) {
            row.apply(declaration.value, builder);
            return;
        }
        CssValue resolved = resolveCalc(declaration.value, context);
        if (row.nonNegative && (declaration.value.isCalc() || isMinMax(declaration.value)) &&
            !resolved.length.isMixed()) {
            resolved.length.value = std::max(0.0f, resolved.length.value);
        }
        row.apply(resolved, builder);
    };

    // 3. font-size and color come first, wherever they stand: every em depends on
    // the one and every currentcolor on the other.
    const auto comesFirst = [](PropertyId property) {
        return property == PropertyId::FontSize || property == PropertyId::Color;
    };
    for (const Declaration* declaration : cascade_) {
        if (comesFirst(declaration->property)) {
            apply(*declaration);
        }
    }
    style->fontSize = std::max(1.0f, style->fontSize);
    context.fontSize = style->fontSize;
    setInitials(*style);

    // 4. Everything else; later declarations win.
    for (const Declaration* declaration : cascade_) {
        if (!comesFirst(declaration->property) && declaration->property != PropertyId::Custom) {
            apply(*declaration);
        }
    }

    // 5. Used values that depend on other properties.
    if (builder.backgrounds.any()) {
        applyBackgrounds(*style, builder.backgrounds, context);
    }
    if (builder.timing.any(PropertyId::Transition, PropertyId::TransitionDelay)) {
        style->transitions = toTransitions(builder.timing);
    }
    if (builder.timing.any(PropertyId::Animation, PropertyId::AnimationFillMode)) {
        style->animation = toAnimation(builder.timing);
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
    // What stands in for a picture or a field cannot give its place to its children.
    if (style->display == Display::Contents && pseudo == PseudoElement::None &&
        (element.isTextControl() || element.knownTag() == html::HtmlTag::Img ||
         element.knownTag() == html::HtmlTag::Canvas)) {
        style->display = Display::None;
    }
    // Absolutely positioned and floated boxes are blockified.
    if (style->position == PositionType::Absolute || style->position == PositionType::Fixed) {
        style->wouldBeInline = style->isInlineLevel();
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
