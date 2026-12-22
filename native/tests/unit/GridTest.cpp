// CSS grid: placement, track sizing and alignment, laid out with boxes of fixed
// sizes so that the machine's fonts do not matter.

#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "html/LexborHtmlParser.h"
#include "input/HitTester.h"
#include "layout/LayoutEngine.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace xgu;
using namespace xgu::layout;

namespace {

class GridTest : public ::testing::Test {
protected:
    void load(std::string_view html, std::string_view css, float width = 800.0f, float height = 600.0f) {
        layoutEngine_.reset();
        styleEngine_.reset();
        document_ = makeRef<dom::Document>();
        html::LexborHtmlParser parser;
        ASSERT_TRUE(parser.parseDocument(html, *document_));
        styleEngine_ = std::make_unique<css::StyleEngine>(*document_);
        styleEngine_->addStyleSheet("html, body { margin: 0; padding: 0; }");
        styleEngine_->addStyleSheet(css);
        styleEngine_->recalcStyles(width, height);
        layoutEngine_ = std::make_unique<LayoutEngine>(*document_);
        layoutEngine_->layout(width, height);
    }

    void relayout(float width = 800.0f, float height = 600.0f) {
        styleEngine_->recalcStyles(width, height);
        layoutEngine_->layout(width, height);
    }

    dom::Element* element(std::string_view id) { return document_->getElementById(id); }

    Rect frame(std::string_view id) {
        dom::Element* found = element(id);
        LayoutBox* box = found ? layoutEngine_->boxFor(*found) : nullptr;
        return box ? box->borderBox() : Rect{};
    }

    void setStyle(std::string_view id, std::string_view style) { element(id)->setAttribute(Atom("style"), style); }

    RefPtr<dom::Document> document_;
    std::unique_ptr<css::StyleEngine> styleEngine_;
    std::unique_ptr<LayoutEngine> layoutEngine_;
};

constexpr const char* kThree = "<div id=\"g\"><div id=\"a\"></div><div id=\"b\"></div><div id=\"c\"></div></div>";

} // namespace

// --- track sizing ---------------------------------------------------------------------

TEST_F(GridTest, FractionsShareWhatFixedTracksAndGapsLeave) {
    load(kThree, "#g { display: grid; grid-template-columns: 100px 1fr 2fr; column-gap: 10px; width: 430px;"
                 "     padding: 5px }"
                 "#g > div { height: 30px }");
    EXPECT_EQ(frame("a"), (Rect{5.0f, 5.0f, 100.0f, 30.0f}));
    EXPECT_EQ(frame("b"), (Rect{115.0f, 5.0f, 103.0f, 30.0f})) << "a third of 310px, rounded at both edges";
    EXPECT_EQ(frame("c"), (Rect{228.0f, 5.0f, 207.0f, 30.0f}));
    EXPECT_EQ(frame("g").height, 40.0f) << "one row as high as its items, and the padding";
}

TEST_F(GridTest, MinmaxPercentagesAndAutoTracks) {
    load(kThree, "#g { display: grid; grid-template-columns: minmax(150px, 1fr) 25% auto; width: 400px }"
                 "#a, #b { height: 10px } #c { width: 40px; height: 10px }");
    EXPECT_EQ(frame("a").width, 260.0f) << "the fr track takes what is left: 400 - 100 - 40, more than its 150px";
    EXPECT_EQ(frame("b"), (Rect{260.0f, 0.0f, 100.0f, 10.0f}));
    EXPECT_EQ(frame("c"), (Rect{360.0f, 0.0f, 40.0f, 10.0f})) << "an auto track is as wide as its item";

    setStyle("g", "grid-template-columns: minmax(300px, 1fr) 25% auto");
    relayout();
    EXPECT_EQ(frame("a").width, 300.0f) << "but not less than its minimum, even when the grid overflows";
}

