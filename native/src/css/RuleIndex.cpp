#include "css/RuleIndex.h"

#include "dom/Element.h"

#include <algorithm>

namespace xgu::css {

void StyleReach::add(const StyleReach& other) {
    self = self || other.self;
    below = below || other.below;
    siblings = std::max(siblings, other.siblings);
    belowSiblings = belowSiblings || other.belowSiblings;
}

StyleReach RuleIndex::reachOf(const dom::Element& element, const dom::AttributeChange& change) const {
    StyleReach reach;
    const auto look = [&reach](const std::unordered_map<Atom, StyleReach>& names, const Atom& name) {
        if (const auto it = names.find(name); it != names.end()) {
            reach.add(it->second);
        }
    };
    look(attributeReach_, change.name);
    if (change.oldClasses && !classReach_.empty()) {
        // Only the classes that were added or removed matter.
        const std::vector<Atom>& before = *change.oldClasses;
        const std::vector<Atom>& after = element.classList();
        const auto lookAtNew = [&](const std::vector<Atom>& names, const std::vector<Atom>& others) {
            for (const Atom& name : names) {
                if (std::find(others.begin(), others.end(), name) == others.end()) {
                    look(classReach_, name);
                }
            }
        };
        lookAtNew(before, after);
        lookAtNew(after, before);
    }
    if (change.oldId) {
        look(idReach_, *change.oldId);
        look(idReach_, element.id());
    }
    return reach;
}

namespace {

uint8_t statesOf(PseudoClass kind) {
    switch (kind) {
    case PseudoClass::Hover:
        return dom::Element::kStateHover;
    case PseudoClass::Active:
        return dom::Element::kStateActive;
    case PseudoClass::Focus:
        return dom::Element::kStateFocus;
    case PseudoClass::FocusWithin:
        return dom::Element::kStateFocus | dom::Element::kStateFocusWithin;
    case PseudoClass::FocusVisible:
        return dom::Element::kStateFocusVisible;
    case PseudoClass::PlaceholderShown:
        return dom::Element::kStatePlaceholder;
    default:
        return 0;
    }
}

} // namespace

bool RuleIndex::NamedCompound::canMatch(const dom::Element& element) const {
    return (tagName.empty() || tagName == element.tagName()) && (id.empty() || id == element.id()) &&
           std::all_of(classes.begin(), classes.end(), [&](const Atom& name) { return element.hasClass(name); });
}

StyleReach RuleIndex::reachOf(const dom::Element& element, uint8_t changedStates) const {
    StyleReach reach;
    for (const NamedCompound& compound : withStates_) {
        if ((compound.states & changedStates) != 0 && compound.canMatch(element)) {
            reach.add(compound.reach);
        }
    }
    return reach;
}

StyleReach RuleIndex::reachPast(const dom::Element& cameOrWent) const {
    StyleReach reach = pastPlus_;
    for (const NamedCompound& compound : beforeTilde_) {
        if (compound.canMatch(cameOrWent)) {
            reach.add(compound.reach);
        }
    }
    return reach;
}

void RuleIndex::note(const CompoundSelector& compound, const StyleReach& reach) {
    static const Atom disabledAttribute("disabled");
    static const Atom checkedAttribute("checked");
    static const Atom requiredAttribute("required");
    static const Atom readOnlyAttribute("readonly");
    static const Atom typeAttribute("type");
    static const Atom valueAttribute("value");
    static const Atom placeholderAttribute("placeholder");

    for (const Atom& name : compound.classes) {
        classReach_[name].add(reach);
    }
    if (!compound.id.empty()) {
        idReach_[compound.id].add(reach);
    }
    for (const AttributeSelector& attribute : compound.attributes) {
        attributeReach_[attribute.name].add(reach);
    }
    const auto place = [&](Placement change) { placements_[static_cast<size_t>(change)].add(reach); };
    uint8_t states = 0;
    for (const PseudoSelector& pseudo : compound.pseudos) {
        switch (pseudo.kind) {
        case PseudoClass::Disabled:
        case PseudoClass::Enabled:
            attributeReach_[disabledAttribute].add(reach);
            break;
        case PseudoClass::Checked:
            attributeReach_[checkedAttribute].add(reach);
            break;
        case PseudoClass::Required:
        case PseudoClass::Optional:
            attributeReach_[requiredAttribute].add(reach);
            break;
        case PseudoClass::ReadOnly:
        case PseudoClass::ReadWrite:
            for (const Atom& name : {readOnlyAttribute, disabledAttribute, typeAttribute}) {
                attributeReach_[name].add(reach);
            }
            break;
        case PseudoClass::PlaceholderShown:
            for (const Atom& name : {placeholderAttribute, valueAttribute, typeAttribute}) {
                attributeReach_[name].add(reach);
            }
            states |= statesOf(pseudo.kind);
            break;
        case PseudoClass::Root:
        case PseudoClass::Not:
        case PseudoClass::Is:
        case PseudoClass::Where:
        case PseudoClass::Unknown:
            break;
        case PseudoClass::FirstChild:
            place(Placement::First);
            break;
        case PseudoClass::LastChild:
            place(Placement::Last);
            break;
        case PseudoClass::OnlyChild:
            place(Placement::First);
            place(Placement::Last);
            break;
        case PseudoClass::FirstOfType:
            place(Placement::FirstOfType);
            break;
        case PseudoClass::LastOfType:
            place(Placement::LastOfType);
            break;
        case PseudoClass::OnlyOfType:
            place(Placement::FirstOfType);
            place(Placement::LastOfType);
            break;
        case PseudoClass::NthChild:
        case PseudoClass::NthOfType:
            place(Placement::FromStart);
            break;
        case PseudoClass::NthLastChild:
        case PseudoClass::NthLastOfType:
            place(Placement::FromEnd);
            break;
        case PseudoClass::Empty:
            place(Placement::Empty);
            break;
        case PseudoClass::Hover:
        case PseudoClass::Active:
        case PseudoClass::Focus:
        case PseudoClass::FocusWithin:
        case PseudoClass::FocusVisible:
            states |= statesOf(pseudo.kind);
            break;
        }
        // The last compound of a nested selector is tested on the same element
        // as the compound that holds it.
        for (const Selector& nested : pseudo.arguments) {
            note(nested, reach);
        }
    }
    if (states != 0) {
        withStates_.push_back(NamedCompound{compound.tagName, compound.id, compound.classes, states, reach});
    }
}

void RuleIndex::note(const Selector& selector, StyleReach reach) {
    for (size_t i = selector.compounds.size(); i-- > 0;) {
        const CompoundSelector& compound = selector.compounds[i];
        note(compound, reach);
        const bool subtree = reach.below || reach.belowSiblings;
        switch (compound.combinatorToLeft) {
        case Combinator::Descendant:
        case Combinator::Child:
            reach = StyleReach{false, true};
            break;
        case Combinator::NextSibling: {
            const int past = std::min(reach.siblings + 1, +StyleReach::kAll);
            reach = StyleReach{false, false, static_cast<uint8_t>(past), subtree};
            // Whoever comes between the two parts them, whatever its names are.
            pastPlus_.add(reach);
            break;
        }
        case Combinator::SubsequentSibling: {
            reach = StyleReach{false, false, StyleReach::kAll, subtree};
            const CompoundSelector& before = selector.compounds[i - 1];
            beforeTilde_.push_back(NamedCompound{before.tagName, before.id, before.classes, 0, reach});
            break;
        }
        case Combinator::None:
            break;
        }
    }
}

void AncestorNames::add(const dom::Element& element) {
    add(element.tagName());
    if (!element.id().empty()) {
        add(element.id());
    }
    for (const Atom& name : element.classList()) {
        add(name);
    }
}

RuleIndex::Entry RuleIndex::entryFor(const StyleRule& rule) {
    Entry entry{&rule};
    size_t count = 0;
    const auto ask = [&](const Atom& name) {
        if (!name.empty() && count < entry.above.size()) {
            entry.above[count++] = AncestorNames::bitOf(name);
        }
    };
    // The combinator to the right of a compound tells whether it is about an
    // ancestor. One of an earlier sibling is not; what is above that sibling is
    // above the element too.
    const auto forEachAbove = [&](auto&& visit) {
        const std::vector<CompoundSelector>& compounds = rule.selector.compounds;
        for (size_t i = 0; i + 1 < compounds.size(); ++i) {
            const Combinator combinator = compounds[i + 1].combinatorToLeft;
            if (combinator == Combinator::Descendant || combinator == Combinator::Child) {
                visit(compounds[i]);
            }
        }
    };
    // Tags last: every page has a <div> above everything.
    forEachAbove([&](const CompoundSelector& compound) {
        ask(compound.id);
        std::for_each(compound.classes.begin(), compound.classes.end(), ask);
    });
    forEachAbove([&](const CompoundSelector& compound) { ask(compound.tagName); });
    return entry;
}

void RuleIndex::add(const StyleRule& rule) {
    if (rule.selector.empty()) {
        return;
    }
    ++ruleCount_;
    note(rule.selector, StyleReach{true});
    const CompoundSelector& rightmost = rule.selector.rightmost();
    if (!rightmost.id.empty()) {
        byId_[rightmost.id].push_back(entryFor(rule));
        return;
    }
    if (!rightmost.classes.empty()) {
        byClass_[rightmost.classes.front()].push_back(entryFor(rule));
        return;
    }
    if (!rightmost.tagName.empty()) {
        byTag_[rightmost.tagName].push_back(entryFor(rule));
        return;
    }
    universal_.push_back(entryFor(rule));
}

void RuleIndex::clear() {
    byId_.clear();
    byClass_.clear();
    byTag_.clear();
    universal_.clear();
    ruleCount_ = 0;
    classReach_.clear();
    idReach_.clear();
    attributeReach_.clear();
    placements_ = {};
    withStates_.clear();
    beforeTilde_.clear();
    pastPlus_ = {};
}

void RuleIndex::collect(const dom::Element& element, const AncestorNames* above,
                        std::vector<const StyleRule*>& out) const {
    const auto take = [&](const Bucket& bucket) {
        for (const Entry& entry : bucket) {
            if (!above || (above->has(entry.above[0]) && above->has(entry.above[1]) && above->has(entry.above[2]))) {
                out.push_back(entry.rule);
            }
        }
    };
    if (!element.id().empty()) {
        if (const auto it = byId_.find(element.id()); it != byId_.end()) {
            take(it->second);
        }
    }
    for (const Atom& className : element.classList()) {
        if (const auto it = byClass_.find(className); it != byClass_.end()) {
            take(it->second);
        }
    }
    if (const auto it = byTag_.find(element.tagName()); it != byTag_.end()) {
        take(it->second);
    }
    take(universal_);
}

} // namespace xgu::css
