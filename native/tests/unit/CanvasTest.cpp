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
// 4 by 2 pixels: the left half red, the right half blue.
const std::string kPicture = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAACCAYAAAB/qH1jAAAAAXNSR0IArs"
                             "4c6QAAAARnQU1BAACxjwv8YQUAAAAJcEhZcwAADsMAAA7DAcdvqGQAAAAVSURBVBhXY/jPwPAfhKHUfzgLJgAABykP8UQIshQAAAAASUVORK5CYII=";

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

TEST_F(CanvasTest, GradientsLieWhereTheyWereGiven) {
    load("const g = ctx.createLinearGradient(0, 0, 100, 0);"
         "g.addColorStop(0, '#000'); g.addColorStop(1, '#fff');"
         "ctx.fillStyle = g; ctx.fillRect(0, 0, 100, 25);"
         "ctx.save(); ctx.translate(0, 25); ctx.scale(0.5, 1); ctx.fillRect(0, 0, 200, 25); ctx.restore();"
         "const later = ctx.createLinearGradient(0, 0, 100, 0); ctx.fillStyle = later;"
         "later.addColorStop(0, '#f00'); later.addColorStop(1, '#f00'); ctx.fillRect(0, 50, 50, 25);"
         "ctx.fillStyle = ctx.createLinearGradient(0, 0, 100, 0); ctx.fillRect(50, 50, 50, 25);"
         "const r = ctx.createRadialGradient(25.5, 87.5, 0, 25.5, 87.5, 12); r.addColorStop(0, '#00f');"
         "r.addColorStop(1, '#0f0'); ctx.fillStyle = r; ctx.fillRect(0, 75, 100, 25);");
    capture();
    EXPECT_PRED5(looksLike, pixel(25, 10), 65, 65, 65, 255) << pixel(25, 10);
    EXPECT_PRED5(looksLike, pixel(25, 35), 130, 130, 130, 255) << "made under scale(0.5, 1), and drawn under it";
    EXPECT_PRED5(looksLike, pixel(25, 60), 255, 0, 0, 255) << "stops added after it was set count";
    EXPECT_PRED5(looksLike, pixel(75, 60), 255, 255, 255, 255) << "without stops it paints nothing";
    EXPECT_PRED5(looksLike, pixel(25, 87), 0, 0, 255, 255) << pixel(25, 87);
    EXPECT_PRED5(looksLike, pixel(75, 87), 0, 255, 0, 255) << "beyond the last circle, the last stop";
    EXPECT_EQ(eval("[ctx.fillStyle === r, r instanceof CanvasGradient, String(r),"
                   " (ctx.fillStyle = 'red', ctx.fillStyle)].join()"),
              "true,true,[object CanvasGradient],#ff0000");
}

TEST_F(CanvasTest, GradientsCheckWhatTheyAreGiven) {
    load("const g = ctx.createLinearGradient(0, 0, 1, 1);"
         "const caught = f => { try { f(); return 'no error'; } catch (e) { return e.name; } };");
    EXPECT_EQ(eval("[caught(() => g.addColorStop(1.5, 'red')), caught(() => g.addColorStop(-0.1, 'red')),"
                   " caught(() => g.addColorStop(NaN, 'red')), caught(() => g.addColorStop(0.5, 'nope')),"
                   " caught(() => g.addColorStop(0.5, 'currentcolor')), caught(() => g.addColorStop(0.5))].join()"),
              "IndexSizeError,IndexSizeError,TypeError,SyntaxError,no error,TypeError");
    EXPECT_EQ(eval("[caught(() => ctx.createRadialGradient(0, 0, -1, 0, 0, 1)),"
                   " caught(() => ctx.createLinearGradient(0, 0, Infinity, 0)),"
                   " caught(() => ctx.createConicGradient(0, 0)), caught(() => new CanvasGradient())].join()"),
              "IndexSizeError,TypeError,TypeError,TypeError");
}

