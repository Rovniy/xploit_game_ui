// URLs in a page: URL and URLSearchParams, the URL of the document and of its
// scripts, attributes that read as URLs, and the asset loader taking them back.
// What Vite writes for an imported picture, in a build for xploit_game_ui, is the
// case all of this is for.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include "TestImages.h"

#include <include/core/SkBitmap.h>
#include <include/core/SkStream.h>
#include <include/encode/SkPngEncoder.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace {

std::mutex g_logMutex;
std::vector<std::string> g_logs;

void captureLog(void*, int, const char* message) {
    std::lock_guard lock(g_logMutex);
    g_logs.emplace_back(message ? message : "");
}

class PageUrlTest : public ::testing::Test {
protected:
    void SetUp() override {
        {
            std::lock_guard lock(g_logMutex);
            g_logs.clear();
        }
        root_ = std::filesystem::temp_directory_path() / "xgu_page_url_test";
        std::filesystem::remove_all(root_);
        std::filesystem::create_directories(root_ / "UI" / "Menu");

        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.log_fn = &captureLog;
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu_set_log_callback(&captureLog, nullptr);
        xgu::Runtime::instance().render().setNoDevice();

        const std::string rootPath = root_.string();
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 64;
        desc.height = 64;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.ui_root = rootPath.c_str();
        desc.name = "page-url-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }

    void write(const std::string& relative, const std::string& contents) {
        const std::filesystem::path path = root_ / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary);
        file << contents;
    }

    void writeImage(const std::string& relative) {
        const std::filesystem::path path = root_ / relative;
        std::filesystem::create_directories(path.parent_path());
        SkBitmap bitmap;
        bitmap.allocPixels(SkImageInfo::MakeN32Premul(8, 8));
        bitmap.eraseColor(SK_ColorRED);
        SkFILEWStream stream(path.string().c_str());
        ASSERT_TRUE(SkPngEncoder::Encode(&stream, bitmap.pixmap(), SkPngEncoder::Options{}));
    }

    void open(const char* path) {
        ASSERT_EQ(xgu_view_load(view_, path), XGU_OK);
        for (int i = 0; i < 6; ++i) {
            clock_ += 1.0 / 60.0;
            xgu_tick(clock_);
        }
    }

    // What the page logged after the prefix.
    static std::string logged(const std::string& prefix) {
        std::lock_guard lock(g_logMutex);
        for (const std::string& line : g_logs) {
            if (const size_t at = line.find(prefix); at != std::string::npos) {
                return line.substr(at + prefix.size());
            }
        }
        std::string all;
        for (const std::string& line : g_logs) {
            all += line + "\n";
        }
        return "(nothing; the log was:\n" + all + ")";
    }

