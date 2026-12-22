// The parser of style sheets and declarations: rules, at-rules, "name: value".
//
// Deliberately not a full CSS parser (see docs/css-support.md): unknown
// properties, at-rules and unsupported values are dropped with a warning
// instead of being preserved.

#include "css/StyleSheet.h"

#include "css/PropertyValues.h"
#include "css/Shorthands.h"
#include "css/SupportsCondition.h"
#include "css/ValueParser.h"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <utility>

namespace xgu::css {
namespace {

std::string trim(std::string_view text) {
    const size_t first = text.find_first_not_of(" \t\r\n\f");
    if (first == std::string_view::npos) {
        return {};
    }
    const size_t last = text.find_last_not_of(" \t\r\n\f");
    return std::string(text.substr(first, last - first + 1));
}

void addWarning(std::vector<std::string>* warnings, std::string message) {
    if (warnings && warnings->size() < 64) {
        warnings->push_back(std::move(message));
    }
}

// Adds warnings that say which line of which sheet they are about.
struct Reporter {
    std::vector<std::string>* warnings = nullptr;
    std::string_view text; // the whole sheet, empty for an inline style
    std::string_view source;

    void add(const char* at, const std::string& message) const {
        if (text.empty()) {
            addWarning(warnings, message);
            return;
        }
        const std::string line = std::to_string(1 + std::count(text.data(), at, '\n'));
        addWarning(warnings, (source.empty() ? "line " : std::string(source) + ":") + line + ": " + message);
    }
};

// Index after the string that starts at text[at]. An unterminated string ends
// with its line, as CSS has it, so a stray quote cannot swallow the whole sheet.
size_t skipString(std::string_view text, size_t at) {
    const char quote = text[at];
    for (size_t i = at + 1; i < text.size(); ++i) {
        if (text[i] == '\\') {
            ++i;
        } else if (text[i] == quote) {
            return i + 1;
        } else if (text[i] == '\n') {
            return i;
        }
    }
    return text.size();
}

bool isQuote(char c) { return c == '"' || c == '\''; }

// The first of `stops` from `from` on that is not inside a string, nor, unless
// `insideParentheses`, inside parentheses. text.size() when there is none.
size_t findOutside(std::string_view text, std::string_view stops, size_t from, bool insideParentheses = false) {
    int depth = 0;
    for (size_t i = from; i < text.size();) {
        const char c = text[i];
        if (c == '\\') {
            i += 2; // whatever it is, it means nothing here
            continue;
        }
        if (isQuote(c)) {
            i = skipString(text, i);
            continue;
        }
        if (depth == 0 && stops.find(c) != std::string_view::npos) {
            return i;
        }
        if (!insideParentheses && c == '(') {
            ++depth;
        } else if (c == ')') {
            depth = std::max(0, depth - 1);
        }
        ++i;
    }
    return text.size();
}

// Whether text that is kept as it was written can be put back into a declaration
// without running into what comes after it: nothing is left open in it, and it
// has no semicolon or braces of its own. The comments are already out.
bool isSelfContained(std::string_view text) {
    constexpr size_t kMaxNesting = 64;
    std::string open;
    char quote = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\') {
            if (++i == text.size()) {
                return false;
            }
        } else if (quote != 0) {
            if (c == '\n') {
                return false;
            }
            quote = c == quote ? '\0' : quote;
        } else if (isQuote(c)) {
            quote = c;
        } else if (c == '(' || c == '[') {
            open.push_back(c == '(' ? ')' : ']');
            if (open.size() > kMaxNesting) {
                return false;
            }
        } else if (c == ')' || c == ']') {
            if (open.empty() || open.back() != c) {
                return false;
            }
            open.pop_back();
        } else if (c == '{' || c == '}' || (c == ';' && open.empty())) {
            return false;
        }
    }
    return quote == 0 && open.empty();
}

// Index of the '}' that closes the block whose contents start at `from`.
size_t findBlockEnd(std::string_view text, size_t from) {
    int depth = 1;
    for (size_t i = from; i < text.size();) {
        i = findOutside(text, "{}", i, true);
        if (i < text.size() && (depth += text[i] == '{' ? 1 : -1) == 0) {
            return i;
        }
        ++i;
    }
    return text.size();
}

