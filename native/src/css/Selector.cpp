#include "css/Selector.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iterator>

namespace xgu::css {
namespace {

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

bool isIdentStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-' ||
           static_cast<unsigned char>(c) >= 0x80;
}

bool isIdentChar(char c) { return isIdentStart(c) || (c >= '0' && c <= '9'); }

void appendUtf8(std::string& out, uint32_t code) {
    if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
        code = 0xFFFD;
    }
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
        return;
    }
    const int tail = code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
    constexpr uint8_t kLead[] = {0, 0xC0, 0xE0, 0xF0};
    out.push_back(static_cast<char>(kLead[tail] | (code >> (6 * tail))));
    for (int i = tail - 1; i >= 0; --i) {
        out.push_back(static_cast<char>(0x80 | ((code >> (6 * i)) & 0x3F)));
    }
}

PseudoClass pseudoFromName(std::string_view name) {
    if (name == "hover") return PseudoClass::Hover;
    if (name == "active") return PseudoClass::Active;
    if (name == "focus") return PseudoClass::Focus;
    if (name == "focus-within") return PseudoClass::FocusWithin;
    if (name == "focus-visible") return PseudoClass::FocusVisible;
    if (name == "disabled") return PseudoClass::Disabled;
    if (name == "enabled") return PseudoClass::Enabled;
    if (name == "checked") return PseudoClass::Checked;
    if (name == "required") return PseudoClass::Required;
    if (name == "optional") return PseudoClass::Optional;
    if (name == "read-only") return PseudoClass::ReadOnly;
    if (name == "read-write") return PseudoClass::ReadWrite;
    if (name == "placeholder-shown") return PseudoClass::PlaceholderShown;
    if (name == "first-child") return PseudoClass::FirstChild;
    if (name == "last-child") return PseudoClass::LastChild;
    if (name == "only-child") return PseudoClass::OnlyChild;
    if (name == "first-of-type") return PseudoClass::FirstOfType;
    if (name == "last-of-type") return PseudoClass::LastOfType;
    if (name == "only-of-type") return PseudoClass::OnlyOfType;
    if (name == "nth-child") return PseudoClass::NthChild;
    if (name == "nth-last-child") return PseudoClass::NthLastChild;
    if (name == "nth-of-type") return PseudoClass::NthOfType;
    if (name == "nth-last-of-type") return PseudoClass::NthLastOfType;
    if (name == "empty") return PseudoClass::Empty;
    if (name == "root") return PseudoClass::Root;
    if (name == "not") return PseudoClass::Not;
    if (name == "is") return PseudoClass::Is;
    if (name == "where") return PseudoClass::Where;
    return PseudoClass::Unknown;
}

bool takesSelectors(PseudoClass kind) {
    return kind == PseudoClass::Not || kind == PseudoClass::Is || kind == PseudoClass::Where;
}

bool takesPosition(PseudoClass kind) {
    return kind == PseudoClass::NthChild || kind == PseudoClass::NthLastChild || kind == PseudoClass::NthOfType ||
           kind == PseudoClass::NthLastOfType;
}