    static bool saw(const std::string& text) {
        std::lock_guard lock(g_logMutex);
        for (const std::string& line : g_logs) {
            if (line.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    // The last frame, kept to read pixels from.
    void grabFrame() {
        const void* data = nullptr;
        uint32_t size = 0;
        ASSERT_TRUE(xgu_view_acquire_pixels(view_, &data, &size, &frameWidth_, &frameHeight_, nullptr));
        frame_.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        xgu_view_release_pixels(view_);
    }

    // 0xRRGGBBAA of a pixel of that frame, counted from the top left.
    uint32_t pixelAt(uint32_t x, uint32_t y) const {
        const size_t offset = (static_cast<size_t>(frameHeight_ - 1 - y) * frameWidth_ + x) * 4;
        if (offset + 4 > frame_.size()) {
            return 0xDEADBEEF;
        }
        return (uint32_t{frame_[offset]} << 24) | (uint32_t{frame_[offset + 1]} << 16) |
               (uint32_t{frame_[offset + 2]} << 8) | uint32_t{frame_[offset + 3]};
    }

    std::vector<uint8_t> frame_;
    uint32_t frameWidth_ = 0;
    uint32_t frameHeight_ = 0;
    std::filesystem::path root_;
    xgu_view_id view_ = XGU_INVALID_VIEW;
    double clock_ = 0.0;
};

} // namespace

// What these give is what Node, whose URL follows the standard, gives for them.
TEST_F(PageUrlTest, UrlParsesAsTheStandardSays) {
    write("UI/Menu/index.html", R"(<script>
const cases = [
    ['a.png', 'file:///UI/Hud/app.js', 'file:///UI/Hud/a.png'],
    ['../img/a b.png?v=2#f', 'file:///UI/Hud/app.js', 'file:///UI/img/a%20b.png?v=2#f'],
    ['/root.png', 'file:///UI/Hud/index.html', 'file:///root.png'],
    ['HTTP://EXAMPLE.COM:80/a/./b/../c', null, 'http://example.com/a/c'],
    ['https://u:p@ex.com:8080/p?q=1#h', null, 'https://u:p@ex.com:8080/p?q=1#h'],
    ['http://[2001:db8:0:0:1:0:0:1]/', null, 'http://[2001:db8::1:0:0:1]/'],
    ['http://0x7f.1/', null, 'http://127.0.0.1/'],
    ['http://256.256.256.256/', null, null],
    ['http://m\u{fc}nchen.de/stra\u{df}e', null, 'http://xn--mnchen-3ya.de/stra%C3%9Fe'],
    ['mailto:a@b.c', null, 'mailto:a@b.c'],
    ['unity:minimap', null, 'unity:minimap'],
    ['data:image/png;base64,AAA=', null, 'data:image/png;base64,AAA='],
    ['?q', 'http://x.test/p?a#b', 'http://x.test/p?q'],
    ['#h', 'http://x.test/p?a#b', 'http://x.test/p?a#h'],
    ['%2e%2E/y', 'http://x.test/a/b/', 'http://x.test/a/y'],
    ['\\\\x.test\\p', 'http://y.test/', 'http://x.test/p'],
    ['x', 'mailto:a@b', null],
    ['http://x.test:65536/', null, null],
    ['http://x.test/\u{1f600}?\u{1f600}#\u{1f600}', null, 'http://x.test/%F0%9F%98%80?%F0%9F%98%80#%F0%9F%98%80'],
    ['file://localhost/x', null, 'file:///x'],
    ['C|/x', 'file:///D:/y', 'file:///C:/x'],
    ['http://1.2.3.08', null, null],
];
const wrong = [];
for (const [input, base, expected] of cases) {
    let href = null;
    try { href = base === null ? new URL(input).href : new URL(input, base).href; } catch (e) { href = null; }
    if (href !== expected) wrong.push(JSON.stringify([input, base]) + ' gave ' + href + ' and not ' + expected);
    if (URL.canParse(input, base === null ? undefined : base) !== (expected !== null)) wrong.push('canParse ' + input);
}
console.log('URLS ' + (wrong.length ? wrong.join(' | ') : 'all ' + cases.length));
</script>)");
    open("UI/Menu/index.html");
    EXPECT_EQ(logged("URLS "), "all 22");
}

TEST_F(PageUrlTest, TheSearchParamsAndTheUrlChangeTogether) {
    write("UI/Menu/index.html", R"(<script>
const url = new URL('https://x.test/p?a=1&b=2&a=3');
const params = url.searchParams;
const seen = [params.get('a'), params.getAll('a').join('+'), params.has('b'), params.size];
params.append('c', 'd e&f');
params.delete('a');
seen.push(url.search);
url.search = '?z=%E2%82%AC';
seen.push(params.get('z').codePointAt(0).toString(16), String(new URLSearchParams({ k: 'v w' })),
    [...new URLSearchParams('x=1&y=2').keys()].join());
url.hash = 'h i';
url.pathname = '/a b/../c';
seen.push(url.href, JSON.stringify({ url }), Object.prototype.toString.call(url), String(URL.parse('nope')));
console.log('PARAMS ' + seen.join(' '));
</script>)");
    open("UI/Menu/index.html");
    EXPECT_EQ(logged("PARAMS "), "1 1+3 true 3 ?b=2&c=d+e%26f 20ac k=v+w x,y https://x.test/c?z=%E2%82%AC#h%20i "
                                 "{\"url\":\"https://x.test/c?z=%E2%82%AC#h%20i\"} [object URL] null");
}

TEST_F(PageUrlTest, TheDocumentHasAUrlOfTheUiRoot) {
    write("UI/My Menu/index.html", R"(<p id="p"></p><script>
console.log('DOC ' + [document.URL, document.documentURI, document.baseURI, document.getElementById('p').baseURI,
    document.createElement('div').baseURI].join(' '));
</script>)");
    open("UI/My Menu/index.html");
    EXPECT_EQ(logged("DOC "), "file:///UI/My%20Menu/index.html file:///UI/My%20Menu/index.html "
                              "file:///UI/My%20Menu/index.html file:///UI/My%20Menu/index.html "
                              "file:///UI/My%20Menu/index.html");
}

TEST_F(PageUrlTest, CurrentScriptIsTheScriptThatRuns) {
    write("UI/Menu/index.html", R"(<script src="js/first.js" id="one"></script>
<script id="two">
window.seen.push('inline ' + document.currentScript.id + ' ' + JSON.stringify(document.currentScript.src));
document.currentScript.remove();
window.seen.push('after remove ' + document.currentScript.id);
setTimeout(() => {
    window.seen.push('later ' + document.currentScript);
    console.log('CURRENT ' + window.seen.join(' | '));
}, 0);
</script>)");
    write("UI/Menu/js/first.js", "window.seen = ['external ' + document.currentScript.id + ' ' + document.currentScript.src];");
    open("UI/Menu/index.html");
    EXPECT_EQ(logged("CURRENT "), "external one file:///UI/Menu/js/first.js | inline two \"\" | after remove two | "
                                  "later null");
}

TEST_F(PageUrlTest, AttributesThatAreUrlsReadAsAbsoluteUrls) {
    write("UI/Menu/index.html", R"(<img id="i" src="../img/a b.png?v=1"><a id="a" href="#top"></a>
<link id="l" rel="stylesheet" href="/css/x.css"><img id="u" src="unity:minimap"><a id="w" href="https://x.test/">w</a>
<img id="none"><script id="s" src="js/s.js"></script>
<script>
window.URL = function () { throw new Error('the page broke URL'); };
const ids = ['i', 'a', 'l', 'u', 'w', 'none', 's'];
console.log('ATTRS ' + ids.map((id) => JSON.stringify(document.getElementById(id)[id === 'a' || id === 'l' || id === 'w' ? 'href' : 'src'])).join(' '));
</script>)");
    write("UI/Menu/js/s.js", "");
    open("UI/Menu/index.html");
    EXPECT_EQ(logged("ATTRS "), "\"file:///UI/img/a%20b.png?v=1\" \"file:///UI/Menu/index.html#top\" "
                                "\"file:///css/x.css\" \"unity:minimap\" \"https://x.test/\" \"\" "
                                "\"file:///UI/Menu/js/s.js\"");
}

// Vite builds `import picture from './a.png'`, and a src in a Vue template, into
// this when the format is iife.
TEST_F(PageUrlTest, AnImportedPictureOfAViteBuildIsFound) {
    writeImage("UI/Menu/assets/a.png");
    writeImage("img/root.png");
    write("UI/Menu/index.html", R"(<img id="v"><img id="r" src="/img/root.png"><img id="f">
<script src="assets/app.js"></script>)");
    write("UI/Menu/assets/app.js", R"(
var picture = new URL('a.png', document.currentScript && document.currentScript.tagName.toUpperCase() === 'SCRIPT' &&
    document.currentScript.src || document.baseURI).href;
document.getElementById('v').src = picture;
document.getElementById('f').src = 'file:///UI/Menu/assets/a.png';
setTimeout(() => console.log('VITE ' + picture + ' ' + ['v', 'r', 'f'].map((id) => document.getElementById(id).naturalWidth).join(' ')), 0);
)");
    open("UI/Menu/index.html");
    EXPECT_EQ(logged("VITE "), "file:///UI/Menu/assets/a.png 8 8 8");
}

// Vite puts files under 4 KiB into the build as data: URLs, unless told not to.
TEST_F(PageUrlTest, PicturesScriptsAndSheetsCanBeDataUrls) {
    const std::string picture = xgu::test::pngDataUrl(SK_ColorRED, 6, 4);
    write("UI/Menu/index.html", "<style>body { margin: 0 } #b { width: 10px; height: 10px; background-image: url(" +
                                    picture + ") } img { display: block }</style>"
                                    "<link rel=\"stylesheet\" href=\"data:text/css;base64,I2IgeyBtYXJnaW4tbGVmdDogMnB4IH0=\">"
                                    "<div id=\"b\"></div><img id=\"i\" src=\"" + picture + "\">"
                                    "<script src=\"data:text/javascript,console.log('SCRIPT%20'%2Bdocument.currentScript.src.slice(0,%205))\"></script>"
                                    "<script>setTimeout(() => { const i = document.getElementById('i');"
                                    " console.log('IMG ' + i.naturalWidth + ' ' + i.naturalHeight + ' ' + (i.src === i.getAttribute('src'))) }, 0)</script>");
    open("UI/Menu/index.html");
    EXPECT_EQ(logged("SCRIPT "), "data:");
    EXPECT_EQ(logged("IMG "), "6 4 true");
    grabFrame();
    EXPECT_EQ(pixelAt(0, 5), 0u) << "the sheet in a data: URL moved #b by 2px";
    EXPECT_EQ(pixelAt(5, 5), 0xFF0000FFu) << "a background from a data: URL";
    EXPECT_EQ(pixelAt(3, 12), 0xFF0000FFu) << "an <img> from a data: URL";
}

// A browser reads a url() in a style sheet relative to the sheet, and Vite
// writes them so. One in a <style> of the page is relative to the page.
TEST_F(PageUrlTest, UrlsInASheetAreRelativeToTheSheet) {
    writeImage("UI/Menu/img/a.png");
    write("UI/Menu/fonts/f.ttf", "not a font, but there");
    write("UI/Menu/css/menu.css", "#a { background-image: url(../img/a.png) }\n"
                                  ":root { --picture: url('../img/a.png') }\n"
                                  "#b { background-image: var(--picture) }\n"
                                  "#c { background-image: url(../../../../a.png) }\n"
                                  "@font-face { font-family: F; src: url(../fonts/f.ttf) }\n");
    write("UI/Menu/index.html", R"(<link rel="stylesheet" href="css/menu.css">
<style>body { margin: 0 } div { width: 8px; height: 8px } #d { background-image: url(img/a.png) }</style>
<div id="a"></div><div id="b"></div><div id="c"></div><div id="d"></div>
<script>setTimeout(() => {
  const image = (id) => getComputedStyle(document.getElementById(id)).backgroundImage;
  console.log('SHEET ' + [image('a'), image('b'), image('d')].join(' '));
}, 0)</script>)");
    open("UI/Menu/index.html");
    EXPECT_EQ(logged("SHEET "),
              R"(url("file:///UI/Menu/img/a.png") url("file:///UI/Menu/img/a.png") url("img/a.png"))");
    EXPECT_EQ(logged("image: \"file:///UI/Menu/css/../../../../a.png\""), " was rejected (outside the UI root)");
    EXPECT_FALSE(saw("none of its files")) << "the font is found next to the sheet";
    grabFrame();
    EXPECT_EQ(pixelAt(4, 4), 0xFF0000FFu);
    EXPECT_EQ(pixelAt(4, 12), 0xFF0000FFu) << "a url() in a custom property is relative to its sheet too";
    EXPECT_EQ(pixelAt(4, 20), 0u);
    EXPECT_EQ(pixelAt(4, 28), 0xFF0000FFu);
}
