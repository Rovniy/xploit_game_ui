#include "core/AssetLoader.h"
#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/TextControl.h"
#include "html/LexborHtmlParser.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>

using namespace xgu;
using namespace xgu::css;

namespace {

// Files that only exist in the test.
class MemoryAssetLoader final : public IAssetLoader {
public:
    std::optional<std::string> resolve(std::string_view, std::string_view reference) const override {
        return std::string(reference);
    }
    std::optional<std::string> read(std::string_view path) const override {
        reads.emplace_back(path);
        const auto it = files.find(std::string(path));
        return it == files.end() ? std::nullopt : std::optional<std::string>(it->second);
    }
    bool exists(std::string_view path) const override { return files.count(std::string(path)) != 0; }
    const std::string& root() const override { return root_; }

    std::map<std::string, std::string> files;
    mutable std::vector<std::string> reads;

private:
    std::string root_;
};

// Reads the states off the elements, as the input router does.
class ElementStates final : public css::ElementStateProvider {
public:
    bool isHovered(const dom::Element& element) const override { return element.hasState(dom::Element::kStateHover); }
    bool isActive(const dom::Element& element) const override { return element.hasState(dom::Element::kStateActive); }
    bool isFocused(const dom::Element& element) const override { return element.hasState(dom::Element::kStateFocus); }
    bool isFocusWithin(const dom::Element& element) const override {
        return element.hasState(dom::Element::kStateFocus | dom::Element::kStateFocusWithin);
    }
};

class StyleEngineTest : public ::testing::Test {
protected:
    void load(std::string_view html, std::string_view css = {}) {
        engine_.reset(); // before the document it refers to
        document_ = makeRef<dom::Document>();
        html::LexborHtmlParser parser;
        ASSERT_TRUE(parser.parseDocument(html, *document_));
        engine_ = std::make_unique<StyleEngine>(*document_);
        if (!css.empty()) {
            engine_->addStyleSheet(css);
        }
        engine_->recalcStyles(800.0f, 600.0f);
    }

    const ComputedStyle* styleOf(std::string_view id) {
        dom::Element* element = document_->getElementById(id);
        return element ? element->computedStyle() : nullptr;
    }

    dom::Element* element(std::string_view id) { return document_->getElementById(id); }

    // Like load(), but the way a view does it: with the sheets the page names.
    void loadPage(std::string_view html) {
        engine_.reset();
        document_ = makeRef<dom::Document>();
        document_->setAssetLoader(&files_);
        engine_ = std::make_unique<StyleEngine>(*document_);
        html::LexborHtmlParser parser;
        ASSERT_TRUE(parser.parseDocument(html, *document_));
        engine_->reloadStyleSheets();
        recalc();
    }

    void recalc() { engine_->recalcStyles(800.0f, 600.0f); }

    // The style of #d with the clock at the given time.
    const ComputedStyle& at(double seconds) {
        engine_->recalcStyles(800.0f, 600.0f, seconds);
        return *styleOf("d");
    }

    bool warned(std::string_view text) const {
        for (const std::string& warning : engine_->warnings()) {
            if (warning.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    MemoryAssetLoader files_;
    RefPtr<dom::Document> document_;
    std::unique_ptr<StyleEngine> engine_;
};

} // namespace

TEST_F(StyleEngineTest, UserAgentDefaultsApply) {
    load("<div id=\"d\">x</div><span id=\"s\">y</span><button id=\"b\">z</button>");
    ASSERT_NE(styleOf("d"), nullptr);
    EXPECT_EQ(styleOf("d")->display, Display::Block);
    EXPECT_EQ(styleOf("s")->display, Display::Inline);
    EXPECT_EQ(styleOf("b")->display, Display::InlineBlock);
    EXPECT_EQ(styleOf("b")->boxSizing, BoxSizing::BorderBox);
    EXPECT_FLOAT_EQ(styleOf("b")->borderWidth[kTop], 1.0f);
    EXPECT_EQ(styleOf("b")->borderStyle[kTop], BorderStyle::Solid);
}

TEST_F(StyleEngineTest, AuthorRulesOverrideTheUserAgent) {
    load("<div id=\"d\">x</div>", "div { display: flex; background-color: #102030; }");
    EXPECT_EQ(styleOf("d")->display, Display::Flex);
    EXPECT_EQ(styleOf("d")->backgroundColor, Color::rgba(0x10, 0x20, 0x30));
}

TEST_F(StyleEngineTest, SpecificityDecidesTheWinner) {
    load("<div id=\"d\" class=\"a b\">x</div>",
         "div { color: #010101; }"
         ".a { color: #020202; }"
         "div.a { color: #030303; }"
         "#d { color: #040404; }");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(4, 4, 4));
}

TEST_F(StyleEngineTest, SourceOrderBreaksTies) {
    load("<div id=\"d\" class=\"a\">x</div>", ".a { color: #010101; } .a { color: #020202; }");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(2, 2, 2));
}

TEST_F(StyleEngineTest, ImportantBeatsHigherSpecificity) {
    load("<div id=\"d\" class=\"a\">x</div>", "#d { color: #010101; } .a { color: #020202 !important; }");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(2, 2, 2));
}

TEST_F(StyleEngineTest, InlineStyleBeatsAuthorRules) {
    load("<div id=\"d\" style=\"color: #050505; width: 42px\">x</div>", "#d { color: #010101; width: 10px; }");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(5, 5, 5));
    EXPECT_EQ(styleOf("d")->width, Length::px(42.0f));
}

TEST_F(StyleEngineTest, ImportantAuthorBeatsInline) {
    load("<div id=\"d\" style=\"color: #050505\">x</div>", "#d { color: #010101 !important; }");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(1, 1, 1));
}

TEST_F(StyleEngineTest, InheritanceFlowsDown) {
    load("<div id=\"outer\"><div id=\"inner\">x</div></div>",
         "#outer { color: #123456; font-size: 20px; width: 500px; }");
    EXPECT_EQ(styleOf("inner")->color, Color::rgba(0x12, 0x34, 0x56)) << "color is inherited";
    EXPECT_FLOAT_EQ(styleOf("inner")->fontSize, 20.0f) << "font-size is inherited";
    EXPECT_TRUE(styleOf("inner")->width.isAuto()) << "width is not inherited";
}

TEST_F(StyleEngineTest, RelativeUnitsResolveAgainstTheRightFontSize) {
    load("<div id=\"outer\"><div id=\"inner\">x</div></div>",
         "html { font-size: 10px; }"
         "#outer { font-size: 2em; padding-top: 1em; }"   // 20px, padding stays 1em
         "#inner { font-size: 1.5em; margin-top: 2rem; }" // 30px, margin 2 * 10px
    );
    EXPECT_FLOAT_EQ(styleOf("outer")->fontSize, 20.0f);
    EXPECT_FLOAT_EQ(styleOf("inner")->fontSize, 30.0f);
    // em/rem lengths of box properties stay unresolved for layout, but border
    // widths and line heights are resolved during the cascade.
    EXPECT_EQ(styleOf("outer")->padding[kTop].unit, LengthUnit::Em);
    EXPECT_EQ(styleOf("inner")->margin[kTop].unit, LengthUnit::Rem);
}

TEST_F(StyleEngineTest, ViewportUnitsUseTheViewport) {
    load("<div id=\"d\">x</div>", "#d { border-top-width: 10vw; border-top-style: solid; }");
    EXPECT_FLOAT_EQ(styleOf("d")->borderWidth[kTop], 80.0f); // 10% of 800
}

TEST_F(StyleEngineTest, LineHeightNumberMultipliesFontSize) {
    load("<div id=\"d\">x</div>", "#d { font-size: 20px; line-height: 1.5; }");
    EXPECT_FLOAT_EQ(styleOf("d")->lineHeight, 30.0f);

    load("<div id=\"d\">x</div>", "#d { font-size: 20px; line-height: 40px; }");
    EXPECT_FLOAT_EQ(styleOf("d")->lineHeight, 40.0f);

    load("<div id=\"d\">x</div>", "#d { font-size: 20px; }");
    EXPECT_LT(styleOf("d")->lineHeight, 0.0f) << "normal stays unresolved";
    EXPECT_FLOAT_EQ(styleOf("d")->usedLineHeight(), 24.0f);
}

TEST_F(StyleEngineTest, CurrentColorResolves) {
    load("<div id=\"d\">x</div>", "#d { color: #ff0000; border-top-color: currentcolor; "
                                   "border-top-style: solid; border-top-width: 1px; }");
    EXPECT_EQ(styleOf("d")->borderColor[kTop], Color::rgba(255, 0, 0));
}

TEST_F(StyleEngineTest, BorderWidthIsZeroWithoutAStyle) {
    load("<div id=\"a\">x</div><div id=\"b\">y</div>",
         "#a { border-top-width: 5px; }"                      // no style -> not drawn
         "#b { border-top-width: 5px; border-top-style: solid; }");
    EXPECT_FLOAT_EQ(styleOf("a")->borderWidth[kTop], 0.0f);
    EXPECT_FLOAT_EQ(styleOf("b")->borderWidth[kTop], 5.0f);
}

TEST_F(StyleEngineTest, AbsolutePositioningBlockifies) {
    load("<span id=\"s\">x</span>", "#s { position: absolute; }");
    EXPECT_EQ(styleOf("s")->display, Display::Block);
    EXPECT_TRUE(styleOf("s")->isPositioned());
}

TEST_F(StyleEngineTest, StackingContextDetection) {
    load("<div id=\"plain\"></div><div id=\"faded\"></div><div id=\"moved\"></div><div id=\"layered\"></div>",
         "#faded { opacity: 0.5 } #moved { transform: translate(1px, 0) } "
         "#layered { position: relative; z-index: 3 }");
    EXPECT_FALSE(styleOf("plain")->createsStackingContext());
    EXPECT_TRUE(styleOf("faded")->createsStackingContext());
    EXPECT_TRUE(styleOf("moved")->createsStackingContext());
    EXPECT_TRUE(styleOf("layered")->createsStackingContext());
    EXPECT_EQ(styleOf("layered")->zIndex, 3);
    EXPECT_FALSE(styleOf("layered")->zIndexAuto);
}