// Whether the two parts of a text would run into one token without the comment that
// stood between them: "10px" and "20px", "and" and "(", "1" and ".5". The two of
// ".menu" and ".open" would not, and there a space would mean something else.
bool wouldJoin(std::string_view before, char next) {
    const auto inName = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || static_cast<unsigned char>(c) >= 0x80;
    };
    if (before.empty() || !inName(before.back())) {
        return false;
    }
    if (next != '.') {
        return inName(next) || next == '(' || next == '%' || next == '\\';
    }
    size_t start = before.size();
    while (start > 0 && inName(before[start - 1])) {
        --start;
    }
    return before[start] >= '0' && before[start] <= '9';
}

// Removes /* ... */ but leaves anything inside a string alone. Rules and
// declarations are split textually, so a comment has to go before that. Its line
// breaks stay, because the warnings count them, but at the next place where white
// space means nothing or is there already.
std::string stripComments(std::string_view text) {
    const auto takesSpace = [](char c) { return std::string_view(" \t\r\n\f{};").find(c) != std::string_view::npos; };
    std::string result;
    result.reserve(text.size());
    size_t lineBreaks = 0;
    for (size_t i = 0; i < text.size();) {
        if (lineBreaks != 0 && (takesSpace(text[i]) || result.empty() || takesSpace(result.back()))) {
            result.append(std::exchange(lineBreaks, 0), '\n');
        }
        if (isQuote(text[i])) {
            const size_t end = skipString(text, i);
            result.append(text.substr(i, end - i));
            i = end;
        } else if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            const size_t close = text.find("*/", i + 2);
            const size_t end = close == std::string_view::npos ? text.size() : close + 2;
            const std::string_view comment = text.substr(i, end - i);
            lineBreaks += static_cast<size_t>(std::count(comment.begin(), comment.end(), '\n'));
            if (end < text.size() && wouldJoin(result, text[end])) {
                result.push_back(' ');
            }
            i = end;
        } else {
            result.push_back(text[i]);
            ++i;
        }
    }
    return result;
}

// Calls `visit(name, value, start)` for every "name: value;" of `text`, which
// has no comments left in it.
template <typename Visitor>
void forEachDeclaration(std::string_view text, const Reporter& report, Visitor visit) {
    size_t position = 0;
    while (position < text.size()) {
        position = text.find_first_not_of(" \t\r\n\f;", position);
        if (position == std::string_view::npos) {
            return;
        }
        size_t end = findOutside(text, ";{", position);
        const std::string_view declaration = text.substr(position, end - position);
        position = end + 1;
        if (end < text.size() && text[end] == '{') {
            report.add(declaration.data(), "nested rule ignored: " + trim(declaration));
            position = findBlockEnd(text, end + 1) + 1;
            continue;
        }
        const size_t colon = declaration.find(':');
        if (colon == std::string_view::npos) {
            report.add(declaration.data(), "declaration without ':' ignored: " + trim(declaration));
            continue;
        }
        visit(declaration.substr(0, colon), declaration.substr(colon + 1), declaration.data());
    }
}

void parseDeclarationList(std::string_view text, DeclarationBlock& out, const Reporter& report) {
    forEachDeclaration(text, report, [&](std::string_view name, std::string_view value, const char* start) {
        std::vector<std::string> problems;
        parseDeclaration(name, value, out, &problems);
        for (const std::string& problem : problems) {
            report.add(start, problem);
        }
    });
}

bool isCustomName(std::string_view name) { return name.size() > 2 && name.substr(0, 2) == "--"; }

// Drops what the identifiers looked like in the source: past this point only
// the lowercased keyword means something.
void clearSourceText(CssValue& value) {
    if (value.isKeyword() || value.isColor()) {
        value.text.clear();
    }
    for (CssValue& item : value.items) {
        clearSourceText(item);
    }
}

