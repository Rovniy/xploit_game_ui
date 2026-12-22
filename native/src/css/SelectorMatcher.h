#pragma once

#include "css/Selector.h"

#include <memory>
#include <unordered_map>
#include <vector>

namespace xgu::dom {
class Element;
class Node;
} // namespace xgu::dom

namespace xgu::css {

// Element state the pseudo-classes test. The input router owns these flags from
// Stage 6; until then they are all false.
struct ElementStateProvider {
    virtual ~ElementStateProvider() = default;
    virtual bool isHovered(const dom::Element&) const { return false; }
    virtual bool isActive(const dom::Element&) const { return false; }
    virtual bool isFocused(const dom::Element&) const { return false; }
    virtual bool isFocusWithin(const dom::Element&) const { return false; }
    virtual bool isFocusVisible(const dom::Element&) const { return false; }
};

class SelectorMatcher {
public:
    explicit SelectorMatcher(const ElementStateProvider* state = nullptr) : state_(state) {}

    // For a matcher that is kept while what knows about :hover comes and goes.
    void setState(const ElementStateProvider* state) { state_ = state; }

    // An element never matches a selector that ends in a pseudo-element, as in
    // querySelector and matches().
    bool matches(const dom::Element& element, const Selector& selector) const;
    bool matches(const dom::Element& element, const SelectorList& list) const;
    // Whether the compounds match the element, whatever pseudo-element ends the
    // selector: the cascade of ::before and ::after asks this of their element.
    bool matchesOriginatingElement(const dom::Element& element, const Selector& selector) const;

    // Elements of `root`'s subtree (excluding `root` itself for querySelector
    // semantics on a document, including descendants only) in tree order.
    dom::Element* queryFirst(dom::Node& root, const SelectorList& list) const;
    std::vector<dom::Element*> queryAll(dom::Node& root, const SelectorList& list) const;

private:
    // Position of the element among its siblings, counted from the start or from the
    // end, all of them or only those with the same tag. 1-based.
    int positionOf(const dom::Element& element, bool fromEnd, bool sameType) const;
    bool matchesCompound(const dom::Element& element, const CompoundSelector& compound) const;
    bool matchesPseudo(const dom::Element& element, const PseudoSelector& pseudo) const;

    // A failure says who else needs no trying. Without it every element that fits
    // `div` in `.x div div div b` starts the search for `.x` again, which takes
    // the depth of the tree to the power of the number of compounds.
    enum class Result : uint8_t {
        Matches,
        FailsHere,         // another sibling or ancestor in its place may match
        FailsForSiblings,  // no sibling before it can match, an ancestor may
        FailsForAncestors, // neither a sibling before it nor an ancestor can
    };
    // Walks the complex selector right to left starting at `compoundIndex`.
    Result matchesFrom(const dom::Element& element, const Selector& selector, size_t compoundIndex) const;

    const ElementStateProvider* state_ = nullptr;

    // The places of all children of a parent, counted in one go. Walking to each
    // of them made `.row:nth-child(even)` cost the square of the number of rows.
    struct Place {
        int fromStart = 0;
        int fromEnd = 0;
        int fromStartOfType = 0;
        int fromEndOfType = 0;
    };
    struct Places {
        uint64_t treeVersion = 0; // of the document, when they were counted
        std::unordered_map<const dom::Node*, std::vector<Place>> children;
    };
    mutable std::unique_ptr<Places> places_;
};

} // namespace xgu::css