TEST_F(StyleEngineTest, DescendantAndChildSelectors) {
    load("<div id=\"a\"><p id=\"b\"><span id=\"c\">x</span></p></div>",
         "div span { color: #010101 } div > p { color: #020202 }");
    EXPECT_EQ(styleOf("c")->color, Color::rgba(1, 1, 1));
    EXPECT_EQ(styleOf("b")->color, Color::rgba(2, 2, 2));
}

TEST_F(StyleEngineTest, AttributeSelectorsAndHiddenAttribute) {
    load("<input id=\"i\" type=\"password\" disabled><div id=\"h\" hidden>x</div>",
         "input[type=\"password\"] { color: #010101 }");
    EXPECT_EQ(styleOf("i")->color, Color::rgba(1, 1, 1));
    EXPECT_EQ(styleOf("h")->display, Display::None) << "[hidden] comes from the UA stylesheet";
}

TEST_F(StyleEngineTest, AHiddenInputIsNotShown) {
    load("<input id='a' type='hidden' value='1'><input id='b' type='HIDDEN'><input id='c'>", "input { display: block }");
    EXPECT_EQ(styleOf("a")->display, Display::None);
    EXPECT_EQ(styleOf("b")->display, Display::None) << "whatever the case, and whatever the page says about inputs";
    EXPECT_EQ(styleOf("c")->display, Display::Block);
    element("c")->setAttribute(Atom("type"), "hidden");
    recalc();
    EXPECT_EQ(styleOf("c")->display, Display::None);
}

TEST_F(StyleEngineTest, RecalculationPicksUpClassChanges) {
    load("<div id=\"d\">x</div>", ".on { color: #00ff00 } #d { color: #ff0000 }");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(255, 0, 0));

    element("d")->addClass("on");
    recalc();
    EXPECT_EQ(styleOf("d")->color, Color::rgba(255, 0, 0)) << "#d still wins on specificity";

    element("d")->setAttribute(Atom("style"), "color: #0000ff");
    recalc();
    EXPECT_EQ(styleOf("d")->color, Color::rgba(0, 0, 255));
}

TEST_F(StyleEngineTest, InheritedChangePropagatesToDescendants) {
    load("<div id=\"outer\"><div id=\"inner\"><span id=\"deep\">x</span></div></div>", "");
    EXPECT_EQ(styleOf("deep")->color, Color::black());

    element("outer")->setAttribute(Atom("style"), "color: #00ff00");
    recalc();
    EXPECT_EQ(styleOf("deep")->color, Color::rgba(0, 255, 0)) << "inherited colour reaches the whole subtree";
}

TEST_F(StyleEngineTest, NewElementsGetStyled) {
    load("<div id=\"root\"></div>", ".item { color: #123456 }");
    RefPtr<dom::Element> item = document_->createElement("span");
    item->setAttribute(Atom("id"), "new");
    item->setClassName("item");
    element("root")->appendChild(*item);
    recalc();
    EXPECT_EQ(styleOf("new")->color, Color::rgba(0x12, 0x34, 0x56));
}

TEST_F(StyleEngineTest, StyleElementsAreCollected) {
    document_ = makeRef<dom::Document>();
    html::LexborHtmlParser parser;
    ASSERT_TRUE(parser.parseDocument("<style>#d { color: #abcdef }</style><div id=\"d\">x</div>", *document_));
    engine_ = std::make_unique<StyleEngine>(*document_);
    engine_->reloadStyleSheets();
    engine_->recalcStyles(800.0f, 600.0f);
    EXPECT_EQ(styleOf("d")->color, Color::rgba(0xAB, 0xCD, 0xEF));
}

TEST_F(StyleEngineTest, TransformIsComposed) {
    load("<div id=\"d\"></div>", "#d { transform: translate(10px, 20px) scale(2) }");
    const Transform& transform = styleOf("d")->transform;
    EXPECT_FALSE(transform.identity);
    EXPECT_FLOAT_EQ(transform.a, 2.0f);
    EXPECT_FLOAT_EQ(transform.d, 2.0f);
    EXPECT_FLOAT_EQ(transform.e, 10.0f);
    EXPECT_FLOAT_EQ(transform.f, 20.0f);
}

TEST_F(StyleEngineTest, BoxShadowParsesIntoTypedValues) {
    load("<div id=\"d\"></div>", "#d { box-shadow: 2px 3px 4px 1px rgba(0,0,0,0.5) }");
    ASSERT_EQ(styleOf("d")->boxShadow.size(), 1u);
    const BoxShadow& shadow = styleOf("d")->boxShadow.front();
    EXPECT_FLOAT_EQ(shadow.offsetX, 2.0f);
    EXPECT_FLOAT_EQ(shadow.offsetY, 3.0f);
    EXPECT_FLOAT_EQ(shadow.blur, 4.0f);
    EXPECT_FLOAT_EQ(shadow.spread, 1.0f);
    EXPECT_EQ(shadow.color.a, 128);
}

TEST_F(StyleEngineTest, TextShadowResolvesItsLengths) {
    load("<div id=\"d\">x</div>", "#d { font-size: 10px; text-shadow: 1em 2px 0.5em rgba(0,0,0,0.5), 0 0 red }");
    ASSERT_EQ(styleOf("d")->textShadow.size(), 2u);
    const TextShadow& shadow = styleOf("d")->textShadow.front();
    EXPECT_FLOAT_EQ(shadow.offsetX, 10.0f);
    EXPECT_FLOAT_EQ(shadow.offsetY, 2.0f);
    EXPECT_FLOAT_EQ(shadow.blur, 5.0f);
    EXPECT_FALSE(shadow.currentColor);
    EXPECT_EQ(shadow.color.a, 128);
    EXPECT_EQ(styleOf("d")->textShadow[1].color, Color::rgba(255, 0, 0));
}

TEST_F(StyleEngineTest, TextShadowIsInheritedAndFollowsTheTextColour) {
    load("<div id=\"outer\"><span id=\"inner\">x</span><span id=\"plain\">y</span></div>",
         "#outer { color: #ff0000; text-shadow: 1px 1px 2px } #inner { color: #0000ff } #plain { text-shadow: none }");
    ASSERT_EQ(styleOf("inner")->textShadow.size(), 1u) << "text-shadow is inherited";
    const TextShadow& shadow = styleOf("inner")->textShadow.front();
    EXPECT_TRUE(shadow.currentColor);
    EXPECT_EQ(shadow.resolvedColor(styleOf("inner")->color), Color::rgba(0, 0, 255))
        << "currentColor is the colour of the text the shadow is under, not of the element that set it";
    EXPECT_TRUE(styleOf("plain")->textShadow.empty());
}

TEST_F(StyleEngineTest, TextShadowChangeRepaintsTheSubtree) {
    load("<div id=\"d\"><span id=\"s\">x</span></div>", "#d { text-shadow: 1px 1px red }");
    element("d")->setAttribute(Atom("style"), "text-shadow: 2px 2px red");
    recalc();
    ASSERT_EQ(styleOf("s")->textShadow.size(), 1u);
    EXPECT_FLOAT_EQ(styleOf("s")->textShadow.front().offsetX, 2.0f) << "the change reaches inheriting children";
}

TEST_F(StyleEngineTest, UnsupportedPropertiesAreReported) {
    load("<div id=\"d\"></div>", "#d { column-count: 2; color: #010101 }");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(1, 1, 1)) << "the valid declaration still applies";
    bool reported = false;
    for (const std::string& warning : engine_->warnings()) {
        if (warning.find("column-count") != std::string::npos) {
            reported = true;
        }
    }
    EXPECT_TRUE(reported);
}

// --- the order of the cascade ----------------------------------------------------

TEST_F(StyleEngineTest, InlineImportantBeatsAuthorImportant) {
    load("<div id=\"d\" style=\"color: #050505 !important\">x</div>", "#d { color: #010101 !important; }");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(5, 5, 5));
}

TEST_F(StyleEngineTest, ColorAndFontSizeApplyBeforeWhatDependsOnThem) {
    load("<div id=\"d\"></div>",
         "#d { border: 1px solid; box-shadow: 1em 0 currentcolor; background: currentcolor; line-height: 2em;"
         "     font-size: 10px; color: #ff0000 }");
    const ComputedStyle& style = *styleOf("d");
    const Color red = Color::rgba(255, 0, 0);
    EXPECT_EQ(style.borderColor[kTop], red) << "a border takes the text colour unless told otherwise";
    EXPECT_EQ(style.backgroundColor, red);
    EXPECT_FLOAT_EQ(style.lineHeight, 20.0f);
    ASSERT_EQ(style.boxShadow.size(), 1u);
    EXPECT_EQ(style.boxShadow[0].color, red);
    EXPECT_FLOAT_EQ(style.boxShadow[0].offsetX, 10.0f);
}

TEST_F(StyleEngineTest, ABorderWithoutAWidthIsMedium) {
    load("<div id=\"d\"></div>", "#d { border-style: solid }");
    EXPECT_FLOAT_EQ(styleOf("d")->borderWidth[kTop], 3.0f);
}

TEST_F(StyleEngineTest, ABlackTextDecorationStaysBlack) {
    load("<div id=\"d\"></div>", "#d { color: #ff0000; text-decoration: underline #000000 }");
    EXPECT_EQ(styleOf("d")->textDecorationColor, Color::black());
}

TEST_F(StyleEngineTest, UnitlessLineHeightIsInheritedAsAFactor) {
    load("<div id=\"outer\"><div id=\"big\">x</div></div><div id=\"fixed\"><div id=\"same\">x</div></div>",
         "#outer { font-size: 10px; line-height: 1.5 } #big { font-size: 40px }"
         "#fixed { font-size: 10px; line-height: 150% } #same { font-size: 40px }");
    EXPECT_FLOAT_EQ(styleOf("outer")->lineHeight, 15.0f);
    EXPECT_FLOAT_EQ(styleOf("big")->lineHeight, 60.0f);
    EXPECT_FLOAT_EQ(styleOf("same")->lineHeight, 15.0f) << "a percentage is inherited as a length";
}