// Index of the next "var(" that is not part of a longer name or of a string.
size_t findVariable(std::string_view text, size_t from) {
    for (size_t i = from; i < text.size();) {
        if (isQuote(text[i])) {
            i = skipString(text, i);
            continue;
        }
        if (text[i] != 'v' && text[i] != 'V') {
            ++i;
            continue;
        }
        const bool startsWord = i == 0 || !(std::isalnum(static_cast<unsigned char>(text[i - 1])) ||
                                            text[i - 1] == '-' || text[i - 1] == '_');
        if (startsWord && text.size() - i > 4 && lowered(text.substr(i, 4)) == "var(") {
            return i;
        }
        ++i;
    }
    return std::string_view::npos;
}

// True when the declaration is about `name`, which is a property or "--name".
bool isAbout(const Declaration& declaration, PropertyId id, const Atom& customName) {
    return declaration.property == id && (id != PropertyId::Custom || declaration.name == customName);
}

} // namespace

bool containsVariables(std::string_view text) { return findVariable(text, 0) != std::string_view::npos; }

bool substituteVariables(std::string_view text, const std::function<const std::string*(const Atom&)>& lookup,
                         std::string& out, std::string* missing) {
    // Variables that double each other grow exponentially; no real value is this long.
    constexpr size_t kMaxLength = 64 * 1024;
    size_t position = 0;
    for (;;) {
        const size_t start = findVariable(text, position);
        if (start == std::string_view::npos) {
            out.append(text.substr(position));
            return out.size() <= kMaxLength;
        }
        out.append(text.substr(position, start - position));
        const size_t open = start + 4;
        const size_t end = findOutside(text, ")", open);
        const std::string_view inside = text.substr(open, end - open);
        const size_t comma = findOutside(inside, ",", 0);
        const std::string name = trim(inside.substr(0, comma));

        // The value is a run of tokens and must not merge with its neighbours.
        out.push_back(' ');
        if (const std::string* value = isCustomName(name) ? lookup(Atom(name)) : nullptr) {
            out += *value;
        } else if (comma < inside.size()) {
            if (!substituteVariables(inside.substr(comma + 1), lookup, out, missing)) {
                return false;
            }
        } else {
            if (missing) {
                *missing = name;
            }
            return false;
        }
        out.push_back(' ');
        if (out.size() > kMaxLength) {
            return false;
        }
        position = std::min(end + 1, text.size());
    }
}

bool parseDeclaration(std::string_view name, std::string_view valueText, DeclarationBlock& out,
                      std::vector<std::string>* warnings) {
    const std::string written = trim(name);
    const bool custom = isCustomName(written);
    const std::string property = custom ? written : lowered(written); // custom names are case-sensitive
    std::string value = trim(valueText.find("/*") == std::string_view::npos ? std::string(valueText)
                                                                            : stripComments(valueText));

    bool important = false;
    if (const size_t bang = value.rfind('!'); bang != std::string::npos) {
        if (lowered(trim(std::string_view(value).substr(bang + 1))) == "important") {
            important = true;
            value = trim(std::string_view(value).substr(0, bang));
        }
    }
    const bool raw = custom || containsVariables(value);
    if (raw && !isSelfContained(value)) {
        addWarning(warnings, "invalid value for " + property + ": " + value);
        return false;
    }
    if (custom) {
        // Kept as text: what it means depends on where var() puts it.
        addDeclaration(out, PropertyId::Custom, CssValue::makeRaw(std::move(value)), important);
        out.back().name = Atom(property);
        return true;
    }

    const PropertyId id = propertyFromName(property);
    const Shorthand shorthand = shorthandFromName(property);
    if (id == PropertyId::Invalid && shorthand == Shorthand::None) {
        addWarning(warnings, "unsupported property ignored: " + property);
        return false;
    }
    if (value.empty()) {
        addWarning(warnings, property + " has no value");
        return false;
    }
    const auto setEach = [&](const CssValue& shared, const Atom& owner) {
        for (const PropertyId target : id != PropertyId::Invalid ? std::vector{id} : longhandsOf(shorthand)) {
            addDeclaration(out, target, shared, important);
            out.back().name = owner;
        }
    };

    if (raw) {
        setEach(CssValue::makeRaw(value), id == PropertyId::Invalid ? Atom(property) : Atom());
        return true;
    }

    ValueParser parsed;
    if (!parsed.parse(value)) {
        addWarning(warnings, "cannot parse value of " + property + ": " + value +
                                 (parsed.error.empty() ? "" : " (" + parsed.error + ")"));
        return false;
    }

    // Global keywords apply to any property.
    if (parsed.groups.size() == 1 && parsed.components.size() == 1 &&
        isKeywordIn(parsed.components[0], {"inherit", "initial", "unset", "revert"})) {
        setEach(CssValue::makeKeyword(parsed.components[0].keyword), Atom());
        return true;
    }

    std::string note;
    DeclarationBlock result;
    if (id != PropertyId::Invalid) {
        CssValue normalized;
        if (!normalizeGroups(id, parsed.groups, normalized, note)) {
            addWarning(warnings, "invalid value for " + property + ": " + value);
            return false;
        }
        addDeclaration(result, id, std::move(normalized), important);
    } else if (!expandShorthand(shorthand, parsed.groups, important, result, note)) {
        addWarning(warnings, "cannot parse shorthand " + property + ": " + value);
        return false;
    }
    if (!note.empty()) {
        addWarning(warnings, property + ": " + note);
    }
    for (Declaration& declaration : result) {
        clearSourceText(declaration.value);
        out.push_back(std::move(declaration));
    }
    return true;
}

