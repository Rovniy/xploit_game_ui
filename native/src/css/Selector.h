#pragma once

#include "core/Atom.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xgu::css {

enum class Combinator : uint8_t {
    None,       // leftmost compound
    Descendant, // "a b"
    Child,      // "a > b"
    NextSibling,     // "a + b"
    SubsequentSibling, // "a ~ b"
};

enum class AttributeMatch : uint8_t {
    Present,    // [attr]
    Exact,      // [attr=value]
    Includes,   // [attr~=value]
    DashMatch,  // [attr|=value]
    Prefix,     // [attr^=value]
    Suffix,     // [attr$=value]
    Substring,  // [attr*=value]
};

struct AttributeSelector {
    Atom name;
    AttributeMatch match = AttributeMatch::Present;
    std::string value;
    bool caseInsensitive = false;
};

enum class PseudoClass : uint8_t {
    Unknown,
    Hover,
    Active,
    Focus,
    FocusWithin,
    FocusVisible,
    Disabled,
    Enabled,
    Checked,
    Required,
    Optional,
    ReadOnly,
    ReadWrite,
    PlaceholderShown,
    FirstChild,
    LastChild,
    OnlyChild,
    FirstOfType,
    LastOfType,
    OnlyOfType,
    NthChild, // these four count with a "2n+1" argument
    NthLastChild,
    NthOfType,
    NthLastOfType,
    Empty,
    Root,
    Not, // these three hold a nested selector list
    Is,
    Where,
};

struct Selector;

struct PseudoSelector {
    PseudoClass kind = PseudoClass::Unknown;
    // The argument of :not(), :is() and :where(); empty otherwise.
    std::vector<Selector> arguments;
    // The argument of :nth-child() and its relatives: the positions an + b.
    int step = 0;
    int offset = 0;
};

// One compound selector: "div#id.a.b[attr]:hover".
struct CompoundSelector {
    Atom tagName;              // empty = any
    bool universal = false;    // "*"
    Atom id;                   // empty = none
    std::vector<Atom> classes;
    std::vector<AttributeSelector> attributes;
    std::vector<PseudoSelector> pseudos;
    // How this compound joins the one to its left.
    Combinator combinatorToLeft = Combinator::None;
};

// ::before and ::after, and the :before and :after of CSS 2. A selector that
// ends in one styles that pseudo-element of the element its compounds match.
enum class PseudoElement : uint8_t { None, Before, After };

// A complex selector, stored left to right; the rightmost compound is last.
struct Selector {
    std::vector<CompoundSelector> compounds;
    uint32_t specificity = 0;
    PseudoElement pseudoElement = PseudoElement::None;

    const CompoundSelector& rightmost() const { return compounds.back(); }
    bool empty() const { return compounds.empty(); }
};

// A comma-separated list ("a, b > c").
struct SelectorList {
    std::vector<Selector> selectors;

    bool empty() const { return selectors.empty(); }
    // Returns nullopt when the text is not a selector the engine understands;
    // `error` then explains why.
    static std::optional<SelectorList> parse(std::string_view text, std::string* error = nullptr);
    // For a query of a script, which may be built from data: an atom lives as long as
    // the process, so a name that nothing has does not get one. A selector with such a
    // name matches nothing and is left out. `namesNothing` says so, because the list
    // must not be used again: an element may have got the name by then.
    static std::optional<SelectorList> parseQuery(std::string_view text, bool& namesNothing, std::string* error);
    // For style sheets: leaves out the selectors it does not understand, and
    // appends for each what it was and what is wrong with it. A browser drops the
    // whole rule, but it knows more selectors than this engine.
    static SelectorList parseForgiving(std::string_view text, std::vector<std::string>& problems);
};

// CSS specificity packed as (ids << 20) | (classes << 10) | types, saturating.
uint32_t computeSpecificity(const Selector& selector);

} // namespace xgu::css
