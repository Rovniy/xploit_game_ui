#include "css/MediaQuery.h"

#include "css/Tokenizer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace xgu::css {

namespace {

// A condition may be true, false, or unknown: a feature the engine does not
// know. "not" of unknown is unknown, and unknown matches nothing in the end.
enum class Truth : uint8_t { False, True, Unknown };

Truth truthOf(bool value) { return value ? Truth::True : Truth::False; }

enum class FeatureType : uint8_t { Length, Ratio, Resolution, Integer, Keyword };

struct Feature {
    std::string_view name;
    FeatureType type;
    // A keyword feature: what the view has, then every value it may be asked for.
    std::string_view value = {};
    std::array<std::string_view, 4> values = {};
};

// The view of a game has a mouse, colours, no forced contrast, and no setting
// of the player for motion or for a dark scheme the engine could read.
const Feature kFeatures[] = {
    {"width", FeatureType::Length},
    {"height", FeatureType::Length},
    {"aspect-ratio", FeatureType::Ratio},
    {"resolution", FeatureType::Resolution},
    {"color", FeatureType::Integer},
    {"color-index", FeatureType::Integer},
    {"monochrome", FeatureType::Integer},
    {"grid", FeatureType::Integer},
    {"orientation", FeatureType::Keyword, {}, {"portrait", "landscape"}},
    {"hover", FeatureType::Keyword, "hover", {"none", "hover"}},
    {"any-hover", FeatureType::Keyword, "hover", {"none", "hover"}},
    {"pointer", FeatureType::Keyword, "fine", {"none", "coarse", "fine"}},
    {"any-pointer", FeatureType::Keyword, "fine", {"none", "coarse", "fine"}},
    {"prefers-color-scheme", FeatureType::Keyword, "light", {"light", "dark"}},
    {"prefers-reduced-motion", FeatureType::Keyword, "no-preference", {"no-preference", "reduce"}},
    {"prefers-reduced-transparency", FeatureType::Keyword, "no-preference", {"no-preference", "reduce"}},
    {"prefers-contrast", FeatureType::Keyword, "no-preference", {"no-preference", "more", "less", "custom"}},
    {"forced-colors", FeatureType::Keyword, "none", {"none", "active"}},
    {"inverted-colors", FeatureType::Keyword, "none", {"none", "inverted"}},
    {"color-gamut", FeatureType::Keyword, "srgb", {"srgb", "p3", "rec2020"}},
    {"dynamic-range", FeatureType::Keyword, "standard", {"standard", "high"}},
    {"scripting", FeatureType::Keyword, "enabled", {"none", "initial-only", "enabled"}},
    {"update", FeatureType::Keyword, "fast", {"none", "slow", "fast"}},
};

const Feature* findFeature(std::string_view name) {
    for (const Feature& feature : kFeatures) {
        if (feature.name == name) {
            return &feature;
        }
    }
    return nullptr;
}

enum class Op : uint8_t { Boolean, Equal, Less, LessEqual, Greater, GreaterEqual };

Op flipped(Op op) {
    switch (op) {
    case Op::Less:
        return Op::Greater;
    case Op::LessEqual:
        return Op::GreaterEqual;
    case Op::Greater:
        return Op::Less;
    case Op::GreaterEqual:
        return Op::LessEqual;
    default:
        return op;
    }
}

struct Value {
    double number = 0.0;
    double denominator = 1.0; // of a ratio
    std::string unit;         // of a length, in lower case
    std::string keyword;
};

double pixelsOf(const Value& value, const MediaEnvironment& environment) {
    const double n = value.number;
    const std::string& unit = value.unit;
    // Relative units count from the initial font size, as in a browser: a
    // media query does not know the font of any element.
    if (unit == "em" || unit == "rem") {
        return n * 16.0;
    }
    if (unit == "ex" || unit == "ch") {
        return n * 8.0;
    }
    if (unit == "vw") {
        return n * environment.width / 100.0;
    }
    if (unit == "vh") {
        return n * environment.height / 100.0;
    }
    if (unit == "vmin") {
        return n * std::min(environment.width, environment.height) / 100.0;
    }
    if (unit == "vmax") {
        return n * std::max(environment.width, environment.height) / 100.0;
    }
    if (unit == "in") {
        return n * 96.0;
    }
    if (unit == "cm") {
        return n * 96.0 / 2.54;
    }
    if (unit == "mm") {
        return n * 96.0 / 25.4;
    }
    if (unit == "q") {
        return n * 96.0 / 101.6;
    }
    if (unit == "pt") {
        return n * 96.0 / 72.0;
    }
    if (unit == "pc") {
        return n * 16.0;
    }
    return n; // px
}

bool isLengthUnit(std::string_view unit) {
    for (std::string_view known : {"px", "em", "rem", "ex", "ch", "vw", "vh", "vmin", "vmax", "in", "cm", "mm", "q",
                                   "pt", "pc"}) {
        if (unit == known) {
            return true;
        }
    }
    return false;
}

bool compare(double actual, Op op, double expected) {
    switch (op) {
    case Op::Boolean:
        return actual != 0.0;
    case Op::Equal:
        return actual == expected;
    case Op::Less:
        return actual < expected;
    case Op::LessEqual:
        return actual <= expected;
    case Op::Greater:
        return actual > expected;
    case Op::GreaterEqual:
        return actual >= expected;
    }
    return false;
}

std::string lowered(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    return out;
}

// One token of a query, white space left out. "<=" and ">=" are one.
struct Tok {
    TokenType type = TokenType::EndOfFile;
    std::string value; // lower case for an identifier or a function
    std::string unit;
    double number = 0.0;
    size_t begin = 0; // in the text
    size_t end = 0;