bool isPropertyName(std::string_view name) {
    return isCustomName(name) || propertyFromName(name) != PropertyId::Invalid || isShorthandName(lowered(name));
}

bool setDeclaration(DeclarationBlock& block, std::string_view name, std::string_view value,
                    std::vector<std::string>* warnings) {
    DeclarationBlock parsed;
    if (!parseDeclaration(name, value, parsed, warnings)) {
        return false;
    }
    for (Declaration& declaration : parsed) {
        const auto same = [&declaration](const Declaration& other) {
            return isAbout(other, declaration.property, declaration.name);
        };
        const auto first = std::find_if(block.begin(), block.end(), same);
        if (first == block.end()) {
            block.push_back(std::move(declaration));
            continue;
        }
        // A style attribute may name a property twice; from here on it is once.
        block.erase(std::remove_if(first + 1, block.end(), same), block.end());
        *first = std::move(declaration);
    }
    return true;
}

bool removeDeclaration(DeclarationBlock& block, std::string_view name) {
    const PropertyId id = isCustomName(name) ? PropertyId::Custom : propertyFromName(name);
    const Atom customName = id == PropertyId::Custom ? Atom(name) : Atom();
    const std::vector<PropertyId> targets =
        id != PropertyId::Invalid ? std::vector{id} : longhandsOf(shorthandFromName(lowered(name)));
    return std::erase_if(block, [&](const Declaration& declaration) {
               return std::any_of(targets.begin(), targets.end(), [&](PropertyId target) {
                   return isAbout(declaration, target, customName);
               });
           }) > 0;
}

std::string declarationText(const DeclarationBlock& block, std::string_view name) {
    const PropertyId id = isCustomName(name) ? PropertyId::Custom : propertyFromName(name);
    if (id == PropertyId::Invalid) {
        return {};
    }
    const Atom customName = id == PropertyId::Custom ? Atom(name) : Atom();
    for (auto it = block.rbegin(); it != block.rend(); ++it) {
        if (isAbout(*it, id, customName)) {
            // A longhand that comes from "margin: var(--x)" has no text of its own.
            const bool pending = id != PropertyId::Custom && !it->name.empty();
            return pending ? std::string() : serializeValue(it->value);
        }
    }
    return {};
}