TEST_F(StyleEngineTest, GlobalKeywordsWorkOnEveryProperty) {
    load("<div id=\"outer\"><div id=\"a\"></div><div id=\"b\"></div></div>",
         "#outer { display: flex; width: 40px; border: 2px solid #ff0000; opacity: 0.5; color: #00ff00;"
         "         transform: rotate(10deg); box-shadow: 1px 1px #0000ff }"
         "#a { display: inherit; width: inherit; border: inherit; opacity: inherit; transform: inherit;"
         "     box-shadow: inherit }"
         "#b { color: initial; width: 5px; width: unset; border: 4px solid red; border: initial }");
    const ComputedStyle& a = *styleOf("a");
    EXPECT_EQ(a.display, Display::Flex);
    EXPECT_EQ(a.width, Length::px(40.0f));
    EXPECT_FLOAT_EQ(a.borderWidth[kLeft], 2.0f);
    EXPECT_EQ(a.borderColor[kLeft], Color::rgba(255, 0, 0));
    EXPECT_FLOAT_EQ(a.opacity, 0.5f);
    EXPECT_TRUE(a.transform == styleOf("outer")->transform);
    EXPECT_EQ(a.boxShadow.size(), 1u);
    const ComputedStyle& b = *styleOf("b");
    EXPECT_EQ(b.color, Color::black()) << "initial, although color is inherited";
    EXPECT_TRUE(b.width.isAuto());
    EXPECT_FLOAT_EQ(b.borderWidth[kTop], 0.0f);
}

TEST_F(StyleEngineTest, AnExplicitlyInheritedPropertyFollowsItsParent) {
    load("<div id=\"outer\"><div id=\"inner\"></div></div>", "#outer { width: 10px } #inner { width: inherit }");
    element("outer")->setAttribute(Atom("style"), "width: 20px");
    recalc();
    EXPECT_EQ(styleOf("inner")->width, Length::px(20.0f));
}

// --- values ------------------------------------------------------------------------

TEST_F(StyleEngineTest, EveryBoxShadowOfTheListCounts) {
    load("<div id=\"d\"></div>", "#d { box-shadow: 1px 2px 3px red, inset 0 0 0 4px #00ff00 }");
    const std::vector<BoxShadow>& shadows = styleOf("d")->boxShadow;
    ASSERT_EQ(shadows.size(), 2u);
    EXPECT_FALSE(shadows[0].inset);
    EXPECT_FLOAT_EQ(shadows[0].blur, 3.0f);
    EXPECT_TRUE(shadows[1].inset);
    EXPECT_FLOAT_EQ(shadows[1].spread, 4.0f);
    EXPECT_EQ(shadows[1].color, Color::rgba(0, 255, 0));
}

TEST_F(StyleEngineTest, FontFamilyKeepsItsFallbacks) {
    load("<div id=\"d\"></div>", "#d { font-family: \"Press Start\", Inter, sans-serif }");
    EXPECT_EQ(styleOf("d")->fontFamily, (std::vector<std::string>{"Press Start", "Inter", "sans-serif"}));
}

TEST_F(StyleEngineTest, TransitionListsAndLonghands) {
    load("<div id=\"a\"></div><div id=\"b\"></div><div id=\"c\"></div><div id=\"d\"></div>",
         "#a { transition: opacity 200ms, left 1s ease-in 2s }"
         "#b { transition-property: opacity, width; transition-duration: 1s }"
         "#c { transition: border-color 1s }"
         "#d { transition: all 1s; transition-duration: 0s }");
    const std::vector<TransitionSpec>& a = styleOf("a")->transitions;
    ASSERT_EQ(a.size(), 2u);
    EXPECT_EQ(a[0].property, PropertyId::Opacity);
    EXPECT_FLOAT_EQ(a[0].durationSeconds, 0.2f);
    EXPECT_EQ(a[1].property, PropertyId::Left);
    EXPECT_FLOAT_EQ(a[1].delaySeconds, 2.0f);
    const std::vector<TransitionSpec>& b = styleOf("b")->transitions;
    ASSERT_EQ(b.size(), 2u);
    EXPECT_EQ(b[1].property, PropertyId::Width);
    EXPECT_FLOAT_EQ(b[1].durationSeconds, 1.0f) << "a short list repeats";
    EXPECT_EQ(styleOf("c")->transitions.size(), 4u) << "a shorthand stands for its four sides";
    EXPECT_TRUE(styleOf("d")->transitions.empty()) << "the longhand takes the duration away";
}

TEST_F(StyleEngineTest, AnimationLonghandsOverrideTheShorthand) {
    load("<div id=\"d\" class=\"slow\"></div>",
         "@keyframes Spin { to { left: 1px } }"
         ".slow { animation-duration: 4s; animation-iteration-count: infinite }"
         "div { animation: Spin 1s linear }");
    const AnimationSpec& spec = styleOf("d")->animation;
    EXPECT_EQ(spec.name.string(), "Spin");
    EXPECT_FLOAT_EQ(spec.durationSeconds, 4.0f);
    EXPECT_LT(spec.iterations, 0.0f);
}

TEST_F(StyleEngineTest, PercentTranslateKeepsItsFactors) {
    load("<div id=\"d\"></div>", "#d { transform: scale(2) translate(-50%, calc(1px + 2px)) }");
    const Transform& transform = styleOf("d")->transform;
    EXPECT_FLOAT_EQ(transform.ew, -1.0f) << "half the width, doubled by the scale before it";
    EXPECT_FLOAT_EQ(transform.e, 0.0f);
    EXPECT_FLOAT_EQ(transform.fh, 0.0f);
    EXPECT_FLOAT_EQ(transform.f, 6.0f);
}

TEST_F(StyleEngineTest, OriginAndPositionKeywords) {
    load("<div id=\"d\"></div>", "#d { transform-origin: top left; background-position: right }");
    EXPECT_EQ(styleOf("d")->transformOrigin[0], Length::percent(0.0f));
    EXPECT_EQ(styleOf("d")->transformOrigin[1], Length::percent(0.0f));
    EXPECT_EQ(styleOf("d")->background.position[0], Length::percent(100.0f));
    EXPECT_EQ(styleOf("d")->background.position[1], Length::percent(50.0f));
}

TEST_F(StyleEngineTest, CalcResolvesInTheCascade) {
    load("<div id=\"outer\"><div id=\"d\"></div></div>",
         "#outer { font-size: 10px }"
         "#d { font-size: calc(1em + 10px); width: calc(2em + 5px); padding-left: calc(1px - 1em);"
         "     left: calc(1px - 1em); height: calc(50vh - 100px) }");
    const ComputedStyle& style = *styleOf("d");
    EXPECT_FLOAT_EQ(style.fontSize, 20.0f) << "em in font-size is the parent's";
    EXPECT_EQ(style.width, Length::px(45.0f));
    EXPECT_EQ(style.padding[kLeft], Length::px(0.0f)) << "out of range values are clamped";
    EXPECT_EQ(style.inset[kLeft], Length::px(-19.0f));
    EXPECT_EQ(style.height, Length::px(200.0f));
}

TEST_F(StyleEngineTest, AspectRatioObjectFitAndVerticalAlign) {
    load("<div id=\"d\"></div>", "#d { aspect-ratio: 16 / 8; object-fit: cover; vertical-align: middle }");
    EXPECT_FLOAT_EQ(styleOf("d")->aspectRatio, 2.0f);
    EXPECT_EQ(styleOf("d")->objectFit, ObjectFit::Cover);
    EXPECT_EQ(styleOf("d")->verticalAlign, VerticalAlign::Middle);
}

TEST_F(StyleEngineTest, TheHighestZIndexIsTheHighest) {
    load("<div id=\"d\"></div>", "#d { position: relative; z-index: 2147483647 }");
    EXPECT_GT(styleOf("d")->zIndex, 2000000000);
}

// --- custom properties -----------------------------------------------------------

TEST_F(StyleEngineTest, CustomPropertiesAreInheritedAndSubstituted) {
    load("<div id=\"outer\"><div id=\"inner\"></div></div>",
         ":root { --accent: #ff0000; --gap: 4px } #outer { --gap: 6px }"
         "#inner { color: var(--accent); margin: var(--gap) calc(var(--gap) * 2); width: var(--none, 9px) }");
    const ComputedStyle& style = *styleOf("inner");
    EXPECT_EQ(style.color, Color::rgba(255, 0, 0));
    EXPECT_EQ(style.margin[kTop], Length::px(6.0f)) << "the nearest ancestor wins";
    EXPECT_EQ(style.margin[kLeft], Length::px(12.0f));
    EXPECT_EQ(style.width, Length::px(9.0f));
}

TEST_F(StyleEngineTest, CustomPropertiesMayReferToEachOtherInAnyOrder) {
    load("<div id=\"d\"></div>", "#d { --a: var(--b); --b: calc(var(--c) + 1px); --c: 2px; width: var(--a) }");
    EXPECT_EQ(styleOf("d")->width, Length::px(3.0f));
}

TEST_F(StyleEngineTest, ACycleOfCustomPropertiesIsInvalid) {
    load("<div id=\"d\"></div>",
         "#d { --a: var(--b, 1px); --b: var(--a); --self: var(--self, 2px); --ok: var(--a, 3px);"
         "     width: var(--a, 4px); height: var(--self, 5px); left: var(--ok) }");
    EXPECT_EQ(styleOf("d")->width, Length::px(4.0f));
    EXPECT_EQ(styleOf("d")->height, Length::px(5.0f));
    EXPECT_EQ(styleOf("d")->inset[kLeft], Length::px(3.0f)) << "pointing at a cycle is not being on it";
}

TEST_F(StyleEngineTest, AnUnusableVariableLeavesThePropertyUnset) {
    load("<div id=\"outer\"><div id=\"d\"></div></div>",
         "#outer { color: #00ff00 } #d { width: 10px; color: #ff0000 }"
         "#d { --size: red; width: var(--size); color: var(--missing) }");
    EXPECT_TRUE(styleOf("d")->width.isAuto()) << "the weaker rule is gone by the time the value is known";
    EXPECT_EQ(styleOf("d")->color, Color::rgba(0, 255, 0)) << "an inherited property goes back to its parent";
    EXPECT_TRUE(warned("--missing"));
}

