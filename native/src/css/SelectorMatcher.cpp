#include "css/SelectorMatcher.h"

#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/FormControls.h"
#include "dom/TextControl.h"

#include <algorithm>
#include <cctype>

namespace xgu::css {
namespace {

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool equals(std::string_view a, std::string_view b, bool caseInsensitive) {
    if (a.size() != b.size()) {
        return false;
    }
    if (!caseInsensitive) {
        return a == b;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

bool contains(std::string_view haystack, std::string_view needle, bool caseInsensitive) {
    if (needle.empty()) {
        return false;
    }
    if (!caseInsensitive) {
        return haystack.find(needle) != std::string_view::npos;
    }
    if (needle.size() > haystack.size()) {
        return false;
    }
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        if (equals(haystack.substr(i, needle.size()), needle, true)) {
            return true;
        }
    }
    return false;
}

bool matchesAttribute(const dom::Element& element, const AttributeSelector& selector) {
    const std::string* value = element.getAttribute(selector.name);
    if (!value) {
        return false;
    }
    const std::string_view actual = *value;
    const std::string_view expected = selector.value;
    switch (selector.match) {
    case AttributeMatch::Present:
        return true;
    case AttributeMatch::Exact:
        return equals(actual, expected, selector.caseInsensitive);
    case AttributeMatch::Includes: {
        if (expected.empty()) {
            return false;
        }
        size_t start = 0;
        while (start <= actual.size()) {
            size_t end = actual.find_first_of(" \t\n\r\f", start);
            if (end == std::string_view::npos) {
                end = actual.size();
            }
            if (end > start && equals(actual.substr(start, end - start), expected, selector.caseInsensitive)) {
                return true;
            }
            start = end + 1;
        }
        return false;
    }
    case AttributeMatch::DashMatch:
        if (equals(actual, expected, selector.caseInsensitive)) {
            return true;
        }
        return actual.size() > expected.size() && actual[expected.size()] == '-' &&
               equals(actual.substr(0, expected.size()), expected, selector.caseInsensitive);
    case AttributeMatch::Prefix:
        return !expected.empty() && actual.size() >= expected.size() &&
               equals(actual.substr(0, expected.size()), expected, selector.caseInsensitive);
    case AttributeMatch::Suffix:
        return !expected.empty() && actual.size() >= expected.size() &&
               equals(actual.substr(actual.size() - expected.size()), expected, selector.caseInsensitive);
    case AttributeMatch::Substring:
        return contains(actual, expected, selector.caseInsensitive);
    }
    return false;
}

int walkToPosition(const dom::Element& element, bool fromEnd, bool sameType) {
    int position = 1;
    const dom::Element* sibling = &element;
    while ((sibling = fromEnd ? sibling->nextElementSibling() : sibling->previousElementSibling()) != nullptr) {
        if (!sameType || sibling->tagName() == element.tagName()) {
            ++position;
        }
    }
    return position;
}

// True when `position` is one of step * n + offset for n = 0, 1, 2, ...
bool isInSeries(int position, int step, int offset) {
    const int distance = position - offset;
    return step == 0 ? distance == 0 : distance / step >= 0 && distance % step == 0;
}

bool hasElementChildOrText(const dom::Element& element) {
    for (size_t i = 0; i < element.childCount(); ++i) {
        const dom::Node* child = element.childAt(i);
        if (child->isElement()) {
            return true;
        }
        if (child->isText() && !static_cast<const dom::CharacterData*>(child)->data().empty()) {
            return true;
        }
    }
    return false;
}

const Atom& disabledAttribute() {
    static const Atom atom("disabled");
    return atom;
}

const Atom& checkedAttribute() {
    static const Atom atom("checked");
    return atom;
}

const Atom& requiredAttribute() {
    static const Atom atom("required");
    return atom;
}

// Null for what is no <input> or <textarea>. The editing state is made when it is
// first asked for, which changes nothing about the element.
const dom::TextControl* textControlOf(const dom::Element& element) {
    return element.isTextControl() ? &const_cast<dom::Element&>(element).ensureTextControl() : nullptr;
}

} // namespace

int SelectorMatcher::positionOf(const dom::Element& element, bool fromEnd, bool sameType) const {
    const dom::Node& parent = *element.parentNode();
    // Below this a walk is no slower than looking the parent up.
    constexpr size_t kFewChildren = 16;
    if (parent.childCount() < kFewChildren || !element.document()) {
        return walkToPosition(element, fromEnd, sameType);
    }
    if (!places_) {
        places_ = std::make_unique<Places>();
    }
    if (const uint64_t version = element.document()->treeVersion(); places_->treeVersion != version) {
        places_->treeVersion = version;
        places_->children.clear();
    }
    const auto [found, first] = places_->children.try_emplace(&parent);
    if (first) {
        // Asked once, as by matches() from a script, a walk costs less.
        return walkToPosition(element, fromEnd, sameType);
    }
    std::vector<Place>& children = found->second;
    if (children.empty()) {
        children.resize(parent.childCount());
        std::unordered_map<Atom, int> ofType;
        int count = 0;
        const auto forEachElement = [&](auto&& visit) {
            for (size_t i = 0; i < children.size(); ++i) {
                if (const dom::Node* child = parent.childAt(i); child->isElement()) {
                    visit(children[i], ofType[static_cast<const dom::Element*>(child)->tagName()]);
                }
            }
        };
        forEachElement([&](Place& place, int& sameTag) {
            place.fromStart = ++count;
            place.fromStartOfType = ++sameTag;
        });
        forEachElement([&](Place& place, int& sameTag) {
            place.fromEnd = count - place.fromStart + 1;
            place.fromEndOfType = sameTag - place.fromStartOfType + 1;
        });
    }
    const Place& place = children[element.indexInParent()];
    if (sameType) {
        return fromEnd ? place.fromEndOfType : place.fromStartOfType;
    }
    return fromEnd ? place.fromEnd : place.fromStart;
}

bool SelectorMatcher::matchesPseudo(const dom::Element& element, const PseudoSelector& pseudo) const {
    switch (pseudo.kind) {
    case PseudoClass::Hover:
        return state_ && state_->isHovered(element);
    case PseudoClass::Active:
        return state_ && state_->isActive(element);
    case PseudoClass::Focus:
        return state_ && state_->isFocused(element);
    case PseudoClass::FocusWithin:
        return state_ && state_->isFocusWithin(element);
    case PseudoClass::FocusVisible:
        return state_ && state_->isFocusVisible(element);
    case PseudoClass::Disabled:
        return dom::canBeDisabled(element) && element.hasAttribute(disabledAttribute());
    case PseudoClass::Enabled:
        return dom::canBeDisabled(element) && !element.hasAttribute(disabledAttribute());
    case PseudoClass::Checked:
        return element.hasAttribute(checkedAttribute());
    case PseudoClass::Required:
        return dom::canBeRequired(element) && element.hasAttribute(requiredAttribute());
    case PseudoClass::Optional:
        return dom::canBeRequired(element) && !element.hasAttribute(requiredAttribute());
    case PseudoClass::ReadOnly:
    case PseudoClass::ReadWrite: {
        const dom::TextControl* control = textControlOf(element);
        return (control && control->isEditable()) == (pseudo.kind == PseudoClass::ReadWrite);
    }
    case PseudoClass::PlaceholderShown: {
        const dom::TextControl* control = textControlOf(element);
        return control && control->showingPlaceholder();
    }
    // The root element has no siblings to be counted among.
    case PseudoClass::FirstChild:
        return element.parentElement() && !element.previousElementSibling();
    case PseudoClass::LastChild:
        return element.parentElement() && !element.nextElementSibling();
    case PseudoClass::OnlyChild:
        return element.parentElement() && !element.previousElementSibling() && !element.nextElementSibling();
    case PseudoClass::FirstOfType:
        return element.parentElement() && positionOf(element, false, true) == 1;
    case PseudoClass::LastOfType:
        return element.parentElement() && positionOf(element, true, true) == 1;
    case PseudoClass::OnlyOfType:
        return element.parentElement() && positionOf(element, false, true) == 1 && positionOf(element, true, true) == 1;
    case PseudoClass::NthChild:
        return element.parentElement() && isInSeries(positionOf(element, false, false), pseudo.step, pseudo.offset);
    case PseudoClass::NthLastChild:
        return element.parentElement() && isInSeries(positionOf(element, true, false), pseudo.step, pseudo.offset);
    case PseudoClass::NthOfType:
        return element.parentElement() && isInSeries(positionOf(element, false, true), pseudo.step, pseudo.offset);
    case PseudoClass::NthLastOfType:
        return element.parentElement() && isInSeries(positionOf(element, true, true), pseudo.step, pseudo.offset);
    case PseudoClass::Empty:
        return !hasElementChildOrText(element);
    case PseudoClass::Root:
        return element.document() && element.document()->documentElement() == &element;
    case PseudoClass::Not:
        for (const Selector& inner : pseudo.arguments) {
            if (matches(element, inner)) {
                return false;
            }
        }
        return true;
    case PseudoClass::Is:
    case PseudoClass::Where:
        for (const Selector& inner : pseudo.arguments) {
            if (matches(element, inner)) {
                return true;
            }
        }
        return false;
    case PseudoClass::Unknown:
        break;
    }
    return false;
}

bool SelectorMatcher::matchesCompound(const dom::Element& element, const CompoundSelector& compound) const {
    if (!compound.tagName.empty() && element.tagName() != compound.tagName) {
        return false;
    }
    if (!compound.id.empty() && element.id() != compound.id) {
        return false;
    }
    for (const Atom& className : compound.classes) {
        if (!element.hasClass(className)) {
            return false;
        }
    }
    for (const AttributeSelector& attribute : compound.attributes) {
        if (!matchesAttribute(element, attribute)) {
            return false;
        }
    }
    for (const PseudoSelector& pseudo : compound.pseudos) {
        if (!matchesPseudo(element, pseudo)) {
            return false;
        }
    }
    return true;
}

SelectorMatcher::Result SelectorMatcher::matchesFrom(const dom::Element& element, const Selector& selector,
                                                     size_t compoundIndex) const {
    if (!matchesCompound(element, selector.compounds[compoundIndex])) {
        return Result::FailsHere;
    }
    if (compoundIndex == 0) {
        return Result::Matches;
    }
    const Combinator combinator = selector.compounds[compoundIndex].combinatorToLeft;
    const size_t next = compoundIndex - 1;
    switch (combinator) {
    case Combinator::Descendant:
        for (dom::Element* ancestor = element.parentElement(); ancestor; ancestor = ancestor->parentElement()) {
            const Result result = matchesFrom(*ancestor, selector, next);
            if (result == Result::Matches || result == Result::FailsForAncestors) {
                return result;
            }
        }
        // The ancestors of any ancestor are among those tried.
        return Result::FailsForAncestors;
    case Combinator::Child: {
        dom::Element* parent = element.parentElement();
        if (!parent) {
            return Result::FailsForAncestors;
        }
        const Result result = matchesFrom(*parent, selector, next);
        // The siblings have the same parent.
        return result == Result::FailsHere ? Result::FailsForSiblings : result;
    }
    case Combinator::NextSibling: {
        dom::Element* previous = element.previousElementSibling();
        return previous ? matchesFrom(*previous, selector, next) : Result::FailsForSiblings;
    }
    case Combinator::SubsequentSibling:
        for (dom::Element* sibling = element.previousElementSibling(); sibling;
             sibling = sibling->previousElementSibling()) {
            const Result result = matchesFrom(*sibling, selector, next);
            if (result != Result::FailsHere) {
                return result;
            }
        }
        // The siblings before any sibling are among those tried.
        return Result::FailsForSiblings;
    case Combinator::None:
        return Result::Matches;
    }
    return Result::FailsHere;
}

bool SelectorMatcher::matches(const dom::Element& element, const Selector& selector) const {
    return selector.pseudoElement == PseudoElement::None && matchesOriginatingElement(element, selector);
}

bool SelectorMatcher::matchesOriginatingElement(const dom::Element& element, const Selector& selector) const {
    if (selector.empty()) {
        return false;
    }
    return matchesFrom(element, selector, selector.compounds.size() - 1) == Result::Matches;
}

bool SelectorMatcher::matches(const dom::Element& element, const SelectorList& list) const {
    for (const Selector& selector : list.selectors) {
        if (matches(element, selector)) {
            return true;
        }
    }
    return false;
}

dom::Element* SelectorMatcher::queryFirst(dom::Node& root, const SelectorList& list) const {
    if (list.empty()) {
        return nullptr;
    }
    for (dom::Node* node = dom::nextInTreeOrder(&root, &root); node; node = dom::nextInTreeOrder(node, &root)) {
        if (node->isElement() && matches(static_cast<dom::Element&>(*node), list)) {
            return static_cast<dom::Element*>(node);
        }
    }
    return nullptr;
}

std::vector<dom::Element*> SelectorMatcher::queryAll(dom::Node& root, const SelectorList& list) const {
    std::vector<dom::Element*> result;
    if (list.empty()) {
        return result;
    }
    for (dom::Node* node = dom::nextInTreeOrder(&root, &root); node; node = dom::nextInTreeOrder(node, &root)) {
        if (node->isElement() && matches(static_cast<dom::Element&>(*node), list)) {
            result.push_back(static_cast<dom::Element*>(node));
        }
    }
    return result;
}

} // namespace xgu::css
