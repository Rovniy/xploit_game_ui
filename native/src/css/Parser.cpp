// CSS parser for the engine's property subset: tokenizes, parses rules and
// declarations, expands shorthands and normalises values into CssValue.
//
// Deliberately not a full CSS parser (see docs/css-support.md): unknown
// properties, at-rules and unsupported values are dropped with a warning
// instead of being preserved.

#include "css/StyleSheet.h"

#include "css/Grid.h"
#include "css/SupportsCondition.h"
#include "css/Tokenizer.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <optional>
#include <unordered_map>
#include <utility>

namespace xgu::css {
namespace {

std::string lowered(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

uint8_t clampChannel(double value) {
    return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0, 255.0)));
}

uint8_t alphaFromUnit(double value) {
    return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
}

bool hexValue(char c, int& out) {
    if (c >= '0' && c <= '9') {
        out = c - '0';
    } else if (c >= 'a' && c <= 'f') {
        out = c - 'a' + 10;
    } else if (c >= 'A' && c <= 'F') {
        out = c - 'A' + 10;
    } else {
        return false;
    }
    return true;
}

bool parseHexColor(std::string_view hex, Color& out) {
    const auto component = [&](size_t index, bool doubled) -> int {
        int high = 0;
        int low = 0;
        if (doubled) {
            if (!hexValue(hex[index], high)) {
                return -1;
            }
            return high * 16 + high;
        }
        if (!hexValue(hex[index], high) || !hexValue(hex[index + 1], low)) {
            return -1;
        }
        return high * 16 + low;
    };
    int r = -1, g = -1, b = -1, a = 255;
    if (hex.size() == 3 || hex.size() == 4) {
        r = component(0, true);
        g = component(1, true);
        b = component(2, true);
        if (hex.size() == 4) {
            a = component(3, true);
        }
    } else if (hex.size() == 6 || hex.size() == 8) {
        r = component(0, false);
        g = component(2, false);
        b = component(4, false);
        if (hex.size() == 8) {
            a = component(6, false);
        }
    } else {
        return false;
    }
    if (r < 0 || g < 0 || b < 0 || a < 0) {
        return false;
    }
    out = Color::rgba(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b),
                      static_cast<uint8_t>(a));
    return true;
}

// hsl() with h in degrees and s/l in percent.
Color hslToRgb(double h, double s, double l, double alpha) {
    h = std::fmod(std::fmod(h, 360.0) + 360.0, 360.0) / 360.0;
    s = std::clamp(s, 0.0, 1.0);
    l = std::clamp(l, 0.0, 1.0);
    const auto hueToRgb = [](double p, double q, double t) {
        if (t < 0) t += 1;
        if (t > 1) t -= 1;
        if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
        if (t < 1.0 / 2.0) return q;
        if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
        return p;
    };
    double r = l, g = l, b = l;
    if (s > 0.0) {
        const double q = l < 0.5 ? l * (1.0 + s) : l + s - l * s;
        const double p = 2.0 * l - q;
        r = hueToRgb(p, q, h + 1.0 / 3.0);
        g = hueToRgb(p, q, h);
        b = hueToRgb(p, q, h - 1.0 / 3.0);
    }
    return Color::rgba(clampChannel(r * 255.0), clampChannel(g * 255.0), clampChannel(b * 255.0),
                       alphaFromUnit(alpha));
}

// --- component values --------------------------------------------------------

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

// "1e99px" must not turn into an infinity that then spreads through the layout.
double bounded(double number) { return std::clamp(number, -1e10, 1e10); }

Length lengthFromToken(const Token& token, bool& ok) {
    ok = true;
    if (token.type == TokenType::Number) {
        return Length::number(static_cast<float>(bounded(token.number)));
    }
    if (token.type == TokenType::Percentage) {
        return Length::percent(static_cast<float>(bounded(token.number)));
    }
    if (token.type == TokenType::Dimension) {
        const std::string unit = lowered(token.unit);
        const float value = static_cast<float>(bounded(token.number));
        if (unit == "px") return Length{value, LengthUnit::Px};
        if (unit == "em") return Length{value, LengthUnit::Em};
        if (unit == "rem") return Length{value, LengthUnit::Rem};
        if (unit == "vw") return Length{value, LengthUnit::Vw};
        if (unit == "vh") return Length{value, LengthUnit::Vh};
        if (unit == "vmin") return Length{value, LengthUnit::Vmin};
        if (unit == "vmax") return Length{value, LengthUnit::Vmax};
        // pt/pc/cm/mm/in are converted to px at the CSS reference of 96dpi.
        if (unit == "pt") return Length{value * 96.0f / 72.0f, LengthUnit::Px};
        if (unit == "pc") return Length{value * 16.0f, LengthUnit::Px};
        if (unit == "in") return Length{value * 96.0f, LengthUnit::Px};
        if (unit == "cm") return Length{value * 96.0f / 2.54f, LengthUnit::Px};
        if (unit == "mm") return Length{value * 96.0f / 25.4f, LengthUnit::Px};
        // Angles become plain numbers in degrees; only transform functions use them.
        if (unit == "deg") return Length::number(value);
        if (unit == "rad") return Length::number(value * 180.0f / 3.14159265358979323846f);
        if (unit == "grad") return Length::number(value * 0.9f);
        if (unit == "turn") return Length::number(value * 360.0f);
        // Times keep their own unit so a duration can be told from a count, and
        // they are normalised to seconds here.
        if (unit == "s") return Length{value, LengthUnit::Seconds};
        if (unit == "ms") return Length{value / 1000.0f, LengthUnit::Seconds};
        if (unit == "fr") return Length{value, LengthUnit::Fr};
    }
    ok = false;
    return Length::zero();
}

bool ValueParser::parseCalcFactor(Tokenizer& tokenizer, Token& token, CalcSum& out) {
    if (token.type == TokenType::LeftParen ||
        (token.type == TokenType::Function && lowered(token.value) == "calc")) {
        if (++depth_ > kMaxDepth) {
            return fail("calc() is nested too deeply");
        }
        token = tokenizer.nextSkippingSpace();
        if (!parseCalcSum(tokenizer, token, out)) {
            return false;
        }
        --depth_;
        if (token.type != TokenType::RightParen && token.type != TokenType::EndOfFile) {
            return fail("')' expected in calc()");
        }
        token = tokenizer.nextSkippingSpace();
        return true;
    }
    bool ok = false;
    const Length length = lengthFromToken(token, ok);
    if (!ok || length.unit == LengthUnit::Fr) {
        return fail("calc() takes numbers, lengths and percentages");
    }
    out = CalcSum{};
    if (length.unit == LengthUnit::Number) {
        out.number = token.type == TokenType::Number ? bounded(token.number) : length.value;
    } else {
        out.isNumber = false;
        out.terms.push_back(length);
    }
    token = tokenizer.nextSkippingSpace();
    return true;
}

bool ValueParser::parseCalcProduct(Tokenizer& tokenizer, Token& token, CalcSum& out) {
    if (!parseCalcFactor(tokenizer, token, out)) {
        return false;
    }
    while (token.isDelim('*') || token.isDelim('/')) {
        const bool divide = token.isDelim('/');
        token = tokenizer.nextSkippingSpace();
        CalcSum right;
        if (!parseCalcFactor(tokenizer, token, right)) {
            return false;
        }
        if (divide ? !right.isNumber : (!out.isNumber && !right.isNumber)) {
            return fail(divide ? "calc() can only divide by a number" : "calc() can only multiply by a number");
        }
        if (divide && right.number == 0.0) {
            return fail("division by zero in calc()");
        }
        if (out.isNumber && !right.isNumber) {
            std::swap(out, right); // 2 * 10px is 10px * 2
        }
        const double factor = divide ? 1.0 / right.number : right.number;
        out.number = bounded(out.number * factor);
        for (Length& term : out.terms) {
            term.value = static_cast<float>(bounded(term.value * factor));
        }
    }
    return true;
}

bool ValueParser::parseCalcSum(Tokenizer& tokenizer, Token& token, CalcSum& out) {
    if (!parseCalcProduct(tokenizer, token, out)) {
        return false;
    }
    while (token.isDelim('+') || token.isDelim('-')) {
        const float sign = token.isDelim('-') ? -1.0f : 1.0f;
        token = tokenizer.nextSkippingSpace();
        CalcSum right;
        if (!parseCalcProduct(tokenizer, token, right)) {
            return false;
        }
        if (out.isNumber != right.isNumber) {
            return fail("calc() cannot add a number to a length");
        }
        out.number += sign * right.number;
        for (const Length& term : right.terms) {
            const auto same = std::find_if(out.terms.begin(), out.terms.end(),
                                           [&term](const Length& other) { return other.unit == term.unit; });
            if (same != out.terms.end()) {
                same->value += sign * term.value;
            } else {
                out.terms.push_back(Length{sign * term.value, term.unit});
            }
        }
    }
    return true;
}

bool ValueParser::parseCalc(Tokenizer& tokenizer, CssValue& out) {
    Token token = tokenizer.nextSkippingSpace();
    CalcSum sum;
    if (!parseCalcSum(tokenizer, token, sum)) {
        return false;
    }
    if (token.type != TokenType::RightParen && token.type != TokenType::EndOfFile) {
        // "10px -5px" is two numbers, not a subtraction.
        return fail("calc() needs an operator between its values, with spaces around + and -");
    }
    return finishCalc(sum, out);
}

bool ValueParser::finishCalc(const CalcSum& sum, CssValue& out) {
    if (sum.isNumber) {
        out = CssValue::makeNumber(static_cast<float>(sum.number));
        out.text = "calc"; // for what takes whole numbers only, and rounds one from here
        return true;
    }
    std::vector<CssValue> terms;
    bool time = false;
    for (const Length& term : sum.terms) {
        if (term.value != 0.0f) {
            time = time || term.unit == LengthUnit::Seconds;
            terms.push_back(CssValue::makeLength(term));
        }
    }
    if (terms.size() <= 1) {
        out = CssValue::makeLength(terms.empty() ? Length{0.0f, sum.terms.front().unit} : terms.front().length);
        return true;
    }
    if (time) {
        return fail("calc() cannot add a time to a length");
    }
    // A percentage in it is resolved once the size it is a share of is known.
    out = CssValue::makeCalc(std::move(terms));
    return true;
}

bool ValueParser::parseMinMax(Tokenizer& tokenizer, const std::string& name, CssValue& out) {
    if (++depth_ > kMaxDepth) {
        return fail("functions are nested too deeply");
    }
    const auto hasPercent = [](const CssValue& value) {
        return (value.isLength() && value.length.isPercent()) ||
               (value.isCalc() && std::any_of(value.items.begin(), value.items.end(), [](const CssValue& term) {
                    return term.length.isPercent();
                }));
    };
    std::vector<CssValue> arguments;
    bool numbers = false;
    bool lengths = false;
    Token token = tokenizer.nextSkippingSpace();
    for (;;) {
        CssValue argument;
        if (token.type == TokenType::Function &&
            (lowered(token.value) == "min" || lowered(token.value) == "max" || lowered(token.value) == "clamp")) {
            if (!parseMinMax(tokenizer, lowered(token.value), argument)) {
                return false;
            }
            token = tokenizer.nextSkippingSpace();
        } else {
            CalcSum sum;
            if (!parseCalcSum(tokenizer, token, sum) || !finishCalc(sum, argument)) {
                return false;
            }
        }
        if (hasPercent(argument)) {
            return fail("min(), max() and clamp() take no percentage: use min-width and max-width");
        }
        const bool number = argument.isLength() && argument.length.unit == LengthUnit::Number;
        numbers = numbers || (number && argument.length.value != 0.0f);
        lengths = lengths || !number;
        arguments.push_back(std::move(argument));
        if (token.type != TokenType::Comma) {
            break;
        }
        token = tokenizer.nextSkippingSpace();
    }
    if (token.type != TokenType::RightParen && token.type != TokenType::EndOfFile) {
        return fail("min(), max() and clamp() take values separated by commas");
    }
    if (numbers && lengths) {
        return fail("min(), max() and clamp() cannot mix numbers and lengths");
    }
    if (name == "clamp" && arguments.size() != 3) {
        return fail("clamp() takes a minimum, a value and a maximum");
    }
    --depth_;
    out = CssValue::makeFunction(Atom(name), std::move(arguments));
    return true;
}

