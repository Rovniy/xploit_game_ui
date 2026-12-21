// <canvas> and CanvasRenderingContext2D: the element, the state of the context,
// paths and what they paint, as a page sees them and as the frame shows them.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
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

struct Pixel {
    int r = 0, g = 0, b = 0, a = 0;
};

std::ostream& operator<<(std::ostream& out, const Pixel& p) {
    return out << "rgba(" << p.r << ", " << p.g << ", " << p.b << ", " << p.a << ")";
}

// Within a step or two of rounding, which antialiasing and premultiplying cost.
bool looksLike(const Pixel& p, int r, int g, int b, int a) {
    return std::abs(p.r - r) <= 2 && std::abs(p.g - g) <= 2 && std::abs(p.b - b) <= 2 && std::abs(p.a - a) <= 2;
}

class CanvasTest : public ::testing::Test {
protected:
    static constexpr uint32_t kSize = 100;

    void SetUp() override {
        {
            std::lock_guard lock(g_logMutex);
            g_logs.clear();
        }
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.log_fn = &captureLog;
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu_set_log_callback(&captureLog, nullptr);
        xgu::Runtime::instance().render().setNoDevice();
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = kSize;
        desc.height = kSize;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "canvas-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    // A page with a canvas of 100 by 100 at the top left, white behind it, and
    // `script` run with `c` and `ctx`.
    void load(const std::string& script, const std::string& canvas = "<canvas id=c width=100 height=100></canvas>") {
        const std::string page = "<style>html,body{margin:0;background:#fff}canvas{display:block}</style>" + canvas +
                                 "<script>const c = document.getElementById('c'); const ctx = c.getContext('2d');" +
                                 script + "</script>";
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
        frames(3);
    }

    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            clock_ += 1.0 / 60.0;
            xgu_tick(clock_);
        }
    }

    void run(const std::string& script) {
        ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK);
        frames(2);
    }

    std::string eval(const std::string& expression) {
        const std::string prefix = "EVAL" + std::to_string(++evals_) + " ";
        const std::string script = "console.log('" + prefix + "' + String(" + expression + "))";
        if (xgu_view_execute_js(view_, script.c_str(), nullptr) != XGU_OK) {
            return "(execute_js failed)";
        }
        frames(2);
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

    static size_t count(const std::string& text) {
        std::lock_guard lock(g_logMutex);
        size_t found = 0;
        for (const std::string& line : g_logs) {
            found += line.find(text) != std::string::npos ? 1 : 0;
        }
        return found;
    }

    // Takes the frame shown now; pixel() reads it.
    void capture() {
        const void* data = nullptr;
        uint32_t size = 0, w = 0, h = 0;
        ASSERT_TRUE(xgu_view_acquire_pixels(view_, &data, &size, &w, &h, nullptr)) << "no frame was painted";
        const auto* bytes = static_cast<const uint8_t*>(data);
        frame_.assign(bytes, bytes + size);
        width_ = w;
        height_ = h;
        xgu_view_release_pixels(view_);
    }

    Pixel pixel(uint32_t x, uint32_t y) const {
        if (x >= width_ || y >= height_) {
            return Pixel{-1, -1, -1, -1};
        }
        const size_t offset = (static_cast<size_t>(height_ - 1 - y) * width_ + x) * 4;
        return Pixel{frame_[offset], frame_[offset + 1], frame_[offset + 2], frame_[offset + 3]};
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    double clock_ = 0.0;
    int evals_ = 0;
    std::vector<uint8_t> frame_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
};

TEST_F(CanvasTest, OneContextForEachCanvas) {
    load("", "<canvas id=c></canvas>");
    EXPECT_EQ(eval("[ctx === c.getContext('2d'), ctx.canvas === c, c instanceof HTMLCanvasElement,"
                   " ctx instanceof CanvasRenderingContext2D, String(ctx)].join()"),
              "true,true,true,true,[object CanvasRenderingContext2D]");
    EXPECT_EQ(eval("[c.width, c.height, c.offsetWidth, c.offsetHeight].join()"), "300,150,300,150")
        << "300 by 150 without attributes, and that is the size of its box";
    EXPECT_EQ(eval("c.getContext('webgl') + ' ' + c.getContext('webgl2')"), "null null");
    EXPECT_EQ(count("has only the \"2d\" context"), 2u);
    EXPECT_EQ(eval("(c.width = 40, c.height = '20px', [c.getAttribute('width'), c.height, c.offsetWidth].join())"),
              "40,0,40")
        << "the property takes a number, and '20px' is NaN, which is 0";
    EXPECT_EQ(eval("(c.setAttribute('height', ' 25px'), c.height + ' ' + c.offsetHeight)"), "25 25")
        << "the attribute is read as HTML reads a number";
    EXPECT_EQ(eval("(c.setAttribute('height', 'x'), c.height)"), "150") << "no number: the default";
    EXPECT_EQ(eval("(c.height = 25, c.style.width = '80px', c.offsetWidth + ' ' + c.offsetHeight + ' ' + c.width)"),
              "80 50 40")
        << "CSS sizes the box and not the bitmap, and the box keeps the ratio of the bitmap";
    EXPECT_EQ(eval("typeof document.createElement('canvas').getContext('2d').fillRect"), "function")
        << "a canvas outside the document draws too";
}

TEST_F(CanvasTest, TheStateTakesOnlyWhatABrowserTakes) {
    load("ctx.lineWidth = 3; ctx.lineWidth = -1; ctx.lineWidth = 0; ctx.lineWidth = NaN; ctx.lineWidth = 'x';"
         "ctx.globalAlpha = 0.5; ctx.globalAlpha = 2; ctx.fillStyle = '#123'; ctx.fillStyle = 'nonsense';"
         "ctx.fillStyle = 42; ctx.strokeStyle = 'rgb(255 0 0 / 50%)'; ctx.lineCap = 'round'; ctx.lineCap = 'flat';"
         "ctx.globalCompositeOperation = 'xor'; ctx.globalCompositeOperation = 'nope'; ctx.shadowBlur = -2;"
         "ctx.miterLimit = 4; ctx.setLineDash([1, 2, 3]); ctx.setLineDash([1, -1]);");
    EXPECT_EQ(eval("[ctx.lineWidth, ctx.globalAlpha, ctx.fillStyle, ctx.strokeStyle, ctx.lineCap,"
                   " ctx.globalCompositeOperation, ctx.shadowBlur, ctx.miterLimit, ctx.getLineDash()].join('|')"),
              "3|0.5|#112233|rgba(255, 0, 0, 0.5)|round|xor|0|4|1,2,3,1,2,3");
    EXPECT_EQ(eval("(ctx.save(), ctx.fillStyle = 'red', ctx.lineWidth = 9, ctx.translate(5, 6), ctx.restore(),"
                   " ctx.restore(), [ctx.fillStyle, ctx.lineWidth, ctx.getTransform().e].join())"),
              "#112233,3,0")
        << "restore() brings back what save() kept, and one too many does nothing";
    EXPECT_EQ(eval("(c.width = 100, [ctx.lineWidth, ctx.fillStyle, ctx.getLineDash().length].join())"), "1,#000000,0")
        << "setting the width starts the context again, even to the width it had";
    EXPECT_EQ(eval("(ctx.fillStyle = 'currentcolor', ctx.fillStyle)"), "#000000");
}

TEST_F(CanvasTest, ArgumentsAreCheckedAsInABrowser) {
    load("");
    EXPECT_EQ(eval("(() => { try { ctx.fillRect(1, 2, 3); return 'no'; } catch (e) { return e.name; } })()"),
              "TypeError");
    EXPECT_EQ(eval("(() => { try { ctx.arc(0, 0, -1, 0, 1); return 'no'; } catch (e) { return e.name; } })()"),
              "IndexSizeError");
    EXPECT_EQ(eval("(() => { try { ctx.fill('wild'); return 'no'; } catch (e) { return e.name; } })()"), "TypeError");
    EXPECT_EQ(
        eval("(() => { try { CanvasRenderingContext2D.prototype.fill.call({}); } catch (e) { return e.name; } })()"),
        "TypeError");
    EXPECT_EQ(eval("(ctx.fillRect(NaN, 0, 10, 10), ctx.moveTo(Infinity, 0), 'ignored')"), "ignored");
}

TEST_F(CanvasTest, WhatIsDrawnShowsInTheFrame) {
    load("ctx.fillStyle = '#ff0000'; ctx.fillRect(10, 10, 30, 30);"
         "ctx.fillStyle = 'rgba(0, 0, 255, 0.5)'; ctx.fillRect(60, 10, 30, 30);"
         "ctx.beginPath(); ctx.arc(25, 75, 15, 0, Math.PI * 2); ctx.fillStyle = '#00ff00'; ctx.fill();");
    capture();
    EXPECT_PRED5(looksLike, pixel(25, 25), 255, 0, 0, 255) << pixel(25, 25);
    EXPECT_PRED5(looksLike, pixel(5, 5), 255, 255, 255, 255) << "white of the page through the empty canvas";
    EXPECT_PRED5(looksLike, pixel(75, 25), 127, 127, 255, 255) << pixel(75, 25);
    EXPECT_PRED5(looksLike, pixel(25, 75), 0, 255, 0, 255) << pixel(25, 75);
    EXPECT_PRED5(looksLike, pixel(5, 75), 255, 255, 255, 255) << "outside the circle";

    run("ctx.clearRect(0, 0, 50, 50)");
    capture();
    EXPECT_PRED5(looksLike, pixel(25, 25), 255, 255, 255, 255) << "a drawing later shows in its frame";
    EXPECT_PRED5(looksLike, pixel(75, 25), 127, 127, 255, 255) << "clearRect cleared only its rectangle";

    run("c.width = c.width");
    capture();
    EXPECT_PRED5(looksLike, pixel(75, 25), 255, 255, 255, 255) << "setting the width clears the canvas";
}

TEST_F(CanvasTest, TransformationsApplyWhenThePathIsMade) {
    load("ctx.fillStyle = '#000';"
         "ctx.beginPath(); ctx.moveTo(10, 10); ctx.scale(2, 2); ctx.lineTo(20, 5); ctx.lineTo(20, 20);"
         "ctx.setTransform(1, 0, 0, 1, 0, 0); ctx.lineTo(10, 40); ctx.closePath(); ctx.fill();"
         "ctx.setTransform({a: 1, d: 1, e: 50, f: 50}); ctx.fillRect(0, 0, 10, 10);");
    EXPECT_EQ(eval("[ctx.isPointInPath(38, 20), ctx.isPointInPath(45, 20), ctx.isPointInPath(15, 30)].join()"),
              "true,false,true")
        << "(20, 5) and (20, 20) were made under scale(2): (40, 10) and (40, 40)";
    capture();
    EXPECT_PRED5(looksLike, pixel(38, 20), 0, 0, 0, 255) << pixel(38, 20);
    EXPECT_PRED5(looksLike, pixel(55, 55), 0, 0, 0, 255) << "setTransform with a matrix object";
    EXPECT_PRED5(looksLike, pixel(45, 55), 255, 255, 255, 255);
}

TEST_F(CanvasTest, AClipLastsUntilRestore) {
    load("ctx.save(); ctx.beginPath(); ctx.rect(0, 0, 50, 100); ctx.clip();"
         "ctx.fillStyle = '#0000ff'; ctx.fillRect(0, 0, 100, 50); ctx.restore();"
         "ctx.fillStyle = '#ff0000'; ctx.fillRect(0, 50, 100, 50);");
    capture();
    EXPECT_PRED5(looksLike, pixel(25, 25), 0, 0, 255, 255) << pixel(25, 25);
    EXPECT_PRED5(looksLike, pixel(75, 25), 255, 255, 255, 255) << "clipped away";
    EXPECT_PRED5(looksLike, pixel(75, 75), 255, 0, 0, 255) << "the clip went with restore()";
}

TEST_F(CanvasTest, CompositeOperationsAndShadows) {
    load("ctx.fillStyle = '#ff0000'; ctx.fillRect(0, 0, 100, 50);"
         "ctx.globalCompositeOperation = 'copy'; ctx.fillStyle = '#0000ff'; ctx.fillRect(0, 0, 20, 20);"
         "ctx.globalCompositeOperation = 'source-over';"
         "ctx.shadowColor = '#000000'; ctx.shadowOffsetX = 30; ctx.scale(2, 2);"
         "ctx.fillStyle = '#00ff00'; ctx.fillRect(0, 30, 10, 10);");
    capture();
    EXPECT_PRED5(looksLike, pixel(10, 10), 0, 0, 255, 255) << pixel(10, 10);
    EXPECT_PRED5(looksLike, pixel(60, 25), 255, 255, 255, 255) << "copy cleared what was outside the shape";
    EXPECT_PRED5(looksLike, pixel(10, 70), 0, 255, 0, 255) << pixel(10, 70);
    EXPECT_PRED5(looksLike, pixel(45, 70), 0, 0, 0, 255) << "the offset of a shadow is not scaled: 20 + 30";
    EXPECT_PRED5(looksLike, pixel(65, 70), 255, 255, 255, 255) << pixel(65, 70);
}

TEST_F(CanvasTest, StrokesFollowTheLineStyle) {
    load("ctx.strokeStyle = '#000'; ctx.lineWidth = 10; ctx.lineCap = 'butt';"
         "ctx.beginPath(); ctx.moveTo(20, 20); ctx.lineTo(80, 20); ctx.stroke();"
         "ctx.lineCap = 'square'; ctx.beginPath(); ctx.moveTo(20, 50); ctx.lineTo(80, 50); ctx.stroke();"
         "ctx.setLineDash([10, 10]); ctx.lineCap = 'butt';"
         "ctx.beginPath(); ctx.moveTo(0, 80); ctx.lineTo(100, 80); ctx.stroke();");
    EXPECT_EQ(eval("[ctx.isPointInStroke(45, 84), ctx.isPointInStroke(45, 86), ctx.isPointInStroke(15, 80)].join()"),
              "true,false,false")
        << "the current path is the dashed line, and its gaps are not in the stroke";
    capture();
    EXPECT_PRED5(looksLike, pixel(17, 20), 255, 255, 255, 255) << "a butt cap ends at the point";
    EXPECT_PRED5(looksLike, pixel(17, 50), 0, 0, 0, 255) << "a square cap goes half the width beyond it";
    EXPECT_PRED5(looksLike, pixel(5, 80), 0, 0, 0, 255);
    EXPECT_PRED5(looksLike, pixel(15, 80), 255, 255, 255, 255) << "the gap of the dash";
}

TEST_F(CanvasTest, ACanvasTooLargeStaysEmpty) {
    load("ctx.fillRect(0, 0, 10, 10);", "<canvas id=c width=20000 height=10></canvas>");
    EXPECT_EQ(count("larger than the engine draws"), 1u);
    EXPECT_EQ(eval("(ctx.fillRect(0, 0, 5, 5), c.width = 50, ctx.fillRect(0, 0, 5, 5), 'ok')"), "ok");
    EXPECT_EQ(count("larger than the engine draws"), 1u) << "said once";
}

} // namespace
