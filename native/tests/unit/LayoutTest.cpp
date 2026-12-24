#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "html/LexborHtmlParser.h"
#include "input/HitTester.h"
#include "layout/LayoutEngine.h"

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <vector>

using namespace xgu;
using namespace xgu::layout;

namespace {

// Box geometry only: these tests must not depend on the machine's fonts, so
// every fixture sizes its boxes explicitly.
class LayoutTest : public ::testing::Test {
protected:
    void load(std::string_view html, std::string_view css, float width = 800.0f, float height = 600.0f) {
        // In this order, as a view does it: the engines refer to the document.
        layoutEngine_.reset();
        styleEngine_.reset();
        document_ = makeRef<dom::Document>();
        html::LexborHtmlParser parser;
        ASSERT_TRUE(parser.parseDocument(html, *document_));
        styleEngine_ = std::make_unique<css::StyleEngine>(*document_);
        // A predictable baseline: no default body margin in these tests.
        styleEngine_->addStyleSheet("html, body { margin: 0; padding: 0; }");
        if (!css.empty()) {
            styleEngine_->addStyleSheet(css);
        }
        styleEngine_->recalcStyles(width, height);
        layoutEngine_ = std::make_unique<LayoutEngine>(*document_);
        layoutEngine_->layout(width, height);
    }

    void relayout(float width = 800.0f, float height = 600.0f) {
        styleEngine_->recalcStyles(width, height);
        layoutEngine_->layout(width, height);
    }

    LayoutBox* box(std::string_view id) {
        dom::Element* element = document_->getElementById(id);
        return element ? layoutEngine_->boxFor(*element) : nullptr;
    }

    Rect frame(std::string_view id) {
        LayoutBox* found = box(id);
        return found ? found->borderBox() : Rect{};
    }

    // Where a box stands in #o, 400x100, and how large it is: x, y, width, height. The
    // numbers are those of a browser.
    struct Placed {
        const char* container;
        const char* item;
        std::vector<float> place;
        const char* inside = "<p></p>"; // 80x20
    };

    void expectPlaces(std::initializer_list<Placed> cases, const std::string& tag = "div") {
        for (const Placed& one : cases) {
            load("<div id='o' style='" + std::string(one.container) + "'><" + tag + " id='c' style='" + one.item +
                     "'>" + one.inside + "</" + tag + "></div>",
                 "p { margin: 0; width: 80px; height: 20px } #o { width: 400px; height: 100px } button { padding: 0; "
                 "border: 0 }");
            const Rect found = frame("c");
            EXPECT_EQ((std::vector<float>{found.x, found.y, found.width, found.height}), one.place)
                << one.container << " / " << one.item << " / " << one.inside;
        }
    }

    // The element under the pointer.
    dom::Element* hit(float x, float y) { return input::hitTest(*layoutEngine_->root(), x, y).element; }

    // Where the text of an inline element is; as high as its font.
    Rect textFrame(std::string_view id) {
        dom::Element* element = document_->getElementById(id);
        const std::vector<Rect> rects = element ? layoutEngine_->inlineRectsFor(*element) : std::vector<Rect>{};
        return rects.empty() ? Rect{} : rects.front();
    }

    RefPtr<dom::Document> document_;
    std::unique_ptr<css::StyleEngine> styleEngine_;
    std::unique_ptr<LayoutEngine> layoutEngine_;
};

} // namespace

TEST_F(LayoutTest, ACalcOfAPercentageAndPxResolvesAgainstTheContainingBlock) {
    load("<div id=\"c\"><div id=\"a\"></div><div id=\"abs\"></div></div>",
         "#c { position: relative; width: 400px; height: 300px; padding: 20px }"
         "#a { width: calc(100% - 40px); height: calc(50% + 10px); margin-left: calc(10% - 5px) }"
         "#abs { position: absolute; left: calc(50% - 50px); top: calc(100% - 30px); width: 100px; height: 20px }");
    EXPECT_EQ(frame("a"), (Rect{55.0f, 20.0f, 360.0f, 160.0f})) << "in the content box of the parent";
    EXPECT_EQ(frame("abs"), (Rect{170.0f, 310.0f, 100.0f, 20.0f})) << "in the padding box of the containing block";

    document_->getElementById("c")->setAttribute(Atom("style"), "width: 200px");
    relayout();
    EXPECT_EQ(frame("a"), (Rect{35.0f, 20.0f, 160.0f, 160.0f})) << "made again when the parent changes";
    EXPECT_EQ(frame("abs").x, 70.0f);
}

TEST_F(LayoutTest, ACalcThatDependsOnTheContentSettlesInTheSameLayout) {
    // The parent is as wide as its widest child, which the calc() of the other
    // one is a share of: the first round starts from the viewport, the next is right.
    load("<div id=\"p\"><div id=\"w\"></div><div id=\"c\"></div></div>",
         "#p { position: absolute; left: 0; top: 0 } #w { width: 300px; height: 10px }"
         "#c { width: calc(50% + 10px); height: 10px }");
    EXPECT_EQ(frame("c").width, 160.0f);
}

TEST_F(LayoutTest, ACalcDoesNotShrinkTheBoxThatIsAsLargeAsItsContent) {
    // As with a percentage alone: the box is as large as if the calc() were `auto`, and
    // the calc() is a share of that. Of a height it stays `auto`.
    load("<div id=\"p\"><div id=\"c\"><div id=\"w\"></div></div><div id=\"t\"></div></div>",
         "#p { position: absolute; left: 0; top: 0 } #w { width: 300px; height: 50px }"
         "#c { width: calc(100% - 20px); height: calc(100% - 20px) } #t { width: 10px; height: 10px }");
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(frame("p"), (Rect{0.0f, 0.0f, 300.0f, 60.0f}));
        EXPECT_EQ(frame("c"), (Rect{0.0f, 0.0f, 280.0f, 50.0f})) << "nothing to take a height from";
        document_->getElementById("t")->setAttribute(Atom("style"), "width: " + std::to_string(20 + i) + "px");
        relayout();
    }
}

TEST_F(LayoutTest, ACalcInsideOthersIsRightInTheFirstLayout) {
    std::string html = "<div id=\"last\"></div>";
    for (int i = 0; i < 9; ++i) {
        html = "<div>" + html + "</div>";
    }
    load(html, "div { width: calc(100% - 10px); height: calc(100% - 5px) } body { height: 100px }");
    EXPECT_EQ(frame("last").width, 700.0f);
    EXPECT_EQ(frame("last").height, 50.0f);
}

TEST_F(LayoutTest, BlocksStackVerticallyAndFillTheWidth) {
    load("<div id=\"a\"></div><div id=\"b\"></div>", "#a { height: 50px } #b { height: 30px }");
    EXPECT_FLOAT_EQ(frame("a").x, 0.0f);
    EXPECT_FLOAT_EQ(frame("a").y, 0.0f);
    EXPECT_FLOAT_EQ(frame("a").width, 800.0f);
    EXPECT_FLOAT_EQ(frame("a").height, 50.0f);
    EXPECT_FLOAT_EQ(frame("b").y, 50.0f);
    EXPECT_FLOAT_EQ(frame("b").height, 30.0f);
}

TEST_F(LayoutTest, WidthHeightAndPercentages) {
    load("<div id=\"outer\"><div id=\"inner\"></div></div>",
         "#outer { width: 400px; height: 200px } #inner { width: 50%; height: 25% }");
    EXPECT_FLOAT_EQ(frame("outer").width, 400.0f);
    EXPECT_FLOAT_EQ(frame("inner").width, 200.0f);
    EXPECT_FLOAT_EQ(frame("inner").height, 50.0f);
}

TEST_F(LayoutTest, PaddingBorderAndContentBox) {
    load("<div id=\"d\"></div>",
         "#d { width: 100px; height: 40px; padding: 10px; border: 2px solid black }");
    // content-box: width is the content width, padding and border add to it.
    EXPECT_FLOAT_EQ(frame("d").width, 100.0f + 20.0f + 4.0f);
    EXPECT_FLOAT_EQ(frame("d").height, 40.0f + 20.0f + 4.0f);

    LayoutBox* target = box("d");
    ASSERT_NE(target, nullptr);
    EXPECT_FLOAT_EQ(target->borderEdge(css::kTop), 2.0f);
    EXPECT_FLOAT_EQ(target->paddingEdge(css::kLeft), 10.0f);
    const Rect content = target->contentBox();
    EXPECT_FLOAT_EQ(content.x, 12.0f);
    EXPECT_FLOAT_EQ(content.width, 100.0f);
}

TEST_F(LayoutTest, BorderBoxSizingIncludesPaddingAndBorder) {
    load("<div id=\"d\"></div>",
         "#d { box-sizing: border-box; width: 100px; height: 40px; padding: 10px; border: 2px solid black }");
    EXPECT_FLOAT_EQ(frame("d").width, 100.0f);
    EXPECT_FLOAT_EQ(frame("d").height, 40.0f);
    EXPECT_FLOAT_EQ(box("d")->contentBox().width, 100.0f - 20.0f - 4.0f);
}

TEST_F(LayoutTest, MarginsOffsetAndStack) {
    load("<div id=\"a\"></div><div id=\"b\"></div>",
         "#a { height: 10px; margin: 5px } #b { height: 10px; margin-left: 20px }");
    EXPECT_FLOAT_EQ(frame("a").x, 5.0f);
    EXPECT_FLOAT_EQ(frame("a").y, 5.0f);
    EXPECT_FLOAT_EQ(frame("a").width, 800.0f - 10.0f);
    // No margin collapsing (documented deviation): 5 + 10 + 5 = 20.
    EXPECT_FLOAT_EQ(frame("b").y, 20.0f);
    EXPECT_FLOAT_EQ(frame("b").x, 20.0f);
}

TEST_F(LayoutTest, FlexRowDistributesChildren) {
    load("<div id=\"row\"><div id=\"a\"></div><div id=\"b\"></div></div>",
         "#row { display: flex; width: 300px; height: 50px }"
         "#a { width: 100px } #b { flex: 1 }");
    EXPECT_FLOAT_EQ(frame("a").x, 0.0f);
    EXPECT_FLOAT_EQ(frame("a").width, 100.0f);
    EXPECT_FLOAT_EQ(frame("b").x, 100.0f);
    EXPECT_FLOAT_EQ(frame("b").width, 200.0f) << "flex: 1 takes the remaining space";
    EXPECT_FLOAT_EQ(frame("a").height, 50.0f) << "align-items: stretch by default";
}

TEST_F(LayoutTest, FlexJustifyAndAlign) {
    load("<div id=\"row\"><div id=\"a\"></div></div>",
         "#row { display: flex; width: 300px; height: 100px; justify-content: center; align-items: center }"
         "#a { width: 100px; height: 20px }");
    EXPECT_FLOAT_EQ(frame("a").x, 100.0f);
    EXPECT_FLOAT_EQ(frame("a").y, 40.0f);
}

TEST_F(LayoutTest, FlexColumnAndGap) {
    load("<div id=\"col\"><div id=\"a\"></div><div id=\"b\"></div></div>",
         "#col { display: flex; flex-direction: column; width: 100px; gap: 8px }"
         "#a { height: 20px } #b { height: 30px }");
    EXPECT_FLOAT_EQ(frame("a").y, 0.0f);
    EXPECT_FLOAT_EQ(frame("b").y, 28.0f);
}