// "odd", "even", "3", "n", "-n+3", "2n + 1".
bool parsePosition(std::string_view text, int& step, int& offset) {
    std::string compact;
    for (const char c : text) {
        if (!isSpace(c)) {
            compact.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    if (compact == "odd" || compact == "even") {
        step = 2;
        offset = compact == "odd" ? 1 : 0;
        return true;
    }
    const auto toInteger = [](const std::string& digits, int& out) {
        char* end = nullptr;
        const long value = std::strtol(digits.c_str(), &end, 10);
        if (end == digits.c_str() || *end != '\0' || value < -1000000 || value > 1000000) {
            return false;
        }
        out = static_cast<int>(value);
        return true;
    };
    const size_t n = compact.find('n');
    if (n == std::string::npos) {
        step = 0;
        return toInteger(compact, offset);
    }
    const std::string before = compact.substr(0, n);
    const std::string after = compact.substr(n + 1);
    offset = 0;
    if (!after.empty() && ((after[0] != '+' && after[0] != '-') || !toInteger(after, offset))) {
        return false;
    }
    if (before.empty() || before == "+" || before == "-") {
        step = before == "-" ? -1 : 1;
        return true;
    }
    return toInteger(before, step);
}

class Parser {
public:
    // With `namesNothing`, names are looked up and not interned, see parseQuery().
    Parser(std::string_view text, std::string* error, bool* namesNothing = nullptr)
        : text_(text), error_(error), namesNothing_(namesNothing) {}

    std::optional<SelectorList> parseList(char terminator = '\0') {
        SelectorList list;
        skipSpace();
        if (atEnd()) {
            return fail("empty selector");
        }
        for (;;) {
            std::optional<Selector> selector = parseComplex(terminator);
            if (!selector) {
                return std::nullopt;
            }
            if (!matchesNothing_) {
                selector->specificity = computeSpecificity(*selector);
                list.selectors.push_back(std::move(*selector));
            }
            skipSpace();
            if (atEnd() || peek() == terminator) {
                break;
            }
            if (peek() != ',') {
                return fail("expected ',' between selectors");
            }
            ++position_;
            skipSpace();
        }
        return list;
    }

    size_t position() const { return position_; }

private:
    std::optional<Selector> parseComplex(char terminator) {
        Selector selector;
        pseudoElement_ = PseudoElement::None;
        matchesNothing_ = false;
        Combinator pending = Combinator::None;
        bool expectCompound = false;
        for (;;) {
            skipSpace();
            if (atEnd() || peek() == ',' || peek() == terminator) {
                if (expectCompound) {
                    return fail("expected a compound selector after the combinator");
                }
                break;
            }
            std::optional<CompoundSelector> compound = parseCompound(terminator);
            if (!compound) {
                return std::nullopt;
            }
            compound->combinatorToLeft = pending;
            selector.compounds.push_back(std::move(*compound));
            expectCompound = false;

            // Determine the combinator to the next compound.
            const size_t before = position_;
            bool sawSpace = false;
            while (!atEnd() && isSpace(peek())) {
                sawSpace = true;
                ++position_;
            }
            if (atEnd() || peek() == ',' || peek() == terminator) {
                position_ = before;
                break;
            }
            if (pseudoElement_ != PseudoElement::None) {
                return fail("a pseudo-element must end the selector");
            }
            if (peek() == '>') {
                pending = Combinator::Child;
                expectCompound = true;
                ++position_;
            } else if (peek() == '+') {
                pending = Combinator::NextSibling;
                expectCompound = true;
                ++position_;
            } else if (peek() == '~') {
                pending = Combinator::SubsequentSibling;
                expectCompound = true;
                ++position_;
            } else if (sawSpace) {
                pending = Combinator::Descendant;
            } else {
                return fail("expected a combinator");
            }
        }
        if (selector.compounds.empty()) {
            return fail("empty selector");
        }
        selector.pseudoElement = pseudoElement_;
        return selector;
    }

    std::optional<CompoundSelector> parseCompound(char terminator) {
        CompoundSelector compound;
        bool any = false;
        for (;;) {
            if (atEnd()) {
                break;
            }
            const char c = peek();
            if (c == '*') {
                ++position_;
                compound.universal = true;
                any = true;
            } else if (c == '#') {
                ++position_;
                const std::string name = parseIdent();
                if (name.empty()) {
                    return fail("expected an id after '#'");
                }
                compound.id = atomOf(name);
                any = true;
            } else if (c == '.') {
                ++position_;
                const std::string name = parseIdent();
                if (name.empty()) {
                    return fail("expected a class name after '.'");
                }
                compound.classes.push_back(atomOf(name));
                any = true;
            } else if (c == '[') {
                std::optional<AttributeSelector> attribute = parseAttribute();
                if (!attribute) {
                    return std::nullopt;
                }
                compound.attributes.push_back(std::move(*attribute));
                any = true;
            } else if (c == ':') {
                const std::optional<PseudoElement> element = parsePseudoElement();
                if (!element) {
                    return std::nullopt;
                }
                if (*element != PseudoElement::None) {
                    pseudoElement_ = *element;
                    any = true;
                    if (!atEnd() && !isSpace(peek()) && peek() != ',' && peek() != terminator) {
                        return fail("a pseudo-element must end the selector");
                    }
                    break;
                }
                std::optional<PseudoSelector> pseudo = parsePseudo();
                if (!pseudo) {
                    return std::nullopt;
                }
                compound.pseudos.push_back(std::move(*pseudo));
                any = true;
            } else if (isIdentStart(c) || c == '\\') {
                if (!compound.tagName.empty() || compound.universal) {
                    break; // a second type selector starts a new compound: invalid
                }
                const std::string name = parseIdent();
                if (name.empty()) {
                    return fail("expected a name");
                }
                compound.tagName = atomOfLowered(name);
                any = true;
            } else {
                break;
            }
            if (!atEnd() && (isSpace(peek()) || peek() == ',' || peek() == '>' || peek() == '+' || peek() == '~' ||
                             peek() == terminator)) {
                break;
            }
        }
        if (!any) {
            return fail("expected a selector");
        }
        return compound;
    }

    std::optional<AttributeSelector> parseAttribute() {
        ++position_; // '['
        skipSpace();
        AttributeSelector attribute;
        const std::string name = parseIdent();
        if (name.empty()) {
            return fail("expected an attribute name");
        }
        attribute.name = atomOfLowered(name);
        skipSpace();
        if (atEnd()) {
            return fail("unterminated attribute selector");
        }
        if (peek() == ']') {
            ++position_;
            attribute.match = AttributeMatch::Present;
            return attribute;
        }
        switch (peek()) {
        case '=':
            attribute.match = AttributeMatch::Exact;
            ++position_;
            break;
        case '~':
            attribute.match = AttributeMatch::Includes;
            position_ += 2;
            break;
        case '|':
            attribute.match = AttributeMatch::DashMatch;
            position_ += 2;
            break;
        case '^':
            attribute.match = AttributeMatch::Prefix;
            position_ += 2;
            break;
        case '$':
            attribute.match = AttributeMatch::Suffix;
            position_ += 2;
            break;
        case '*':
            attribute.match = AttributeMatch::Substring;
            position_ += 2;
            break;
        default:
            return fail("unsupported attribute operator");
        }
        if (position_ > text_.size()) {
            return fail("unterminated attribute selector");
        }
        skipSpace();
        std::optional<std::string> value = parseAttributeValue();
        if (!value) {
            return std::nullopt;
        }
        attribute.value = std::move(*value);
        skipSpace();
        if (!atEnd() && (peek() == 'i' || peek() == 'I')) {
            attribute.caseInsensitive = true;
            ++position_;
            skipSpace();
        }
        if (atEnd() || peek() != ']') {
            return fail("expected ']'");
        }
        ++position_;
        return attribute;
    }

    std::optional<std::string> parseAttributeValue() {
        if (atEnd()) {
            return fail("expected an attribute value");
        }
        const char quote = peek();
        if (quote == '"' || quote == '\'') {
            ++position_;
            std::string value;
            while (!atEnd() && peek() != quote) {
                if (startsEscape()) {
                    parseEscape(value);
                } else if (peek() == '\\') {
                    position_ += 2; // the string goes on in the next line
                } else {
                    value.push_back(text_[position_++]);
                }
            }
            if (atEnd()) {
                return fail("unterminated string");
            }
            ++position_;
            return value;
        }
        const std::string value = parseIdent();
        if (value.empty()) {
            return fail("expected an attribute value");
        }
        return value;
    }

    // ::before and ::after, also with one colon as CSS 2 wrote them. None, and the
    // position left where it was, for a pseudo-class.
    std::optional<PseudoElement> parsePseudoElement() {
        const size_t start = position_;
        ++position_; // ':'
        const bool doubled = !atEnd() && peek() == ':';
        if (doubled) {
            ++position_;
        }
        std::string name = parseIdent();
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const PseudoElement kind = name == "before"  ? PseudoElement::Before
                                   : name == "after" ? PseudoElement::After
                                                     : PseudoElement::None;
        if (kind == PseudoElement::None) {
            if (doubled) {
                return fail("unsupported pseudo-element '::" + name + "'");
            }
            position_ = start;
            return kind;
        }
        if (nested_) {
            return fail("a pseudo-element cannot be inside a pseudo-class");
        }
        return kind;
    }

    std::optional<PseudoSelector> parsePseudo() {
        ++position_; // ':'
        const std::string name = parseIdent();
        if (name.empty()) {
            return fail("expected a pseudo-class name");
        }
        PseudoSelector pseudo;
        std::string lowered = name;
        std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        pseudo.kind = pseudoFromName(lowered);
        if (pseudo.kind == PseudoClass::Unknown) {
            return fail("unsupported pseudo-class ':" + lowered + "'");
        }
        if (takesPosition(pseudo.kind)) {
            const size_t close = text_.find(')', position_);
            if (atEnd() || peek() != '(' || close == std::string_view::npos ||
                !parsePosition(text_.substr(position_ + 1, close - position_ - 1), pseudo.step, pseudo.offset)) {
                return fail("':" + lowered + "' needs an argument such as 2, odd or 3n+1");
            }
            position_ = close + 1;
            return pseudo;
        }
        if (!atEnd() && peek() == '(') {
            if (!takesSelectors(pseudo.kind)) {
                return fail("pseudo-class ':" + lowered + "' takes no argument");
            }
            ++position_;
            Parser inner(text_.substr(position_), error_, namesNothing_);
            inner.nested_ = true;
            std::optional<SelectorList> nested = inner.parseList(')');
            if (!nested) {
                return std::nullopt;
            }
            position_ += inner.position();
            if (atEnd() || peek() != ')') {
                return fail("expected ')'");
            }
            ++position_;
            pseudo.arguments = std::move(nested->selectors);
        } else if (takesSelectors(pseudo.kind)) {
            return fail("':" + lowered + "' requires an argument");
        }
        return pseudo;
    }

    Atom atomOf(std::string_view name) { return namesNothing_ ? known(Atom::find(name)) : Atom(name); }
    Atom atomOfLowered(std::string_view name) {
        return namesNothing_ ? known(Atom::findLowered(name)) : Atom::lowered(name);
    }
    Atom known(const std::optional<Atom>& atom) {
        if (!atom) {
            *namesNothing_ = true;
            matchesNothing_ = true;
        }
        return atom.value_or(Atom());
    }

    std::string parseIdent() {
        std::string name;
        if (atEnd() || !(isIdentStart(peek()) || startsEscape())) {
            return name;
        }
        while (!atEnd()) {
            if (startsEscape()) {
                parseEscape(name);
            } else if (isIdentChar(peek())) {
                name.push_back(text_[position_++]);
            } else {
                break;
            }
        }
        return name;
    }

    bool startsEscape() const {
        return peek() == '\\' && position_ + 1 < text_.size() && text_[position_ + 1] != '\n';
    }

    // "\/" is a slash, and "\31 " the character with that code.
    void parseEscape(std::string& out) {
        ++position_;
        uint32_t code = 0;
        int digits = 0;
        while (!atEnd() && digits < 6 && std::isxdigit(static_cast<unsigned char>(peek()))) {
            const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(peek())));
            code = code * 16 + static_cast<uint32_t>(c <= '9' ? c - '0' : c - 'a' + 10);
            ++position_;
            ++digits;
        }
        if (digits == 0) {
            out.push_back(text_[position_++]);
            return;
        }
        appendUtf8(out, code);
        if (!atEnd() && isSpace(peek())) {
            ++position_; // ends the number
        }
    }

    void skipSpace() {
        while (!atEnd() && isSpace(peek())) {
            ++position_;
        }
    }

    bool atEnd() const { return position_ >= text_.size(); }
    char peek() const { return text_[position_]; }

    std::nullopt_t fail(const std::string& message) {
        if (error_ && error_->empty()) {
            *error_ = message;
        }
        return std::nullopt;
    }

    std::string_view text_;
    std::string* error_;
    // Inside :not(), :is() or :where(), where a pseudo-element cannot be.
    bool nested_ = false;
    PseudoElement pseudoElement_ = PseudoElement::None;
    bool* namesNothing_;
    bool matchesNothing_ = false; // the selector being read has a name that nothing has
    size_t position_ = 0;
};

} // namespace