    bool isIdent(std::string_view name) const { return type == TokenType::Ident && value == name; }
    bool isDelim(std::string_view text) const { return type == TokenType::Delim && value == text; }
    bool isComparison() const {
        return type == TokenType::Delim && (value == "<" || value == "<=" || value == ">" || value == ">=" || value == "=");
    }
};

std::vector<Tok> tokenize(std::string_view text) {
    std::vector<Tok> tokens;
    Tokenizer tokenizer(text);
    bool spaceBefore = true;
    for (;;) {
        const size_t begin = tokenizer.offset();
        Token token = tokenizer.next();
        if (token.type == TokenType::EndOfFile) {
            break;
        }
        if (token.type == TokenType::Whitespace) {
            spaceBefore = true;
            continue;
        }
        if (token.isDelim('=') && !spaceBefore && !tokens.empty() &&
            (tokens.back().isDelim("<") || tokens.back().isDelim(">"))) {
            tokens.back().value += '=';
            tokens.back().end = tokenizer.offset();
            continue;
        }
        spaceBefore = false;
        Tok tok;
        tok.type = token.type;
        tok.number = token.number;
        tok.unit = lowered(token.unit);
        tok.value = token.type == TokenType::Ident || token.type == TokenType::Function ? lowered(token.value)
                                                                                          : token.value;
        tok.begin = begin;
        tok.end = tokenizer.offset();
        tokens.push_back(std::move(tok));
    }
    return tokens;
}

} // namespace

struct MediaQueryList::Condition {
    enum class Kind : uint8_t { Constant, Unknown, Not, And, Or, Feature };
    Kind kind = Kind::Constant;
    bool constant = false;
    std::vector<Condition> children;
    const Feature* feature = nullptr;
    Op op = Op::Boolean;
    Value value;

    static Condition fixed(bool value) {
        Condition condition;
        condition.constant = value;
        return condition;
    }
    static Condition unknown() {
        Condition condition;
        condition.kind = Kind::Unknown;
        return condition;
    }
    static Condition joined(Kind kind, std::vector<Condition> children) {
        Condition condition;
        condition.kind = kind;
        condition.children = std::move(children);
        return condition;
    }