TEST_F(GridTest, AutoTracksStretchUnlessTheContentIsAlignedOtherwise) {
    load("<div id=\"g\"><div id=\"a\"></div><div id=\"b\"></div></div>",
         "#g { display: grid; grid-template-columns: auto auto; width: 300px; height: 200px }"
         "#a { width: 50px; height: 20px } #b { width: 100px; height: 20px }");
    EXPECT_EQ(frame("a"), (Rect{0.0f, 0.0f, 50.0f, 20.0f})) << "the items keep their widths";
    EXPECT_EQ(frame("b").x, 125.0f) << "the 150px left over make each column 75px wider";
    EXPECT_EQ(frame("a").height, 20.0f);

    setStyle("g", "justify-content: center; align-content: end");
    relayout();
    EXPECT_EQ(frame("a").x, 75.0f) << "columns of 50 and 100px in the middle of 300px";
    EXPECT_EQ(frame("b").x, 125.0f);
    EXPECT_EQ(frame("a").y, 180.0f) << "the row at the bottom";

    setStyle("g", "justify-content: space-between");
    relayout();
    EXPECT_EQ(frame("b").x, 200.0f);
}

TEST_F(GridTest, ImplicitRowsShareTheHeightOfTheGrid) {
    load("<div id=\"g\"><div id=\"a\"></div><div id=\"b\"></div></div>",
         "#g { display: grid; height: 200px; width: 100px }");
    EXPECT_EQ(frame("a"), (Rect{0.0f, 0.0f, 100.0f, 100.0f})) << "auto rows stretch, and items with them";
    EXPECT_EQ(frame("b"), (Rect{0.0f, 100.0f, 100.0f, 100.0f}));

    setStyle("g", "grid-template-rows: 30px 1fr; grid-auto-rows: 20px");
    const RefPtr<dom::Element> third = document_->createElement("div");
    third->setAttribute(Atom("id"), "c");
    element("g")->appendChild(*third);
    relayout();
    EXPECT_EQ(frame("a").height, 30.0f);
    EXPECT_EQ(frame("b"), (Rect{0.0f, 30.0f, 100.0f, 150.0f})) << "the fr row takes what the others leave";
    EXPECT_EQ(frame("c"), (Rect{0.0f, 180.0f, 100.0f, 20.0f})) << "an implicit row sized by grid-auto-rows";
}

TEST_F(GridTest, RepeatAutoFillMakesAsManyTracksAsFit) {
    load("<div id=\"g\"><i id=\"a\"></i><i></i><i></i><i></i><i id=\"e\"></i></div>",
         "#g { display: grid; grid-template-columns: repeat(auto-fill, minmax(100px, 1fr)); gap: 8px; width: 500px }"
         "#g > i { height: 20px }");
    EXPECT_EQ(frame("a").width, 119.0f) << "four columns of at least 100px fit: (500 - 3 * 8) / 4";
    EXPECT_EQ(frame("e"), (Rect{0.0f, 28.0f, 119.0f, 20.0f})) << "the fifth item starts the second row";

    setStyle("g", "width: 300px");
    relayout();
    EXPECT_EQ(frame("a").width, 146.0f) << "two fit in 300px";
}

TEST_F(GridTest, RepeatAutoFitCollapsesTheEmptyTracks) {
    load("<div id=\"g\"><i id=\"a\"></i><i id=\"b\"></i></div>",
         "#g { display: grid; grid-template-columns: repeat(auto-fit, minmax(100px, 1fr)); gap: 10px;"
         "     width: 450px }"
         "#g > i { height: 20px }");
    EXPECT_EQ(frame("a").width, 220.0f) << "four tracks fit, two are empty and collapse: (450 - 10) / 2";
    EXPECT_EQ(frame("b").x, 230.0f);

    setStyle("g", "grid-template-columns: repeat(auto-fill, minmax(100px, 1fr))");
    relayout();
    EXPECT_EQ(frame("a").width, 105.0f) << "with auto-fill the empty tracks stay";
}

