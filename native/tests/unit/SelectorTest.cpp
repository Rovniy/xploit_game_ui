#include "css/Selector.h"
#include "css/SelectorMatcher.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/TextControl.h"
#include "html/LexborHtmlParser.h"

#include <gtest/gtest.h>

using namespace xgu;
using namespace xgu::css;

namespace {

RefPtr<dom::Document> parse(std::string_view html) {
    RefPtr<dom::Document> document = makeRef<dom::Document>();
    html::LexborHtmlParser parser;
    EXPECT_TRUE(parser.parseDocument(html, *document));
    return document;
}

SelectorList parseSelector(std::string_view text) {
    std::string error;
    auto list = SelectorList::parse(text, &error);
    EXPECT_TRUE(list.has_value()) << text << ": " << error;
    return list.value_or(SelectorList{});
}

std::vector<std::string> idsOf(const std::vector<dom::Element*>& elements) {
    std::vector<std::string> ids;
    for (dom::Element* element : elements) {
        ids.push_back(element->id().string());
    }
    return ids;
}

} // namespace

TEST(Selector, ParsesTheSupportedForms) {
    EXPECT_TRUE(SelectorList::parse("div").has_value());
    EXPECT_TRUE(SelectorList::parse("*").has_value());
    EXPECT_TRUE(SelectorList::parse("#id").has_value());
    EXPECT_TRUE(SelectorList::parse(".cls").has_value());
    EXPECT_TRUE(SelectorList::parse("div#id.a.b").has_value());
    EXPECT_TRUE(SelectorList::parse("a b").has_value());
    EXPECT_TRUE(SelectorList::parse("a > b").has_value());
    EXPECT_TRUE(SelectorList::parse("a+b").has_value());
    EXPECT_TRUE(SelectorList::parse("a ~ b").has_value());
    EXPECT_TRUE(SelectorList::parse("a, b , c").has_value());
    EXPECT_TRUE(SelectorList::parse("[data-x]").has_value());
    EXPECT_TRUE(SelectorList::parse("[type=\"text\"]").has_value());
    EXPECT_TRUE(SelectorList::parse("input:focus").has_value());
    EXPECT_TRUE(SelectorList::parse("li:first-child").has_value());
    EXPECT_TRUE(SelectorList::parse("div:not(.skip)").has_value());
}

TEST(Selector, RejectsUnsupportedSyntax) {
    std::string error;
    EXPECT_FALSE(SelectorList::parse("", &error).has_value());
    EXPECT_FALSE(SelectorList::parse("div::marker").has_value());
    EXPECT_FALSE(SelectorList::parse(":nth-child()").has_value());
    EXPECT_FALSE(SelectorList::parse(":nth-child(2n + )").has_value());
    EXPECT_FALSE(SelectorList::parse(":nth-child(wobbly)").has_value());
    EXPECT_FALSE(SelectorList::parse(":is(div").has_value());
    EXPECT_FALSE(SelectorList::parse("div >", nullptr).has_value());
    EXPECT_FALSE(SelectorList::parse("#", nullptr).has_value());
    EXPECT_FALSE(SelectorList::parse("[unclosed", nullptr).has_value());
}

TEST(Selector, BeforeAndAfterEndASelector) {
    const auto list = SelectorList::parse("a:hover::before, p:after, li::AFTER, *::before");
    ASSERT_TRUE(list.has_value());
    ASSERT_EQ(list->selectors.size(), 4u);
    EXPECT_EQ(list->selectors[0].pseudoElement, PseudoElement::Before);
    EXPECT_EQ(list->selectors[1].pseudoElement, PseudoElement::After) << "the one colon of CSS 2";
    EXPECT_EQ(list->selectors[2].pseudoElement, PseudoElement::After);
    EXPECT_EQ(list->selectors[1].specificity, 2u) << "a pseudo-element weighs a type";
    EXPECT_FALSE(SelectorList::parse("div::before span").has_value());
    EXPECT_FALSE(SelectorList::parse("div::before.x").has_value());
    EXPECT_FALSE(SelectorList::parse(":not(::before)").has_value());
    EXPECT_FALSE(SelectorList::parse("div::selection").has_value());
}