TEST_F(CanvasTest, APath2DIsMovedByTheTransformationItIsDrawnWith) {
    load("const p = new Path2D(); p.rect(0, 0, 20, 20);"
         "const copy = new Path2D(p); copy.rect(80, 80, 20, 20);"
         "ctx.save(); ctx.translate(50, 0); ctx.fill(p); ctx.restore();"
         "ctx.fillStyle = '#00f'; ctx.fill(new Path2D('M 0 50 h 20 v 20 h -20 Z'));"
         "const twice = new Path2D(); twice.addPath(p, {e: 50, f: 50}); twice.addPath(p, {a: 0.5, d: 0.5, e: 55, f: "
         "55});"
         "ctx.fillStyle = '#f00'; ctx.fill(twice, 'evenodd');");
    capture();
    EXPECT_PRED5(looksLike, pixel(60, 10), 0, 0, 0, 255) << pixel(60, 10);
    EXPECT_PRED5(looksLike, pixel(10, 10), 255, 255, 255, 255) << "the path itself did not move";
    EXPECT_PRED5(looksLike, pixel(90, 90), 255, 255, 255, 255) << "a copy is a path of its own";
    EXPECT_PRED5(looksLike, pixel(10, 60), 0, 0, 255, 255) << "SVG path data";
    EXPECT_PRED5(looksLike, pixel(52, 52), 255, 0, 0, 255) << pixel(52, 52);
    EXPECT_PRED5(looksLike, pixel(60, 60), 255, 255, 255, 255) << "evenodd cuts the smaller square out";
    EXPECT_EQ(eval("(ctx.translate(50, 0), [ctx.isPointInPath(p, 60, 10), ctx.isPointInPath(p, 10, 10),"
                   " ctx.isPointInPath(twice, 110, 60, 'evenodd'), ctx.isPointInStroke(p, 50, 10)].join())"),
              "true,false,false,true")
        << "the point is in the bitmap, and the path goes through the transformation";
    EXPECT_EQ(eval("(new Path2D('M 0 0 L x'), new Path2D('M 0 0 L x'), 'made')"), "made");
    EXPECT_EQ(count("has an error, so the path is empty"), 1u);
    EXPECT_EQ(eval("(() => { try { Path2D(); } catch (e) { return e.name; } })()"), "TypeError");
}

TEST_F(CanvasTest, RoundRectCutsTheCornersAndChecksItsRadii) {
    load("ctx.beginPath(); ctx.roundRect(10, 10, 80, 80, 30); ctx.fill();"
         "const caught = f => { try { f(); return 'no error'; } catch (e) { return e.name; } };");
    capture();
    EXPECT_PRED5(looksLike, pixel(12, 12), 255, 255, 255, 255) << "the corner is cut";
    EXPECT_PRED5(looksLike, pixel(50, 11), 0, 0, 0, 255) << "the edge is not";
    EXPECT_PRED5(looksLike, pixel(50, 50), 0, 0, 0, 255);
    EXPECT_EQ(
        eval("[caught(() => ctx.roundRect(0, 0, 10, 10, [1, 2, 3, 4, 5])), caught(() => ctx.roundRect(0, 0, 10, 10, "
             "[])),"
             " caught(() => ctx.roundRect(0, 0, 10, 10, -1)), caught(() => ctx.roundRect(0, 0, 10, 10, {x: 1, y: -2})),"
             " caught(() => ctx.roundRect(0, 0, 10, 10, [Infinity, -1])), caught(() => new Path2D().roundRect(0, 0, 1, "
             "1))].join()"),
        "RangeError,RangeError,RangeError,RangeError,no error,no error")
        << "a radius that is not finite draws nothing, before the next is checked";
    run("ctx.fillStyle = '#f00'; ctx.beginPath(); ctx.roundRect(100, 100, -80, -80, [0, 30]); ctx.fill();");
    capture();
    EXPECT_PRED5(looksLike, pixel(22, 22), 255, 0, 0, 255)
        << "drawn from the bottom right, the top left is the corner of 0";
    EXPECT_PRED5(looksLike, pixel(88, 22), 255, 255, 255, 255) << "and the top right of 30";
}