TEST_F(StyleEngineTest, ChangingACustomPropertyRestylesWhatInheritsIt) {
    load("<div id=\"outer\"><p><span id=\"deep\">x</span></p></div>",
         "#outer { --c: #ff0000 } #deep { color: var(--c) }");
    EXPECT_EQ(styleOf("deep")->color, Color::rgba(255, 0, 0));
    element("outer")->setAttribute(Atom("style"), "--c: #0000ff");
    recalc();
    EXPECT_EQ(styleOf("deep")->color, Color::rgba(0, 0, 255));
}

TEST_F(StyleEngineTest, PagesWithoutCustomPropertiesCarryNone) {
    load("<div id=\"d\">x</div>", "#d { color: red }");
    EXPECT_EQ(styleOf("d")->customProperties, nullptr);
}

// --- selectors and invalidation ---------------------------------------------------

TEST_F(StyleEngineTest, NthChildFollowsTheListAsItChanges) {
    load("<ul id=\"list\"><li id=\"a\"></li><li id=\"b\"></li><li id=\"c\"></li></ul>",
         "li { width: 1px } li:nth-child(odd) { width: 2px } li:nth-last-child(1) { height: 3px }");
    EXPECT_EQ(styleOf("b")->width, Length::px(1.0f));
    element("a")->remove();
    recalc();
    EXPECT_EQ(styleOf("b")->width, Length::px(2.0f)) << "now the first";
    EXPECT_EQ(styleOf("c")->width, Length::px(1.0f));
    element("c")->remove();
    recalc();
    EXPECT_EQ(styleOf("b")->height, Length::px(3.0f)) << "now the last";
}

TEST_F(StyleEngineTest, AClassInsideIsInvalidates) {
    load("<div id=\"outer\"><p id=\"d\"></p></div>", ":is(.on, .active) p { width: 5px }");
    element("outer")->addClass("active");
    recalc();
    EXPECT_EQ(styleOf("d")->width, Length::px(5.0f));
}

// --- style sheets at runtime --------------------------------------------------------

TEST_F(StyleEngineTest, AStyleElementAddedLaterApplies) {
    loadPage("<style>#d { color: #010101 }</style><div id=\"d\">x</div>");
    document_->clearDirtyFlag();
    RefPtr<dom::Element> style = document_->createElement("style");
    style->setTextContent("#d { color: #020202 }");
    document_->head()->appendChild(*style);
    EXPECT_TRUE(document_->dirty()) << "or no frame would come to notice";
    recalc();
    EXPECT_EQ(styleOf("d")->color, Color::rgba(2, 2, 2));

    style->setTextContent("#d { color: #030303 }");
    recalc();
    EXPECT_EQ(styleOf("d")->color, Color::rgba(3, 3, 3)) << "edited";

    style->remove();
    recalc();
    EXPECT_EQ(styleOf("d")->color, Color::rgba(1, 1, 1)) << "removed";
}

TEST_F(StyleEngineTest, ALinkCanPointSomewhereElse) {
    files_.files["day.css"] = "#d { color: #010101 }";
    files_.files["night.css"] = "#d { color: #020202 }";
    loadPage("<link id=\"theme\" rel=\"stylesheet\" href=\"day.css\"><div id=\"d\">x</div>");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(1, 1, 1));
    element("theme")->setAttribute(Atom("href"), "night.css");
    recalc();
    EXPECT_EQ(styleOf("d")->color, Color::rgba(2, 2, 2));
}

TEST_F(StyleEngineTest, AddedSheetsSurviveAReload) {
    loadPage("<style>#d { color: #010101 }</style><div id=\"d\">x</div>");
    engine_->addStyleSheet("#d { color: #050505 }");
    engine_->reloadStyleSheets();
    recalc();
    EXPECT_EQ(styleOf("d")->color, Color::rgba(5, 5, 5));
}

TEST_F(StyleEngineTest, FontFacesLoadTheFirstFileThatCanBeRead) {
    files_.files["b.ttf"] = "not really a font"; // which the font manager reports and ignores
    files_.files["c.ttf"] = "not a font either";
    loadPage("<style id=\"s\">@font-face { font-family: Pixel; src: url(a.ttf), url(b.ttf), url(c.ttf) }</style>");
    EXPECT_EQ(files_.reads, (std::vector<std::string>{"a.ttf", "b.ttf"}));

    files_.reads.clear();
    RefPtr<dom::Element> style = document_->createElement("style");
    document_->head()->appendChild(*style);
    recalc();
    EXPECT_TRUE(files_.reads.empty()) << "fonts are not read again for an unrelated sheet";

    files_.reads.clear();
    engine_->reloadStyleSheets();
    EXPECT_EQ(files_.reads.back(), "b.ttf") << "but a reload picks up a changed file";
}

TEST_F(StyleEngineTest, ScrollbarColourIsInheritedAndItsWidthIsNot) {
    load("<div id=\"p\"><div id=\"d\">x</div></div><div id=\"o\">y</div>",
         "#p { scrollbar-color: #010203 #040506; scrollbar-width: none }");
    EXPECT_FALSE(styleOf("d")->scrollbarColorAuto);
    EXPECT_EQ(styleOf("d")->scrollbarThumbColor, Color::rgba(1, 2, 3));
    EXPECT_EQ(styleOf("d")->scrollbarTrackColor, Color::rgba(4, 5, 6));
    EXPECT_EQ(styleOf("p")->scrollbarWidth, ScrollbarWidth::None);
    EXPECT_EQ(styleOf("d")->scrollbarWidth, ScrollbarWidth::Auto);
    EXPECT_TRUE(styleOf("o")->scrollbarColorAuto);
}

TEST_F(StyleEngineTest, CalcMinMaxAndClampResolve) {
    load("<div id=\"p\"><div id=\"d\">x</div></div>",
         "#p { font-size: 20px }"
         "#d { width: calc(100% - 2em); font-size: calc(50% + 2px); padding-left: max(4px, 1em);"
         " height: clamp(10px, 5vw, 30px); min-width: min(10vw, 2rem); line-height: calc(100% + 4px);"
         " margin-top: calc(10% + 1vh) }");
    EXPECT_EQ(styleOf("d")->fontSize, 12.0f) << "the percentage of a font size is one of the parent's";
    EXPECT_EQ(styleOf("d")->width, Length::mixed(100.0f, -24.0f)) << "em is px, the share waits for layout";
    EXPECT_EQ(styleOf("d")->padding[kLeft], Length::px(12.0f));
    EXPECT_EQ(styleOf("d")->height, Length::px(30.0f)) << "5vw of 800px is 40px";
    EXPECT_EQ(styleOf("d")->minWidth, Length::px(32.0f));
    EXPECT_EQ(styleOf("d")->lineHeight, 16.0f);
    EXPECT_EQ(styleOf("d")->margin[kTop], Length::mixed(10.0f, 6.0f));
}

TEST_F(StyleEngineTest, PxAndPercentagesTransitionThroughCalc) {
    load("<div id=\"d\"></div>", "#d { width: 100px; transition: width 1s linear }");
    at(0.0);
    element("d")->setAttribute(Atom("style"), "width: 50%");
    at(0.0);
    EXPECT_EQ(at(0.5).width, Length::mixed(25.0f, 50.0f));
    EXPECT_EQ(at(1.5).width, Length::percent(50.0f));
}

TEST_F(StyleEngineTest, NothingLiesBetweenFitContentAndAuto) {
    load("<div id=\"d\"></div>", "#d { width: fit-content; transition: width 1s linear }");
    EXPECT_EQ(at(0.0).width, Length::fitContent());
    element("d")->setAttribute(Atom("style"), "width: auto");
    at(0.0);
    EXPECT_EQ(at(0.25).width, Length::fitContent());
    EXPECT_EQ(at(0.75).width, Length::automatic());
}

TEST_F(StyleEngineTest, BackgroundListsRepeatToCoverTheImages) {
    load("<div id=\"d\"></div><div id=\"e\"></div>",
         "#d { background-size: 10px 20px, cover; background-repeat: no-repeat;"
         "     background-image: url(a.png), linear-gradient(red, blue), url(c.png) }"
         "#e { background: url(a.png), url(b.png); background-image: url(c.png) }");
    const ComputedStyle& d = *styleOf("d");
    ASSERT_EQ(d.backgroundCount(), 3u) << "background-image decides, wherever it stands";
    EXPECT_EQ(d.backgroundLayer(0).image, "a.png");
    EXPECT_TRUE(d.backgroundLayer(1).gradient.valid());
    EXPECT_EQ(d.backgroundLayer(2).image, "c.png");
    EXPECT_EQ(d.backgroundLayer(0).size.kind, BackgroundSizeKind::Explicit);
    EXPECT_EQ(d.backgroundLayer(1).size.kind, BackgroundSizeKind::Cover);
    EXPECT_EQ(d.backgroundLayer(2).size.kind, BackgroundSizeKind::Explicit) << "the list starts again";
    EXPECT_EQ(d.backgroundLayer(2).repeat, BackgroundRepeat::NoRepeat);

    const ComputedStyle& e = *styleOf("e");
    ASSERT_EQ(e.backgroundCount(), 1u);
    EXPECT_EQ(e.background.image, "c.png");

    element("e")->setAttribute(Atom("style"), "background-image: initial");
    recalc();
    EXPECT_EQ(styleOf("e")->backgroundCount(), 1u);
    EXPECT_TRUE(styleOf("e")->background.empty());
}

TEST_F(StyleEngineTest, BeforeAndAfterGetAStyleWhenTheyHaveContent) {
    load("<div id=\"d\" data-n=\"5\">x</div><div id=\"e\">y</div>",
         "*, *::before, *::after { box-sizing: border-box }"
         "#d::before { content: \"a\" attr(data-n) \"\\2022\"; color: #010203 }"
         "#d::after { color: #040506 } #d { color: #070809 }");
    const dom::Element* before = element("d")->shownPseudoElement(PseudoElement::Before);
    ASSERT_NE(before, nullptr);
    EXPECT_EQ(before->computedStyle()->contentText, "a5\xE2\x80\xA2") << "attr() and an escape";
    EXPECT_EQ(before->computedStyle()->color, Color::rgba(1, 2, 3));
    EXPECT_EQ(before->computedStyle()->boxSizing, BoxSizing::BorderBox);
    EXPECT_EQ(before->pseudoHost(), element("d"));
    EXPECT_EQ(element("d")->shownPseudoElement(PseudoElement::After), nullptr) << "no content, no box";
    EXPECT_EQ(element("e")->pseudoElement(PseudoElement::Before), nullptr) << "box-sizing alone makes none";
    EXPECT_EQ(element("d")->boxChildCount(), 2u);
    EXPECT_EQ(element("d")->boxChildAt(0), before);
    EXPECT_EQ(element("d")->childCount(), 1u) << "and the DOM does not know";

    element("d")->setAttribute(Atom("data-n"), "7");
    recalc();
    EXPECT_EQ(before->computedStyle()->contentText, "a7\xE2\x80\xA2");
    element("d")->setAttribute(Atom("style"), "display: none");
    recalc();
    EXPECT_EQ(element("d")->shownPseudoElement(PseudoElement::Before), nullptr);
    element("d")->removeAttribute(Atom("style"));
    recalc();
    EXPECT_NE(element("d")->shownPseudoElement(PseudoElement::Before), nullptr) << "shown again with its element";
}

