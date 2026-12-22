// Values and declarations as text again, and the URLs of a sheet rewritten.

#include "css/StyleSheet.h"

#include "css/PropertyValues.h"
#include "css/ValueParser.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <utility>

namespace xgu::css {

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
            out = value.length.isFitContent() ? "fit-content" : "auto";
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
