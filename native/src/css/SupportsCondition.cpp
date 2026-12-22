#include "css/SupportsCondition.h"

#include "css/Selector.h"
#include "css/StyleSheet.h"

#include <algorithm>
#include <string>
#include <vector>

namespace xgu::css {
namespace {

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

bool isNameChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

std::string lowered(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return result;
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && isSpace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isSpace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

// "display: grid", with an !important or without.
bool supportsWrittenDeclaration(std::string_view text) {
    const size_t colon = text.find(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    std::string_view value = trimmed(text.substr(colon + 1));
    if (const size_t mark = value.rfind('!'); mark != std::string_view::npos &&
                                              lowered(trimmed(value.substr(mark + 1))) == "important") {
        value = trimmed(value.substr(0, mark));
    }
    return supportsDeclaration(trimmed(text.substr(0, colon)), value);
}

bool supportsSelector(std::string_view text) {
    const std::optional<SelectorList> list = SelectorList::parse(text);
    return list && list->selectors.size() == 1;
}

class ConditionParser {
public:
    explicit ConditionParser(std::string_view text) : text_(text) {}

    std::optional<bool> whole() {
        const std::optional<bool> result = condition();
        skipSpace();
        return at_ == text_.size() ? result : std::nullopt;
    }

private:
    // not X | X | X and X and ... | X or X or ...
    std::optional<bool> condition() {
        if (takeWord("not")) {
            const std::optional<bool> negated = inParentheses();
            return negated ? std::optional<bool>(!*negated) : std::nullopt;
        }
        std::optional<bool> result = inParentheses();
        const bool all = result && takeWord("and");
        const bool any = result && !all && takeWord("or");
        for (bool more = all || any; result && more; more = takeWord(all ? "and" : "or")) {
            const std::optional<bool> next = inParentheses();
            result = next ? std::optional<bool>(all ? *result && *next : *result || *next) : std::nullopt;
        }
        return result;
    }

    // (condition), (property: value), selector(...), or a function nobody knows.
    std::optional<bool> inParentheses() {
        skipSpace();
        const size_t start = at_;
        while (at_ < text_.size() && isNameChar(text_[at_])) {
            ++at_;
        }
        const std::string function = lowered(text_.substr(start, at_ - start));
        const std::optional<std::string_view> content = parentheses();
        if (!content) {
            return std::nullopt;
        }
        if (!function.empty()) {
            return function == "selector" && supportsSelector(trimmed(*content));
        }
        if (depth_ < kMaxDepth) {
            ConditionParser inner(*content);
            inner.depth_ = depth_ + 1;
            if (const std::optional<bool> nested = inner.whole()) {
                return nested;
            }
        }
        return supportsWrittenDeclaration(*content);
    }

    // What the parentheses at this place hold, which it steps over.
    std::optional<std::string_view> parentheses() {
        if (at_ == text_.size() || text_[at_] != '(') {
            return std::nullopt;
        }
        const size_t start = at_ + 1;
        int depth = 0;
        char quote = 0;
        for (; at_ < text_.size(); ++at_) {
            const char c = text_[at_];
            if (c == '\\') {
                ++at_;
            } else if (quote != 0) {
                quote = c == quote ? 0 : quote;
            } else if (c == '"' || c == '\'') {
                quote = c;
            } else if (c == '(') {
                ++depth;
            } else if (c == ')' && --depth == 0) {
                return text_.substr(start, at_++ - start);
            }
        }
        at_ = text_.size();
        return std::nullopt;
    }

    // A keyword stands apart from the parenthesis after it: "not(...)" is a function.
    bool takeWord(std::string_view word) {
        skipSpace();
        const size_t end = at_ + word.size();
        if (end >= text_.size() || !isSpace(text_[end]) || lowered(text_.substr(at_, word.size())) != word) {
            return false;
        }
        at_ = end;
        return true;
    }

    void skipSpace() {
        while (at_ < text_.size() && isSpace(text_[at_])) {
            ++at_;
        }
    }

    static constexpr int kMaxDepth = 32;

    std::string_view text_;
    size_t at_ = 0;
    int depth_ = 0;
};

} // namespace

std::optional<bool> supportsCondition(std::string_view text) { return ConditionParser(text).whole(); }

bool supportsDeclaration(std::string_view property, std::string_view value) {
    // The parser would take the space around a name away.
    if (property != trimmed(property)) {
        return false;
    }
    DeclarationBlock block;
    std::vector<std::string> warnings; // asking is no mistake, so nothing goes to the log
    return parseDeclaration(property, value, block, &warnings) && !block.empty() && !block.front().important;
}

} // namespace xgu::css