TEST(Selector, Specificity) {
    const auto id = parseSelector("#a");
    const auto cls = parseSelector(".a");
    const auto type = parseSelector("div");
    const auto combined = parseSelector("div.a#b");
    EXPECT_GT(id.selectors[0].specificity, cls.selectors[0].specificity);
    EXPECT_GT(cls.selectors[0].specificity, type.selectors[0].specificity);
    EXPECT_EQ(combined.selectors[0].specificity, (1u << 20) | (1u << 10) | 1u);
    EXPECT_EQ(parseSelector("a b c").selectors[0].specificity, 3u);
}

TEST(Selector, MatchesSimpleCompounds) {
    RefPtr<dom::Document> document = parse(
        "<div id=\"root\" class=\"box big\" data-kind=\"panel\"><span id=\"child\">x</span></div>");
    SelectorMatcher matcher;
    dom::Element* root = document->getElementById("root");
    ASSERT_NE(root, nullptr);

    EXPECT_TRUE(matcher.matches(*root, parseSelector("div")));
    EXPECT_TRUE(matcher.matches(*root, parseSelector("#root")));
    EXPECT_TRUE(matcher.matches(*root, parseSelector(".box")));
    EXPECT_TRUE(matcher.matches(*root, parseSelector(".box.big")));
    EXPECT_TRUE(matcher.matches(*root, parseSelector("div#root.box")));
    EXPECT_TRUE(matcher.matches(*root, parseSelector("*")));
    EXPECT_FALSE(matcher.matches(*root, parseSelector("span")));
    EXPECT_FALSE(matcher.matches(*root, parseSelector(".missing")));
    EXPECT_TRUE(matcher.matches(*root, parseSelector("span, div")));
}

TEST(Selector, MatchesAttributeOperators) {
    RefPtr<dom::Document> document = parse("<a id=\"x\" href=\"https://example.com/page\" lang=\"en-US\" "
                                            "rel=\"noopener noreferrer\"></a>");
    SelectorMatcher matcher;
    dom::Element* a = document->getElementById("x");
    EXPECT_TRUE(matcher.matches(*a, parseSelector("[href]")));
    EXPECT_TRUE(matcher.matches(*a, parseSelector("[lang=\"en-US\"]")));
    EXPECT_TRUE(matcher.matches(*a, parseSelector("[lang|=en]")));
    EXPECT_TRUE(matcher.matches(*a, parseSelector("[rel~=noopener]")));
    EXPECT_TRUE(matcher.matches(*a, parseSelector("[href^=\"https\"]")));
    EXPECT_TRUE(matcher.matches(*a, parseSelector("[href$=\"page\"]")));
    EXPECT_TRUE(matcher.matches(*a, parseSelector("[href*=\"example\"]")));
    EXPECT_FALSE(matcher.matches(*a, parseSelector("[href^=\"http://\"]")));
    EXPECT_FALSE(matcher.matches(*a, parseSelector("[rel~=nope]")));
    EXPECT_TRUE(matcher.matches(*a, parseSelector("[lang=\"EN-us\" i]")));
}

TEST(Selector, MatchesCombinators) {
    RefPtr<dom::Document> document = parse("<div id=\"a\"><p id=\"b\"><span id=\"c\">x</span></p>"
                                            "<span id=\"d\"></span><span id=\"e\"></span></div>");
    SelectorMatcher matcher;
    EXPECT_TRUE(matcher.matches(*document->getElementById("c"), parseSelector("div span")));
    EXPECT_FALSE(matcher.matches(*document->getElementById("c"), parseSelector("div > span")));
    EXPECT_TRUE(matcher.matches(*document->getElementById("c"), parseSelector("p > span")));
    EXPECT_TRUE(matcher.matches(*document->getElementById("d"), parseSelector("p + span")));
    EXPECT_FALSE(matcher.matches(*document->getElementById("e"), parseSelector("p + span")));
    EXPECT_TRUE(matcher.matches(*document->getElementById("e"), parseSelector("p ~ span")));
    EXPECT_TRUE(matcher.matches(*document->getElementById("c"), parseSelector("div#a > p#b > span#c")));
}