TEST_F(LayoutTest, FlexGrowAndShrinkShareSpace) {
    load("<div id=\"row\"><div id=\"a\"></div><div id=\"b\"></div></div>",
         "#row { display: flex; width: 300px; height: 10px }"
         "#a { flex-grow: 1 } #b { flex-grow: 2 }");
    EXPECT_FLOAT_EQ(frame("a").width, 100.0f);
    EXPECT_FLOAT_EQ(frame("b").width, 200.0f);
}

TEST_F(LayoutTest, MinAndMaxConstraints) {
    load("<div id=\"row\"><div id=\"a\"></div></div>",
         "#row { display: flex; width: 300px; height: 10px }"
         "#a { flex-grow: 1; max-width: 120px }");
    EXPECT_FLOAT_EQ(frame("a").width, 120.0f);

    load("<div id=\"d\"></div>", "#d { width: 10px; min-width: 60px; height: 10px }");
    EXPECT_FLOAT_EQ(frame("d").width, 60.0f);
}

TEST_F(LayoutTest, AbsolutePositioningUsesInsets) {
    load("<div id=\"parent\"><div id=\"child\"></div></div>",
         "#parent { position: relative; width: 200px; height: 100px }"
         "#child { position: absolute; left: 30px; top: 10px; width: 50px; height: 20px }");
    EXPECT_FLOAT_EQ(frame("child").x, 30.0f);
    EXPECT_FLOAT_EQ(frame("child").y, 10.0f);
    EXPECT_FLOAT_EQ(frame("child").width, 50.0f);
}

TEST_F(LayoutTest, AbsoluteRightAndBottom) {
    load("<div id=\"parent\"><div id=\"child\"></div></div>",
         "#parent { position: relative; width: 200px; height: 100px }"
         "#child { position: absolute; right: 10px; bottom: 5px; width: 40px; height: 20px }");
    EXPECT_FLOAT_EQ(frame("child").x, 150.0f);
    EXPECT_FLOAT_EQ(frame("child").y, 75.0f);
}

TEST_F(LayoutTest, RelativePositioningShiftsTheBox) {
    load("<div id=\"a\"></div><div id=\"b\"></div>",
         "#a { height: 20px } #b { height: 20px; position: relative; left: 15px; top: 5px }");
    EXPECT_FLOAT_EQ(frame("b").x, 15.0f);
    EXPECT_FLOAT_EQ(frame("b").y, 25.0f);
}

TEST_F(LayoutTest, DisplayNoneGeneratesNoBox) {
    load("<div id=\"a\"></div><div id=\"gone\"></div><div id=\"b\"></div>",
         "#a { height: 10px } #gone { display: none; height: 100px } #b { height: 10px }");
    EXPECT_EQ(box("gone"), nullptr);
    EXPECT_FLOAT_EQ(frame("b").y, 10.0f) << "the hidden box takes no space";
}

TEST_F(LayoutTest, DisplayContentsHoistsChildren) {
    load("<div id=\"wrap\"><div id=\"ghost\"><div id=\"a\"></div></div></div>",
         "#wrap { width: 100px } #ghost { display: contents } #a { height: 25px }");
    EXPECT_EQ(box("ghost"), nullptr);
    EXPECT_FLOAT_EQ(frame("a").height, 25.0f);
    EXPECT_FLOAT_EQ(frame("a").width, 100.0f) << "the child stretches inside the grandparent";
}

TEST_F(LayoutTest, ViewportUnitsAndRelayout) {
    load("<div id=\"d\"></div>", "#d { width: 50vw; height: 10vh }", 1000.0f, 400.0f);
    EXPECT_FLOAT_EQ(frame("d").width, 500.0f);
    EXPECT_FLOAT_EQ(frame("d").height, 40.0f);

    relayout(600.0f, 200.0f);
    EXPECT_FLOAT_EQ(frame("d").width, 300.0f);
    EXPECT_FLOAT_EQ(frame("d").height, 20.0f);
}

TEST_F(LayoutTest, EmUnitsUseTheElementFontSize) {
    load("<div id=\"d\"></div>", "#d { font-size: 20px; width: 3em; height: 1em }");
    EXPECT_FLOAT_EQ(frame("d").width, 60.0f);
    EXPECT_FLOAT_EQ(frame("d").height, 20.0f);
}

TEST_F(LayoutTest, NestedFlexLayoutsCompose) {
    load("<div id=\"root\"><div id=\"side\"></div><div id=\"main\"><div id=\"inner\"></div></div></div>",
         "#root { display: flex; width: 400px; height: 200px }"
         "#side { width: 100px }"
         "#main { flex: 1; display: flex; flex-direction: column; padding: 10px }"
         "#inner { flex: 1 }");
    EXPECT_FLOAT_EQ(frame("main").x, 100.0f);
    EXPECT_FLOAT_EQ(frame("main").width, 300.0f);
    EXPECT_FLOAT_EQ(frame("inner").x, 110.0f);
    EXPECT_FLOAT_EQ(frame("inner").y, 10.0f);
    EXPECT_FLOAT_EQ(frame("inner").height, 180.0f);
}

TEST_F(LayoutTest, StyleChangeIsReflectedOnRelayout) {
    load("<div id=\"d\"></div>", "#d { width: 100px; height: 10px }");
    EXPECT_FLOAT_EQ(frame("d").width, 100.0f);

    document_->getElementById("d")->setAttribute(Atom("style"), "width: 250px");
    relayout();
    EXPECT_FLOAT_EQ(frame("d").width, 250.0f);
}

TEST_F(LayoutTest, AddingAnElementExtendsTheLayout) {
    load("<div id=\"root\"><div id=\"a\"></div></div>", "#a { height: 10px } .item { height: 30px }");
    EXPECT_FLOAT_EQ(frame("root").height, 10.0f);

    RefPtr<dom::Element> item = document_->createElement("div");
    item->setAttribute(Atom("id"), "b");
    item->setClassName("item");
    document_->getElementById("root")->appendChild(*item);
    layoutEngine_->invalidateTree();
    relayout();

    EXPECT_FLOAT_EQ(frame("b").y, 10.0f);
    EXPECT_FLOAT_EQ(frame("root").height, 40.0f);
}

TEST_F(LayoutTest, HitTestFindsTheTopmostBox) {
    load("<div id=\"outer\"><div id=\"inner\"></div></div>",
         "#outer { width: 200px; height: 100px } #inner { margin: 10px; height: 20px }");
    EXPECT_EQ(hit(50.0f, 20.0f), document_->getElementById("inner"));
    EXPECT_EQ(hit(50.0f, 80.0f), document_->getElementById("outer"));

    // <html> is laid out against the viewport, so it covers the whole surface and
    // an empty spot still hits it (documented in docs/css-support.md).
    EXPECT_EQ(hit(500.0f, 500.0f), document_->documentElement());
    EXPECT_EQ(hit(-5.0f, 10.0f), nullptr) << "outside the viewport";
}

TEST_F(LayoutTest, PointerEventsNoneIsSkippedByHitTesting) {
    load("<div id=\"outer\"><div id=\"ghost\"></div></div>",
         "#outer { width: 200px; height: 100px } #ghost { height: 50px; pointer-events: none }");
    EXPECT_EQ(hit(50.0f, 20.0f), document_->getElementById("outer"));
}

TEST_F(LayoutTest, ImageUsesItsAttributeSize) {
    load("<img id=\"i\" width=\"64\" height=\"32\">", "");
    EXPECT_FLOAT_EQ(frame("i").width, 64.0f);
    EXPECT_FLOAT_EQ(frame("i").height, 32.0f);
}

// Without a picture the attributes say how large it would be, and "auto" takes that.
constexpr const char* kPicture = "#d { width: 200px; height: 80px; position: relative }"
                                 "img { display: block; width: auto; height: auto }";

TEST_F(LayoutTest, AnImageIsNotStretchedInABlock) {
    const std::string css = std::string(kPicture) + "#b { margin: 0 auto } #c { height: 60px }";
    load("<div id='d'><img id='a' width='60' height='30'><img id='b' width='60' height='30'>"
         "<img id='c' width='60' height='30'></div>",
         css.c_str());
    EXPECT_FLOAT_EQ(frame("a").width, 60.0f);
    EXPECT_FLOAT_EQ(frame("a").height, 30.0f);
    EXPECT_FLOAT_EQ(frame("b").x, 70.0f);
    EXPECT_FLOAT_EQ(frame("b").width, 60.0f);
    EXPECT_FLOAT_EQ(frame("c").width, 120.0f);
}

TEST_F(LayoutTest, LimitsKeepTheProportionsOfAnImage) {
    struct Case {
        const char* rule;
        float width;
        float height;
    };
    for (const Case& expected : {
             Case{"", 400.0f, 200.0f}, // larger than the block, which does not matter
             Case{"max-width: 100%", 200.0f, 100.0f},
             Case{"max-height: 50%", 80.0f, 40.0f},
             Case{"max-width: 150px; max-height: 50px", 100.0f, 50.0f},
             Case{"max-width: 100px; padding: 10px; box-sizing: border-box", 100.0f, 60.0f},
             Case{"min-width: 600px", 600.0f, 300.0f},
             Case{"min-width: 600px; max-height: 100px", 600.0f, 100.0f},
             Case{"width: 30px; min-width: 90px", 90.0f, 45.0f},
             Case{"height: 100px; max-height: 20px", 40.0f, 20.0f},
         }) {
        const std::string css = std::string(kPicture) + "#i {" + expected.rule + "}";
        load("<div id='d'><img id='i' width='400' height='200'></div>", css.c_str());
        EXPECT_FLOAT_EQ(frame("i").width, expected.width) << expected.rule;
        EXPECT_FLOAT_EQ(frame("i").height, expected.height) << expected.rule;
    }
}

TEST_F(LayoutTest, InsetsDoNotStretchAnImage) {
    const std::string css = std::string(kPicture) + "img { position: absolute; inset: 10px } #b { margin: auto }"
                                                    "#c { width: 50px } #e { width: 100%; height: 100%; inset: 0 }";
    load("<div id='d'><img id='a' width='60' height='30'><img id='b' width='60' height='30'>"
         "<img id='c' width='60' height='30'><img id='e' width='60' height='30'></div>",
         css.c_str());
    EXPECT_FLOAT_EQ(frame("a").x, 10.0f);
    EXPECT_FLOAT_EQ(frame("a").width, 60.0f);
    EXPECT_FLOAT_EQ(frame("a").height, 30.0f);
    EXPECT_FLOAT_EQ(frame("b").x, 70.0f);
    EXPECT_FLOAT_EQ(frame("b").y, 25.0f);
    EXPECT_FLOAT_EQ(frame("c").height, 25.0f);
    EXPECT_FLOAT_EQ(frame("e").width, 200.0f);
    EXPECT_FLOAT_EQ(frame("e").height, 80.0f);
}

TEST_F(LayoutTest, SizeAttributesAreTheWeakestRule) {
    load("<div id='d'><img id='a' width='20' height=' 20px'><img id='b' width='20' height='20'>"
         "<img id='c' width='50%' height='10'><img id='e' width='-5' height='x'></div>",
         "* { align-self: auto } #d { display: flex; width: 200px; height: 80px } #b { width: 40px }");
    EXPECT_FLOAT_EQ(frame("a").width, 20.0f);
    EXPECT_FLOAT_EQ(frame("a").height, 20.0f) << "a size that is given is not stretched";
    EXPECT_FLOAT_EQ(frame("b").width, 40.0f);
    EXPECT_FLOAT_EQ(frame("b").height, 20.0f);
    EXPECT_FLOAT_EQ(frame("c").width, 100.0f);
    EXPECT_FLOAT_EQ(frame("e").width, 0.0f);

    document_->getElementById("a")->setAttribute(Atom("width"), "50");
    document_->getElementById("b")->removeAttribute(Atom("height"));
    relayout();
    EXPECT_FLOAT_EQ(frame("a").width, 50.0f);
    EXPECT_FLOAT_EQ(frame("b").height, 80.0f);
}