    Truth evaluate(const MediaEnvironment& environment) const {
        switch (kind) {
        case Kind::Constant:
            return truthOf(constant);
        case Kind::Unknown:
            return Truth::Unknown;
        case Kind::Not: {
            const Truth inner = children.front().evaluate(environment);
            return inner == Truth::Unknown ? inner : truthOf(inner == Truth::False);
        }
        case Kind::And:
        case Kind::Or: {
            const Truth decisive = kind == Kind::And ? Truth::False : Truth::True;
            bool unknown = false;
            for (const Condition& child : children) {
                const Truth truth = child.evaluate(environment);
                if (truth == decisive) {
                    return decisive;
                }
                unknown = unknown || truth == Truth::Unknown;
            }
            return unknown ? Truth::Unknown : truthOf(kind == Kind::And);
        }
        case Kind::Feature:
            return truthOf(test(environment));
        }
        return Truth::False;
    }

    bool test(const MediaEnvironment& environment) const {
        const double width = environment.width;
        const double height = environment.height;
        switch (feature->type) {
        case FeatureType::Length:
            return compare(feature->name == "width" ? width : height, op, pixelsOf(value, environment));
        case FeatureType::Ratio:
            if (op == Op::Boolean) {
                return width > 0.0 && height > 0.0;
            }
            // width / height against number / denominator, without dividing.
            return compare(width * value.denominator, op, height * value.number);
        case FeatureType::Resolution:
            return compare(environment.devicePixelRatio, op, value.number);
        case FeatureType::Integer:
            return compare(feature->name == "color" ? 8.0 : 0.0, op, value.number);
        case FeatureType::Keyword: {
            const std::string_view actual =
                feature->name == "orientation" ? (height >= width ? "portrait" : "landscape") : feature->value;
            if (op == Op::Boolean) {
                return actual != "none" && actual != "no-preference";
            }
            return actual == value.keyword;
        }
        }
        return false;
    }
};

namespace {

using Condition = MediaQueryList::Condition;

class QueryParser {
public:
    QueryParser(std::string_view text, const std::vector<Tok>& tokens, std::vector<std::string>* problems)
        : text_(text), tokens_(tokens), problems_(problems) {}

    // One query of the list, from `begin` to `end`; nothing when it cannot be parsed.
    std::optional<Condition> query(size_t begin, size_t end) {
        if (begin == end) {
            return std::nullopt;
        }
        size_t i = begin;
        const Tok& first = tokens_[i];
        const bool typed = first.type == TokenType::Ident &&
                           !(first.value == "not" && i + 1 < end && opensParens(tokens_[i + 1]));
        if (!typed) {
            std::optional<Condition> condition = this->condition(i, end, true);
            return condition && i == end ? condition : std::nullopt;
        }
        const bool negated = first.value == "not";
        if (negated || first.value == "only") {
            if (++i == end || tokens_[i].type != TokenType::Ident) {
                return std::nullopt;
            }
        }
        const std::string& type = tokens_[i].value;
        if (type == "not" || type == "only" || type == "and" || type == "or" || type == "layer") {
            return std::nullopt;
        }
        ++i;
        // A game draws on a screen; print, speech and every other type never match.
        Condition result = Condition::fixed(type == "all" || type == "screen");
        if (i < end) {
            if (!tokens_[i].isIdent("and")) {
                return std::nullopt;
            }
            ++i;
            std::optional<Condition> condition = this->condition(i, end, false);
            if (!condition || i != end) {
                return std::nullopt;
            }
            result = Condition::joined(Condition::Kind::And, {std::move(result), std::move(*condition)});
        }
        return negated ? Condition::joined(Condition::Kind::Not, {std::move(result)}) : result;
    }

private:
    static bool opensParens(const Tok& token) {
        return token.type == TokenType::LeftParen || token.type == TokenType::Function;
    }

    // The closing parenthesis of the one at `open`, or `end`.
    size_t closing(size_t open, size_t end) const {
        int depth = 0;
        for (size_t i = open; i < end; ++i) {
            const TokenType type = tokens_[i].type;
            if (type == TokenType::LeftParen || type == TokenType::Function) {
                ++depth;
            } else if (type == TokenType::RightParen && --depth == 0) {
                return i;
            }
        }
        return end;
    }