TEST_F(CanvasTest, DrawImageTakesAPictureOrACanvas) {
    load("const img = new Image(); img.src = '" + kPicture +
         "';"
         "ctx.imageSmoothingEnabled = false;"
         "ctx.drawImage(img, 0, 0, 40, 20);"
         "ctx.drawImage(img, 2, 0, 2, 2, 50, 0, 20, 20);"
         "ctx.drawImage(img, -2, 0, 4, 2, 0, 30, 40, 20);"
         "ctx.imageSmoothingEnabled = true; ctx.drawImage(img, 2, 0, 2, 2, 50, 30, 20, 20);"
         "const sprite = document.createElement('canvas'); sprite.width = 10; sprite.height = 10;"
         "const s = sprite.getContext('2d'); s.fillStyle = '#0f0'; s.fillRect(0, 0, 10, 10);"
         "ctx.globalAlpha = 0.5; ctx.drawImage(sprite, 80, 80); ctx.globalAlpha = 1;"
         "ctx.drawImage(sprite, 60, 60, 10, 10);");
    capture();
    EXPECT_PRED5(looksLike, pixel(5, 5), 255, 0, 0, 255) << pixel(5, 5);
    EXPECT_PRED5(looksLike, pixel(35, 5), 0, 0, 255, 255) << "nearest: the halves stay sharp";
    EXPECT_PRED5(looksLike, pixel(52, 5), 0, 0, 255, 255) << "the right half alone";
    EXPECT_PRED5(looksLike, pixel(68, 18), 0, 0, 255, 255) << pixel(68, 18);
    EXPECT_PRED5(looksLike, pixel(10, 40), 255, 255, 255, 255) << "what lies left of the picture is cut away";
    EXPECT_PRED5(looksLike, pixel(30, 40), 255, 0, 0, 255) << "and the rest keeps its place";
    EXPECT_PRED5(looksLike, pixel(50, 40), 0, 0, 255, 255) << "smoothed, a part takes nothing from its neighbours";
    EXPECT_PRED5(looksLike, pixel(85, 85), 127, 255, 127, 255) << "a canvas, with globalAlpha";
    EXPECT_PRED5(looksLike, pixel(65, 65), 0, 255, 0, 255) << pixel(65, 65);
}

TEST_F(CanvasTest, DrawImageChecksWhatItIsGiven) {
    load("const img = new Image(); img.src = '" + kPicture +
         "';"
         "const caught = f => { try { f(); return 'drew'; } catch (e) { return e.name; } };"
         "const broken = new Image(); broken.src = 'data:image/png;base64,AAAA';"
         "const empty = document.createElement('canvas'); empty.width = 0;");
    EXPECT_EQ(eval("[caught(() => ctx.drawImage(img, 0, 0, 1)), caught(() => ctx.drawImage(img, 0)),"
                   " caught(() => ctx.drawImage({}, 0, 0)), caught(() => ctx.drawImage(broken, 0, 0)),"
                   " caught(() => ctx.drawImage(empty, 0, 0)), caught(() => ctx.drawImage(new Image(), 0, 0)),"
                   " caught(() => ctx.drawImage(img, NaN, 0)), caught(() => ctx.drawImage(c, 0, 0))].join()"),
              "TypeError,TypeError,TypeError,InvalidStateError,InvalidStateError,drew,drew,drew")
        << "an <img> without a picture yet and a canvas without a drawing draw nothing";
    EXPECT_EQ(eval("(() => { const t = new Image(); t.src = 'unity:minimap'; ctx.drawImage(t, 0, 0);"
                   " ctx.drawImage(t, 0, 0); return 'ok'; })()"),
              "ok");
    EXPECT_EQ(count("cannot draw a texture of the game"), 1u);
    EXPECT_EQ(eval("[ctx.imageSmoothingQuality, (ctx.imageSmoothingQuality = 'high', ctx.imageSmoothingQuality),"
                   " (ctx.imageSmoothingQuality = 'best', ctx.imageSmoothingQuality)].join()"),
              "low,high,high");
}