TEST_F(LayoutTest, BareTextInAFlexContainerIsAnItem) {
    load("<div id='a'>PLAY</div>", "#a { display: flex; justify-content: center; align-items: center;"
                                   "     width: 200px; height: 50px }");
    ASSERT_EQ(box("a")->children().size(), 1u);
    const LayoutBox& text = *box("a")->children()[0];
    EXPECT_TRUE(text.isAnonymous());
    EXPECT_GT(text.borderBox().width, 0.0f);
    // Centred, whatever the font is.
    EXPECT_NEAR(text.borderBox().x + text.borderBox().width / 2.0f, 100.0f, 1.0f);
    EXPECT_NEAR(text.borderBox().y + text.borderBox().height / 2.0f, 25.0f, 1.0f);
}

TEST_F(LayoutTest, TextAroundABlockKeepsItsPlace) {
    load("<div id='a'>before<div id='b'></div>after</div>", "#b { height: 20px }");
    ASSERT_EQ(box("a")->children().size(), 3u);
    const auto& children = box("a")->children();
    EXPECT_EQ(children[0]->inlineContent()->text(), "before");
    EXPECT_EQ(children[1].get(), box("b"));
    EXPECT_EQ(children[2]->inlineContent()->text(), "after");
    EXPECT_GE(frame("b").y, children[0]->borderBox().bottom() - 0.01f);
    EXPECT_GE(children[2]->borderBox().y, frame("b").bottom() - 0.01f);
}

TEST_F(LayoutTest, WhiteSpaceBetweenBlocksMakesNoBox) {
    load("<div id='a'>\n  <div id='b'></div>\n  <div id='c'></div>\n</div>", "");
    EXPECT_EQ(box("a")->children().size(), 2u);
}

TEST_F(LayoutTest, APositionedElementDoesNotBreakTheTextAroundIt) {
    load("<div id='a'>one <span id='p'></span>two</div>",
         "#a { position: relative } #p { position: absolute; left: 7px; top: 9px; width: 5px; height: 5px }");
    ASSERT_EQ(box("a")->children().size(), 2u);
    EXPECT_FLOAT_EQ(frame("p").x, 7.0f);
    EXPECT_FLOAT_EQ(frame("p").y, 9.0f);
    const LayoutBox* text = nullptr;
    for (const auto& child : box("a")->children()) {
        text = child->isAnonymous() ? child.get() : text;
    }
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->inlineContent()->text(), "one two");
}

TEST_F(LayoutTest, AnInlineImageTakesAPercentageOfTheLine) {
    load("<div id='d'>x <img id='i'></div>", "#d { width: 200px } #i { width: 50%; height: 20px }");
    EXPECT_FLOAT_EQ(frame("i").width, 100.0f);
    EXPECT_FLOAT_EQ(frame("i").height, 20.0f);
}

TEST_F(LayoutTest, MarginsOfAnInlineBlockPushItsNeighbours) {
    load("<div><button id='a'></button><button id='b'></button></div>",
         "button { width: 30px; height: 20px; padding: 0; border: 0 } #a { margin: 10px }");
    EXPECT_FLOAT_EQ(frame("a").x, 10.0f);
    EXPECT_FLOAT_EQ(frame("a").y, 10.0f);
    EXPECT_FLOAT_EQ(frame("b").x, 50.0f);
}

TEST_F(LayoutTest, FixedIsRelativeToTheViewport) {
    load("<div id='outer'><div id='f'></div><div id='g'></div></div>",
         "#outer { position: relative; margin-left: 100px; margin-top: 50px; width: 100px; height: 100px }"
         "#f { position: fixed; right: 0; bottom: 0; width: 20px; height: 10px }"
         "#g { position: fixed; width: 20px; height: 10px }");
    EXPECT_FLOAT_EQ(frame("f").x, 780.0f);
    EXPECT_FLOAT_EQ(frame("f").y, 590.0f);
    // Without an offset it stays with its parent.
    EXPECT_FLOAT_EQ(frame("g").x, 100.0f);
    EXPECT_FLOAT_EQ(frame("g").y, 50.0f);
    relayout(400.0f, 300.0f);
    EXPECT_FLOAT_EQ(frame("f").x, 380.0f);
    EXPECT_FLOAT_EQ(frame("f").y, 290.0f);
}

TEST_F(LayoutTest, TextThatDoesNotWrapOverflowsItsBox) {
    load("<div id='a'>several words in a narrow box</div><div id='b'>one\ntwo\nthree</div><div id='c'>one</div>",
         "#a { width: 10px; white-space: nowrap } #b { white-space: pre }");
    EXPECT_FLOAT_EQ(frame("a").width, 10.0f);
    EXPECT_GT(box("a")->overflowRect().width, 50.0f);
    EXPECT_NEAR(frame("a").height, frame("c").height, 0.01f) << "one line";
    EXPECT_NEAR(frame("b").height, frame("c").height * 3.0f, 1.5f) << "three lines";
}

TEST_F(LayoutTest, AspectRatioFillsInTheMissingSide) {
    load("<div id='a'></div>", "#a { width: 160px; aspect-ratio: 16 / 9 }");
    EXPECT_FLOAT_EQ(frame("a").height, 90.0f);
}

TEST_F(LayoutTest, FramesAreWholeDevicePixels) {
    load("<div id='row'><div id='a'></div><div id='b'></div><div id='c'></div></div>",
         "#row { display: flex; width: 100px } #row div { flex: 1; height: 10px }");
    for (const char* id : {"a", "b", "c"}) {
        EXPECT_FLOAT_EQ(frame(id).x, std::round(frame(id).x)) << id;
        EXPECT_FLOAT_EQ(frame(id).right(), std::round(frame(id).right())) << id;
    }
    EXPECT_FLOAT_EQ(frame("a").right(), frame("b").x) << "no gap and no overlap";
    EXPECT_FLOAT_EQ(frame("b").right(), frame("c").x);
    EXPECT_FLOAT_EQ(frame("c").right(), 100.0f);
}

TEST_F(LayoutTest, AnInlineElementKnowsWhereItsTextIs) {
    load("<div id='d'>before <span id='s'>inside</span> after</div>", "#s { padding: 0 4px }");
    dom::Element& span = *document_->getElementById("s");
    EXPECT_EQ(layoutEngine_->boxFor(span), nullptr);
    const std::vector<Rect> rects = layoutEngine_->inlineRectsFor(span);
    ASSERT_EQ(rects.size(), 1u);
    EXPECT_GT(rects[0].x, 0.0f);
    EXPECT_GT(rects[0].width, 8.0f);
    const std::vector<LayoutBox*> boxes = layoutEngine_->inlineBoxesFor(span);
    ASSERT_EQ(boxes.size(), 1u);
    const Rect origin = boxes[0]->borderBox();
    const float x = rects[0].x + rects[0].width / 2.0f - origin.x;
    const float y = rects[0].y + rects[0].height / 2.0f - origin.y;
    EXPECT_EQ(boxes[0]->inlineContent()->elementAtPoint(x, y), &span);
    EXPECT_EQ(boxes[0]->inlineContent()->elementAtPoint(1.0f, y), nullptr) << "over the plain text";
}

TEST_F(LayoutTest, AScrolledListStaysScrolledWhenItIsRebuilt) {
    load("<div id='list'><div class='r'></div><div class='r'></div><div class='r'></div></div>",
         "#list { height: 50px; overflow: auto } .r { height: 40px }");
    ASSERT_TRUE(box("list")->setScroll(0.0f, 30.0f));
    dom::Element& list = *document_->getElementById("list");
    list.appendChild(*document_->createElement("p"));
    layoutEngine_->invalidateTree();
    relayout();
    EXPECT_FLOAT_EQ(box("list")->scrollTop(), 30.0f);
}

TEST_F(LayoutTest, ABoxKeepsItsElementAlive) {
    load("<div id='a'><div id='b'></div></div>", "#b { height: 10px }");
    LayoutBox* inner = box("b");
    ASSERT_NE(inner, nullptr);
    document_->getElementById("a")->removeChild(*document_->getElementById("b"));
    // Until the next layout the box is stale, but it can still be looked at.
    EXPECT_EQ(inner->element()->id().string(), "b");
    relayout();
    EXPECT_TRUE(box("a")->children().empty());
}

TEST_F(LayoutTest, ALineHeightOfZeroTakesNoRoom) {
    load("<div id='a'>text</div><div id='b'><span>more</span></div><div id='c'>normal</div>",
         "#a { line-height: 0 } #b { line-height: 0px }");
    EXPECT_LT(frame("a").height, 1.0f);
    EXPECT_LT(frame("b").height, 1.0f);
    EXPECT_GT(frame("c").height, 10.0f);
}

TEST_F(LayoutTest, WhatAnEllipsisCutsOffIsNotAtTheStart) {
    load("<div id=\"line\">a name that is far too long for this line <i id=\"badge\"></i></div>",
         "#line { width: 100px; white-space: nowrap; overflow: hidden; text-overflow: ellipsis }"
         "#badge { display: inline-block; width: 20px; height: 10px }");
    EXPECT_GE(frame("badge").x, 100.0f);
}

TEST_F(LayoutTest, AutoMarginsCentreAPositionedBox) {
    const std::string css = "#stage { position: relative; width: 300px; height: 200px; border: 10px solid red }"
                            "#stage div, #fixed { position: absolute; inset: 0; margin: auto; width: 100px; height: 40px }"
                            "#stage #capped { width: auto; max-width: 200px }"
                            "#stage #end { margin: 0 20px 0 auto }"
                            "#stage #wide { width: 400px; height: 300px }"
                            "#stage #offset { left: 10%; right: 30px }"
                            "#fixed { position: fixed }";
    load("<div id=\"stage\"><section><div id=\"dialog\"></div><div id=\"capped\"></div><div id=\"end\"></div>"
         "<div id=\"wide\"></div><div id=\"offset\"></div></section></div><div id=\"fixed\"></div>",
         css);
    const Rect stage = frame("stage");
    EXPECT_FLOAT_EQ(frame("dialog").x - stage.x, 110.0f);
    EXPECT_FLOAT_EQ(frame("dialog").y - stage.y, 90.0f);
    EXPECT_FLOAT_EQ(frame("capped").x - stage.x, 60.0f);
    EXPECT_FLOAT_EQ(frame("end").x - stage.x, 190.0f);
    EXPECT_FLOAT_EQ(frame("end").y - stage.y, 10.0f);
    EXPECT_FLOAT_EQ(frame("wide").x - stage.x, 10.0f) << "never past the left edge";
    EXPECT_FLOAT_EQ(frame("wide").y - stage.y, -40.0f);
    EXPECT_FLOAT_EQ(frame("offset").x - stage.x, 10.0f + 30.0f + (300.0f - 60.0f - 100.0f) / 2.0f);
    EXPECT_FLOAT_EQ(frame("fixed").x, 350.0f);
    EXPECT_FLOAT_EQ(frame("fixed").y, 280.0f);

    document_->getElementById("stage")->setAttribute(Atom("style"), "width: 500px");
    relayout();
    EXPECT_FLOAT_EQ(frame("dialog").x - frame("stage").x, 210.0f) << "it follows the size of its container";
}

