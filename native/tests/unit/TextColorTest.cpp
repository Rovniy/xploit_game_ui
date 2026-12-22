// The letters of a text get their colour when they are painted, so a paragraph
// outlives a change of colour. What is on the screen after such a change has to be
// what a page looks like that had the colour from the start.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kSize = 200;

class TextColorTest : public ::testing::Test {
protected:
    void SetUp() override {
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();
    }

    void TearDown() override { xgu_views_destroy_all(); }

    void load(const std::string& css, const std::string& body) {
        if (view_ != XGU_INVALID_VIEW) {
            ASSERT_EQ(xgu_view_destroy(view_), XGU_OK);
        }
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = kSize;
        desc.height = kSize;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "text-colour-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
        const std::string page = "<style>html,body{margin:0;background:#ffffff} body{font-size:20px;color:#000000}" + css +
                                 "</style>" + body;
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
        xgu_tick(clock_ += 1.0);
    }

    void run(const std::string& javascript) {
        ASSERT_EQ(xgu_view_execute_js(view_, javascript.c_str(), nullptr), XGU_OK);
        xgu_tick(clock_ += 1.0);
    }

    std::vector<uint8_t> pixels() {
        const void* data = nullptr;
        uint32_t size = 0;
        if (!xgu_view_acquire_pixels(view_, &data, &size, nullptr, nullptr, nullptr)) {
            ADD_FAILURE() << "there is no new frame";
            return {};
        }
        const auto* bytes = static_cast<const uint8_t*>(data);
        std::vector<uint8_t> copy(bytes, bytes + size);
        xgu_view_release_pixels(view_);
        return copy;
    }

    static size_t differing(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
        if (a.size() != b.size()) {
            return static_cast<size_t>(-1);
        }
        size_t count = 0;
        for (size_t i = 0; i + 3 < a.size(); i += 4) {
            count += std::equal(a.begin() + static_cast<std::ptrdiff_t>(i), a.begin() + static_cast<std::ptrdiff_t>(i) + 4,
                                b.begin() + static_cast<std::ptrdiff_t>(i))
                         ? 0u
                         : 1u;
        }
        return count;
    }

    // Loads `body`, runs `javascript` on it, and does it again on a page where the
    // script runs before anything is painted.
    void expectTheColourOfANewPage(const std::string& css, const std::string& body, const std::string& javascript) {
        load(css, body);
        const std::vector<uint8_t> before = pixels();
        run(javascript);
        const std::vector<uint8_t> after = pixels();
        EXPECT_GT(differing(before, after), 0u) << css << body << ": nothing changed";
        load(css, body + "<script>" + javascript + "</script>");
        EXPECT_EQ(differing(after, pixels()), 0u) << css << body;
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    double clock_ = 100.0;
};

constexpr const char* kTurnOn = "document.getElementById('a').className = 'on'";

} // namespace