    std::string source(size_t begin, size_t end) const {
        return std::string(text_.substr(tokens_[begin].begin, tokens_[end - 1].end - tokens_[begin].begin));
    }

    void report(const std::string& message) const {
        if (problems_) {
            problems_->push_back(message);
        }
    }

    std::optional<Condition> condition(size_t& i, size_t end, bool allowOr) {
        if (i < end && tokens_[i].isIdent("not")) {
            ++i;
            std::optional<Condition> inner = inParens(i, end);
            if (!inner) {
                return std::nullopt;
            }
            return Condition::joined(Condition::Kind::Not, {std::move(*inner)});
        }
        std::optional<Condition> first = inParens(i, end);
        if (!first) {
            return std::nullopt;
        }
        std::vector<Condition> parts;
        parts.push_back(std::move(*first));
        std::string joiner;
        while (i < end && tokens_[i].type == TokenType::Ident &&
               (tokens_[i].value == "and" || tokens_[i].value == "or")) {
            const std::string& word = tokens_[i].value;
            // "a and b or c" needs parentheses, and a media type takes no "or".
            if ((word == "or" && !allowOr) || (!joiner.empty() && joiner != word)) {
                return std::nullopt;
            }
            joiner = word;
            ++i;
            std::optional<Condition> next = inParens(i, end);
            if (!next) {
                return std::nullopt;
            }
            parts.push_back(std::move(*next));
        }
        if (parts.size() == 1) {
            return std::move(parts.front());
        }
        return Condition::joined(joiner == "and" ? Condition::Kind::And : Condition::Kind::Or, std::move(parts));
    }

    std::optional<Condition> inParens(size_t& i, size_t end) {
        if (i >= end || !opensParens(tokens_[i])) {
            return std::nullopt;
        }
        const size_t open = i;
        const size_t close = closing(open, end);
        if (close == end) {
            return std::nullopt;
        }
        i = close + 1;
        const size_t inner = open + 1;
        if (tokens_[open].type == TokenType::Function || inner == close) {
            report("media condition " + source(open, close + 1) + " is not supported and matches nothing");
            return Condition::unknown();
        }
        if (opensParens(tokens_[inner]) || tokens_[inner].isIdent("not")) {
            size_t j = inner;
            std::optional<Condition> nested = condition(j, close, true);
            if (nested && j == close) {
                return nested;
            }
        } else if (std::optional<Condition> found = feature(inner, close)) {
            return found;
        }
        report("media condition " + source(open, close + 1) + " is not understood and matches nothing");
        return Condition::unknown();
    }

