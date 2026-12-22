#pragma once

#include "css/ComputedStyle.h"
#include "css/SelectorMatcher.h"
#include "css/Animator.h"
#include "css/StyleSheet.h"
#include "dom/Document.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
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

// Owns the stylesheets of one document and resolves computed styles.
//
// Runtime thread only. Attaches itself as the document's MutationSink so tree
// and attribute changes invalidate the right subtrees.
class StyleEngine final : public dom::MutationSink {
public:
    explicit StyleEngine(dom::Document& document);
    ~StyleEngine() override;

    // Replaces the author stylesheets with the ones found in the document
    // (<style> elements and <link rel=stylesheet>), reading files through the
    // document's asset loader. A page that adds, removes or edits one later does
    // not need it: the next recalcStyles() notices.
    void reloadStyleSheets();

    // Adds an author stylesheet directly (tests, C# API). It comes after the
    // document's own and survives reloadStyleSheets().
    void addStyleSheet(std::string_view css, Origin origin = Origin::Author);
    void clearAuthorStyleSheets();

    // Recomputes styles for every element whose subtree is marked dirty.
    // `viewport` is in CSS pixels and resolves vw/vh; `timeSeconds` drives
    // transitions and animations. The size and the pixel ratio are what @media
    // asks about.
    void recalcStyles(float viewportWidth, float viewportHeight, double timeSeconds = 0.0,
                      float devicePixelRatio = 1.0f);

    // True when a transition or an animation is still moving, so the next frame
    // has to restyle even if nothing else changed.
    bool hasRunningAnimations() const { return animator_.hasRunning(); }
    // The transitions and animations that ended, and the animations that began, in
    // the last recalcStyles(). Take them before the next one: what nobody wants is
    // dropped there.
    std::vector<AnimationEvent> takeAnimationEvents() { return animator_.takeEvents(); }
    // Forces a full recalculation on the next recalcStyles().
    void invalidateAll();

    const ComputedStyle* styleFor(const dom::Element& element) const;
    const std::vector<std::string>& warnings() const { return warnings_; }
    size_t ruleCount() const { return index_.ruleCount(); }

    // dom::MutationSink
    void onNodeInserted(dom::Node& node) override;
    void onNodeRemoved(dom::Node& node, dom::Node& formerParent, dom::Node* formerNext) override;
    void onAttributeChanged(dom::Element& element, const dom::AttributeChange& change) override;
    void onStateChanged(dom::Element& element, uint8_t changed) override;
    void onTextChanged(dom::CharacterData& node) override;
    RefPtr<ComputedStyle> styleOnDemand(dom::Element& element) override;

private:
    StyleSheet parseSheet(std::string_view css, Origin origin, std::string_view source);
    void warn(const std::string& message);
    // Rules or keyframes are not what they were: everything has to be restyled.
    void sheetsChanged();
    void collectDocumentSheets();
    // Whether the sheet of a <style> or <link> counts: it is not disabled.
    bool sheetEnabled(const dom::Element& element) const;
    // What its media attribute says, null when it has none.
    std::shared_ptr<const MediaQueryList> sheetMedia(const dom::Element& element);
    // Whether a media query list matches the view; a null one always does. The
    // answer is kept, so that a resize can tell what changed.
    bool mediaMatches(const std::shared_ptr<const MediaQueryList>& media);
    void loadFontFaces(const StyleSheet& sheet);
    // The text of `node`, or the node itself, changed inside a <style>.
    void styleTextChanged(const dom::Node& node);
    void documentSheetsChanged();
    void rebuildIndex();
    // Finds out which layers of the sheets are one, and gives them their order.
    void orderLayers();
    // Of a rule in `layer`, an index into the layers of its sheet.
    static uint32_t layerOrderOf(const StyleSheet& sheet, uint32_t layer);
    // How much of an element its parent asks to be recomputed.
    enum class Recalc : uint8_t {
        IfDirty, // only what carries a dirty flag
        Self,    // an inherited value changed above
        Subtree, // a selector or a unit everything below may depend on changed
    };
    void recalcSubtree(dom::Element& element, const ComputedStyle& parentStyle, Recalc recalc);
    void restyle(dom::Element& element, const StyleReach& reach);
    // `first` and those after it, `count` in all.
    void restyleFrom(dom::Element* first, uint8_t count, bool below);
    // `from` and all its siblings after it, or before it.
    void restyleSide(dom::Element* from, bool after, bool below);
    // Marks what `moved`, which came or went between these two, means for them and
    // the others around it.
    void placesChanged(const dom::Element& moved, dom::Element* previous, dom::Element* next);
    // Marks what depends on whether `parent` is :empty.
    void contentChanged(dom::Node& parent);
    // Drops the styles and the running animations below an element that stopped
    // being displayed.
    void dropStylesBelow(dom::Element& element);
    // With `pseudo`, the style of that pseudo-element of `element`, whose own
    // style `parentStyle` then is.
    RefPtr<ComputedStyle> computeStyle(dom::Element& element, const ComputedStyle& parentStyle,
                                      const DeclarationBlock* extra = nullptr,
                                      PseudoElement pseudo = PseudoElement::None);
    // Marks what going from one style of an element to the next invalidates.
    // True when the children have to compute theirs again.
    bool noteStyleChange(dom::Element& element, const ComputedStyle& previous, const ComputedStyle& next);
    // Styles the ::before and ::after of an element. When its cascade ran again,
    // `withContent` has the bits of those a rule gives content. Otherwise those that
    // show are the ones that have it, and of them the dirty ones are styled, or all
    // when `inherited` says that a value they take from the element changed.
    void recalcPseudoElements(dom::Element& element, std::optional<uint8_t> withContent, bool inherited);
    void hidePseudoElement(dom::Element& element, dom::Element* pseudo);
    void dropPseudoElements(dom::Element& element);

