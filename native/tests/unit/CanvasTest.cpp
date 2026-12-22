// <canvas> and CanvasRenderingContext2D: the element, the state of the context,
// paths and what they paint, as a page sees them and as the frame shows them.

#include "core/Runtime.h"
#include "paint/CanvasText.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <sstream>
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
                             "4c6QAAAARnQU1BAACxjwv8YQUAAAAJcEhZcwAADsMAAA7DAcdvqGQAAAAVSURBVBhXY/"
                             "jPwPAfhKHUfzgLJgAABykP8UQIshQAAAAASUVORK5CYII=";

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

// Shapes of every kind, for the tests of what a shape can touch. Each leaves its ink
// inside 100 by 100.
const char* const kShapes =
    "const small = document.createElement('canvas'); small.width = small.height = 8;"
    "small.getContext('2d').fillRect(1, 1, 6, 6);"
    "const line = () => { const p = new Path2D(); p.moveTo(40, 60); p.lineTo(50, 30); p.lineTo(53, 60); return p; };"
    "const shapes = {"
    " fillRect: x => x.fillRect(30.5, 40, 20, 9), negative: x => x.fillRect(50, 50, -20, -10),"
    " strokeRect: x => { x.lineWidth = 7; x.strokeRect(40, 40, 20, 20); },"
    " hairline: x => { x.lineWidth = 0.1; x.strokeRect(40, 40, 20, 20); },"
    " fill: x => x.fill(line()), miter: x => { x.lineWidth = 5; x.stroke(line()); },"
    " square: x => { x.lineWidth = 9; x.lineCap = 'square'; x.lineJoin = 'round'; x.stroke(line()); },"
    " dashed: x => { x.setLineDash([5, 3]); x.lineWidth = 4; x.stroke(line()); },"
    " turned: x => { x.translate(50, 50); x.rotate(0.7); x.scale(-1.5, 0.6); x.lineWidth = 6; x.strokeRect(-9, -9, 18, 18); },"
    " skewed: x => { x.transform(1, 0.3, -0.4, 1, 30, 10); x.fillRect(20, 20, 20, 20); },"
    " text: x => { x.font = 'italic 30px \"Segoe UI\"'; x.fillText('fjQ', 20, 60); },"
    " centred: x => { x.font = '24px Arial'; x.textAlign = 'center'; x.textBaseline = 'top'; x.fillText('Wgj', 50, 30); },"
    " squeezed: x => { x.font = '24px Arial'; x.lineWidth = 5; x.textAlign = 'right';"
    "   x.strokeText('squeezed', 80, 60, 40); },"
    " image: x => x.drawImage(small, 30, 30, 40, 20), part: x => x.drawImage(small, 0, 0, 4, 4, 30, 30, 40, 20),"
    " gradient: x => { const g = x.createLinearGradient(30, 0, 60, 0); g.addColorStop(0, '#000');"
    "   g.addColorStop(1, '#000'); x.fillStyle = g; x.fillRect(30, 30, 30, 30); }};"
    "const make = (w, h) => { const c = document.createElement('canvas'); c.width = w; c.height = h;"
    " return c.getContext('2d'); };"
    // The largest difference of the alpha of two pictures of 100 by 100.
    "const worst = (a, b) => { let most = 0; for (let i = 3; i < a.data.length; i += 4)"
    " most = Math.max(most, Math.abs(a.data[i] - b.data[i])); return most; };";

TEST_F(CanvasTest, AShadowWithoutBlurIsTheWholeShape) {
    load(kShapes);
    // The layer of a shadow is as large as the shape needs, so ink outside what the
    // engine takes for its bounds would be missing here.
    EXPECT_EQ(eval("Object.keys(shapes).filter(name => {"
                   " const plain = make(100, 100), cast = make(100, 200);"
                   " plain.save(); shapes[name](plain); plain.restore();"
                   " cast.shadowColor = '#000'; cast.shadowOffsetY = 100; shapes[name](cast);"
                   " const ink = plain.getImageData(0, 0, 100, 100);"
                   " return !ink.data.some(v => v > 0) || worst(ink, cast.getImageData(0, 0, 100, 100)) > 4"
                   "   || worst(ink, cast.getImageData(0, 100, 100, 100)) > 4; }).join()"),
              "");
}

