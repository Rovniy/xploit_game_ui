// Stage 10: a frame is only produced when something changed, and only the part
// that changed is redrawn.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

class DamageTest : public ::testing::Test {
protected:
    void SetUp() override {
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu::Runtime::instance().render().setNoDevice();
    }

    void TearDown() override { xgu_views_destroy_all(); }

    void load(const std::string& body, uint32_t size = 200) {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = size;
        desc.height = size;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "damage-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
        const std::string page =
            "<style>html,body{margin:0;width:100%;height:100%;background:transparent}</style>" + body;
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
    }

    xgu_frame_stats stats() {
        xgu_frame_stats result{};
        result.struct_size = sizeof(result);
        EXPECT_TRUE(xgu_view_get_stats(view_, &result));
        return result;
    }

    std::vector<uint8_t> pixels() {
        const void* data = nullptr;
        uint32_t size = 0, width = 0, height = 0;
        if (!xgu_view_acquire_pixels(view_, &data, &size, &width, &height, nullptr)) {
            ADD_FAILURE() << "there is no new frame";
            return {};
        }
        const auto* bytes = static_cast<const uint8_t*>(data);
        std::vector<uint8_t> copy(bytes, bytes + size);
        xgu_view_release_pixels(view_);
        return copy;
    }

    // How many pixels the last change left as they were although they should look
    // different: what a full repaint still corrects.
    size_t stalePixels() {
        xgu_tick(clock_ += 1.0);
        const std::vector<uint8_t> shown = pixels();
        EXPECT_EQ(xgu_view_repaint(view_), XGU_OK);
        const std::vector<uint8_t> correct = pixels();
        size_t stale = 0;
        for (size_t i = 0; i + 3 < shown.size() && shown.size() == correct.size(); i += 4) {
            for (size_t channel = 0; channel < 4; ++channel) {
                if (std::abs(shown[i + channel] - correct[i + channel]) > 2) {
                    ++stale;
                    break;
                }
            }
        }
        return stale;
    }

    void run(const std::string& javascript) {
        ASSERT_EQ(xgu_view_execute_js(view_, javascript.c_str(), nullptr), XGU_OK);
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    double clock_ = 100.0;
};

} // namespace