uint32_t computeSpecificity(const Selector& selector) {
    uint32_t ids = 0;
    uint32_t classes = 0;
    uint32_t types = 0;
    for (const CompoundSelector& compound : selector.compounds) {
        if (!compound.id.empty()) {
            ++ids;
        }
        classes += static_cast<uint32_t>(compound.classes.size());
        classes += static_cast<uint32_t>(compound.attributes.size());
        for (const PseudoSelector& pseudo : compound.pseudos) {
            if (pseudo.kind == PseudoClass::Where) {
                continue; // weighs nothing, which is what it is for
            }
            if (pseudo.kind == PseudoClass::Not || pseudo.kind == PseudoClass::Is) {
                uint32_t best = 0;
                for (const Selector& inner : pseudo.arguments) {
                    best = std::max(best, computeSpecificity(inner));
                }
                ids += (best >> 20) & 0x3FF;
                classes += (best >> 10) & 0x3FF;
                types += best & 0x3FF;
            } else {
                ++classes;
            }
        }
        if (!compound.tagName.empty()) {
            ++types;
        }
    }
    if (selector.pseudoElement != PseudoElement::None) {
        ++types; // a pseudo-element weighs what a type does
    }
    ids = std::min<uint32_t>(ids, 0x3FF);
    classes = std::min<uint32_t>(classes, 0x3FF);
    types = std::min<uint32_t>(types, 0x3FF);
    return (ids << 20) | (classes << 10) | types;
}

