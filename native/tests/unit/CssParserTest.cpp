#include "css/ComputedStyle.h"
#include "css/StyleSheet.h"
#include "css/SupportsCondition.h"
#include "css/Tokenizer.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

using namespace xgu;
using namespace xgu::css;

namespace {

DeclarationBlock parse(std::string_view text) { return parseDeclarationBlock(text); }

const Declaration* find(const DeclarationBlock& block, PropertyId property) {
    const Declaration* last = nullptr;
    for (const Declaration& declaration : block) {
        if (declaration.property == property) {
            last = &declaration;
        }
    }
    return last;
}

float lengthPx(const DeclarationBlock& block, PropertyId property) {
    const Declaration* declaration = find(block, property);
    return declaration && declaration->value.isLength() ? declaration->value.length.value : -12345.0f;
}

// The value a declaration serialises to, empty when it was rejected.
std::string textOf(std::string_view css, PropertyId property) {
    const DeclarationBlock block = parse(css);
    const Declaration* declaration = find(block, property);
    return declaration ? serializeValue(declaration->value) : std::string();
}

bool anyContains(const std::vector<std::string>& messages, std::string_view text) {
    for (const std::string& message : messages) {
        if (message.find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(CssTokenizer, ProducesTheExpectedTokens) {
    Tokenizer tokenizer("div#id.cls { width: 10px; color: #fff }");
    EXPECT_EQ(tokenizer.nextSkippingSpace().type, TokenType::Ident);
    EXPECT_EQ(tokenizer.nextSkippingSpace().type, TokenType::Hash);
    Token delim = tokenizer.nextSkippingSpace();
    EXPECT_TRUE(delim.isDelim('.'));
    EXPECT_EQ(tokenizer.nextSkippingSpace().type, TokenType::Ident);
    EXPECT_EQ(tokenizer.nextSkippingSpace().type, TokenType::LeftBrace);
}

TEST(CssTokenizer, NumbersUnitsStringsAndComments) {
    Tokenizer tokenizer("/* skip */ 12px 50% 1.5 \"text\" url(a/b.png) rgba(");
    Token token = tokenizer.nextSkippingSpace();
    EXPECT_EQ(token.type, TokenType::Dimension);
    EXPECT_EQ(token.unit, "px");
    EXPECT_DOUBLE_EQ(token.number, 12.0);

    token = tokenizer.nextSkippingSpace();
    EXPECT_EQ(token.type, TokenType::Percentage);
    EXPECT_DOUBLE_EQ(token.number, 50.0);

    token = tokenizer.nextSkippingSpace();
    EXPECT_EQ(token.type, TokenType::Number);
    EXPECT_DOUBLE_EQ(token.number, 1.5);

    token = tokenizer.nextSkippingSpace();
    EXPECT_EQ(token.type, TokenType::String);
    EXPECT_EQ(token.value, "text");

    token = tokenizer.nextSkippingSpace();
    EXPECT_EQ(token.type, TokenType::Url);
    EXPECT_EQ(token.value, "a/b.png");

    token = tokenizer.nextSkippingSpace();
    EXPECT_EQ(token.type, TokenType::Function);
    EXPECT_EQ(token.value, "rgba");
}

TEST(CssParser, LengthsAndUnits) {
    const DeclarationBlock block = parse("width: 10px; height: 50%; margin-top: 2em; padding-top: 1.5rem;"
                                          "left: -5px; min-width: 0; max-width: none; font-size: 12pt");
    EXPECT_EQ(find(block, PropertyId::Width)->value.length, Length::px(10.0f));
    EXPECT_EQ(find(block, PropertyId::Height)->value.length, Length::percent(50.0f));
    EXPECT_EQ(find(block, PropertyId::MarginTop)->value.length.unit, LengthUnit::Em);
    EXPECT_EQ(find(block, PropertyId::PaddingTop)->value.length.unit, LengthUnit::Rem);
    EXPECT_FLOAT_EQ(lengthPx(block, PropertyId::Left), -5.0f);
    EXPECT_TRUE(find(block, PropertyId::MaxWidth)->value.length.isNone());
    EXPECT_FLOAT_EQ(find(block, PropertyId::FontSize)->value.length.value, 16.0f); // 12pt = 16px
}

TEST(CssParser, RejectsInvalidValues) {
    EXPECT_TRUE(parse("width: red").empty()) << "a colour is not a length";
    EXPECT_TRUE(parse("width: 10").empty()) << "unitless lengths other than 0 are invalid";
    EXPECT_TRUE(parse("display: sideways").empty());
    EXPECT_TRUE(parse("color: notacolor").empty());
    EXPECT_TRUE(parse("padding-top: -5px").empty()) << "padding may not be negative";
    EXPECT_TRUE(parse("nonsense: 1px").empty());
    EXPECT_FALSE(parse("width: 0").empty()) << "unitless zero is allowed";
}

TEST(CssParser, Colors) {
    const DeclarationBlock block = parse("color: #abc; background-color: #11223344;"
                                          "border-top-color: rgb(1, 2, 3); border-left-color: rgba(4, 5, 6, 0.5)");
    EXPECT_EQ(find(block, PropertyId::Color)->value.color, Color::rgba(0xAA, 0xBB, 0xCC));
    EXPECT_EQ(find(block, PropertyId::BackgroundColor)->value.color, Color::rgba(0x11, 0x22, 0x33, 0x44));
    EXPECT_EQ(find(block, PropertyId::BorderTopColor)->value.color, Color::rgba(1, 2, 3));
    EXPECT_EQ(find(block, PropertyId::BorderLeftColor)->value.color.a, 128);

    const DeclarationBlock named = parse("color: red; background-color: transparent");
    EXPECT_EQ(find(named, PropertyId::Color)->value.color, Color::rgba(255, 0, 0));
    EXPECT_TRUE(find(named, PropertyId::BackgroundColor)->value.color.isTransparent());

    const DeclarationBlock hsl = parse("color: hsl(0, 100%, 50%)");
    EXPECT_EQ(find(hsl, PropertyId::Color)->value.color, Color::rgba(255, 0, 0));
}

TEST(CssParser, EveryNamedColourOfCss) {
    const auto colourOf = [](const char* name) {
        const DeclarationBlock block = parse(std::string("color: ") + name);
        return block.empty() ? Color::rgba(1, 2, 3, 4) : find(block, PropertyId::Color)->value.color;
    };
    EXPECT_EQ(colourOf("aliceblue"), Color::rgba(240, 248, 255)) << "the first";
    EXPECT_EQ(colourOf("yellowgreen"), Color::rgba(154, 205, 50)) << "the last";
    EXPECT_EQ(colourOf("violet"), Color::rgba(238, 130, 238));
    EXPECT_EQ(colourOf("rebeccapurple"), Color::rgba(102, 51, 153));
    EXPECT_EQ(colourOf("darkseagreen"), Color::rgba(143, 188, 143));
    EXPECT_EQ(colourOf("LightGoldenRodYellow"), Color::rgba(250, 250, 210)) << "in any case";
    EXPECT_EQ(colourOf("slategrey"), colourOf("slategray"));
    EXPECT_TRUE(colourOf("transparent").isTransparent());
    EXPECT_EQ(colourOf("violets"), Color::rgba(1, 2, 3, 4)) << "no colour";
    EXPECT_EQ(colourOf("light-blue"), Color::rgba(1, 2, 3, 4)) << "no colour";
}

TEST(CssParser, ExpandsBoxShorthands) {
    const DeclarationBlock one = parse("margin: 5px");
    EXPECT_FLOAT_EQ(lengthPx(one, PropertyId::MarginTop), 5.0f);
    EXPECT_FLOAT_EQ(lengthPx(one, PropertyId::MarginRight), 5.0f);
    EXPECT_FLOAT_EQ(lengthPx(one, PropertyId::MarginBottom), 5.0f);
    EXPECT_FLOAT_EQ(lengthPx(one, PropertyId::MarginLeft), 5.0f);

    const DeclarationBlock two = parse("padding: 1px 2px");
    EXPECT_FLOAT_EQ(lengthPx(two, PropertyId::PaddingTop), 1.0f);
    EXPECT_FLOAT_EQ(lengthPx(two, PropertyId::PaddingRight), 2.0f);
    EXPECT_FLOAT_EQ(lengthPx(two, PropertyId::PaddingBottom), 1.0f);
    EXPECT_FLOAT_EQ(lengthPx(two, PropertyId::PaddingLeft), 2.0f);

    const DeclarationBlock four = parse("margin: 1px 2px 3px 4px");
    EXPECT_FLOAT_EQ(lengthPx(four, PropertyId::MarginTop), 1.0f);
    EXPECT_FLOAT_EQ(lengthPx(four, PropertyId::MarginRight), 2.0f);
    EXPECT_FLOAT_EQ(lengthPx(four, PropertyId::MarginBottom), 3.0f);
    EXPECT_FLOAT_EQ(lengthPx(four, PropertyId::MarginLeft), 4.0f);

    // Later declarations win, which is why shorthands must expand at parse time.
    const DeclarationBlock ordered = parse("margin: 0; margin-top: 5px");
    EXPECT_FLOAT_EQ(lengthPx(ordered, PropertyId::MarginTop), 5.0f);
    EXPECT_FLOAT_EQ(lengthPx(ordered, PropertyId::MarginLeft), 0.0f);
}

TEST(CssParser, ExpandsBorderShorthand) {
    const DeclarationBlock block = parse("border: 2px solid #ff0000");
    EXPECT_FLOAT_EQ(lengthPx(block, PropertyId::BorderTopWidth), 2.0f);
    EXPECT_FLOAT_EQ(lengthPx(block, PropertyId::BorderLeftWidth), 2.0f);
    EXPECT_TRUE(find(block, PropertyId::BorderTopStyle)->value.isKeyword(Atom("solid")));
    EXPECT_EQ(find(block, PropertyId::BorderBottomColor)->value.color, Color::rgba(255, 0, 0));

    const DeclarationBlock side = parse("border-left: 1px dashed blue");
    EXPECT_FLOAT_EQ(lengthPx(side, PropertyId::BorderLeftWidth), 1.0f);
    EXPECT_EQ(find(side, PropertyId::BorderTopWidth), nullptr) << "only the named side is set";
}

TEST(CssParser, ExpandsFlexGapOverflowAndBackground) {
    const DeclarationBlock flex = parse("flex: 1 2 30px");
    EXPECT_FLOAT_EQ(find(flex, PropertyId::FlexGrow)->value.length.value, 1.0f);
    EXPECT_FLOAT_EQ(find(flex, PropertyId::FlexShrink)->value.length.value, 2.0f);
    EXPECT_FLOAT_EQ(lengthPx(flex, PropertyId::FlexBasis), 30.0f);

    const DeclarationBlock flexOne = parse("flex: 1");
    EXPECT_FLOAT_EQ(find(flexOne, PropertyId::FlexGrow)->value.length.value, 1.0f);
    EXPECT_FLOAT_EQ(find(flexOne, PropertyId::FlexShrink)->value.length.value, 1.0f);

    EXPECT_TRUE(parse("flex: -1").empty()) << "as flex-grow: -1 is";

    const DeclarationBlock none = parse("flex: none");
    EXPECT_FLOAT_EQ(find(none, PropertyId::FlexGrow)->value.length.value, 0.0f);
    EXPECT_FLOAT_EQ(find(none, PropertyId::FlexShrink)->value.length.value, 0.0f);

    const DeclarationBlock gap = parse("gap: 4px 8px");
    EXPECT_FLOAT_EQ(lengthPx(gap, PropertyId::RowGap), 4.0f);
    EXPECT_FLOAT_EQ(lengthPx(gap, PropertyId::ColumnGap), 8.0f);

    const DeclarationBlock overflow = parse("overflow: hidden");
    EXPECT_TRUE(find(overflow, PropertyId::OverflowX)->value.isKeyword(Atom("hidden")));
    EXPECT_TRUE(find(overflow, PropertyId::OverflowY)->value.isKeyword(Atom("hidden")));

    const DeclarationBlock background = parse("background: #101010 url(bg.png) no-repeat");
    EXPECT_EQ(find(background, PropertyId::BackgroundColor)->value.color, Color::rgba(0x10, 0x10, 0x10));
    EXPECT_EQ(find(background, PropertyId::BackgroundImage)->value.text, "bg.png");
    EXPECT_TRUE(find(background, PropertyId::BackgroundRepeat)->value.isKeyword(Atom("no-repeat")));
}

TEST(CssParser, ImportantAndCaseInsensitivity) {
    const DeclarationBlock block = parse("COLOR: RED !IMPORTANT; Width: 10PX");
    const Declaration* color = find(block, PropertyId::Color);
    ASSERT_NE(color, nullptr);
    EXPECT_TRUE(color->important);
    EXPECT_FLOAT_EQ(lengthPx(block, PropertyId::Width), 10.0f);
    EXPECT_FALSE(find(block, PropertyId::Width)->important);
}

TEST(CssParser, StyleSheetRulesAndSelectors) {
    const StyleSheet sheet = parseStyleSheet(".a, #b > span { color: red; }\n"
                                              "div { width: 1px }\n"
                                              "@container (min-width: 9px) { p { color: blue } }\n"
                                              "bad!!selector { color: red }\n");
    // Two selectors in the first rule plus the div rule.
    EXPECT_EQ(sheet.rules.size(), 3u);
    EXPECT_EQ(sheet.rules[0].order, 0u);
    EXPECT_EQ(sheet.rules[1].order, 1u);
    EXPECT_EQ(sheet.warnings.size(), 2u) << "the at-rule and the bad selector are reported";
}

TEST(CssParser, MediaRulesKeepTheirQueryAndTheirPlace) {
    const StyleSheet sheet = parseStyleSheet("a { color: red }\n"
                                              "@media (min-width: 600px) {\n"
                                              "  b { color: blue }\n"
                                              "  @media (orientation: portrait) { i { color: green } }\n"
                                              "  @keyframes k { to { opacity: 0 } }\n"
                                              "}\n"
                                              "@media (min-width: 50%) { u { color: red } }\n"
                                              "p { color: black }\n",
                                              Origin::Author, 0, "menu.css");
    ASSERT_EQ(sheet.rules.size(), 5u);
    EXPECT_EQ(sheet.rules[0].media, nullptr);
    ASSERT_NE(sheet.rules[1].media, nullptr);
    EXPECT_EQ(sheet.rules[1].order, 1u) << "a rule in @media takes its place in the order of the sheet";
    EXPECT_EQ(sheet.rules[4].order, 4u);
    EXPECT_EQ(sheet.rules[4].media, nullptr);
    EXPECT_TRUE(sheet.rules[1].media->matches({800.0f, 600.0f, 1.0f}));
    EXPECT_FALSE(sheet.rules[2].media->matches({800.0f, 600.0f, 1.0f})) << "the nested one needs both";
    EXPECT_TRUE(sheet.rules[2].media->matches({800.0f, 900.0f, 1.0f}));
    EXPECT_FALSE(sheet.rules[3].media->matches({800.0f, 600.0f, 1.0f}));
    ASSERT_EQ(sheet.keyframes.size(), 1u);
    EXPECT_EQ(sheet.keyframes[0].media, sheet.rules[1].media);
    ASSERT_EQ(sheet.warnings.size(), 1u);
    EXPECT_NE(sheet.warnings[0].find("menu.css:7: media feature (min-width: 50%)"), std::string::npos)
        << sheet.warnings[0];
}

TEST(CssParser, TransformFunctions) {
    const DeclarationBlock block = parse("transform: translate(10px, 20px) rotate(45deg) scale(2)");
    const Declaration* declaration = find(block, PropertyId::Transform);
    ASSERT_NE(declaration, nullptr);
    ASSERT_EQ(declaration->value.type, ValueType::List);
    ASSERT_EQ(declaration->value.items.size(), 3u);
    EXPECT_EQ(declaration->value.items[0].keyword, Atom("translate"));
    EXPECT_EQ(declaration->value.items[1].keyword, Atom("rotate"));
    EXPECT_FLOAT_EQ(declaration->value.items[1].items[0].length.value, 45.0f);
}

TEST(CssParser, BoxShadowAndTextDecoration) {
    const DeclarationBlock shadow = parse("box-shadow: 2px 3px 4px 1px rgba(0,0,0,0.5)");
    const Declaration* declaration = find(shadow, PropertyId::BoxShadow);
    ASSERT_NE(declaration, nullptr);
    EXPECT_EQ(declaration->value.type, ValueType::List);

    const DeclarationBlock decoration = parse("text-decoration: underline red");
    EXPECT_NE(find(decoration, PropertyId::TextDecorationLine), nullptr);
    EXPECT_EQ(find(decoration, PropertyId::TextDecorationColor)->value.color, Color::rgba(255, 0, 0));
}

TEST(CssParser, TextShadowIsAListOfLayers) {
    const DeclarationBlock block = parse("text-shadow: 1px 2px 3px red, #00ff00 -1px 0");
    const Declaration* declaration = find(block, PropertyId::TextShadow);
    ASSERT_NE(declaration, nullptr);
    ASSERT_EQ(declaration->value.type, ValueType::List);
    ASSERT_EQ(declaration->value.items.size(), 2u);

    const CssValue& first = declaration->value.items[0];
    ASSERT_EQ(first.items.size(), 4u) << "x, y, blur and the colour";
    EXPECT_FLOAT_EQ(first.items[2].length.value, 3.0f);
    EXPECT_EQ(first.items[3].color, Color::rgba(255, 0, 0));

    const CssValue& second = declaration->value.items[1];
    ASSERT_EQ(second.items.size(), 4u) << "a colour may come first, and a missing blur is 0";
    EXPECT_FLOAT_EQ(second.items[0].length.value, -1.0f);
    EXPECT_FLOAT_EQ(second.items[2].length.value, 0.0f);
    EXPECT_EQ(second.items[3].color, Color::rgba(0, 255, 0));

    const DeclarationBlock noColor = parse("text-shadow: 0 0 4px currentcolor");
    ASSERT_NE(find(noColor, PropertyId::TextShadow), nullptr);
    EXPECT_EQ(find(noColor, PropertyId::TextShadow)->value.items[0].items.size(), 3u) << "currentColor stays implicit";
    EXPECT_NE(find(parse("text-shadow: none"), PropertyId::TextShadow), nullptr);
}

TEST(CssParser, InvalidTextShadowsAreRejected) {
    EXPECT_TRUE(parse("text-shadow: 1px").empty()) << "both offsets are required";
    EXPECT_TRUE(parse("text-shadow: 1px 1px 1px 1px").empty()) << "there is no spread";
    EXPECT_TRUE(parse("text-shadow: 1px 1px -2px").empty()) << "the blur cannot be negative";
    EXPECT_TRUE(parse("text-shadow: inset 1px 1px").empty()) << "there is no inset";
    EXPECT_TRUE(parse("text-shadow: 1px red 1px").empty()) << "the lengths are one run";
    EXPECT_TRUE(parse("text-shadow: 1px 1px red blue").empty()) << "one colour per layer";
    EXPECT_TRUE(parse("text-shadow: 1px 1px, none").empty()) << "none is not a layer";
    EXPECT_TRUE(parse("text-shadow: 1 1").empty()) << "unitless lengths other than 0 are invalid";
}

TEST(CssParser, TextShadowSerializesWithCommas) {
    const std::string text = serializeDeclarations(parse("text-shadow: 1px 2px red, 0 0 4px #0000ff"));
    EXPECT_NE(text.find("text-shadow: 1px 2px 0px #ff0000, 0 0 4px #0000ff;"), std::string::npos) << text;
}

TEST(CssParser, SerializesBackToText) {
    const DeclarationBlock block = parse("color: #ff0000; width: 10px");
    const std::string text = serializeDeclarations(block);
    EXPECT_NE(text.find("color: #ff0000;"), std::string::npos) << text;
    EXPECT_NE(text.find("width: 10px;"), std::string::npos) << text;
}

TEST(CssParser, BoxShadowIsAListOfLayers) {
    const DeclarationBlock block = parse("box-shadow: 0 1px 2px red, inset 0 0 0 1px #00ff00, 3px 4px");
    const Declaration* declaration = find(block, PropertyId::BoxShadow);
    ASSERT_NE(declaration, nullptr);
    ASSERT_EQ(declaration->value.items.size(), 3u);
    EXPECT_EQ(declaration->value.items[0].items[4].color, Color::rgba(255, 0, 0));
    EXPECT_FLOAT_EQ(declaration->value.items[1].items[3].length.value, 1.0f) << "the spread";
    EXPECT_TRUE(declaration->value.items[1].items.back().isKeyword("inset"));
    EXPECT_EQ(declaration->value.items[2].items.size(), 4u) << "no colour means currentColor";

    EXPECT_TRUE(parse("box-shadow: 1px 1px red, nonsense").empty()) << "one bad layer spoils the list";
    EXPECT_TRUE(parse("box-shadow: 1px 1px -1px red").empty()) << "the blur cannot be negative";
}

TEST(CssParser, FontFamilyKeepsTheWholeList) {
    const DeclarationBlock block = parse("font-family: \"Press Start 2P\", Roboto Mono, SANS-SERIF");
    const Declaration* declaration = find(block, PropertyId::FontFamily);
    ASSERT_NE(declaration, nullptr);
    ASSERT_EQ(declaration->value.items.size(), 3u);
    EXPECT_EQ(declaration->value.items[0].items[0].text, "Press Start 2P");
    EXPECT_EQ(declaration->value.items[1].items[0].text, "Roboto Mono") << "several words are one name";
    EXPECT_EQ(declaration->value.items[2].items[0].keyword.string(), "sans-serif");
}

TEST(CssParser, TransitionKeepsItsLayersApart) {
    const DeclarationBlock block = parse("transition: opacity 200ms ease-in 1s, transform .5s");
    const Declaration* declaration = find(block, PropertyId::Transition);
    ASSERT_NE(declaration, nullptr);
    ASSERT_EQ(declaration->value.items.size(), 2u);
    EXPECT_EQ(declaration->value.items[0].items.size(), 4u);
    EXPECT_EQ(declaration->value.items[1].items.size(), 2u);
    EXPECT_EQ(serializeValue(declaration->value), "opacity 0.2s ease-in 1s, transform 0.5s")
        << "a time is nothing without its unit";
}

TEST(CssParser, TransitionAndAnimationLonghands) {
    EXPECT_EQ(textOf("transition-property: opacity, left", PropertyId::TransitionProperty), "opacity, left");
    EXPECT_EQ(textOf("transition-duration: 1s, 250ms", PropertyId::TransitionDuration), "1s, 0.25s");
    EXPECT_EQ(textOf("animation-name: FadeIn", PropertyId::AnimationName), "FadeIn") << "names keep their case";
    EXPECT_EQ(textOf("animation-iteration-count: infinite", PropertyId::AnimationIterationCount), "infinite");
    EXPECT_EQ(textOf("animation-fill-mode: both", PropertyId::AnimationFillMode), "both");
    EXPECT_TRUE(parse("transition-duration: 1px").empty());
    EXPECT_TRUE(parse("transition-duration: -1s").empty());
    EXPECT_TRUE(parse("animation-direction: sideways").empty());
}

TEST(CssParser, BackgroundTakesGradientsAndCurrentColor) {
    const DeclarationBlock gradient = parse("background: linear-gradient(to right, red, blue) no-repeat, #102030");
    EXPECT_NE(find(gradient, PropertyId::BackgroundImage), nullptr);

    const DeclarationBlock block = parse("background: linear-gradient(red, blue) #102030");
    ASSERT_NE(find(block, PropertyId::BackgroundImage), nullptr);
    EXPECT_EQ(find(block, PropertyId::BackgroundImage)->value.keyword, Atom("linear-gradient"));
    EXPECT_EQ(find(block, PropertyId::BackgroundColor)->value.color, Color::rgba(0x10, 0x20, 0x30));

    const DeclarationBlock current = parse("background: currentcolor");
    ASSERT_NE(find(current, PropertyId::BackgroundColor), nullptr);
    EXPECT_TRUE(find(current, PropertyId::BackgroundColor)->value.isKeyword("currentcolor"));
}

TEST(CssParser, BackgroundWithAnUnknownPartIsRejected) {
    std::vector<std::string> warnings;
    EXPECT_TRUE(parseDeclarationBlock("background: red wobbly", &warnings).empty())
        << "half of a value is worse than none";
    EXPECT_TRUE(anyContains(warnings, "background"));
}

TEST(CssParser, BackgroundReadsPositionAndSize) {
    const DeclarationBlock block = parse("background: url(a.png) center / cover no-repeat");
    EXPECT_EQ(serializeValue(find(block, PropertyId::BackgroundPosition)->value), "50% 50%");
    EXPECT_TRUE(find(block, PropertyId::BackgroundSize)->value.isKeyword("cover"));
    EXPECT_TRUE(find(block, PropertyId::BackgroundRepeat)->value.isKeyword("no-repeat"));
}

TEST(CssParser, PositionKeywordsComeInAnyOrder) {
    EXPECT_EQ(textOf("background-position: top right", PropertyId::BackgroundPosition), "100% 0%");
    EXPECT_EQ(textOf("background-position: bottom", PropertyId::BackgroundPosition), "50% 100%");
    EXPECT_EQ(textOf("transform-origin: top left", PropertyId::TransformOrigin), "0% 0%");
    EXPECT_EQ(textOf("transform-origin: 10px", PropertyId::TransformOrigin), "10px 50%");
    EXPECT_TRUE(parse("transform-origin: left left").empty());
}

TEST(CssParser, EllipticalRadiiUseTheFirstSet) {
    const DeclarationBlock block = parse("border-radius: 10px 20px / 5px");
    EXPECT_FLOAT_EQ(lengthPx(block, PropertyId::BorderTopLeftRadius), 10.0f);
    EXPECT_FLOAT_EQ(lengthPx(block, PropertyId::BorderTopRightRadius), 20.0f);
    EXPECT_FLOAT_EQ(lengthPx(block, PropertyId::BorderBottomRightRadius), 10.0f);
}

TEST(CssParser, CommentsMayStandAnywhere) {
    const StyleSheet sheet = parseStyleSheet("/* { not a rule } */ .a /* ; } */ { width: /* 1px */ 2px; /* height: 3px; */ }"
                                             ".b { height: 4px }");
    ASSERT_EQ(sheet.rules.size(), 2u);
    EXPECT_FLOAT_EQ(lengthPx(*sheet.rules[0].declarations, PropertyId::Width), 2.0f);
    EXPECT_EQ(find(*sheet.rules[0].declarations, PropertyId::Height), nullptr);
    EXPECT_FLOAT_EQ(lengthPx(*sheet.rules[1].declarations, PropertyId::Height), 4.0f);
}

TEST(CssParser, BracesAndSemicolonsInsideStringsAreText) {
    const StyleSheet sheet = parseStyleSheet(".a[data-x=\"}{;\"] { font-family: \"a;b}\"; width: 2px }"
                                             ".b { background-image: url(data:image/png;base64,AA==); height: 4px }");
    ASSERT_EQ(sheet.rules.size(), 2u);
    EXPECT_FLOAT_EQ(lengthPx(*sheet.rules[0].declarations, PropertyId::Width), 2.0f);
    EXPECT_EQ(find(*sheet.rules[1].declarations, PropertyId::BackgroundImage)->value.text, "data:image/png;base64,AA==");
    EXPECT_FLOAT_EQ(lengthPx(*sheet.rules[1].declarations, PropertyId::Height), 4.0f);
}

TEST(CssParser, WarningsNameTheSheetAndTheLine) {
    const StyleSheet sheet =
        parseStyleSheet("/* a\n comment */\n.a {\n  width: 1px;\n  widht: 2px;\n}\n", Origin::Author, 0, "menu.css");
    ASSERT_EQ(sheet.warnings.size(), 1u);
    EXPECT_EQ(sheet.warnings[0].rfind("menu.css:5: ", 0), 0u) << sheet.warnings[0];
    EXPECT_NE(sheet.warnings[0].find("widht"), std::string::npos) << sheet.warnings[0];
}

TEST(CssParser, CalcFoldsWhatItCan) {
    EXPECT_EQ(textOf("width: calc(2px + 3 * 4px)", PropertyId::Width), "14px") << "products bind tighter";
    EXPECT_EQ(textOf("width: calc((2px + 3px) * 4)", PropertyId::Width), "20px");
    EXPECT_EQ(textOf("width: calc(100% / 4)", PropertyId::Width), "25%");
    EXPECT_EQ(textOf("width: calc(10px - calc(4px / 2))", PropertyId::Width), "8px");
    EXPECT_EQ(textOf("opacity: calc(1 / 4)", PropertyId::Opacity), "0.25");

    const DeclarationBlock mixed = parse("width: calc(2em + 10px)");
    ASSERT_NE(find(mixed, PropertyId::Width), nullptr);
    EXPECT_TRUE(find(mixed, PropertyId::Width)->value.isCalc()) << "em is not known before the cascade";
    LengthContext context;
    context.fontSize = 20.0f;
    EXPECT_EQ(resolveCalc(find(mixed, PropertyId::Width)->value, context).length, Length::px(50.0f));
}

TEST(CssParser, CalcRejectsWhatItCannotExpress) {
    std::vector<std::string> warnings;
    EXPECT_TRUE(parseDeclarationBlock("width: min(100%, 20px)", &warnings).empty());
    EXPECT_TRUE(anyContains(warnings, "max-width")) << "the message has to say what to do instead";
    EXPECT_TRUE(parse("width: calc(1px +2px)").empty()) << "+ and - need white space around them";
    EXPECT_TRUE(parse("width: calc(1px * 2px)").empty());
    EXPECT_TRUE(parse("width: calc(1px / 0)").empty());
    EXPECT_TRUE(parse("width: calc(1px").empty() || textOf("width: calc(1px", PropertyId::Width) == "1px");
    EXPECT_TRUE(parse("width: " + std::string(5000, '(') + "1px").empty()) << "and no stack overflow";
    std::string nested = "1px";
    for (int i = 0; i < 2000; ++i) {
        nested = "calc(" + nested + ")";
    }
    EXPECT_TRUE(parse("width: " + nested).empty());
}

TEST(CssParser, CustomPropertiesKeepTheirText) {
    const DeclarationBlock block = parse("--Accent: #Ff0000 ; --empty:; color: var(--Accent, red)");
    ASSERT_EQ(block.size(), 3u);
    EXPECT_EQ(block[0].property, PropertyId::Custom);
    EXPECT_EQ(block[0].name.string(), "--Accent") << "names are case-sensitive";
    EXPECT_EQ(block[0].value.text, "#Ff0000");
    EXPECT_EQ(block[1].value.text, "");
    EXPECT_EQ(find(block, PropertyId::Color)->value.type, ValueType::Raw);

    const std::string text = serializeDeclarations(parse("--a: 1px; margin: var(--a) 2px"));
    EXPECT_NE(text.find("--a: 1px;"), std::string::npos) << text;
    EXPECT_NE(text.find("margin: var(--a) 2px;"), std::string::npos) << text;
    EXPECT_EQ(text.find("margin-top"), std::string::npos) << "a shorthand is written back as one: " << text;
}

TEST(CssParser, AValueKeptAsTextHasToBeComplete) {
    // In a style attribute an open bracket would swallow the declarations after it.
    for (const char* value : {"calc(", "a) b", "\"open", "1px; color: red", "{ a: b }", "url(", "[a)", "x\\"}) {
        DeclarationBlock block;
        EXPECT_FALSE(parseDeclaration("--a", value, block)) << value;
        EXPECT_FALSE(parseDeclaration("width", std::string("var(--a) ") + value, block)) << value;
        EXPECT_TRUE(block.empty()) << value;
    }
    DeclarationBlock block;
    EXPECT_TRUE(parseDeclaration("--a", "url(data:image/png;base64,AA==) /* ; */ \"}\"", block));
    EXPECT_EQ(parse(serializeDeclarations(block)).size(), 1u);
}

TEST(CssParser, HugeNumbersStayFinite) {
    for (const char* value : {"1e99px", "calc(1e9px * 1e9 * 1e30)", "calc(1px / 1e-99)"}) {
        const DeclarationBlock block = parse(std::string("width: ") + value);
        ASSERT_EQ(block.size(), 1u) << value;
        EXPECT_TRUE(std::isfinite(block[0].value.length.value)) << value;
        EXPECT_EQ(parse(serializeDeclarations(block)).size(), 1u) << serializeDeclarations(block);
    }
}

TEST(CssParser, SubstitutesVariables) {
    const std::unordered_map<std::string, std::string> values{{"--a", "1px"}, {"--b", "red"}};
    const auto lookup = [&](const Atom& name) -> const std::string* {
        const auto it = values.find(name.string());
        return it == values.end() ? nullptr : &it->second;
    };
    const auto substituted = [&](std::string_view text) {
        std::string out;
        std::string missing;
        if (!substituteVariables(text, lookup, out, &missing)) {
            return "missing " + missing;
        }
        // A value is set off with spaces, so that it cannot join its neighbours.
        std::string compact;
        for (const char c : out) {
            if (c != ' ' || (!compact.empty() && compact.back() != ' ')) {
                compact += c;
            }
        }
        while (!compact.empty() && compact.back() == ' ') {
            compact.pop_back();
        }
        return compact;
    };
    EXPECT_EQ(substituted("var(--a) solid var( --b )"), "1px solid red");
    EXPECT_EQ(substituted("var(--c, 2px)"), "2px");
    EXPECT_EQ(substituted("var(--c, var(--a))"), "1px");
    EXPECT_EQ(substituted("calc(var(--a) * 2)"), "calc( 1px * 2)");
    EXPECT_EQ(substituted("var(--c)"), "missing --c");
    EXPECT_FALSE(containsVariables("\"var(--a)\""));
}

TEST(CssParser, EditsDeclarationsByName) {
    DeclarationBlock block = parse("color: red");
    EXPECT_TRUE(setDeclaration(block, "--a", "1px"));
    EXPECT_TRUE(setDeclaration(block, "--b", "2px"));
    EXPECT_TRUE(setDeclaration(block, "--a", "3px"));
    EXPECT_EQ(declarationText(block, "--a"), "3px");
    EXPECT_EQ(declarationText(block, "--b"), "2px") << "custom properties share an id but not a value";
    EXPECT_EQ(block.size(), 3u) << "setting again replaces";

    EXPECT_FALSE(setDeclaration(block, "color", "wobbly"));
    EXPECT_EQ(declarationText(block, "color"), "#ff0000") << "an invalid value changes nothing";

    EXPECT_TRUE(setDeclaration(block, "margin", "4px"));
    EXPECT_EQ(declarationText(block, "margin-left"), "4px");
    EXPECT_TRUE(removeDeclaration(block, "margin")) << "a shorthand takes out its longhands";
    EXPECT_EQ(declarationText(block, "margin-left"), "");
    EXPECT_TRUE(removeDeclaration(block, "--a"));
    EXPECT_FALSE(removeDeclaration(block, "--a"));
    EXPECT_EQ(declarationText(block, "--b"), "2px");

    EXPECT_TRUE(isPropertyName("--x"));
    EXPECT_TRUE(isPropertyName("background"));
    EXPECT_FALSE(isPropertyName("backgrund"));
}

TEST(CssParser, SerializedStylesParseToTheSameStyles) {
    // Every write to element.style goes through this, so nothing may get lost.
    constexpr const char* kStyles[] = {
        "background: linear-gradient(45deg, red 10%, currentcolor) no-repeat; background-size: 10px auto",
        "background: url(\"a b;c.png\") center / cover #102030",
        "box-shadow: inset 1px 2px 3px 4px red, 0 0 1em; text-shadow: 1px 1px red, 2px 2px",
        "transition: opacity 0.25s ease-in 1s, transform 1ms cubic-bezier(0.1, 0.7, 1, 0.1)",
        "animation: SlideIn 2s linear 1s infinite alternate both; animation-duration: 3s",
        "transform: translate(-50%, 10px) rotate(0.25turn) scale(1.5); transform-origin: right 2em",
        "font: italic 700 12px/1.5 \"Press Start\", Inter, sans-serif; width: calc(2em + 3px)",
        "--a: 2px ; --b:; margin: var(--a) 1px !important; color: var(--c, rgba(1, 2, 3, 0.5))",
        "aspect-ratio: 16 / 9; flex: 1 0 auto; border: 1px dashed; cursor: pointer; opacity: 0.333333",
        "background: conic-gradient(from 0.5turn at left 2em, red 0 90deg, currentcolor 50%, blue 0) #102030",
        "background-image: radial-gradient(circle at 10% 20px, red, blue)",
        "filter: blur() brightness(150%) contrast(0.5) drop-shadow(red 1px 2px 3px) hue-rotate(1rad) saturate(2)",
        "backdrop-filter: blur(calc(1em + 2px)) grayscale(1) invert(1) opacity(50%) sepia(0.3)",
        "clip-path: inset(1px 20% 0 -3px round 2px 3em / 4px)",
        "clip-path: circle(closest-side at top)",
        "clip-path: ellipse(10px farthest-side) border-box",
        "clip-path: polygon(evenodd, 0 0, 100% 0, 50% 2em)",
        "mask: url(\"unity:shape\") 50% 0 / 10px auto repeat-x; mask-repeat: no-repeat",
    };
    for (const char* style : kStyles) {
        std::vector<std::string> warnings;
        const DeclarationBlock block = parseDeclarationBlock(style, &warnings);
        // The one remark is about the elliptical corners.
        EXPECT_EQ(warnings.size(), std::string_view(style).find(" / 4px)") != std::string_view::npos ? 1u : 0u)
            << style << ": " << (warnings.empty() ? "" : warnings.front());
        const std::string text = serializeDeclarations(block);
        warnings.clear();
        EXPECT_EQ(serializeDeclarations(parseDeclarationBlock(text, &warnings)), text);
        EXPECT_LE(warnings.size(), 1u) << text << ": " << (warnings.empty() ? "" : warnings.front());
    }
}

TEST(CssParser, FontShorthand) {
    const DeclarationBlock block = parse("font: italic bold 16px/1.5 \"Inter\", sans-serif");
    EXPECT_TRUE(find(block, PropertyId::FontStyle)->value.isKeyword("italic"));
    EXPECT_FLOAT_EQ(find(block, PropertyId::FontWeight)->value.length.value, 700.0f);
    EXPECT_FLOAT_EQ(lengthPx(block, PropertyId::FontSize), 16.0f);
    EXPECT_FLOAT_EQ(find(block, PropertyId::LineHeight)->value.length.value, 1.5f);
    EXPECT_EQ(find(block, PropertyId::FontFamily)->value.items.size(), 2u);

    const DeclarationBlock minimal = parse("font: 12px serif");
    EXPECT_TRUE(find(minimal, PropertyId::LineHeight)->value.isKeyword("normal")) << "what is left out is reset";
    EXPECT_TRUE(parse("font: bold 12px").empty()) << "the family is required";
}

TEST(CssParser, AspectRatioObjectFitAndVerticalAlign) {
    EXPECT_FLOAT_EQ(find(parse("aspect-ratio: 16 / 8"), PropertyId::AspectRatio)->value.length.value, 2.0f);
    EXPECT_FLOAT_EQ(find(parse("aspect-ratio: 1.5"), PropertyId::AspectRatio)->value.length.value, 1.5f);
    EXPECT_TRUE(parse("aspect-ratio: -1").empty());
    EXPECT_FALSE(parse("object-fit: scale-down").empty());
    EXPECT_TRUE(parse("object-fit: stretch").empty());
    EXPECT_FALSE(parse("vertical-align: middle").empty());
}

TEST(CssParser, GlobalKeywordsWorkOnEveryPropertyAndShorthand) {
    const DeclarationBlock block = parse("margin: inherit; width: unset; box-shadow: initial");
    EXPECT_TRUE(find(block, PropertyId::MarginLeft)->value.isKeyword("inherit"));
    EXPECT_TRUE(find(block, PropertyId::Width)->value.isKeyword("unset"));
    EXPECT_TRUE(find(block, PropertyId::BoxShadow)->value.isKeyword("initial"));
    EXPECT_TRUE(parse("margin: 1px inherit").empty());
}

TEST(CssParser, KeyframeNamesKeepTheirCase) {
    const StyleSheet sheet = parseStyleSheet("@keyframes SlideIn { from { left: 0 } 50%, to { left: 5px } }");
    ASSERT_EQ(sheet.keyframes.size(), 1u);
    EXPECT_EQ(sheet.keyframes[0].name.string(), "SlideIn");
    EXPECT_EQ(sheet.keyframes[0].steps.size(), 3u);
}

TEST(CssParser, FontFaceRules) {
    const StyleSheet sheet = parseStyleSheet("@font-face { font-family: \"Pixel\"; font-weight: bold; font-style: italic;"
                                             " src: local(Pixel), url(fonts/p.woff2) format(\"woff2\"),"
                                             " url(\"fonts/p.ttf\") format(\"truetype\"), url(fonts/p.otf); }"
                                             "@font-face { src: url(nameless.ttf) }");
    ASSERT_EQ(sheet.fontFaces.size(), 1u);
    const FontFaceRule& face = sheet.fontFaces[0];
    EXPECT_EQ(face.family, "Pixel");
    EXPECT_EQ(face.weight, 700);
    EXPECT_TRUE(face.italic);
    EXPECT_EQ(face.sources, (std::vector<std::string>{"fonts/p.ttf", "fonts/p.otf"}))
        << "formats the engine cannot read are left out";
    EXPECT_FALSE(sheet.warnings.empty()) << "a face without a family is reported";
}

TEST(CssParser, CalcMixesPercentagesAndMinMaxTakeNone) {
    EXPECT_NE(textOf("width: calc(100% - 20px)", PropertyId::Width), "");
    EXPECT_NE(textOf("left: calc(50% - 2em + 1vw)", PropertyId::Left), "");
    EXPECT_NE(textOf("width: min(10px, 2em)", PropertyId::Width), "");
    EXPECT_NE(textOf("width: max(10px, min(2em, 5vw), calc(1px + 1em))", PropertyId::Width), "");
    EXPECT_NE(textOf("font-size: clamp(12px, 2vw, 20px)", PropertyId::FontSize), "");
    EXPECT_EQ(textOf("width: min(50%, 10px)", PropertyId::Width), "") << "no percentage in min()";
    EXPECT_EQ(textOf("width: clamp(1px, 2px)", PropertyId::Width), "") << "clamp() takes three";
    EXPECT_EQ(textOf("width: min(1, 2px)", PropertyId::Width), "") << "numbers and lengths do not mix";
}

TEST(CssParser, BackgroundsTakeSeveralLayers) {
    EXPECT_EQ(textOf("background-image: url(a.png), linear-gradient(red, blue)", PropertyId::BackgroundImage),
              "url(\"a.png\"), linear-gradient(#ff0000, #0000ff)");
    EXPECT_EQ(textOf("background-size: cover, 10px 20px", PropertyId::BackgroundSize), "cover, 10px 20px");
    EXPECT_EQ(textOf("background-position: left top, center", PropertyId::BackgroundPosition), "0% 0%, 50% 50%");
    EXPECT_EQ(textOf("background-repeat: no-repeat, repeat no-repeat", PropertyId::BackgroundRepeat),
              "no-repeat, repeat-x");
    EXPECT_EQ(textOf("background-size: cover, nonsense", PropertyId::BackgroundSize), "") << "one bad layer, all gone";

    const DeclarationBlock both = parse("background: url(a.png) no-repeat center / 10px, url(b.png) repeat-x #fff");
    ASSERT_NE(find(both, PropertyId::BackgroundImage), nullptr);
    EXPECT_EQ(serializeValue(find(both, PropertyId::BackgroundImage)->value), "url(\"a.png\"), url(\"b.png\")");
    EXPECT_EQ(serializeValue(find(both, PropertyId::BackgroundRepeat)->value), "no-repeat, repeat-x");
    EXPECT_EQ(serializeValue(find(both, PropertyId::BackgroundPosition)->value), "50% 50%, 0% 0%");
    EXPECT_EQ(serializeValue(find(both, PropertyId::BackgroundSize)->value), "10px, auto");
    EXPECT_EQ(serializeValue(find(both, PropertyId::BackgroundColor)->value), "#ffffff");
    EXPECT_TRUE(parse("background: #fff url(a.png), url(b.png)").empty()) << "a colour goes in the last layer only";
}

TEST(CssParser, ScrollbarsTakeTheStandardValues) {
    EXPECT_EQ(textOf("scrollbar-width: thin", PropertyId::ScrollbarWidth), "thin");
    EXPECT_EQ(textOf("scrollbar-width: 8px", PropertyId::ScrollbarWidth), "") << "no length, as in the standard";
    EXPECT_EQ(textOf("scrollbar-color: auto", PropertyId::ScrollbarColor), "auto");
    EXPECT_EQ(textOf("scrollbar-color: red", PropertyId::ScrollbarColor), "") << "the thumb and the track";
    EXPECT_NE(textOf("scrollbar-color: red transparent", PropertyId::ScrollbarColor), "");
}

TEST(CssParser, OutlineIsAShorthandLikeABorderSide) {
    EXPECT_EQ(textOf("outline: 2px dashed red", PropertyId::OutlineWidth), "2px");
    EXPECT_EQ(textOf("outline: 2px dashed red", PropertyId::OutlineStyle), "dashed");
    EXPECT_EQ(textOf("outline: auto", PropertyId::OutlineStyle), "auto");
    EXPECT_EQ(textOf("outline: none", PropertyId::OutlineColor), "currentcolor");
    EXPECT_EQ(textOf("outline: thin solid", PropertyId::OutlineWidth), "1px");
    EXPECT_EQ(textOf("outline-offset: -4px", PropertyId::OutlineOffset), "-4px");
    EXPECT_EQ(textOf("outline-width: -1px", PropertyId::OutlineWidth), "");
    EXPECT_EQ(textOf("outline-style: hidden", PropertyId::OutlineStyle), "") << "hidden is for borders";
    EXPECT_EQ(textOf("outline-offset: 10%", PropertyId::OutlineOffset), "");
}

TEST(CssParser, RewriteUrlsReachesEveryUrl) {
    StyleSheet sheet = parseStyleSheet("a, b { background: url(x.png) no-repeat; --icon: URL( 'y.png' ) center }"
                                       "@keyframes k { to { background-image: url(z.png) } }"
                                       "@font-face { font-family: F; src: url(f.ttf) }"
                                       "c { color: red }");
    ASSERT_EQ(sheet.rules.size(), 3u);
    const std::shared_ptr<const DeclarationBlock> plain = sheet.rules[2].declarations;
    std::vector<std::string> seen;
    rewriteUrls(sheet, [&](std::string_view url) {
        seen.emplace_back(url);
        return "/" + std::string(url);
    });
    EXPECT_EQ(seen, (std::vector<std::string>{"x.png", "y.png", "z.png", "f.ttf"})) << "once for a rule of two selectors";
    const std::string rule = serializeDeclarations(*sheet.rules[0].declarations);
    EXPECT_NE(rule.find("url(\"/x.png\")"), std::string::npos) << rule;
    EXPECT_NE(rule.find("--icon: url(\"/y.png\") center;"), std::string::npos) << rule;
    EXPECT_EQ(sheet.rules[1].declarations, sheet.rules[0].declarations) << "still shared";
    EXPECT_EQ(sheet.rules[2].declarations, plain) << "a rule without a url() is not copied";
    ASSERT_EQ(sheet.keyframes.size(), 1u);
    ASSERT_FALSE(sheet.keyframes[0].steps.empty());
    EXPECT_NE(serializeDeclarations(*sheet.keyframes[0].steps.back().declarations).find("url(\"/z.png\")"),
              std::string::npos);
    ASSERT_EQ(sheet.fontFaces.size(), 1u);
    EXPECT_EQ(sheet.fontFaces[0].sources, (std::vector<std::string>{"/f.ttf"}));
}

TEST(CssValue, ResolvesRelativeUnits) {
    LengthContext context;
    context.fontSize = 20.0f;
    context.rootFontSize = 16.0f;
    context.viewportWidth = 800.0f;
    context.viewportHeight = 600.0f;

    EXPECT_FLOAT_EQ(resolveLength(Length::px(5.0f), context), 5.0f);
    EXPECT_FLOAT_EQ(resolveLength(Length{2.0f, LengthUnit::Em}, context), 40.0f);
    EXPECT_FLOAT_EQ(resolveLength(Length{2.0f, LengthUnit::Rem}, context), 32.0f);
    EXPECT_FLOAT_EQ(resolveLength(Length{50.0f, LengthUnit::Vw}, context), 400.0f);
    EXPECT_FLOAT_EQ(resolveLength(Length{50.0f, LengthUnit::Vh}, context), 300.0f);
    EXPECT_FLOAT_EQ(resolveLength(Length{10.0f, LengthUnit::Vmin}, context), 60.0f);
    EXPECT_FLOAT_EQ(resolveLength(Length::percent(50.0f), context, 123.0f), 123.0f) << "percent needs layout";
    EXPECT_FLOAT_EQ(resolveLength(Length::automatic(), context, 7.0f), 7.0f);
}

TEST(CssParser, EffectsRejectWhatTheyCannotDraw) {
    for (const char* text : {
             "filter: blur(10%)", "filter: blur(-1px)", "filter: blur(3)", "filter: brightness(-1)",
             "filter: brightness(1px)", "filter: url(#svg)", "filter: alpha(opacity=50)", "filter: blur(1px) none",
             "filter: drop-shadow(1px)", "filter: drop-shadow(1px 2px 3px 4px)", "filter: drop-shadow(none)",
             "filter: hue-rotate(50%)", "filter: blur(1px), blur(2px)", "backdrop-filter: 5px",
             "clip-path: circle(-1px)", "clip-path: circle(1px 2px)", "clip-path: circle(at)",
             "clip-path: ellipse(1px)", "clip-path: inset()", "clip-path: inset(1px 2px 3px 4px 5px)",
             "clip-path: inset(1px round)", "clip-path: inset(1px round -1px)", "clip-path: polygon()",
             "clip-path: polygon(0 0, 1px)", "clip-path: polygon(0 0 red)", "clip-path: url(#shape)",
             "clip-path: path(\"M0 0\")", "mask-image: url(#mask)", "mask-image: red", "mask: red",
             "mask: luminance url(a.png)", "background-image: conic-gradient(red)",
             "background-image: conic-gradient(from red, blue)", "background-image: conic-gradient(red 1px, blue)",
             "background-image: conic-gradient(at 1px 2px 3px, red, blue)",
             "background-image: conic-gradient(red 1% 2% 3%, blue)", "background-image: element(red)"}) {
        std::vector<std::string> warnings;
        EXPECT_TRUE(parseDeclarationBlock(text, &warnings).empty()) << text;
        EXPECT_EQ(warnings.size(), 1u) << text;
    }
}

TEST(CssParser, EffectsHaveTheirPrefixedNames) {
    EXPECT_EQ(textOf("-webkit-filter: blur(1px)", PropertyId::Filter), "blur(1px)");
    EXPECT_EQ(textOf("-webkit-backdrop-filter: none", PropertyId::BackdropFilter), "none");
    EXPECT_EQ(textOf("-webkit-clip-path: circle(1px)", PropertyId::ClipPath), "circle(1px)");
    EXPECT_EQ(textOf("-webkit-mask: url(a.png) no-repeat", PropertyId::MaskImage), "url(\"a.png\")");
    EXPECT_EQ(textOf("-webkit-mask-size: cover", PropertyId::MaskSize), "cover");
}

TEST(CssParser, WhatIsWrittenBackIsValidCss) {
    const auto roundTrip = [](const char* text) { return serializeDeclarations(parseDeclarationBlock(text, nullptr)); };
    EXPECT_EQ(roundTrip("transform: rotate(0.25turn) skewX(10deg) scale(1.5) translate(1px, 2%)"),
              "transform: rotate(90deg) skewx(10deg) scale(1.5) translate(1px, 2%);");
    EXPECT_EQ(roundTrip("background-image: linear-gradient(45deg, #ff0000, #0000ff 50%)"),
              "background-image: linear-gradient(45deg, #ff0000, #0000ff 50%);");
    EXPECT_EQ(roundTrip("background-image: linear-gradient(to right, red 10%, currentcolor)"),
              "background-image: linear-gradient(to right, #ff0000 10%, currentcolor);");
    EXPECT_EQ(roundTrip("background-image: radial-gradient(circle, #ffffff, #000000)"),
              "background-image: radial-gradient(circle, #ffffff, #000000);");
    EXPECT_EQ(roundTrip("background-image: conic-gradient(from 0.25turn at center, red 90deg, blue 0 50%)"),
              "background-image: conic-gradient(from 90deg at 50% 50%, #ff0000 90deg, #0000ff 0deg 50%);");
    EXPECT_EQ(roundTrip("filter: hue-rotate(0.5turn) drop-shadow(red 1px 2px)"),
              "filter: hue-rotate(180deg) drop-shadow(1px 2px 0px #ff0000);");
    EXPECT_EQ(roundTrip("clip-path: polygon(evenodd, 0 0, 100% 0, 50% 1em)"),
              "clip-path: polygon(evenodd, 0 0, 100% 0, 50% 1em);");
    EXPECT_EQ(roundTrip("clip-path: inset(1px 2px round 3px / 4px)"), "clip-path: inset(1px 2px round 3px / 4px);");
}

TEST(CssParser, GridTrackLists) {
    const auto columns = [](const char* value) {
        return textOf(std::string("grid-template-columns: ") + value, PropertyId::GridTemplateColumns);
    };
    EXPECT_EQ(columns("100px 1fr 2.5fr"), "100px 1fr 2.5fr");
    EXPECT_EQ(columns("repeat(3, minmax(0, 1fr))"), "repeat(3, minmax(0, 1fr))");
    EXPECT_EQ(columns("[Start] 1fr [mid end] auto [End]"), "[Start] 1fr [mid end] auto [End]")
        << "line names keep their case";
    EXPECT_EQ(columns("repeat(auto-fill, minmax(100px, 1fr))"), "repeat(auto-fill, minmax(100px, 1fr))");
    EXPECT_EQ(columns("min-content max-content fit-content(10em)"), "min-content max-content fit-content(10em)");
    EXPECT_EQ(columns("none"), "none");
    EXPECT_EQ(columns("1fr fr"), "");
    EXPECT_EQ(columns("minmax(1fr, 100px)"), "") << "a fraction is no minimum";
    EXPECT_EQ(columns("repeat(auto-fill, 1fr)"), "") << "auto-fill counts fixed sizes only";
    EXPECT_EQ(columns("repeat(auto-fill, 10px) repeat(auto-fit, 10px)"), "") << "only one of them";
    EXPECT_EQ(columns("repeat(0, 1fr)"), "");
    EXPECT_EQ(columns("-10px"), "");
    EXPECT_EQ(columns("[span] 1fr"), "");
    EXPECT_TRUE(parse("width: 1fr").empty()) << "fr is a unit of grid tracks alone";
    EXPECT_TRUE(parse("margin-left: calc(1fr + 2px)").empty());

    GridTrackList list;
    const DeclarationBlock block = parse("grid-template-columns: [a] 10px repeat(2, [b] 1fr [c]) [d]");
    ASSERT_TRUE(parseGridTrackList(find(block, PropertyId::GridTemplateColumns)->value.items, list));
    ASSERT_EQ(list.tracks.size(), 3u) << "a repeat() with a count is written out";
    ASSERT_EQ(list.lineNames.size(), 4u);
    EXPECT_EQ(list.lineNames[1], (std::vector<std::string>{"b"}));
    EXPECT_EQ(list.lineNames[2], (std::vector<std::string>{"c", "b"})) << "where two repetitions meet";
    EXPECT_EQ(list.lineNames[3], (std::vector<std::string>{"c", "d"}));
    EXPECT_TRUE(list.tracks[1].isFlexible());
    EXPECT_EQ(list.tracks[1].min.kind, GridSizeKind::Auto) << "1fr is minmax(auto, 1fr)";
}

TEST(CssParser, GridAreasAndLines) {
    EXPECT_EQ(textOf("grid-template-areas: 'head head' 'side main'", PropertyId::GridTemplateAreas),
              "\"head head\" \"side main\"");
    EXPECT_EQ(textOf("grid-template-areas: 'a b' 'b a'", PropertyId::GridTemplateAreas), "")
        << "an area has to be a rectangle";
    EXPECT_EQ(textOf("grid-template-areas: 'a b' 'c'", PropertyId::GridTemplateAreas), "")
        << "every row has as many cells";
    GridTemplateAreas areas;
    const DeclarationBlock block = parse("grid-template-areas: '. top top' 'left ... right'");
    ASSERT_TRUE(parseGridAreas(find(block, PropertyId::GridTemplateAreas)->value.items, areas));
    EXPECT_EQ(areas.columns, 3u) << "a run of dots is one empty cell";
    ASSERT_NE(areas.find("top"), nullptr);
    EXPECT_EQ(areas.find("top")->columnStart, 1u);
    EXPECT_EQ(areas.find("top")->columnEnd, 3u);
    EXPECT_EQ(areas.find("right")->rowStart, 1u);

    EXPECT_EQ(textOf("grid-row-start: span 2", PropertyId::GridRowStart), "span 2");
    EXPECT_EQ(textOf("grid-row-start: -1", PropertyId::GridRowStart), "-1");
    EXPECT_EQ(textOf("grid-row-start: Header", PropertyId::GridRowStart), "Header") << "a name keeps its case";
    EXPECT_EQ(textOf("grid-row-start: 0", PropertyId::GridRowStart), "") << "there is no line 0";
    EXPECT_EQ(textOf("grid-row-start: span 0", PropertyId::GridRowStart), "");
    EXPECT_EQ(textOf("grid-row-start: span foo", PropertyId::GridRowStart), "") << "not supported";
    EXPECT_EQ(textOf("grid-auto-flow: dense column", PropertyId::GridAutoFlow), "dense column");
    EXPECT_EQ(textOf("grid-auto-flow: row column", PropertyId::GridAutoFlow), "");
    EXPECT_EQ(textOf("grid-auto-rows: 20px minmax(10px, auto)", PropertyId::GridAutoRows), "20px minmax(10px, auto)");
}

TEST(CssParser, GridShorthands) {
    DeclarationBlock block = parse("grid-area: main");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridRowStart)->value), "main");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridColumnStart)->value), "main");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridRowEnd)->value), "main") << "a name goes to every edge";
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridColumnEnd)->value), "main");

    block = parse("grid-area: 1 / 2 / span 3");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridRowEnd)->value), "span 3");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridColumnEnd)->value), "auto") << "a number is not repeated";

    block = parse("grid-column: 1 / -1; grid-row: span 2");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridColumnEnd)->value), "-1");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridRowEnd)->value), "auto");

    block = parse("grid-template: 'a a' 40px 'b c' / 1fr 2fr");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridTemplateRows)->value), "40px auto");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridTemplateColumns)->value), "1fr 2fr");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridTemplateAreas)->value), "\"a a\" \"b c\"");
    block = parse("grid-template: 100px / auto 1fr");
    EXPECT_EQ(serializeValue(find(block, PropertyId::GridTemplateAreas)->value), "none");
    EXPECT_TRUE(parse("grid-template: 100px").empty()) << "rows alone need the columns";

    block = parse("place-items: center end; place-self: start; place-content: space-between center");
    EXPECT_EQ(serializeValue(find(block, PropertyId::AlignItems)->value), "center");
    EXPECT_EQ(serializeValue(find(block, PropertyId::JustifyItems)->value), "end");
    EXPECT_EQ(serializeValue(find(block, PropertyId::JustifySelf)->value), "start");
    EXPECT_EQ(serializeValue(find(block, PropertyId::JustifyContent)->value), "center");
    EXPECT_FLOAT_EQ(lengthPx(parse("grid-gap: 12px"), PropertyId::ColumnGap), 12.0f) << "the old name of gap";
    EXPECT_FLOAT_EQ(lengthPx(parse("grid-row-gap: 7px"), PropertyId::RowGap), 7.0f);
    EXPECT_FLOAT_EQ(lengthPx(parse("grid-column-gap: 3px"), PropertyId::ColumnGap), 3.0f);
}