TEST_F(TextColorTest, AnotherColourShowsAtOnce) {
    const struct {
        const char* css;
        const char* body;
    } kPages[] = {
        {".on { color: #ff0000 }", "<div id='a'>Some text</div>"},
        {".on { color: #ff000080 }", "<div id='a'>Some text</div>"},
        {".on { color: #ff0000 }", "<div>before <span id='a'>inside <b>bold</b></span> after</div>"},
        {".on { color: #ff0000 } b { color: #0000ff }", "<div id='a'>before <b>bold</b> after</div>"},
        {".on { color: #ff0000 }", "<div style='display:flex'><div id='a' style='display:contents'>bare <p>x</p> text</div></div>"},
        {".on { color: #ff0000 }", "<div><span style='display:contents' id='a'>bare text</span></div>"},
        {"#a::before { content: 'x ' } #a::after { content: ' y' } .on { color: #ff0000 }", "<div id='a'>text</div>"},
        {"#a::before { content: 'x ' } .on::before { color: #ff0000 }", "<div id='a'>text</div>"},
        {".on { color: #ff0000 }", "<button id='a'>Go</button>"},
        {".on { color: #ff0000 }", "<div id='a'>a <button style='color:inherit'>Go</button> b</div>"},
        // The colour of the text, in other things.
        {"#a { border: 3px solid; background: currentColor } .on { color: #ff0000 }", "<div id='a'>&nbsp;</div>"},
        {"#a { text-decoration: underline } .on { color: #ff0000 }", "<div id='a'>under</div>"},
        {"#a { text-decoration: line-through #00ff00 } .on { color: #ff0000 }", "<div id='a'>through</div>"},
        {"#a { text-decoration: underline #00ff00 } #a.on { text-decoration-color: #ff0000 }", "<div id='a'>under</div>"},
        {".on { color: #ff0000; text-decoration: underline }", "<div id='a'>under</div>"},
        {"#a { text-shadow: 2px 2px 1px } .on { color: #ff0000 }", "<div id='a'>shadow</div>"},
        {"#a { text-shadow: 2px 2px 1px #00ff00 } .on { color: #ff0000 }", "<div id='a'>shadow</div>"},
        {"#a { text-shadow: 1px 1px #00ff00, 3px 3px } .on { color: #ff0000 }", "<div id='a'>shadow</div>"},
        {"#a { text-shadow: 2px 2px 1px #00ff00 } .on { color: transparent }", "<div id='a'>shadow</div>"},
        // What is cut off.
        {"#a { width: 60px; overflow: hidden; white-space: nowrap; text-overflow: ellipsis } .on { color: #ff0000 }",
         "<div id='a'>A line that is too long</div>"},
        {"#a { letter-spacing: 2px; text-align: center } .on { color: #ff0000 }", "<div id='a'>two words on lines</div>"},
    };
    for (const auto& page : kPages) {
        expectTheColourOfANewPage(page.css, page.body, kTurnOn);
    }
}

TEST_F(TextColorTest, ATextFieldTakesItToo) {
    const std::string css = "input, textarea { width: 120px; border: 0; background: #ffffff; color: #000000 }"
                            ".on { color: #ff0000 }";
    for (const char* prepare : {"", "a.focus(); a.setSelectionRange(1, 3);", "a.focus(); a.setSelectionRange(2, 2);"}) {
        for (const char* field : {"<input id='a' value='value'>", "<input id='a' placeholder='name'>",
                                  "<textarea id='a'>two\nlines</textarea>"}) {
            const std::string body = std::string(field) + "<script>const a = document.getElementById('a');" + prepare +
                                     "</script>";
            expectTheColourOfANewPage(css, body, kTurnOn);
        }
    }
}

TEST_F(TextColorTest, AnElementThatGoesWithTheChangeLeavesNoTrace) {
    const std::string css = ".on { color: #ff0000 }";
    const std::string body = "<div id='a'>before <span id='b'>inside</span> after</div><p id='c'>other</p>";
    for (const char* also : {"b.remove()", "b.style.display = 'none'", "document.getElementById('c').appendChild(b)",
                             "b.textContent = ''", "document.getElementById('a').innerHTML = 'new'"}) {
        expectTheColourOfANewPage(css, body,
                                  std::string("{ const b = document.getElementById('b'); b.style.color = '#0000ff';") +
                                      kTurnOn + ";" + also + " }");
    }
}

TEST_F(TextColorTest, TransitionsAndAnimationsGoThroughTheColours) {
    for (const char* css : {"#a { transition: color 4s linear } .on { color: #ff0000 }",
                            "@keyframes warm { to { color: #ff0000 } } .on { animation: warm 4s linear }"}) {
        load(css, "<div id='a'>text</div>");
        std::vector<uint8_t> last = pixels();
        run(kTurnOn);
        for (int step = 0; step < 2; ++step) {
            xgu_tick(clock_ += 1.0);
            const std::vector<uint8_t> now = pixels();
            EXPECT_GT(differing(last, now), 0u) << css;
            last = now;
        }
        // The same colour, given for good.
        run("{ const a = document.getElementById('a'); const now = getComputedStyle(a).color;"
            "a.style.transition = a.style.animation = 'none'; a.style.color = now }");
        ASSERT_EQ(xgu_view_repaint(view_), XGU_OK);
        EXPECT_EQ(differing(last, pixels()), 0u) << css;
    }
}
