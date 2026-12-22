#pragma once

#include "css/CssValue.h"
#include "css/Tokenizer.h"

#include <string>
#include <string_view>
#include <vector>

namespace xgu::css {

std::string lowered(std::string_view text);

using Group = std::vector<CssValue>; // space separated components

// A flat list of the tokens that make up one declaration value, with whitespace
// collapsed and functions grouped.
struct ValueParser {
    std::vector<CssValue> components; // space separated
    std::vector<std::vector<CssValue>> groups; // comma separated groups of the above
    std::string error; // why parse() failed, when there is more to say than "cannot parse"

    bool parse(std::string_view text);

private:
    // A calc() folds into one coefficient per unit while it is parsed, because
    // one side of every product in it has to be a plain number.
    struct CalcSum {
        bool isNumber = true;
        double number = 0.0;
        std::vector<Length> terms; // at most one per unit
    };
    static constexpr int kMaxDepth = 32;

    bool parseGroup(Tokenizer& tokenizer, Token& token, std::vector<CssValue>& out);
    bool parseComponent(Tokenizer& tokenizer, Token& token, CssValue& out);
    bool parseFunction(Tokenizer& tokenizer, const std::string& name, CssValue& out);
    bool parseCalc(Tokenizer& tokenizer, CssValue& out);
    // What a folded calc() is: a number, one length, or a sum of lengths.
    bool finishCalc(const CalcSum& sum, CssValue& out);
    bool parseMinMax(Tokenizer& tokenizer, const std::string& name, CssValue& out);
    bool parseCalcSum(Tokenizer& tokenizer, Token& token, CalcSum& out);
    bool parseCalcProduct(Tokenizer& tokenizer, Token& token, CalcSum& out);
    bool parseCalcFactor(Tokenizer& tokenizer, Token& token, CalcSum& out);
    bool fail(const char* message) {
        if (error.empty()) {
            error = message;
        }
        return false;
    }

    int depth_ = 0;
};

} // namespace xgu::css