TEST(CssParser, SupportsDeclarations) {
    EXPECT_TRUE(supportsDeclaration("display", "grid"));
    EXPECT_TRUE(supportsDeclaration("DISPLAY", " Grid "));
    EXPECT_TRUE(supportsDeclaration("margin", "1px 2px")) << "a shorthand";
    EXPECT_TRUE(supportsDeclaration("width", "calc(1px + 2em)"));
    EXPECT_TRUE(supportsDeclaration("width", "var(--w)"));
    EXPECT_TRUE(supportsDeclaration("--accent", "anything at all"));
    EXPECT_TRUE(supportsDeclaration("color", "inherit"));

    EXPECT_FALSE(supportsDeclaration("float", "left"));
    EXPECT_FALSE(supportsDeclaration("display", "ruby"));
    EXPECT_FALSE(supportsDeclaration("display", ""));
    EXPECT_FALSE(supportsDeclaration("", "red"));
    EXPECT_FALSE(supportsDeclaration(" color", "red")) << "the name is taken as it is";
    EXPECT_FALSE(supportsDeclaration("color", "red !important"));
    EXPECT_FALSE(supportsDeclaration("color", "red; width: 1px"));
    EXPECT_FALSE(supportsDeclaration("color: red; width", "1px"));
}

TEST(CssParser, StopsOfAGradientAreLengthsOrPercentages) {
    for (const char* stop : {"red 10px", "red 1em 20%", "red -5px", "red calc(50% - 1px)", "red min(1px, 2em)", "red 0", "red"}) {
        EXPECT_TRUE(supportsDeclaration("background", "linear-gradient(" + std::string(stop) + ", blue)")) << stop;
        EXPECT_TRUE(supportsDeclaration("mask-image", "radial-gradient(" + std::string(stop) + ", blue)")) << stop;
    }
    for (const char* stop : {"red 10", "red 1s", "red 90deg", "red 1fr"}) {
        EXPECT_FALSE(supportsDeclaration("background", "linear-gradient(" + std::string(stop) + ", blue)")) << stop;
        EXPECT_FALSE(supportsDeclaration("mask-image", "radial-gradient(" + std::string(stop) + ", blue)")) << stop;
    }
    EXPECT_FALSE(supportsDeclaration("background", "conic-gradient(red 10px, blue)")) << "an angle there";
}

