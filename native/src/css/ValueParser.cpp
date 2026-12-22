// The values of declarations as components: colours, lengths, calc(), functions.
// Whether a property takes them is asked in PropertyValues.cpp.

#include "css/ValueParser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace xgu::css {

std::string lowered(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

namespace {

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

} // namespace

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

} // namespace xgu::css