TEST_F(StyleEngineTest, AnOutlineWithoutAStyleHasNoWidth) {
    load("<div id=\"d\">x</div><div id=\"e\">y</div>",
         "div { color: #010203; outline-width: 5px } #e { outline: 2em solid; outline-offset: 1em }");
    EXPECT_FLOAT_EQ(styleOf("d")->outlineWidth, 0.0f) << "as with a border of style none";
    EXPECT_EQ(styleOf("d")->outlineColor, Color::rgba(1, 2, 3)) << "currentcolor";
    EXPECT_FALSE(styleOf("d")->hasOutline());
    EXPECT_FLOAT_EQ(styleOf("e")->outlineWidth, 32.0f);
    EXPECT_FLOAT_EQ(styleOf("e")->outlineOffset, 16.0f);
    EXPECT_EQ(styleOf("e")->outlineStyle, BorderStyle::Solid);
    EXPECT_TRUE(styleOf("e")->hasOutline());
}

TEST_F(StyleEngineTest, FontsAndSheetsCanBeDataUrls) {
    files_.files["b.ttf"] = "not really a font";
    loadPage("<link rel=\"stylesheet\" href=\"data:text/css,%23d%7Bcolor:%23010203%7D\">"
             "<style>@font-face { font-family: A; src: url(data:font/woff2;base64,AAAA), url(b.ttf) }"
             "@font-face { font-family: B; src: url(data:font/ttf;base64,AAAA), url(c.ttf) }</style><div id=\"d\">x</div>");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(1, 2, 3));
    EXPECT_EQ(files_.reads, (std::vector<std::string>{"b.ttf"}))
        << "WOFF2 is passed over, and a font in a data: URL is read from the URL";
}

TEST_F(StyleEngineTest, WarningsSayWhereTheProblemIs) {
    files_.files["menu.css"] = "#d {\n  widht: 1px;\n}";
    loadPage("<link rel=\"stylesheet\" href=\"menu.css\"><style>#d { colr: red }</style><div id=\"d\">x</div>");
    EXPECT_TRUE(warned("menu.css:2: "));
    EXPECT_TRUE(warned("<style>:1: "));
}

// --- transitions and animations ---------------------------------------------------

TEST_F(StyleEngineTest, AMissingStartOrEndIsTheElementsOwnValue) {
    load("<div id=\"d\"></div>",
         "@keyframes go { 50% { left: 100px } } #d { left: 0px; animation: go 1s linear }");
    EXPECT_FLOAT_EQ(at(0.0).inset[kLeft].value, 0.0f);
    EXPECT_FLOAT_EQ(at(0.25).inset[kLeft].value, 50.0f);
    EXPECT_FLOAT_EQ(at(0.5).inset[kLeft].value, 100.0f);
    EXPECT_FLOAT_EQ(at(0.75).inset[kLeft].value, 50.0f);
}

TEST_F(StyleEngineTest, EachPropertyMovesBetweenItsOwnKeyframes) {
    load("<div id=\"d\"></div>",
         "@keyframes go { 0% { opacity: 0; left: 0px } 50% { left: 100px } 100% { opacity: 1; left: 100px } }"
         "#d { animation: go 1s linear }");
    EXPECT_FLOAT_EQ(at(0.0).opacity, 0.0f);
    EXPECT_FLOAT_EQ(at(0.25).opacity, 0.25f);
    EXPECT_FLOAT_EQ(at(0.5).opacity, 0.5f) << "the keyframe at 50% says nothing about the opacity";
    EXPECT_FLOAT_EQ(at(0.5).inset[kLeft].value, 100.0f);
}

TEST_F(StyleEngineTest, TheLastRunDecidesWhereAnAnimationEnds) {
    const auto end = [this](const char* options) {
        load("<div id=\"d\"></div>", std::string("@keyframes go { from { left: 0px } to { left: 100px } }"
                                               "#d { animation: go 1s linear forwards ") + options + " }");
        at(0.0);
        return at(9.0).inset[kLeft].value;
    };
    EXPECT_FLOAT_EQ(end("1"), 100.0f);
    EXPECT_FLOAT_EQ(end("2"), 100.0f);
    EXPECT_FLOAT_EQ(end("2 alternate"), 0.0f);
    EXPECT_FLOAT_EQ(end("3 alternate"), 100.0f);
    EXPECT_FLOAT_EQ(end("2 alternate-reverse"), 100.0f);
    EXPECT_FLOAT_EQ(end("1.5"), 50.0f);
}

TEST_F(StyleEngineTest, AnUnknownAnimationDoesNotKeepTheViewAwake) {
    load("<div id=\"d\"></div>", "#d { left: 1px; animation: later 1s linear infinite }");
    EXPECT_FLOAT_EQ(at(0.0).inset[kLeft].value, 1.0f);
    EXPECT_FALSE(engine_->hasRunningAnimations());

    engine_->addStyleSheet("@keyframes later { from { left: 0px } to { left: 100px } }");
    EXPECT_FLOAT_EQ(at(5.0).inset[kLeft].value, 0.0f) << "it starts when its keyframes arrive";
    EXPECT_FLOAT_EQ(at(5.5).inset[kLeft].value, 50.0f);
    EXPECT_TRUE(engine_->hasRunningAnimations());
}

TEST_F(StyleEngineTest, AClassCanBringTheTransitionWithTheNewValue) {
    load("<div id=\"d\"></div>", "#d { opacity: 1 } #d.out { opacity: 0; transition: opacity 1s linear }");
    element("d")->addClass("out");
    EXPECT_FLOAT_EQ(at(0.0).opacity, 1.0f) << "it moves, it does not jump";
    EXPECT_FLOAT_EQ(at(0.5).opacity, 0.5f);
    EXPECT_FLOAT_EQ(at(1.0).opacity, 0.0f);
    EXPECT_FALSE(engine_->hasRunningAnimations());
}

TEST_F(StyleEngineTest, TransitionNoneJumpsToTheTarget) {
    load("<div id=\"d\"></div>",
         "#d { opacity: 1; transition: opacity 1s linear } #d.out { opacity: 0 } #d.still { transition: none }");
    element("d")->addClass("out");
    at(0.0);
    EXPECT_FLOAT_EQ(at(0.5).opacity, 0.5f);
    element("d")->addClass("still");
    EXPECT_FLOAT_EQ(at(0.6).opacity, 0.0f);
    EXPECT_FALSE(engine_->hasRunningAnimations());
}

TEST_F(StyleEngineTest, AFadeStaysVisibleUntilItIsOver) {
    load("<div id=\"d\"><p><span id=\"deep\">x</span></p></div>",
         "#d { opacity: 0; visibility: hidden; transition: opacity 1s linear, visibility 1s linear }"
         "#d.open { opacity: 1; visibility: visible }");
    element("d")->addClass("open");
    at(0.0);
    EXPECT_EQ(at(0.25).visibility, Visibility::Visible) << "fading in";
    EXPECT_EQ(styleOf("deep")->visibility, Visibility::Visible) << "what inherits it follows";
    at(1.0);
    EXPECT_FALSE(engine_->hasRunningAnimations());

    element("d")->removeClass("open");
    EXPECT_EQ(at(2.0).visibility, Visibility::Visible);
    EXPECT_EQ(at(2.75).visibility, Visibility::Visible) << "fading out";
    EXPECT_FLOAT_EQ(styleOf("d")->opacity, 0.25f);
    EXPECT_EQ(styleOf("deep")->visibility, Visibility::Visible);
    EXPECT_EQ(at(3.0).visibility, Visibility::Hidden);
    EXPECT_EQ(styleOf("deep")->visibility, Visibility::Hidden);
    EXPECT_FALSE(engine_->hasRunningAnimations());
}

TEST_F(StyleEngineTest, VisibilityCanWaitForTheFadeWithADelay) {
    load("<div id=\"d\" class=\"open\"><span id=\"deep\">x</span></div>",
         "#d { opacity: 0; visibility: hidden; transition: opacity 1s linear, visibility 0s 1s }"
         "#d.open { opacity: 1; visibility: visible; transition: opacity 1s linear, visibility 0s }");
    element("d")->removeClass("open");
    EXPECT_EQ(at(0.0).visibility, Visibility::Visible);
    EXPECT_EQ(at(0.9).visibility, Visibility::Visible);
    EXPECT_EQ(styleOf("deep")->visibility, Visibility::Visible);
    EXPECT_EQ(at(1.0).visibility, Visibility::Hidden);
    EXPECT_EQ(styleOf("deep")->visibility, Visibility::Hidden);

    element("d")->addClass("open");
    EXPECT_EQ(at(2.0).visibility, Visibility::Visible) << "without a delay it shows at once";
}

TEST_F(StyleEngineTest, KeyframesAnimateVisibility) {
    const auto shownAt = [this](const char* keyframes, double seconds) {
        load("<div id=\"d\"></div>", std::string("@keyframes go {") + keyframes + "} #d { animation: go 1s linear forwards }");
        at(0.0);
        return at(seconds).visibility;
    };
    constexpr const char* kOut = "to { visibility: hidden }";
    EXPECT_EQ(shownAt(kOut, 0.9), Visibility::Visible);
    EXPECT_EQ(shownAt(kOut, 1.0), Visibility::Hidden);
    constexpr const char* kIn = "from { visibility: hidden }";
    EXPECT_EQ(shownAt(kIn, 0.0), Visibility::Hidden);
    EXPECT_EQ(shownAt(kIn, 0.1), Visibility::Visible);
    constexpr const char* kBlink = "0%, 49% { visibility: visible } 50%, 100% { visibility: hidden }";
    EXPECT_EQ(shownAt(kBlink, 0.25), Visibility::Visible);
    EXPECT_EQ(shownAt(kBlink, 0.75), Visibility::Hidden) << "hidden at both ends of the interval";
}