    // What is between the parentheses of a media feature: "min-width: 600px",
    // "hover", "width >= 600px" or "400px < width < 800px". Nothing when it is
    // none of them; an unknown feature is reported and matches nothing.
    std::optional<Condition> feature(size_t begin, size_t end) {
        const size_t count = end - begin;
        const Tok& first = tokens_[begin];
        if (first.type == TokenType::Ident && (count == 1 || tokens_[begin + 1].type == TokenType::Colon)) {
            std::string name = first.value;
            Op op = count == 1 ? Op::Boolean : Op::Equal;
            const bool prefixed = name.starts_with("min-") || name.starts_with("max-");
            if (prefixed) {
                op = name[1] == 'i' ? Op::GreaterEqual : Op::LessEqual;
                name.erase(0, 4);
            }
            const Feature* known = findFeature(name);
            if (!known) {
                report("unknown media feature \"" + first.value + "\" matches nothing");
                return Condition::unknown();
            }
            if (prefixed && (count == 1 || known->type == FeatureType::Keyword)) {
                return std::nullopt;
            }
            return checked(featureCondition(known, op, begin + 2, end), begin, end);
        }
        // A range: name op value, value op name, or value op name op value.
        std::vector<size_t> ops;
        for (size_t i = begin; i < end; ++i) {
            if (tokens_[i].isComparison()) {
                ops.push_back(i);
            }
        }
        const auto featureAt = [&](size_t from, size_t to) -> const Feature* {
            return to - from == 1 && tokens_[from].type == TokenType::Ident ? findFeature(tokens_[from].value)
                                                                           : nullptr;
        };
        const auto opOf = [&](size_t at) {
            const std::string& text = tokens_[at].value;
            return text == "=" ? Op::Equal
                   : text == "<" ? Op::Less
                   : text == "<=" ? Op::LessEqual
                   : text == ">" ? Op::Greater
                                 : Op::GreaterEqual;
        };
        const auto isRange = [](const Feature* feature) { return feature && feature->type != FeatureType::Keyword; };
        if (ops.size() == 1) {
            const size_t at = ops.front();
            if (const Feature* left = featureAt(begin, at); isRange(left)) {
                return checked(featureCondition(left, opOf(at), at + 1, end), begin, end);
            }
            if (const Feature* right = featureAt(at + 1, end); isRange(right)) {
                return checked(featureCondition(right, flipped(opOf(at)), begin, at), begin, end);
            }
            reportUnknownName(begin, end);
            return std::nullopt;
        }
        if (ops.size() == 2) {
            const Op low = opOf(ops[0]);
            const Op high = opOf(ops[1]);
            const bool less = (low == Op::Less || low == Op::LessEqual) && (high == Op::Less || high == Op::LessEqual);
            const bool greater =
                (low == Op::Greater || low == Op::GreaterEqual) && (high == Op::Greater || high == Op::GreaterEqual);
            const Feature* middle = featureAt(ops[0] + 1, ops[1]);
            if (!(less || greater) || !isRange(middle)) {
                reportUnknownName(begin, end);
                return std::nullopt;
            }
            std::optional<Condition> from = featureCondition(middle, flipped(low), begin, ops[0]);
            std::optional<Condition> to = featureCondition(middle, high, ops[1] + 1, end);
            if (!from || !to) {
                return checked(std::nullopt, begin, end);
            }
            return Condition::joined(Condition::Kind::And, {std::move(*from), std::move(*to)});
        }
        return std::nullopt;
    }

    // A known feature with a value it cannot take, such as "min-width: 50%", is
    // reported and matches nothing.
    std::optional<Condition> checked(std::optional<Condition> condition, size_t begin, size_t end) {
        if (condition) {
            return condition;
        }
        report("media feature (" + source(begin, end) + ") has a value it cannot take, and matches nothing");
        return Condition::unknown();
    }

    void reportUnknownName(size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) {
            if (tokens_[i].type == TokenType::Ident && !findFeature(tokens_[i].value)) {
                report("unknown media feature \"" + tokens_[i].value + "\" matches nothing");
                return;
            }
        }
    }

    std::optional<Condition> featureCondition(const Feature* feature, Op op, size_t begin, size_t end) {
        Condition condition;
        condition.kind = Condition::Kind::Feature;
        condition.feature = feature;
        condition.op = op;
        if (op == Op::Boolean) {
            return begin >= end ? std::optional<Condition>(std::move(condition)) : std::nullopt;
        }
        std::optional<Value> value = valueOf(*feature, begin, end);
        if (!value) {
            return std::nullopt;
        }
        condition.value = std::move(*value);
        return condition;
    }