TEST_F(CanvasTest, ImageSmoothingChoosesHowAPictureIsShrunk) {
    // A checkerboard of single pixels, 9 times smaller: each pixel of the canvas
    // falls on the centre of one of the board, black or white, unless mipmaps
    // average them to grey.
    load("const board = document.createElement('canvas'); board.width = 72; board.height = 72;"
         "const b = board.getContext('2d'); b.fillStyle = '#fff'; b.fillRect(0, 0, 72, 72); b.fillStyle = '#000';"
         "for (let y = 0; y < 72; y++) for (let x = y & 1; x < 72; x += 2) b.fillRect(x, y, 1, 1);"
         "ctx.imageSmoothingEnabled = false; ctx.drawImage(board, 0, 0, 8, 8);"
         "ctx.imageSmoothingEnabled = true; ctx.drawImage(board, 10, 0, 8, 8);"
         "ctx.imageSmoothingQuality = 'medium'; ctx.drawImage(board, 20, 0, 8, 8);"
         "ctx.imageSmoothingQuality = 'high'; ctx.drawImage(board, 30, 0, 8, 8);"
         "const p = ctx.createPattern(board, 'repeat'); p.setTransform({a: 1 / 9, d: 1 / 9});"
         "ctx.fillStyle = p; ctx.fillRect(40, 0, 8, 8);");
    capture();
    for (const int left : {0, 10}) {
        EXPECT_PRED5(looksLike, pixel(left + 2, 3), 255, 255, 255, 255) << left;
        EXPECT_PRED5(looksLike, pixel(left + 3, 3), 0, 0, 0, 255) << left;
    }
    for (const int left : {20, 30, 40}) {
        EXPECT_PRED5(looksLike, pixel(left + 2, 3), 127, 127, 127, 255) << left;
        EXPECT_PRED5(looksLike, pixel(left + 3, 3), 127, 127, 127, 255) << left;
    }
}

TEST_F(CanvasTest, APatternRepeatsItsPictureFromTheOrigin) {
    load("const img = new Image(); img.src = '" + kPicture +
         "';"
         "ctx.imageSmoothingEnabled = false;"
         "const p = ctx.createPattern(img, 'repeat'); ctx.fillStyle = p; ctx.fillRect(0, 0, 100, 10);"
         "ctx.fillStyle = ctx.createPattern(img, 'no-repeat'); ctx.fillRect(0, 20, 100, 10);"
         "ctx.translate(0, 40); ctx.fillRect(0, 0, 100, 10);"
         "const big = ctx.createPattern(img, 'repeat-y'); big.setTransform({a: 10, d: 10});"
         "ctx.setTransform(1, 0, 0, 1, 0, 0); ctx.fillStyle = big; ctx.fillRect(0, 60, 100, 30);");
    capture();
    EXPECT_PRED5(looksLike, pixel(1, 1), 255, 0, 0, 255) << pixel(1, 1);
    EXPECT_PRED5(looksLike, pixel(3, 1), 0, 0, 255, 255) << pixel(3, 1);
    EXPECT_PRED5(looksLike, pixel(5, 1), 255, 0, 0, 255) << "repeated";
    EXPECT_PRED5(looksLike, pixel(1, 1 + 20), 255, 255, 255, 255) << "from the origin, which is above";
    EXPECT_PRED5(looksLike, pixel(1, 41), 255, 0, 0, 255) << "moved with the transformation";
    EXPECT_PRED5(looksLike, pixel(5, 41), 255, 255, 255, 255) << "once";
    EXPECT_PRED5(looksLike, pixel(5, 65), 255, 0, 0, 255) << "setTransform scales it: 0 to 20 is red";
    EXPECT_PRED5(looksLike, pixel(25, 85), 0, 0, 255, 255) << "and 20 to 40 blue, repeated downwards";
    EXPECT_PRED5(looksLike, pixel(45, 65), 255, 255, 255, 255) << "repeat-y: right of the picture there is none";
    EXPECT_EQ(eval("[ctx.fillStyle === big, big instanceof CanvasPattern, String(big),"
                   " ctx.createPattern(new Image(), 'repeat'),"
                   " (() => { try { ctx.createPattern(img, 'tile'); } catch (e) { return e.name; } })()].join()"),
              "true,true,[object CanvasPattern],,SyntaxError");
}

TEST_F(CanvasTest, ACanvasTooLargeStaysEmpty) {
    load("ctx.fillRect(0, 0, 10, 10);", "<canvas id=c width=20000 height=10></canvas>");
    EXPECT_EQ(count("larger than the engine draws"), 1u);
    EXPECT_EQ(eval("(ctx.fillRect(0, 0, 5, 5), c.width = 50, ctx.fillRect(0, 0, 5, 5), 'ok')"), "ok");
    EXPECT_EQ(count("larger than the engine draws"), 1u) << "said once";
}

} // namespace