TEST_F(StyleEngineTest, HidingAnElementForgetsWhatWasRunning) {
    load("<div id=\"d\"></div>",
         "@keyframes go { from { left: 0px } to { left: 100px } }"
         "#d { opacity: 1; transition: opacity 1s; animation: go 1s linear infinite } #d.off { display: none; opacity: 0 }");
    at(0.0);
    element("d")->addClass("off");
    at(0.5);
    EXPECT_FALSE(engine_->hasRunningAnimations());
    element("d")->removeClass("off");
    const ComputedStyle& shown = at(0.75);
    EXPECT_FLOAT_EQ(shown.inset[kLeft].value, 0.0f) << "shown again, it starts over";
    EXPECT_FLOAT_EQ(shown.opacity, 1.0f) << "and nothing moves out of display: none";
}

TEST_F(StyleEngineTest, AFullTurnActuallyTurns) {
    // As matrices 0deg and 360deg are the same, and a blend of the two stands still.
    load("<div id=\"d\"></div>", "@keyframes spin { to { transform: rotate(360deg) } } #d { animation: spin 1s linear }");
    at(0.0);
    const Transform half = at(0.5).transform;
    EXPECT_NEAR(half.a, -1.0f, 1e-5f);
    EXPECT_NEAR(half.d, -1.0f, 1e-5f);
}

TEST_F(StyleEngineTest, KeyframesTakeVariablesAndPercentTranslates) {
    load("<div id=\"d\"></div>",
         "@keyframes in { from { transform: translateX(var(--from)) } } #d { --from: 100%; animation: in 1s linear }");
    EXPECT_FLOAT_EQ(at(0.0).transform.ew, 1.0f);
    EXPECT_FLOAT_EQ(at(0.5).transform.ew, 0.5f);
}

TEST_F(StyleEngineTest, AnAnimatedFontSizeTakesItsLineHeightAlong) {
    load("<div id=\"d\"></div>",
         "@keyframes grow { from { font-size: 10px } to { font-size: 20px } } #d { line-height: 2; animation: grow 1s linear }");
    at(0.0);
    EXPECT_FLOAT_EQ(at(0.5).lineHeight, 30.0f);
}

TEST_F(StyleEngineTest, TransitionsAndAnimationsReportTheirEnd) {
    load("<div id=\"d\"></div>",
         "@keyframes Grow { to { width: 9px } }"
         "#d { opacity: 1; transition: opacity 1s; animation: Grow 2s }");
    element("d")->setAttribute(Atom("style"), "opacity: 0");
    at(0.0);
    EXPECT_TRUE(engine_->takeAnimationEvents().empty());
    at(1.5);
    std::vector<AnimationEvent> events = engine_->takeAnimationEvents();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].target.get(), element("d"));
    EXPECT_EQ(events[0].type, Atom("transitionend"));
    EXPECT_EQ(events[0].name, "opacity");
    EXPECT_DOUBLE_EQ(events[0].elapsedSeconds, 1.0);
    at(2.5);
    events = engine_->takeAnimationEvents();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].type, Atom("animationend"));
    EXPECT_EQ(events[0].name, "Grow");
    EXPECT_FALSE(engine_->hasRunningAnimations());
    at(3.0);
    EXPECT_TRUE(engine_->takeAnimationEvents().empty()) << "each is reported once";
}

TEST_F(StyleEngineTest, NeighboursFollowEachOther) {
    load("<ul id='u'><li id='a'>a</li></ul>", "li + li { color: #010101 } li:only-child { color: #020202 }");
    RefPtr<dom::Element> first = document_->createElement("li");
    element("u")->insertBefore(*first, element("a"));
    recalc();
    EXPECT_EQ(styleOf("a")->color, Color::rgba(1, 1, 1));
    element("u")->removeChild(*first);
    recalc();
    EXPECT_EQ(styleOf("a")->color, Color::rgba(2, 2, 2));
}

TEST_F(StyleEngineTest, EmptyFollowsTheText) {
    load("<p id='p'></p><b id='next'>x</b><i>y</i>",
         "p:empty { color: #010101 } p:empty ~ b { color: #020202 }");
    RefPtr<dom::Text> text = document_->createTextNode("");
    element("p")->appendChild(*text);
    recalc();
    EXPECT_EQ(styleOf("p")->color, Color::rgba(1, 1, 1));
    text->setData("now");
    recalc();
    EXPECT_NE(styleOf("p")->color, Color::rgba(1, 1, 1));
    EXPECT_NE(styleOf("next")->color, Color::rgba(2, 2, 2));
    text->setData("");
    recalc();
    EXPECT_EQ(styleOf("next")->color, Color::rgba(2, 2, 2));
}

TEST_F(StyleEngineTest, AppendingARowLeavesTheOthersAlone) {
    load("<ul id='u'><li id='a'>a</li><li id='b'>b</li></ul>",
         "li:nth-child(odd) { color: #010101 } li:first-child { top: 0 } li:last-child { left: 0 }");
    element("u")->appendChild(*document_->createElement("li"));
    EXPECT_EQ(element("a")->dirtyBits() & dom::kDirtyStyleMask, 0);
    EXPECT_NE(element("b")->dirtyBits() & dom::kDirtyStyleSelf, 0) << "it was the last one";
}

TEST_F(StyleEngineTest, AStateReachesOnlyWhatARuleMentions) {
    load("<div id='page'><p id='button' class='button'><b id='icon'>x</b></p></div>",
         ".button:active b { color: #010101 }");
    const ElementStates states;
    document_->setElementStateProvider(&states);
    element("page")->setState(dom::Element::kStateActive, true);
    EXPECT_EQ(element("page")->dirtyBits() & dom::kDirtyStyleSubtree, 0);
    element("button")->setState(dom::Element::kStateActive, true);
    EXPECT_NE(element("button")->dirtyBits() & dom::kDirtyStyleSubtree, 0);
    recalc();
    EXPECT_EQ(styleOf("icon")->color, Color::rgba(1, 1, 1));
    document_->setElementStateProvider(nullptr);
}

TEST_F(StyleEngineTest, AnUnknownSelectorDoesNotTakeTheRuleWithIt) {
    load("<div id='d'>x</div>", "*, *::marker, *:is(a, b)::placeholder { box-sizing: border-box }"
                                "::selection { color: #010101 } #d { color: #020202 }");
    EXPECT_EQ(styleOf("d")->boxSizing, BoxSizing::BorderBox);
    EXPECT_EQ(styleOf("d")->color, Color::rgba(2, 2, 2));
    EXPECT_TRUE(warned("left out of the rule: bad selector \"*::marker\""));
    EXPECT_TRUE(warned("rule skipped, bad selector \"::selection\""));
}

TEST_F(StyleEngineTest, NamesMayBeEscaped) {
    load("<div id='d' class=\"w-1/2 md:flex 2xl top-[calc(1px)] quote's\">x</div>",
         ".w-1\\/2 { width: 50% } .md\\:flex { display: flex } .\\32 xl { color: #010101 }"
         ".top-\\[calc\\(1px\\)\\] { top: 1px } .quote\\'s { left: 2px } #d { right: 3px }");
    EXPECT_FLOAT_EQ(styleOf("d")->width.value, 50.0f);
    EXPECT_EQ(styleOf("d")->display, Display::Flex);
    EXPECT_EQ(styleOf("d")->color, Color::rgba(1, 1, 1));
    EXPECT_FLOAT_EQ(styleOf("d")->inset[kTop].value, 1.0f);
    EXPECT_FLOAT_EQ(styleOf("d")->inset[kLeft].value, 2.0f);
    EXPECT_FLOAT_EQ(styleOf("d")->inset[kRight].value, 3.0f);
}

TEST_F(StyleEngineTest, AKeyframeBringsItsOwnCurve) {
    load("<div id='d'>x</div>",
         "#d { animation: drop 2s linear }"
         "@keyframes drop { 0% { left: 0; animation-timing-function: cubic-bezier(1, 0, 1, 0) }"
         " 50% { left: 100px } 100% { left: 200px } }");
    at(0.0);
    EXPECT_LT(at(0.5).inset[kLeft].value, 20.0f) << "slow at first";
    EXPECT_NEAR(at(1.5).inset[kLeft].value, 150.0f, 0.5f) << "the rest is linear";
}

TEST_F(StyleEngineTest, AnUnchangedSheetIsNotReadAgain) {
    files_.files["a.css"] = "#d { color: #010101; bogus: 1 }";
    loadPage("<head><link rel='stylesheet' href='a.css'><link rel='stylesheet' href='missing.css'></head>"
             "<body><div id='d'>x</div></body>");
    const size_t reads = files_.reads.size();
    RefPtr<dom::Element> style = document_->createElement("style");
    style->setTextContent("#d { left: 5px }");
    document_->head()->insertBefore(*style, document_->head()->firstChild());
    recalc();
    EXPECT_EQ(styleOf("d")->color, Color::rgba(1, 1, 1));
    EXPECT_FLOAT_EQ(styleOf("d")->inset[kLeft].value, 5.0f);
    EXPECT_EQ(files_.reads.size(), reads);
    EXPECT_TRUE(warned("bogus"));
    style->setTextContent("#d { left: 6px }");
    recalc();
    EXPECT_FLOAT_EQ(styleOf("d")->inset[kLeft].value, 6.0f);
}