TEST_F(GridTest, RepeatedRowsCountAgainstTheMaxOrTheMinHeight) {
    load("<div id=\"g\"><i id=\"a\"></i><i></i><i></i><i></i><i id=\"e\"></i></div>",
         "#g { display: grid; grid-template-rows: repeat(auto-fill, 20px); grid-auto-rows: 15px; width: 100px;"
         "     max-height: 70px }");
    EXPECT_EQ(frame("g").height, 70.0f);
    EXPECT_EQ(frame("e").y, 75.0f) << "three rows fit into 70px; the other two are implicit, 15px high, and overflow";

    setStyle("g", "max-height: none; min-height: 70px");
    relayout();
    EXPECT_EQ(frame("g").height, 95.0f) << "four rows reach 70px, and the fifth item takes an implicit row";
    EXPECT_EQ(frame("e").y, 80.0f);

    setStyle("g", "max-height: none");
    relayout();
    EXPECT_EQ(frame("e").y, 20.0f + 15.0f * 3.0f) << "with neither, the track list repeats once";

    setStyle("g", "max-height: none; height: 100px");
    relayout();
    EXPECT_EQ(frame("e").y, 80.0f) << "a height of its own holds five";
}

TEST_F(GridTest, ContentSizedTracks) {
    load(kThree, "#g { display: grid; grid-template-columns: min-content max-content fit-content(60px) }"
                 "#a, #b, #c { display: flex; flex-wrap: wrap; height: 10px }"
                 "#a > i, #b > i, #c > i { width: 40px; height: 10px; flex-shrink: 0 }");
    for (const char* id : {"a", "b", "c"}) {
        for (int i = 0; i < 2; ++i) {
            element(id)->appendChild(*document_->createElement("i"));
        }
    }
    relayout();
    EXPECT_EQ(frame("a").width, 40.0f) << "min-content: one box";
    EXPECT_EQ(frame("b"), (Rect{40.0f, 0.0f, 80.0f, 10.0f})) << "max-content: both in a row";
    EXPECT_EQ(frame("c"), (Rect{120.0f, 0.0f, 60.0f, 10.0f})) << "fit-content stops at 60px";
}

TEST_F(GridTest, AGridInAFlexRowIsAsWideAsItsTracks) {
    load("<div id=\"row\"><div id=\"g\"><i id=\"a\"></i><i id=\"b\"></i></div><div id=\"after\"></div></div>",
         "#row { display: flex } #after { width: 10px; height: 10px }"
         "#g { display: grid; grid-template-columns: auto auto; column-gap: 4px }"
         "#a { width: 30px; height: 10px } #b { width: 20px; height: 10px }");
    EXPECT_EQ(frame("g").width, 54.0f);
    EXPECT_EQ(frame("after").x, 54.0f);
    EXPECT_EQ(frame("b").x, 34.0f);
}

TEST_F(GridTest, InlineGridSitsInTheLine) {
    load("<p id=\"p\"><span id=\"g\"><i id=\"a\"></i><i id=\"b\"></i></span></p>",
         "#g { display: inline-grid; grid-template-columns: 30px 30px }"
         "#a, #b { height: 10px }");
    EXPECT_EQ(frame("g").width, 60.0f);
    EXPECT_EQ(frame("b").x - frame("g").x, 30.0f);
    EXPECT_EQ(frame("b").width, 30.0f);
}

// --- placement ------------------------------------------------------------------------

TEST_F(GridTest, NamedAreasPlaceTheirItems) {
    load("<div id=\"g\"><div id=\"foot\"></div><div id=\"head\"></div><div id=\"side\"></div>"
         "<div id=\"main\"></div></div>",
         "#g { display: grid; grid-template-areas: 'head head' 'side main' 'foot foot';"
         "     grid-template-columns: 80px 1fr; grid-template-rows: 40px 1fr 30px; width: 400px; height: 300px }"
         "#head { grid-area: head } #side { grid-area: side } #main { grid-area: main } #foot { grid-area: foot }");
    EXPECT_EQ(frame("head"), (Rect{0.0f, 0.0f, 400.0f, 40.0f}));
    EXPECT_EQ(frame("side"), (Rect{0.0f, 40.0f, 80.0f, 230.0f}));
    EXPECT_EQ(frame("main"), (Rect{80.0f, 40.0f, 320.0f, 230.0f}));
    EXPECT_EQ(frame("foot"), (Rect{0.0f, 270.0f, 400.0f, 30.0f})) << "the order of the tree does not matter";
    EXPECT_EQ(input::hitTest(*layoutEngine_->root(), 200.0f, 100.0f).element, element("main")) << "the pointer finds it";
    EXPECT_EQ(input::hitTest(*layoutEngine_->root(), 10.0f, 290.0f).element, element("foot"));
}