    std::optional<Value> valueOf(const Feature& feature, size_t begin, size_t end) const {
        if (begin >= end) {
            return std::nullopt;
        }
        const Tok& token = tokens_[begin];
        const size_t count = end - begin;
        Value value;
        switch (feature.type) {
        case FeatureType::Length:
            if (count != 1 || !(token.type == TokenType::Dimension && isLengthUnit(token.unit)) &&
                                  !(token.type == TokenType::Number && token.number == 0.0)) {
                return std::nullopt;
            }
            value.number = token.number;
            value.unit = token.type == TokenType::Dimension ? token.unit : "px";
            return value;
        case FeatureType::Ratio:
            if (token.type != TokenType::Number || token.number < 0.0) {
                return std::nullopt;
            }
            value.number = token.number;
            if (count == 3 && tokens_[begin + 1].isDelim("/") && tokens_[begin + 2].type == TokenType::Number &&
                tokens_[begin + 2].number >= 0.0) {
                value.denominator = tokens_[begin + 2].number;
            } else if (count != 1) {
                return std::nullopt;
            }
            if (value.number == 0.0 && value.denominator == 0.0) {
                return std::nullopt;
            }
            return value;
        case FeatureType::Resolution:
            if (count != 1 || token.type != TokenType::Dimension || token.number < 0.0) {
                return std::nullopt;
            }
            if (token.unit == "dppx" || token.unit == "x") {
                value.number = token.number;
            } else if (token.unit == "dpi") {
                value.number = token.number / 96.0;
            } else if (token.unit == "dpcm") {
                value.number = token.number * 2.54 / 96.0;
            } else {
                return std::nullopt;
            }
            return value;
        case FeatureType::Integer:
            if (count != 1 || token.type != TokenType::Number || token.number < 0.0 ||
                token.number != std::floor(token.number)) {
                return std::nullopt;
            }
            value.number = token.number;
            return value;
        case FeatureType::Keyword:
            if (count != 1 || token.type != TokenType::Ident ||
                std::find(feature.values.begin(), feature.values.end(), token.value) == feature.values.end()) {
                return std::nullopt;
            }
            value.keyword = token.value;
            return value;
        }
        return std::nullopt;
    }

    std::string_view text_;
    const std::vector<Tok>& tokens_;
    std::vector<std::string>* problems_;
};

std::string tidied(std::string_view text) {
    std::string out;
    bool space = false;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
            space = !out.empty();
            continue;
        }
        if (space) {
            out += ' ';
            space = false;
        }
        out += c;
    }
    return out;
}

} // namespace

MediaQueryList::MediaQueryList() = default;
MediaQueryList::~MediaQueryList() = default;

std::shared_ptr<const MediaQueryList> MediaQueryList::parse(std::string_view text, std::vector<std::string>* problems) {
    auto list = std::make_shared<MediaQueryList>();
    list->text_ = tidied(text);
    const std::vector<Tok> tokens = tokenize(text);
    if (tokens.empty()) {
        return list;
    }
    QueryParser parser(text, tokens, problems);
    size_t begin = 0;
    int depth = 0;
    for (size_t i = 0; i <= tokens.size(); ++i) {
        if (i < tokens.size()) {
            const TokenType type = tokens[i].type;
            depth += type == TokenType::LeftParen || type == TokenType::Function ? 1
                     : type == TokenType::RightParen                              ? -1
                                                                                  : 0;
            if (type != TokenType::Comma || depth > 0) {
                continue;
            }
        }
        std::optional<Condition> query = parser.query(begin, i);
        if (!query) {
            const std::string_view part =
                begin < i ? text.substr(tokens[begin].begin, tokens[i - 1].end - tokens[begin].begin) : "";
            if (problems) {
                problems->push_back("media query \"" + tidied(part) + "\" cannot be parsed and matches nothing");
            }
            query = Condition::fixed(false);
        }
        list->queries_.push_back(std::make_shared<const Condition>(std::move(*query)));
        begin = i + 1;
    }
    return list;
}

std::shared_ptr<const MediaQueryList> MediaQueryList::both(std::shared_ptr<const MediaQueryList> outer,
                                                           std::shared_ptr<const MediaQueryList> inner) {
    if (!outer) {
        return inner;
    }
    if (!inner) {
        return outer;
    }
    auto list = std::make_shared<MediaQueryList>();
    list->queries_ = inner->queries_;
    list->outer_ = inner->outer_ ? both(std::move(outer), inner->outer_) : std::move(outer);
    list->text_ = inner->text_;
    return list;
}

bool MediaQueryList::matches(const MediaEnvironment& environment) const {
    if (outer_ && !outer_->matches(environment)) {
        return false;
    }
    if (queries_.empty()) {
        return true;
    }
    return std::any_of(queries_.begin(), queries_.end(), [&](const std::shared_ptr<const Condition>& query) {
        return query->evaluate(environment) == Truth::True;
    });
}

} // namespace xgu::css