TEST_F(StyleEngineTest, DisabledAndMediaDecideWhetherASheetCounts) {
    loadPage("<head><style id='theme'>#d { color: #010101 }</style>"
             "<style media='print'>#d { color: #020202 }</style><style media='print, Screen'>#d { left: 1px }</style>"
             "<style media='(min-width: 1px)'>#d { right: 1px }</style>"
             "<style media='(min-width: 1px) and (bogus)'>#d { top: 1px }</style></head><body><div id='d'>x</div></body>");
    EXPECT_EQ(styleOf("d")->color, Color::rgba(1, 1, 1));
    EXPECT_FLOAT_EQ(styleOf("d")->inset[kLeft].value, 1.0f);
    EXPECT_FLOAT_EQ(styleOf("d")->inset[kRight].value, 1.0f) << "a media query";
    EXPECT_TRUE(styleOf("d")->inset[kTop].isAuto());
    EXPECT_TRUE(warned("unknown media feature \"bogus\""));
    element("theme")->setAttribute(Atom("disabled"), "");
    recalc();
    EXPECT_NE(styleOf("d")->color, Color::rgba(1, 1, 1));
    element("theme")->removeAttribute(Atom("disabled"));
    recalc();
    EXPECT_EQ(styleOf("d")->color, Color::rgba(1, 1, 1));
}

TEST_F(StyleEngineTest, ValuesWithVariablesFollowTheirVariables) {
    load("<div id=\"a\"><i id=\"b\"></i></div><div id=\"c\"></div>",
         ":root { --pad: 4px } #c { --pad: 9px } div, i { padding: var(--pad) 2px; width: calc(var(--pad) * 2) }");
    EXPECT_EQ(styleOf("a")->padding[kTop], Length::px(4.0f));
    EXPECT_EQ(styleOf("b")->width, Length::px(8.0f));
    EXPECT_EQ(styleOf("c")->padding[kTop], Length::px(9.0f));
    EXPECT_EQ(styleOf("c")->padding[kLeft], Length::px(2.0f));

    element("a")->setAttribute(Atom("style"), "--pad: 9px");
    recalc();
    EXPECT_EQ(styleOf("a")->padding[kTop], Length::px(9.0f));
    EXPECT_EQ(styleOf("b")->width, Length::px(18.0f));
    element("a")->setAttribute(Atom("style"), "--pad: 4px");
    recalc();
    EXPECT_EQ(styleOf("b")->width, Length::px(8.0f));
}

TEST_F(StyleEngineTest, AnElementMovedIntoSomethingHiddenLosesItsStyle) {
    load("<div class=\"off\"><p id=\"p\"></p></div><div id=\"d\">x</div>",
         ".off { display: none } .off #d { color: #010203 }");
    ASSERT_NE(styleOf("d"), nullptr);
    element("p")->appendChild(*element("d"));
    recalc();
    EXPECT_EQ(styleOf("d"), nullptr) << "it was styled where it came from";
    EXPECT_EQ(engine_->styleOnDemand(*element("d"))->color, Color::rgba(1, 2, 3));
}

TEST_F(StyleEngineTest, ARuleAboutSiblingsReachesOnlyAsFarAsItsCombinators) {
    // The ids of the elements a change leaves to be styled again.
    const auto marked = [&](const char* css, auto&& change) {
        load("<p id=a class=x></p><p id=b></p><p id=c></p><i id=d></i><p id=e></p>", css);
        change();
        std::string ids;
        for (const char* id : {"a", "b", "c", "d", "e"}) {
            const dom::Element* found = element(id);
            ids += found && (found->dirtyBits() & (dom::kDirtyStyleSelf | dom::kDirtyStyleSubtree)) != 0 ? id : "";
        }
        return ids;
    };
    const auto toggle = [&] { element("a")->toggleClass("x"); };
    EXPECT_EQ(marked(".x + p { color: red }", toggle), "b");
    EXPECT_EQ(marked(".x + p + p { color: red }", toggle), "bc");
    EXPECT_EQ(marked(".x ~ p { color: red }", toggle), "bcde");
    EXPECT_EQ(marked(":not(.x + p) + p { color: red }", toggle), "bc");
    EXPECT_EQ(marked(".y + p { color: red }", toggle), "");

    const auto remove = [&] { element("a")->remove(); };
    EXPECT_EQ(marked("p + p { color: red }", remove), "b");
    EXPECT_EQ(marked(".y ~ p { color: red }", remove), "") << "what left could not have matched .y";
    EXPECT_EQ(marked(".x ~ p { color: red }", remove), "bcde");
    EXPECT_EQ(marked(".y + p ~ p { color: red }", remove), "bcde") << "it may have parted .y and the first p";
    EXPECT_EQ(marked("p:first-of-type { color: red }", remove), "b");
    EXPECT_EQ(marked("p:last-of-type { color: red }", [&] { element("e")->remove(); }), "c");
    EXPECT_EQ(marked("i:last-child { color: red }", [&] { element("e")->remove(); }), "d");
    EXPECT_EQ(marked("p:first-child { color: red }", [&] { element("b")->remove(); }), "");
}

TEST_F(StyleEngineTest, AnAnimationWithoutADurationIsOverAtOnce) {
    // What the animation shows at a time, and the events up to then.
    std::string events;
    const auto leftAt = [&](const char* animation, std::initializer_list<double> times) {
        load("<div id=\"d\"></div>", std::string("@keyframes go { from { left: 10px } to { left: 90px } }"
                                               "#d { left: 1px } #d.on { animation: go ") +
                                       animation + "}");
        element("d")->addClass("on");
        events.clear();
        float left = 0.0f;
        for (const double time : times) {
            left = at(time).inset[kLeft].value;
            for (const AnimationEvent& event : engine_->takeAnimationEvents()) {
                events += (events.empty() ? "" : " ") + event.type.string() + "@" + std::to_string(int(time * 10));
                EXPECT_DOUBLE_EQ(event.elapsedSeconds, 0.0);
            }
        }
        return left;
    };
    EXPECT_FLOAT_EQ(leftAt("0s", {0.0}), 1.0f);
    EXPECT_EQ(events, "animationstart@0 animationend@0");
    EXPECT_FALSE(engine_->hasRunningAnimations());
    EXPECT_FLOAT_EQ(leftAt("0s forwards", {0.0, 1.0}), 90.0f);
    EXPECT_EQ(events, "animationstart@0 animationend@0");
    EXPECT_FLOAT_EQ(leftAt("0s reverse forwards", {0.0}), 10.0f);
    EXPECT_FLOAT_EQ(leftAt("0s 2 alternate forwards", {0.0}), 10.0f);

    // It waits for its delay, and one below zero is over already.
    EXPECT_FLOAT_EQ(leftAt("0s .5s both", {0.0}), 10.0f);
    EXPECT_EQ(events, "");
    EXPECT_TRUE(engine_->hasRunningAnimations());
    EXPECT_FLOAT_EQ(leftAt("0s .5s forwards", {0.0, 0.4}), 1.0f);
    EXPECT_FLOAT_EQ(leftAt("0s .5s forwards", {0.0, 0.4, 0.5, 0.9}), 90.0f);
    EXPECT_EQ(events, "animationstart@5 animationend@5");
    EXPECT_FALSE(engine_->hasRunningAnimations());
    EXPECT_FLOAT_EQ(leftAt("0s -1s forwards", {0.0}), 90.0f);
    EXPECT_EQ(events, "animationstart@0 animationend@0");

    // Without an end, but without a length either.
    EXPECT_FLOAT_EQ(leftAt("0s infinite forwards", {0.0, 1.0, 2.0}), 90.0f);
    EXPECT_EQ(events, "animationstart@0 animationend@0");
    EXPECT_FALSE(engine_->hasRunningAnimations());
    EXPECT_FLOAT_EQ(leftAt("0s infinite alternate forwards", {0.0}), 90.0f);
    EXPECT_FLOAT_EQ(leftAt("0s infinite reverse forwards", {0.0}), 10.0f);
}

TEST_F(StyleEngineTest, AnAnimationReportsWhenItsDelayIsOver) {
    load("<div id=\"d\"></div>", "@keyframes go { to { left: 9px } } #d { animation: go 2s 1s }");
    at(0.5);
    EXPECT_TRUE(engine_->takeAnimationEvents().empty());
    at(1.5);
    std::vector<AnimationEvent> events = engine_->takeAnimationEvents();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].type, Atom("animationstart"));
    EXPECT_EQ(events[0].name, "go");
    EXPECT_DOUBLE_EQ(events[0].elapsedSeconds, 0.0);
    at(2.0);
    EXPECT_TRUE(engine_->takeAnimationEvents().empty());

    // Half of it has passed when it starts.
    element("d")->setAttribute(Atom("style"), "animation: go 4s -2s");
    at(2.1);
    events = engine_->takeAnimationEvents();
    ASSERT_EQ(events.size(), 1u);
    EXPECT_DOUBLE_EQ(events[0].elapsedSeconds, 2.0);
}

TEST_F(StyleEngineTest, ThePlaceholderAndTheStatesOfAFieldAreFollowed) {
    load("<input id=f placeholder=Name><b id=label></b><textarea id=t placeholder=Story>x</textarea>",
         ":placeholder-shown { top: 1px } :not(:placeholder-shown) + #label { top: 2px }"
         ":required { left: 1px } :read-only { right: 1px }");
    const auto topOf = [&](const char* id) {
        recalc();
        const Length top = styleOf(id)->inset[kTop];
        return top.isAuto() ? 0.0f : top.value;
    };
    EXPECT_FLOAT_EQ(topOf("f"), 1.0f);
    EXPECT_FLOAT_EQ(topOf("label"), 0.0f);
    dom::TextControl& field = element("f")->ensureTextControl();
    field.insertText(u"A");
    EXPECT_FLOAT_EQ(topOf("f"), 0.0f);
    EXPECT_FLOAT_EQ(topOf("label"), 2.0f);
    field.deleteBackward();
    EXPECT_FLOAT_EQ(topOf("f"), 1.0f);
    field.setValue("B");
    EXPECT_FLOAT_EQ(topOf("f"), 0.0f);
    field.setValue("");
    EXPECT_FLOAT_EQ(topOf("f"), 1.0f);
    element("f")->removeAttribute(Atom("placeholder"));
    EXPECT_FLOAT_EQ(topOf("f"), 0.0f);

    EXPECT_FLOAT_EQ(topOf("t"), 0.0f);
    static_cast<dom::Text*>(element("t")->firstChild())->setData("");
    EXPECT_FLOAT_EQ(topOf("t"), 1.0f) << "the text of a <textarea> is its value";

    element("f")->setAttribute(Atom("required"), "");
    element("f")->setAttribute(Atom("readonly"), "");
    recalc();
    EXPECT_EQ(styleOf("f")->inset[kLeft], Length::px(1.0f));
    EXPECT_EQ(styleOf("f")->inset[kRight], Length::px(1.0f));
}