TEST_F(LayoutTest, BlankTextAppearsWithWhiteSpacePre) {
    load("<div id=\"d\">one<div></div>\n\n\n<div id=\"last\"></div></div>", "#d { line-height: 20px }");
    EXPECT_FLOAT_EQ(frame("last").y, 20.0f);
    document_->getElementById("d")->setAttribute(Atom("style"), "white-space: pre");
    relayout();
    const float shown = frame("last").y;
    EXPECT_GT(shown, 20.0f);
    layoutEngine_->invalidateTree();
    relayout();
    EXPECT_FLOAT_EQ(frame("last").y, shown) << "the same as in a tree built from scratch";
}

TEST_F(LayoutTest, FlexItemsDoNotShrinkBelowTheirContent) {
    load("<div id=\"list\"><div class=\"row\" id=\"first\"><i></i></div><div class=\"row\"><i></i></div>"
         "<div class=\"row\" id=\"last\"><i></i></div></div>",
         "#list { display: flex; flex-direction: column; height: 100px; overflow: auto }"
         "i { display: block; height: 60px }");
    EXPECT_FLOAT_EQ(frame("first").height, 60.0f);
    EXPECT_FLOAT_EQ(frame("last").y, 120.0f);
    EXPECT_FLOAT_EQ(box("list")->scrollHeight(), 180.0f) << "the list scrolls instead";

    const char* row = "<div id=\"line\"><div id=\"a\"><b></b></div><div id=\"b\"></div></div>";
    const std::string css = "#line { display: flex; width: 200px } b { display: block; width: 120px; height: 10px }"
                            "#a { width: 150px } #b { width: 150px }";
    load(row, css);
    EXPECT_FLOAT_EQ(frame("a").width, 120.0f) << "as wide as what is in it";
    EXPECT_FLOAT_EQ(frame("b").width, 80.0f);
    load(row, css + "#a { min-width: 0 }");
    EXPECT_FLOAT_EQ(frame("a").width, 100.0f);
    load(row, css + "#a { overflow: hidden }");
    EXPECT_FLOAT_EQ(frame("a").width, 100.0f);
    load(row, css + "#a { padding: 0 10px; width: 130px }");
    EXPECT_FLOAT_EQ(frame("a").width, 140.0f);
    EXPECT_FLOAT_EQ(frame("b").width, 60.0f);
}

TEST_F(LayoutTest, TheLimitOfAFlexItemFollowsItsContent) {
    load("<div id=\"line\"><div id=\"a\"><div id=\"inner\"></div></div><div id=\"b\"></div></div>",
         "#line { display: flex; width: 200px } #a, #b { width: 200px; height: 10px }");
    EXPECT_FLOAT_EQ(frame("a").width, 100.0f);
    document_->getElementById("inner")->setAttribute(Atom("style"), "width: 170px");
    relayout();
    EXPECT_FLOAT_EQ(frame("a").width, 170.0f);
    document_->getElementById("inner")->setAttribute(Atom("style"), "width: 20px");
    relayout();
    EXPECT_FLOAT_EQ(frame("a").width, 100.0f);
    document_->getElementById("inner")->setAttribute(Atom("style"), "width: 170px");
    document_->getElementById("line")->setAttribute(Atom("style"), "flex-direction: column");
    relayout();
    EXPECT_FLOAT_EQ(frame("a").width, 200.0f);
    document_->getElementById("line")->setAttribute(Atom("style"), "");
    relayout();
    EXPECT_FLOAT_EQ(frame("a").width, 170.0f);
}

TEST_F(LayoutTest, APositionedBoxWithoutInsetsStandsWhereItWouldBeInTheFlow) {
    const std::string css = "#b { position: absolute; width: 20px; height: 10px } p { margin: 0; height: 30px }"
                            "#r { position: relative; margin: 40px; padding: 5px; width: 300px }";
    const auto place = [&](const std::string& html, const std::string& more = {}) {
        load(html, css + more);
        return std::pair(frame("b").x, frame("b").y);
    };
    const auto at = [](float x, float y) { return std::pair(x, y); };
    EXPECT_EQ(place("<p></p><div id='b'></div><p></p>"), at(0, 30));
    EXPECT_EQ(place("<div id='b'></div><p></p>"), at(0, 0));
    EXPECT_EQ(place("<p></p><p></p><div id='b'></div>", "p { margin: 0 0 7px }"), at(0, 74));
    EXPECT_EQ(place("<p></p><div id='b'></div>", "#b { margin: 3px 0 0 4px }"), at(4, 33));
    EXPECT_EQ(place("<p style='position: relative; top: 9px'></p><div id='b'></div>"), at(0, 30));
    EXPECT_EQ(place("<p style='position: absolute'></p><div id='b'></div>"), at(0, 0));
    // One axis at a time.
    EXPECT_EQ(place("<div id='r'><p></p><div id='b'></div></div>", "#b { left: 1px }"), at(41, 75));
    EXPECT_EQ(place("<div id='r'><p></p><div id='b'></div></div>", "#b { right: 0 }"), at(330, 75));
    EXPECT_EQ(place("<div id='r'><p></p><div id='b'></div></div>", "#b { bottom: 0 }"), at(45, 70));
    // The box it is positioned in is further out.
    const std::string nested = "<div id='r'><p></p><div style='margin-left: 50px; padding: 2px'><p></p><div id='b'></div></div></div>";
    EXPECT_EQ(place(nested), at(97, 107));
    EXPECT_EQ(place(nested, "#b { top: 0 }"), at(97, 40));
    EXPECT_EQ(place(nested, "#b { left: 0 }"), at(40, 107));
    EXPECT_EQ(place(nested, "#b { position: fixed }"), at(97, 107));
    EXPECT_EQ(place(nested, "#b { position: fixed; top: 0 }"), at(97, 0));
    // What it reaches counts where it stands.
    load("<div id='s'><p></p><div id='b'></div></div>", css + "#s { height: 35px; overflow: auto; position: relative }");
    EXPECT_FLOAT_EQ(box("s")->scrollHeight(), 40.0f);
    // It moves with what is before it.
    load("<p id='p'></p><div id='b'></div>", css);
    document_->getElementById("p")->setAttribute(Atom("style"), "height: 50px");
    relayout();
    EXPECT_FLOAT_EQ(frame("b").y, 50.0f);
    document_->getElementById("b")->setAttribute(Atom("style"), "top: 2px");
    relayout();
    EXPECT_FLOAT_EQ(frame("b").y, 2.0f);
    document_->getElementById("b")->setAttribute(Atom("style"), "");
    relayout();
    EXPECT_FLOAT_EQ(frame("b").y, 50.0f);
}

TEST_F(LayoutTest, APositionedBoxInAFlexContainerIsAlignedInIt) {
    const std::string css = "#b { position: absolute; width: 20px; height: 10px }"
                            "#r { position: relative; padding: 5px } #f { margin-left: 50px; display: flex; width: 100px; height: 60px }";
    const std::string html = "<div id='r'><div id='f'><i style='width: 30px'></i><div id='b'></div></div></div>";
    const auto place = [&](const std::string& more) {
        load(html, css + more);
        return std::pair(frame("b").x - frame("f").x, frame("b").y - frame("f").y);
    };
    const auto at = [](float x, float y) { return std::pair(x, y); };
    for (const char* around : {"", "#f { position: relative }"}) {
        EXPECT_EQ(place(around), at(0, 0));
        EXPECT_EQ(place(std::string(around) + "#f { justify-content: center; align-items: center }"), at(40, 25)) << around;
        EXPECT_EQ(place(std::string(around) + "#f { justify-content: flex-end } #b { align-self: flex-end }"), at(80, 50));
        EXPECT_EQ(place(std::string(around) + "#f { flex-direction: column; justify-content: flex-end; align-items: center }"),
                  at(40, 50));
    }
}

TEST_F(LayoutTest, APositionedBoxInTextStandsWhereItWasFound) {
    // The span is where the letters before it end, the div on a line of its own below.
    const std::string css = "body { font-size: 20px; line-height: 30px } #b { position: absolute; width: 9px; height: 9px }"
                            "#k { display: inline-block; width: 50px; height: 30px; vertical-align: top }";
    const auto expectPlace = [&](const std::string& html, float x, float y) {
        load(html, css);
        EXPECT_NEAR(frame("b").x, x, 1.0f) << html;
        EXPECT_FLOAT_EQ(frame("b").y, y) << html;
    };
    load("<i id='t'>Text</i>", css);
    const float width = textFrame("t").right();
    expectPlace("<div>Text<span id='b'></span>, more</div>", width, 0.0f);
    expectPlace("<div>Text<div id='b'></div>, more</div>", 0.0f, 30.0f);
    expectPlace("<div>Text<i><span id='b'></span></i></div>", width, 0.0f);
    expectPlace("<div>\n<i id='k'></i><div id='b'></div>\n</div>", 0.0f, 30.0f);
    expectPlace("<div>\n<i id='k'></i><span id='b'></span>\n</div>", 50.0f, 0.0f);
    expectPlace("<div>one<br>Text<span id='b'></span></div>", width, 30.0f);
    expectPlace("<div>one<br><span id='b'></span>two</div>", 0.0f, 30.0f);
    expectPlace("<div>one<br>two<div id='b'></div></div>", 0.0f, 60.0f);
    expectPlace("<div>\n<div id='b'></div>Text</div>", 0.0f, 0.0f);
    expectPlace("<p style='margin: 0'>one</p>\n<div id='b'></div>\n<p style='margin: 0'>two</p>", 0.0f, 30.0f);
    // What it would be without a position decides, and may change.
    load("<div>Text<span id='b'></span></div>", css);
    document_->getElementById("b")->setAttribute(Atom("style"), "display: block");
    relayout();
    EXPECT_FLOAT_EQ(frame("b").y, 30.0f);
    EXPECT_FLOAT_EQ(frame("b").x, 0.0f);
}

TEST_F(LayoutTest, AGridItemThatBecomesFixedLeavesTheAlignmentOfTheGrid) {
    load("<div id='g'><p id='b'></p></div>", "#g { display: grid; padding: 5px } p { margin: 0; width: 10px; height: 10px; align-self: end }");
    document_->getElementById("b")->setAttribute(Atom("style"), "position: fixed; left: 9px");
    relayout();
    EXPECT_EQ(frame("b"), (Rect{9.0f, 5.0f, 10.0f, 10.0f}));
}

