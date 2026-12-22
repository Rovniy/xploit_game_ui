// A page lives long: scripts, the pointer, the keyboard, the clock and the game change
// it in every order, and the engine updates styles, boxes, texts and pixels in place.
// These tests do such things to a view at random, and compare what it shows
//   - with the same page when all of it is drawn anew: a difference is a repaint that is
//     missing, or something the painter has kept for too long;
//   - with the page of another view that was made from its HTML: a difference is a style
//     or a box that is out of date.
// IncrementalRenderTest does this for the parts of the engine. Here everything that
// moves between frames takes part: transitions, input, focus, text controls, canvases,
// textures of the game, pictures, fonts, the size of the view.
//
// To look for more than the few seeds of every run: XGU_LIVE_SEEDS=100-2000.

#include "TestDirectory.h"
#include "TestImages.h"
#include "core/Runtime.h"
#include "core/View.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/TextControl.h"
#include "layout/LayoutBox.h"
#include "layout/LayoutEngine.h"
#include "paint/ImageCache.h"
#include "paint/KeptPicture.h"
#include "render/RenderSystem.h"
#include "text/InlineContent.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using xgu::dom::Element;

// The rasteriser smooths curves, turned glyphs and the ends of a blur a little
// differently at the edge of a clip, so nothing is round here and nothing turned.
constexpr const char* kStyleSheet = R"css(
    html, body { margin: 0 }
    body { font: 12px Consolas, monospace; color: #202020; height: 230px }
    .row { display: flex; gap: 3px }
    .col { display: flex; flex-direction: column; align-items: flex-start }
    .grid { display: grid; grid-template-columns: 1fr 2fr; gap: 2px }
    .pad { padding: 4px 6px; background: #e0e0ff }
    .list { overflow: auto; height: 40px; scrollbar-width: none }
    .bars { overflow: auto; height: 50px; width: 120px }
    .wide { width: 400px; height: 30px; background: linear-gradient(to right, #ff0000, #0000ff) }
    .tall { height: 120px; border-left: 3px solid #00a000 }
    .clip { overflow: hidden; height: 25px }
    .abs { position: absolute; left: 40px; top: 30px }
    .fix { position: fixed; right: 5px; bottom: 5px }
    .rel { position: relative; left: 5px; top: 3px }
    .top { position: relative; z-index: 3; background: #ffff00 }
    .mid { position: relative; z-index: 1; background: #c0ffc0 }
    .under { position: relative; z-index: -1; background: #00ffff }
    .fade { opacity: 0.5 }
    .gone { opacity: 0 }
    .hide { display: none }
    .ghost { visibility: hidden }
    .seen { visibility: visible }
    .contents { display: contents }
    .move { transform: translate(7px, 5px) }
    .grow { transform: scale(2); transform-origin: 0 0 }
    .away { transform: translateY(-300px) }
    .shadow { box-shadow: 3px 3px 6px 1px #000000; text-shadow: 2px 2px 3px #00ff00 }
    .inset { box-shadow: inset 0 2px 4px #800080, 0 0 0 2px #00ffff }
    .blur { filter: blur(2px) }
    .drop { filter: drop-shadow(5px -4px 2px #00ff00) saturate(0.5) }
    .glass { backdrop-filter: blur(3px) invert(1) }
    .mask { mask: linear-gradient(to right, #000000, transparent 90%) }
    .cut { clip-path: polygon(5px 0, 90% 0, 90% 100%, 5px 100%) }
    .pic1 { background: url(PIC0) center / cover }
    .pic2 { background: url(PIC1); height: 30px }
    .pic3 { background: url(PIC0) no-repeat right bottom, linear-gradient(#ffffff, #808080) }
    .pic4 { mask-image: url(PIC2); background: #c04000; min-height: 20px }
    .game { background: url(unity:t0) 0 0 / 20px 20px; min-height: 24px }
    .gamemask { mask: url(unity:t1) 0 0 / 30px 30px; background: #004080 }
    .ib { display: inline-block; width: 30px; height: 12px; margin: 2px; background: #808080 }
    .cut-off { white-space: nowrap; overflow: hidden; text-overflow: ellipsis; width: 60px }
    .line { text-decoration: underline; letter-spacing: 1px }
    .big { font-size: 18px }
    .rem { font-size: 1.5rem; padding: 0.2em }
    .view { width: 30vw; font-size: 6vh; background: #ffd0ff }
    .warm { color: #c04000 }
    .vars { --c: #123456; --w: 60px }
    .uses { color: var(--c, #ff00ff); max-width: var(--w, 90px) }
    /* No other size: what moves away from under the pointer comes back, for ever. */
    .hot:hover { background: #ffff80; color: #0000ff }
    .press:active { background: #ff8080 }
    :focus { outline: 2px solid #ff00ff }
    .within:focus-within { background: #ddffff; padding-left: 3px }
    .slow { transition: all 0.3s linear }
    .soft { transition: background-color 0.4s, opacity 0.2s linear, transform 0.3s, left 0.3s }
    .anim { animation: come 0.5s linear both }
    .size { animation: size 0.4s linear }
    @keyframes come { from { opacity: 0; transform: translateX(50px) } to { opacity: 1; transform: translateX(3px) } }
    @keyframes size { from { width: 10px; background-color: #ff0000 } to { width: 90px; background-color: #00ff00 } }
    .bef::before { content: "b"; background: #ffcc00 }
    .aft::after { content: attr(class); color: #008080; display: block }
    .late { font-family: Late, Consolas, monospace }
    .big2 { font-size: 40px }
    @media (min-width: 300px) { .mq { color: #0000ff; border: 1px solid } }
    @media (resolution >= 1.5dppx) { .mq { background: #ffeecc } }
    button { border-radius: 0 }
    input, textarea { width: 60px; border: 1px solid #404040; border-radius: 0; font: inherit; padding: 1px }
    input:checked + * { background: #90ee90 }
    :placeholder-shown { background: #eeeeee }
    :disabled { color: #a0a0a0 }
    div:first-child { border-top: 2px solid #008000 }
    div:nth-child(2n+1) { padding-left: 2px }
    .sel ~ div { background: #ffe0e0 }
    .sel + div { margin-top: 7px }
    canvas { background: #f0fff0 }
    .areas { display: grid; grid-template: "a a b" auto "c d b" minmax(20px, auto) / 1fr 50px auto; grid-auto-flow: dense }
    .areas > :nth-child(2) { grid-area: b }
    .areas > :nth-child(4) { grid-column: span 2 }
    .wrap { display: flex; flex-wrap: wrap; justify-content: space-between; align-items: center }
    .fit { width: fit-content; height: fit-content; background: #e0c0ff }
    .fills { margin: 0 auto; max-width: 150px; background: #c0e0c0 }
    .one { flex: 1 1 30px; min-width: 0 }
    .out { outline: 3px solid #800000; outline-offset: -5px }
    .far { outline: 2px solid #008080; outline-offset: 6px }
    div.calc { width: calc(50% - 10px); min-height: 10px }
    .half { flex: 0 1 50% }
    .many { position: relative; display: flex; flex-wrap: wrap; width: 130px }
    .many i { position: relative; width: 12px; height: 7px; background: #4080c0 }
    .many i:nth-child(11n) { z-index: 1; background: #c04040 }
    .many i:nth-child(13n) { z-index: -1; outline: 1px solid #00ff00 }
    .many i:hover { background: #ffffff }
    .pulse { animation: pulse 0.3s linear 5 alternate }
    @keyframes pulse { from { opacity: 0.2; transform: translateX(0) } to { opacity: 1; transform: translateX(20px) } }
    .vmid { vertical-align: middle; line-height: 2 }
    .right { text-align: right; text-transform: uppercase }
    .pre { white-space: pre-wrap; text-align: center }
    .port { clip-path: inset(2px 10px 4px 3px) }
    .thin { overflow: auto; scrollbar-width: thin; scrollbar-color: #ff0000 #00ff00; height: 36px }
    .deaf { pointer-events: none }
    .ratio { aspect-ratio: 3; width: 60px; object-fit: contain; border: 3px double #000080 }
    .over { background: url(unity:t0) 3px 0 / 10px 10px no-repeat, url(PIC1) repeat-x, #d0d0d0 }
    .neg { margin: -6px 0 0 -4px; background: rgba(255, 0, 0, 0.4) }
    .leaf { position: absolute; inset: 50% 10px auto auto; z-index: auto; background: rgba(0, 0, 255, 0.4) }
    .haze { animation: haze 0.6s ease-in-out both }
    .slide { animation: slide 0.4s ease-in 0.1s 2 alternate }
    @keyframes haze { from { filter: blur(4px) hue-rotate(90deg); clip-path: inset(0 60px 0 0) } 50% { opacity: 0.3 } to { filter: blur(0); clip-path: inset(0 0 0 0) } }
    @keyframes slide { to { left: 30px; top: 12px; margin-left: 9px; color: #ff0000 } }
    .hot:hover > * { background: #ffc0ff }
    .hot:hover::after { background: #ffffff; color: #ff0000 }
    .list > :not(.pad):nth-last-child(2) { background: #c8c8ff }
    [data-drawn] { border: 1px solid #0000ff }
    :empty { min-height: 3px; min-width: 3px }
    .extra .pad { background: #ffe0c0; padding: 1px }
    .extra > div > div { margin-left: 4px }
)css";

constexpr const char* kClasses[] = {
    "row",   "col",   "grid", "pad",   "list",   "list",   "bars",  "wide",   "tall",   "clip",   "abs",   "abs",
    "fix",   "rel",   "top",  "mid",   "under",  "fade",   "gone",  "hide",   "ghost",  "seen",   "contents",
    "move",  "grow",  "away", "shadow", "inset", "blur",   "drop",  "glass",  "mask",   "cut",    "pic1",  "pic2",
    "pic3",  "pic4",  "game", "gamemask", "ib",  "cut-off", "line", "big",    "rem",    "view",   "warm",  "vars",
    "uses",  "hot",   "hot",  "press", "within", "slow",   "slow",  "soft",   "anim",   "size",   "bef",   "aft",
    "late",  "big2",  "mq",   "sel",  "areas",  "wrap",   "one",   "half",   "out",    "far",    "calc",  "vmid",   "pulse",
    "right", "pre",   "port", "thin", "deaf",   "ratio",  "over",  "neg",    "leaf",   "leaf",   "haze",  "slide",
    "soft",  "extra", "fills", "fills",  "fit",    "fit"};

// "PICn" stands for the picture n.
constexpr const char* kPieces[] = {
    // More than Painter puts into one picture of siblings.
    "<div class=many>"
    "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i>"
    "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i>"
    "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i>"
    "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i>"
    "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i>"
    "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i>"
    "</div>",
    "<div>text</div>",
    "<div class=pad>padded <span>inline</span> text</div>",
    "<div class=tall></div>",
    "<div class=wide></div>",
    "<span>span </span>",
    "<b>bold</b>",
    "<i class=ib></i>",
    "<div>a longer piece of text that has to wrap somewhere in here, one hopes</div>",
    "<img src='PIC0' width=20>",
    "<img src='PIC1'>",
    "<img src='unity:t0' width=16 height=16>",
    "<img src='unity:t1'>",
    "<img src='data:image/png;base64,AAAA' width=9 height=9>",
    "<canvas width=30 height=20></canvas>",
    "<canvas width=16 height=16 style='width:40px;height:30px'></canvas>",
    "<input value=abc>",
    "<input placeholder=name>",
    "<input type=checkbox class=ib>",
    "<textarea rows=2>two\nlines</textarea>",
    "<div class=list><div>one</div><div>two</div><div>three</div><div>four</div><div>five</div></div>",
    "<div class=bars><div class=wide></div><div class=tall>x</div></div>",
    "<div class=move><div class=fix>fixed</div></div>",
    "<div class=areas><div>a</div><div class=pad>b</div><b>c</b><i class=ib></i><div>e</div></div>",
    "<div class=wrap><div class=one>first</div><div class=pad>second</div><img src='PIC2'><button>go</button></div>",
    "<div class='rel hot'><div class=leaf>over</div>below</div>",
    "<div class=thin><div class=tall><div class='top abs'>up</div></div></div>",
};

constexpr const char* kTexts[] = {"a", "two words", "a longer piece of text that has to wrap somewhere", " ", "",
                                  "  spaced  ", "caf\xC3\xA9"};

constexpr const char* kStyles[] = {"",
                                   "width: 70px",
                                   "background: #ff8000",
                                   "color: #ff00ff",
                                   "padding: 3px",
                                   "font-size: 14px",
                                   "height: 30px; border: 2px solid #000",
                                   "--c: #00aa00",
                                   "--w: 33px; color: var(--c, red)",
                                   "left: 90px",
                                   "transform: translateX(30px)",
                                   "opacity: 0.7",
                                   "z-index: 2; position: relative",
                                   "background: url(PIC1) 3px 2px / 11px 9px",
                                   "height: 0; overflow: hidden",
                                   "position: absolute; right: 0; bottom: 0",
                                   "margin-top: -9px",
                                   "z-index: -1; position: relative; background: #a0ffff",
                                   "filter: opacity(0.4)",
                                   "overflow: auto; max-height: 22px",
                                   "display: inline-block; vertical-align: top; width: 90px",
                                   "outline: 4px solid #ff0000",
                                   "white-space: pre; letter-spacing: 3px",
                                   "width: fit-content; margin-left: auto",
                                   "margin: auto; max-width: 50%",
                                   "transform: scale(1.5) translate(4px, 2px)"};

// What the pages have for the test: ways to name an element by a number, and to draw into
// a canvas so that the page made from the HTML can draw the same.
constexpr const char* kHelpers = R"js(
    function all() { return [...document.body.querySelectorAll('*')]; }
    function el(k) { const a = all(); return a.length ? a[k % a.length] : document.createElement('div'); }
    function box(k) {
        const a = [document.body, ...all().filter(e => /^(DIV|SPAN|B)$/.test(e.tagName))];
        return a[k % a.length];
    }
    function of(selector, k) { const a = document.body.querySelectorAll(selector); return a[k % a.length]; }
    function make(html) { const t = document.createElement('div'); t.innerHTML = html; return t.firstChild; }
    function put(parent, node, k) {
        if (node.contains(parent)) return;
        parent.insertBefore(node, parent.childNodes[k % (parent.childNodes.length + 1)] || null);
    }
    function draw(canvas, how) {
        const [what, x, y, w, h, color] = how.split(',');
        const c = canvas.getContext('2d');
        c.fillStyle = color;
        if (what == 'fill') c.fillRect(x, y, w, h);
        if (what == 'clear') c.clearRect(x, y, w, h);
        if (what == 'text') { c.font = '10px Consolas'; c.fillText('ab', x, +y + 9); }
        if (what == 'move') c.translate(1, 1);
    }
    function drawn(k, how) {
        const canvas = of('canvas', k);
        if (!canvas) return;
        canvas.dataset.drawn = (canvas.dataset.drawn || '') + how + ';';
        draw(canvas, how);
    }
)js";

struct Step {
    enum class Kind { Script, Input, Resize, Texture, Name, Wait };
    Kind kind = Kind::Script;
    std::string script;
    xgu_input_event input{};
    int a = 0;
    int b = 0;
    float ratio = 1.0f;
    double seconds = 1.0 / 60.0;
    bool drawAnew = false; // compared with all of it drawn anew
    bool makeAnew = false; // compared with a page made from its HTML

    std::string text() const {
        std::ostringstream out;
        switch (kind) {
        case Kind::Script:
            out << script.substr(0, 400);
            break;
        case Kind::Input:
            out << "input " << input.type << " at " << input.x << ',' << input.y << " button " << input.button << " wheel "
                << input.delta_x << ',' << input.delta_y << " key " << (input.key ? input.key : "") << " modifiers "
                << input.modifiers << " text " << (input.text ? input.text : "");
            break;
        case Kind::Resize:
            out << "resize to " << a << 'x' << b << " at " << ratio;
            break;
        case Kind::Texture:
            out << "new pixels for texture " << a << ", number " << b;
            break;
        case Kind::Name:
            out << "the name t" << a << (b ? " is given" : " is taken away");
            break;
        case Kind::Wait:
            out << "nothing";
            break;
        }
        out << "  +" << std::lround(seconds * 1000.0) << " ms" << (drawAnew ? " [draw anew]" : "")
            << (makeAnew ? " [make anew]" : "");
        return out.str();
    }
};

struct Shown {
    std::vector<uint8_t> pixels; // RGBA, the bottom row first
    uint32_t width = 0;
    uint32_t height = 0;
};

void describe(const xgu::layout::LayoutBox& box, int depth, std::ostream& out) {
    const auto round = [](float number) { return std::round(number * 100.0f) / 100.0f; };
    const auto rect = [&](const xgu::layout::Rect& value) {
        out << ' ' << round(value.x) << ',' << round(value.y) << ' ' << round(value.width) << 'x' << round(value.height);
    };
    out << std::string(static_cast<size_t>(depth) * 2, ' ')
        << (box.isAnonymous() ? "text" : box.owner().tagName().string().c_str());
    if (!box.isAnonymous()) {
        out << " ." << box.owner().getAttributeOrEmpty(xgu::Atom("class"));
    }
    rect(box.borderBox());
    out << " scroll " << round(box.scrollLeft()) << ',' << round(box.scrollTop());
    if (box.activeScrollbars() != 0) {
        out << " bar " << int{box.activeScrollbars()};
    }
    if (const xgu::text::InlineContent* content = box.inlineContent()) {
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

// Numbers may differ by what the way they were calculated on makes of them.
bool sameLayout(const std::string& a, const std::string& b) {
    const auto partOfNumber = [](char c) { return (c >= '0' && c <= '9') || c == '.' || c == '-'; };
    size_t i = 0;
    size_t k = 0;
    while (i < a.size() && k < b.size()) {
        if (partOfNumber(a[i]) && partOfNumber(b[k])) {
            const size_t startA = i;
            const size_t startB = k;
            while (i < a.size() && partOfNumber(a[i])) {
                ++i;
            }
            while (k < b.size() && partOfNumber(b[k])) {
                ++k;
            }
            if (std::abs(std::atof(a.substr(startA, i - startA).c_str()) - std::atof(b.substr(startB, k - startB).c_str())) > 0.03) {
                return false;
            }
        } else if (a[i++] != b[k++]) {
            return false;
        }
    }
    return i == a.size() && k == b.size();
}

void collect(xgu::dom::Node& node, std::vector<Element*>& out) {
    for (xgu::dom::Node* child = node.firstChild(); child; child = child->nextSibling()) {
        if (child->isElement()) {
            out.push_back(static_cast<Element*>(child));
            collect(*child, out);
        }
    }
}

std::string quoted(const std::string& text) {
    std::string out = "'";
    for (const char c : text) {
        if (c == '\'' || c == '\\') {
            out += '\\';
        }
        out += c == '\n' ? std::string("\\n") : std::string(1, c);
    }
    return out + "'";
}

class LivePageTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = xgu::test::testDirectory("live").string();
        std::error_code ignored;
        std::filesystem::copy_file("C:/Windows/Fonts/impact.ttf", root_ + "/late.ttf", ignored);
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        init.log_fn = [](void*, int level, const char* message) {
            if (level >= static_cast<int>(xgu::LogLevel::Warning) && std::getenv("XGU_LIVE_LOG")) {
                std::printf("%s\n", message);
            }
        };
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();
        if (std::getenv("XGU_LIVE_KEEP_NOTHING")) {
            xgu::paint::KeptPicture::setBudget(0);
        }
        const auto picture = [](int width, int height, auto colourAt) {
            SkBitmap bitmap;
            bitmap.allocPixels(SkImageInfo::MakeN32Premul(width, height));
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    *bitmap.getAddr32(x, y) = SkPreMultiplyColor(colourAt(x, y));
                }
            }
            return xgu::test::pngDataUrl(bitmap);
        };
        pictures_ = {picture(32, 24, [](int x, int y) { return x < 16 == y < 12 ? 0xFF2060C0 : 0xFFE0C020; }),
                     picture(8, 8, [](int x, int y) { return (x + y) % 2 ? 0xFF000000 : 0x40FF0000; }),
                     picture(20, 20, [](int x, int) { return SkColorSetARGB(x * 12, 0, 0, 0); })};
        for (xgu_texture_id& texture : textures_) {
            texture = xgu_texture_create(8, 8);
            ASSERT_NE(texture, XGU_INVALID_TEXTURE);
        }
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu::paint::KeptPicture::setBudget(xgu::paint::KeptPicture::kDefaultBudgetBytes);
        if (late_) {
            xgu::paint::ImageCache::instance().stopThreads();
        }
        for (const xgu_texture_id texture : textures_) {
            xgu_texture_destroy(texture);
        }
        xgu_set_log_callback(nullptr, nullptr);
        xgu::test::removeTestDirectory(root_);
    }

    std::string withPictures(std::string text) const {
        for (size_t at = text.find("PIC"); at != std::string::npos; at = text.find("PIC", at + 3)) {
            const size_t number = static_cast<size_t>(text[at + 3] - '0');
            if (number < pictures_.size()) {
                text.replace(at, 4, pictures_[number]);
            }
        }
        return text;
    }

    static std::vector<Step> stepsFor(unsigned seed, int count) {
        std::mt19937 random(seed);
        const auto number = [&random](int below) { return static_cast<int>(random() % static_cast<unsigned>(below)); };
        const auto any = [&number] { return std::to_string(number(997)); };
        const auto pick = [&number](const auto& from) { return from[number(static_cast<int>(std::size(from)))]; };
        std::vector<Step> steps;
        for (int i = 0; i < count; ++i) {
            Step step;
            const auto input = [&step](xgu_input_type type) {
                step.kind = Step::Kind::Input;
                step.input.struct_size = sizeof(step.input);
                step.input.type = type;
                step.input.button = XGU_BUTTON_NONE;
            };
            switch (i < 8 ? number(3) : number(38)) {
            case 0:
            case 1:
            case 2:
            case 3:
                step.script = "put(box(" + any() + "), make(" + quoted(pick(kPieces)) + "), " + any() + ")";
                break;
            case 4:
            case 5:
                step.script = "el(" + any() + ").remove()";
                break;
            case 6:
                step.script = "put(box(" + any() + "), el(" + any() + "), " + any() + ")";
                break;
            case 7:
            case 8:
            case 9:
            case 10:
            case 11:
            case 12:
                step.script = "el(" + any() + ").classList.toggle('" + pick(kClasses) + "')";
                break;
            case 13:
                step.script = "el(" + any() + ").className = '" + std::string(pick(kClasses)) + " " + pick(kClasses) + "'";
                break;
            case 14:
            case 15:
                step.script = "el(" + any() + ").style.cssText = " + quoted(pick(kStyles));
                break;
            case 16:
                step.script = "{ const e = box(" + any() + "); const t = [...e.childNodes].find(n => n.nodeType == 3);"
                              " if (t) t.data = " + quoted(pick(kTexts)) + "; else e.append(" + quoted(pick(kTexts)) + ") }";
                break;
            case 17:
            case 18:
                step.script = "{ const a = all().filter(e => e.scrollHeight > e.clientHeight || e.scrollWidth > e.clientWidth);"
                              " if (a.length) a[" + any() + " % a.length].scrollTo(" + std::to_string(number(4) ? 0 : 30) + ", " +
                              std::to_string(number(70)) + ") }";
                break;
            case 19:
            case 20:
                input(XGU_INPUT_MOUSE_MOVE);
                step.input.x = static_cast<float>(number(320));
                step.input.y = static_cast<float>(number(120));
                break;
            case 21:
                input(XGU_INPUT_WHEEL);
                step.input.x = static_cast<float>(number(200));
                step.input.y = static_cast<float>(number(120));
                step.input.delta_y = static_cast<float>(number(80) - 40);
                break;
            case 22:
                input(number(2) ? XGU_INPUT_MOUSE_DOWN : XGU_INPUT_MOUSE_UP);
                step.input.button = XGU_BUTTON_LEFT;
                step.input.x = static_cast<float>(number(200));
                step.input.y = static_cast<float>(number(120));
                step.input.buttons = step.input.type == XGU_INPUT_MOUSE_DOWN ? 1u : 0u;
                break;
            case 23: {
                constexpr const char* kKeys[] = {"ArrowLeft", "ArrowRight", "Home", "End", "Backspace", "Tab", "Tab"};
                input(XGU_INPUT_KEY_DOWN);
                step.input.key = pick(kKeys);
                step.input.code = step.input.key;
                step.input.modifiers = number(2) ? XGU_MOD_SHIFT : 0u;
                break;
            }
            case 24:
                input(XGU_INPUT_TEXT);
                step.input.text = "q";
                break;
            case 25:
                step.script = "{ const e = of('input, textarea', " + any() + "); if (e) { e.focus(); e.select() } }";
                break;
            case 26:
                step.script = number(3) ? "{ const e = of('input, textarea', " + any() + "); if (e) e.value = '" +
                                              (number(2) ? "other" : "") + "' }"
                                        : "document.activeElement?.blur()";
                break;
            case 27:
            case 28: {
                constexpr const char* kDrawings[] = {"fill", "fill", "clear", "text", "move"};
                step.script = "drawn(" + any() + ", '" + pick(kDrawings) + "," + std::to_string(number(20)) + "," +
                              std::to_string(number(12)) + "," + std::to_string(1 + number(12)) + "," +
                              std::to_string(1 + number(12)) + ",#" + std::to_string(100 + number(900)) + "')";
                break;
            }
            case 29:
                step.script = "{ const e = of('img', " + any() + "); if (e) e.src = 'PIC" + std::to_string(number(3)) + "' }";
                break;
            case 30:
                step.kind = Step::Kind::Texture;
                step.a = number(2);
                step.b = number(100);
                break;
            case 31:
                step.kind = number(3) ? Step::Kind::Name : Step::Kind::Resize;
                step.a = number(2);
                step.b = number(3);
                if (step.kind == Step::Kind::Resize) {
                    constexpr float kRatios[] = {1.0f, 1.0f, 1.5f, 2.0f};
                    step.ratio = pick(kRatios);
                    step.a = 200 + number(200);
                    step.b = 160 + number(200);
                }
                break;
            case 32:
                step.script = "{ const e = box(" + any() + "); if (e != document.body) { e.innerHTML = e.innerHTML;"
                              " e.querySelectorAll('canvas').forEach(c => delete c.dataset.drawn) } }";
                break;
            case 33:
                step.script = "el(" + any() + ").scrollIntoView(" + (number(2) ? "" : "false") + ")";
                break;
            case 34:
                step.script = "{ const c = el(" + any() + ").cloneNode(true); for (const e of [c, ...c.querySelectorAll('canvas')])"
                              " delete e.dataset.drawn; put(box(" + any() + "), c, " + any() + ") }";
                break;
            case 35: {
                constexpr const char* kChanges[] = {"disabled = !e.disabled", "placeholder = 'other'", "type = 'password'",
                                                    "checked = !e.checked", "rows = 3", "value = 'a much longer value'"};
                step.script = "{ const e = of('input, textarea', " + any() + "); if (e) e." + pick(kChanges) + " }";
                break;
            }
            case 36:
                step.script = number(2) ? "{ const e = box(" + any() + "); if (e != document.body) e.replaceChildren() }"
                                        : "{ const e = of('img', " + any() + "); if (e) e.width = " + std::to_string(5 + number(40)) + " }";
                break;
            default:
                step.kind = Step::Kind::Wait;
                break;
            }
            if (number(60) == 0) {
                step.kind = Step::Kind::Script;
                // Not taken away again: a font stays for as long as its page.
                step.script = number(2) ? "if (!document.getElementById('f')) { const s = document.createElement('style'); s.id = 'f';"
                                          " s.textContent = '@font-face { font-family: Late; src: url(late.ttf) }';"
                                          " document.head.append(s) }"
                                        : "document.documentElement.classList.toggle('big')";
            }
            constexpr double kSeconds[] = {1.0 / 60.0, 1.0 / 60.0, 0.05, 0.11};
            step.seconds = pick(kSeconds);
            step.drawAnew = number(3) == 0 || i + 1 == count;
            step.makeAnew = i % 7 == 6 || i + 1 == count;
            steps.push_back(std::move(step));
        }
        return steps;
    }

    // --- one page ---------------------------------------------------------------------

    xgu_view_id open(const std::string& html, uint32_t width, uint32_t height, float ratio) {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = width;
        desc.height = height;
        desc.device_pixel_ratio = ratio;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.ui_root = root_.c_str();
        desc.name = "live";
        const xgu_view_id view = xgu_view_create(&desc);
        for (size_t i = 0; i < std::size(textures_); ++i) {
            if (named_[i]) {
                xgu_view_set_texture(view, i ? "t1" : "t0", textures_[i]);
            }
        }
        xgu_view_load_html(view, html.c_str(), "live.html");
        return view;
    }

    void tick(double seconds) { xgu_tick(clock_ += seconds); }

    // Until a frame has all of its pictures.
    void settle(xgu_view_id view) {
        for (int i = 0; i < 5000 && viewOf(view).waitsForPictures(); ++i) {
            ++waits_;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            tick(0.0);
        }
    }

    static void look(xgu_view_id view, Shown& shown) {
        const void* data = nullptr;
        uint32_t size = 0;
        if (xgu_view_acquire_pixels(view, &data, &size, &shown.width, &shown.height, nullptr)) {
            shown.pixels.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
            xgu_view_release_pixels(view);
        }
    }

    static std::string difference(const Shown& a, const Shown& b, int tolerance) {
        if (a.width != b.width || a.height != b.height || a.pixels.size() != b.pixels.size()) {
            return "another size: " + std::to_string(a.width) + "x" + std::to_string(a.height) + " and " +
                   std::to_string(b.width) + "x" + std::to_string(b.height);
        }
        int left = static_cast<int>(a.width), top = static_cast<int>(a.height), right = -1, bottom = -1, count = 0;
        int sum = 0;
        std::string first;
        for (size_t i = 0; i < a.pixels.size(); i += 4) {
            int most = 0;
            for (size_t c = 0; c < 4; ++c) {
                most = std::max(most, std::abs(int{a.pixels[i + c]} - int{b.pixels[i + c]}));
            }
            if (most <= tolerance) {
                continue;
            }
            sum += most;
            const int x = static_cast<int>(i / 4 % a.width);
            const int y = static_cast<int>(a.height - 1 - i / 4 / a.width);
            if (!count++) {
                std::ostringstream out;
                out << std::hex;
                for (size_t c = 0; c < 4; ++c) {
                    out << int{a.pixels[i + c]} << ' ';
                }
                out << "instead of ";
                for (size_t c = 0; c < 4; ++c) {
                    out << int{b.pixels[i + c]} << ' ';
                }
                out << std::dec << "at " << x << ',' << y;
                first = out.str();
            }
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
        // The round ends of a scrollbar, at the edge of a clip.
        return count <= 4 || sum <= 400
                   ? std::string()
                   : std::to_string(count) + " pixels in " + std::to_string(left) + "," + std::to_string(top) + " to " +
                                std::to_string(right) + "," + std::to_string(bottom) + ", the first " + first;
    }

    static xgu::View& viewOf(xgu_view_id id) { return *xgu::Runtime::instance().views().resolve(id); }
    static std::string layoutOf(xgu_view_id id) {
        std::ostringstream out;
        if (const xgu::layout::LayoutBox* root = viewOf(id).layoutEngine()->root()) {
            describe(*root, 0, out);
        }
        return out.str();
    }

    // A page made from the HTML of this one, in the same state.
    std::string compareWithNew(xgu_view_id live, Shown& shown) {
        // What moves comes to its end first: another page starts it anew. It begins
        // with the frame that shows it, and that may still wait.
        settle(live);
        for (int i = 0; i < 4; ++i) {
            tick(1.0);
        }
        settle(live);
        look(live, shown);
        xgu::View& view = viewOf(live);
        xgu::dom::Document& document = *view.documentOrNull();
        const xgu_view_id fresh =
            open(document.documentElement()->outerHTML(), view.width(), view.height(), view.devicePixelRatio());
        std::vector<Element*> elements;
        collect(*document.body(), elements);
        std::string restore = "document.querySelectorAll('canvas').forEach(c => (c.dataset.drawn || '').split(';')"
                              ".forEach(how => how && draw(c, how)));";
        std::string scroll;
        const Element* focused = view.inputRouter() ? view.inputRouter()->focusedElement() : nullptr;
        for (size_t i = 0; i < elements.size(); ++i) {
            const std::string name = "a[" + std::to_string(i) + "]";
            const xgu::dom::TextControl* control = elements[i]->textControl();
            const bool text = control && control->acceptsText();
            if (text) {
                restore += name + ".value = " + quoted(control->value()) + ";";
            }
            if (elements[i] == focused) {
                scroll += name + ".focus({ preventScroll: true });";
            }
            if (text) {
                scroll += name + ".setSelectionRange(" + std::to_string(control->selectionStart()) + ", " +
                          std::to_string(control->selectionEnd()) + ");";
            }
            if (const xgu::layout::LayoutBox* box = elements[i]->layoutBox(); box && (box->scrollLeft() > 0 || box->scrollTop() > 0)) {
                scroll += name + ".scrollTo(" + std::to_string(box->scrollLeft()) + ", " + std::to_string(box->scrollTop()) + ");";
            }
        }
        xgu_view_execute_js(fresh, ("{ const a = all(); " + restore + " }").c_str(), "restore");
        Shown made;
        settle(fresh); // no time passes for it before
        tick(1.0);
        tick(1.0); // an animation has its last size then
        const auto point = [&] {
            if (pointer_.struct_size != 0) {
                xgu_view_send_input(fresh, &pointer_);
            }
            tick(1.0);
        };
        point(); // what it hovers may be larger, and scroll further
        xgu_view_execute_js(fresh, ("{ const a = all(); " + scroll + " }").c_str(), "restore");
        tick(1.0);
        point();
        for (int i = 0; i < 2; ++i) {
            tick(1.0);
        }
        settle(fresh);
        look(fresh, made);
        const std::string kept = layoutOf(live);
        const std::string expected = layoutOf(fresh);
        std::string problem;
        if (!sameLayout(kept, expected)) {
            problem = "another layout than a page made from its HTML. It has\n" + kept + "instead of\n" + expected;
        } else if (const std::string what = difference(shown, made, 6); !what.empty()) {
            problem = "another picture than a page made from its HTML: " + what + "\n" + kept;
        }
        if (!problem.empty()) {
            problem += "\n" + document.body()->outerHTML() + "\n";
        }
        xgu_view_destroy(fresh);
        return problem;
    }

    void apply(xgu_view_id view, const Step& step) {
        switch (step.kind) {
        case Step::Kind::Script:
            xgu_view_execute_js(view, withPictures(step.script).c_str(), "step");
            break;
        case Step::Kind::Input:
            if (step.input.type <= XGU_INPUT_WHEEL) {
                pointer_ = step.input;
                pointer_.type = XGU_INPUT_MOUSE_MOVE;
                pointer_.button = XGU_BUTTON_NONE;
                pointer_.buttons = 0;
                xgu_view_send_input(view, &pointer_); // it has to come there first
            }
            xgu_view_send_input(view, &step.input);
            break;
        case Step::Kind::Resize:
            xgu_view_resize(view, static_cast<uint32_t>(step.a), static_cast<uint32_t>(step.b), step.ratio);
            break;
        case Step::Kind::Texture: {
            std::vector<uint8_t> pixels(8 * 8 * 4, 0xFF);
            for (size_t i = 0; i < pixels.size(); i += 4) {
                pixels[i] = static_cast<uint8_t>(step.b * 2);
                pixels[i + 1] = static_cast<uint8_t>(i);
            }
            xgu_texture_set_pixels(textures_[step.a], pixels.data(), static_cast<uint32_t>(pixels.size()));
            break;
        }
        case Step::Kind::Name:
            named_[step.a] = step.b != 0;
            xgu_view_set_texture(view, step.a ? "t1" : "t0", step.b ? textures_[step.a] : XGU_INVALID_TEXTURE);
            break;
        case Step::Kind::Wait:
            break;
        }
    }

    // What went wrong, or an empty string.
    std::string run(const std::vector<Step>& steps) {
        pointer_ = {};
        named_[0] = named_[1] = true;
        const std::vector<uint8_t> grey(8 * 8 * 4, 0x80);
        for (const xgu_texture_id texture : textures_) {
            xgu_texture_set_pixels(texture, grey.data(), static_cast<uint32_t>(grey.size()));
        }
        const std::string page = withPictures("<html><head><style>" + std::string(kStyleSheet) + "</style><script>" + kHelpers +
                                              "</script></head><body><div class=pad>hello <span>inline</span></div></body></html>");
        const xgu_view_id view = open(page, 320, 240, 1.0f);
        Shown shown;
        std::string problem;
        for (size_t i = 0; i < steps.size() && problem.empty(); ++i) {
            if (std::getenv("XGU_LIVE_LOG")) {
                std::printf("%zu: %s\n", i, steps[i].text().c_str());
                std::fflush(stdout);
            }
            if (late_ && i % 3 == 0) {
                xgu::paint::ImageCache::instance().clear();
            }
            apply(view, steps[i]);
            tick(steps[i].seconds);
            if (steps[i].drawAnew) {
                settle(view); // and sometimes the next step comes first
            }
            look(view, shown);
            if (steps[i].drawAnew) {
                Shown whole = shown;
                xgu_view_repaint(view);
                settle(view);
                look(view, whole);
                if (const std::string what = difference(shown, whole, 6); !what.empty()) {
                    problem = "drawn anew it is another picture: " + what + "\n" + layoutOf(view) + "\n" +
                              viewOf(view).documentOrNull()->body()->outerHTML() + "\n";
                }
                shown = std::move(whole);
            }
            if (problem.empty() && steps[i].makeAnew) {
                xgu_input_event up{};
                up.struct_size = sizeof(up);
                up.type = XGU_INPUT_MOUSE_UP;
                up.x = pointer_.x;
                up.y = pointer_.y;
                if (pointer_.struct_size != 0) {
                    xgu_view_send_input(view, &up);
                }
                problem = compareWithNew(view, shown);
            }
            if (!problem.empty()) {
                problem = "after step " + std::to_string(i) + " " + problem;
            }
        }
        xgu_view_destroy(view);
        return problem;
    }

    // Leaves out what is not needed for it to go wrong.
    std::vector<Step> shortened(std::vector<Step> steps) {
        const auto fails = [this](const std::vector<Step>& some) { return !some.empty() && !run(some).empty(); };
        for (size_t size = steps.size() / 2; size > 0; size = size / 2) {
            for (size_t at = 0; at < steps.size();) {
                std::vector<Step> fewer = steps;
                fewer.erase(fewer.begin() + static_cast<ptrdiff_t>(at),
                            fewer.begin() + static_cast<ptrdiff_t>(std::min(at + size, steps.size())));
                if (!fewer.empty()) {
                    fewer.back().drawAnew = fewer.back().makeAnew = true;
                }
                if (fails(fewer)) {
                    steps = std::move(fewer);
                } else {
                    at += size;
                }
            }
        }
        return steps;
    }

    // Seeds 1 to 12 (6 when pictures are late), or those of XGU_LIVE_SEEDS=from-to.
    // XGU_LIVE_LOG=1 prints the steps, XGU_LIVE_KEEP_NOTHING=1 paints without KeptPicture.
    void compare() {
        int first = 1;
        int last = late_ ? 6 : 12;
        int most = 1; // each one that fails takes long to make shorter
        if (const char* seeds = std::getenv("XGU_LIVE_SEEDS")) {
            std::sscanf(seeds, "%d-%d", &first, &last);
            most = 8;
        }
        int failures = 0;
        for (int seed = first; seed <= last && failures < most; ++seed) {
            if (std::getenv("XGU_LIVE_LOG")) {
                std::printf("seed %d\n", seed);
                std::fflush(stdout);
            }
            const std::vector<Step> steps = stepsFor(static_cast<unsigned>(seed), 70);
            const std::string problem = run(steps);
            if (problem.empty()) {
                continue;
            }
            ++failures;
            const std::vector<Step> fewer = shortened(steps);
            std::string list;
            for (size_t i = 0; i < fewer.size(); ++i) {
                list += std::to_string(i) + ": " + fewer[i].text() + "\n";
            }
            const std::string again = run(fewer);
            ADD_FAILURE() << "seed " << seed << "\n" << list << (again.empty() ? "not always: " + problem : again);
        }
    }

    std::string root_;
    std::vector<std::string> pictures_;
    xgu_texture_id textures_[2] = {};
    bool named_[2] = {true, true};
    bool late_ = false; // pictures are decoded on threads, and again and again
    int waits_ = 0;     // for them
    xgu_input_event pointer_{}; // where it was last, as a move
    double clock_ = 1.0;
};

} // namespace

TEST_F(LivePageTest, APageThatHasLivedLooksLikeANewOne) { compare(); }

TEST_F(LivePageTest, AndSoDoesOneWhosePicturesComeLate) {
    late_ = true;
    xgu::paint::ImageCache::instance().startThreads([] {});
    compare();
    EXPECT_GT(waits_, 0) << "or none of them was late";
}