TEST(CssParser, SupportsConditions) {
    const auto holds = [](std::string_view text) { return supportsCondition(text); };
    EXPECT_EQ(holds("(display: grid)"), true);
    EXPECT_EQ(holds("(display: ruby)"), false);
    EXPECT_EQ(holds("(float: left)"), false) << "a property the engine does not have";
    EXPECT_EQ(holds("(margin: 1px 2px !important)"), true) << "a shorthand";
    EXPECT_EQ(holds("(color: red !important !important)"), false);
    EXPECT_EQ(holds("(--accent: red)"), true);
    EXPECT_EQ(holds("(width: calc(1px + (2px * 3)))"), true);
    EXPECT_EQ(holds("(background-image: url(\"a)b.png\"))"), true);
    EXPECT_EQ(holds("not (display: grid)"), false);
    EXPECT_EQ(holds("NOT (float: left)"), true);
    EXPECT_EQ(holds("(display: grid) and (color: red) and (float: left)"), false);
    EXPECT_EQ(holds("(float: left) or (float: right) or (display: flex)"), true);
    EXPECT_EQ(holds("((float: left) or (display: flex)) and (not (float: left))"), true);
    EXPECT_EQ(holds("selector(a > b:nth-child(2n + 1))"), true);
    EXPECT_EQ(holds("selector(:has(a))"), false);
    EXPECT_EQ(holds("selector(a, b)"), false) << "one selector, not a list";
    EXPECT_EQ(holds("font-tech(color-COLRv1) or (color: red)"), true) << "an unknown function is only false";

    EXPECT_EQ(holds(""), std::nullopt);
    EXPECT_EQ(holds("display: grid"), std::nullopt);
    EXPECT_EQ(holds("(display: grid"), std::nullopt);
    EXPECT_EQ(holds("(display: grid) and"), std::nullopt);
    EXPECT_EQ(holds("(display: grid) and (color: red) or (color: red)"), std::nullopt) << "needs parentheses";
    EXPECT_EQ(holds("(display: grid) (color: red)"), std::nullopt);
    EXPECT_EQ(holds(std::string(100000, '(')), std::nullopt) << "without running out of stack";
    EXPECT_EQ(holds(std::string(20000, '(') + std::string(20000, ')')), false);
}