TEST(Selector, MatchesStructuralPseudoClasses) {
    RefPtr<dom::Document> document =
        parse("<ul id=\"list\"><li id=\"one\">1</li><li id=\"two\">2</li><li id=\"three\"></li></ul>");
    SelectorMatcher matcher;
    EXPECT_TRUE(matcher.matches(*document->getElementById("one"), parseSelector("li:first-child")));
    EXPECT_FALSE(matcher.matches(*document->getElementById("two"), parseSelector("li:first-child")));
    EXPECT_TRUE(matcher.matches(*document->getElementById("three"), parseSelector("li:last-child")));
    EXPECT_TRUE(matcher.matches(*document->getElementById("three"), parseSelector("li:empty")));
    EXPECT_FALSE(matcher.matches(*document->getElementById("one"), parseSelector("li:empty")));
    EXPECT_TRUE(matcher.matches(*document->getElementById("two"), parseSelector("li:not(:first-child)")));
    EXPECT_FALSE(matcher.matches(*document->getElementById("one"), parseSelector("li:not(:first-child)")));
    ASSERT_NE(document->documentElement(), nullptr);
    EXPECT_TRUE(matcher.matches(*document->documentElement(), parseSelector(":root")));
}

TEST(Selector, MatchesNthChild) {
    // The text between the elements does not count.
    RefPtr<dom::Document> document = parse("<ul id=\"list\">x<li id=\"a\"></li> <li id=\"b\"></li>y"
                                            "<li id=\"c\"></li><li id=\"d\"></li><li id=\"e\"></li> </ul>");
    SelectorMatcher matcher;
    using Ids = std::vector<std::string>;
    const auto matching = [&](std::string_view selector) {
        return idsOf(matcher.queryAll(*document, parseSelector(selector)));
    };
    EXPECT_EQ(matching("li:nth-child(2)"), (Ids{"b"}));
    EXPECT_EQ(matching("li:nth-child(odd)"), (Ids{"a", "c", "e"}));
    EXPECT_EQ(matching("li:nth-child(EVEN)"), (Ids{"b", "d"}));
    EXPECT_EQ(matching("li:nth-child(2n+1)"), (Ids{"a", "c", "e"}));
    EXPECT_EQ(matching("li:nth-child( 3n - 1 )"), (Ids{"b", "e"}));
    EXPECT_EQ(matching("li:nth-child(-n+2)"), (Ids{"a", "b"}));
    EXPECT_EQ(matching("li:nth-child(n+4)"), (Ids{"d", "e"}));
    EXPECT_EQ(matching("li:nth-child(0)"), (Ids{}));
    EXPECT_EQ(matching("li:nth-last-child(1)"), (Ids{"e"}));
    EXPECT_EQ(matching("li:nth-last-child(-n+2)"), (Ids{"d", "e"}));
    EXPECT_EQ(matching("li:first-child"), (Ids{"a"})) << "leading text is not a child element";
    EXPECT_EQ(matching("li:last-child"), (Ids{"e"}));
}

TEST(Selector, MatchesTypePositions) {
    RefPtr<dom::Document> document = parse("<div><h1 id=\"h\"></h1><p id=\"a\"></p><p id=\"b\"></p>"
                                            "<span id=\"s\"></span><p id=\"c\"></p></div>");
    SelectorMatcher matcher;
    using Ids = std::vector<std::string>;
    EXPECT_EQ(idsOf(matcher.queryAll(*document, parseSelector("p:first-of-type"))), (Ids{"a"}));
    EXPECT_EQ(idsOf(matcher.queryAll(*document, parseSelector("p:last-of-type"))), (Ids{"c"}));
    EXPECT_EQ(idsOf(matcher.queryAll(*document, parseSelector("p:nth-of-type(2)"))), (Ids{"b"}));
    EXPECT_EQ(idsOf(matcher.queryAll(*document, parseSelector("p:first-child"))), (Ids{}));
}