TEST_F(StyleEngineTest, LayersDecideBeforeSpecificity) {
    struct Case {
        const char* css;
        float top;
        const char* why;
    };
    const Case cases[] = {
        {"@layer a { #d.c { top: 1px } } div { top: 2px }", 2, "what is in no layer wins"},
        {"div { top: 2px } @layer a { #d.c { top: 1px } }", 2, "wherever it stands"},
        {"@layer a { #d { top: 1px } } @layer b { div { top: 2px } }", 2, "the later layer wins"},
        {"@layer b, a; @layer a { div { top: 1px } } @layer b { #d { top: 2px } }", 1, "a statement gives the order"},
        {"@layer a { div { top: 1px } } @layer b { div { top: 2px } } @layer a { #d { top: 3px } }", 2,
         "a layer stays where it was named first"},
        {"@layer a { div { top: 1px } } @layer a { div { top: 2px } }", 2, "in one layer the order counts"},
        {"@layer a { #d { top: 1px } div { top: 2px } }", 1, "and the specificity"},
        {"@layer a { div { top: 1px } @layer b { #d { top: 2px } } }", 1, "a layer wins over those inside it"},
        {"@layer a.b { #d { top: 2px } } @layer a { @layer c { div { top: 3px } } }", 3, "a.b and then a.c"},
        {"@layer a.b { #d { top: 2px } } @layer b { div { top: 3px } } @layer a { @layer b { #d { top: 4px } } }", 3,
         "a.b is not b"},
        {"@layer a { #d { top: 1px } } @layer c { div { top: 3px } } @layer a.b { #d { top: 2px } }", 3,
         "what is added to a stays before c"},
        {"@layer { #d { top: 1px } } @layer { div { top: 2px } }", 2, "each without a name is another one"},
        {"@layer { @layer a { #d { top: 1px } } } @layer a { div { top: 2px } }", 2, "the first a is out of reach"},
        {"@layer a { div { top: 1px !important } } @layer b { #d { top: 2px !important } } #d { top: 3px !important }",
         1, "!important turns the order round"},
        {"@layer a { div { top: 1px !important; top: 9px !important } } #d { top: 3px }", 9, "but not inside a layer"},
        {"@layer a { div { top: 1px } @layer b { div { top: 2px !important } } } @layer a { #d { top: 3px !important } }",
         2, "for the layers inside one too"},
        {"@media (min-width: 9999px) { @layer b { div { top: 1px } } } @layer a { #d { top: 1px } } "
         "@layer b { div { top: 2px } }",
         2, "a @media that does not match names no layer"},
        {"@media (min-width: 1px) { @layer b { div { top: 1px } } } @layer a { div { top: 3px } } "
         "@layer b { #d { top: 2px } }",
         3, "and one that does names it"},
        {"@supports (float: left) { @layer b; } @layer a, b; @layer b { div { top: 2px } } @layer a { #d { top: 1px } }",
         2, "nor does @supports"},
        {"@LAYER A { #d { top: 1px } } @layer a { div { top: 2px } }", 2, "the case of a name counts"},
    };
    for (const Case& test : cases) {
        load("<div id=d class=c></div>", test.css);
        ASSERT_NE(styleOf("d"), nullptr);
        EXPECT_EQ(styleOf("d")->inset[kTop], Length::px(test.top)) << test.css << "\n" << test.why;
        EXPECT_TRUE(engine_->warnings().empty()) << test.css;
    }

    load("<div id=d style='top: 7px'></div>", "@layer a { div { top: 1px } }");
    EXPECT_EQ(styleOf("d")->inset[kTop], Length::px(7.0f)) << "the style attribute is in no layer";
    load("<div id=d style='top: 7px !important'></div>", "@layer a { div { top: 1px !important } }");
    EXPECT_EQ(styleOf("d")->inset[kTop], Length::px(7.0f));
    load("<button id=d>x</button>", "@layer a { button { display: flex } }");
    EXPECT_EQ(styleOf("d")->display, Display::Flex) << "a layer wins over the styles of the engine";
}

TEST_F(StyleEngineTest, LayersAreTheSameInAllSheets) {
    files_.files["base.css"] = "@layer reset, base; @layer base { #d { top: 2px } }";
    loadPage("<link rel=stylesheet href=base.css><style>@layer theme { div { top: 3px } } "
             "@layer reset { #d { top: 1px; left: 1px } } @layer { #d { right: 1px } }</style>"
             "<style id=s>@layer { div { right: 2px } }</style><div id=d></div>");
    EXPECT_EQ(styleOf("d")->inset[kTop], Length::px(3.0f)) << "theme comes after base, which the first sheet names";
    EXPECT_EQ(styleOf("d")->inset[kLeft], Length::px(1.0f));
    EXPECT_EQ(styleOf("d")->inset[kRight], Length::px(2.0f)) << "layers without a name are never the same";

    element("s")->setTextContent("@layer base { div { top: 4px !important } }");
    recalc();
    EXPECT_EQ(styleOf("d")->inset[kTop], Length::px(4.0f));
    element("s")->setAttribute(Atom("disabled"), "");
    recalc();
    EXPECT_EQ(styleOf("d")->inset[kTop], Length::px(3.0f));
}

TEST_F(StyleEngineTest, TheOrderOfLayersFollowsTheMediaQueries) {
    load("<div id=d></div>", "@media (min-width: 1000px) { @layer b, a; } @layer a { div { top: 1px } } "
                             "@layer b { div { top: 2px } }");
    EXPECT_EQ(styleOf("d")->inset[kTop], Length::px(2.0f));
    engine_->recalcStyles(1200.0f, 600.0f);
    EXPECT_EQ(styleOf("d")->inset[kTop], Length::px(1.0f));
    engine_->recalcStyles(800.0f, 600.0f);
    EXPECT_EQ(styleOf("d")->inset[kTop], Length::px(2.0f));
}

TEST_F(StyleEngineTest, KeyframesFollowTheirLayers) {
    const std::string layers = "@keyframes k { from, to { top: 1px } } @layer b, a;"
                               "@layer a { @keyframes m { from, to { top: 3px } } }"
                               "@layer b { @keyframes k { from, to { top: 2px } } @keyframes m { from, to { top: 4px } } }";
    load("<div id=d></div>", layers + "#d { animation: k 1s }");
    EXPECT_EQ(at(0.5).inset[kTop], Length::px(1.0f)) << "the one in no layer";
    load("<div id=d></div>", layers + "#d { animation: m 1s }");
    EXPECT_EQ(at(0.5).inset[kTop], Length::px(3.0f)) << "the one in the later layer";
}

TEST_F(StyleEngineTest, AnythingCanBeInTooManyBlocks) {
    std::string css;
    for (const char* rule : {"@media all {", "@layer a {", "@supports (color: red) {"}) {
        for (int i = 0; i < 3000; ++i) {
            css += rule;
        }
        css += "div { top: 1px }" + std::string(3000, '}');
    }
    load("<div id=d></div>", css + "div { left: 1px }");
    EXPECT_TRUE(styleOf("d")->inset[kTop].isAuto());
    EXPECT_EQ(styleOf("d")->inset[kLeft], Length::px(1.0f)) << "what comes after them still counts";
    EXPECT_TRUE(warned("in too many others"));
}

TEST_F(StyleEngineTest, TheSameCustomPropertiesStayTheSameObject) {
    load("<div id=d><p id=p><b id=b>x</b></p></div>",
         "#d { --a: 1px; --b: calc(var(--a) * 2) } #d::before { content: 'x'; --c: 3px } .big { --a: 2px }"
         ".wide { left: 1px } #p { top: var(--b) }");
    const auto propertiesOf = [&](const char* id) { return styleOf(id)->customProperties; };
    const auto ofBefore = [&] {
        return element("d")->pseudoElement(PseudoElement::Before)->computedStyle()->customProperties;
    };
    const auto atFirst = propertiesOf("d");
    const auto beforeAtFirst = ofBefore();
    ASSERT_NE(atFirst, nullptr);
    ASSERT_NE(beforeAtFirst, atFirst);

    // Each element below compares what it inherits, so a new object with the same
    // properties would cost all of them a look at every one.
    element("d")->setAttribute(Atom("class"), "wide");
    recalc();
    EXPECT_EQ(styleOf("d")->inset[kLeft], Length::px(1.0f));
    EXPECT_EQ(propertiesOf("d"), atFirst);
    EXPECT_EQ(propertiesOf("b"), atFirst);
    EXPECT_EQ(ofBefore(), beforeAtFirst);

    element("d")->setAttribute(Atom("style"), "--a: 5px");
    recalc();
    EXPECT_NE(propertiesOf("d"), atFirst);
    EXPECT_EQ(propertiesOf("b"), propertiesOf("d"));
    EXPECT_NE(ofBefore(), beforeAtFirst) << "it stands on those of its element";
    EXPECT_EQ(styleOf("p")->inset[kTop], Length::px(10.0f));
}

TEST_F(StyleEngineTest, AutoTakesAnOffsetBack) {
    load("<div id=d class='all low'></div>",
         ".all { position: absolute; inset: 0 } .low { top: auto; right: auto; bottom: auto; left: auto }");
    for (const Length& side : styleOf("d")->inset) {
        EXPECT_TRUE(side.isAuto());
    }
}

TEST_F(StyleEngineTest, TransitionsThatStartTogetherAreReportedByName) {
    for (const char* transition : {"all 1s", "width 1s, opacity 1s, top 1s"}) {
        load("<div id=d></div>", std::string("#d { top: 1px; width: 1px; transition: ") + transition + " }");
        element("d")->setAttribute(Atom("style"), "width: 9px; opacity: 0; top: 4px");
        at(0.0);
        at(2.0);
        std::string names;
        for (const AnimationEvent& event : engine_->takeAnimationEvents()) {
            names += event.name + ' ';
        }
        EXPECT_EQ(names, "opacity top width ") << transition;
    }
}