bool ValueParser::parseFunction(Tokenizer& tokenizer, const std::string& name, CssValue& out) {
    const std::string lowerName = lowered(name);
    if (lowerName == "calc") {
        return parseCalc(tokenizer, out);
    }
    if (lowerName == "min" || lowerName == "max" || lowerName == "clamp") {
        return parseMinMax(tokenizer, lowerName, out);
    }
    if (++depth_ > kMaxDepth) {
        return fail("functions are nested too deeply");
    }
    std::vector<CssValue> arguments;
    Token token = tokenizer.nextSkippingSpace();
    while (token.type != TokenType::RightParen && token.type != TokenType::EndOfFile) {
        if (token.type == TokenType::Comma || (token.isDelim('/') && lowerName != "inset")) {
            token = tokenizer.nextSkippingSpace();
            continue;
        }
        if (token.type == TokenType::Delim && !token.isDelim('/')) {
            return fail("arithmetic needs calc()");
        }
        CssValue argument;
        if (!parseComponent(tokenizer, token, argument)) {
            return false;
        }
        arguments.push_back(std::move(argument));
        token = tokenizer.nextSkippingSpace();
    }
    --depth_;

    // Colour functions collapse into a Color value right away.
    const bool isColorFunction =
        lowerName == "rgb" || lowerName == "rgba" || lowerName == "hsl" || lowerName == "hsla";
    if (isColorFunction && !std::all_of(arguments.begin(), arguments.end(),
                                        [](const CssValue& argument) { return argument.isLength(); })) {
        return false;
    }
    if (lowerName == "rgb" || lowerName == "rgba") {
        if (arguments.size() < 3) {
            return false;
        }
        const auto channel = [&](size_t i) {
            const Length& length = arguments[i].length;
            return length.unit == LengthUnit::Percent ? clampChannel(length.value * 255.0 / 100.0)
                                                      : clampChannel(length.value);
        };
        uint8_t alpha = 255;
        if (arguments.size() >= 4) {
            const Length& length = arguments[3].length;
            alpha = length.unit == LengthUnit::Percent ? alphaFromUnit(length.value / 100.0) : alphaFromUnit(length.value);
        }
        out = CssValue::makeColor(Color::rgba(channel(0), channel(1), channel(2), alpha));
        return true;
    }
    if (lowerName == "hsl" || lowerName == "hsla") {
        if (arguments.size() < 3) {
            return false;
        }
        const double alpha = arguments.size() >= 4 ? (arguments[3].length.unit == LengthUnit::Percent
                                                          ? arguments[3].length.value / 100.0
                                                          : arguments[3].length.value)
                                                   : 1.0;
        out = CssValue::makeColor(hslToRgb(arguments[0].length.value, arguments[1].length.value / 100.0,
                                           arguments[2].length.value / 100.0, alpha));
        return true;
    }
    out = CssValue::makeFunction(Atom(lowerName), std::move(arguments));
    return true;
}

bool ValueParser::parseComponent(Tokenizer& tokenizer, Token& token, CssValue& out) {
    switch (token.type) {
    case TokenType::Ident: {
        const std::string name = lowered(token.value);
        Color color;
        if (namedColor(name, color)) {
            out = CssValue::makeColor(color);
        } else {
            out = CssValue::makeKeyword(Atom(name));
        }
        out.text = token.value;
        return true;
    }
    case TokenType::Hash: {
        Color color;
        if (!parseHexColor(token.value, color)) {
            return false;
        }
        out = CssValue::makeColor(color);
        return true;
    }
    case TokenType::Number:
    case TokenType::Percentage:
    case TokenType::Dimension: {
        bool ok = false;
        const Length length = lengthFromToken(token, ok);
        if (!ok) {
            return false;
        }
        out = CssValue::makeLength(length);
        return true;
    }
    case TokenType::String:
        out = CssValue::makeString(token.value);
        return true;
    case TokenType::Url:
        out = CssValue::makeUrl(token.value);
        return true;
    case TokenType::Function:
        return parseFunction(tokenizer, token.value, out);
    case TokenType::Delim:
        // '/' separates e.g. border-radius or background position/size; keep it
        // as a keyword so shorthand handlers can see it.
        out = CssValue::makeKeyword(Atom(token.value));
        return true;
    case TokenType::LeftBracket: {
        // [name name]: the names of a line of a grid, a function named "[".
        std::vector<CssValue> names;
        for (token = tokenizer.nextSkippingSpace(); token.type == TokenType::Ident;
             token = tokenizer.nextSkippingSpace()) {
            CssValue name = CssValue::makeKeyword(Atom(token.value));
            name.text = token.value;
            names.push_back(std::move(name));
        }
        if (token.type != TokenType::RightBracket) {
            return fail("line names are identifiers between [ and ]");
        }
        out = CssValue::makeFunction(Atom("["), std::move(names));
        return true;
    }
    default:
        return false;
    }
}

bool ValueParser::parseGroup(Tokenizer& tokenizer, Token& token, std::vector<CssValue>& out) {
    while (token.type != TokenType::EndOfFile && token.type != TokenType::Comma) {
        CssValue component;
        if (!parseComponent(tokenizer, token, component)) {
            return false;
        }
        out.push_back(std::move(component));
        token = tokenizer.nextSkippingSpace();
    }
    return true;
}

bool ValueParser::parse(std::string_view text) {
    Tokenizer tokenizer(text);
    Token token = tokenizer.nextSkippingSpace();
    while (token.type != TokenType::EndOfFile) {
        std::vector<CssValue> group;
        if (!parseGroup(tokenizer, token, group)) {
            return false;
        }
        if (!group.empty()) {
            groups.push_back(std::move(group));
        }
        if (token.type == TokenType::Comma) {
            token = tokenizer.nextSkippingSpace();
        }
    }
    if (!groups.empty()) {
        components = groups.front();
    }
    return !groups.empty();
}

// --- per-property validation ---------------------------------------------------

using Group = std::vector<CssValue>; // space separated components

bool isKeywordIn(const CssValue& value, std::initializer_list<std::string_view> allowed) {
    return value.isKeyword() && std::find(allowed.begin(), allowed.end(), value.keyword.view()) != allowed.end();
}

bool isNumber(const CssValue& value) { return value.isLength() && value.length.unit == LengthUnit::Number; }

bool isTime(const CssValue& value) { return value.isLength() && value.length.unit == LengthUnit::Seconds; }

// An identifier, as opposed to a delimiter such as '/', which is a keyword too.
// A name may happen to be a colour: an animation called "gold" is fine.
bool isName(const CssValue& value) {
    return (value.isKeyword() || value.isColor()) && !value.text.empty();
}

// A name in the case it was written in.
CssValue makeName(const CssValue& value) {
    return CssValue::makeKeyword(Atom(value.text));
}

// A length in any unit, a percentage, 0, or a calc() of lengths.
bool acceptsLength(const CssValue& value, bool allowAuto, bool allowNegative) {
    if (value.isKeyword()) {
        return allowAuto && value.isKeyword("auto");
    }
    if (value.isCalc() || isMinMax(value)) {
        return true; // a negative result is clamped when it is known
    }
    if (!value.isLength() || value.length.unit == LengthUnit::Seconds || value.length.unit == LengthUnit::Fr) {
        return false;
    }
    if (value.length.unit == LengthUnit::Number && value.length.value != 0.0f) {
        return false; // only 0 may be unitless
    }
    return allowNegative || value.length.value >= 0.0f;
}

// text-shadow and box-shadow: `none`, or comma separated layers of lengths with
// an optional colour before or after them. Each layer becomes a list of exactly
// `lengthCount` lengths, followed by the colour when one was given (no colour
// means currentColor) and, for box-shadow, by `inset`.
bool normalizeShadow(const std::vector<Group>& groups, size_t lengthCount, bool allowInset, CssValue& out) {
    if (groups.size() == 1 && groups.front().size() == 1 && groups.front().front().isKeyword("none")) {
        out = groups.front().front();
        return true;
    }
    std::vector<CssValue> layers;
    for (const Group& group : groups) {
        std::vector<CssValue> layer;
        std::optional<CssValue> color;
        bool sawColor = false;
        bool sawInset = false;
        bool lengthsDone = false;
        for (const CssValue& component : group) {
            if (acceptsLength(component, false, true)) {
                if (lengthsDone || layer.size() == lengthCount ||
                    (component.isLength() && component.length.isPercent())) {
                    return false; // the lengths have to be one uninterrupted run
                }
                layer.push_back(component);
                continue;
            }
            lengthsDone = !layer.empty();
            if (allowInset && !sawInset && component.isKeyword("inset")) {
                sawInset = true;
                continue;
            }
            const bool isColor = component.isColor() || component.isKeyword("currentcolor");
            if (!isColor || sawColor) {
                return false;
            }
            sawColor = true;
            if (!component.isKeyword()) {
                color = component;
            }
        }
        if (layer.size() < 2 || (layer.size() > 2 && layer[2].isLength() && layer[2].length.value < 0.0f)) {
            return false; // both offsets are required, and a blur cannot be negative
        }
        while (layer.size() < lengthCount) {
            layer.push_back(CssValue::makeLength(Length::zero()));
        }
        if (color) {
            layer.push_back(*color);
        }
        if (sawInset) {
            layer.push_back(CssValue::makeKeyword(Atom("inset")));
        }
        layers.push_back(CssValue::makeList(std::move(layer)));
    }
    out = CssValue::makeList(std::move(layers));
    return true;
}

// Every family becomes a list of one name, so that the value reads back with
// commas. The words of an unquoted name ("Segoe UI") are joined.
bool normalizeFontFamily(const std::vector<Group>& groups, CssValue& out) {
    std::vector<CssValue> families;
    for (const Group& group : groups) {
        CssValue family;
        if (group.size() == 1 && group.front().type == ValueType::String) {
            family = group.front();
        } else {
            std::string name;
            for (const CssValue& word : group) {
                if (!isName(word)) {
                    return false;
                }
                name += (name.empty() ? "" : " ") + word.text;
            }
            family = group.size() == 1 ? CssValue::makeKeyword(Atom(name)) : CssValue::makeString(name);
            if (isKeywordIn(group.front(), {"serif", "sans-serif", "monospace", "cursive", "fantasy", "system-ui"})) {
                family = CssValue::makeKeyword(group.front().keyword);
            }
        }
        families.push_back(CssValue::makeList({std::move(family)}));
    }
    out = CssValue::makeList(std::move(families));
    return true;
}

bool isTimingFunction(const CssValue& value) {
    if (value.type == ValueType::Function && value.keyword.view() == "cubic-bezier") {
        // The x of both control points is a share of the time, so it has to stay
        // within it; y may overshoot.
        return value.items.size() == 4 && std::all_of(value.items.begin(), value.items.end(), isNumber) &&
               value.items[0].length.value >= 0.0f && value.items[0].length.value <= 1.0f &&
               value.items[2].length.value >= 0.0f && value.items[2].length.value <= 1.0f;
    }
    return isKeywordIn(value, {"linear", "ease", "ease-in", "ease-out", "ease-in-out"});
}

