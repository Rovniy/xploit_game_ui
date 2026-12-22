#pragma once

#include "css/CssValue.h"
#include "css/Properties.h"
#include "css/Animation.h"
#include "css/MediaQuery.h"
#include "css/Selector.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xgu::css {

// Where a declaration came from; decides who wins in the cascade.
enum class Origin : uint8_t { UserAgent = 0, Author = 1, Inline = 2 };

struct Declaration {
    PropertyId property = PropertyId::Invalid;
    CssValue value;
    bool important = false;
    // What the property id cannot say: the name of a custom property, or the
    // shorthand a Raw value belongs to ("margin: var(--gap)" is stored once for
    // every longhand, because only the cascade can tell which one wins).
    Atom name;
};

// Declarations of one rule (or of a style="" attribute), in source order.
using DeclarationBlock = std::vector<Declaration>;

// Where a sheet names a cascade layer. "@layer menu.buttons" is two of them, the
// second in the first. Which layers of which sheets are the same one, and which of
// them wins, only the StyleEngine can tell: it has all sheets.
struct CascadeLayer {
    static constexpr uint32_t kNone = UINT32_MAX;
    std::string name;       // empty when it has none, and then nothing else can add to it
    uint32_t outer = kNone; // the layer it is in, an index into StyleSheet::layers
    // Of the @media it is in, if any: it takes no place in the order of the layers
    // while that does not match.
    std::shared_ptr<const MediaQueryList> media;
    uint32_t order = 0; // among the layers of all sheets, set by the StyleEngine
};

struct StyleRule {
    Selector selector;
    // Shared between the selectors of one rule ("a, b { ... }").
    std::shared_ptr<const DeclarationBlock> declarations;
    uint32_t order = 0; // position in the stylesheet, for the cascade tiebreak
    uint32_t layer = CascadeLayer::kNone; // an index into StyleSheet::layers
    // The order of its layer; set, as `order` is for all sheets, by the StyleEngine.
    uint32_t layerOrder = 0;
    Origin origin = Origin::Author;
    // Of the @media it is in, if any: the rule counts while that matches.
    std::shared_ptr<const MediaQueryList> media;
};

// @font-face. Only files are looked at; local() names a system font, which is
// available without asking for it.
struct FontFaceRule {
    std::string family;
    std::vector<std::string> sources; // url() targets in order of preference
    int weight = 400;
    bool italic = false;
};

// A parsed stylesheet: one flattened rule per selector.
struct StyleSheet {
    std::vector<StyleRule> rules;
    // The @layer rules, in source order; one that is named again is here once.
    std::vector<CascadeLayer> layers;
    // @keyframes blocks, in source order. A later one with the same name wins.
    std::vector<KeyframesRule> keyframes;
    std::vector<FontFaceRule> fontFaces;
    // The media attribute of the <style> or <link> it came from, if any.
    std::shared_ptr<const MediaQueryList> media;
    // Diagnostics collected while parsing (unknown properties, bad values).
    std::vector<std::string> warnings;

    bool empty() const { return rules.empty(); }
};

// Parses a stylesheet. `origin` and `firstOrder` position its rules in the
// cascade; `firstOrder` should continue the numbering of earlier sheets.
// `source` names the sheet in the warnings ("menu.css:12: ...").
StyleSheet parseStyleSheet(std::string_view css, Origin origin = Origin::Author, uint32_t firstOrder = 0,
                           std::string_view source = {});

// Puts what `rewrite` makes of every url() of the sheet in its place: in rules,
// keyframes, custom properties and the sources of @font-face. A sheet from a
// file uses it to make its URLs relative to the file and not to the page.
using UrlRewriter = std::function<std::string(std::string_view url)>;
void rewriteUrls(StyleSheet& sheet, const UrlRewriter& rewrite);

// Parses the contents of a style="" attribute (no selectors, no braces).
DeclarationBlock parseDeclarationBlock(std::string_view text, std::vector<std::string>* warnings = nullptr);

// True for a shorthand the parser can expand ("background", "margin", ...).
// Shorthands have no PropertyId of their own, so callers that gate on
// propertyFromName have to ask this as well.
bool isShorthandName(std::string_view name);
// The longhands a shorthand sets, empty for any other name.
std::vector<PropertyId> longhandsOf(std::string_view shorthand);

// Parses one "name: value" pair, expanding shorthands. Returns false when the
// property is unknown or the value cannot be parsed.
bool parseDeclaration(std::string_view name, std::string_view value, DeclarationBlock& out,
                      std::vector<std::string>* warnings = nullptr);

// --- element.style -------------------------------------------------------------
// `name` is a longhand, a shorthand or a custom property ("--accent").

bool isPropertyName(std::string_view name);
// Sets a property where it already stands, or at the end. False leaves the block
// as it was: the name is unknown or the value is not valid.
bool setDeclaration(DeclarationBlock& block, std::string_view name, std::string_view value,
                    std::vector<std::string>* warnings = nullptr);
// Takes a property out; a shorthand takes out all of its longhands. Returns
// whether there was anything to take out.
bool removeDeclaration(DeclarationBlock& block, std::string_view name);
// The value as text, empty when it is not set. A shorthand has no value of its own.
std::string declarationText(const DeclarationBlock& block, std::string_view name);

// --- var() -----------------------------------------------------------------------

bool containsVariables(std::string_view text);
// Replaces every var() in `text`. `lookup` gives the value of a custom property
// or null. False when a reference has neither a value nor a fallback; `missing`
// then holds its name.
bool substituteVariables(std::string_view text, const std::function<const std::string*(const Atom&)>& lookup,
                         std::string& out, std::string* missing = nullptr);

// Serialises a declaration block back to CSS text (style attribute round trip).
std::string serializeDeclarations(const DeclarationBlock& block);
// Serialises a single value the way getComputedStyle/style.getPropertyValue do.
std::string serializeValue(const CssValue& value);

} // namespace xgu::css