TEST(CssParser, SupportsKeepsOrDropsItsBlock) {
    const StyleSheet sheet = parseStyleSheet("a { color: red }"
                                             "@supports (display: grid) { b { color: red } @media (min-width: 9px) "
                                             "{ c { color: red } } @keyframes k { to { opacity: 0 } } }"
                                             "@supports (float: left) { d { nonsense: 1 } }"
                                             "@supports not (float: left) { e { color: red } }"
                                             "@supports nonsense { f { color: red } }"
                                             "@media (min-width: 9px) { @supports (color: red) { g { color: red } } }");
    ASSERT_EQ(sheet.rules.size(), 5u) << "a, b, c, e and g";
    for (uint32_t i = 0; i < 5; ++i) {
        EXPECT_EQ(sheet.rules[i].order, i);
    }
    EXPECT_FALSE(sheet.rules[1].media);
    EXPECT_TRUE(sheet.rules[2].media);
    EXPECT_TRUE(sheet.rules[4].media) << "the @media around it still counts";
    EXPECT_EQ(sheet.keyframes.size(), 1u);
    ASSERT_EQ(sheet.warnings.size(), 1u) << "what is not supported is no mistake of the page";
    EXPECT_NE(sheet.warnings[0].find("@supports ignored"), std::string::npos);
}