TEST_F(DamageTest, AnIdlePageProducesNoFrames) {
    load(R"html(<div style="position:absolute;left:0;top:0;width:50px;height:50px;background:#ff0000"></div>)html");

    const uint64_t afterLoad = stats().frames_published;
    for (int i = 0; i < 30; ++i) {
        xgu_tick(static_cast<double>(i) / 60.0);
    }
    const xgu_frame_stats after = stats();
    EXPECT_EQ(after.frames_published, afterLoad) << "nothing changed, so nothing was drawn";
    EXPECT_GE(after.frames_skipped, 30u);
}

TEST_F(DamageTest, AChangeProducesExactlyOneFrame) {
    load(R"html(
      <div id="box" style="position:absolute;left:0;top:0;width:50px;height:50px;background:#ff0000"></div>)html");

    for (int i = 0; i < 5; ++i) {
        xgu_tick(static_cast<double>(i) / 60.0);
    }
    const uint64_t before = stats().frames_published;

    run("document.getElementById('box').style.backgroundColor = '#0000ff';");
    xgu_tick(1.0);
    EXPECT_EQ(stats().frames_published, before + 1);

    // And the page goes quiet again.
    for (int i = 0; i < 10; ++i) {
        xgu_tick(2.0 + static_cast<double>(i) / 60.0);
    }
    EXPECT_EQ(stats().frames_published, before + 1);
}

TEST_F(DamageTest, OnlyTheChangedBoxIsRedrawn) {
    load(R"html(
      <div id="a" style="position:absolute;left:10px;top:10px;width:20px;height:20px;background:#ff0000"></div>
      <div id="b" style="position:absolute;left:150px;top:150px;width:20px;height:20px;background:#00ff00"></div>)html");

    xgu_tick(0.0);
    run("document.getElementById('b').style.backgroundColor = '#0000ff';");
    xgu_tick(1.0);

    const xgu_frame_stats after = stats();
    // The damage covers b (150..170) and nothing near a.
    EXPECT_GE(after.damage_x, 140);
    EXPECT_GE(after.damage_y, 140);
    EXPECT_LE(after.damage_width, 40);
    EXPECT_LE(after.damage_height, 40);
}

TEST_F(DamageTest, APageThatGrowsBelowTheFoldRedrawsNothing) {
    // In both the background fills the view, though the box that has it grows.
    for (const char* owner : {"body", "html"}) {
        load(std::string("<style>html,body{height:auto} ") + owner +
             "{background:linear-gradient(#f00,#00f)} p{height:60px;margin:0;border-bottom:1px solid #fff}</style>"
             "<p></p><p></p><p></p><p></p><script>const add = () => {"
             "document.body.append(document.createElement('p')); };</script>");
        xgu_tick(clock_ += 1.0);
        run("add()");
        EXPECT_EQ(stalePixels(), 0u) << owner;
        const uint64_t published = stats().frames_published;
        run("add()");
        xgu_tick(clock_ += 1.0);
        EXPECT_EQ(stats().frames_published, published) << owner << ": there is nothing new to show";
        run(std::string("document.querySelector('") + owner + "').style.background = '#0f0'");
        xgu_tick(clock_ += 1.0);
        EXPECT_EQ(stats().damage_pixels, 40000u) << owner;
        run("document.querySelector('p').remove()");
        EXPECT_EQ(stalePixels(), 0u) << owner;
        // Borders of the box itself move with it.
        run(std::string("document.querySelector('") + owner + "').style.border = '5px solid #000'");
        EXPECT_EQ(stalePixels(), 0u) << owner;
        run("while (document.querySelector('p')) document.querySelector('p').remove()");
        EXPECT_EQ(stalePixels(), 0u) << owner;
        run(std::string("document.querySelector('") + owner + "').style.visibility = 'hidden'");
        EXPECT_EQ(stalePixels(), 0u) << owner;
        xgu_view_destroy(view_);
    }
}

TEST_F(DamageTest, WhatLiesBetweenTwoRemovedBoxesIsLeftAlone) {
    load(R"html(
      <div id="a" style="position:absolute;left:0;top:0;width:10px;height:10px;background:#ff0000"></div>
      <div style="position:absolute;left:20px;top:20px;width:160px;height:160px;background:#00ff00"></div>
      <div id="b" style="position:absolute;left:190px;top:190px;width:10px;height:10px;background:#ff0000"><b>1</b></div>
      <script>const a = document.getElementById('a'), b = document.getElementById('b');</script>)html");
    xgu_tick(0.0);
    run("a.remove(); b.remove();");
    EXPECT_EQ(stalePixels(), 0u);
    run("document.body.append(a, b)");
    EXPECT_EQ(stalePixels(), 0u);
    run("a.remove(); b.remove();");
    xgu_tick(clock_ += 1.0);
    EXPECT_LT(stats().damage_pixels, 1000u) << "two small corners, not the 40000 pixels around them";
}

TEST_F(DamageTest, AnotherChipInARowRedrawsOnlyItself) {
    load(R"html(<style>b { display: inline-block; width: 20px; height: 20px; background: #f00 }
        b:hover { background: #00f } .line { text-decoration: underline }</style>
      <div id="row"><b></b> <b></b> <b></b> <b></b> <b></b> <b></b> <b></b> <b></b> <b></b> <b></b></div>
      <script>const row = document.getElementById('row');</script>)html");
    xgu_tick(1.0);
    run("row.append(' ', document.createElement('b'))");
    xgu_tick(clock_ += 1.0);
    EXPECT_LE(stats().damage_pixels, 22u * 22u + 100u) << "the boxes before it stay where they are";
    run("row.append(' ', document.createElement('b'))");
    EXPECT_EQ(stalePixels(), 0u);
    run("row.firstElementChild.remove()");
    EXPECT_EQ(stalePixels(), 0u) << "all of them have moved";
    // The same boxes at the same places, painted in another order.
    run("for (const b of row.children) { b.style.marginRight = '-10px'; b.style.background ="
        "'rgb(' + 20 * [...row.children].indexOf(b) + ',0,0)' }");
    EXPECT_EQ(stalePixels(), 0u);
    run("row.insertBefore(row.children[3], row.children[1])");
    EXPECT_EQ(stalePixels(), 0u);
    // The blanks between them count once they show.
    run("row.className = 'line'; row.style.fontSize = '30px'");
    EXPECT_EQ(stalePixels(), 0u);
    run("row.className = ''");
    EXPECT_EQ(stalePixels(), 0u);
    run("row.append('text')");
    EXPECT_EQ(stalePixels(), 0u);
}

TEST_F(DamageTest, OnlyWhatWasDrawnOnACanvasIsRedrawn) {
    load(R"html(<style>canvas { position: absolute; left: 20px; top: 20px }</style>
      <canvas id="c" width="160" height="160"></canvas>
      <script>const ctx = document.getElementById('c').getContext('2d'); ctx.fillRect(0, 0, 160, 160);</script>)html");
    xgu_tick(1.0);

    run("ctx.fillStyle = '#f00'; ctx.fillRect(100, 100, 10, 10)");
    EXPECT_EQ(stalePixels(), 0u);
    run("ctx.fillStyle = '#0f0'; ctx.fillRect(100, 100, 10, 10)");
    xgu_tick(clock_ += 1.0);
    xgu_frame_stats after = stats();
    EXPECT_GE(after.damage_x, 115);
    EXPECT_GE(after.damage_y, 115);
    EXPECT_LE(after.damage_width, 20);
    EXPECT_LE(after.damage_height, 20);

    // What is drawn outside the bitmap or outside the clip is no frame at all.
    const uint64_t published = after.frames_published;
    run("ctx.fillRect(300, 0, 10, 10); ctx.save(); ctx.beginPath(); ctx.rect(0, 0, 5, 5); ctx.clip();"
        "ctx.fillRect(50, 50, 10, 10); ctx.restore()");
    xgu_tick(clock_ += 1.0);
    EXPECT_EQ(stats().frames_published, published);

    // The bitmap is cleared with its size, and all of it has to go.
    run("ctx.canvas.width = 160");
    EXPECT_EQ(stalePixels(), 0u);
}

TEST_F(DamageTest, WhatIsDrawnOnACanvasShowsWhereverCssPutsIt) {
    // No slanted or round edges: Skia smooths those a step differently under another clip.
    const char* const styles[] = {
        "",
        "width: 180px; height: 90px",
        "width: 150px; height: 150px; object-fit: contain; padding: 7px; border: 3px solid #00f",
        "width: 120px; height: 40px; object-fit: cover",
        "transform: rotate(90deg) scale(1.4, 0.8)",
        "filter: drop-shadow(12px 9px 3px #000)",
        "opacity: 0.6; background: #0c0",
    };
    for (const char* style : styles) {
        load(std::string("<div style=\"padding: 30px; overflow: hidden\"><canvas id=c width=100 height=80 style=\"") + style +
             "\"></canvas></div><script>const ctx = document.getElementById('c').getContext('2d');"
             "ctx.fillStyle = '#fc0'; ctx.fillRect(0, 0, 100, 80)</script>");
        for (const char* drawing : {
                 "ctx.fillStyle = '#06f'; ctx.fillRect(40, 30, 9, 7)",
                 "ctx.shadowColor = '#000'; ctx.shadowBlur = 8; ctx.shadowOffsetX = 25; ctx.fillRect(10, 50, 9, 7)",
                 "ctx.shadowColor = 'transparent'; ctx.lineWidth = 9; ctx.beginPath(); ctx.moveTo(60, 20);"
                 "ctx.lineTo(80, 25); ctx.lineTo(60, 30); ctx.stroke()",
                 "ctx.font = 'italic 30px Arial'; ctx.fillText('fjQ', 30, 60)",
                 "ctx.clearRect(20, 20, 10, 30)",
                 "ctx.putImageData(ctx.getImageData(0, 0, 30, 30), 65, 45)",
                 "ctx.globalCompositeOperation = 'destination-in'; ctx.fillRect(10, 10, 70, 60)",
             }) {
            run(drawing);
            EXPECT_EQ(stalePixels(), 0u) << style << ": " << drawing;
        }
        xgu_view_destroy(view_);
    }
}

TEST_F(DamageTest, WhatLiesBetweenTwoChangesIsLeftAlone) {
    load(R"html(
      <div id="a" style="position:absolute;left:0;top:0;width:10px;height:10px;background:#ff0000"></div>
      <div style="position:absolute;left:20px;top:20px;width:160px;height:160px;background:#00ff00"></div>
      <div id="b" style="position:absolute;left:190px;top:190px;width:10px;height:10px;background:#ff0000"></div>)html");

    xgu_tick(0.0);
    pixels();
    const auto at = [](const std::vector<uint8_t>& image, size_t x, size_t y) {
        const uint8_t* pixel = &image[((199 - y) * 200 + x) * 4];
        return std::array<int, 3>{pixel[0], pixel[1], pixel[2]};
    };
    // No full repaint in between: the software provider fills two buffers in turn, and
    // each has to catch up on what the other one got.
    std::array<int, 3> a{255, 0, 0};
    std::array<int, 3> b = a;
    const auto recolour = [this](const char* id, const std::array<int, 3>& colour) {
        run(std::string("document.getElementById('") + id + "').style.backgroundColor = 'rgb(" +
            std::to_string(colour[0]) + "," + std::to_string(colour[1]) + "," + std::to_string(colour[2]) + ")'");
    };
    for (int i = 0; i < 9; ++i) {
        if (i % 3 != 1) {
            recolour("a", a = {0, 20 * i, 255});
        }
        if (i % 3 != 2) {
            recolour("b", b = {20 * i, 255, 255});
        }
        xgu_tick(1.0 + i);
        const xgu_frame_stats after = stats();
        EXPECT_EQ(after.damage_width, i % 3 == 0 ? 200 : 11) << i;
        EXPECT_LE(after.damage_pixels, 2u * 11 * 11) << i;
        const std::vector<uint8_t> shown = pixels();
        ASSERT_EQ(shown.size(), size_t{200 * 200 * 4});
        EXPECT_EQ(at(shown, 5, 5), a) << i;
        EXPECT_EQ(at(shown, 195, 195), b) << i;
        EXPECT_EQ(at(shown, 100, 100), (std::array<int, 3>{0, 255, 0})) << i;
    }
}

TEST_F(DamageTest, AHostThatDoesNotKnowTheNewestNumbersStillGetsItsOwn) {
    load("<div style='width:50px;height:50px;background:#ff0000'></div>");
    xgu_tick(0.0);
    xgu_frame_stats old{};
    old.struct_size = offsetof(xgu_frame_stats, damage_pixels);
    old.damage_pixels = 12345;
    ASSERT_TRUE(xgu_view_get_stats(view_, &old));
    EXPECT_EQ(old.damage_width, 200);
    EXPECT_EQ(old.damage_pixels, 12345u) << "beyond the end of its struct";
    old.struct_size = offsetof(xgu_frame_stats, damage_height);
    EXPECT_FALSE(xgu_view_get_stats(view_, &old));
}

TEST_F(DamageTest, AClipEndsWithItsBox) {
    // The damage of each box is cut to the clip around it, and only to that one.
    load(R"html(
      <style>.clip { position: absolute; overflow: hidden; width: 30px; height: 30px }
             .clip div { width: 90px; height: 90px; background: #ff0000 }
             #after { background: #ff0000 } .on div, #after.on { background: #0000ff }</style>
      <div id="first" class="clip" style="left:10px;top:10px"><div></div></div>
      <div id="cut" class="clip" style="left:60px;top:10px;overflow:visible;clip-path:inset(5px)"><div></div></div>
      <div id="layer" class="clip" style="left:110px;top:10px;opacity:0.5"><div style="position:relative"></div></div>
      <div id="after" style="position:absolute;left:20px;top:100px;width:150px;height:80px"></div>)html");
    xgu_tick(0.0);
    const auto change = [this](const char* id) {
        run(std::string("document.getElementById('") + id + "').classList.add('on')");
        xgu_tick(clock_ += 1.0);
        const xgu_frame_stats after = stats();
        return std::array<int, 4>{after.damage_x, after.damage_y, after.damage_width, after.damage_height};
    };
    EXPECT_EQ(change("first"), (std::array<int, 4>{9, 9, 32, 32}));
    EXPECT_EQ(change("cut"), (std::array<int, 4>{64, 14, 22, 22}));
    EXPECT_EQ(change("layer"), (std::array<int, 4>{109, 9, 32, 32}));
    EXPECT_EQ(change("after"), (std::array<int, 4>{19, 99, 152, 82}));
}

TEST_F(DamageTest, AMovedBoxDamagesBothPlaces) {
    load(R"html(
      <div id="box" style="position:absolute;left:10px;top:10px;width:20px;height:20px;background:#ff0000"></div>)html");

    xgu_tick(0.0);
    run("document.getElementById('box').style.left = '150px';");
    xgu_tick(1.0);

    const xgu_frame_stats after = stats();
    // Where it was and where it went are both covered.
    EXPECT_LE(after.damage_x, 10);
    EXPECT_GE(after.damage_x + after.damage_width, 170);
}

TEST_F(DamageTest, AShadowIsInsideTheDamage) {
    load(R"html(
      <div id="box" style="position:absolute;left:80px;top:80px;width:20px;height:20px;background:#ff0000;
                           box-shadow: 0 0 20px 10px rgba(0,0,0,0.9)"></div>)html");

    xgu_tick(0.0);
    run("document.getElementById('box').style.backgroundColor = '#0000ff';");
    xgu_tick(1.0);

    const xgu_frame_stats after = stats();
    // The shadow reaches 30px past the box on every side.
    EXPECT_LE(after.damage_x, 50);
    EXPECT_LE(after.damage_y, 50);
    EXPECT_GE(after.damage_x + after.damage_width, 130);
    EXPECT_GE(after.damage_y + after.damage_height, 130);
}

TEST_F(DamageTest, AnOutlineThatComesAndGoesIsInsideTheDamage) {
    load(R"html(
      <style>#box:focus { outline: 4px solid #000000; outline-offset: 6px }</style>
      <div id="box" tabindex="0" style="position:absolute;left:80px;top:80px;width:20px;height:20px"></div>)html");

    xgu_tick(0.0);
    run("document.getElementById('box').focus();");
    xgu_tick(1.0);
    const xgu_frame_stats shown = stats();
    // The ring reaches 10px past the box on every side, and the box draws nothing else.
    EXPECT_LE(shown.damage_x, 70);
    EXPECT_LE(shown.damage_y, 70);
    EXPECT_GE(shown.damage_x + shown.damage_width, 110);
    EXPECT_GE(shown.damage_y + shown.damage_height, 110);

    run("document.getElementById('box').blur();");
    xgu_tick(2.0);
    const xgu_frame_stats gone = stats();
    EXPECT_LE(gone.damage_x, 70);
    EXPECT_GE(gone.damage_x + gone.damage_width, 110);
}

TEST_F(DamageTest, ATextShadowIsInsideTheDamage) {
    load(R"html(
      <div id="box" style="position:absolute;left:80px;top:80px;width:40px;height:20px;font-size:12px;
                           color:#ff0000;text-shadow: 30px 30px 10px #000000">Hi</div>)html");

    xgu_tick(0.0);
    run("document.getElementById('box').style.color = '#0000ff';");
    xgu_tick(1.0);

    const xgu_frame_stats after = stats();
    // The shadow reaches 40px past the right edge of the box and past the bottom
    // of the line.
    EXPECT_LE(after.damage_x, 80);
    EXPECT_LE(after.damage_y, 80);
    EXPECT_GE(after.damage_x + after.damage_width, 160);
    EXPECT_GE(after.damage_y + after.damage_height, 130);
}

TEST_F(DamageTest, AddingAnElementRedrawsOnlyWhereItLands) {
    load(R"html(
      <style>#host > div { width: 20px; height: 10px; background: #ff0000 }</style>
      <div id="host" style="position:absolute;left:50px;top:50px;width:100px;height:100px"><div></div></div>)html");

    xgu_tick(0.0);
    run("document.getElementById('host').appendChild(document.createElement('div'));");
    xgu_tick(1.0);

    const xgu_frame_stats after = stats();
    EXPECT_EQ(after.damage_x, 49);
    EXPECT_EQ(after.damage_y, 59);
    EXPECT_EQ(after.damage_width, 22);
    EXPECT_EQ(after.damage_height, 12);
}

TEST_F(DamageTest, RemovingAnElementRedrawsWhereItWas) {
    load(R"html(
      <div id="box" style="position:absolute;left:50px;top:60px;width:20px;height:10px;background:#ff0000"></div>)html");

    xgu_tick(0.0);
    run("document.getElementById('box').remove();");
    xgu_tick(1.0);

    const xgu_frame_stats after = stats();
    EXPECT_EQ(after.damage_x, 49);
    EXPECT_EQ(after.damage_y, 59);
    EXPECT_EQ(after.damage_width, 22);
    EXPECT_EQ(after.damage_height, 12);
}

TEST_F(DamageTest, ChangingOneTextLeavesTheRestAlone) {
    load(R"html(
      <div style="height:100px;background:#202020"></div>
      <div id="hp" style="width:50px;height:20px;font-size:12px;line-height:20px">100</div>)html");

    xgu_tick(0.0);
    run("document.getElementById('hp').textContent = '99';");
    xgu_tick(1.0);

    const xgu_frame_stats after = stats();
    EXPECT_GT(after.damage_width, 0);
    EXPECT_GE(after.damage_y, 90);
    EXPECT_LE(after.damage_height, 40);
}

TEST_F(DamageTest, WritingTheSameTextProducesNoFrame) {
    load(R"html(<div id="hp" style="width:50px;height:20px">100</div>)html");

    xgu_tick(0.0);
    const uint64_t before = stats().frames_published;
    for (int i = 1; i <= 10; ++i) {
        run("const hp = document.getElementById('hp'); hp.textContent = '100'; hp.className = ''; "
            "hp.style.width = '50px';");
        xgu_tick(static_cast<double>(i));
    }
    EXPECT_EQ(stats().frames_published, before);
}

TEST_F(DamageTest, ABarInAWordLeavesTheTextAroundItAlone) {
    load(R"html(
      <style>i { display: inline-block; width: 40px; height: 12px; background: #202020; vertical-align: middle }
      b { display: block; width: 10px; height: 12px; background: #ff0000 }</style>
      <div style="width:200px;height:30px;font-size:14px">Health <i><b id="bar"></b></i> of 100</div>)html");

    xgu_tick(0.0);
    run("document.getElementById('bar').style.width = '20px';");
    xgu_tick(1.0);

    const xgu_frame_stats after = stats();
    EXPECT_GT(after.damage_width, 0);
    EXPECT_LE(after.damage_width, 44) << "the text is where it was, and what it was";
}

TEST_F(DamageTest, AnAnimationNobodyCanSeeProducesNoFrames) {
    load(R"html(
      <style>@keyframes spin { to { transform: rotate(360deg) } }
      .s { width: 20px; height: 20px; background: #ff0000; animation: spin 1s linear infinite }</style>
      <div style="display:none"><div class="s"></div></div>
      <div id="parent"><div class="s"></div></div>)html");

    xgu_tick(0.0);
    run("document.getElementById('parent').remove();");
    xgu_tick(0.1);
    const uint64_t before = stats().frames_published;
    for (int i = 0; i < 20; ++i) {
        xgu_tick(0.2 + static_cast<double>(i) / 60.0);
    }
    EXPECT_EQ(stats().frames_published, before);
}

TEST_F(DamageTest, AResizeRedrawsEverything) {
    load(R"html(<div style="position:absolute;left:0;top:0;width:50px;height:50px;background:#ff0000"></div>)html");

    xgu_tick(0.0);
    ASSERT_EQ(xgu_view_resize(view_, 120, 90, 1.0f), XGU_OK);
    xgu_tick(1.0);

    const xgu_frame_stats after = stats();
    EXPECT_EQ(after.damage_width, 120);
    EXPECT_EQ(after.damage_height, 90);
}

TEST_F(DamageTest, WhatWasNotRedrawnIsStillOnScreen) {
    // The surface persists between frames, so the part outside the damage has to
    // keep the pixels it already had.
    load(R"html(
      <div id="a" style="position:absolute;left:0;top:0;width:40px;height:40px;background:#ff0000"></div>
      <div id="b" style="position:absolute;left:150px;top:150px;width:40px;height:40px;background:#00ff00"></div>)html");

    xgu_tick(0.0);
    run("document.getElementById('b').style.backgroundColor = '#0000ff';");
    xgu_tick(1.0);

    const void* data = nullptr;
    uint32_t size = 0, w = 0, h = 0;
    ASSERT_TRUE(xgu_view_acquire_pixels(view_, &data, &size, &w, &h, nullptr));
    const auto* bytes = static_cast<const uint8_t*>(data);
    const auto at = [&](uint32_t x, uint32_t y) {
        return bytes + (static_cast<size_t>(h - 1 - y) * w + x) * 4;
    };
    EXPECT_EQ(at(20, 20)[0], 255) << "the untouched box is still red";
    EXPECT_EQ(at(170, 170)[2], 255) << "and the changed one is blue";
    xgu_view_release_pixels(view_);
}

TEST_F(DamageTest, AnAnimationKeepsProducingFrames) {
    load(R"html(
      <style>
        @keyframes fade { from { background: #ff0000 } to { background: #0000ff } }
        #box { position: absolute; left: 0; top: 0; width: 50px; height: 50px;
               animation: fade 1s linear infinite; }
      </style>
      <div id="box"></div>)html");

    xgu_tick(0.0); // the first tick after a load only starts the page's clock
    const uint64_t before = stats().frames_published;
    for (int i = 1; i <= 20; ++i) {
        xgu_tick(static_cast<double>(i) / 60.0);
    }
    EXPECT_GE(stats().frames_published, before + 20) << "an animation asks for a frame every tick";
}

TEST_F(DamageTest, ARepaintTheHostAsksForCoversEverything) {
    load(R"html(<div style="position:absolute;left:0;top:0;width:50px;height:50px;background:#ff0000"></div>)html");
    xgu_tick(0.0);
    const uint64_t before = stats().frames_published;
    ASSERT_EQ(xgu_view_repaint(view_), XGU_OK);
    EXPECT_EQ(stats().frames_published, before + 1);
    EXPECT_EQ(stats().damage_width, 200);
    EXPECT_EQ(stats().damage_height, 200);
}

TEST_F(DamageTest, TheScrollbarFollowsTheContent) {
    load(R"html(<div id="list" style="width:100px;height:100px;overflow:auto;background:#ffffff">
                <div style="height:90px"></div></div>)html");
    xgu_tick(0.0);
    run("for (let i = 0; i < 3; ++i) { const row = document.createElement('div'); row.style.height = '30px';"
        "document.getElementById('list').appendChild(row); }");
    EXPECT_EQ(stalePixels(), 0u) << "the thumb appears";
    run("document.getElementById('list').lastChild.style.display = 'none';");
    EXPECT_EQ(stalePixels(), 0u) << "and grows";
}

TEST_F(DamageTest, HidingTheWholePageClearsTheView) {
    load(R"html(<div style="position:absolute;left:0;top:0;width:50px;height:50px;background:#ff0000"></div>)html");
    xgu_tick(0.0);
    run("document.documentElement.style.display = 'none';");
    EXPECT_EQ(stalePixels(), 0u);
    const std::vector<uint8_t> hidden = [&] { xgu_view_repaint(view_); return pixels(); }();
    EXPECT_EQ(std::count(hidden.begin(), hidden.end(), 0), static_cast<std::ptrdiff_t>(hidden.size()));
    const uint64_t before = stats().frames_published;
    for (int i = 1; i <= 5; ++i) {
        xgu_tick(1000.0 + i);
    }
    EXPECT_EQ(stats().frames_published, before) << "once is enough";
    run("document.documentElement.style.display = '';");
    EXPECT_EQ(stalePixels(), 0u);
}

TEST_F(DamageTest, TheBackgroundOfABodyThatIsMovedOrFadedFillsTheView) {
    for (const char* style : {"transform:translate(150px,0) scale(.5)", "opacity:0", "opacity:.5"}) {
        load(std::string("<style>body{background:#112233 !important;") + style + "}body.on{background:#ff8800 !important}" +
             "body.off{background:transparent !important}</style>x");
        xgu_tick(0.0);
        run("document.body.className = 'on';");
        EXPECT_EQ(stalePixels(), 0u) << style;
        run("document.body.className = 'off';");
        EXPECT_EQ(stalePixels(), 0u) << style;
        ASSERT_EQ(xgu_view_destroy(view_), XGU_OK);
    }
}

TEST_F(DamageTest, TextLeavesNothingBehindWhereverItsInkReaches) {
    for (const char* style : {"line-height:0", "line-height:0.3", "text-shadow:0 0 16px #f00", "text-shadow:12px 14px 10px #f00",
                              "font-style:italic"}) {
        load("<p id=\"p\" style=\"position:absolute;margin:0;left:60px;top:70px;font-size:40px;" + std::string(style) +
             "\">Wgj</p>");
        stats();
        pixels();
        run("document.getElementById('p').textContent = '-'");
        EXPECT_EQ(stalePixels(), 0u) << style;
        xgu_view_destroy(view_);
    }
}

TEST_F(DamageTest, AnInlineElementThatLeavesItsTextIsRedrawnWhereItIsAndWas) {
    load(R"html(<style>
        body { font: 18px/26px "Segoe UI" }
        .over { position: relative } .far { position: relative; left: 30px; top: 60px } .low { position: relative; z-index: -1 }
        .half { opacity: 0.5 } .gone { opacity: 0 } .soft { filter: drop-shadow(4px 4px 0 #0f0) } .hidden { visibility: hidden }
        #s { background: #fc0; color: #00f; padding: 0 4px } #dot { background: #f00; width: 8px; height: 8px }
      </style><div style="position:absolute;left:20px;top:10px;width:60px;height:60px;background:#0aa"></div>
      <div id="line">Some <span id="s">wo<b id="b">rds</b><i id="dot"></i></span> that go on over two lines</div>
      <script>const s = document.getElementById('s'), dot = document.getElementById('dot'), b = document.getElementById('b'),
          line = document.getElementById('line');</script>)html");
    xgu_tick(0.0);
    pixels();
    for (const char* change :
         {"s.className = 'over'", "s.className = 'far'", "s.style.top = '80px'", "s.className = 'half'", "s.className = 'far half'",
          "s.style.color = '#f0f'", "b.textContent = 'longer words'", "line.firstChild.data = 'Some more '",
          "dot.style.position = 'absolute'", "s.className = 'over'", "dot.style.right = '-4px'; dot.style.top = '-4px'",
          "dot.style.background = '#00f'", "b.style.position = 'relative'; b.style.left = '9px'", "b.style.left = ''",
          "s.className = 'low'", "s.className = 'soft'", "s.className = 'gone'", "s.className = 'over hidden'",
          "b.style.visibility = 'visible'", "s.className = ''", "dot.style.display = 'inline-block'; dot.style.position = ''",
          "s.className = 'far'", "dot.style.width = '20px'", "line.style.width = '90px'", "s.remove()", "line.append(s)",
          "line.style.visibility = 'hidden'", "s.style.visibility = 'visible'", "s.className = ''"}) {
        run(change);
        EXPECT_EQ(stalePixels(), 0u) << change;
    }
}

TEST_F(DamageTest, AnInlineElementThatFadesRedrawsOnlyItself) {
    load(R"html(<div style="font: 18px/26px 'Segoe UI'">Some <span id="s" style="opacity: 0.5">words</span> in a line</div>
      <div style="font: 18px/26px 'Segoe UI'">and another line</div>)html");
    xgu_tick(0.0);
    run("document.getElementById('s').style.opacity = 0.4");
    xgu_tick(1.0);
    EXPECT_GT(stats().damage_pixels, 100u);
    EXPECT_LT(stats().damage_pixels, 80u * 50u) << "the page is 200 by 200";
}

TEST_F(DamageTest, ABoxGoesUnderWhatFollowsWhenItsInlineElementIsNoLongerPositioned) {
    load(R"html(<style>.over { position: relative }</style><div style="height: 20px; line-height: 20px"><span id="s" class="over"><i
        style="display:inline-block;width:20px;height:10px;vertical-align:top"><b
        style="display:block;height:60px;background:#f00"></b></i></span></div>
      <div style="height: 60px; background: #00f"></div>)html");
    xgu_tick(0.0);
    run("document.getElementById('s').className = ''");
    EXPECT_EQ(stalePixels(), 0u);
    run("document.getElementById('s').className = 'over'");
    EXPECT_EQ(stalePixels(), 0u);
}