TEST(Selector, MatchesIsAndWhere) {
    RefPtr<dom::Document> document = parse("<div id=\"a\" class=\"x\"><p id=\"b\"></p></div><p id=\"c\" class=\"y\"></p>");
    SelectorMatcher matcher;
    using Ids = std::vector<std::string>;
    EXPECT_EQ(idsOf(matcher.queryAll(*document, parseSelector(":is(.x, .y)"))), (Ids{"a", "c"}));
    EXPECT_EQ(idsOf(matcher.queryAll(*document, parseSelector(":where(div) > p"))), (Ids{"b"}));
    EXPECT_EQ(idsOf(matcher.queryAll(*document, parseSelector("p:is(div p)"))), (Ids{"b"})) << "a complex argument";

    EXPECT_EQ(parseSelector(":is(#a, p)").selectors[0].specificity, parseSelector("#a").selectors[0].specificity)
        << ":is() weighs as much as its heaviest argument";
    EXPECT_EQ(parseSelector(":where(#a)").selectors[0].specificity, 0u);
    EXPECT_EQ(parseSelector("li:nth-child(2)").selectors[0].specificity, parseSelector("li.a").selectors[0].specificity);
}

TEST(Selector, PseudoClassesWithoutStateAreFalse) {
    RefPtr<dom::Document> document = parse("<button id=\"b\" disabled></button>");
    SelectorMatcher matcher;
    dom::Element* button = document->getElementById("b");
    EXPECT_FALSE(matcher.matches(*button, parseSelector(":hover")));
    EXPECT_FALSE(matcher.matches(*button, parseSelector(":focus")));
    EXPECT_TRUE(matcher.matches(*button, parseSelector(":disabled")));
    EXPECT_FALSE(matcher.matches(*button, parseSelector(":enabled")));
}

TEST(Selector, QueryFirstAndAllUseTreeOrder) {
    RefPtr<dom::Document> document =
        parse("<div id=\"a\" class=\"c\"><span id=\"b\" class=\"c\"></span></div><span id=\"d\" class=\"c\"></span>");
    SelectorMatcher matcher;
    const SelectorList byClass = parseSelector(".c");
    dom::Element* first = matcher.queryFirst(*document, byClass);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first->id().string(), "a");
    EXPECT_EQ(idsOf(matcher.queryAll(*document, byClass)), (std::vector<std::string>{"a", "b", "d"}));

    // Scoped to a subtree: the root itself is not considered.
    dom::Element* a = document->getElementById("a");
    EXPECT_EQ(idsOf(matcher.queryAll(*a, byClass)), (std::vector<std::string>{"b"}));
    EXPECT_EQ(matcher.queryFirst(*a, parseSelector("#a")), nullptr);
}

namespace {

// Everything is hovered, and every question is counted.
class CountingStates final : public ElementStateProvider {
public:
    bool isHovered(const dom::Element&) const override {
        ++asked;
        return true;
    }
    mutable int asked = 0;
};

} // namespace

TEST(Selector, AFailedSearchDoesNotStartAgainFromEveryAncestor) {
    constexpr int kDepth = 24;
    std::string html;
    for (int i = 0; i < kDepth; ++i) {
        html += "<div>";
    }
    RefPtr<dom::Document> document = parse(html + "<b id=\"leaf\"></b>");
    const dom::Element& leaf = *document->getElementById("leaf");
    CountingStates states;
    const SelectorMatcher matcher(&states);

    EXPECT_FALSE(matcher.matches(leaf, parseSelector(".x div:hover div:hover div:hover div:hover div:hover b")));
    EXPECT_LE(states.asked, kDepth);

    // The last step up fails for one <div>, not for those above it.
    states.asked = 0;
    EXPECT_TRUE(matcher.matches(leaf, parseSelector("body > div:hover div:hover div:hover b")));
    EXPECT_LE(states.asked, 2 * kDepth);
}