bool isDuration(const CssValue& value) { return isTime(value) && value.length.value >= 0.0f; }

bool isDirection(const CssValue& value) {
    return isKeywordIn(value, {"normal", "reverse", "alternate", "alternate-reverse"});
}

bool isFillMode(const CssValue& value) { return isKeywordIn(value, {"none", "forwards", "backwards", "both"}); }

bool isIterationCount(const CssValue& value) {
    return value.isKeyword("infinite") || (isNumber(value) && value.length.value >= 0.0f);
}

// transition: [<property>] <duration> [<timing>] [<delay>], ...
bool normalizeTransition(const std::vector<Group>& groups, CssValue& out) {
    if (groups.size() == 1 && groups.front().size() == 1 && groups.front().front().isKeyword("none")) {
        out = groups.front().front();
        return true;
    }
    std::vector<CssValue> layers;
    for (const Group& group : groups) {
        int times = 0;
        bool sawTiming = false;
        bool sawProperty = false;
        for (const CssValue& component : group) {
            if (times == 0 ? isDuration(component) : (times == 1 && isTime(component))) {
                ++times;
            } else if (!sawTiming && isTimingFunction(component)) {
                sawTiming = true;
            } else if (!sawProperty && isName(component)) {
                sawProperty = true;
            } else {
                return false;
            }
        }
        layers.push_back(CssValue::makeList(group));
    }
    out = CssValue::makeList(std::move(layers));
    return true;
}

// animation: the components in any order. Only a name is left to say after the
// keywords have been taken, so a name that is also a keyword has to come last.
bool normalizeAnimation(const Group& group, CssValue& out) {
    if (group.size() == 1 && group.front().isKeyword("none")) {
        out = group.front();
        return true;
    }
    std::vector<CssValue> components;
    int times = 0;
    bool sawTiming = false, sawCount = false, sawDirection = false, sawFill = false, sawName = false;
    for (const CssValue& component : group) {
        CssValue normalized = component;
        if (times == 0 ? isDuration(component) : (times == 1 && isTime(component))) {
            ++times;
        } else if (!sawTiming && isTimingFunction(component)) {
            sawTiming = true;
        } else if (!sawCount && isIterationCount(component)) {
            sawCount = true;
        } else if (!sawDirection && isDirection(component)) {
            sawDirection = true;
        } else if (!sawFill && isFillMode(component)) {
            sawFill = true;
        } else if (!sawName && component.type == ValueType::String) {
            normalized = CssValue::makeKeyword(Atom(component.text));
            sawName = true;
        } else if (!sawName && isName(component) && !isKeywordIn(component, {"running", "paused"})) {
            normalized = makeName(component);
            sawName = true;
        } else if (!component.isKeyword("running")) {
            return false;
        }
        components.push_back(std::move(normalized));
    }
    out = CssValue::makeList(std::move(components));
    return true;
}

// The longhands of transition and animation: one component per comma.
bool normalizeTimingList(PropertyId property, const std::vector<Group>& groups, CssValue& out) {
    std::vector<CssValue> layers;
    for (const Group& group : groups) {
        if (group.size() != 1) {
            return false;
        }
        CssValue item = group.front();
        bool valid = false;
        switch (property) {
        case PropertyId::TransitionProperty:
            valid = isName(item);
            break;
        case PropertyId::AnimationName:
            valid = isName(item) || item.type == ValueType::String;
            if (valid && !item.isKeyword("none")) {
                item = CssValue::makeKeyword(Atom(item.text));
            }
            break;
        case PropertyId::TransitionDuration:
        case PropertyId::AnimationDuration:
            valid = isDuration(item);
            break;
        case PropertyId::TransitionDelay:
        case PropertyId::AnimationDelay:
            valid = isTime(item);
            break;
        case PropertyId::TransitionTimingFunction:
        case PropertyId::AnimationTimingFunction:
            valid = isTimingFunction(item);
            break;
        case PropertyId::AnimationIterationCount:
            valid = isIterationCount(item);
            break;
        case PropertyId::AnimationDirection:
            valid = isDirection(item);
            break;
        case PropertyId::AnimationFillMode:
            valid = isFillMode(item);
            break;
        default:
            break;
        }
        if (!valid) {
            return false;
        }
        layers.push_back(CssValue::makeList({std::move(item)}));
    }
    out = CssValue::makeList(std::move(layers));
    return true;
}

// background-position and transform-origin: always two lengths, x then y. The
// keywords say which axis they belong to, so "top left" is "left top".
bool normalizePosition(const Group& components, CssValue& out) {
    if (components.empty() || components.size() > 2) {
        return false;
    }
    const auto isHorizontal = [](const CssValue& value) { return isKeywordIn(value, {"left", "right"}); };
    const auto isVertical = [](const CssValue& value) { return isKeywordIn(value, {"top", "bottom"}); };
    CssValue x = components.front();
    CssValue y = components.size() > 1 ? components[1] : CssValue::makeKeyword(Atom("center"));
    if (isVertical(x) || isHorizontal(y)) {
        if (!x.isKeyword() || !y.isKeyword()) {
            return false; // "top 10px": only keywords may be swapped
        }
        std::swap(x, y);
    }
    if (isVertical(x) || isHorizontal(y)) {
        return false; // "top bottom"
    }
    for (CssValue* axis : {&x, &y}) {
        if (axis->isKeyword("center")) {
            *axis = CssValue::makeLength(Length::percent(50.0f));
        } else if (isKeywordIn(*axis, {"left", "top"})) {
            *axis = CssValue::makeLength(Length::percent(0.0f));
        } else if (isKeywordIn(*axis, {"right", "bottom"})) {
            *axis = CssValue::makeLength(Length::percent(100.0f));
        } else if (!acceptsLength(*axis, false, true)) {
            return false;
        }
    }
    out = CssValue::makeList({std::move(x), std::move(y)});
    return true;
}

bool isGradientColor(const CssValue& value) { return value.isColor() || value.isKeyword("currentcolor"); }

// "at <position>" in the head of a radial or conic gradient becomes two lengths.
// False when there is something else after the `at`.
bool normalizeGradientCenter(std::vector<CssValue>& items) {
    const auto at = std::find_if(items.begin(), items.end(), [](const CssValue& item) { return item.isKeyword("at"); });
    if (at == items.end()) {
        return true;
    }
    const auto end = std::find_if(at, items.end(), isGradientColor);
    CssValue center;
    if (!normalizePosition(Group(at + 1, end), center)) {
        return false;
    }
    const auto rest = items.erase(at + 1, end);
    items.insert(rest, center.items.begin(), center.items.end());
    return true;
}

// conic-gradient([from <angle>] [at <position>], <color> [<position> [<position>]], ...)
bool normalizeConicGradient(CssValue function, CssValue& out) {
    std::vector<CssValue>& items = function.items;
    if (!normalizeGradientCenter(items)) {
        return false;
    }
    size_t i = 0;
    if (items.size() > 1 && items[0].isKeyword("from")) {
        if (!isNumber(items[1])) {
            return false;
        }
        i = 2;
    }
    if (i < items.size() && items[i].isKeyword("at")) {
        i += 3;
    }
    size_t stops = 0;
    size_t positions = 0;
    for (; i < items.size(); ++i) {
        if (isGradientColor(items[i])) {
            ++stops;
            positions = 0;
        } else if (stops == 0 || ++positions > 2 ||
                   !(isNumber(items[i]) || (items[i].isLength() && items[i].length.isPercent()))) {
            return false;
        }
    }
    if (stops < 2) {
        return false;
    }
    out = std::move(function);
    return true;
}

// background-image and mask-image.
bool normalizeImage(const CssValue& value, CssValue& out) {
    if (value.isKeyword("none") || value.type == ValueType::Url) {
        out = value;
        return true;
    }
    if (value.type != ValueType::Function) {
        return false;
    }
    const std::string_view name = value.keyword.view();
    if (name == "conic-gradient") {
        return normalizeConicGradient(value, out);
    }
    if (name != "linear-gradient" && name != "radial-gradient") {
        return false;
    }
    out = value;
    if (name == "radial-gradient" && !normalizeGradientCenter(out.items)) {
        out = value; // an unusual position is ignored, like the size keywords
    }
    return true;
}

// filter and backdrop-filter: functions that apply one after the other.
bool normalizeFilter(const Group& components, CssValue& out) {
    std::vector<CssValue> functions;
    for (const CssValue& component : components) {
        if (component.type != ValueType::Function) {
            return false;
        }
        CssValue function = component;
        const std::string_view name = function.keyword.view();
        if (name == "drop-shadow") {
            CssValue shadow;
            if (!normalizeShadow({function.items}, 3, false, shadow) || shadow.isKeyword()) {
                return false;
            }
            function.items = shadow.items.front().items;
        } else if (function.items.size() > 1) {
            return false;
        } else if (!function.items.empty()) {
            const CssValue& argument = function.items.front();
            const bool percent = argument.isLength() && argument.length.isPercent();
            if (name == "blur") {
                if (percent || !acceptsLength(argument, false, false)) {
                    return false;
                }
            } else if (!isNumber(argument) && (!percent || name == "hue-rotate")) {
                return false;
            } else if (name != "hue-rotate" && argument.length.value < 0.0f) {
                return false;
            }
        }
        static constexpr std::string_view kNames[] = {"blur",   "brightness", "contrast", "drop-shadow", "grayscale",
                                                      "invert", "hue-rotate", "opacity",  "saturate",    "sepia"};
        if (std::find(std::begin(kNames), std::end(kNames), name) == std::end(kNames)) {
            return false;
        }
        functions.push_back(std::move(function));
    }
    out = CssValue::makeList(std::move(functions));
    return true;
}

// clip-path: one basic shape, which is measured by the border box.
bool normalizeClipPath(const Group& components, CssValue& out) {
    if (components.size() > 2 || (components.size() == 2 && !components[1].isKeyword("border-box")) ||
        components.front().type != ValueType::Function) {
        return false;
    }
    CssValue shape = components.front();
    const std::string_view name = shape.keyword.view();
    std::vector<CssValue>& items = shape.items;
    const auto areLengths = [](auto first, auto last, bool allowNegative) {
        return std::all_of(first, last, [allowNegative](const CssValue& item) {
            return acceptsLength(item, false, allowNegative);
        });
    };
    const auto find = [&items](std::string_view word) {
        return std::find_if(items.begin(), items.end(), [word](const CssValue& item) { return item.isKeyword(word); });
    };
    if (name == "polygon") {
        const auto points = items.begin() + (!items.empty() && isKeywordIn(items.front(), {"nonzero", "evenodd"}));
        const auto count = items.end() - points;
        if (count == 0 || count % 2 != 0 || !areLengths(points, items.end(), true)) {
            return false;
        }
    } else if (name == "inset") {
        const auto upToFour = [](auto first, auto last) { return last - first >= 1 && last - first <= 4; };
        const auto round = find("round");
        if (!upToFour(items.begin(), round) || !areLengths(items.begin(), round, true)) {
            return false;
        }
        if (round != items.end()) {
            const auto slash = find("/");
            if (!upToFour(round + 1, slash) || !areLengths(round + 1, slash, false) ||
                (slash != items.end() &&
                 (!upToFour(slash + 1, items.end()) || !areLengths(slash + 1, items.end(), false)))) {
                return false;
            }
        }
    } else if (name == "circle" || name == "ellipse") {
        const auto at = find("at");
        const auto radii = at - items.begin();
        if (radii != 0 && radii != (name == "circle" ? 1 : 2)) {
            return false;
        }
        if (!std::all_of(items.begin(), at, [](const CssValue& item) {
                return isKeywordIn(item, {"closest-side", "farthest-side"}) || acceptsLength(item, false, false);
            })) {
            return false;
        }
        if (at != items.end()) {
            CssValue center;
            if (!normalizePosition(Group(at + 1, items.end()), center)) {
                return false;
            }
            items.erase(at + 1, items.end());
            items.insert(items.end(), center.items.begin(), center.items.end());
        }
    } else {
        return false;
    }
    out = std::move(shape);
    return true;
}