namespace {

// @keyframes <name> { <selector> { <declarations> } ... } where a selector is a
// percentage, `from` or `to`, possibly several separated by commas.
void parseKeyframes(std::string name, std::string_view body, StyleSheet& sheet, const Reporter& report) {
    if (name.size() >= 2 && isQuote(name.front()) && name.back() == name.front()) {
        name = name.substr(1, name.size() - 2);
    }
    if (name.empty()) {
        report.add(body.data(), "@keyframes without a name ignored");
        return;
    }
    KeyframesRule rule;
    rule.name = Atom(name);

    size_t position = 0;
    while (position < body.size()) {
        const size_t brace = findOutside(body, "{", position, true);
        if (brace == body.size()) {
            break;
        }
        const std::string selectors = trim(body.substr(position, brace - position));
        const size_t end = findBlockEnd(body, brace + 1);
        DeclarationBlock declarations;
        parseDeclarationList(body.substr(brace + 1, end - brace - 1), declarations, report);
        position = end + 1;
        if (declarations.empty()) {
            continue;
        }
        auto shared = std::make_shared<const DeclarationBlock>(std::move(declarations));

        size_t start = 0;
        while (start <= selectors.size()) {
            const size_t comma = std::min(selectors.find(',', start), selectors.size());
            const std::string piece = lowered(trim(std::string_view(selectors).substr(start, comma - start)));
            start = comma + 1;
            if (piece.empty()) {
                continue;
            }
            float offset = -1.0f;
            if (piece == "from") {
                offset = 0.0f;
            } else if (piece == "to") {
                offset = 1.0f;
            } else {
                char* tail = nullptr;
                const float percent = std::strtof(piece.c_str(), &tail);
                if (tail != piece.c_str() && std::string_view(tail) == "%") {
                    offset = percent / 100.0f;
                }
            }
            if (!(offset >= 0.0f && offset <= 1.0f)) {
                report.add(body.data() + brace, "keyframe selector ignored: " + piece);
                continue;
            }
            rule.steps.push_back(KeyframeStep{offset, shared});
        }
    }

    std::stable_sort(rule.steps.begin(), rule.steps.end(),
                     [](const KeyframeStep& a, const KeyframeStep& b) { return a.offset < b.offset; });
    sheet.keyframes.push_back(std::move(rule));
}

// The font loader reads TrueType and OpenType. Sheets made for the web list the
// compressed formats first, so those have to be stepped over, not failed on.
bool isLoadableFont(const Group& source) {
    const std::string url = lowered(trim(source.front().text));
    if (url.ends_with(".woff") || url.ends_with(".woff2") || url.ends_with(".eot") || url.ends_with(".svg")) {
        return false;
    }
    if (url.starts_with("data:")) {
        // font/woff2, application/font-woff, application/vnd.ms-fontobject, image/svg+xml
        const std::string type = url.substr(5, url.find_first_of(";,") - 5);
        if (type.find("woff") != std::string::npos || type.find("fontobject") != std::string::npos ||
            type.find("svg") != std::string::npos) {
            return false;
        }
    }
    for (const CssValue& component : source) {
        if (component.type == ValueType::Function && component.keyword.view() == "format" &&
            !component.items.empty()) {
            const CssValue& format = component.items.front();
            const std::string name = lowered(format.text);
            return name == "truetype" || name == "opentype" || name == "collection";
        }
    }
    return true;
}

void parseFontFace(std::string_view body, StyleSheet& sheet, const Reporter& report) {
    FontFaceRule rule;
    forEachDeclaration(body, report, [&](std::string_view name, std::string_view value, const char* start) {
        const std::string descriptor = lowered(trim(name));
        ValueParser parsed;
        if (!parsed.parse(value)) {
            report.add(start, "cannot parse value of " + descriptor + ": " + trim(value));
            return;
        }
        CssValue normalized;
        if (descriptor == "font-family" && normalizeFontFamily({parsed.components}, normalized)) {
            const CssValue& family = normalized.items.front().items.front();
            rule.family = family.type == ValueType::String ? family.text : family.keyword.string();
        } else if (descriptor == "src") {
            for (const Group& source : parsed.groups) {
                if (source.front().type == ValueType::Url && isLoadableFont(source)) {
                    rule.sources.push_back(source.front().text);
                }
            }
        } else if (descriptor == "font-weight" &&
                   normalizeValue(PropertyId::FontWeight, {parsed.components.front()}, normalized)) {
            rule.weight = static_cast<int>(normalized.length.value); // of a range, the lower end
        } else if (descriptor == "font-style") {
            rule.italic = isKeywordIn(parsed.components.front(), {"italic", "oblique"});
        }
        // font-display, unicode-range and the like say nothing about a local file.
    });
    if (rule.family.empty() || rule.sources.empty()) {
        report.add(body.data(), "@font-face ignored: it needs a font-family and a src with the url() of a ttf or otf file");
        return;
    }
    sheet.fontFaces.push_back(std::move(rule));
}

// Where the rules being parsed go: the sheet's order and origin, and the
// @media and the @layer they are in.
struct RuleContext {
    const Reporter& report;
    Origin origin;
    uint32_t& order;
    std::shared_ptr<const MediaQueryList> media;
    uint32_t layer = CascadeLayer::kNone;
    int depth = 0; // of at-rules in at-rules
};

// Blocks in blocks are parsed on the stack.
constexpr int kMaxAtRuleDepth = 32;

// The names in "menu.buttons"; empty when that is no name of a layer.
std::vector<std::string> layerPath(std::string_view text) {
    std::vector<std::string> path;
    for (size_t start = 0; start <= text.size();) {
        const size_t dot = std::min(text.find('.', start), text.size());
        const std::string_view name = text.substr(start, dot - start);
        const bool valid = !name.empty() && !(name[0] >= '0' && name[0] <= '9') &&
                           std::all_of(name.begin(), name.end(), [](char c) {
                               return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' ||
                                      static_cast<unsigned char>(c) >= 0x80;
                           });
        const std::string keyword = lowered(name);
        if (!valid || keyword == "initial" || keyword == "inherit" || keyword == "unset" || keyword == "revert" ||
            keyword == "revert-layer") {
            return {};
        }
        path.emplace_back(name);
        start = dot + 1;
    }
    return path;
}

// The layer `path` leads to from the one the context is in, or a new one without a
// name when the path is empty.
uint32_t enterLayer(const std::vector<std::string>& path, StyleSheet& sheet, const RuleContext& context) {
    const auto add = [&](std::string name, uint32_t outer) {
        sheet.layers.push_back(CascadeLayer{std::move(name), outer, context.media});
        return static_cast<uint32_t>(sheet.layers.size() - 1);
    };
    if (path.empty()) {
        return add({}, context.layer);
    }
    uint32_t layer = context.layer;
    for (const std::string& name : path) {
        const auto known = std::find_if(sheet.layers.begin(), sheet.layers.end(), [&](const CascadeLayer& other) {
            return other.name == name && other.outer == layer && other.media == context.media;
        });
        layer = known != sheet.layers.end() ? static_cast<uint32_t>(known - sheet.layers.begin()) : add(name, layer);
    }
    return layer;
}

void parseRules(std::string_view text, StyleSheet& sheet, const RuleContext& context);

// Handles the at-rule that starts at `position` and returns where it ends.
size_t parseAtRule(std::string_view text, size_t position, StyleSheet& sheet, const RuleContext& context) {
    const Reporter& report = context.report;
    const size_t stop = findOutside(text, ";{", position, true);
    const std::string prelude = trim(text.substr(position, stop - position));
    const bool hasBlock = stop < text.size() && text[stop] == '{';
    const size_t end = hasBlock ? findBlockEnd(text, stop + 1) : stop;
    const std::string_view body = hasBlock ? text.substr(stop + 1, end - stop - 1) : std::string_view();

    const size_t nameEnd = std::min(prelude.find_first_of(" \t\r\n\f\"'("), prelude.size());
    const std::string name = lowered(std::string_view(prelude).substr(0, nameEnd));
    // What the rules inside have in common with this one.
    RuleContext inside = context;
    ++inside.depth;
    const auto parseInside = [&] {
        if (inside.depth > kMaxAtRuleDepth) {
            report.add(text.data() + position, "at-rule ignored, it is in too many others: " + prelude);
        } else {
            parseRules(body, sheet, inside);
        }
    };
    if (hasBlock && name == "@keyframes") {
        const size_t before = sheet.keyframes.size();
        parseKeyframes(trim(std::string_view(prelude).substr(nameEnd)), body, sheet, report);
        if (sheet.keyframes.size() > before) {
            sheet.keyframes.back().media = context.media;
            sheet.keyframes.back().layer = context.layer;
        }
    } else if (hasBlock && name == "@media") {
        std::vector<std::string> problems;
        std::shared_ptr<const MediaQueryList> media =
            MediaQueryList::parse(std::string_view(prelude).substr(nameEnd), &problems);
        for (const std::string& problem : problems) {
            report.add(text.data() + position, problem);
        }
        inside.media = MediaQueryList::both(context.media, std::move(media));
        parseInside();
    } else if (hasBlock && name == "@supports") {
        const std::optional<bool> supported = supportsCondition(std::string_view(prelude).substr(nameEnd));
        if (!supported) {
            report.add(text.data() + position, "@supports ignored, its condition cannot be parsed: " + prelude);
        } else if (*supported) {
            parseInside();
        }
    } else if (name == "@layer") {
        // "@layer reset, base;" gives the order, "@layer base { ... }" the rules of one.
        const std::string names = trim(std::string_view(prelude).substr(nameEnd));
        std::vector<std::vector<std::string>> paths;
        for (size_t start = 0; start <= names.size() && !(hasBlock && names.empty());) {
            const size_t comma = std::min(names.find(',', start), names.size());
            paths.push_back(layerPath(trim(std::string_view(names).substr(start, comma - start))));
            start = comma + 1;
        }
        const bool valid = std::none_of(paths.begin(), paths.end(), [](const auto& path) { return path.empty(); });
        if (!valid || (hasBlock && paths.size() > 1)) {
            report.add(text.data() + position, "@layer ignored, bad name: " + prelude);
        } else if (hasBlock) {
            inside.layer = enterLayer(paths.empty() ? std::vector<std::string>() : paths.front(), sheet, context);
            parseInside();
        } else {
            for (const std::vector<std::string>& path : paths) {
                enterLayer(path, sheet, context);
            }
        }
    } else if (hasBlock && name == "@font-face") {
        parseFontFace(body, sheet, report);
    } else if (name != "@charset") {
        report.add(text.data() + position, "at-rule ignored: " + prelude);
    }
    return std::min(end + 1, text.size());
}

} // namespace