TEST_F(GridTest, AChangeInOneItemLeavesTheOthersAsTheyWere) {
    load(kThree, "#g { display: grid; grid-template-columns: repeat(3, 1fr); width: 300px }"
                 "#a, #c { height: 10px } #b { height: 20px }");
    EXPECT_EQ(frame("a").height, 10.0f) << "an item with a height of its own is not stretched";
    EXPECT_EQ(frame("g").height, 20.0f);
    setStyle("b", "height: 40px");
    relayout();
    EXPECT_EQ(frame("g").height, 40.0f) << "what the grid knew of the item is forgotten when it changes";
    EXPECT_EQ(frame("c"), (Rect{200.0f, 0.0f, 100.0f, 10.0f}));
    setStyle("a", "height: 50px");
    relayout();
    EXPECT_EQ(frame("g").height, 50.0f);
    EXPECT_EQ(frame("b").height, 40.0f);
}

TEST_F(GridTest, LinesByNumberNameAndSpan) {
    load("<div id=\"g\"><div id=\"a\"></div><div id=\"b\"></div><div id=\"c\"></div><div id=\"d\"></div></div>",
         "#g { display: grid; grid-template-columns: [left] 50px [mid] 50px [right] 50px; grid-auto-rows: 10px }"
         "#a { grid-column: 1 / -1 } #b { grid-column: mid / span 2 } #c { grid-column: left; grid-row: 4 }"
         "#d { grid-column-end: right }");
    EXPECT_EQ(frame("a"), (Rect{0.0f, 0.0f, 150.0f, 10.0f})) << "from the first line to the last";
    EXPECT_EQ(frame("b"), (Rect{50.0f, 10.0f, 100.0f, 10.0f}));
    EXPECT_EQ(frame("c"), (Rect{0.0f, 30.0f, 50.0f, 10.0f})) << "rows are made up to the fourth";
    EXPECT_EQ(frame("d"), (Rect{50.0f, 20.0f, 50.0f, 10.0f})) << "the track before the line named right";
}

TEST_F(GridTest, AutoPlacementTakesTheNextFreeCells) {
    load("<div id=\"g\"><div id=\"a\"></div><div id=\"wide\"></div><div id=\"fixed\"></div>"
         "<div id=\"d\"></div></div>",
         "#g { display: grid; grid-template-columns: repeat(3, 50px); grid-auto-rows: 10px }"
         "#wide { grid-column: span 3 } #fixed { grid-row: 1; grid-column: 3 }");
    EXPECT_EQ(frame("fixed"), (Rect{100.0f, 0.0f, 50.0f, 10.0f}));
    EXPECT_EQ(frame("a"), (Rect{0.0f, 0.0f, 50.0f, 10.0f}));
    EXPECT_EQ(frame("wide"), (Rect{0.0f, 10.0f, 150.0f, 10.0f})) << "too wide for the rest of the first row";
    EXPECT_EQ(frame("d"), (Rect{0.0f, 20.0f, 50.0f, 10.0f})) << "the cursor does not go back";

    setStyle("g", "grid-auto-flow: row dense");
    relayout();
    EXPECT_EQ(frame("d"), (Rect{50.0f, 0.0f, 50.0f, 10.0f})) << "dense fills the hole the wide item left";
}