// The child with a percentage is #c, and what holds it is #o.
TEST_F(LayoutTest, APercentageOfAHeightThatFollowsFromTheContentIsAuto) {
    const std::string css = "i { display: block; height: 20px } ";
    const auto expectHeights = [&](const std::string& html, float outer, float inner) {
        load(html, css);
        EXPECT_FLOAT_EQ(frame("o").height, outer) << html;
        EXPECT_FLOAT_EQ(frame("c").height, inner) << html;
    };
    for (const char* height : {"height: 50%", "min-height: 50%", "max-height: 10%", "height: calc(50% + 10px)",
                               "min-height: calc(50% - 1px)", "max-height: calc(1% + 1px)"}) {
        const std::string child = "<div id='c' style='" + std::string(height) + "'><i></i></div>";
        const std::string box = "<div id='o'>" + child + "</div>";
        expectHeights(box, 20.0f, 20.0f);
        expectHeights("<div style='height: 300px; overflow: auto'>" + box + "</div>", 20.0f, 20.0f);
        expectHeights("<div id='o' style='height: 50%'>" + child + "</div>", 20.0f, 20.0f);
        expectHeights("<div id='o' style='position: absolute; top: 10px'>" + child + "</div>", 20.0f, 20.0f);
        expectHeights("<div id='o' style='display: flex; flex-direction: column'>" + child + "</div>", 20.0f, 20.0f);
        expectHeights("<div style='display: flex; align-items: center; height: 200px'>" + box + "</div>", 20.0f, 20.0f);
        expectHeights("<div id='o' style='min-height: 100px'>" + child + "</div>", 100.0f, 20.0f);
        expectHeights("<div style='display: grid; align-items: center; height: 200px'>" + box + "</div>", 20.0f, 20.0f);
    }
    load("<div id='o'><img id='c' width='40' height='30' style='display: block; max-height: 1%'></div>", css);
    EXPECT_FLOAT_EQ(frame("c").height, 30.0f);
}

TEST_F(LayoutTest, APercentageOfAGivenHeightCounts) {
    const std::string css = "i { display: block; height: 20px } #c { height: 50% }";
    const std::string child = "<div id='c'><i></i></div>";
    const std::string box = "<div id='o'>" + child + "</div>";
    const auto expectHeights = [&](const std::string& html, float outer) {
        load(html, css);
        EXPECT_FLOAT_EQ(frame("o").height, outer) << html;
        EXPECT_FLOAT_EQ(frame("c").height, outer / 2.0f) << html;
    };
    const auto styled = [&](const std::string& style) { return "<div id='o' style='" + style + "'>" + child + "</div>"; };
    expectHeights(styled("height: 200px"), 200.0f);
    expectHeights("<div style='height: 400px'>" + styled("height: 25%") + "</div>", 100.0f);
    expectHeights("<div style='height: 400px'>" + styled("height: calc(25% + 10px)") + "</div>", 110.0f);
    expectHeights(styled("position: absolute; top: 10px; bottom: 90px"), 500.0f);
    expectHeights(styled("position: absolute; height: 50%"), 300.0f);
    expectHeights(styled("position: fixed; inset: 0"), 600.0f);
    expectHeights(styled("width: 200px; aspect-ratio: 2"), 100.0f);
    expectHeights("<div style='display: flex; height: 200px'>" + box + "</div>", 200.0f);
    expectHeights("<div style='display: flex; flex-direction: column; height: 200px'><i></i>" + styled("flex: 1") + "</div>",
                  180.0f);
    expectHeights("<div style='display: flex; flex-direction: column; height: 200px'>" + styled("flex: 0 0 120px") + "</div>",
                  120.0f);
    expectHeights("<div style='display: grid; height: 200px'>" + box + "</div>", 200.0f);
    expectHeights("<div style='display: grid; grid-template-rows: 90px'>" + box + "</div>", 90.0f);
    // A row in a box that scrolls: its items are as high as the highest one.
    expectHeights("<div style='height: 300px; overflow: auto'><div style='display: flex'><p style='margin: 0; height: 80px'>"
                  "</p>" + box + "</div></div>", 80.0f);
    // The root is as high as the view.
    load("<div id='c'><i></i></div>", css + "body { height: 100% }");
    EXPECT_FLOAT_EQ(frame("c").height, 300.0f);
    load("<div id='c'><i></i></div>", css);
    EXPECT_FLOAT_EQ(frame("c").height, 20.0f) << "body is as high as its content";
}

TEST_F(LayoutTest, AFlexItemWithACalcDoesNotShrinkBelowItsContent) {
    const std::string css = "#f { display: flex; width: 100px; height: 60px } p { margin: 0; width: 80px; height: 20px }"
                            "#rest { width: 300px }";
    const std::string html = "<div id='f'><div id='c'><p></p></div><div id='rest'></div></div>";
    for (const char* style : {"height: 40%", "height: calc(50% - 6px)", "margin-top: calc(10% - 5px)"}) {
        load(html, css);
        document_->getElementById("c")->setAttribute(Atom("style"), style);
        relayout();
        EXPECT_FLOAT_EQ(frame("c").width, 80.0f) << style;
        document_->getElementById("f")->setAttribute(Atom("style"), "height: 160px");
        relayout();
        EXPECT_FLOAT_EQ(frame("c").width, 80.0f) << style << ", with another height around it";
    }
    // In a column that is too low, the height.
    load("<div id='f'><div id='c'><p></p></div><div id='rest'></div></div>",
         "#f { display: flex; flex-direction: column; width: 100px; height: 60px } p { margin: 0; height: 40px }"
         "#rest { height: 300px } #c { width: calc(100% - 10px) }");
    EXPECT_FLOAT_EQ(frame("c").width, 90.0f);
    EXPECT_FLOAT_EQ(frame("c").height, 40.0f);
}

TEST_F(LayoutTest, APercentageFollowsTheHeightOfTheBoxesAroundIt) {
    load("<div id='f'><div id='o'><div id='m'><div id='c'></div></div></div></div>",
         "#m { height: 100% } #c { height: 50%; min-height: 10px }");
    const auto set = [&](const char* id, const char* style) {
        document_->getElementById(id)->setAttribute(Atom("style"), style);
        relayout();
        return frame("c").height;
    };
    EXPECT_FLOAT_EQ(frame("c").height, 10.0f);
    EXPECT_FLOAT_EQ(set("o", "height: 200px"), 100.0f);
    EXPECT_FLOAT_EQ(set("o", "min-height: 200px"), 10.0f);
    EXPECT_FLOAT_EQ(set("f", "display: flex; height: 300px"), 150.0f);
    EXPECT_FLOAT_EQ(set("f", "display: flex; height: 300px; align-items: flex-end"), 10.0f);
    EXPECT_FLOAT_EQ(set("f", "display: flex; height: 80px"), 100.0f) << "#o has its min-height";
    EXPECT_FLOAT_EQ(set("m", "height: auto"), 10.0f);
    EXPECT_FLOAT_EQ(set("m", ""), 100.0f);
    EXPECT_FLOAT_EQ(set("f", ""), 10.0f);
}

TEST_F(LayoutTest, AWidthLimitInPerCentIsAShareOfTheRow) {
    const std::string css = "p { margin: 0; width: 80px; height: 20px } #f { display: flex; width: 600px }";
    const auto widthOf = [&](const std::string& item, const std::string& row = "", const std::string& inside = "<p></p>") {
        load("<div id='f' style='" + row + "'><div id='c' style='" + item + "'>" + inside + "</div><div id='d'></div></div>", css);
        return frame("c").width;
    };
    EXPECT_FLOAT_EQ(widthOf("min-width: 50%"), 300.0f);
    EXPECT_FLOAT_EQ(frame("d").x, 300.0f);
    EXPECT_FLOAT_EQ(widthOf("min-width: calc(50% - 10px)"), 290.0f);
    EXPECT_FLOAT_EQ(widthOf("min-width: 50%; padding: 0 10px"), 320.0f);
    EXPECT_FLOAT_EQ(widthOf("min-width: 50%", "padding: 0 50px"), 300.0f);
    EXPECT_FLOAT_EQ(widthOf("max-width: 50%; width: 500px"), 300.0f);
    EXPECT_FLOAT_EQ(widthOf("max-width: 25%; flex: 1"), 150.0f);
    // The content does not keep an item from getting as narrow as its maximum.
    load("<div id='f'><div id='c' style='max-width: 10%'><p></p></div><div style='width: 900px'></div></div>", css);
    EXPECT_FLOAT_EQ(frame("c").width, 60.0f);
    // Two halves are in one line, also of a width between two pixels.
    load("<div style='width: 333.7px'><div id='f' style='flex-wrap: wrap; width: auto'><div id='c' style='min-width: 50%'><p></p>"
         "</div><div id='d' style='min-width: 50%'><p></p></div></div></div>", css);
    EXPECT_FLOAT_EQ(frame("d").y, 0.0f);
    // The width of the row comes from around it in all of these.
    const std::string row = "<div id='f' style='width: auto'><div id='c' style='min-width: 50%'><p></p></div></div>";
    const auto within = [&](const std::string& html) {
        load(html, css);
        return frame("c").width;
    };
    EXPECT_FLOAT_EQ(within("<div style='width: 400px'>" + row + "</div>"), 200.0f);
    EXPECT_FLOAT_EQ(within("<div style='position: fixed; left: 0; right: 100px'>" + row + "</div>"), 350.0f);
    EXPECT_FLOAT_EQ(within("<div style='display: flex; width: 600px'><div style='flex: 1'>" + row +
                           "</div><div style='flex: 1'></div></div>"), 150.0f);
    EXPECT_FLOAT_EQ(within("<div style='display: flex; width: 600px'><div style='width: 100px'></div>"
                           "<div style='flex-grow: 1'>" + row + "</div></div>"), 250.0f);
    EXPECT_FLOAT_EQ(within("<div style='display: grid; width: 600px; grid-template-columns: 1fr 1fr'>" + row + "</div>"), 150.0f);
}

TEST_F(LayoutTest, AHeightLimitInPerCentIsAShareOfTheParent) {
    // What follows makes the box around #o another size than #o.
    const std::string css = "p { margin: 0; height: 20px } #rest { height: 100px }";
    const auto heightIn = [&](const std::string& outer, const std::string& style = "min-height: 50%") {
        load("<div id='o' style='" + outer + "'><div id='c' style='" + style + "'><p></p></div></div><div id='rest'></div>", css);
        return frame("c").height;
    };
    EXPECT_FLOAT_EQ(heightIn("height: 200px"), 100.0f);
    EXPECT_FLOAT_EQ(heightIn("height: 200px; padding: 30px 0"), 100.0f);
    EXPECT_FLOAT_EQ(heightIn("height: 200px", "min-height: calc(50% + 5px)"), 105.0f);
    EXPECT_FLOAT_EQ(heightIn("height: 200px", "max-height: 25%; height: 180px"), 50.0f);
    EXPECT_FLOAT_EQ(heightIn("height: 200px; display: flex; flex-direction: column"), 100.0f);
    EXPECT_FLOAT_EQ(heightIn("height: 200px; position: absolute"), 100.0f);
    EXPECT_FLOAT_EQ(heightIn("top: 100px; bottom: 100px; position: absolute"), 200.0f);
    EXPECT_FLOAT_EQ(heightIn(""), 20.0f);
}

TEST_F(LayoutTest, AMinimumInPerCentDoesNotMakeAParentWider) {
    const std::string css = "p { margin: 0; width: 80px; height: 20px }";
    const std::string item = "<div id='c' style='min-width: 50%'><p></p></div>";
    for (const char* style : {"position: absolute", "position: absolute; display: flex", "display: inline-flex"}) {
        load("<div id='o' style='" + std::string(style) + "'>" + item + "</div>", css);
        EXPECT_FLOAT_EQ(frame("o").width, 80.0f) << style;
        EXPECT_FLOAT_EQ(frame("c").width, 80.0f) << style;
    }
}