// The 3D forms authors write out of habit become their 2D part; what has no 2D
// meaning is refused, because half of a transform is worse than none.
bool normalizeTransform(const Group& components, CssValue& out) {
    std::vector<CssValue> functions;
    for (const CssValue& component : components) {
        if (component.type != ValueType::Function || component.items.empty() ||
            !std::all_of(component.items.begin(), component.items.end(), [](const CssValue& argument) {
                return argument.isCalc() || isMinMax(argument) ||
                       (argument.isLength() && argument.length.unit != LengthUnit::Seconds &&
                        argument.length.unit != LengthUnit::Fr);
            })) {
            return false;
        }
        CssValue function = component;
        const std::string_view name = component.keyword.view();
        if (name == "translatez") {
            continue;
        }
        if (name == "translate3d" || name == "scale3d") {
            if (component.items.size() != 3) {
                return false;
            }
            function.keyword = Atom(name == "translate3d" ? "translate" : "scale");
            function.items.pop_back();
        } else if (name == "rotatez") {
            function.keyword = Atom("rotate");
        } else if (name == "matrix" ? component.items.size() != 6
                                    : name != "translate" && name != "translatex" && name != "translatey" &&
                                          name != "scale" && name != "scalex" && name != "scaley" &&
                                          name != "rotate" && name != "skew" && name != "skewx" && name != "skewy") {
            return false;
        }
        functions.push_back(std::move(function));
    }
    out = functions.empty() ? CssValue::makeKeyword(Atom("none")) : CssValue::makeList(std::move(functions));
    return true;
}

// Normalises a single-value property; returns false when the value is invalid.
bool normalizeValue(PropertyId property, const Group& components, CssValue& out) {
    if (components.empty()) {
        return false;
    }
    const CssValue& first = components.front();
    const bool single = components.size() == 1;

    switch (property) {
    case PropertyId::Display:
        return single &&
               isKeywordIn(first, {"block", "inline", "inline-block", "flex", "inline-flex", "grid", "inline-grid",
                                   "none", "contents"}) &&
               (out = first, true);
    case PropertyId::GridTemplateColumns:
    case PropertyId::GridTemplateRows: {
        GridTrackList list;
        return parseGridTrackList(components, list) && (out = gridTrackListValue(components), true);
    }
    case PropertyId::GridTemplateAreas: {
        GridTemplateAreas areas;
        return parseGridAreas(components, areas) && (out = CssValue::makeList(components), true);
    }
    case PropertyId::GridAutoColumns:
    case PropertyId::GridAutoRows: {
        std::vector<GridTrackSize> sizes;
        return parseGridTrackSizes(components, sizes) && (out = CssValue::makeList(components), true);
    }
    case PropertyId::GridAutoFlow: {
        // row or column, and dense, in either order.
        bool direction = false;
        bool dense = false;
        for (const CssValue& component : components) {
            if (!direction && isKeywordIn(component, {"row", "column"})) {
                direction = true;
            } else if (!dense && component.isKeyword("dense")) {
                dense = true;
            } else {
                return false;
            }
        }
        out = CssValue::makeList(components);
        return true;
    }
    case PropertyId::GridColumnStart:
    case PropertyId::GridColumnEnd:
    case PropertyId::GridRowStart:
    case PropertyId::GridRowEnd: {
        GridLine line;
        return parseGridLine(components, line) && (out = gridLineValue(components), true);
    }
    case PropertyId::JustifyItems:
        return single &&
               isKeywordIn(first, {"normal", "legacy", "stretch", "start", "end", "center", "left", "right",
                                   "flex-start", "flex-end", "self-start", "self-end", "baseline"}) &&
               (out = first, true);
    case PropertyId::JustifySelf:
        return single &&
               isKeywordIn(first, {"auto", "normal", "stretch", "start", "end", "center", "left", "right", "flex-start",
                                   "flex-end", "self-start", "self-end", "baseline"}) &&
               (out = first, true);
    case PropertyId::Position:
        return single && isKeywordIn(first, {"static", "relative", "absolute", "fixed"}) && (out = first, true);
    case PropertyId::BoxSizing:
        return single && isKeywordIn(first, {"content-box", "border-box"}) && (out = first, true);
    case PropertyId::OverflowX:
    case PropertyId::OverflowY:
        return single && isKeywordIn(first, {"visible", "hidden", "scroll", "auto", "clip"}) && (out = first, true);
    case PropertyId::Visibility:
        return single && isKeywordIn(first, {"visible", "hidden", "collapse"}) && (out = first, true);
    case PropertyId::PointerEvents:
        return single && isKeywordIn(first, {"auto", "none"}) && (out = first, true);
    case PropertyId::Cursor:
        return single && first.isKeyword() && (out = first, true);
    case PropertyId::ScrollbarWidth:
        return single && isKeywordIn(first, {"auto", "thin", "none"}) && (out = first, true);
    case PropertyId::Content: {
        // normal, none, or strings and attr() one after the other.
        if (single && isKeywordIn(first, {"normal", "none"})) {
            out = first;
            return true;
        }
        for (const CssValue& component : components) {
            const bool isAttr = component.type == ValueType::Function && component.keyword.view() == "attr" &&
                                component.items.size() == 1 && component.items.front().isKeyword();
            if (component.type != ValueType::String && !isAttr) {
                return false;
            }
        }
        out = CssValue::makeList(components);
        return true;
    }
    case PropertyId::ScrollbarColor: {
        // auto, or the colour of the thumb and that of the track.
        if (single && first.isKeyword("auto")) {
            out = first;
            return true;
        }
        const auto isColor = [](const CssValue& value) { return value.isColor() || value.isKeyword("currentcolor"); };
        if (components.size() != 2 || !isColor(components[0]) || !isColor(components[1])) {
            return false;
        }
        out = CssValue::makeList({components[0], components[1]});
        return true;
    }

    case PropertyId::Top:
    case PropertyId::Right:
    case PropertyId::Bottom:
    case PropertyId::Left:
    case PropertyId::MarginTop:
    case PropertyId::MarginRight:
    case PropertyId::MarginBottom:
    case PropertyId::MarginLeft:
        return single && acceptsLength(first, true, true) && (out = first, true);
    case PropertyId::Width:
    case PropertyId::Height:
    case PropertyId::MinWidth:
    case PropertyId::MinHeight:
    case PropertyId::FlexBasis:
        return single && acceptsLength(first, true, false) && (out = first, true);
    case PropertyId::MaxWidth:
    case PropertyId::MaxHeight:
        if (single && isKeywordIn(first, {"none"})) {
            out = CssValue::makeLength(Length::none());
            return true;
        }
        return single && acceptsLength(first, false, false) && (out = first, true);
    case PropertyId::PaddingTop:
    case PropertyId::PaddingRight:
    case PropertyId::PaddingBottom:
    case PropertyId::PaddingLeft:
    case PropertyId::RowGap:
    case PropertyId::ColumnGap:
    case PropertyId::BorderTopLeftRadius:
    case PropertyId::BorderTopRightRadius:
    case PropertyId::BorderBottomRightRadius:
    case PropertyId::BorderBottomLeftRadius:
        return single && acceptsLength(first, false, false) && (out = first, true);

    case PropertyId::BorderTopWidth:
    case PropertyId::BorderRightWidth:
    case PropertyId::BorderBottomWidth:
    case PropertyId::BorderLeftWidth:
    case PropertyId::OutlineWidth:
        if (single && first.isKeyword()) {
            if (first.isKeyword("thin")) {
                out = CssValue::makeLength(Length::px(1.0f));
                return true;
            }
            if (first.isKeyword("medium")) {
                out = CssValue::makeLength(Length::px(3.0f));
                return true;
            }
            if (first.isKeyword("thick")) {
                out = CssValue::makeLength(Length::px(5.0f));
                return true;
            }
            return false;
        }
        return single && acceptsLength(first, false, false) && (out = first, true);
    case PropertyId::BorderTopStyle:
    case PropertyId::BorderRightStyle:
    case PropertyId::BorderBottomStyle:
    case PropertyId::BorderLeftStyle:
        return single && isKeywordIn(first, {"none", "hidden", "solid", "dashed", "dotted", "double"}) &&
               (out = first, true);
    case PropertyId::OutlineStyle:
        // auto is the focus ring of the platform; it is drawn solid.
        return single && isKeywordIn(first, {"none", "auto", "solid", "dashed", "dotted", "double"}) &&
               (out = first, true);
    case PropertyId::OutlineOffset:
        return single && acceptsLength(first, false, true) && !first.length.isPercent() && (out = first, true);

    case PropertyId::ZIndex:
        if (single && isKeywordIn(first, {"auto"})) {
            out = first;
            return true;
        }
        if (!single || !isNumber(first) ||
            (first.text.empty() && first.length.value != std::floor(first.length.value))) {
            return false;
        }
        out = CssValue::makeNumber(std::floor(first.length.value + 0.5f));
        return true;

    case PropertyId::FlexDirection:
        return single && isKeywordIn(first, {"row", "row-reverse", "column", "column-reverse"}) && (out = first, true);
    case PropertyId::FlexWrap:
        return single && isKeywordIn(first, {"nowrap", "wrap", "wrap-reverse"}) && (out = first, true);
    case PropertyId::JustifyContent:
        return single &&
               isKeywordIn(first, {"normal", "flex-start", "start", "left", "flex-end", "end", "right", "center",
                                   "stretch", "space-between", "space-around", "space-evenly"}) &&
               (out = first, true);
    case PropertyId::AlignItems:
    case PropertyId::AlignSelf:
        return single &&
               isKeywordIn(first, {"auto", "normal", "flex-start", "start", "self-start", "flex-end", "end", "self-end",
                                   "center", "stretch", "baseline"}) &&
               (out = first, true);
    case PropertyId::AlignContent:
        return single &&
               isKeywordIn(first, {"normal", "flex-start", "start", "flex-end", "end", "center", "stretch",
                                   "space-between", "space-around", "space-evenly"}) &&
               (out = first, true);
    case PropertyId::FlexGrow:
    case PropertyId::FlexShrink:
        return single && first.isLength() && first.length.unit == LengthUnit::Number && first.length.value >= 0.0f &&
               (out = first, true);

    case PropertyId::Color:
    case PropertyId::BackgroundColor:
    case PropertyId::BorderTopColor:
    case PropertyId::BorderRightColor:
    case PropertyId::BorderBottomColor:
    case PropertyId::BorderLeftColor:
    case PropertyId::OutlineColor:
    case PropertyId::TextDecorationColor:
        if (single && first.isKeyword("currentcolor")) {
            out = first;
            return true;
        }
        return single && first.isColor() && (out = first, true);

    case PropertyId::Opacity:
        if (single && first.isLength() && first.length.unit == LengthUnit::Percent) {
            out = CssValue::makeNumber(std::clamp(first.length.value / 100.0f, 0.0f, 1.0f));
            return true;
        }
        return single && first.isLength() && first.length.unit == LengthUnit::Number &&
               (out = CssValue::makeNumber(std::clamp(first.length.value, 0.0f, 1.0f)), true);

    case PropertyId::BackgroundImage:
        return single && normalizeImage(first, out);
    case PropertyId::MaskImage:
        // "#name" is a <mask> of SVG.
        return single && !(first.type == ValueType::Url && first.text.starts_with('#')) && normalizeImage(first, out);
    case PropertyId::BackgroundRepeat:
    case PropertyId::MaskRepeat:
        if (components.size() == 2 && first.isKeyword("repeat") && components[1].isKeyword("no-repeat")) {
            out = CssValue::makeKeyword(Atom("repeat-x"));
            return true;
        }
        if (components.size() == 2 && first.isKeyword("no-repeat") && components[1].isKeyword("repeat")) {
            out = CssValue::makeKeyword(Atom("repeat-y"));
            return true;
        }
        return single && isKeywordIn(first, {"repeat", "no-repeat", "repeat-x", "repeat-y", "space", "round"}) &&
               (out = first, true);
    case PropertyId::BackgroundSize:
    case PropertyId::MaskSize:
        if (single && isKeywordIn(first, {"auto", "cover", "contain"})) {
            out = first;
            return true;
        }
        if (components.size() > 2 ||
            !std::all_of(components.begin(), components.end(),
                         [](const CssValue& component) { return acceptsLength(component, true, false); })) {
            return false;
        }
        out = CssValue::makeList(components);
        return true;
    case PropertyId::BackgroundPosition:
    case PropertyId::MaskPosition:
        return normalizePosition(components, out);

    case PropertyId::Filter:
    case PropertyId::BackdropFilter:
    case PropertyId::ClipPath:
        if (single && first.isKeyword("none")) {
            out = first;
            return true;
        }
        return property == PropertyId::ClipPath ? normalizeClipPath(components, out) : normalizeFilter(components, out);
    case PropertyId::TransformOrigin:
        // A third value moves the origin along z, which a 2D transform has no use for.
        return components.size() == 3 && acceptsLength(components[2], false, true)
                   ? normalizePosition({components[0], components[1]}, out)
                   : normalizePosition(components, out);

    case PropertyId::Transform:
        if (single && isKeywordIn(first, {"none"})) {
            out = first;
            return true;
        }
        return normalizeTransform(components, out);

    case PropertyId::AspectRatio: {
        // auto | <width> [/ <height>]; "auto 16 / 9" is for replaced elements,
        // which keep their own ratio anyway.
        size_t i = first.isKeyword("auto") ? 1 : 0;
        if (i == components.size()) {
            out = first;
            return true;
        }
        if (!isNumber(components[i])) {
            return false;
        }
        float ratio = components[i].length.value;
        ++i;
        if (i + 2 == components.size() && components[i].isKeyword("/") && isNumber(components[i + 1])) {
            ratio /= components[i + 1].length.value;
            i += 2;
        }
        if (i != components.size() || !std::isfinite(ratio) || ratio <= 0.0f) {
            return false;
        }
        out = CssValue::makeNumber(ratio);
        return true;
    }
    case PropertyId::ObjectFit:
        return single && isKeywordIn(first, {"fill", "contain", "cover", "none", "scale-down"}) &&
               (out = first, true);
    case PropertyId::VerticalAlign:
        return single && isKeywordIn(first, {"baseline", "top", "middle", "bottom"}) && (out = first, true);

    case PropertyId::FontSize:
        if (single && first.isKeyword()) {
            // Absolute keywords, relative to the 16px default.
            static constexpr std::pair<std::string_view, float> kSizes[] = {
                {"xx-small", 9.0f}, {"x-small", 10.0f}, {"small", 13.0f},  {"medium", 16.0f},
                {"large", 18.0f},   {"x-large", 24.0f}, {"xx-large", 32.0f}};
            for (const auto& [name, size] : kSizes) {
                if (first.isKeyword(name)) {
                    out = CssValue::makeLength(Length::px(size));
                    return true;
                }
            }
            return false;
        }
        return single && acceptsLength(first, false, false) && (out = first, true);
    case PropertyId::FontWeight:
        if (single && first.isKeyword()) {
            if (first.isKeyword("normal")) {
                out = CssValue::makeNumber(400.0f);
                return true;
            }
            if (first.isKeyword("bold")) {
                out = CssValue::makeNumber(700.0f);
                return true;
            }
            if (first.isKeyword("lighter")) {
                out = CssValue::makeNumber(300.0f);
                return true;
            }
            if (first.isKeyword("bolder")) {
                out = CssValue::makeNumber(600.0f);
                return true;
            }
            return false;
        }
        return single && isNumber(first) && first.length.value >= 1.0f && first.length.value <= 1000.0f &&
               (out = first, true);
    case PropertyId::FontStyle:
        return single && isKeywordIn(first, {"normal", "italic", "oblique"}) && (out = first, true);
    case PropertyId::LineHeight:
        if (single && isKeywordIn(first, {"normal"})) {
            out = first;
            return true;
        }
        return single && (acceptsLength(first, false, false) || (isNumber(first) && first.length.value >= 0.0f)) &&
               (out = first, true);
    case PropertyId::LetterSpacing:
        if (single && isKeywordIn(first, {"normal"})) {
            out = CssValue::makeLength(Length::px(0.0f));
            return true;
        }
        return single && acceptsLength(first, false, true) && (out = first, true);
    case PropertyId::TextAlign:
        return single && isKeywordIn(first, {"left", "right", "center", "justify", "start", "end"}) &&
               (out = first, true);
    case PropertyId::TextDecorationLine:
        for (const CssValue& component : components) {
            if (!isKeywordIn(component, {"none", "underline", "overline", "line-through"})) {
                return false;
            }
        }
        out = CssValue::makeList(components);
        return true;
    case PropertyId::TextTransform:
        return single && isKeywordIn(first, {"none", "uppercase", "lowercase", "capitalize"}) && (out = first, true);
    case PropertyId::WhiteSpace:
        return single && isKeywordIn(first, {"normal", "nowrap", "pre", "pre-wrap", "pre-line"}) &&
               (out = first, true);
    case PropertyId::TextOverflow:
        return single && isKeywordIn(first, {"clip", "ellipsis"}) && (out = first, true);

    default:
        break; // the comma separated ones, see normalizeGroups
    }
    return false;
}