TEST_F(GridTest, ADenseFlowTakesTheFirstRoomThereIs) {
    // The engine remembers how far it has looked. Here every search starts at the first
    // cell, as the specification has it (8.5).
    struct Item {
        int start[2] = {-1, -1}; // the row and the column in a row flow; -1 for auto
        int span[2] = {1, 1};
    };
    constexpr int kTracks = 5;
    constexpr int kSide = 80; // cells of the naive grid on both axes
    std::mt19937 random(7);
    const auto pick = [&random](int count) { return static_cast<int>(random() % static_cast<unsigned>(count)); };
    for (int round = 0; round < 60; ++round) {
        const bool columnFlow = round % 2 == 1;
        std::vector<Item> items(static_cast<size_t>(5 + pick(30)));
        std::string html = "<div id=\"g\">";
        for (size_t i = 0; i < items.size(); ++i) {
            std::string style;
            for (int axis : {0, 1}) {
                items[i].span[axis] = 1 + pick(3) * pick(2);
                items[i].start[axis] = pick(4) == 0 ? pick(6) : -1;
                const bool isRow = (axis == 0) != columnFlow;
                style += (isRow ? "grid-row: " : "grid-column: ") +
                         (items[i].start[axis] < 0 ? "auto" : std::to_string(items[i].start[axis] + 1)) + " / span " +
                         std::to_string(items[i].span[axis]) + ";";
            }
            html += "<div id=\"i" + std::to_string(i) + "\" style=\"" + style + "\"></div>";
        }
        load(html + "</div>", std::string("#g { display: grid; justify-content: start; align-content: start;") +
                                  "grid-auto-rows: 10px; grid-auto-columns: 10px; grid-auto-flow: dense " +
                                  (columnFlow ? "column; grid-template-rows" : "row; grid-template-columns") +
                                  ": repeat(5, 10px) }");

        std::vector<std::vector<bool>> taken(kSide, std::vector<bool>(kSide, false));
        std::vector<std::array<int, 2>> expected(items.size(), {-1, -1});
        const auto isFree = [&](const Item& item, int along, int across) {
            for (int a = along; a < along + item.span[0]; ++a) {
                for (int c = across; c < across + item.span[1]; ++c) {
                    if (taken[static_cast<size_t>(a)][static_cast<size_t>(c)]) {
                        return false;
                    }
                }
            }
            return true;
        };
        const auto put = [&](size_t i, int along, int across) {
            for (int a = along; a < along + items[i].span[0]; ++a) {
                for (int c = across; c < across + items[i].span[1]; ++c) {
                    taken[static_cast<size_t>(a)][static_cast<size_t>(c)] = true;
                }
            }
            expected[i] = {along, across};
        };
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].start[0] >= 0 && items[i].start[1] >= 0) {
                put(i, items[i].start[0], items[i].start[1]);
            }
        }
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].start[0] >= 0 && items[i].start[1] < 0) {
                int across = 0;
                while (!isFree(items[i], items[i].start[0], across)) {
                    ++across;
                }
                put(i, items[i].start[0], across);
            }
        }
        int tracks = kTracks;
        for (size_t i = 0; i < items.size(); ++i) {
            const int start = expected[i][1] >= 0 ? expected[i][1] : std::max(0, items[i].start[1]);
            tracks = std::max(tracks, start + items[i].span[1]);
        }
        for (size_t i = 0; i < items.size(); ++i) {
            if (expected[i][0] >= 0) {
                continue;
            }
            int along = 0;
            int across = std::max(0, items[i].start[1]);
            while (across + items[i].span[1] > tracks || !isFree(items[i], along, across)) {
                if (items[i].start[1] >= 0 || ++across + items[i].span[1] > tracks) {
                    ++along;
                    across = std::max(0, items[i].start[1]);
                }
            }
            put(i, along, across);
        }
        for (size_t i = 0; i < items.size(); ++i) {
            const auto along = static_cast<float>(expected[i][0] * 10);
            const auto across = static_cast<float>(expected[i][1] * 10);
            const Rect found = frame("i" + std::to_string(i));
            EXPECT_EQ(columnFlow ? found.x : found.y, along) << "round " << round << ", item " << i;
            EXPECT_EQ(columnFlow ? found.y : found.x, across) << "round " << round << ", item " << i;
        }
    }
}

TEST_F(GridTest, AColumnFlowFillsColumns) {
    load(kThree,
         "#g { display: grid; grid-auto-flow: column; grid-template-rows: 20px 20px; grid-auto-columns: 40px }");
    EXPECT_EQ(frame("a"), (Rect{0.0f, 0.0f, 40.0f, 20.0f}));
    EXPECT_EQ(frame("b"), (Rect{0.0f, 20.0f, 40.0f, 20.0f}));
    EXPECT_EQ(frame("c"), (Rect{40.0f, 0.0f, 40.0f, 20.0f}));
    EXPECT_EQ(frame("g").width, 800.0f) << "a block-level grid is as wide as its container";
}

// --- items ------------------------------------------------------------------------------

