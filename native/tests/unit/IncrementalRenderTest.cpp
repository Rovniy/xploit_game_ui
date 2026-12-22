// Style, layout and painting all update in place. These tests change a page at
// random and check after every step that the result is the one a page built from
// scratch would have, so a missed invalidation shows up as a difference here and
// not as a glitch in somebody's game.

#include "core/Crew.h"
#include "core/HitMap.h"
#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "html/LexborHtmlParser.h"
#include "layout/LayoutEngine.h"
#include "paint/Painter.h"
#include "render/skia/HostImageCanvas.h"

#include <include/core/SkBitmap.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkPicture.h>

#include <gtest/gtest.h>

#include <cmath>
#include <iterator>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace xgu;

namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 240;

// Left out on purpose: an inline-block with a width in per cent inside a box that
// shrinks to fit. Yoga reuses what the text measured at almost the same width,
// so such a box can be a pixel off from the one in a page built anew.
constexpr const char* kStyleSheet = R"css(
    html, body { margin: 0 }
    body { font-size: 12px; color: #202020 }
    .row { display: flex; gap: 3px }
    .row > span { color: #0000c0 }
    .pad { padding: 4px 6px; background: #e0e0ff }
    .narrow { width: 90px }
    body > .half { width: 50% }
    .big { font-size: 18px }
    .big b { letter-spacing: 1px }
    .theme span { color: #c00000; font-size: 15px }
    .sel + div { margin-top: 7px }
    .sel ~ p { background: #ffe0e0 }
    div:first-child { border-top: 2px solid #008000 }
    div:last-child { border-bottom: 1px solid #800000 }
    .hide { display: none }
    .ghost { visibility: hidden }
    .abs { position: absolute; left: 40px; top: 30px }
    .fix { position: fixed; right: 5px; bottom: 5px }
    .rel { position: relative; left: 5px; top: 3px }
    .fade { opacity: 0.5 }
    .gone { opacity: 0 }
    .spin { transform: rotate(10deg) scale(1.1) }
    .shadow { box-shadow: 3px 3px 6px 1px #000000; text-shadow: 2px 2px 3px #00ff00 }
    .clip { overflow: hidden; height: 25px; border-radius: 6px }
    .top { position: relative; z-index: 3; background: #ffff00 }
    .under { position: relative; z-index: -1; background: #00ffff }
    .ib { display: inline-block; width: 30px; height: 12px; margin: 2px; background: #808080 }
    .nowrap { white-space: nowrap }
    .contents { display: contents }
    .wide { display: inline-block; width: 24px; aspect-ratio: 2; vertical-align: middle; background: #a0c0a0 }
    .centred { position: absolute; left: 50%; top: 50%; transform: translate(-50%, -50%); width: 40% }
    .inset { box-shadow: inset 0 2px 4px #800080, 0 0 0 2px #00ffff; height: 2em }
    .tint { background: linear-gradient(to right, #ff0000, #0000ff); width: 4em; border-radius: 1em }
    .blur { filter: blur(2px) }
    .drop { filter: drop-shadow(5px -4px 2px #00ff00) saturate(0.5) }
    .glass { backdrop-filter: blur(3px) invert(1) }
    .mask { mask: linear-gradient(to right, #000000, transparent 90%) }
    .cut { clip-path: circle(40% at 30% 50%) }
    .pie { background: conic-gradient(from 20deg, #ff0000 30%, #0000ff 0) }
    .vars { --c: #123456; --w: 60px }
    .vars .vars, .big { --c: #654321 }
    .pad span, .rel { color: var(--c, #111111) }
    .narrow > * { max-width: var(--w, 90px); line-height: 1.5 }
    .sel { border: 1px solid }
    div:nth-child(2n+1) { padding-left: 2px }
    span:nth-last-child(2) { color: #008080 }
    p:first-of-type { margin-left: 3px }
    span:last-of-type { letter-spacing: 1px }
    div:nth-of-type(3) { background: #f0f0f0 }
    .line { text-decoration: underline }
    .warm { color: #c04000 }
    .list { overflow: auto; height: 40px }
    .far { position: relative; left: 400px }
    .below { margin-top: 170px }
    .away { transform: translateY(-300px) }
    :is(.pad, .big) b { color: #804000 }
    :where(.row, .half) > p { padding-top: 2px }
)css";

constexpr const char* kClasses[] = {"row",  "pad",  "narrow", "half",  "big",    "theme", "sel",   "hide",   "ghost",
                                    "abs",  "fix",  "rel",    "fade",  "gone",   "spin",  "shadow", "clip",  "top",
                                    "under", "ib",  "nowrap", "contents", "centred", "inset", "tint", "vars",  "wide",
                                    "blur", "drop", "glass",  "mask",  "cut",    "pie",   "line",  "warm",
                                    "list", "far",  "below",  "away",  "list"};
constexpr const char* kTags[] = {"div", "div", "div", "p", "span", "span", "b", "button"};
constexpr const char* kTexts[] = {"a", "two words", "a longer piece of text that has to wrap somewhere", " ", "",
                                  "  spaced  "};

struct Page {
    RefPtr<dom::Document> document;
    std::unique_ptr<css::StyleEngine> style;
    std::unique_ptr<layout::LayoutEngine> layout;

    explicit Page(RefPtr<dom::Document> source) : document(std::move(source)) {
        style = std::make_unique<css::StyleEngine>(*document);
        style->addStyleSheet(kStyleSheet);
        layout = std::make_unique<layout::LayoutEngine>(*document);
    }
    void update() {
        style->recalcStyles(static_cast<float>(kWidth), static_cast<float>(kHeight));
        layout->layout(static_cast<float>(kWidth), static_cast<float>(kHeight), 1.0f);
    }
};

void copyChildren(const dom::Node& from, dom::Node& to, dom::Document& document) {
    for (const dom::Node* child = from.firstChild(); child; child = child->nextSibling()) {
        if (child->isText()) {
            to.appendChild(*document.createTextNode(static_cast<const dom::CharacterData*>(child)->data()));
        } else if (child->isElement()) {
            const auto& element = static_cast<const dom::Element&>(*child);
            RefPtr<dom::Element> copy = document.createElement(element.tagName().string());
            for (const dom::Attribute& attribute : element.attributes()) {
                copy->setAttribute(attribute.name, attribute.value);
            }
            copy->saveScroll(element.savedScrollLeft(), element.savedScrollTop());
            to.appendChild(*copy);
            copyChildren(element, *copy, document);
        }
    }
}

RefPtr<dom::Document> parse(std::string_view html) {
    RefPtr<dom::Document> document = makeRef<dom::Document>();
    html::LexborHtmlParser parser;
    EXPECT_TRUE(parser.parseDocument(html, *document));
    return document;
}

void describe(const layout::LayoutBox& box, int depth, std::ostream& out) {
    const auto round = [](float value) { return std::round(value * 100.0f) / 100.0f; };
    const auto rect = [&](const layout::Rect& value) {
        out << ' ' << round(value.x) << ',' << round(value.y) << ' ' << round(value.width) << 'x'
            << round(value.height);
    };
    out << std::string(static_cast<size_t>(depth) * 2, ' ')
        << (box.isAnonymous() ? "text" : box.owner().tagName().string().c_str());
    if (!box.isAnonymous()) {
        out << " ." << box.owner().getAttributeOrEmpty(Atom("class"));
    }
    rect(box.borderBox());
    rect(box.overflowRect());
    out << " scroll " << round(box.scrollWidth()) << 'x' << round(box.scrollHeight());
    if (const text::InlineContent* content = box.inlineContent()) {
        out << " \"" << content->text() << '"';
    }
    out << '\n';
    for (const auto& child : box.children()) {
        describe(*child, depth + 1, out);
    }
    for (const auto& child : box.atomicInlines()) {
        describe(*child, depth + 1, out);
    }
}

std::string describe(const Page& page) {
    std::ostringstream out;
    if (const layout::LayoutBox* root = page.layout->root()) {
        describe(*root, 0, out);
    }
    return out.str();
}

void collectElements(dom::Node& node, std::vector<dom::Element*>& out) {
    for (dom::Node* child = node.firstChild(); child; child = child->nextSibling()) {
        if (child->isElement()) {
            out.push_back(static_cast<dom::Element*>(child));
            collectElements(*child, out);
        }
    }
}

// One random edit below <body>. Returns what it did, for the failure message.
std::string mutate(dom::Document& document, std::mt19937& random) {
    const auto pick = [&random](size_t count) { return static_cast<size_t>(random() % count); };
    dom::Element& body = *document.body();
    std::vector<dom::Element*> elements;
    collectElements(body, elements);
    dom::Element& target = elements.empty() ? body : *elements[pick(elements.size())];
    const std::string where = target.tagName().string() + "." + target.getAttributeOrEmpty(Atom("class"));
    const char* name = kClasses[pick(std::size(kClasses))];

    switch (elements.size() < 6 ? 0 : pick(10)) {
    case 0:
    case 1: { // a new element, with some text in it
        dom::Element& parent = pick(3) == 0 ? body : target;
        RefPtr<dom::Element> child = document.createElement(kTags[pick(std::size(kTags))]);
        if (pick(2) == 0) {
            child->setAttribute(Atom("class"), name);
        }
        child->appendChild(*document.createTextNode(kTexts[pick(std::size(kTexts))]));
        parent.insertBefore(*child, parent.childCount() ? parent.childAt(pick(parent.childCount())) : nullptr);
        return "insert into " + where + " class " + name;
    }
    case 2: // remove
        if (dom::Node* parent = target.parentNode()) {
            parent->removeChild(target);
        }
        return "remove " + where;
    case 3: // move to the end of the page
        body.appendChild(target);
        return "move " + where;
    case 4: { // the text of one node
        for (dom::Node* child = target.firstChild(); child; child = child->nextSibling()) {
            if (child->isText()) {
                static_cast<dom::CharacterData*>(child)->setData(kTexts[pick(std::size(kTexts))]);
                break;
            }
        }
        return "text of " + where;
    }
    case 5: { // an inline style
        constexpr const char* kStyles[] = {"", "width: 70px", "background: #ff8000", "color: #ff00ff",
                                           "padding: 3px", "font-size: 14px", "height: 30px; border: 2px solid #000",
                                           "--c: #00aa00", "--w: 33px; color: var(--c, red)"};
        const char* style = kStyles[pick(std::size(kStyles))];
        target.setAttribute(Atom("style"), style);
        return "style of " + where + ": " + style;
    }
    case 6: { // scroll something, as the input router does
        const float top = static_cast<float>(pick(60));
        for (dom::Element* element : elements) {
            if (element->layoutBox() && element->layoutBox()->setScroll(0.0f, top)) {
                element->markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
                return "scroll " + element->tagName().string() + "." + element->getAttributeOrEmpty(Atom("class")) +
                       " to " + std::to_string(top);
            }
        }
        return "nothing to scroll";
    }
    default: { // toggle a class
        std::string classes = target.getAttributeOrEmpty(Atom("class"));
        if (classes == name) {
            target.removeAttribute(Atom("class"));
        } else {
            target.setAttribute(Atom("class"), pick(3) == 0 ? classes + " " + name : std::string(name));
        }
        return "class of " + where + " -> " + name;
    }
    }
}

constexpr const char* kStart =
    "<body><div class='pad'>hello <span class='pad'>inline</span> world</div>"
    "<div class='row'><span>one</span><span>two</span>three</div>"
    "<div class='clip'><p>clipped text</p><p>more</p></div>"
    "<p>before <button>go</button> after</p></body>";

SkBitmap makeBitmap() {
    SkBitmap bitmap;
    bitmap.allocN32Pixels(kWidth, kHeight);
    bitmap.eraseColor(SK_ColorTRANSPARENT);
    return bitmap;
}

// By more than the rounding of a translucent layer, which depends on its size.
// Takes premultiplied pixels: undoing that blows one step up to several where
// there is little alpha.
bool apart(SkPMColor a, SkPMColor b, int tolerance) {
    for (int shift = 0; shift < 32; shift += 8) {
        if (std::abs(static_cast<int>((a >> shift) & 0xFF) - static_cast<int>((b >> shift) & 0xFF)) > tolerance) {
            return true;
        }
    }
    return false;
}

std::string describe(const render::DamageRegion& damage) {
    std::ostringstream out;
    out << "damage ";
    for (const SkIRect& rect : damage.rects()) {
        out << rect.x() << ',' << rect.y() << ' ' << rect.width() << 'x' << rect.height() << "; ";
    }
    return out.str();
}

// The first pixel outside `damage` that is not what it was, or an empty string.
std::string firstMissed(const SkBitmap& before, const SkBitmap& after, const render::DamageRegion& damage,
                        int tolerance = 2) {
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            if (apart(*before.getAddr32(x, y), *after.getAddr32(x, y), tolerance) && !damage.contains(x, y)) {
                std::ostringstream out;
                out << "pixel " << x << ',' << y << " went from " << std::hex << *before.getAddr32(x, y) << " to "
                    << *after.getAddr32(x, y);
                return out.str();
            }
        }
    }
    return {};
}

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

// The rasteriser smooths curves and turned glyphs a little differently at the edge of a
// clip. For the tests that draw in parts there are none, the round ends of a scrollbar
// included.
constexpr const char* kNothingRound = ".spin { transform: translate(7px, 5px) }"
                                      ".clip, .tint, button { border-radius: 0 }"
                                      ".list { scrollbar-width: none }"
                                      ".cut { clip-path: polygon(5px 0, 90% 0, 90% 100%, 5px 100%) }";

class IncrementalRenderTest : public ::testing::TestWithParam<unsigned> {};

} // namespace

TEST_P(IncrementalRenderTest, LayoutMatchesAPageBuiltFromScratch) {
    std::mt19937 random(GetParam());
    Page page(parse(kStart));
    page.update();
    std::string history;
    for (int step = 0; step < 60; ++step) {
        const size_t edits = 1 + random() % 3;
        for (size_t i = 0; i < edits; ++i) {
            history += std::to_string(step) + ": " + mutate(*page.document, random) + "\n";
        }
        page.update();

        RefPtr<dom::Document> copy = parse("<body></body>");
        copyChildren(*page.document->body(), *copy->body(), *copy);
        Page fresh(copy);
        fresh.update();
        ASSERT_EQ(describe(page), describe(fresh)) << "after\n" << history;
    }
}

TEST_P(IncrementalRenderTest, TheDamageCoversEveryPixelThatChanged) {
    std::mt19937 random(GetParam() + 1000);
    Page page(parse(kStart));
    paint::Painter painter(*page.document, *page.layout);
    SkBitmap before = makeBitmap();
    std::string treeBefore;
    std::string history;
    for (int step = 0; step < 60; ++step) {
        page.update();
        const render::DisplayList list =
            painter.paint(kWidth, kHeight, 1.0f, static_cast<uint64_t>(step) + 1, step == 0);
        ASSERT_TRUE(list.picture);

        // Every frame is drawn whole here. A provider draws only the damage over
        // the frame before, so nothing may have changed anywhere else.
        SkBitmap after = makeBitmap();
        SkCanvas canvas(after);
        canvas.drawPicture(list.picture);
        ASSERT_EQ(firstMissed(before, after, list.damage), "")
            << describe(list.damage) << "after\n"
            << history << "from\n"
            << treeBefore << "to\n"
            << describe(page);
        before = after;
        treeBefore = describe(page);

        history += std::to_string(step) + ": " + mutate(*page.document, random) + "\n";
    }
}

// Boxes and paragraphs are kept from frame to frame, and what a change does not touch
// is not looked at. None of that may show.
TEST_P(IncrementalRenderTest, ThePictureIsThatOfAPageBuiltFromScratch) {
    std::mt19937 random(GetParam() + 4000);
    Page page(parse(kStart));
    paint::Painter painter(*page.document, *page.layout);
    std::string history;
    for (int step = 0; step < 60; ++step) {
        page.update();
        SkBitmap kept = makeBitmap();
        SkCanvas(kept).drawPicture(
            painter.paint(kWidth, kHeight, 1.0f, static_cast<uint64_t>(step) + 1, step == 0).picture);

        RefPtr<dom::Document> copy = parse("<body></body>");
        copyChildren(*page.document->body(), *copy->body(), *copy);
        Page fresh(copy);
        fresh.update();
        SkBitmap expected = makeBitmap();
        SkCanvas(expected).drawPicture(
            paint::Painter(*fresh.document, *fresh.layout).paint(kWidth, kHeight, 1.0f, 1, true).picture);
        ASSERT_EQ(firstMissed(expected, kept, {}), "") << "after\n" << history << describe(page);
        history += std::to_string(step) + ": " + mutate(*page.document, random) + "\n";
    }
}

// A list that is written anew takes the shaped texts of the one before. The page to
// compare with has none to take.
TEST_P(IncrementalRenderTest, AListWrittenAnewLooksLikeOneThatIsShapedAnew) {
    constexpr const char* kRowTexts[] = {
        "Gold",
        "Iron ore",
        "Gold <b>12</b>",
        "<b>Gold</b> 12",
        "Gold <b class='big'>12</b>",
        "Gold <span class='contents warm'>12</span>",
        "a longer piece of text that has to wrap somewhere",
        "<b>a longer</b> piece of <u>text that has</u> to wrap",
        "Gold <i class='ib'></i> and <span class='pad'>more</span>",
        "mid <i class='wide'></i> dle",
        "<span class='big'>Big</span> small",
        "caf\xC3\xA9 \xE2\x86\x92 \xD0\xBC\xD0\xB8\xD1\x80",
        "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D 12",
        "two  spaces",
        "<button>go</button>"};
    constexpr const char* kRowStyles[] = {"",
                                          "font-size: 14px",
                                          "font-family: monospace",
                                          "color: #c00000",
                                          "text-align: right",
                                          "text-align: center",
                                          "white-space: nowrap; width: 60px",
                                          "white-space: nowrap; overflow: hidden; text-overflow: ellipsis; width: 60px",
                                          "white-space: pre",
                                          "line-height: 20px",
                                          "letter-spacing: 1.5px",
                                          "text-decoration: underline",
                                          "text-shadow: 2px 1px 0 #00a000",
                                          "display: inline-block",
                                          "display: flex",
                                          "font-weight: 700"};
    constexpr const char* kWidths[] = {"", "width: 100px", "width: 151.5px", "width: 60%",
                                       "display: flex; flex-wrap: wrap"};
    std::mt19937 random(GetParam() + 6000);
    const auto pick = [&random](const auto& from) { return from[random() % std::size(from)]; };
    Page page(parse("<body></body>"));
    paint::Painter painter(*page.document, *page.layout);
    for (int step = 0; step < 12; ++step) {
        std::string body = "<body><div style='" + std::string(pick(kWidths)) + "'>";
        for (int row = 0; row < 12; ++row) {
            body += "<div style='" + std::string(pick(kRowStyles)) + "'>" + pick(kRowTexts) + "</div>";
        }
        body += "</div></body>";

        dom::Element& shown = *page.document->body();
        while (shown.firstChild()) {
            shown.removeChild(*shown.firstChild());
        }
        copyChildren(*parse(body)->body(), shown, *page.document);
        page.update();
        SkBitmap kept = makeBitmap();
        SkCanvas(kept).drawPicture(
            painter.paint(kWidth, kHeight, 1.0f, static_cast<uint64_t>(step) + 1, step == 0).picture);

        Page fresh(parse(body));
        fresh.update();
        SkBitmap expected = makeBitmap();
        SkCanvas(expected).drawPicture(
            paint::Painter(*fresh.document, *fresh.layout).paint(kWidth, kHeight, 1.0f, 1, true).picture);
        ASSERT_EQ(describe(page), describe(fresh)) << "step " << step << "\n" << body;
        ASSERT_EQ(firstMissed(expected, kept, {}, 0), "") << "step " << step << "\n" << body;
    }
}

// What a provider does: every frame is drawn over the one before it, and only where
// the damage is. Blurs and backdrops read pixels around the ones they write.
TEST_P(IncrementalRenderTest, TheDamageAloneBringsTheSurfaceUpToDate) {
    std::mt19937 random(GetParam() + 3000);
    Page page(parse(kStart));
    page.style->addStyleSheet(kNothingRound);
    paint::Painter painter(*page.document, *page.layout);
    SkBitmap surface = makeBitmap();
    std::string history;
    for (int step = 0; step < 60; ++step) {
        page.update();
        const render::DisplayList list =
            painter.paint(kWidth, kHeight, 1.0f, static_cast<uint64_t>(step) + 1, step == 0);
        ASSERT_TRUE(list.picture);
        for (const SkIRect& rect : list.damage.rects()) {
            SkCanvas canvas(surface);
            canvas.clipIRect(rect);
            canvas.drawPicture(list.picture);
        }
        SkBitmap whole = makeBitmap();
        SkCanvas canvas(whole);
        canvas.drawPicture(list.picture);
        // A layer of another size rounds a blur differently.
        ASSERT_EQ(firstMissed(surface, whole, {}, 6), "")
            << describe(list.damage) << "after\n"
            << history << describe(page);
        history += std::to_string(step) + ": " + mutate(*page.document, random) + "\n";
    }
}

// The software provider draws a large area in bands, on several threads at once.
TEST_P(IncrementalRenderTest, InBandsThePictureIsTheSame) {
    std::mt19937 random(GetParam() + 7000);
    Page page(parse(kStart));
    page.style->addStyleSheet(kNothingRound);
    paint::Painter painter(*page.document, *page.layout);
    Crew crew(3);
    const SkISize size = SkISize::Make(kWidth, kHeight);
    size_t mostBands = 0;
    std::string history;
    for (int step = 0; step < 40; ++step) {
        page.update();
        const render::DisplayList list =
            painter.paint(kWidth, kHeight, 1.0f, static_cast<uint64_t>(step) + 1, step == 0);
        const render::FrameDrawing drawing(list, size, {}, nullptr);
        SkBitmap whole = makeBitmap();
        SkCanvas canvas(whole);
        drawing.draw(canvas, SkIRect::MakeSize(size));

        SkBitmap banded = makeBitmap();
        const std::vector<SkIRect> bands = drawing.bands(SkIRect::MakeSize(size), 7);
        mostBands = std::max(mostBands, bands.size());
        crew.run(static_cast<int>(bands.size()), [&](int i) {
            SkCanvas part(banded); // each has a canvas of its own
            drawing.draw(part, bands[static_cast<size_t>(i)]);
        });
        ASSERT_EQ(firstMissed(banded, whole, {}, 6), "") << "after\n" << history << describe(page);
        history += std::to_string(step) + ": " + mutate(*page.document, random) + "\n";
    }
    EXPECT_EQ(mostBands, 7u);
}

// A view keeps the map from frame to frame while nothing says that it is out of date.
TEST_P(IncrementalRenderTest, TheHitMapIsRightWithoutBeingRebuiltInEveryFrame) {
    std::mt19937 random(GetParam() + 5000);
    Page page(parse(kStart));
    page.style->addStyleSheet(".row, .big, .cut { pointer-events: none } .pad, .sel { pointer-events: auto }"
                              ".narrow { overflow: auto; height: 20px }");
    HitMap kept;
    int rebuilt = 0;
    std::string history;
    for (int step = 0; step < 60; ++step) {
        page.update();
        if (page.document->takeHitAreasChanged()) {
            kept.rebuild(page.layout->root());
            ++rebuilt;
        }
        HitMap fresh;
        fresh.rebuild(page.layout->root());
        for (int y = 0; y < kHeight; y += 3) {
            for (int x = 0; x < kWidth; x += 3) {
                const auto px = static_cast<float>(x) + 0.5f;
                const auto py = static_cast<float>(y) + 0.5f;
                ASSERT_EQ(kept.contains(px, py), fresh.contains(px, py))
                    << x << ',' << y << " after\n" << history << describe(page);
            }
        }
        std::vector<dom::Element*> elements;
        collectElements(*page.document->body(), elements);
        layout::LayoutBox* box = elements.empty() ? nullptr : elements[random() % elements.size()]->layoutBox();
        if (box && box->setScroll(0.0f, static_cast<float>(random() % 20))) {
            history += std::to_string(step) + ": scroll\n";
        } else {
            history += std::to_string(step) + ": " + mutate(*page.document, random) + "\n";
        }
    }
    EXPECT_LT(rebuilt, 60) << "some of the changes are only a colour";
}

TEST_P(IncrementalRenderTest, SelectorsMatchAPageBuiltFromScratch) {
    // Each rule sets a property of its own, so that none can hide another.
    constexpr const char* kRules[] = {
        "* + p", "p + span", "div ~ b", ".big + *", "span:only-child", "p:last-child ~ b", "div:empty",
        "span:empty + *", ":empty ~ p", "b:first-child:nth-last-child(n+3) ~ *", "div:first-child > span",
        "p:nth-child(2n) b", "div:last-of-type span", ".pad:hover b", "div:active > *", ".sel:hover ~ span",
        "div:not(:last-child)", ":is(p:hover, .big) b", "span:not(:empty)", ":nth-last-child(2) b"};
    constexpr const char* kProperties[] = {
        "margin-left", "margin-right", "margin-top", "margin-bottom", "padding-left", "padding-right", "padding-top",
        "padding-bottom", "left", "right", "top", "bottom", "width", "height", "min-width", "min-height", "max-width",
        "max-height", "row-gap", "column-gap"};
    static_assert(std::size(kRules) == std::size(kProperties));
    std::string sheet;
    for (size_t i = 0; i < std::size(kRules); ++i) {
        sheet += std::string(kRules[i]) + " { " + kProperties[i] + ": " + std::to_string(i + 3) + "px }\n";
    }
    const auto edges = [](const css::ComputedStyle& style) {
        std::ostringstream out;
        for (const auto* sides : {&style.margin, &style.padding, &style.inset}) {
            for (const css::Length& side : *sides) {
                out << side.value << (side.isAuto() ? "a " : " ");
            }
        }
        for (const css::Length& size : {style.width, style.height, style.minWidth, style.minHeight, style.maxWidth,
                                        style.maxHeight, style.rowGap, style.columnGap}) {
            out << size.value << ' ';
        }
        return out.str();
    };

    std::mt19937 random(GetParam() + 2000);
    RefPtr<dom::Document> document = parse(kStart);
    const ElementStates states;
    document->setElementStateProvider(&states);
    css::StyleEngine engine(*document);
    engine.addStyleSheet(sheet);
    engine.recalcStyles(kWidth, kHeight);
    std::string history;
    for (int step = 0; step < 80; ++step) {
        std::vector<dom::Element*> elements;
        collectElements(*document->body(), elements);
        if (!elements.empty() && random() % 3 == 0) {
            dom::Element& target = *elements[random() % elements.size()];
            const uint8_t state = random() % 2 ? dom::Element::kStateHover : dom::Element::kStateActive;
            target.setState(state, !target.hasState(state));
            history += std::to_string(step) + ": state of " + target.tagName().string() + "\n";
        } else {
            history += std::to_string(step) + ": " + mutate(*document, random) + "\n";
        }
        engine.recalcStyles(kWidth, kHeight);

        std::vector<std::string> incremental;
        elements.clear();
        collectElements(*document->body(), elements);
        for (const dom::Element* element : elements) {
            incremental.push_back(element->computedStyle() ? edges(*element->computedStyle()) : "none");
        }
        engine.invalidateAll();
        engine.recalcStyles(kWidth, kHeight);
        for (size_t i = 0; i < elements.size(); ++i) {
            const css::ComputedStyle* style = elements[i]->computedStyle();
            ASSERT_EQ(incremental[i], style ? edges(*style) : "none")
                << "element " << i << ", " << elements[i]->outerHTML() << " after\n" << history;
        }
    }
}

// Texts that differ in something that only shows when they are painted or placed.
TEST(IncrementalRenderTest, ATextThatIsAlmostTheSameIsShapedAnew) {
    constexpr const char* kPairs[][2] = {
        {"Gold <!-- -->12", "Gold <span style='display: contents; color: #ff0000'>12</span>"},
        {"<span style='line-height: 20px'><b style='line-height: 15px'>12</b></span>",
         "<span style='line-height: 40px'><b style='line-height: 15px'>12</b></span>"},
        {"<span style='display: contents; font-size: 8px'><i class='wide'></i></span> x",
         "<span style='display: contents; font-size: 40px'><i class='wide'></i></span> x"},
        {"x <i class='ib' style='vertical-align: top; height: 30px'></i>",
         "x <i class='ib' style='vertical-align: bottom; height: 30px'></i>"},
        {"<span style='padding-left: 5px'>12</span>", "<span style='padding-left: 9px'>12</span>"},
    };
    for (const auto& pair : kPairs) {
        for (const size_t first : {0, 1}) {
            Page page(parse("<body><div>" + std::string(pair[first]) + "</div></body>"));
            paint::Painter painter(*page.document, *page.layout);
            page.update();
            SkBitmap kept = makeBitmap();
            SkCanvas(kept).drawPicture(painter.paint(kWidth, kHeight, 1.0f, 1, true).picture);

            const std::string body = "<body><div>" + std::string(pair[1 - first]) + "</div></body>";
            dom::Element& shown = *page.document->body();
            shown.removeChild(*shown.firstChild());
            copyChildren(*parse(body)->body(), shown, *page.document);
            page.update();
            kept = makeBitmap();
            SkCanvas(kept).drawPicture(painter.paint(kWidth, kHeight, 1.0f, 2, true).picture);

            Page fresh(parse(body));
            fresh.update();
            SkBitmap expected = makeBitmap();
            SkCanvas(expected).drawPicture(
                paint::Painter(*fresh.document, *fresh.layout).paint(kWidth, kHeight, 1.0f, 1, true).picture);
            EXPECT_EQ(describe(page), describe(fresh)) << body;
            EXPECT_EQ(firstMissed(expected, kept, {}, 0), "") << body;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, IncrementalRenderTest, ::testing::Range(1u, 41u));

TEST(IncrementalRenderTest, ScrollingMovesWhereThePageTakesThePointer) {
    Page page(parse("<body><div id='list'><p></p></div></body>"));
    page.style->addStyleSheet("#list { height: 40px; overflow: auto; pointer-events: none }"
                              "p { margin: 60px 0 0; height: 10px; pointer-events: auto }");
    page.update();
    EXPECT_TRUE(page.document->takeHitAreasChanged());
    HitMap map;
    map.rebuild(page.layout->root());
    EXPECT_FALSE(map.contains(5.0f, 35.0f)) << "it is below the end of the list";
    page.document->getElementById("list")->setAttribute(Atom("style"), "color: red");
    page.update();
    EXPECT_FALSE(page.document->takeHitAreasChanged()) << "a colour moves nothing";
    ASSERT_TRUE(page.document->getElementById("list")->layoutBox()->setScroll(0.0f, 30.0f));
    EXPECT_TRUE(page.document->takeHitAreasChanged());
    map.rebuild(page.layout->root());
    EXPECT_TRUE(map.contains(5.0f, 35.0f));
}

// The painter leaves out what is off the surface and has not changed. These come into
// view by a change somewhere else.
TEST(IncrementalRenderTest, WhatComesOntoTheSurfaceIsPainted) {
    const auto inked = [](const render::DisplayList& list) {
        SkBitmap bitmap = makeBitmap();
        SkCanvas(bitmap).drawPicture(list.picture);
        int count = 0;
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                count += SkColorGetA(bitmap.getColor(x, y)) > 0 ? 1 : 0;
            }
        }
        return count;
    };
    // The text of a fixed box, inside a context that is off the surface itself.
    Page page(parse("<body><div class='off'><div id='fixed'>i</div></div><div id='faded'><div><p></p></div></div></body>"));
    page.style->addStyleSheet(".off { position: absolute; top: -500px; opacity: 0.9 }"
                              "#fixed { position: fixed; left: -30px; top: 20px }"
                              "#faded { opacity: 0 } p { height: 10px; background: red }");
    paint::Painter painter(*page.document, *page.layout);
    page.update();
    EXPECT_EQ(inked(painter.paint(kWidth, kHeight, 1.0f, 1, true)), 0);
    page.update();
    EXPECT_EQ(inked(painter.paint(kWidth, kHeight, 1.0f, 2)), 0);
    static_cast<dom::CharacterData*>(page.document->getElementById("fixed")->firstChild())->setData("a longer text now");
    page.update();
    render::DisplayList list = painter.paint(kWidth, kHeight, 1.0f, 3);
    EXPECT_GT(inked(list), 0);
    EXPECT_FALSE(list.damage.isEmpty());
    page.document->getElementById("fixed")->setAttribute(Atom("style"), "display: none");
    page.document->getElementById("faded")->setAttribute(Atom("style"), "opacity: 1");
    page.update();
    EXPECT_GT(inked(painter.paint(kWidth, kHeight, 1.0f, 4)), kWidth * 9) << "the paragraph, 10 px high";
}

TEST(IncrementalRenderTest, AContextLeavesTheSurfaceAndComesBackWithWhatIsStackedInIt) {
    Page page(parse("<body><div id='mover'><div class='context'><div class='clips'><div class='stacked'></div></div>"
                    "</div></div></body>"));
    page.style->addStyleSheet("div { border: 0 !important; padding: 0 !important } .context { opacity: 0.99 }"
                              ".clips { overflow: hidden; height: 20px }"
                              ".stacked { position: relative; height: 40px; background: #ff0000 }");
    paint::Painter painter(*page.document, *page.layout);
    dom::Element& mover = *page.document->getElementById("mover");
    const auto frame = [&](uint64_t id) {
        page.update();
        render::DisplayList list = painter.paint(kWidth, kHeight, 1.0f, id, id == 1);
        SkBitmap bitmap = makeBitmap();
        SkCanvas(bitmap).drawPicture(list.picture);
        return std::pair(SkColorGetA(bitmap.getColor(50, 10)) > 0, list.damage.contains(50, 10));
    };
    EXPECT_EQ(frame(1), std::pair(true, true));
    mover.setAttribute(Atom("style"), "transform: translateY(-300px)");
    EXPECT_EQ(frame(2), std::pair(false, true)) << "where it was has to be redrawn";
    mover.setAttribute(Atom("style"), "transform: translateY(-400px)");
    EXPECT_EQ(frame(3), std::pair(false, false)) << "but only once";
    mover.setAttribute(Atom("style"), "");
    EXPECT_EQ(frame(4), std::pair(true, true));
}

TEST(IncrementalRenderTest, ABodyThatNoLongerLendsItsBackgroundPaintsItItself) {
    Page page(parse("<body></body>"));
    page.style->addStyleSheet("body { height: 50px; background: #00ff00 }");
    paint::Painter painter(*page.document, *page.layout);
    page.update();
    painter.paint(kWidth, kHeight, 1.0f, 1, true);
    page.document->documentElement()->setAttribute(Atom("style"), "background: #ff0000");
    page.update();
    SkBitmap bitmap = makeBitmap();
    SkCanvas(bitmap).drawPicture(painter.paint(kWidth, kHeight, 1.0f, 2).picture);
    EXPECT_EQ(bitmap.getColor(10, 10), SK_ColorGREEN) << "nothing on <body> has changed";
    EXPECT_EQ(bitmap.getColor(10, 100), SK_ColorRED);
}

TEST(IncrementalRenderTest, AnotherRootFontSizeRepaintsWhatIsSizedInRem) {
    Page page(parse("<body><div id='box'></div></body>"));
    page.style->addStyleSheet("#box { width: 100px; height: 100px; border-radius: 1rem; background: #ff0000 }"
                              ".large { font-size: 50px }");
    paint::Painter painter(*page.document, *page.layout);
    page.update();
    painter.paint(kWidth, kHeight, 1.0f, 1, true);
    page.document->documentElement()->setAttribute(Atom("class"), "large");
    page.update();
    const render::DisplayList list = painter.paint(kWidth, kHeight, 1.0f, 2);
    EXPECT_TRUE(list.damage.contains(8, 8)) << "the corner is rounder now, and the box is where it was";
}

TEST(IncrementalRenderTest, AnUnchangedPageIsNotLaidOutAgain) {
    Page page(parse(kStart));
    page.update();
    EXPECT_TRUE(page.layout->takeWholeTreeChanged());
    const uint16_t before = page.document->dirtyBits();
    EXPECT_EQ(before & (dom::kDirtyStyleMask | dom::kDirtyLayoutMask), 0);
    page.update();
    EXPECT_FALSE(page.layout->takeWholeTreeChanged());
}

TEST(IncrementalRenderTest, AnotherColourIsNoLayout) {
    Page page(parse("<body><p id='plain'>a</p><p id='shadow' style='text-shadow: 1px 1px #000'>b</p>"
                    "<p id='line' class='line'>c</p><p id='cast' style='text-shadow: 1px 1px'>d</p></body>"));
    page.update();
    const auto asksForLayout = [&page](const char* id) {
        page.document->getElementById(id)->setAttribute(Atom("class"), "warm");
        page.style->recalcStyles(static_cast<float>(kWidth), static_cast<float>(kHeight));
        const bool asks = (page.document->dirtyBits() & dom::kDirtyLayoutMask) != 0;
        page.update();
        return asks;
    };
    EXPECT_FALSE(asksForLayout("plain"));
    EXPECT_FALSE(asksForLayout("shadow")) << "it has a colour of its own";
    // The paragraph carries the colours of these.
    EXPECT_TRUE(asksForLayout("line"));
    EXPECT_TRUE(asksForLayout("cast"));
}

TEST(IncrementalRenderTest, AddingARowKeepsTheBoxesOfTheOthers) {
    Page page(parse("<body><div id='list'><p id='a'>a</p><p id='b'>b</p></div></body>"));
    page.update();
    dom::Element* list = page.document->getElementById("list");
    const layout::LayoutBox* a = page.document->getElementById("a")->layoutBox();
    const layout::LayoutBox* b = page.document->getElementById("b")->layoutBox();
    ASSERT_NE(a, nullptr);

    RefPtr<dom::Element> row = page.document->createElement("p");
    list->insertBefore(*row, page.document->getElementById("b"));
    page.update();
    EXPECT_EQ(page.document->getElementById("a")->layoutBox(), a);
    EXPECT_EQ(page.document->getElementById("b")->layoutBox(), b);
    ASSERT_NE(row->layoutBox(), nullptr);
    EXPECT_EQ(list->layoutBox()->children()[1].get(), row->layoutBox());
}