// Normalises a longhand from all of its comma separated groups. `note` gets a
// remark about a value that is accepted but not followed completely.
bool normalizeGroups(PropertyId property, const std::vector<Group>& groups, CssValue& out, std::string& note) {
    switch (property) {
    case PropertyId::TextShadow:
        return normalizeShadow(groups, 3, false, out);
    case PropertyId::BoxShadow:
        return normalizeShadow(groups, 4, true, out);
    case PropertyId::FontFamily:
        return normalizeFontFamily(groups, out);
    case PropertyId::Transition:
        return normalizeTransition(groups, out);
    case PropertyId::Animation:
        if (groups.size() > 1) {
            note = "only the first animation is used";
        }
        return normalizeAnimation(groups.front(), out);
    case PropertyId::TransitionProperty:
    case PropertyId::TransitionDuration:
    case PropertyId::TransitionTimingFunction:
    case PropertyId::TransitionDelay:
    case PropertyId::AnimationName:
    case PropertyId::AnimationDuration:
    case PropertyId::AnimationTimingFunction:
    case PropertyId::AnimationDelay:
    case PropertyId::AnimationIterationCount:
    case PropertyId::AnimationDirection:
    case PropertyId::AnimationFillMode:
        return normalizeTimingList(property, groups, out);
    case PropertyId::BackgroundImage:
    case PropertyId::BackgroundSize:
    case PropertyId::BackgroundPosition:
    case PropertyId::BackgroundRepeat: {
        if (groups.size() == 1) {
            return normalizeValue(property, groups.front(), out);
        }
        std::vector<CssValue> layers(groups.size());
        for (size_t i = 0; i < groups.size(); ++i) {
            if (!normalizeValue(property, groups[i], layers[i])) {
                return false;
            }
        }
        out = CssValue::makeLayers(std::move(layers));
        return true;
    }
    case PropertyId::MaskImage:
    case PropertyId::MaskSize:
    case PropertyId::MaskPosition:
    case PropertyId::MaskRepeat:
        if (groups.size() > 1) {
            note = "only the first mask layer is used";
        }
        return normalizeValue(property, groups.front(), out);
    case PropertyId::ClipPath: {
        const std::vector<CssValue>& items = groups.front().front().items;
        if (std::any_of(items.begin(), items.end(), [](const CssValue& item) { return item.isKeyword("/"); })) {
            note = "elliptical corners are not supported, the radii before the '/' are used";
        }
        return groups.size() == 1 && normalizeValue(property, groups.front(), out);
    }
    case PropertyId::Cursor:
        // The keyword at the end is the fallback for the url() images before it.
        return normalizeValue(property, groups.back(), out);
    default:
        return groups.size() == 1 && normalizeValue(property, groups.front(), out);
    }
}

// --- shorthands -----------------------------------------------------------------

void addDeclaration(DeclarationBlock& out, PropertyId property, CssValue value, bool important) {
    out.push_back(Declaration{property, std::move(value), important});
}

// margin / padding / border-width: 1-4 values in TRBL order.
bool expandBox(DeclarationBlock& out, const std::vector<CssValue>& components, bool important, PropertyId top,
               PropertyId right, PropertyId bottom, PropertyId left) {
    if (components.empty() || components.size() > 4) {
        return false;
    }
    std::array<CssValue, 4> sides; // top right bottom left
    switch (components.size()) {
    case 1:
        sides = {components[0], components[0], components[0], components[0]};
        break;
    case 2:
        sides = {components[0], components[1], components[0], components[1]};
        break;
    case 3:
        sides = {components[0], components[1], components[2], components[1]};
        break;
    default:
        sides = {components[0], components[1], components[2], components[3]};
        break;
    }
    const PropertyId ids[4] = {top, right, bottom, left};
    for (int i = 0; i < 4; ++i) {
        CssValue normalized;
        if (!normalizeValue(ids[i], {sides[static_cast<size_t>(i)]}, normalized)) {
            return false;
        }
        addDeclaration(out, ids[i], std::move(normalized), important);
    }
    return true;
}

bool expandBorderSide(DeclarationBlock& out, const std::vector<CssValue>& components, bool important,
                      PropertyId widthId, PropertyId styleId, PropertyId colorId) {
    CssValue width = CssValue::makeLength(Length::px(3.0f)); // "medium"
    CssValue style = CssValue::makeKeyword(Atom("none"));
    CssValue color = CssValue::makeKeyword(Atom("currentcolor"));
    bool sawWidth = false, sawStyle = false, sawColor = false;

    for (const CssValue& component : components) {
        CssValue normalized;
        if (!sawStyle && normalizeValue(styleId, {component}, normalized)) {
            style = normalized;
            sawStyle = true;
            continue;
        }
        if (!sawWidth && normalizeValue(widthId, {component}, normalized)) {
            width = normalized;
            sawWidth = true;
            continue;
        }
        if (!sawColor && normalizeValue(colorId, {component}, normalized)) {
            color = normalized;
            sawColor = true;
            continue;
        }
        return false;
    }
    if (!sawWidth && !sawStyle && !sawColor) {
        return false;
    }
    addDeclaration(out, widthId, std::move(width), important);
    addDeclaration(out, styleId, std::move(style), important);
    addDeclaration(out, colorId, std::move(color), important);
    return true;
}