DeclarationBlock parseDeclarationBlock(std::string_view text, std::vector<std::string>* warnings) {
    DeclarationBlock block;
    const std::string cleaned = stripComments(text);
    parseDeclarationList(cleaned, block, Reporter{warnings, {}, {}});
    return block;
}

StyleSheet parseStyleSheet(std::string_view css, Origin origin, uint32_t firstOrder, std::string_view source) {
    const std::string cleaned = stripComments(css);
    const std::string_view text = cleaned;
    StyleSheet sheet;
    const Reporter report{&sheet.warnings, text, source};
    uint32_t order = firstOrder;
    parseRules(text, sheet, RuleContext{report, origin, order, nullptr});
    return sheet;
}

namespace {

// The rules of `text`, a part of the sheet the reporter has, and its at-rules.
void parseRules(std::string_view text, StyleSheet& sheet, const RuleContext& context) {
    const Reporter& report = context.report;
    size_t position = 0;
    while ((position = text.find_first_not_of(" \t\r\n\f", position)) != std::string_view::npos) {
        if (text[position] == '@') {
            position = parseAtRule(text, position, sheet, context);
            continue;
        }
        const char* start = text.data() + position;
        const size_t brace = findOutside(text, "{", position, true);
        const std::string selectorText = trim(text.substr(position, brace - position));
        if (brace == text.size()) {
            report.add(start, "rule without a block ignored: " + selectorText);
            break;
        }
        const size_t end = findBlockEnd(text, brace + 1);
        const std::string_view body = text.substr(brace + 1, end - brace - 1);
        position = std::min(end + 1, text.size());

        std::vector<std::string> problems;
        SelectorList selectors = SelectorList::parseForgiving(selectorText, problems);
        for (const std::string& problem : problems) {
            report.add(start, (selectors.empty() ? "rule skipped, " : "left out of the rule: ") + problem);
        }
        if (selectors.empty()) {
            continue;
        }

        DeclarationBlock declarations;
        parseDeclarationList(body, declarations, report);
        if (declarations.empty()) {
            continue;
        }
        auto shared = std::make_shared<const DeclarationBlock>(std::move(declarations));
        for (Selector& selector : selectors.selectors) {
            StyleRule rule;
            rule.selector = std::move(selector);
            rule.declarations = shared;
            rule.order = context.order++;
            rule.origin = context.origin;
            rule.media = context.media;
            rule.layer = context.layer;
            sheet.rules.push_back(std::move(rule));
        }
    }
}

} // namespace

} // namespace xgu::css