TEST_F(CanvasTest, ABlurredShadowReachesAsFarAsItsBlur) {
    load(kShapes);
    // Both paths have two specks more: inside the shape, where they change nothing, and
    // far outside the bitmap, which makes the layer as large as the bitmap.
    EXPECT_EQ(eval("[0, 1, 6, 20, 60].filter(blur => {"
                   " const near = line(), far = line(); near.rect(48, 50, 1, 1); near.rect(49, 45, 1, 1);"
                   " far.rect(-900, -900, 1, 1); far.rect(900, 900, 1, 1);"
                   " const [a, b] = [near, far].map(p => { const x = make(100, 100); x.shadowColor = '#000';"
                   "   x.shadowBlur = blur; x.shadowOffsetX = -20; x.shadowOffsetY = 12; x.fill(p);"
                   "   return x.getImageData(0, 0, 100, 100); });"
                   " return worst(a, b) > 3; }).join()"),
              "");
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

TEST_F(CanvasTest, FontIsReadAsTheCssShorthandIs) {
    load("const set = v => { ctx.font = '10px sans-serif'; ctx.font = v; return ctx.font; };",
         "<canvas id=c width=100 height=100 style='font-size: 20px'></canvas>");
    EXPECT_EQ(eval("ctx.font"), "10px sans-serif");
    // As a browser writes them back.
    EXPECT_EQ(eval("[set('bold 20px Arial'), set('italic 600 1.5em \"Segoe UI\", serif'), set('12px/30px serif'),"
                   " set('700 10px serif'), set('oblique 10px a'), set('10PX Arial')].join('|')"),
              "bold 20px Arial|italic 600 30px \"Segoe UI\", serif|12px serif|bold 10px serif|"
              "italic 10px a|10px Arial");
    // What a browser ignores; small-caps is taken by a browser, not by the font
    // shorthand of the engine.
    EXPECT_EQ(eval("[set('nonsense'), set('20px'), set('inherit'), set('var(--x) 10px a'), set(''),"
                   " set('small-caps 12px serif')].join('|')"),
              "10px sans-serif|10px sans-serif|10px sans-serif|10px sans-serif|10px sans-serif|10px sans-serif");
    // em and % are of the font size of the canvas, and of 10px for one not shown.
    EXPECT_EQ(eval("[set('2em a'), set('50% a'), set('1rem a'),"
                   " (() => { const d = document.createElement('canvas').getContext('2d'); d.font = '2em a';"
                   " return d.font; })()].join('|')"),
              "40px a|10px a|16px a|20px a");
    EXPECT_EQ(eval("(ctx.save(), ctx.font = '30px a', ctx.restore(), ctx.font)"), "16px a");
    EXPECT_EQ(eval("(ctx.font = '30px a', ctx.reset(), ctx.font)"), "10px sans-serif");
}

// The numbers are those of Edge on Windows, for Segoe UI.
TEST_F(CanvasTest, AColourSetAgainIsTheSameOne) {
    load("", "<canvas id=c style='color:#102030'></canvas>");
    const std::string read = "(() => { const out = [];"
                             "for (const v of ['red', '#0f0', 'red', 'nonsense', '', 'rgba(1,2,3,0.5)', 'currentcolor', 'red',"
                             "'currentcolor', 'nonsense', '#0f0']) { ctx.fillStyle = v; out.push(ctx.fillStyle); }"
                             "c.style.color = '#405060'; c.offsetWidth;"
                             "ctx.fillStyle = 'currentcolor'; out.push(ctx.fillStyle); return out.join(' '); })()";
    EXPECT_EQ(eval(read), "#ff0000 #00ff00 #ff0000 #ff0000 #ff0000 rgba(1, 2, 3, 0.5) #102030 #ff0000 #102030 #102030 "
                          "#00ff00 #405060");
    // More colours than are remembered, twice each.
    EXPECT_EQ(eval("(() => { let wrong = 0;"
                   "for (let i = 0; i < 1000; ++i) { const v = '#' + (i * 7919 % 0xffffff).toString(16).padStart(6, '0');"
                   "ctx.fillStyle = v; wrong += ctx.fillStyle !== v; ctx.fillStyle = v; wrong += ctx.fillStyle !== v; }"
                   "return wrong; })()"),
              "0");
}

TEST_F(CanvasTest, OnlyAFontInRelativeUnitsAsksForTheLayout) {
    int asked = 0;
    const auto lengths = [&asked] {
        ++asked;
        return xgu::css::LengthContext{20.0f, 16.0f, 200.0f, 100.0f};
    };
    using namespace xgu::paint;
    EXPECT_EQ(parseCanvasFont("bold 12px/30px Arial, serif", lengths)->size, 12.0f);
    EXPECT_FALSE(parseCanvasFont("nonsense", lengths));
    EXPECT_FALSE(parseCanvasFont("20px", lengths));
    EXPECT_EQ(parseCanvasSpacing("3px", lengths)->px, 3.0f);
    EXPECT_EQ(parseCanvasSpacing("2em", lengths)->em, 2.0f) << "of the font it is drawn with";
    EXPECT_EQ(asked, 0);
    EXPECT_EQ(parseCanvasFont("2em a", lengths)->size, 40.0f);
    EXPECT_EQ(parseCanvasFont("50% a", lengths)->size, 10.0f);
    EXPECT_EQ(parseCanvasFont("10vw a", lengths)->size, 20.0f);
    EXPECT_EQ(parseCanvasSpacing("2rem", lengths)->px, 32.0f);
    EXPECT_EQ(asked, 4);

    load("c.style.fontSize = '30px';");
    EXPECT_EQ(eval("(c.style.fontSize = '40px', ctx.font = '2em a', ctx.font)"), "80px a")
        << "and then it is the layout of what the page has just changed";
}

TEST_F(CanvasTest, MeasureTextPlacesTheBaselinesAsABrowserDoes) {
    load("ctx.font = '20px \"Segoe UI\"';"
         "const round = v => Math.round(v * 100) / 100;"
         "const m = (t, b, a) => { ctx.textBaseline = b || 'alphabetic'; ctx.textAlign = a || 'start';"
         " const r = ctx.measureText(t); ctx.textBaseline = 'alphabetic'; ctx.textAlign = 'start'; return r; };");
    EXPECT_EQ(eval("(r => [r.width, r.actualBoundingBoxLeft, r.actualBoundingBoxRight, r.actualBoundingBoxAscent,"
                   " r.actualBoundingBoxDescent, r.fontBoundingBoxAscent, r.fontBoundingBoxDescent,"
                   " r.hangingBaseline, r.alphabeticBaseline, r.ideographicBaseline].map(round).join())(m('Hxg'))"),
              "35.16,-1,34.38,14,5,22,5,17.6,0,-5");
    EXPECT_EQ(eval("['top', 'hanging', 'middle', 'ideographic', 'bottom'].map(b => (r =>"
                   " [r.fontBoundingBoxAscent, r.actualBoundingBoxAscent, r.alphabeticBaseline].map(round).join('/'))"
                   "(m('Hxg', b))).join()"),
              "6.48/-1.52/-15.52,4.4/-3.6/-17.6,16.48/8.48/-5.52,27/19/5,26.48/18.48/4.48");
    // The em square: top is its top, bottom its bottom, middle its middle.
    EXPECT_EQ(eval("[m('H', 'top').emHeightAscent, m('H', 'bottom').emHeightDescent,"
                   " m('H', 'middle').emHeightAscent - m('H', 'middle').emHeightDescent,"
                   " m('H').emHeightAscent + m('H').emHeightDescent].map(round).join()"),
              "0,0,0,20");
    EXPECT_EQ(eval("['right', 'center', 'end'].map(a => (r => round(r.actualBoundingBoxLeft) + '/' +"
                   " round(r.actualBoundingBoxRight))(m('Hxg', '', a))).join()"),
              "34.16/-0.78,16.58/16.8,34.16/-0.78");
    EXPECT_EQ(eval("(() => { ctx.direction = 'rtl'; const r = m('Hxg'); ctx.direction = 'inherit';"
                   " return round(r.actualBoundingBoxLeft); })()"),
              "34.16")
        << "start is the right in rtl";
    EXPECT_EQ(eval("['b', 'x b', ' b', 'abc'].map(t => (r => round(r.actualBoundingBoxLeft) + '/' +"
                   " round(r.actualBoundingBoxRight))(m(t))).join()"),
              "-1/12,1/26.66,-6.48/17.48,0/30.93");
    EXPECT_EQ(eval("[m('').width, m(' ').actualBoundingBoxRight, m(' ').actualBoundingBoxAscent].join()"), "0,0,0");
}

TEST_F(CanvasTest, SpacesAndSpacingWidenALine) {
    load("ctx.font = '20px \"Segoe UI\"'; const w = t => ctx.measureText(t).width;"
         "const round = v => Math.round(v * 100) / 100;");
    EXPECT_EQ(eval("[w('a\\nb') === w('a b'), w('a\\tb') === w('a b'), w('a\\r\\fb') === w('a  b')].join()"),
              "true,true,true")
        << "a line has no breaks";
    EXPECT_EQ(eval("(() => { const plain = w('abc'); ctx.letterSpacing = '2px'; const two = w('abc');"
                   " ctx.letterSpacing = '0.1em'; const em = w('abc'); const ink = ctx.measureText('abc');"
                   " ctx.letterSpacing = '0px'; ctx.wordSpacing = '10px'; const words = w('a b c');"
                   " ctx.wordSpacing = '0px'; return [two - plain, em - plain, words - w('a b c'),"
                   " ink.actualBoundingBoxLeft, ink.actualBoundingBoxRight].map(round).join(); })()"),
              "6,6,20,0,34.93")
        << "the spacing comes after each letter, as in a browser";
    EXPECT_EQ(eval("[(ctx.letterSpacing = '1.5px', ctx.letterSpacing),"
                   " (ctx.letterSpacing = 'normal', ctx.letterSpacing), (ctx.letterSpacing = '10%', ctx.letterSpacing),"
                   " (ctx.letterSpacing = 'x', ctx.letterSpacing),"
                   " (ctx.letterSpacing = '0.1em', ctx.letterSpacing)].join()"),
              "1.5px,1.5px,1.5px,1.5px,0.1em");
    EXPECT_EQ(eval("[ctx.textAlign, ctx.textBaseline, ctx.direction, ctx.wordSpacing,"
                   " (ctx.textAlign = 'middle', ctx.textAlign),"
                   " (ctx.textBaseline = 'center', ctx.textBaseline)].join()"),
              "start,alphabetic,inherit,0px,start,alphabetic");
}

TEST_F(CanvasTest, TextIsDrawnWhereMeasureTextSaysItIs) {
    load("ctx.fillStyle = '#fff'; ctx.fillRect(0, 0, 100, 100); ctx.fillStyle = '#000';"
         "ctx.font = 'bold 14px \"Segoe UI\"';"
         "const cases = [['left', 'alphabetic', 4, 14], ['center', 'top', 50, 22], ['right', 'bottom', 96, 55],"
         " ['end', 'middle', 96, 66], ['start', 'hanging', 4, 78]];"
         "var boxes = cases.map(([a, b, x, y]) => { ctx.textAlign = a; ctx.textBaseline = b; ctx.fillText('Hxg', x, y);"
         " const m = ctx.measureText('Hxg'); return [x - m.actualBoundingBoxLeft, y - m.actualBoundingBoxAscent,"
         " x + m.actualBoundingBoxRight, y + m.actualBoundingBoxDescent]; });");
    std::istringstream numbers(eval("boxes.flat().join(' ')"));
    capture();
    for (int i = 0; i < 5; ++i) {
        float left = 0, top = 0, right = 0, bottom = 0;
        numbers >> left >> top >> right >> bottom;
        // Where it is dark, in the band of this line.
        int inkLeft = 100, inkTop = 100, inkRight = -1, inkBottom = -1;
        for (int y = std::max(0, static_cast<int>(top) - 2); y < std::min(100, static_cast<int>(bottom) + 3); ++y) {
            for (int x = 0; x < 100; ++x) {
                if (const int r = pixel(x, y).r; r >= 0 && r < 128) {
                    inkLeft = std::min(inkLeft, x);
                    inkRight = std::max(inkRight, x + 1);
                    inkTop = std::min(inkTop, y);
                    inkBottom = std::max(inkBottom, y + 1);
                }
            }
        }
        // Measured with the outset of ClearType, as a browser on Windows measures.
        EXPECT_NEAR(inkLeft, left, 2.5f) << "line " << i;
        EXPECT_NEAR(inkRight, right, 2.5f) << "line " << i;
        EXPECT_NEAR(inkTop, top, 1.6f) << "line " << i;
        EXPECT_NEAR(inkBottom, bottom, 1.6f) << "line " << i;
    }
}

TEST_F(CanvasTest, MaxWidthSqueezesALine) {
    load("ctx.fillStyle = '#fff'; ctx.fillRect(0, 0, 100, 100); ctx.fillStyle = '#000';"
         "ctx.font = '14px \"Segoe UI\"';"
         "ctx.fillText('MMMMMMMM', 10, 20, 40);"
         "ctx.fillText('MMMM', 10, 50, 0); ctx.fillText('MMMM', 10, 50, -5); ctx.fillText('MMMM', 10, 50, NaN);"
         "ctx.fillText('MM', 10, 85, 1000); var natural = ctx.measureText('MM').width;");
    const float natural = std::stof(eval("natural"));
    capture();
    const auto inkWidth = [this](int from, int to) {
        int left = 100, right = -1;
        for (int y = from; y < to; ++y) {
            for (int x = 0; x < 100; ++x) {
                if (const int r = pixel(x, y).r; r >= 0 && r < 128) {
                    left = std::min(left, x);
                    right = std::max(right, x + 1);
                }
            }
        }
        return right < 0 ? 0 : right - left;
    };
    EXPECT_NEAR(inkWidth(5, 25), 40, 2) << "squeezed to maxWidth";
    EXPECT_EQ(inkWidth(38, 58), 0) << "a maxWidth not above 0 draws nothing";
    EXPECT_NEAR(inkWidth(72, 92), natural, 3) << "a line narrower than maxWidth keeps its width";
}

TEST_F(CanvasTest, TextChecksItsArguments) {
    load("const caught = f => { try { f(); return 'drew'; } catch (e) { return e.name; } };");
    EXPECT_EQ(eval("[caught(() => ctx.fillText('a', 0)), caught(() => ctx.strokeText('a')),"
                   " caught(() => ctx.measureText()), caught(() => ctx.fillText('a', NaN, 0)),"
                   " caught(() => ctx.fillText(5, 0, 0)), caught(() => ctx.fillText('a', 0, 0, undefined)),"
                   " ctx.measureText(12).width > 0, typeof ctx.measureText('a')].join()"),
              "TypeError,TypeError,TypeError,drew,drew,drew,true,object");
    EXPECT_EQ(eval("(() => { try { ctx.fillText('a', 0); } catch (e) { return e.message; } })()"),
              "Failed to execute 'fillText' on 'CanvasRenderingContext2D': 3 arguments required, but only 2 present.");
}

TEST_F(CanvasTest, ImageDataIsMadeAsInABrowser) {
    load("const caught = f => { try { f(); return 'made'; } catch (e) { return e.name; } };"
         "const message = f => { try { f(); return 'made'; } catch (e) { return e.message; } };");
    EXPECT_EQ(eval("(d => [d.width, d.height, d.data.length, d.data === d.data, d.colorSpace, String(d),"
                   " d instanceof ImageData, d.data.constructor.name, d.data.every(v => v === 0)].join())"
                   "(new ImageData(2, 3))"),
              "2,3,24,true,srgb,[object ImageData],true,Uint8ClampedArray,true");
    EXPECT_EQ(eval("(() => { const a = new Uint8ClampedArray(8); const d = new ImageData(a, 1);"
                   " return [d.width, d.height, d.data === a, new ImageData(1.7, 2.2).width].join(); })()"),
              "1,2,true,1")
        << "the array given is the data";
    EXPECT_EQ(eval("[caught(() => new ImageData(0, 1)), caught(() => new ImageData(NaN, 1)),"
                   " caught(() => new ImageData(-1, 1)), caught(() => new ImageData(100000, 100000)),"
                   " caught(() => new ImageData(new Uint8ClampedArray(0), 1)),"
                   " caught(() => new ImageData(new Uint8ClampedArray(6), 1)),"
                   " caught(() => new ImageData(new Uint8ClampedArray(8), 3)),"
                   " caught(() => new ImageData(new Uint8ClampedArray(8), 1, 3)),"
                   " caught(() => new ImageData([1, 2, 3, 4], 1)), caught(() => new ImageData(1)),"
                   " caught(() => ImageData(1, 1)),"
                   " caught(() => Object.getOwnPropertyDescriptor(ImageData.prototype, 'width').get.call({}))].join()"),
              "IndexSizeError,IndexSizeError,IndexSizeError,RangeError,InvalidStateError,InvalidStateError,"
              "IndexSizeError,IndexSizeError,IndexSizeError,TypeError,TypeError,TypeError");
    EXPECT_EQ(eval("message(() => new ImageData(new Uint8ClampedArray(8), 1, 3))"),
              "Failed to construct 'ImageData': The input data length is not equal to (4 * width * height).");
}

// The numbers are those Edge gives for the same calls.
TEST_F(CanvasTest, GetAndPutImageDataReadAndWriteThePixels) {
    load("const caught = f => { try { f(); return 'done'; } catch (e) { return e.name; } };"
         "ctx.fillStyle = 'rgba(255, 0, 0, 0.5)'; ctx.fillRect(0, 0, 2, 2);"
         "ctx.fillStyle = 'rgb(0, 128, 255)'; ctx.fillRect(2, 0, 1, 1);");
    EXPECT_EQ(eval("Array.from(ctx.getImageData(0, 0, 3, 1).data).join()"), "255,0,0,128,255,0,0,128,0,128,255,255");
    EXPECT_EQ(eval("Array.from(ctx.getImageData(-1, -1, 2, 2).data).join()"), "0,0,0,0,0,0,0,0,0,0,0,0,255,0,0,128")
        << "what lies outside the bitmap is transparent black";
    EXPECT_EQ(eval("(d => [d.width, d.height, d.data[4 * 3 + 3]].join())(ctx.getImageData(2, 2, -2, -2))"), "2,2,128")
        << "a negative size reaches back";
    EXPECT_EQ(eval("(() => { ctx.putImageData(new ImageData(new Uint8ClampedArray([10, 20, 30, 40, 200, 100, 50, 1,"
                   " 255, 255, 255, 0, 1, 2, 3, 255]), 4), 10, 10);"
                   " return Array.from(ctx.getImageData(10, 10, 4, 1).data).join(); })()"),
              "13,19,32,40,255,0,0,1,0,0,0,0,1,2,3,255")
        << "the bitmap keeps its alpha premultiplied, as a browser's does";
    EXPECT_EQ(eval("(() => { ctx.save(); ctx.translate(50, 50); ctx.globalAlpha = 0.1; ctx.beginPath();"
                   " ctx.rect(0, 0, 1, 1); ctx.clip(); ctx.globalCompositeOperation = 'xor';"
                   " ctx.putImageData(new ImageData(new Uint8ClampedArray([9, 8, 7, 255]), 1), 20, 20); ctx.restore();"
                   " return Array.from(ctx.getImageData(20, 20, 1, 1).data).join(); })()"),
              "9,8,7,255")
        << "neither the transformation, the clip, the alpha nor the composite operation count";
    EXPECT_EQ(
        eval(
            "(() => { const d = new ImageData(new Uint8ClampedArray(64).fill(200), 4);"
            " ctx.putImageData(d, 30, 30, 1, 1, 2, 2); const e = new ImageData(new Uint8ClampedArray(64).fill(255), 4);"
            " ctx.putImageData(e, 40, 40, 3, 3, -2, -2); const a = (x, y) => ctx.getImageData(x, y, 1, 1).data[3];"
            " return [a(30, 30), a(31, 31), a(32, 32), a(33, 33), a(40, 40), a(41, 41), a(42, 42), a(43, 43)].join();"
            " })()"),
        "0,200,200,0,0,255,255,0")
        << "only the dirty rectangle";
    EXPECT_EQ(
        eval("[caught(() => ctx.getImageData(0, 0, 0, 1)), caught(() => ctx.getImageData(0, 0, NaN, 1)),"
             " caught(() => ctx.getImageData(0, 0, Infinity, 1)), caught(() => ctx.getImageData(0, 0, 1)),"
             " caught(() => ctx.putImageData(null, 0, 0)), caught(() => ctx.putImageData(new ImageData(1, 1), 0)),"
             " caught(() => ctx.putImageData(new ImageData(1, 1), 0, 0, 0, 0)),"
             " caught(() => ctx.putImageData(new ImageData(1, 1), NaN, 0))].join()"),
        "IndexSizeError,TypeError,TypeError,TypeError,TypeError,TypeError,TypeError,TypeError");
    EXPECT_EQ(eval("[(d => d.width + 'x' + d.height)(ctx.createImageData(-2, 3)),"
                   " (d => d.width + 'x' + d.height)(ctx.createImageData(new ImageData(5, 6))),"
                   " caught(() => ctx.createImageData(0, 1)), caught(() => ctx.createImageData(5)),"
                   " caught(() => ctx.createImageData())].join()"),
              "2x3,5x6,IndexSizeError,TypeError,TypeError");
}

TEST_F(CanvasTest, ToDataUrlGivesAPictureOfTheBitmap) {
    load("ctx.fillStyle = '#336699'; ctx.fillRect(0, 0, 50, 100); ctx.fillStyle = 'rgba(255, 128, 0, 0.5)';"
         "ctx.fillRect(50, 0, 50, 100);"
         "const copy = url => { const img = new Image(); img.src = url; const o = document.createElement('canvas');"
         " o.width = img.naturalWidth; o.height = img.naturalHeight; const x = o.getContext('2d');"
         " x.drawImage(img, 0, 0); return x; };");
    EXPECT_EQ(
        eval("(() => { const x = copy(c.toDataURL()); return [x.canvas.width, x.canvas.height,"
             " Array.from(x.getImageData(10, 10, 1, 1).data), Array.from(x.getImageData(70, 10, 1, 1).data)].join();"
             " })()"),
        "100,100,51,102,153,255,255,128,0,128")
        << "a PNG holds the pixels as they are";
    EXPECT_EQ(eval("[c.toDataURL().slice(0, 22), c.toDataURL('image/jpeg').slice(0, 23),"
                   " c.toDataURL('IMAGE/JPEG', 0.5).slice(0, 23), c.toDataURL('image/webp').slice(0, 23),"
                   " c.toDataURL('image/gif').slice(0, 22)].join()"),
              "data:image/png;base64,,data:image/jpeg;base64,,data:image/jpeg;base64,,data:image/webp;base64,,"
              "data:image/png;base64,");
    EXPECT_EQ(eval("(() => { const x = copy(c.toDataURL('image/jpeg')); const p = x.getImageData(10, 10, 1, 1).data;"
                   " return Math.abs(p[0] - 51) < 6 && Math.abs(p[1] - 102) < 6 && Math.abs(p[2] - 153) < 6; })()"),
              "true");
    EXPECT_EQ(
        eval("(() => { const e = document.createElement('canvas'); e.width = 0; const blank ="
             " document.createElement('canvas'); blank.width = 2; blank.height = 1; const x = copy(blank.toDataURL());"
             " return [e.toDataURL(), x.canvas.width, Array.from(x.getImageData(0, 0, 2, 1).data).join(' ')].join();"
             " })()"),
        "data:,,2,0 0 0 0 0 0 0 0")
        << "a canvas without pixels, and one nobody drew on";
}

// A conversion runs script, which may save() and restore(): what the value is
// written to has to be looked up after it.
TEST_F(CanvasTest, AStyleGoesToTheStateItsConversionLeaves) {
    load("const saving = (n, text) => ({ toString() { for (let i = 0; i < n; ++i) ctx.save(); return text; } });"
         "const restoring = text => ({ toString() { ctx.restore(); return text; } });");
    EXPECT_EQ(eval("(ctx.fillStyle = saving(1, '#ff0000'), ctx.fillStyle)"), "#ff0000");
    EXPECT_EQ(eval("(ctx.fillStyle = saving(500, '#00ff00'), ctx.fillStyle)"), "#00ff00");
    EXPECT_EQ(eval("(ctx.strokeStyle = saving(500, '#0000ff'), ctx.strokeStyle)"), "#0000ff");
    EXPECT_EQ(eval("(ctx.strokeStyle = restoring('#123456'), ctx.strokeStyle)"), "#123456");
    EXPECT_EQ(eval("(() => { ctx.beginPath(); ctx.rect({ valueOf() { ctx.translate(50, 0); return 0; } }, 0, 10, 10);"
                   " ctx.resetTransform(); return [ctx.isPointInPath(5, 5), ctx.isPointInPath(55, 5)].join(); })()"),
              "false,true")
        << "a path is made with the transformation after its arguments were read";
}

TEST_F(CanvasTest, ACanvasTooLargeStaysEmpty) {
    load("ctx.fillRect(0, 0, 10, 10);", "<canvas id=c width=20000 height=10></canvas>");
    EXPECT_EQ(count("larger than the engine draws"), 1u);
    EXPECT_EQ(eval("(ctx.fillRect(0, 0, 5, 5), c.width = 50, ctx.fillRect(0, 0, 5, 5), 'ok')"), "ok");
    EXPECT_EQ(count("larger than the engine draws"), 1u) << "said once";
}

} // namespace