TEST_F(LayoutTest, ALimitInPerCentFollowsTheParent) {
    load("<div id='f'><div id='o'><div id='c'><p></p></div></div><div id='rest'></div></div>",
         "p { margin: 0; width: 10px; height: 10px } #f { width: 600px } #o { display: flex; height: 100px }"
         "#c { min-width: 50% } #rest { height: 50px }");
    const auto set = [&](const char* id, const char* style) {
        document_->getElementById(id)->setAttribute(Atom("style"), style);
        relayout();
        return id[0] == 'c' ? frame("c").height : frame("c").width;
    };
    EXPECT_FLOAT_EQ(frame("c").width, 300.0f);
    EXPECT_FLOAT_EQ(set("f", "width: 200px"), 100.0f);
    EXPECT_FLOAT_EQ(set("f", "position: absolute; width: auto"), 10.0f);
    EXPECT_FLOAT_EQ(set("f", "display: flex"), 10.0f) << "#o is an item as wide as its content";
    EXPECT_FLOAT_EQ(set("o", "flex: 1; padding: 0 50px"), 250.0f);
    EXPECT_FLOAT_EQ(set("f", "width: 300px"), 100.0f);
    EXPECT_FLOAT_EQ(set("o", "display: block"), 300.0f) << "in a block it is as wide as the block";
    EXPECT_FLOAT_EQ(set("c", "min-height: 50%"), 50.0f);
    EXPECT_FLOAT_EQ(set("c", "min-height: 100%"), 100.0f);
}

TEST_F(LayoutTest, FlexOneInAColumnWithoutAHeightIsAsHighAsItsContent) {
    // The heights are those of a browser.
    const std::string css = "p { margin: 0; width: 80px; height: 20px } #o { display: flex; flex-direction: column }";
    const auto heights = [&](const std::string& column, const std::string& item, const std::string& inside = "<p></p>") {
        load("<div id='o' style='" + column + "'><p style='flex: none'></p><div id='c' style='" + item + "'>" + inside + "</div></div>", css);
        return std::vector<float>{frame("o").height, frame("c").height};
    };
    using Sizes = std::vector<float>;
    for (const char* item : {"flex: 1", "flex: 1; min-height: 0", "flex: 1; overflow: hidden", "flex: 1; overflow: auto",
                             "flex: 1; height: 50px", "flex-basis: 50%", "flex-basis: calc(50% + 10px)", "flex: 1 1 0px"}) {
        EXPECT_EQ(heights("", item), (Sizes{40.0f, 20.0f})) << item;
    }
    // A length is one, and the content makes more of it where it may not stick out.
    EXPECT_EQ(heights("", "flex-basis: 70px"), (Sizes{90.0f, 70.0f}));
    EXPECT_EQ(heights("", "flex-basis: 5px"), (Sizes{40.0f, 20.0f}));
    EXPECT_EQ(heights("", "flex: 1 1 0px; overflow: hidden"), (Sizes{20.0f, 0.0f}));
    EXPECT_EQ(heights("", "flex: 1 1 0px; min-height: 0"), (Sizes{20.0f, 0.0f}));
    // Limits of the column: a window that is as high as its content up to a maximum, and
    // a page with a footer at the bottom of the view that may be longer than the view.
    const std::string tall = "<div style='height: 500px'></div>";
    EXPECT_EQ(heights("max-height: 200px", "flex: 1; overflow: auto", tall), (Sizes{200.0f, 180.0f}));
    EXPECT_EQ(heights("max-height: 200px", "flex: 1", tall), (Sizes{200.0f, 500.0f}));
    EXPECT_EQ(heights("min-height: 300px", "flex: 1"), (Sizes{300.0f, 280.0f}));
    EXPECT_EQ(heights("min-height: 300px", "flex: 1", tall), (Sizes{520.0f, 500.0f}));
    // With a height there are shares of it, whatever is inside.
    EXPECT_EQ(heights("height: 100px", "flex: 1; min-height: 0", tall), (Sizes{100.0f, 80.0f}));
    // One in another, and one in a column that shrinks to the height it has.
    EXPECT_EQ(heights("", "flex: 1; display: flex; flex-direction: column", "<div style='flex: 1'><p></p></div>"),
              (Sizes{40.0f, 20.0f}));
    load("<div style='display: flex; flex-direction: column; height: 300px'><div id='o' style='overflow: hidden'>"
         "<div id='c' style='flex: 1'><p></p></div></div></div>", css);
    EXPECT_FLOAT_EQ(frame("o").height, 20.0f);
}

TEST_F(LayoutTest, FlexOneInARowAsWideAsItsContentLeavesRoomForIt) {
    const std::string css = "p { margin: 0; width: 80px; height: 20px } #d p { width: 10px }";
    for (const char* row : {"position: absolute; display: flex", "display: inline-flex"}) {
        for (const char* item : {"flex: 1", "flex: 1 1 0px", "flex-basis: 50%"}) {
            const std::string style = std::string("' style='") + item + "'>";
            load("<div id='o' style='" + std::string(row) + "'><div id='c" + style + "<p></p></div><div id='d" + style +
                 "<p></p></div></div>", css);
            EXPECT_FLOAT_EQ(frame("o").width, 90.0f) << row << ", " << item;
            EXPECT_FLOAT_EQ(frame("c").width, 80.0f) << row << ", " << item;
        }
    }
}

TEST_F(LayoutTest, FlexOneFollowsTheHeightOfTheBoxesAround) {
    load("<div id='f'><div id='o'><div id='c'><p></p></div><p></p></div></div>",
         "p { margin: 0; height: 20px } #o { display: flex; flex-direction: column } #c { flex: 1 }");
    const auto set = [&](const char* id, const char* style) {
        document_->getElementById(id)->setAttribute(Atom("style"), style);
        relayout();
        return frame("c").height;
    };
    EXPECT_FLOAT_EQ(frame("c").height, 20.0f);
    EXPECT_FLOAT_EQ(set("o", "height: 100px"), 80.0f);
    EXPECT_FLOAT_EQ(set("o", "height: 100%"), 20.0f);
    EXPECT_FLOAT_EQ(set("f", "height: 10px"), 0.0f);
    EXPECT_FLOAT_EQ(set("f", "height: 200px"), 180.0f);
    EXPECT_FLOAT_EQ(set("f", ""), 20.0f);
}

TEST_F(LayoutTest, AlignSelfCountsInAFlexContainerOnly) {
    const std::string css = "p { margin: 0; width: 80px; height: 20px } #o { width: 400px; height: 100px }";
    const auto placed = [&](const std::string& container, const std::string& item) {
        load("<div id='o' style='" + container + "'><div id='c' style='" + item + "'><p></p></div></div>", css);
        const Rect found = frame("c");
        return std::vector<float>{found.x, found.y, found.width, found.height};
    };
    using Place = std::vector<float>;
    for (const char* align : {"flex-start", "flex-end", "center", "stretch"}) {
        const std::string self = std::string("align-self: ") + align;
        EXPECT_EQ(placed("", self), (Place{0.0f, 0.0f, 400.0f, 20.0f})) << align;
        EXPECT_EQ(placed("", self + "; width: 50px"), (Place{0.0f, 0.0f, 50.0f, 20.0f})) << align;
        EXPECT_EQ(placed("", self + "; display: inline-block"), (Place{0.0f, 0.0f, 80.0f, 20.0f})) << align;
        for (const char* container : {"", "display: flex"}) {
            EXPECT_EQ(placed(container, self + "; position: fixed; left: 7px; top: 5px"), (Place{7.0f, 5.0f, 80.0f, 20.0f}))
                << align << " " << container;
        }
    }
    EXPECT_EQ(placed("display: flex", "align-self: flex-end"), (Place{0.0f, 80.0f, 80.0f, 20.0f}));
    EXPECT_EQ(placed("display: grid", "align-self: end"), (Place{0.0f, 80.0f, 400.0f, 20.0f}));
    // It counts again when the box around becomes a flex container.
    placed("", "align-self: center");
    document_->getElementById("o")->setAttribute(Atom("style"), "display: flex");
    relayout();
    EXPECT_FLOAT_EQ(frame("c").y, 40.0f);
}

TEST_F(LayoutTest, AnAutoMarginInABlockTakesWhatTheWidthLeaves) {
    expectPlaces({
        {"", "margin: 0 auto", {0, 0, 400, 20}},
        {"", "margin: auto", {0, 0, 400, 20}},
        {"", "margin: auto; width: 100px", {150, 0, 100, 20}},
        {"", "margin-top: auto; width: 100px; height: 40px", {0, 0, 100, 40}},
        {"", "margin: 0 20px 0 auto; width: 100px", {280, 0, 100, 20}},
        {"", "margin: 0 auto; max-width: 300px", {50, 0, 300, 20}},
        {"", "margin: 0 auto; max-width: 50%", {100, 0, 200, 20}},
        {"", "margin: 0 auto; max-width: 300px; padding: 0 10px; border: 1px solid", {39, 0, 322, 22}},
        {"", "margin: 0 auto; max-width: 300px; padding: 0 10px; box-sizing: border-box", {50, 0, 300, 20}},
        {"", "margin: 0 5% 0 auto; max-width: 100px", {280, 0, 100, 20}},
        {"", "margin: 0 auto; max-width: 300px; min-width: 350px", {25, 0, 350, 20}},
        {"", "margin: 0 auto; max-width: 900px", {0, 0, 400, 20}},
        {"", "margin: 0 auto; display: flex", {0, 0, 400, 20}},
        {"", "margin: 0 auto; display: grid; max-width: 200px", {100, 0, 200, 20}},
        {"", "margin: 0 auto; width: 500px", {0, 0, 500, 20}},
        {"", "margin: 0 auto; height: 20px; aspect-ratio: 2", {180, 0, 40, 20}, ""},
        {"", "margin: 0 auto; display: inline-block", {0, 0, 80, 20}},
        {"display: flex; flex-direction: column", "margin: 0 auto", {160, 0, 80, 20}},
        {"display: flex", "margin: auto", {160, 40, 80, 20}},
        {"position: absolute; width: auto", "margin: 0 auto; max-width: 300px", {0, 0, 80, 20}},
    });
}

TEST_F(LayoutTest, AutoMarginsCentreAGridItemInBothDirections) {
    expectPlaces({
        {"display: grid", "margin: auto", {160, 40, 80, 20}},
        {"display: grid", "margin: auto; height: 50px", {160, 25, 80, 50}},
        {"display: grid", "margin-top: auto", {0, 80, 400, 20}},
        {"display: grid", "margin-bottom: auto; width: 30px", {0, 0, 30, 20}},
        {"display: grid; grid-template-rows: 30px 1fr", "margin: auto 0", {0, 5, 400, 20}},
    });
}

TEST_F(LayoutTest, AButtonInABlockIsAsWideAsItsContent) {
    expectPlaces(
        {
            {"", "display: block", {0, 0, 80, 20}},
            {"", "display: flex", {0, 0, 80, 20}},
            {"", "display: block; margin: 0 auto", {160, 0, 80, 20}},
            {"", "display: block; width: 100%", {0, 0, 400, 20}},
            {"display: flex; flex-direction: column", "display: block", {0, 0, 400, 20}},
            {"display: grid", "display: block", {0, 0, 400, 100}},
        },
        "button");
}