TEST_F(GridTest, ItemsAlignInTheirAreas) {
    load(kThree, "#g { display: grid; grid-template-columns: 100px 100px 100px; grid-template-rows: 60px }"
                 "#a { justify-self: center; align-self: end; width: 40px; height: 20px }"
                 "#b { width: 40px; height: 20px }"
                 "#c { margin: auto; width: 40px; height: 20px }");
    EXPECT_EQ(frame("a"), (Rect{30.0f, 40.0f, 40.0f, 20.0f}));
    EXPECT_EQ(frame("b"), (Rect{100.0f, 0.0f, 40.0f, 20.0f})) << "an item with a size is not stretched";
    EXPECT_EQ(frame("c"), (Rect{230.0f, 20.0f, 40.0f, 20.0f})) << "auto margins centre it";

    setStyle("g", "place-items: end start");
    relayout();
    EXPECT_EQ(frame("b"), (Rect{100.0f, 40.0f, 40.0f, 20.0f}));
}

TEST_F(GridTest, AStretchedItemIsAsHighAsItsArea) {
    load("<div id=\"g\"><div id=\"a\"><div id=\"tall\"></div></div><div id=\"b\"></div></div>",
         "#g { display: grid; grid-template-columns: 100px 100px; grid-template-rows: 40px }"
         "#tall { height: 70px } #b { align-self: start; height: 10px }");
    EXPECT_EQ(frame("a"), (Rect{0.0f, 0.0f, 100.0f, 40.0f})) << "the content sticks out of it";
    EXPECT_EQ(frame("tall").height, 70.0f);
    EXPECT_EQ(frame("b"), (Rect{100.0f, 0.0f, 100.0f, 10.0f})) << "stretched across, not down";
}

TEST_F(GridTest, PercentagesOfAnItemAreOfItsArea) {
    load(kThree, "#g { display: grid; grid-template-columns: 200px 100px; grid-template-rows: 80px }"
                 "#a { width: 50%; height: 25% } #b { width: calc(50% + 10px); height: 10px }");
    EXPECT_EQ(frame("a"), (Rect{0.0f, 0.0f, 100.0f, 20.0f}));
    EXPECT_EQ(frame("b").width, 60.0f);
}

TEST_F(GridTest, PositionedChildrenAreNotItems) {
    load("<div id=\"g\"><div id=\"a\"></div><div id=\"abs\"></div><div id=\"b\"></div>"
         "<div id=\"fixed\"></div></div>",
         "#g { display: grid; position: relative; grid-template-columns: 100px 100px; width: 300px; height: 50px;"
         "     margin-top: 20px }"
         "#abs { position: absolute; right: 0; bottom: 0; width: 10px; height: 10px }"
         "#fixed { position: fixed; left: 5px; top: 5px; width: 10px; height: 10px }");
    EXPECT_EQ(frame("a"), (Rect{0.0f, 20.0f, 100.0f, 50.0f}));
    EXPECT_EQ(frame("b"), (Rect{100.0f, 20.0f, 100.0f, 50.0f})) << "the positioned ones take no cell";
    EXPECT_EQ(frame("abs"), (Rect{290.0f, 60.0f, 10.0f, 10.0f})) << "in the padding box of the grid";
    EXPECT_EQ(frame("fixed"), (Rect{5.0f, 5.0f, 10.0f, 10.0f})) << "and fixed against the viewport";
}

TEST_F(GridTest, GridsNest) {
    load("<div id=\"g\"><div id=\"a\"></div><div id=\"inner\"><i id=\"x\"></i><i id=\"y\"></i></div></div>",
         "#g { display: grid; grid-template-columns: 1fr 1fr; width: 400px }"
         "#inner { display: grid; grid-template-columns: 1fr 3fr; padding: 10px }"
         "#x, #y { height: 10px }");
    EXPECT_EQ(frame("inner"), (Rect{200.0f, 0.0f, 200.0f, 30.0f}));
    EXPECT_EQ(frame("x"), (Rect{210.0f, 10.0f, 45.0f, 10.0f}));
    EXPECT_EQ(frame("y"), (Rect{255.0f, 10.0f, 135.0f, 10.0f}));
    EXPECT_EQ(frame("a").height, 30.0f) << "stretched to the row the inner grid makes";

    setStyle("x", "height: 50px");
    relayout();
    EXPECT_EQ(frame("inner").height, 70.0f) << "a change deep inside reaches the outer grid";
    EXPECT_EQ(frame("a").height, 70.0f);
}