std::optional<SelectorList> SelectorList::parse(std::string_view text, std::string* error) {
    std::string localError;
    Parser parser(text, error ? error : &localError);
    return parser.parseList();
}

std::optional<SelectorList> SelectorList::parseQuery(std::string_view text, bool& namesNothing, std::string* error) {
    std::string localError;
    namesNothing = false;
    Parser parser(text, error ? error : &localError, &namesNothing);
    return parser.parseList();
}

SelectorList SelectorList::parseForgiving(std::string_view text, std::vector<std::string>& problems) {
    SelectorList result;
    const auto add = [&](std::string_view part) {
        std::string error;
        if (std::optional<SelectorList> list = parse(part, &error)) {
            std::move(list->selectors.begin(), list->selectors.end(), std::back_inserter(result.selectors));
            return;
        }
        while (!part.empty() && isSpace(part.front())) {
            part.remove_prefix(1);
        }
        while (!part.empty() && isSpace(part.back())) {
            part.remove_suffix(1);
        }
        problems.push_back("bad selector \"" + std::string(part) + "\": " + error);
    };
    size_t start = 0;
    int depth = 0;
    char quote = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\') {
            ++i;
        } else if (quote != 0) {
            quote = c == quote ? '\0' : quote;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '(' || c == '[') {
            ++depth;
        } else if (c == ')' || c == ']') {
            --depth;
        } else if (c == ',' && depth <= 0) {
            add(text.substr(start, i - start));
            start = i + 1;
        }
    }
    add(text.substr(start));
    return result;
}

} // namespace xgu::css