TEST(Selector, MatchesTheStatesOfFormControls) {
    const RefPtr<dom::Document> document = parse("<div id=box disabled required></div><button id=go disabled></button>"
                                                 "<input id=name placeholder=Name required>"
                                                 "<input id=on type=checkbox><input id=fixed readonly value=x placeholder=y>"
                                                 "<textarea id=story placeholder=Story>once</textarea>"
                                                 "<select id=pick required></select><fieldset id=set></fieldset>");
    const SelectorMatcher matcher;
    const auto found = [&](const char* text) {
        std::string ids;
        for (const std::string& id : idsOf(matcher.queryAll(*document->body(), parseSelector(text)))) {
            ids += (ids.empty() ? "" : " ") + id;
        }
        return ids;
    };
    EXPECT_EQ(found(":disabled"), "go");
    EXPECT_EQ(found("[disabled]"), "box go") << "the attribute alone is another question";
    EXPECT_EQ(found(":enabled"), "name on fixed story pick set") << "not the <div>";
    EXPECT_EQ(found(":required"), "name pick");
    EXPECT_EQ(found(":optional"), "on fixed story");
    EXPECT_EQ(found(":read-write"), "name story");
    EXPECT_EQ(found(":read-only"), "box go on fixed pick set");
    EXPECT_EQ(found(":placeholder-shown"), "name");

    document->getElementById("name")->ensureTextControl().insertText(u"A");
    EXPECT_EQ(found(":placeholder-shown"), "");
    document->getElementById("story")->ensureTextControl().setValue("");
    EXPECT_EQ(found(":placeholder-shown"), "story");
}

TEST(Selector, MatchesTheOnlyOneOfItsType) {
    const RefPtr<dom::Document> document = parse("<p id=a></p><i id=b></i><p id=c></p><b id=d></b><p id=e></p>");
    const SelectorMatcher matcher;
    const auto found = [&](const char* text) { return idsOf(matcher.queryAll(*document->body(), parseSelector(text))); };
    EXPECT_EQ(found(":only-of-type"), (std::vector<std::string>{"b", "d"}));
    EXPECT_EQ(found("p:nth-last-of-type(1)"), (std::vector<std::string>{"e"}));
    EXPECT_EQ(found("p:nth-last-of-type(odd)"), (std::vector<std::string>{"a", "e"}));
    EXPECT_EQ(found(":nth-last-of-type(2)"), (std::vector<std::string>{"c"}));
}

TEST(Selector, StringsHaveEscapes) {
    const RefPtr<dom::Document> document = parse("<p id=a data-x='say \"hi\"'></p><p id=b data-x='a]b'></p>"
                                                 "<p id=c data-x='A'></p>");
    const SelectorMatcher matcher;
    const auto found = [&](const char* text) { return idsOf(matcher.queryAll(*document->body(), parseSelector(text))); };
    EXPECT_EQ(found("[data-x=\"say \\\"hi\\\"\"]"), (std::vector<std::string>{"a"}));
    EXPECT_EQ(found("[data-x='a\\]b']"), (std::vector<std::string>{"b"}));
    EXPECT_EQ(found("[data-x='\\41 ']"), (std::vector<std::string>{"c"})) << "the character with that code";
    EXPECT_EQ(found("[data-x='a\\\n]b']"), (std::vector<std::string>{"b"})) << "a string may go on in the next line";
    EXPECT_FALSE(SelectorList::parse("[data-x='a\\']").has_value());
    EXPECT_FALSE(SelectorList::parse("[data-x='a\\").has_value());
}