bool expandFlex(DeclarationBlock& out, const std::vector<CssValue>& components, bool important) {
    if (components.size() == 1 && isKeywordIn(components[0], {"none"})) {
        addDeclaration(out, PropertyId::FlexGrow, CssValue::makeNumber(0.0f), important);
        addDeclaration(out, PropertyId::FlexShrink, CssValue::makeNumber(0.0f), important);
        addDeclaration(out, PropertyId::FlexBasis, CssValue::makeKeyword(Atom("auto")), important);
        return true;
    }
    if (components.size() == 1 && isKeywordIn(components[0], {"auto", "initial"})) {
        const bool isAuto = components[0].isKeyword("auto");
        addDeclaration(out, PropertyId::FlexGrow, CssValue::makeNumber(isAuto ? 1.0f : 0.0f), important);
        addDeclaration(out, PropertyId::FlexShrink, CssValue::makeNumber(1.0f), important);
        addDeclaration(out, PropertyId::FlexBasis, CssValue::makeKeyword(Atom("auto")), important);
        return true;
    }

    float grow = 1.0f;
    float shrink = 1.0f;
    CssValue basis = CssValue::makeLength(Length::px(0.0f));
    bool sawGrow = false, sawShrink = false, sawBasis = false;

    for (const CssValue& component : components) {
        if (component.isLength() && component.length.unit == LengthUnit::Number && !sawBasis) {
            if (!sawGrow) {
                grow = component.length.value;
                sawGrow = true;
                continue;
            }
            if (!sawShrink) {
                shrink = component.length.value;
                sawShrink = true;
                continue;
            }
        }
        CssValue normalized;
        if (!sawBasis && normalizeValue(PropertyId::FlexBasis, {component}, normalized)) {
            basis = normalized;
            sawBasis = true;
            continue;
        }
        return false;
    }
    if ((!sawGrow && !sawBasis) || grow < 0.0f || shrink < 0.0f) {
        return false;
    }
    addDeclaration(out, PropertyId::FlexGrow, CssValue::makeNumber(grow), important);
    addDeclaration(out, PropertyId::FlexShrink, CssValue::makeNumber(shrink), important);
    addDeclaration(out, PropertyId::FlexBasis, std::move(basis), important);
    return true;
}

// One layer of background or mask, its longhands normalised.
struct ImageLayerParts {
    CssValue color = CssValue::makeColor(Color::transparent());
    CssValue image = CssValue::makeKeyword(Atom("none"));
    CssValue repeat = CssValue::makeKeyword(Atom("repeat"));
    CssValue position;
    CssValue size = CssValue::makeKeyword(Atom("auto"));
};

// background: <color> || <image> || <repeat> || <position> [/ <size>]
// mask: the same without a colour
//
// Whatever is left out goes back to its initial value, as in any shorthand.
// Only the last layer of a background may have a colour.
bool parseImageLayer(const Group& components, bool mask, bool last, ImageLayerParts& parts) {
    const PropertyId imageId = mask ? PropertyId::MaskImage : PropertyId::BackgroundImage;
    CssValue& color = parts.color;
    CssValue& image = parts.image;
    CssValue& repeat = parts.repeat;
    bool hasColor = false;
    Group repeats;
    Group position;
    Group size;
    bool afterSlash = false;

    for (const CssValue& component : components) {
        CssValue normalized;
        if (component.isKeyword("/")) {
            afterSlash = true;
            continue;
        }
        if (!mask && normalizeValue(PropertyId::BackgroundColor, {component}, normalized)) {
            if (!last || hasColor) {
                return false;
            }
            color = std::move(normalized);
            hasColor = true;
            continue;
        }
        if (normalizeValue(imageId, {component}, normalized)) {
            image = std::move(normalized);
            continue;
        }
        if (normalizeValue(PropertyId::BackgroundRepeat, {component}, normalized)) {
            repeats.push_back(component);
            continue;
        }
        if (isKeywordIn(component, {"cover", "contain"}) ||
            (afterSlash && size.size() < 2 && acceptsLength(component, true, false))) {
            size.push_back(component);
            continue;
        }
        if (acceptsLength(component, false, true) ||
            isKeywordIn(component, {"left", "right", "top", "bottom", "center"})) {
            position.push_back(component);
            continue;
        }
        // The initial attachment, origin, clip and mode change nothing.
        if (mask ? !isKeywordIn(component, {"border-box", "alpha", "match-source", "add"})
                 : !isKeywordIn(component, {"scroll", "padding-box", "border-box"})) {
            return false;
        }
    }

    if (!repeats.empty() && !normalizeValue(PropertyId::BackgroundRepeat, repeats, repeat)) {
        return false;
    }
    if (position.empty()) {
        position = {CssValue::makeKeyword(Atom("left")), CssValue::makeKeyword(Atom("top"))};
    }
    if (!normalizeValue(PropertyId::BackgroundPosition, position, parts.position)) {
        return false;
    }
    return size.empty() || normalizeValue(PropertyId::BackgroundSize, size, parts.size);
}

// background and mask, one layer for each comma separated group. A mask takes
// the first only.
bool expandImageLayers(DeclarationBlock& out, const std::vector<Group>& groups, bool important, bool mask) {
    const size_t count = mask ? 1 : groups.size();
    std::vector<ImageLayerParts> layers(count);
    for (size_t i = 0; i < count; ++i) {
        if (!parseImageLayer(groups[i], mask, i + 1 == count, layers[i])) {
            return false;
        }
    }
    const auto add = [&](PropertyId id, CssValue ImageLayerParts::*part) {
        if (count == 1) {
            addDeclaration(out, id, std::move(layers.front().*part), important);
            return;
        }
        std::vector<CssValue> values;
        for (ImageLayerParts& layer : layers) {
            values.push_back(std::move(layer.*part));
        }
        addDeclaration(out, id, CssValue::makeLayers(std::move(values)), important);
    };
    if (!mask) {
        addDeclaration(out, PropertyId::BackgroundColor, std::move(layers.back().color), important);
    }
    add(mask ? PropertyId::MaskImage : PropertyId::BackgroundImage, &ImageLayerParts::image);
    add(mask ? PropertyId::MaskRepeat : PropertyId::BackgroundRepeat, &ImageLayerParts::repeat);
    add(mask ? PropertyId::MaskPosition : PropertyId::BackgroundPosition, &ImageLayerParts::position);
    add(mask ? PropertyId::MaskSize : PropertyId::BackgroundSize, &ImageLayerParts::size);
    return true;
}

// font: [<style> || <weight>] <size>[/<line-height>] <family>[, <family>]...
bool expandFont(DeclarationBlock& out, const std::vector<Group>& groups, bool important) {
    const Group& first = groups.front();
    CssValue style = CssValue::makeKeyword(Atom("normal"));
    CssValue weight = CssValue::makeNumber(400.0f);
    CssValue size;
    CssValue lineHeight = CssValue::makeKeyword(Atom("normal"));
    CssValue family;

    size_t i = 0;
    for (; i < first.size(); ++i) {
        CssValue normalized;
        if (first[i].isKeyword("normal")) {
            continue;
        }
        if (normalizeValue(PropertyId::FontStyle, {first[i]}, normalized)) {
            style = std::move(normalized);
        } else if (normalizeValue(PropertyId::FontWeight, {first[i]}, normalized)) {
            weight = std::move(normalized);
        } else {
            break;
        }
    }
    if (i >= first.size() || !normalizeValue(PropertyId::FontSize, {first[i]}, size)) {
        return false;
    }
    ++i;
    if (i + 1 < first.size() && first[i].isKeyword("/")) {
        if (!normalizeValue(PropertyId::LineHeight, {first[i + 1]}, lineHeight)) {
            return false;
        }
        i += 2;
    }
    std::vector<Group> families(groups);
    families.front().erase(families.front().begin(), families.front().begin() + static_cast<std::ptrdiff_t>(i));
    if (families.front().empty() || !normalizeFontFamily(families, family)) {
        return false;
    }
    addDeclaration(out, PropertyId::FontStyle, std::move(style), important);
    addDeclaration(out, PropertyId::FontWeight, std::move(weight), important);
    addDeclaration(out, PropertyId::FontSize, std::move(size), important);
    addDeclaration(out, PropertyId::LineHeight, std::move(lineHeight), important);
    addDeclaration(out, PropertyId::FontFamily, std::move(family), important);
    return true;
}

bool expandTextDecoration(DeclarationBlock& out, const std::vector<CssValue>& components, bool important) {
    std::vector<CssValue> lines;
    CssValue color = CssValue::makeKeyword(Atom("currentcolor"));
    for (const CssValue& component : components) {
        if (component.isColor() || component.isKeyword("currentcolor")) {
            color = component;
            continue;
        }
        if (isKeywordIn(component, {"none", "underline", "overline", "line-through"})) {
            lines.push_back(component);
            continue;
        }
        if (isKeywordIn(component, {"solid", "dashed", "dotted", "double", "wavy"})) {
            continue; // style is not rendered yet
        }
        return false;
    }
    if (lines.empty()) {
        lines.push_back(CssValue::makeKeyword(Atom("none")));
    }
    addDeclaration(out, PropertyId::TextDecorationLine, CssValue::makeList(lines), important);
    addDeclaration(out, PropertyId::TextDecorationColor, std::move(color), important);
    return true;
}

// Shorthand names the parser expands; everything else must be a longhand.
enum class Shorthand : uint8_t {
    None,
    Margin,
    Padding,
    BorderWidth,
    BorderStyle,
    BorderColor,
    BorderRadius,
    Border,
    BorderTop,
    BorderRight,
    BorderBottom,
    BorderLeft,
    Flex,
    FlexFlow,
    Gap,
    Inset,
    Overflow,
    Background,
    Mask,
    TextDecoration,
    Font,
    Outline,
    GridRow,
    GridColumn,
    GridArea,
    GridTemplate,
    PlaceItems,
    PlaceSelf,
    PlaceContent,
};

Shorthand shorthandFromName(std::string_view name) {
    if (name == "margin") return Shorthand::Margin;
    if (name == "padding") return Shorthand::Padding;
    if (name == "border-width") return Shorthand::BorderWidth;
    if (name == "border-style") return Shorthand::BorderStyle;
    if (name == "border-color") return Shorthand::BorderColor;
    if (name == "border-radius") return Shorthand::BorderRadius;
    if (name == "border") return Shorthand::Border;
    if (name == "border-top") return Shorthand::BorderTop;
    if (name == "border-right") return Shorthand::BorderRight;
    if (name == "border-bottom") return Shorthand::BorderBottom;
    if (name == "border-left") return Shorthand::BorderLeft;
    if (name == "flex") return Shorthand::Flex;
    if (name == "flex-flow") return Shorthand::FlexFlow;
    if (name == "gap" || name == "grid-gap")
        return Shorthand::Gap;
    if (name == "inset") return Shorthand::Inset;
    if (name == "overflow") return Shorthand::Overflow;
    if (name == "background") return Shorthand::Background;
    if (name == "mask" || name == "-webkit-mask") return Shorthand::Mask;
    if (name == "text-decoration") return Shorthand::TextDecoration;
    if (name == "font") return Shorthand::Font;
    if (name == "outline") return Shorthand::Outline;
    if (name == "grid-row")
        return Shorthand::GridRow;
    if (name == "grid-column")
        return Shorthand::GridColumn;
    if (name == "grid-area")
        return Shorthand::GridArea;
    if (name == "grid-template")
        return Shorthand::GridTemplate;
    if (name == "place-items")
        return Shorthand::PlaceItems;
    if (name == "place-self")
        return Shorthand::PlaceSelf;
    if (name == "place-content")
        return Shorthand::PlaceContent;
    return Shorthand::None;
}