TEST(CssParser, LayersKeepTheirNames) {
    const StyleSheet sheet = parseStyleSheet("@layer reset, menu.buttons;"
                                             "@layer menu { a { color: red } @layer buttons { b { color: red } } }"
                                             "@layer { c { color: red } }"
                                             "d { color: red }");
    ASSERT_EQ(sheet.layers.size(), 4u) << "reset, menu, menu.buttons and one without a name";
    EXPECT_EQ(sheet.layers[1].name, "menu");
    EXPECT_EQ(sheet.layers[2].name, "buttons");
    EXPECT_EQ(sheet.layers[2].outer, 1u);
    EXPECT_EQ(sheet.layers[3].name, "");
    ASSERT_EQ(sheet.rules.size(), 4u);
    EXPECT_EQ(sheet.rules[0].layer, 1u);
    EXPECT_EQ(sheet.rules[1].layer, 2u);
    EXPECT_EQ(sheet.rules[2].layer, 3u);
    EXPECT_EQ(sheet.rules[3].layer, CascadeLayer::kNone);
    EXPECT_TRUE(sheet.warnings.empty());

    for (const char* bad : {"@layer;", "@layer a,;", "@layer a..b;", "@layer 1a;", "@layer a b;", "@layer initial;",
                            "@layer a, b { p { color: red } }", "@layer a. b { p { color: red } }"}) {
        const StyleSheet rejected = parseStyleSheet(bad);
        EXPECT_TRUE(rejected.layers.empty() && rejected.rules.empty()) << bad;
        EXPECT_EQ(rejected.warnings.size(), 1u) << bad;
    }
}

