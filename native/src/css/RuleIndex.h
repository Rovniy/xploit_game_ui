#pragma once

#include "css/StyleSheet.h"
#include "dom/Document.h"

#include <array>
#include <unordered_map>
#include <vector>

namespace xgu::css {

// Whom a change of one element can restyle.
struct StyleReach {
    static constexpr uint8_t kAll = 255;

    bool self = false;
    bool below = false;         // everything below it, and itself
    uint8_t siblings = 0;       // how many of the siblings after it
    bool belowSiblings = false; // and what is below those

    bool any() const { return self || below || siblings != 0; }
    void add(const StyleReach& other);
};

// What can change about the place of an element among its siblings, or about its
// having children at all.
enum class Placement : uint8_t {
    First,       // :first-child and :only-child
    Last,        // :last-child and :only-child
    FirstOfType, // the first with its tag, also for :only-of-type
    LastOfType,
    FromStart, // :nth-child(): everything before counts
    FromEnd,   // :nth-last-child(): everything after does
    Empty,
    Count,
};

// The tags, ids and classes of all ancestors of an element, folded into a few
// bits. It can say yes to a name none of them has, never no to one that is there.
class AncestorNames {
public:
    // Bit 0 is always set, for a rule that asks for fewer names than it can hold.
    static uint16_t bitOf(const Atom& name) { return static_cast<uint16_t>(1 + name.hash() % (kBits - 1)); }

    void add(const dom::Element& element);
    bool has(uint16_t bit) const { return (words_[bit / 64] >> (bit % 64) & 1) != 0; }

private:
    void add(const Atom& name) {
        const uint16_t bit = bitOf(name);
        words_[bit / 64] |= uint64_t{1} << (bit % 64);
    }

    // A page nested 20 deep with three names on each level sets 60 of them.
    static constexpr size_t kBits = 1024;
    std::array<uint64_t, kBits / 64> words_{1};
};

// Buckets the rules of all active stylesheets by the rightmost compound so a
// candidate lookup touches a handful of rules instead of all of them.
class RuleIndex {
public:
    void add(const StyleRule& rule);
    void clear();

    // Appends the rules that could match `element` (still needs full matching).
    // With the names above it, not those that ask for an ancestor there is not:
    // most of a game's stylesheet is about the other screens (".shop .item").
    void collect(const dom::Element& element, const AncestorNames* above, std::vector<const StyleRule*>& out) const;

    size_t ruleCount() const { return ruleCount_; }

    // What the selectors look at says whom a change can restyle: a name on the
    // element they style (".item.on") that element alone, one on an ancestor
    // (".open .item") all below it, one on a sibling as many of those after it as
    // there are "+" (".on + .label"), or all of them for a "~". Answered without
    // matching a single selector.
    StyleReach reachOf(const dom::Element& element, const dom::AttributeChange& change) const;
    // Pressing a button makes everything around it :active too, so this looks at
    // what else the compound asks of the element: any rule with ":active" would
    // restyle the page otherwise.
    StyleReach reachOf(const dom::Element& element, uint8_t changedStates) const;
    StyleReach reachOf(Placement change) const { return placements_[static_cast<size_t>(change)]; }
    // For an element that came or went: only `siblings` is set, and counts from the
    // one after its place.
    StyleReach reachPast(const dom::Element& cameOrWent) const;

private:
    // A compound as far as names go, and whom it decides about.
    struct NamedCompound {
        Atom tagName;
        Atom id;
        std::vector<Atom> classes;
        uint8_t states = 0;
        StyleReach reach;

        bool canMatch(const dom::Element& element) const;
    };
    // `reach` is that of the compound, or of the last one of the selector.
    void note(const Selector& selector, StyleReach reach);
    void note(const CompoundSelector& compound, const StyleReach& reach);

    struct Entry {
        const StyleRule* rule = nullptr;
        // Names some ancestor must have, as bits of AncestorNames.
        std::array<uint16_t, 3> above{};
    };
    using Bucket = std::vector<Entry>;
    static Entry entryFor(const StyleRule& rule);

    std::unordered_map<Atom, Bucket> byId_;
    std::unordered_map<Atom, Bucket> byClass_;
    std::unordered_map<Atom, Bucket> byTag_;
    Bucket universal_;
    size_t ruleCount_ = 0;
    std::unordered_map<Atom, StyleReach> classReach_;
    std::unordered_map<Atom, StyleReach> idReach_;
    std::unordered_map<Atom, StyleReach> attributeReach_;
    std::array<StyleReach, static_cast<size_t>(Placement::Count)> placements_{};
    std::vector<NamedCompound> withStates_;
    std::vector<NamedCompound> beforeTilde_;
    StyleReach pastPlus_;
};

} // namespace xgu::css