// What a shorthand sets, for the cases that name no values of their own: the
// global keywords, var() and taking the shorthand out of an inline style.
std::vector<PropertyId> longhandsOf(Shorthand shorthand) {
    using enum PropertyId;
    switch (shorthand) {
    case Shorthand::Margin:
        return {MarginTop, MarginRight, MarginBottom, MarginLeft};
    case Shorthand::Padding:
        return {PaddingTop, PaddingRight, PaddingBottom, PaddingLeft};
    case Shorthand::BorderWidth:
        return {BorderTopWidth, BorderRightWidth, BorderBottomWidth, BorderLeftWidth};
    case Shorthand::BorderStyle:
        return {BorderTopStyle, BorderRightStyle, BorderBottomStyle, BorderLeftStyle};
    case Shorthand::BorderColor:
        return {BorderTopColor, BorderRightColor, BorderBottomColor, BorderLeftColor};
    case Shorthand::BorderRadius:
        return {BorderTopLeftRadius, BorderTopRightRadius, BorderBottomRightRadius, BorderBottomLeftRadius};
    case Shorthand::Border:
        return {BorderTopWidth,    BorderTopStyle,    BorderTopColor,    BorderRightWidth,
                BorderRightStyle,  BorderRightColor,  BorderBottomWidth, BorderBottomStyle,
                BorderBottomColor, BorderLeftWidth,   BorderLeftStyle,   BorderLeftColor};
    case Shorthand::BorderTop:
        return {BorderTopWidth, BorderTopStyle, BorderTopColor};
    case Shorthand::BorderRight:
        return {BorderRightWidth, BorderRightStyle, BorderRightColor};
    case Shorthand::BorderBottom:
        return {BorderBottomWidth, BorderBottomStyle, BorderBottomColor};
    case Shorthand::BorderLeft:
        return {BorderLeftWidth, BorderLeftStyle, BorderLeftColor};
    case Shorthand::Flex:
        return {FlexGrow, FlexShrink, FlexBasis};
    case Shorthand::FlexFlow:
        return {FlexDirection, FlexWrap};
    case Shorthand::Gap:
        return {RowGap, ColumnGap};
    case Shorthand::Inset:
        return {Top, Right, Bottom, Left};
    case Shorthand::Overflow:
        return {OverflowX, OverflowY};
    case Shorthand::Background:
        return {BackgroundColor, BackgroundImage, BackgroundRepeat, BackgroundPosition, BackgroundSize};
    case Shorthand::Mask:
        return {MaskImage, MaskRepeat, MaskPosition, MaskSize};
    case Shorthand::TextDecoration:
        return {TextDecorationLine, TextDecorationColor};
    case Shorthand::Font:
        return {FontStyle, FontWeight, FontSize, LineHeight, FontFamily};
    case Shorthand::Outline:
        return {OutlineWidth, OutlineStyle, OutlineColor};
    case Shorthand::GridRow:
        return {GridRowStart, GridRowEnd};
    case Shorthand::GridColumn:
        return {GridColumnStart, GridColumnEnd};
    case Shorthand::GridArea:
        return {GridRowStart, GridColumnStart, GridRowEnd, GridColumnEnd};
    case Shorthand::GridTemplate:
        return {GridTemplateRows, GridTemplateColumns, GridTemplateAreas};
    case Shorthand::PlaceItems:
        return {AlignItems, JustifyItems};
    case Shorthand::PlaceSelf:
        return {AlignSelf, JustifySelf};
    case Shorthand::PlaceContent:
        return {AlignContent, JustifyContent};
    case Shorthand::None:
        break;
    }
    return {};
}

// The parts of a value between its slashes: grid-area: 1 / 2 / 3.
std::vector<Group> splitAtSlashes(const Group& components) {
    std::vector<Group> parts(1);
    for (const CssValue& component : components) {
        if (component.isKeyword("/")) {
            parts.emplace_back();
        } else {
            parts.back().push_back(component);
        }
    }
    return parts;
}

// What a grid line a shorthand leaves out is: the same name, or auto.
CssValue omittedGridLine(const Group& given) {
    return isGridLineName(given) ? gridLineValue(given) : gridLineValue({CssValue::makeKeyword(Atom("auto"))});
}

bool expandGridTemplate(const Group& components, bool important, DeclarationBlock& out) {
    const CssValue none = CssValue::makeList({CssValue::makeKeyword(Atom("none"))});
    if (components.size() == 1 && components.front().isKeyword("none")) {
        addDeclaration(out, PropertyId::GridTemplateRows, none, important);
        addDeclaration(out, PropertyId::GridTemplateColumns, none, important);
        addDeclaration(out, PropertyId::GridTemplateAreas, none, important);
        return true;
    }
    const std::vector<Group> parts = splitAtSlashes(components);
    const bool hasAreas = std::any_of(parts.front().begin(), parts.front().end(),
                                      [](const CssValue& value) { return value.type == ValueType::String; });
    if (parts.size() > 2 || (!hasAreas && parts.size() != 2) || parts.back().empty()) {
        return false;
    }
    CssValue rows;
    CssValue columns = none;
    CssValue areas = none;
    if (hasAreas) {
        // "a a" 40px "b c" / 1fr 2fr: each row of areas with its size, auto when
        // it has none.
        Group strings;
        Group sizes;
        for (size_t i = 0; i < parts.front().size(); ++i) {
            const CssValue& component = parts.front()[i];
            if (component.type == ValueType::String) {
                strings.push_back(component);
                const bool sized =
                    i + 1 < parts.front().size() && parts.front()[i + 1].type != ValueType::String &&
                    !(parts.front()[i + 1].type == ValueType::Function && parts.front()[i + 1].keyword.view() == "[");
                if (!sized) {
                    sizes.push_back(CssValue::makeKeyword(Atom("auto")));
                }
            } else if (strings.empty() && component.type != ValueType::Function) {
                return false; // a size before the first row
            } else {
                sizes.push_back(component);
            }
        }
        if (!normalizeValue(PropertyId::GridTemplateAreas, strings, areas) ||
            !normalizeValue(PropertyId::GridTemplateRows, sizes, rows)) {
            return false;
        }
    } else if (!normalizeValue(PropertyId::GridTemplateRows, parts.front(), rows)) {
        return false;
    }
    if (parts.size() == 2 && !normalizeValue(PropertyId::GridTemplateColumns, parts.back(), columns)) {
        return false;
    }
    addDeclaration(out, PropertyId::GridTemplateRows, std::move(rows), important);
    addDeclaration(out, PropertyId::GridTemplateColumns, std::move(columns), important);
    addDeclaration(out, PropertyId::GridTemplateAreas, std::move(areas), important);
    return true;
}

bool expandShorthand(Shorthand shorthand, const std::vector<Group>& groups, bool important, DeclarationBlock& out,
                     std::string& note) {
    const Group& components = groups.front();
    if (groups.size() > 1 && shorthand != Shorthand::Font && shorthand != Shorthand::Background) {
        if (shorthand != Shorthand::Mask) {
            return false;
        }
        note = "only the first mask layer is used";
    }
    switch (shorthand) {
    case Shorthand::Margin:
        return expandBox(out, components, important, PropertyId::MarginTop, PropertyId::MarginRight,
                         PropertyId::MarginBottom, PropertyId::MarginLeft);
    case Shorthand::Padding:
        return expandBox(out, components, important, PropertyId::PaddingTop, PropertyId::PaddingRight,
                         PropertyId::PaddingBottom, PropertyId::PaddingLeft);
    case Shorthand::Inset:
        return expandBox(out, components, important, PropertyId::Top, PropertyId::Right, PropertyId::Bottom,
                         PropertyId::Left);
    case Shorthand::BorderWidth:
        return expandBox(out, components, important, PropertyId::BorderTopWidth, PropertyId::BorderRightWidth,
                         PropertyId::BorderBottomWidth, PropertyId::BorderLeftWidth);
    case Shorthand::BorderStyle:
        return expandBox(out, components, important, PropertyId::BorderTopStyle, PropertyId::BorderRightStyle,
                         PropertyId::BorderBottomStyle, PropertyId::BorderLeftStyle);
    case Shorthand::BorderColor:
        return expandBox(out, components, important, PropertyId::BorderTopColor, PropertyId::BorderRightColor,
                         PropertyId::BorderBottomColor, PropertyId::BorderLeftColor);
    case Shorthand::BorderRadius: {
        const auto slash = std::find_if(components.begin(), components.end(),
                                        [](const CssValue& component) { return component.isKeyword("/"); });
        if (slash != components.end()) {
            note = "elliptical corners are not supported, the radii before the '/' are used";
        }
        return expandBox(out, Group(components.begin(), slash), important, PropertyId::BorderTopLeftRadius,
                         PropertyId::BorderTopRightRadius, PropertyId::BorderBottomRightRadius,
                         PropertyId::BorderBottomLeftRadius);
    }
    case Shorthand::Border:
        return expandBorderSide(out, components, important, PropertyId::BorderTopWidth, PropertyId::BorderTopStyle,
                                PropertyId::BorderTopColor) &&
               expandBorderSide(out, components, important, PropertyId::BorderRightWidth,
                                PropertyId::BorderRightStyle, PropertyId::BorderRightColor) &&
               expandBorderSide(out, components, important, PropertyId::BorderBottomWidth,
                                PropertyId::BorderBottomStyle, PropertyId::BorderBottomColor) &&
               expandBorderSide(out, components, important, PropertyId::BorderLeftWidth,
                                PropertyId::BorderLeftStyle, PropertyId::BorderLeftColor);
    case Shorthand::BorderTop:
        return expandBorderSide(out, components, important, PropertyId::BorderTopWidth, PropertyId::BorderTopStyle,
                                PropertyId::BorderTopColor);
    case Shorthand::BorderRight:
        return expandBorderSide(out, components, important, PropertyId::BorderRightWidth,
                                PropertyId::BorderRightStyle, PropertyId::BorderRightColor);
    case Shorthand::BorderBottom:
        return expandBorderSide(out, components, important, PropertyId::BorderBottomWidth,
                                PropertyId::BorderBottomStyle, PropertyId::BorderBottomColor);
    case Shorthand::BorderLeft:
        return expandBorderSide(out, components, important, PropertyId::BorderLeftWidth,
                                PropertyId::BorderLeftStyle, PropertyId::BorderLeftColor);
    case Shorthand::Outline:
        return expandBorderSide(out, components, important, PropertyId::OutlineWidth, PropertyId::OutlineStyle,
                                PropertyId::OutlineColor);
    case Shorthand::Flex:
        return expandFlex(out, components, important);
    case Shorthand::FlexFlow: {
        bool ok = false;
        for (const CssValue& component : components) {
            CssValue normalized;
            if (normalizeValue(PropertyId::FlexDirection, {component}, normalized)) {
                addDeclaration(out, PropertyId::FlexDirection, std::move(normalized), important);
                ok = true;
            } else if (normalizeValue(PropertyId::FlexWrap, {component}, normalized)) {
                addDeclaration(out, PropertyId::FlexWrap, std::move(normalized), important);
                ok = true;
            } else {
                return false;
            }
        }
        return ok;
    }
    case Shorthand::GridRow:
    case Shorthand::GridColumn:
    case Shorthand::GridArea: {
        // row-start / column-start / row-end / column-end, as far as each goes.
        const std::vector<Group> parts = splitAtSlashes(components);
        const bool area = shorthand == Shorthand::GridArea;
        if (parts.size() > (area ? 4u : 2u)) {
            return false;
        }
        using enum PropertyId;
        const std::vector<PropertyId> targets =
            area                              ? std::vector{GridRowStart, GridColumnStart, GridRowEnd, GridColumnEnd}
            : shorthand == Shorthand::GridRow ? std::vector{GridRowStart, GridRowEnd}
                                              : std::vector{GridColumnStart, GridColumnEnd};
        std::vector<CssValue> values(targets.size());
        for (size_t i = 0; i < targets.size(); ++i) {
            if (i < parts.size()) {
                if (!normalizeValue(targets[i], parts[i], values[i])) {
                    return false;
                }
            } else {
                // An end repeats the name of its start, and column-start that of
                // row-start.
                values[i] = omittedGridLine(parts[area && i == 3 && parts.size() > 1 ? 1 : 0]);
            }
        }
        for (size_t i = 0; i < targets.size(); ++i) {
            addDeclaration(out, targets[i], std::move(values[i]), important);
        }
        return true;
    }
    case Shorthand::GridTemplate:
        return expandGridTemplate(components, important, out);
    case Shorthand::PlaceItems:
    case Shorthand::PlaceSelf:
    case Shorthand::PlaceContent: {
        using enum PropertyId;
        const PropertyId align = shorthand == Shorthand::PlaceItems  ? AlignItems
                                 : shorthand == Shorthand::PlaceSelf ? AlignSelf
                                                                     : AlignContent;
        const PropertyId justify = shorthand == Shorthand::PlaceItems  ? JustifyItems
                                   : shorthand == Shorthand::PlaceSelf ? JustifySelf
                                                                       : JustifyContent;
        if (components.empty() || components.size() > 2) {
            return false;
        }
        CssValue first;
        CssValue second;
        if (!normalizeValue(align, {components[0]}, first) ||
            !normalizeValue(justify, {components.size() > 1 ? components[1] : components[0]}, second)) {
            return false;
        }
        addDeclaration(out, align, std::move(first), important);
        addDeclaration(out, justify, std::move(second), important);
        return true;
    }
    case Shorthand::Gap: {
        if (components.empty() || components.size() > 2) {
            return false;
        }
        CssValue row;
        CssValue column;
        if (!normalizeValue(PropertyId::RowGap, {components[0]}, row)) {
            return false;
        }
        if (!normalizeValue(PropertyId::ColumnGap, {components.size() > 1 ? components[1] : components[0]}, column)) {
            return false;
        }
        addDeclaration(out, PropertyId::RowGap, std::move(row), important);
        addDeclaration(out, PropertyId::ColumnGap, std::move(column), important);
        return true;
    }
    case Shorthand::Overflow: {
        if (components.empty() || components.size() > 2) {
            return false;
        }
        CssValue x;
        CssValue y;
        if (!normalizeValue(PropertyId::OverflowX, {components[0]}, x)) {
            return false;
        }
        if (!normalizeValue(PropertyId::OverflowY, {components.size() > 1 ? components[1] : components[0]}, y)) {
            return false;
        }
        addDeclaration(out, PropertyId::OverflowX, std::move(x), important);
        addDeclaration(out, PropertyId::OverflowY, std::move(y), important);
        return true;
    }
    case Shorthand::Background:
        return expandImageLayers(out, groups, important, false);
    case Shorthand::Mask:
        return expandImageLayers(out, groups, important, true);
    case Shorthand::TextDecoration:
        return expandTextDecoration(out, components, important);
    case Shorthand::Font:
        return expandFont(out, groups, important);
    case Shorthand::None:
        break;
    }
    return false;
}