TEST_F(LayoutTest, FitContentIsAsLargeAsTheContent) {
    expectPlaces({
        {"", "width: fit-content", {0, 0, 80, 20}},
        {"", "width: fit-content; margin: 0 auto", {160, 0, 80, 20}},
        {"", "width: fit-content; margin-left: auto", {320, 0, 80, 20}},
        {"", "width: fit-content; max-width: 30px", {0, 0, 30, 20}},
        {"", "width: fit-content; min-width: 150px", {0, 0, 150, 20}},
        {"", "width: fit-content; padding: 0 10px", {0, 0, 100, 20}},
        {"", "width: fit-content; display: flex", {0, 0, 160, 20}, "<p></p><p></p>"},
        {"", "width: fit-content; display: grid; grid-template-columns: 30px 40px", {0, 0, 70, 20}},
        {"", "width: fit-content", {0, 0, 80, 25}, "<div style='width: 50%; height: 5px'></div><p></p>"},
        {"", "height: fit-content", {0, 0, 400, 20}},
        {"width: 60px", "width: fit-content", {0, 0, 0, 5}, "<div style='height: 5px'></div>"},
        {"display: flex", "height: fit-content", {0, 0, 80, 20}},
        {"display: flex", "width: fit-content", {0, 0, 80, 100}},
        {"display: flex; align-items: center", "height: fit-content", {0, 40, 80, 20}},
        {"display: flex", "width: fit-content; flex: 1", {0, 0, 400, 100}},
        {"display: flex; flex-direction: column", "width: fit-content", {0, 0, 80, 20}},
        {"display: flex; flex-direction: column", "width: fit-content; align-self: flex-end", {320, 0, 80, 20}},
        {"display: flex; flex-direction: column", "height: fit-content; flex: 1", {0, 0, 400, 100}},
        {"display: grid", "width: fit-content", {0, 0, 80, 100}},
        {"display: grid", "height: fit-content", {0, 0, 400, 20}},
        {"display: grid; place-items: center", "width: fit-content; height: fit-content", {160, 40, 80, 20}},
        {"width: 60px", "width: fit-content", {0, 0, 80, 20}},
    });
    // To Yoga it is `auto`, but it is another value.
    load("<div id='c'><p></p></div>", "p { margin: 0; width: 80px; height: 20px }");
    EXPECT_FLOAT_EQ(frame("c").width, 800.0f);
    for (const auto& [style, width] : {std::pair{"width: fit-content", 80.0f}, std::pair{"width: auto", 800.0f}}) {
        document_->getElementById("c")->setAttribute(Atom("style"), style);
        relayout();
        EXPECT_FLOAT_EQ(frame("c").width, width) << style;
    }
}

TEST_F(LayoutTest, FitContentBetweenTwoInsetsDoesNotStretch) {
    // What wraps ends at the right inset, what cannot get narrower goes past it.
    expectPlaces({
        {"position: relative", "position: absolute; inset: 0; width: fit-content", {0, 0, 80, 100}},
        {"position: relative", "position: absolute; inset: 0; height: fit-content", {0, 0, 400, 20}},
        {"position: relative",
         "position: absolute; inset: 0; width: fit-content; height: fit-content; margin: auto",
         {160, 40, 80, 20}},
        {"position: relative",
         "position: absolute; inset: 10px 20px; width: fit-content; height: fit-content; margin-left: auto",
         {300, 10, 80, 20}},
        {"position: relative",
         "position: absolute; right: 5px; bottom: 5px; width: fit-content; height: fit-content",
         {315, 75, 80, 20}},
        {"position: relative",
         "position: absolute; inset: 0; height: fit-content",
         {0, 0, 400, 20},
         "<div style='height: 50%'><p></p></div>"},
        {"position: relative",
         "position: absolute; left: 100px; right: 40px; width: fit-content; height: fit-content",
         {100, 0, 300, 20},
         "<p style='width: 300px'></p>"},
        {"position: relative",
         "position: absolute; left: 25%; right: 10px; margin: auto; width: fit-content; height: fit-content; padding: "
         "0 5px",
         {100, 0, 510, 20},
         "<p style='width: 500px'></p>"},
        {"position: relative",
         "position: absolute; left: 100px; right: 40px; width: fit-content; max-width: 50px; height: fit-content",
         {100, 0, 50, 20}},
        {"position: relative",
         "position: absolute; left: 100px; right: 40px; margin: auto 10px; width: fit-content; height: fit-content; "
         "padding: 0 5px",
         {110, 0, 240, 60},
         "<div style='display: flex; flex-wrap: wrap'><p></p><p></p><p></p><p></p><p></p><p></p></div>"},
        {"position: relative",
         "position: absolute; left: 25%; right: calc(10% + 20px); margin: auto; width: fit-content; height: "
         "fit-content",
         {140, 0, 160, 20},
         "<div style='display: flex; flex-wrap: wrap'><p></p><p></p></div>"},
    });
}

TEST_F(LayoutTest, AGridRowIsAsHighAsAnItemWithACalcNeeds) {
    // The first size of the item is made of the view, before the grid has its columns.
    const std::string css = "p { margin: 0; height: 20px } #g { display: grid; grid-template-columns: 200px 100px }";
    load("<div id='g'><div id='c' style='padding-top: calc(10% + 1px)'><p></p></div><div id='d'></div></div>", css);
    EXPECT_FLOAT_EQ(frame("g").height, 41.0f);
    EXPECT_FLOAT_EQ(frame("d").height, 41.0f);

    // The same column, and another box inside the item with a calc() of the item.
    load("<div id='g'><div id='c'><div style='padding-top: calc(10% + 1px)'><p></p></div></div><div id='d'></div></div>",
         css);
    EXPECT_FLOAT_EQ(frame("g").height, 41.0f);
    document_->getElementById("c")->setAttribute(Atom("style"), "width: 100px");
    relayout();
    EXPECT_FLOAT_EQ(frame("g").height, 31.0f);
}

TEST_F(LayoutTest, FlexOneMeansEqualShares) {
    load("<div id=\"line\"><div id=\"a\"><div style=\"width: 80px\"></div></div><div id=\"b\"></div></div>",
         "#line { display: flex; width: 200px } #a, #b { flex: 1; height: 10px }");
    EXPECT_FLOAT_EQ(frame("a").width, 100.0f);
    EXPECT_FLOAT_EQ(frame("b").width, 100.0f);
}

TEST_F(LayoutTest, ANestedRowAsksForTheSumOfItsParts) {
    load("<div id=\"line\"><div id=\"a\"><i></i><i></i><i></i></div><div id=\"b\"></div></div>",
         "#line, #a { display: flex } #line { width: 100px } #a { gap: 5px } i { width: 20px; margin: 0 1px; height: 5px }"
         "#b { width: 300px }");
    EXPECT_FLOAT_EQ(frame("a").width, 76.0f);
}

TEST_F(LayoutTest, AWordIsNotBrokenToFitABox) {
    const std::string css = "#anchor { position: relative; width: 10px; height: 10px }"
                            "#tip { position: absolute; left: 100% } #free, #tip { font-size: 20px }"
                            "#free { position: absolute; top: 100px; white-space: nowrap }";
    load("<div id=\"anchor\"><div id=\"tip\">Ammunition</div></div><div id=\"free\">Ammunition</div>", css);
    EXPECT_NEAR(frame("tip").width, frame("free").width, 1.0f);
    load("<div id=\"anchor\"><div id=\"tip\">of Ammunition</div></div><div id=\"free\">Ammunition</div>", css);
    EXPECT_NEAR(frame("tip").width, frame("free").width, 1.0f) << "one word a line";
    load("<div id=\"anchor\"><div id=\"tip\" style=\"white-space: nowrap\">of Ammunition</div></div>"
         "<div id=\"free\">of Ammunition</div>", css);
    EXPECT_NEAR(frame("tip").width, frame("free").width, 1.0f);
}

// --- where text is ------------------------------------------------------------
// The fonts differ from machine to machine, so these compare one text to another
// or to the box it is in.

TEST_F(LayoutTest, TextIsInTheMiddleOfItsLine) {
    for (const char* height : {"20px", "60px", "90px", "4"}) {
        load("<div id='d'><i id='t'>Text</i></div>",
             std::string("#d { font-size: 20px; line-height: ") + height + " }");
        const Rect text = textFrame("t");
        EXPECT_NEAR(text.y + text.height / 2.0f, frame("d").height / 2.0f, 1.0f) << height;
    }
}

TEST_F(LayoutTest, ALineIsAtLeastAsHighAsTheLineHeightOfItsBlock) {
    const std::string css = "div { font-size: 40px; line-height: 70px } i { font-size: 10px; line-height: 12px }";
    load("<div id='alone'><i id='a'>x</i></div><div id='mixed'>X<i id='b'>x</i></div>", css);
    EXPECT_FLOAT_EQ(frame("alone").height, 70.0f);
    EXPECT_FLOAT_EQ(frame("mixed").height, 70.0f);
    EXPECT_FLOAT_EQ(textFrame("a").y - frame("alone").y, textFrame("b").y - frame("mixed").y);
    // A taller element makes room on either side of its own text.
    load("<div id='d'>X<i id='t'>x</i></div>", "div { font-size: 10px; line-height: 12px } i { line-height: 50px }");
    EXPECT_FLOAT_EQ(frame("d").height, 50.0f);
}

TEST_F(LayoutTest, FractionsOfALineAddUp) {
    load("<div id='d'>1<br>2<br>3<br>4<br>5<br>6<br>7<br>8<br>9<br><i id='last'>10</i></div>"
         "<div><i id='first'>1</i></div>",
         "div { font-size: 15px; line-height: 1.5 }");
    EXPECT_FLOAT_EQ(frame("d").height, 225.0f);
    EXPECT_FLOAT_EQ(textFrame("last").y - 9.0f * 22.5f, textFrame("first").y - 225.0f);
}

TEST_F(LayoutTest, TopAndBottomAreThoseOfTheLine) {
    load("<div>X<b id='top'></b><b id='bottom'></b></div>",
         "div { font-size: 20px; line-height: 60px } b { display: inline-block; width: 10px; height: 10px }"
         "#top { vertical-align: top } #bottom { vertical-align: bottom }");
    EXPECT_FLOAT_EQ(frame("top").y, 0.0f);
    EXPECT_FLOAT_EQ(frame("bottom").bottom(), 60.0f);
}

TEST_F(LayoutTest, FontsAreMeasuredInDevicePixels) {
    load("<div><i id='t'>Text</i></div>", "div { font-size: 13px; line-height: 2 }");
    for (const float ratio : {1.0f, 1.25f, 1.5f, 2.0f}) {
        layoutEngine_->layout(800.0f, 600.0f, ratio);
        const float top = textFrame("t").y * ratio;
        const float height = textFrame("t").height * ratio;
        EXPECT_NEAR(top, std::round(top), 1.0e-3f) << ratio;
        EXPECT_NEAR(height, std::round(height), 1.0e-3f) << ratio;
    }
}

TEST_F(LayoutTest, WidthsOfTextInARowAddUp) {
    // Digits are all as wide, and nothing moves them closer to each other.
    std::string row = "<div id='row'>";
    for (int i = 0; i < 20; ++i) {
        row += "<span><i id='s" + std::to_string(i) + "'>0000</i></span>";
    }
    load(row + "</div><div><i id='long'>" + std::string(76, '0') + "</i></div>",
         "#row { display: flex } div { font-size: 13px; white-space: nowrap }");
    EXPECT_NEAR(textFrame("s19").x, textFrame("long").width, 0.5f);
}

TEST_F(LayoutTest, LetterSpacingFollowsTheLetter) {
    load("<div id='left'><i id='a'>WW</i></div><div id='right'><i id='b'>WW</i></div>",
         "div { font-size: 20px; letter-spacing: 30px; width: 400px } #right { text-align: right }");
    EXPECT_NEAR(textFrame("a").x, 0.0f, 0.05f);
    EXPECT_NEAR(textFrame("b").right(), 400.0f, 0.05f);
}