TEST(CssParser, CommentsStandForNothing) {
    const StyleSheet sheet = parseStyleSheet(".a/* x */.b { margin: 1px/* x */2px }\n"
                                             ".a /* x */.b { width: calc(1px /**/+/**/ 2px) }\n"
                                             ".col1/**/.b, .a/*\n*/.b/**//**/.c { color: red }\n"
                                             "@media screen and/**/(min-width: 1px) { a { color: red } }\n"
                                             "/*\n\n*/.a:nonsense { color: red }\n"
                                             ".a/*\n*/:nonsense { color: red }\n",
                                             Origin::Author, 0, "a.css");
    ASSERT_EQ(sheet.rules.size(), 5u);
    ASSERT_EQ(sheet.rules[0].selector.compounds.size(), 1u) << "one element with both classes";
    EXPECT_EQ(sheet.rules[0].selector.compounds[0].classes.size(), 2u);
    EXPECT_FLOAT_EQ(lengthPx(*sheet.rules[0].declarations, PropertyId::MarginRight), 2.0f) << "but two lengths";
    EXPECT_EQ(sheet.rules[1].selector.compounds.size(), 2u) << "the space before the comment counts";
    EXPECT_FLOAT_EQ(lengthPx(*sheet.rules[1].declarations, PropertyId::Width), 3.0f);
    EXPECT_EQ(sheet.rules[2].selector.compounds.size(), 1u);
    EXPECT_EQ(sheet.rules[3].selector.compounds.size(), 1u);
    EXPECT_TRUE(sheet.rules[4].media->matches({800.0f, 600.0f, 1.0f}));
    ASSERT_EQ(sheet.warnings.size(), 2u);
    EXPECT_EQ(sheet.warnings[0].substr(0, 8), "a.css:8:") << "the lines of a comment are counted";
    EXPECT_EQ(sheet.warnings[1].substr(0, 8), "a.css:9:");
    EXPECT_EQ(textOf("transition: opacity 1/**/.5s", PropertyId::TransitionDuration), "") << "1 and .5s";
}

TEST(CssParser, TransformsTakeMinAndMax) {
    EXPECT_EQ(textOf("transform: translateX(min(10px, 2vw)) scale(clamp(1, 2, 3))", PropertyId::Transform),
              "translatex(min(10px, 2vw)) scale(clamp(1, 2, 3))");
    EXPECT_EQ(textOf("transform: translateX(min(10px, 50%))", PropertyId::Transform), "") << "no percentage, as elsewhere";
}

TEST(CssParser, AZIndexIsAWholeNumber) {
    EXPECT_EQ(textOf("z-index: -3", PropertyId::ZIndex), "-3");
    EXPECT_EQ(textOf("z-index: 3.0", PropertyId::ZIndex), "3");
    EXPECT_EQ(textOf("z-index: 4; z-index: 2.5", PropertyId::ZIndex), "4") << "the declaration counts for nothing";
    EXPECT_EQ(textOf("z-index: calc(5 / 2)", PropertyId::ZIndex), "3") << "a calc() is rounded";
    EXPECT_EQ(textOf("z-index: calc(-5 / 2)", PropertyId::ZIndex), "-2");
    EXPECT_EQ(textOf("z-index: auto", PropertyId::ZIndex), "auto");
}