TEST_F(GridTest, AGridThatWasOnlyMeasuredPutsItsItemsBack) {
    // The outer grid tries the inner one at other widths, and in the end gives it the
    // size it had. Yoga says "nothing new" then, but the items had been tried as well.
    load("<div id=\"g\"><div><div id=\"inner\"><div id=\"x\"></div><div id=\"y\">eeeee</div></div></div>"
         "<div>a longer piece of text that has to wrap somewhere in here, one hopes</div></div>",
         "#g, #inner { display: grid; grid-template-columns: 1fr 50px auto }"
         "body { font: 12px Consolas } #g > :nth-child(2) { grid-area: 1 / 3 / 3 / 4 }",
         320.0f, 240.0f);
    ASSERT_GT(frame("y").height, 0.0f);
    EXPECT_EQ(frame("x").height, frame("y").height) << "stretched to its row";

    const RefPtr<dom::Element> added = document_->createElement("div");
    element("g")->insertBefore(*added, element("g")->firstChild());
    relayout(320.0f, 240.0f);
    EXPECT_EQ(frame("x").height, frame("y").height);
}

TEST_F(GridTest, AFlexColumnInARowSharesTheRowAndNotItsContent) {
    // The grid asks for the height of the content first, and a flex-basis says nothing
    // about that. In the row, 200px high, it counts.
    load("<div id=\"g\"><div id=\"column\"><div id=\"a\"><i></i></div><div id=\"b\"><i></i></div></div></div>",
         "#g { display: grid; grid-template-rows: 200px } #column { display: flex; flex-direction: column }"
         "#a, #b { flex: 1 1 0; min-height: 0 } i { display: block; height: 20px } #b i { height: 60px }");
    EXPECT_EQ(frame("a").height, 100.0f);
    EXPECT_EQ(frame("b").height, 100.0f);
}

TEST_F(GridTest, AFieldWithDisplayContentsIsNotDisplayed) {
    // It has no children that could take its place, and its text is no item of the grid.
    load("<div id=\"g\"><input id=\"field\" value=\"abc\"><div id=\"a\"></div></div>"
         "<textarea id=\"area\">abc</textarea><img id=\"picture\" width=\"9\" height=\"9\"><canvas id=\"canvas\">text</canvas>",
         "#g { display: grid } #a { height: 10px } input, textarea, img, canvas { display: contents }");
    EXPECT_EQ(frame("a"), (Rect{0.0f, 0.0f, 800.0f, 10.0f}));
    for (const char* id : {"field", "area", "picture", "canvas"}) {
        EXPECT_EQ(element(id)->computedStyle()->display, css::Display::None) << id;
        EXPECT_EQ(layoutEngine_->boxFor(*element(id)), nullptr) << id;
    }
    EXPECT_EQ(layoutEngine_->boxFor(*document_->body())->borderBox().height, 10.0f);
}

TEST_F(GridTest, AGridThatScrollsReachesItsLastRow) {
    load("<div id=\"g\"><i></i><i></i><i></i><i></i><i id=\"last\"></i></div>",
         "#g { display: grid; grid-template-rows: repeat(5, 50px); height: 100px; width: 50px; overflow: auto }");
    LayoutBox* box = layoutEngine_->boxFor(*element("g"));
    ASSERT_NE(box, nullptr);
    EXPECT_EQ(box->scrollHeight(), 250.0f);
    EXPECT_EQ(frame("last").y, 200.0f);
}

TEST_F(GridTest, BackToABlock) {
    load(kThree, "#g { display: grid; grid-template-columns: 50px 50px 50px } #g > div { height: 10px }");
    EXPECT_EQ(frame("c").x, 100.0f);
    setStyle("g", "display: block");
    relayout();
    EXPECT_EQ(frame("c"), (Rect{0.0f, 20.0f, 800.0f, 10.0f})) << "the items are blocks again";
}