TEST_F(LayoutTest, TextOfARowSharesABaseline) {
    const std::string html = "<div id='out'><div id='row'><div id='box'><div id='inner'><i id='deep'>x</i></div></div>"
                             "<span id='side'><i id='flat'>x</i></span></div></div>";
    const std::string css = "#row { display: flex; align-items: baseline }"
                            "div, span { font-size: 20px; line-height: 24px } #box { padding-top: 30px }";
    for (const char* container : {"", "#row { flex-wrap: wrap }", "#out { display: flex }",
                                  "#out { display: flex; flex-direction: column; align-items: center }"}) {
        load(html, css + container);
        EXPECT_FLOAT_EQ(textFrame("deep").y, textFrame("flat").y) << container;
        EXPECT_FLOAT_EQ(frame("row").height, 54.0f) << container;

        // A change leaves no trace of where things were before.
        const auto change = [&](const char* id, const char* style, float height) {
            document_->getElementById(id)->setAttribute(Atom("style"), style);
            relayout();
            EXPECT_FLOAT_EQ(textFrame("deep").y, textFrame("flat").y) << container << " / " << style;
            EXPECT_FLOAT_EQ(frame("row").height, height) << container << " / " << style;
            EXPECT_FLOAT_EQ(frame("row").y, 0.0f) << container << " / " << style;
        };
        change("box", "padding-top: 7px", 31.0f);
        change("box", "padding-top: 50px", 74.0f);
        change("box", "padding-top: 0", 24.0f);
        change("side", "padding-top: 20px", 44.0f);
        change("inner", "margin-top: 40px", 64.0f);
    }
}

TEST_F(LayoutTest, ARowFindsTheBaselineOfTheRowsInIt) {
    const std::string css = ".r { display: flex; align-items: baseline } span, b { font-size: 20px; line-height: 24px }"
                            "b { font-weight: normal; padding: 11px }";
    load("<div class='r'><div class='r'><div class='r'><span><i id='a'>x</i></span><b><i id='b'>x</i></b></div>"
         "<b><i id='c'>x</i></b></div><span><i id='d'>x</i></span></div>", css);
    for (const char* id : {"a", "b", "c", "d"}) {
        EXPECT_FLOAT_EQ(textFrame(id).y, textFrame("a").y) << id;
    }
    // What is not aligned to the baseline takes no part in it.
    load("<div id='row' class='r'><span><i>x</i></span><u id='tall'></u></div>",
         css + "#tall { align-self: flex-end; width: 5px; height: 40px }");
    EXPECT_FLOAT_EQ(frame("row").height, 40.0f);
}

TEST_F(LayoutTest, ABoxInTextIsKeptWhenItsNeighboursChange) {
    load("<div id='line'>tags: <b id='a'></b> <span><b id='b'></b></span> <b id='c'></b></div>",
         "#line { font-size: 10px; line-height: 20px } b { display: inline-block; width: 30px; height: 10px }");
    dom::Element& line = *document_->getElementById("line");
    dom::Element& a = *document_->getElementById("a");
    dom::Element& c = *document_->getElementById("c");
    const LayoutBox* const before[] = {box("a"), box("b"), box("c")};
    const float x = frame("a").x;
    RefPtr<dom::Element> added = document_->createElement("b");
    added->setAttribute(Atom("id"), "new");
    line.insertBefore(*added, &a);
    relayout();
    EXPECT_EQ(box("a"), before[0]);
    EXPECT_EQ(box("b"), before[1]) << "also inside an inline element";
    EXPECT_EQ(box("c"), before[2]);
    EXPECT_FLOAT_EQ(frame("new").x, x);
    EXPECT_FLOAT_EQ(frame("a").x, x + 30.0f);

    line.insertBefore(c, added.get());
    a.setAttribute(Atom("style"), "width: 50px");
    relayout();
    EXPECT_EQ(box("a"), before[0]);
    EXPECT_EQ(box("c"), before[2]);
    EXPECT_FLOAT_EQ(frame("c").x, x);
    EXPECT_FLOAT_EQ(frame("a").width, 50.0f);

    // One that is no longer part of the text gets another box.
    a.setAttribute(Atom("style"), "display: block; width: 50px");
    c.setAttribute(Atom("style"), "position: absolute; left: 7px; top: 3px");
    relayout();
    EXPECT_FLOAT_EQ(frame("a").x, 0.0f);
    EXPECT_FLOAT_EQ(frame("a").width, 50.0f);
    EXPECT_FLOAT_EQ(frame("c").x, 7.0f);
    EXPECT_EQ(box("b"), before[1]);
    line.removeChild(*added);
    line.removeChild(a);
    relayout();
    EXPECT_LT(frame("b").y, 20.0f) << "on the first line again";
}

TEST_F(LayoutTest, AnInlineBlockStandsOnItsLastLine) {
    const std::string css = "div { font-size: 20px; line-height: 24px } b { display: inline-block }";
    load("<div><i id='out'>x</i><b id='block'>one<br><i id='in'>two</i></b></div>", css);
    EXPECT_FLOAT_EQ(textFrame("in").y, textFrame("out").y);
    load("<div>x<b id='block' style='overflow: hidden'>one<br>two</b><u id='empty'></u></div>",
         css + "u { display: inline-block; width: 5px; height: 5px }");
    EXPECT_FLOAT_EQ(frame("block").bottom(), frame("empty").bottom()) << "one that clips stands on its edge";
}

TEST_F(LayoutTest, AButtonCentresItsText) {
    const std::string css = "button, input { font-size: 20px; line-height: 24px; padding: 0; border: 0 }";
    load("<button id='b' style='height: 100px'><i id='t'>x</i></button>", css);
    EXPECT_NEAR(textFrame("t").y + textFrame("t").height / 2.0f, frame("b").y + 50.0f, 1.0f);
    load("<button id='b' style='height: 10px; line-height: 40px'><i id='t'>one<br>two<br>three</i></button>", css);
    EXPECT_GE(textFrame("t").y, frame("b").y) << "what does not fit starts at the top";
}

TEST_F(LayoutTest, AFlexBasisInPerCentFollowsItsContainer) {
    const std::string items = "<b id='a' style='flex: 0 0 50%'></b><b id='b' style='flex: 0 0 10px; padding: 0 10%'></b>";
    load("<div>" + items + "</div>", "div { display: flex } b { height: 10px; box-sizing: content-box }", 400.0f);
    EXPECT_FLOAT_EQ(frame("a").width, 200.0f);
    EXPECT_FLOAT_EQ(frame("b").width, 90.0f);
    // Nothing in the page has changed, only the window.
    relayout(600.0f);
    EXPECT_FLOAT_EQ(frame("a").width, 300.0f);
    EXPECT_FLOAT_EQ(frame("b").width, 130.0f);
}

TEST_F(LayoutTest, APositionedInlineElementIsAContainingBlock) {
    const std::string css =
        "#o { width: 400px; font-size: 20px; line-height: 30px } #s { position: relative; padding: 0 30px; "
        "border-left: 10px solid } b { position: absolute }";
    load("<div id='o'><i style='display:inline-block;width:50px'></i><span id='s'><u "
         "style='display:inline-block;width:40px;"
         "height:10px'></u><b id='b' style='left:0;top:0;right:0;bottom:0'></b></span></div>",
         css);
    EXPECT_EQ(textFrame("s").width, 110.0f);
    EXPECT_EQ(frame("b").x, 60.0f) << "without the border";
    EXPECT_EQ(frame("b").width, 100.0f);

    const auto place = [&](const std::string& style) {
        document_->getElementById("b")->setAttribute(Atom("style"), style);
        relayout();
        return frame("b");
    };
    EXPECT_EQ(place("right: -5px; width: 10px; height: 4px").x, 155.0f);
    EXPECT_EQ(place("left: 50%; width: 25%; height: 4px"), (Rect{110.0f, frame("b").y, 25.0f, 4.0f}));
    EXPECT_EQ(place("left: calc(100% - 10px); width: 10px; height: 4px").x, 150.0f);
    EXPECT_EQ(place("left: 0; right: 0; margin: 0 auto; width: 20px; height: 4px").x, 100.0f);
    EXPECT_EQ(place("width: 20px; height: 4px").x, 130.0f) << "after what comes before it";

    // The box around counts for one in an element that is not positioned itself.
    document_->getElementById("o")->setAttribute(Atom("style"), "position: relative");
    document_->getElementById("s")->setAttribute(Atom("style"), "position: static; opacity: 0.5");
    EXPECT_EQ(place("right: 0; width: 10px; height: 4px").x, 390.0f);
    document_->getElementById("o")->setAttribute(Atom("style"), "position: relative; width: 300px");
    relayout();
    EXPECT_EQ(frame("b").x, 290.0f);
}

TEST_F(LayoutTest, AnInlineElementMovesWithWhatIsInIt) {
    load("<div id='o'>text <span id='s'>more <i id='i'>and</i> <b id='b'></b></span><u id='u'>rest</u></div>",
         "#o { width: 400px; height: 50px } #b { display: inline-block; width: 10px; height: 10px }");
    const std::vector<Rect> before = {textFrame("s"), textFrame("i"), frame("b"), textFrame("u")};
    const auto moved = [&](const std::string& style) {
        document_->getElementById("s")->setAttribute(Atom("style"), style);
        relayout();
        const std::vector<Rect> after = {textFrame("s"), textFrame("i"), frame("b"), textFrame("u")};
        std::vector<int> by;
        for (size_t i = 0; i < after.size(); ++i) {
            by.push_back(static_cast<int>(std::lround(after[i].x - before[i].x)));
            by.push_back(static_cast<int>(std::lround(after[i].y - before[i].y)));
        }
        return by;
    };
    EXPECT_EQ(moved("position: relative; left: 7px; top: 9px"), (std::vector<int>{7, 9, 7, 9, 7, 9, 0, 0}));
    EXPECT_EQ(moved("position: relative; right: 7px; bottom: 9px"), (std::vector<int>{-7, -9, -7, -9, -7, -9, 0, 0}));
    EXPECT_EQ(moved("position: relative; left: 10%; top: 10%"), (std::vector<int>{40, 5, 40, 5, 40, 5, 0, 0}));
    EXPECT_EQ(moved("left: 7px; top: 9px"), (std::vector<int>{0, 0, 0, 0, 0, 0, 0, 0}));
    document_->getElementById("i")->setAttribute(Atom("style"), "position: relative; top: 3px");
    EXPECT_EQ(moved("position: relative; top: 9px"), (std::vector<int>{0, 9, 0, 12, 0, 9, 0, 0}));
    document_->getElementById("o")->setAttribute(Atom("style"), "height: auto");
    EXPECT_EQ(moved("position: relative; top: 10%")[1], 0) << "a percentage of a height that follows from the text";
}

TEST_F(LayoutTest, ABoxThatGoesBackIntoTheTextForgetsWhereItWasPlaced) {
    // Out of the flow it is laid out in the few pixels of the inline element.
    load("<div id='o'><span id='s'>x<b id='b'><i></i><i></i></b></span></div>",
         "#o { width: 400px } #s { position: relative } b { display: inline-block; max-height: 50% } "
         "i { display: inline-block; width: 100px; height: 40px }");
    const Rect before = frame("b");
    document_->getElementById("b")->setAttribute(Atom("style"), "position: absolute; left: 0; top: 0");
    relayout();
    EXPECT_EQ(frame("b").x, 0.0f);
    document_->getElementById("b")->removeAttribute(Atom("style"));
    relayout();
    EXPECT_EQ(frame("b"), before);
}