    // What a cascade contains, so that a page without custom properties does
    // not look for them twice.
    struct CascadeContents {
        bool custom = false;    // declarations of custom properties
        bool variables = false; // values with var() in them
    };
    // Fills cascade_ with the declarations that apply to the element, the
    // strongest last. `extra` goes on top of the style attribute.
    // With `pseudo`, the rules of that pseudo-element of the element.
    CascadeContents collectCascade(const dom::Element& element, const DeclarationBlock* extra, PseudoElement pseudo);
    // Puts the values of the custom properties in place of every var().
    void substituteCascade(const ComputedStyle& style, std::vector<std::shared_ptr<const DeclarationBlock>>& storage);
    // What a declaration is once its variables are written out. Elements that share
    // a rule nearly always share the values too, so the result is kept.
    struct Substituted {
        std::shared_ptr<const DeclarationBlock> block;
        std::string problem; // why it could not be parsed, if so
    };
    const Substituted& parseSubstituted(std::string_view name, const std::string& text);

    struct Match {
        // Of its layer: 0 for the user agent, and kUnlayered for a rule of the author
        // outside any.
        uint32_t layer = 0;
        uint64_t key = 0; // specificity, order
        const StyleRule* rule = nullptr;
    };
    static constexpr uint32_t kUnlayered = UINT32_MAX;

    dom::Document& document_;
    StyleSheet userAgentSheet_;
    std::vector<StyleSheet> documentSheets_;
    // What each of them was made from, so that it can stay when others change.
    std::vector<std::string> documentSheetKeys_;
    std::unordered_set<std::string> reportedMedia_; // so that each is logged once
    MediaEnvironment media_;
    // Every media query list the rules and keyframes in force were chosen by,
    // with its answer then.
    std::vector<std::pair<std::shared_ptr<const MediaQueryList>, bool>> mediaResults_;
    std::vector<StyleSheet> addedSheets_;
    RuleIndex index_;
    SelectorMatcher matcher_;
    // One for every level recalcSubtree() is in, with the names above it. Empty
    // when a single element is styled: collecting them would cost more than it saves.
    std::vector<AncestorNames> above_;
    Animator animator_;
    std::vector<std::string> warnings_;
    std::unordered_map<std::string, Substituted> substituted_; // by "name:value"
    std::unordered_set<std::string> reportedVariables_; // so that each is logged once
    std::unordered_set<std::string> loadedFonts_; // so that editing a <style> does not read the files again
    LengthContext lengthContext_;
    // Where the last restyleSide() began: since the last recalcStyles(), all siblings
    // on that side of it are marked. A list that is emptied from the front, or filled
    // there, marks each of them once and not once for every change.
    struct MarkedSide {
        RefPtr<dom::Element> from;
        bool below = false;
    };
    MarkedSide markedAfter_;
    MarkedSide markedBefore_;
    // Scratch space of computeStyle(), kept so that a restyle does not allocate.
    std::vector<const StyleRule*> candidates_;
    std::vector<Match> matches_;
    std::vector<const Declaration*> cascade_;
    DeclarationBlock attributes_; // what the attributes of the element stand for
    bool documentSheetsDirty_ = false;
    bool indexDirty_ = true;
    bool forceFullRecalc_ = true;
    // Some element takes a property that does not normally inherit from its
    // parent with an explicit `inherit`.
    bool explicitInherit_ = false;
    // The pseudo-elements of the element of the last cascade that a rule gives
    // content, as bits 1 << PseudoElement. Only those get a style of their own.
    uint8_t pseudoContent_ = 0;
    // Style, layout and paint call themselves for every level, and a script can
    // nest without end. Deeper elements count as hidden, so all three stop there.
    static constexpr unsigned kMaxDepth = 1024;
    unsigned depth_ = 0; // of the element recalcSubtree() is at
    bool reportedDepth_ = false;
};

// The built-in user-agent stylesheet (game-UI flavoured defaults).
std::string_view userAgentStyleSheet();

} // namespace xgu::css