// --- rule parsing ----------------------------------------------------------------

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

bool isShorthandName(std::string_view name) { return shorthandFromName(name) != Shorthand::None; }

std::vector<PropertyId> longhandsOf(std::string_view shorthand) { return longhandsOf(shorthandFromName(shorthand)); }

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

namespace {

void appendNumber(std::string& out, float value) {
    char buffer[64];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed);
    if (error == std::errc()) {
        out.append(buffer, end);
    }
}

std::string_view unitName(LengthUnit unit) {
    switch (unit) {
    case LengthUnit::Px:
        return "px";
    case LengthUnit::Percent:
        return "%";
    case LengthUnit::Em:
        return "em";
    case LengthUnit::Rem:
        return "rem";
    case LengthUnit::Vw:
        return "vw";
    case LengthUnit::Vh:
        return "vh";
    case LengthUnit::Vmin:
        return "vmin";
    case LengthUnit::Vmax:
        return "vmax";
    case LengthUnit::Seconds:
        return "s";
    case LengthUnit::Fr:
        return "fr";
    case LengthUnit::Auto:
    case LengthUnit::None:
    case LengthUnit::Number:
        break;
    }
    return {};
}

} // namespace

std::string serializeValue(const CssValue& value) {
    std::string out;
    const auto appendItems = [&](std::string_view separator) {
        for (size_t i = 0; i < value.items.size(); ++i) {
            if (i > 0) {
                out += separator;
            }
            out += serializeValue(value.items[i]);
        }
    };
    const auto appendQuoted = [&] {
        out.push_back('"');
        for (const char c : value.text) {
            if (c == '"' || c == '\\') {
                out.push_back('\\');
            }
            out.push_back(c);
        }
        out.push_back('"');
    };
    switch (value.type) {
    case ValueType::Keyword:
        out = value.keyword.string();
        break;
    case ValueType::Length:
        if (value.length.isAuto()) {
            out = "auto";
        } else if (value.length.isNone()) {
            out = "none";
        } else {
            appendNumber(out, value.length.value);
            out += unitName(value.length.unit);
        }
        break;
    case ValueType::Color: {
        const Color& color = value.color;
        char buffer[48];
        if (color.a == 255) {
            std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", color.r, color.g, color.b);
        } else {
            std::snprintf(buffer, sizeof(buffer), "rgba(%d, %d, %d, %g)", color.r, color.g, color.b,
                          static_cast<double>(static_cast<float>(color.a) / 255.0f));
        }
        out = buffer;
        break;
    }
    case ValueType::String:
        appendQuoted();
        break;
    case ValueType::Url:
        out = "url(";
        appendQuoted();
        out.push_back(')');
        break;
    case ValueType::List:
        // A list of lists is a comma separated list of layers (text-shadow).
        appendItems(value.isLayers() || (!value.items.empty() && value.items.front().type == ValueType::List) ? ", "
                                                                                                             : " ");
        break;
    case ValueType::Function: {
        // An angle is kept as its number of degrees, and the places between the
        // arguments where a comma goes are not kept at all.
        const std::string& name = value.keyword.string();
        const bool gradient = name.ends_with("-gradient");
        const bool angles =
            name == "rotate" || name == "hue-rotate" || name == "conic-gradient" || name.starts_with("skew");
        const bool spaces = name == "drop-shadow" || name == "inset" || name == "circle" || name == "ellipse";
        const bool polygon = name == "polygon";
        const size_t points = polygon && !value.items.empty() && value.items.front().isKeyword() ? 1 : 0;
        if (name == "[") { // the names of a line of a grid
            out = "[";
            appendItems(" ");
            out.push_back(']');
            break;
        }
        const auto startsArgument = [&](size_t i) {
            if (polygon) {
                return i >= points && (i - points) % 2 == 0;
            }
            if (name == "repeat") {
                return i == 1; // repeat(3, 1fr 100px)
            }
            return gradient ? isGradientColor(value.items[i]) : !spaces;
        };
        out = name + "(";
        for (size_t i = 0; i < value.items.size(); ++i) {
            const CssValue& item = value.items[i];
            if (i > 0) {
                out += startsArgument(i) ? ", " : " ";
            }
            out += serializeValue(item);
            if ((angles || (gradient && i == 0)) && item.isLength() && item.length.unit == LengthUnit::Number) {
                out += "deg";
            }
        }
        out.push_back(')');
        break;
    }
    case ValueType::Calc:
        out = "calc(";
        appendItems(" + ");
        out.push_back(')');
        break;
    case ValueType::Raw:
        out = value.text;
        break;
    case ValueType::Invalid:
        break;
    }
    return out;
}

std::string serializeDeclarations(const DeclarationBlock& block) {
    std::string out;
    const Declaration* previous = nullptr;
    for (const Declaration& declaration : block) {
        // "margin: var(--x)" is stored as four longhands and written back as one.
        const bool shorthand = declaration.property != PropertyId::Custom && !declaration.name.empty();
        if (shorthand && previous && previous->property != PropertyId::Custom &&
            previous->name == declaration.name && previous->value.text == declaration.value.text) {
            continue;
        }
        previous = &declaration;
        if (!out.empty()) {
            out.push_back(' ');
        }
        out += declaration.name.empty() ? propertyName(declaration.property) : declaration.name.view();
        out += ": " + serializeValue(declaration.value);
        out += declaration.important ? " !important;" : ";";
    }
    return out;
}

namespace {

bool hasUrl(const CssValue& value) {
    if (value.type == ValueType::Url) {
        return true;
    }
    if (value.type == ValueType::Raw && lowered(value.text).find("url(") != std::string::npos) {
        return true;
    }
    return std::any_of(value.items.begin(), value.items.end(), [](const CssValue& item) { return hasUrl(item); });
}

std::string quotedUrl(std::string_view url) {
    std::string out = "url(\"";
    for (const char c : url) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n') {
            out += "\\a ";
        } else {
            out.push_back(c);
        }
    }
    out += "\")";
    return out;
}

// The text of a value that waits for var(): its url() tokens are rewritten and
// the rest stays as it was written.
std::string rewriteUrlsInText(const std::string& text, const UrlRewriter& rewrite) {
    Tokenizer tokenizer(text);
    std::string out;
    size_t copied = 0;
    for (;;) {
        const size_t start = tokenizer.offset();
        const Token token = tokenizer.next();
        if (token.is(TokenType::EndOfFile) || tokenizer.offset() <= start) {
            break;
        }
        if (token.is(TokenType::Url)) {
            out.append(text, copied, start - copied);
            out += quotedUrl(rewrite(token.value));
            copied = tokenizer.offset();
        }
    }
    if (copied == 0) {
        return text;
    }
    out.append(text, copied, std::string::npos);
    return out;
}

void rewriteUrlsIn(CssValue& value, const UrlRewriter& rewrite) {
    if (value.type == ValueType::Url) {
        value.text = rewrite(value.text);
    } else if (value.type == ValueType::Raw) {
        value.text = rewriteUrlsInText(value.text, rewrite);
    }
    for (CssValue& item : value.items) {
        rewriteUrlsIn(item, rewrite);
    }
}

} // namespace

void rewriteUrls(StyleSheet& sheet, const UrlRewriter& rewrite) {
    // The selectors of one rule share their declarations, and so they share
    // the rewritten ones too. A block without a url() stays as it is.
    std::unordered_map<const DeclarationBlock*, std::shared_ptr<const DeclarationBlock>> rewritten;
    const auto rewriteBlock = [&](std::shared_ptr<const DeclarationBlock>& block) {
        if (!block) {
            return;
        }
        if (const auto it = rewritten.find(block.get()); it != rewritten.end()) {
            block = it->second;
            return;
        }
        const DeclarationBlock* original = block.get();
        if (std::any_of(original->begin(), original->end(),
                        [](const Declaration& declaration) { return hasUrl(declaration.value); })) {
            auto copy = std::make_shared<DeclarationBlock>(*original);
            for (Declaration& declaration : *copy) {
                rewriteUrlsIn(declaration.value, rewrite);
            }
            block = std::move(copy);
        }
        rewritten.emplace(original, block);
    };
    for (StyleRule& rule : sheet.rules) {
        rewriteBlock(rule.declarations);
    }
    for (KeyframesRule& keyframes : sheet.keyframes) {
        for (KeyframeStep& step : keyframes.steps) {
            rewriteBlock(step.declarations);
        }
    }
    for (FontFaceRule& face : sheet.fontFaces) {
        for (std::string& source : face.sources) {
            source = rewrite(source);
        }
    }
}

} // namespace xgu::css
