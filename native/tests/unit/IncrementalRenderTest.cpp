// Style, layout and painting all update in place. These tests change a page at
// random and check after every step that the result is the one a page built from
// scratch would have, so a missed invalidation shows up as a difference here and
// not as a glitch in somebody's game.

#include "TestImages.h"
#include "core/Crew.h"
#include "core/HitMap.h"
#include "core/HostTexture.h"
#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/TextControl.h"
#include "html/LexborHtmlParser.h"
#include "layout/LayoutEngine.h"
#include "paint/Canvas2D.h"
#include "paint/KeptPicture.h"
#include "paint/Painter.h"
#include "render/skia/HostImageCanvas.h"

#include <include/core/SkBitmap.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkPicture.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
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
    void update(float pixelRatio = 1.0f) {
        style->recalcStyles(static_cast<float>(kWidth), static_cast<float>(kHeight));
        layout->layout(static_cast<float>(kWidth), static_cast<float>(kHeight), pixelRatio);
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

std::string describe(const std::vector<render::HostImage>& images) {
    render::DamageRegion places;
    for (const render::HostImage& image : images) {
        places.add(image.boundsPx);
    }
    return std::to_string(images.size()) + " textures, " + describe(places);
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

// One of two pages that go through the same changes: this one draws what did not change
// from the pictures it kept, or records everything in every frame.
class Twin {
public:
    Twin(bool keeps, const std::string& html, const char* sheet = "")
        : page_(parse(html)), painter_(*page_.document, *page_.layout), keeps_(keeps) {
        page_.style->addStyleSheet(sheet);
        page_.document->setHostTextures(&textures_);
        page_.document->setElementStateProvider(&states_);
        page_.style->addStyleSheet(
            ".chip { border-radius: 0.5rem; background: #80ff80; width: 40px; height: 16px }"
            "html.large { font-size: 40px } html.green { background: #c0ffc0 } body.tinted { background: #ffc0c0 }"
            "input, canvas, img { width: 60px; height: 20px } .map { background: url(unity:map); height: 20px }"
            ".quote::before { content: '> '; background: #ffff80 } .quote.warm::before { background: #80ffff }"
            ".masked { mask: url(unity:map) } .ring { outline: 2px solid #ff00ff; outline-offset: 1px }");
    }

    void addStyleSheet(const char* sheet) { page_.style->addStyleSheet(sheet); }
    dom::Document& document() { return *page_.document; }
    HostTextureNames& textures() { return textures_; }

    struct Frame {
        render::DisplayList list;
        SkBitmap bitmap = makeBitmap();
        SkBitmap surface; // with only the damage drawn, over the frame before
    };
    Frame frame(float pixelRatio) {
        page_.update(pixelRatio);
        paint::KeptPicture::setBudget(keeps_ ? paint::KeptPicture::kDefaultBudgetBytes : 0);
        Frame frame;
        frame.list = painter_.paint(kWidth, kHeight, pixelRatio, ++frames_, pixelRatio != pixelRatio_);
        paint::KeptPicture::setBudget(paint::KeptPicture::kDefaultBudgetBytes);
        pixelRatio_ = pixelRatio;
        SkCanvas(frame.bitmap).drawPicture(frame.list.picture);
        SkCanvas surface(surface_);
        scaled_.beginFrame();
        render::drawFrame(surface, frame.list, SkISize::Make(kWidth, kHeight), false,
                          [this](HostTexture&) { return contents_; }, &scaled_);
        frame.surface = makeBitmap();
        SkCanvas(frame.surface).drawImage(surface_.asImage(), 0.0f, 0.0f);
        return frame;
    }
    std::string describe() const { return ::describe(page_); }

private:
    HostTextureNames textures_;
    ElementStates states_;
    Page page_;
    paint::Painter painter_;
    SkBitmap surface_ = makeBitmap();
    render::ScaledImages scaled_{kN32_SkColorType, size_t{1} << 20};
    const sk_sp<SkImage> contents_ = [] { // of every texture
        SkBitmap bitmap;
        bitmap.allocN32Pixels(16, 8);
        bitmap.eraseColor(SK_ColorCYAN);
        return bitmap.asImage();
    }();
    const bool keeps_;
    uint64_t frames_ = 0;
    float pixelRatio_ = 0.0f;
};

// Whether the two made the same of their page, down to the pixel.
::testing::AssertionResult sameFrame(const Twin::Frame& kept, const Twin::Frame& recorded) {
    const auto differ = [] { return ::testing::AssertionFailure(); };
    if (const std::string pixel = firstMissed(recorded.bitmap, kept.bitmap, {}, 0); !pixel.empty()) {
        return differ() << pixel;
    }
    if (describe(kept.list.damage) != describe(recorded.list.damage)) {
        return differ() << describe(kept.list.damage) << "instead of " << describe(recorded.list.damage);
    }
    if (kept.list.backdrops != recorded.list.backdrops) {
        return differ() << kept.list.backdrops.size() << " backdrops, " << recorded.list.backdrops.size();
    }
    const auto same = [](const render::HostImage& a, const render::HostImage& b) {
        return a.texture == b.texture && a.boundsPx == b.boundsPx;
    };
    if (!std::equal(kept.list.hostImages.begin(), kept.list.hostImages.end(), recorded.list.hostImages.begin(),
                    recorded.list.hostImages.end(), same)) {
        return differ() << describe(kept.list.hostImages) << "instead of " << describe(recorded.list.hostImages);
    }
    if (const std::string pixel = firstMissed(recorded.surface, kept.surface, {}, 0); !pixel.empty()) {
        return differ() << "on the surface " << pixel;
    }
    return ::testing::AssertionSuccess();
}

// Sets the style of one element after the other, each before a frame.
struct Restyle {
    const char* id;
    const char* style;
};
void expectSameFrames(const char* sheet, const std::string& body, std::initializer_list<Restyle> changes,
                      const std::shared_ptr<HostTexture>& texture = nullptr) {
    Twin keeps(true, "<body>" + body + "</body>", sheet);
    Twin records(false, "<body>" + body + "</body>", sheet);
    for (Twin* twin : {&keeps, &records}) { // a wrapper with a border would damage what is in it
        twin->addStyleSheet("div { border: 0 !important; padding: 0 !important }");
        twin->textures().set("map", texture);
    }
    for (int i = 0; i < 3; ++i) { // the second one makes the pictures, the third draws them
        ASSERT_TRUE(sameFrame(keeps.frame(1.0f), records.frame(1.0f)));
    }
    for (const Restyle& change : changes) {
        for (Twin* twin : {&keeps, &records}) {
            twin->document().getElementById(change.id)->setAttribute(Atom("style"), change.style);
        }
        ASSERT_TRUE(sameFrame(keeps.frame(1.0f), records.frame(1.0f))) << change.id << ": " << change.style;
    }
}

// Enough of them that a stacking context paints them in runs.
std::string cells(int count) {
    std::string html = "<div class='cells'>";
    for (int i = 0; i < count; ++i) {
        html += "<div class='cell'><b>" + std::to_string(i % 10) + "</b></div>";
    }
    return html + "</div>";
}

// What changes a frame and is no edit of the document, as the engine does it.
std::string disturb(Twin& twin, std::mt19937& random, const std::shared_ptr<HostTexture>& texture) {
    const auto pick = [&random](size_t count) { return static_cast<size_t>(random() % count); };
    dom::Document& document = twin.document();
    dom::Element& body = *document.body();
    std::vector<dom::Element*> elements;
    collectElements(body, elements);
    dom::Element& target = elements.empty() ? body : *elements[pick(elements.size())];
    const std::string where = target.tagName().string() + "." + target.getAttributeOrEmpty(Atom("class"));
    // One of the elements with this tag, sometimes a new one.
    const auto some = [&](const char* tag) -> dom::Element& {
        std::vector<dom::Element*> found;
        for (dom::Element* element : elements) {
            if (element->tagName().string() == tag) {
                found.push_back(element);
            }
        }
        if (!found.empty() && (found.size() > 2 || pick(3) != 0)) {
            return *found[pick(found.size())];
        }
        RefPtr<dom::Element> fresh = document.createElement(tag);
        dom::Element& parent = target.isTextControl() || target.tagName().string() == "canvas" ||
                                       target.tagName().string() == "img"
                                   ? body
                                   : target;
        parent.appendChild(*fresh);
        return *fresh;
    };
    const auto setClass = [](dom::Element& element, const char* name, bool on) {
        element.setAttribute(Atom("class"), on ? name : "");
    };

    switch (pick(16)) {
    case 0: { // the caret, the selection and the focus
        dom::Element& input = some("input");
        dom::TextControl& control = input.ensureTextControl();
        if (control.empty()) {
            input.setAttribute(Atom("value"), "some text");
        }
        const size_t length = control.text().size();
        control.setSelection(pick(length + 1), pick(length + 1));
        input.markDirty(dom::kDirtyPaintSelf);
        input.setState(dom::Element::kStateFocus, pick(4) != 0);
        return "caret in input." + input.getAttributeOrEmpty(Atom("class"));
    }
    case 1:
    case 2: { // a script draws
        dom::Element& canvas = some("canvas");
        if (!canvas.canvasContext()) {
            canvas.setAttribute(Atom("width"), "30");
            canvas.setAttribute(Atom("height"), "10");
            canvas.setCanvasContext(std::make_unique<paint::Canvas2D>(canvas));
        }
        auto& context = static_cast<paint::Canvas2D&>(*canvas.canvasContext());
        if (pick(8) == 0) {
            canvas.setAttribute(Atom("width"), std::to_string(20 + pick(20)));
            context.reset(dom::canvasSize(canvas));
        } else {
            context.fillRect(static_cast<float>(pick(30)), static_cast<float>(pick(10)), 7.0f, 4.0f);
        }
        return "canvas";
    }
    case 3: { // another picture
        static const std::string red = test::pngDataUrl(SK_ColorRED, 4, 4);
        static const std::string blue = test::pngDataUrl(SK_ColorBLUE, 8, 4);
        const std::string* sources[] = {&red, &blue};
        some("img").setAttribute(Atom("src"), *sources[pick(2)]);
        return "src of an img";
    }
    case 4: // a texture of the host, by an element of its own or by a style
        if (pick(2) == 0) {
            some("img").setAttribute(Atom("src"), "unity:map");
        } else {
            setClass(target, pick(3) == 0 ? "masked" : "map", true);
        }
        return "texture in " + where;
    case 5: { // which the host sets or takes away, see View::applyHostTextures()
        twin.textures().set("map", pick(3) == 0 ? nullptr : texture);
        twin.textures().takeChanged();
        for (dom::Element* element : elements) {
            if (element->getAttributeOrEmpty(Atom("src")) == "unity:map") {
                element->markDirty(dom::kDirtyLayout | dom::kDirtyPaintSelf);
            }
            const std::string classes = element->getAttributeOrEmpty(Atom("class"));
            if (classes.find("map") != std::string::npos) {
                element->markDirty(dom::kDirtyPaintSelf);
            }
            if (classes.find("masked") != std::string::npos) {
                element->markDirty(dom::kDirtyPaintChildren);
            }
        }
        return "the host sets the texture";
    }
    case 6: // the pointer over a scrollbar
        for (dom::Element* element : elements) {
            if (element->layoutBox() && element->layoutBox()->scrollsVertically()) {
                element->layoutBox()->setActiveScrollbars(
                    element->layoutBox()->activeScrollbars() ^ layout::LayoutBox::kScrollbarVertical);
                element->markDirty(dom::kDirtyPaintSelf);
                return "hover on a scrollbar";
            }
        }
        return "no scrollbar";
    case 7:
        setClass(*document.documentElement(), "large", pick(2) == 0);
        return "font size of the root";
    case 8:
        setClass(*document.documentElement(), "green", pick(2) == 0);
        return "background of the root";
    case 9:
        setClass(body, "tinted", pick(2) == 0);
        return "background of the body";
    case 10: {
        const char* name = pick(2) == 0 ? "chip" : pick(2) == 0 ? "quote" : "quote warm";
        setClass(target, name, true);
        return "class of " + where + " -> " + name;
    }
    case 11:
        setClass(target, "ring", true);
        return "outline of " + where;
    default: { // a step of an animation
        const std::string amount = std::to_string(pick(10));
        const std::string styles[] = {"opacity: 0." + amount, "transform: translate(" + amount + "px, 3px)",
                                      "transform: rotate(" + amount + "deg)", "opacity: 1",
                                      "transform: translateX(-" + amount + "0px); opacity: 0.7"};
        target.setAttribute(Atom("style"), styles[pick(std::size(styles))]);
        return "animates " + where + ": " + target.getAttributeOrEmpty(Atom("style"));
    }
    }
}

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

// What a percentage of a height counts and where a positioned box stands depend on the
// boxes around it, whose styles change without a word to the box itself. So does whether a
// flex-basis is what the content needs. There is no calc() in a width: in a box that is as
// wide as its content the two follow each other, and where they stop is not always the same.
TEST_P(IncrementalRenderTest, HeightsAndPlacesFollowTheBoxesAround) {
    constexpr const char* kStyles[] = {"",
                                       "height: 50%",
                                       "height: 100%",
                                       "height: calc(50% - 3px)",
                                       "height: 70px",
                                       "min-height: 60px",
                                       "flex-grow: 1",
                                       "min-height: 0; overflow: hidden",
                                       "aspect-ratio: 2; width: 50px",
                                       "align-self: flex-end",
                                       "margin: auto",
                                       "display: flex",
                                       "display: flex; align-items: center; height: 60px",
                                       "display: flex; flex-direction: column",
                                       "display: flex; flex-direction: column; height: 80px",
                                       "display: inline-block",
                                       "display: inline",
                                       "display: none",
                                       "overflow: auto; height: 90px",
                                       "position: relative; padding: 3px",
                                       "position: absolute",
                                       "position: absolute; height: 50%",
                                       "position: absolute; top: 5px; bottom: 7px",
                                       "position: absolute; display: inline; left: 4px",
                                       "position: absolute; margin: 3px 0 0 2px; right: 8px",
                                       "position: fixed; left: 9px",
                                       "position: fixed",
                                       "flex: 1",
                                       "flex: 1 1 0px",
                                       "flex: 1; overflow: hidden",
                                       "flex: 0 1 40%; height: 30px",
                                       "min-height: 50%",
                                       "min-height: 100%",
                                       "min-height: calc(50% - 5px)",
                                       "max-height: 50%; height: 120px",
                                       "min-width: 50%",
                                       "min-width: 100%",
                                       "max-width: 40%",
                                       "display: flex; width: 150px",
                                       "display: flex; width: 50%; flex-wrap: wrap"};
    std::mt19937 random(GetParam() + 8000);
    const auto pick = [&random](size_t count) { return static_cast<size_t>(random() % count); };
    Page page(parse("<body><div>a<div><div>b</div>c</div></div><div><div><div>d</div></div><span>e</span></div></body>"));
    std::string history;
    for (int step = 0; step < 60; ++step) {
        for (size_t edits = 1 + pick(3); edits > 0; --edits) {
            std::vector<dom::Element*> elements;
            collectElements(*page.document->body(), elements);
            dom::Element& target = elements.empty() ? *page.document->body() : *elements[pick(elements.size())];
            std::string edit = "text";
            if (const size_t what = pick(12); elements.empty() || (what == 0 && elements.size() < 14)) {
                RefPtr<dom::Element> child = page.document->createElement(pick(3) == 0 ? "span" : "div");
                child->appendChild(*page.document->createTextNode("new"));
                target.insertBefore(*child, target.childAt(pick(target.childCount() + 1)));
                edit = "insert";
            } else if (what == 1 && elements.size() > 6) {
                target.parentNode()->removeChild(target);
                edit = "remove";
            } else if (what == 2 && target.firstChild() && target.firstChild()->isText()) {
                static_cast<dom::CharacterData*>(target.firstChild())->setData(kTexts[pick(std::size(kTexts))]);
            } else {
                edit = kStyles[pick(std::size(kStyles))];
                target.setAttribute(Atom("style"), edit);
            }
            history += std::to_string(step) + ": " + edit + " -> " + page.document->body()->outerHTML() + "\n";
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

// What did not change is drawn from pictures of earlier frames. Neither the frame nor its
// damage may tell.
TEST_P(IncrementalRenderTest, AFrameFromKeptPicturesIsTheFrameRecordedAnew) {
    std::mt19937 random(GetParam() + 5000);
    std::mt19937 same = random;
    HostTextures host;
    const std::shared_ptr<HostTexture> texture = host.create(16, 8, nullptr);
    // Cells of a grid, each with something on top of it, in every other page.
    std::string start = kStart;
    if (GetParam() % 2 == 0) {
        start.insert(start.find("</body>"), cells(45));
    }
    const char* sheet = ".cells { display: flex; flex-wrap: wrap; gap: 1px } .cell { position: relative; width: 14px;"
                        "height: 14px; background: #ffd0a0 } .cell b { position: absolute; right: 0; font-size: 8px }";
    Twin keeps(true, start, sheet);
    Twin records(false, start, sheet);
    float pixelRatio = 1.0f;
    std::string history;
    for (int step = 0; step < 60; ++step) {
        const Twin::Frame kept = keeps.frame(pixelRatio);
        const Twin::Frame recorded = records.frame(pixelRatio);
        ASSERT_TRUE(sameFrame(kept, recorded)) << "after\n" << history << keeps.describe();

        const auto change = [&](Twin& twin, std::mt19937& numbers) {
            return numbers() % 2 ? mutate(twin.document(), numbers) : disturb(twin, numbers, texture);
        };
        const std::string done = change(keeps, random);
        ASSERT_EQ(done, change(records, same));
        history += std::to_string(step) + ": " + done + "\n";
        if (random() % 40 == 0) {
            pixelRatio = pixelRatio == 1.0f ? 1.5f : 1.0f;
            history += "another pixel ratio\n";
        }
        same = random;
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
    Page page(parse("<body><p class='pad'>a</p><p class='pad'>b</p></body>"));
    page.style->addStyleSheet("body { height: 50px; background: #00ff00 }");
    paint::Painter painter(*page.document, *page.layout);
    page.update();
    painter.paint(kWidth, kHeight, 1.0f, 1, true);
    // Nothing on <body> changes, so that there is a picture of it by the last frame.
    SkBitmap bitmap = makeBitmap();
    uint64_t frames = 1;
    for (const char* style : {"outline: 1px solid #0000ff", "outline: none", "background: #ff0000"}) {
        page.document->documentElement()->setAttribute(Atom("style"), style);
        page.update();
        bitmap = makeBitmap();
        SkCanvas(bitmap).drawPicture(painter.paint(kWidth, kHeight, 1.0f, ++frames).picture);
        EXPECT_EQ(bitmap.getColor(100, 10), SK_ColorGREEN) << style;
    }
    EXPECT_EQ(bitmap.getColor(100, 100), SK_ColorRED);
}

TEST(IncrementalRenderTest, WhatDoesNotChangeIsKeptAsAPicture) {
    std::string body = "<p id='counter'>0</p><main id='rest'><div>" + cells(100) + "</div><section>";
    for (int i = 0; i < 100; ++i) {
        body += "<p>text</p>";
    }
    Page page(parse("<body>" + body + "</section></main></body>"));
    page.style->addStyleSheet("p, div { margin: 0; border: 0 !important; padding: 0 !important }"
                              ".cells, section { display: flex; flex-wrap: wrap }"
                              ".cell, section p { width: 14px; height: 6px; font-size: 5px }"
                              ".cell { position: relative; background: #ffd0a0 }"
                              "main { display: block; transform: translateX(1px) }");
    paint::Painter painter(*page.document, *page.layout);
    uint64_t frames = 0;
    const auto frame = [&] {
        page.document->getElementById("counter")->setAttribute(Atom("style"), frames % 2 ? "color: red" : "");
        page.update();
        ++frames;
        return painter.paint(kWidth, kHeight, 1.0f, frames, frames == 1).picture;
    };
    const size_t before = paint::KeptPicture::totalBytes();
    const int everything = frame()->approximateOpCount();
    EXPECT_EQ(paint::KeptPicture::totalBytes(), before) << "it may look different in the next frame";
    frame();
    EXPECT_GT(paint::KeptPicture::totalBytes(), before);
    const sk_sp<SkPicture> third = frame();
    EXPECT_LT(third->approximateOpCount(), everything / 10);
    EXPECT_EQ(third->approximateOpCount(true), frame()->approximateOpCount(true));

    // No room for any: everything is recorded again.
    paint::KeptPicture::setBudget(0);
    page.document->body()->setAttribute(Atom("style"), "color: blue");
    EXPECT_GE(frame()->approximateOpCount(), everything);
    paint::KeptPicture::setBudget(paint::KeptPicture::kDefaultBudgetBytes);
    // Nor is one kept of what does not show.
    for (const char* style : {"transform: translateY(-1000px)", "opacity: 0"}) {
        page.document->getElementById("rest")->setAttribute(Atom("style"), "");
        for (int i = 0; i < 3; ++i) {
            frame();
        }
        EXPECT_GT(paint::KeptPicture::totalBytes(), before);
        page.document->getElementById("rest")->setAttribute(Atom("style"), style);
        frame();
        frame();
        EXPECT_EQ(paint::KeptPicture::totalBytes(), before) << style;
        EXPECT_LT(frame()->approximateOpCount(true), 20) << style;
    }
}

TEST(IncrementalRenderTest, AKeptPictureIsCutByTheClipOfNow) {
    // Neither wrapper paints anything itself, and the panel stays where it is.
    const char* sheet = ".clip { overflow: hidden; height: 100px; border-radius: 0 }"
                        "#panel { position: absolute; left: 10px; top: 10px; width: 60px; height: 40px; background: red }"
                        "#panel p { margin: 5px; height: 20px; background: blue }"
                        "#shadow { filter: drop-shadow(0 20px 0 #00ff00) }";
    expectSameFrames(sheet, "<div id='clip' class='clip'><div id='panel'><p></p></div></div>",
                     {{"clip", "height: 99px"}, {"clip", "height: 30px"}, {"clip", "height: 80px"}});
    // The shadow is cut and the panel is not.
    expectSameFrames(sheet, "<div id='clip' class='clip'><div id='shadow'><div id='panel'><p></p></div></div></div>",
                     {{"clip", "height: 99px"}, {"clip", "height: 60px"}, {"clip", "height: 80px"}});
}

TEST(IncrementalRenderTest, WhatIsPartlyOffTheSurfaceIsNotKeptWithoutTheRest) {
    expectSameFrames("#panel { width: 60px } #panel p { margin: 0; height: 20px; background: blue }",
                     "<div id='mover'><div id='panel'><p id='first'></p><p></p><p></p></div></div>",
                     {{"first", "background: red"}, {"mover", "transform: translateY(210px)"}, {"mover", ""},
                      {"first", ""}, {"mover", "transform: translateY(190px)"}, {"mover", "transform: translateY(150px)"}});
}

TEST(IncrementalRenderTest, AKeptPictureHasWhatIsStackedInTheBox) {
    // The mark is painted by the root as long as the panel is no stacking context.
    expectSameFrames("#panel { width: 60px; height: 40px; background: red } #panel p { height: 10px; background: blue }"
                     "#mark { position: absolute; left: 100px; top: 100px; width: 20px; height: 20px; background: green }",
                     "<i id='other'></i><div id='panel'><p></p><div id='mark'></div></div>",
                     {{"other", "color: red"}, {"panel", "opacity: 0.5"}, {"panel", "opacity: 0.4"}, {"panel", "opacity: 0.3"}, {"other", ""},
                      {"panel", ""}, {"other", "color: red"}, {"mark", "top: 90px"}});
}

TEST(IncrementalRenderTest, AKeptPictureHasNoBackdrop) {
    const char* sheet = "#panel { width: 60px; height: 40px; background: red } #under { height: 30px; background: blue }"
                        "#glass { backdrop-filter: invert(1); height: 20px; margin-top: -20px }";
    expectSameFrames(sheet, "<div id='under'></div><div id='panel'><div id='glass'></div><p>a</p></div>",
                     {{"under", "background: green"}, {"under", "background: yellow"}, {"under", "background: red"}});
}

TEST(IncrementalRenderTest, AKeptPictureShowsATextureOfTheHostWhereItIsNow) {
    HostTextures host;
    const std::shared_ptr<HostTexture> texture = host.create(16, 8, nullptr);
    expectSameFrames("#panel { width: 90px; height: 60px; background: red }",
                     "<i id='other'></i><div id='panel'><img src='unity:map'><p class='map'></p></div>",
                     {{"other", "color: red"}, {"panel", "transform: translateX(50px)"}, {"other", ""},
                      {"panel", "transform: translate(290px, 20px)"}, {"panel", "transform: translateX(300px)"},
                      {"panel", "transform: translateX(10px)"}, {"other", "color: red"}},
                     texture);
}

TEST(IncrementalRenderTest, NothingIsKeptOfWhatWasScrolledBy) {
    std::string rows;
    for (int i = 0; i < 200; ++i) {
        rows += "<div class='row pad'><span class='pad'>a</span><span class='pad'>b</span></div>";
    }
    Page page(parse("<body><div id='list' class='list'>" + rows + "</div></body>"));
    page.style->addStyleSheet("#list { height: 200px }");
    paint::Painter painter(*page.document, *page.layout);
    dom::Element& list = *page.document->getElementById("list");
    const size_t before = paint::KeptPicture::totalBytes();
    size_t most = 0;
    for (int i = 0; i < 100; ++i) {
        page.update();
        painter.paint(kWidth, kHeight, 1.0f, static_cast<uint64_t>(i) + 1, i == 0);
        const size_t bytes = paint::KeptPicture::totalBytes() - before;
        if (i < 10) {
            most = std::max(most, bytes);
        } else {
            ASSERT_LE(bytes, most * 3 / 2) << "at row " << i;
        }
        ASSERT_TRUE(list.layoutBox()->setScroll(0.0f, static_cast<float>(i + 1) * 20.0f));
        list.markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
    }
    EXPECT_GT(most, 0u);
}

TEST(IncrementalRenderTest, BoxesAreKeptInRunsOnlyWhereNothingBetweenClipsThem) {
    const char* sheet = ".cells { display: flex; flex-wrap: wrap; width: 200px } .cell { position: relative; width: 20px;"
                        "height: 20px; background: #ffd0a0 } .cell b { position: absolute; right: 0; font-size: 8px }"
                        "#around { height: 90px }";
    const std::string body = "<div id='around'>" + cells(40) + "</div>";
    expectSameFrames(sheet, body, {{"around", "overflow: hidden"}, {"around", "overflow: hidden; height: 50px"},
                                   {"around", "overflow: hidden; height: 30px"}, {"around", "overflow: hidden"},
                                   {"around", ""}, {"around", "z-index: 1"}, {"around", "z-index: 2"}});
    // One that goes is not in the way of the others, which are in other runs then.
    std::string marks = "<i id='other'></i>";
    for (int i = 0; i < 40; ++i) {
        marks += "<div class='mark' id='m" + std::to_string(i) + "' style='left: " + std::to_string(i * 7) + "px'></div>";
    }
    expectSameFrames(".mark { position: absolute; top: 20px; width: 9px; height: 9px; background: #ffd0a0 }", marks,
                     {{"other", "color: red"}, {"m3", "display: none"}, {"other", ""}, {"m30", "display: none"},
                      {"m3", "left: 40px; background: blue"}});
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

TEST(IncrementalRenderTest, WhatShapesTheInsideOfABoxRepaintsItWhenTheBoxGrows) {
    // The <p> stays where it is, and the box has nothing of its own to paint. Its width is
    // what <i> leaves it.
    const std::pair<const char*, const char*> boxes[] = {
        {"mask: linear-gradient(to right, black, transparent)", "width: 40px"},
        {"clip-path: polygon(0 0, 100% 0, 0 100%)", "width: 40px"},
        {"overflow: hidden; border-radius: 20px", "width: 150px"},
    };
    for (const auto& [shape, size] : boxes) {
        Page page(parse("<body><div id='row'><div id='box'><p></p></div><i id='rest'></i></div></body>"));
        page.style->addStyleSheet("div { border: 0 !important; padding: 0 !important; background: none !important }"
                                  "#row { display: flex; width: 200px } i { width: 120px } p { width: 40px; height: 20px; margin: 0; "
                                  "background: blue } #box { flex: 1; height: 40px; " + std::string(shape) + " }");
        paint::Painter painter(*page.document, *page.layout);
        SkBitmap before = makeBitmap();
        for (uint64_t frame = 1; frame <= 4; ++frame) {
            page.update();
            const render::DisplayList list = painter.paint(kWidth, kHeight, 1.0f, frame, frame == 1);
            SkBitmap after = makeBitmap();
            SkCanvas(after).drawPicture(list.picture);
            EXPECT_EQ(firstMissed(before, after, list.damage), "") << shape << ", frame " << frame;
            before = after;
            if (frame == 3) { // the box has a kept picture by now
                page.document->getElementById("rest")->setAttribute(Atom("style"), size);
            }
        }
    }
}

TEST(IncrementalRenderTest, BlanksThatStickOutOfABoxHaveABackgroundThatGoes) {
    for (const char* space : {"normal", "pre-wrap", "pre"}) {
        Page page(parse("<body><div id='box'><b id='mark'>aaa            \nb            </b></div></body>"));
        page.style->addStyleSheet("#box { border: 0; width: 30px; white-space: " + std::string(space) + " } #mark { background: red }");
        paint::Painter painter(*page.document, *page.layout);
        page.update();
        SkBitmap before = makeBitmap();
        SkCanvas(before).drawPicture(painter.paint(kWidth, kHeight, 1.0f, 1, true).picture);
        page.document->getElementById("mark")->setAttribute(Atom("style"), "background: none");
        page.update();
        const render::DisplayList list = painter.paint(kWidth, kHeight, 1.0f, 2, false);
        SkBitmap after = makeBitmap();
        SkCanvas(after).drawPicture(list.picture);
        EXPECT_EQ(firstMissed(before, after, list.damage), "") << space;
    }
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
