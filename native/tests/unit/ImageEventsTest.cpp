// The load and error of <img>, complete, decode(), and new Image().

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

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

// A picture of 4 by 2 pixels.
const std::string kPicture = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAACCAYAAAB/"
                             "qH1jAAAAAXNSR0IArs4c6QAAAARnQU1BAACxjwv8YQUAAAAJcEhZcwAADsMAAA7DAcdvqGQAAAAVSURBVBhXY/"
                             "jPwPAfhKHUfzgLJgAABykP8UQIshQAAAAASUVORK5CYII=";

class ImageEventsTest : public ::testing::Test {
protected:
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
        desc.width = 100;
        desc.height = 100;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "image-events-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    // `PICTURE` in the page is the picture above; `log` collects what happened.
    void load(std::string html) {
        for (size_t at = html.find("PICTURE"); at != std::string::npos; at = html.find("PICTURE", at)) {
            html.replace(at, 7, kPicture);
        }
        const std::string page = "<script>var log = [];</script>" + html;
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
    }

    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            clock_ += 1.0 / 60.0;
            xgu_tick(clock_);
        }
    }

    std::string eval(const std::string& expression) {
        const std::string prefix = "EVAL" + std::to_string(++evals_) + " ";
        std::string script = "console.log('" + prefix + "' + String(" + expression + "))";
        for (size_t at = script.find("PICTURE"); at != std::string::npos; at = script.find("PICTURE", at)) {
            script.replace(at, 7, kPicture);
        }
        if (xgu_view_execute_js(view_, script.c_str(), nullptr) != XGU_OK) {
            return "(execute_js failed)";
        }
        std::lock_guard lock(g_logMutex);
        for (const std::string& line : g_logs) {
            if (const size_t at = line.find(prefix); at != std::string::npos) {
                return line.substr(at + prefix.size());
            }
        }
        return "(nothing)";
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    double clock_ = 0.0;
    int evals_ = 0;
};

TEST_F(ImageEventsTest, ThePicturesOfThePageComeBeforeTheLoadOfTheWindow) {
    load("<img onload=\"log.push('shown')\" onerror=\"log.push('no')\" src='PICTURE'>"
         "<img onload=\"log.push('no')\" onerror=\"log.push('missing')\" src='missing.png'>"
         "<img onload=\"log.push('no')\" onerror=\"log.push('no')\">"
         "<script>addEventListener('load', () => log.push('window'));</script>");
    EXPECT_EQ(eval("log.join()"), "shown,missing,window") << "an <img> without src fires nothing";
    frames(3);
    EXPECT_EQ(eval("log.join()"), "shown,missing,window") << "and once";
}

TEST_F(ImageEventsTest, ANewImageLoadsAfterTheScriptThatSetItsSource) {
    load("<script>const img = new Image();"
         "img.onload = () => log.push('load ' + img.complete + ' ' + img.naturalWidth + 'x' + img.naturalHeight"
         " + ' ' + img.width + 'x' + img.height);"
         "img.src = 'PICTURE'; log.push('set ' + img.complete);</script>");
    frames(1);
    EXPECT_EQ(eval("log.join()"), "set false,load true 4x2 4x2")
        << "the size of a picture nothing shows is that of the picture";
    EXPECT_EQ(eval("img.complete && new Image().complete"), "true");
    EXPECT_EQ(eval("(img.src = 'PICTURE#2', img.src = 'PICTURE', log.length)"), "2") << "not at once";
    frames(1);
    EXPECT_EQ(eval("log.length"), "3") << "one event for two changes in a script";
}

TEST_F(ImageEventsTest, WhatCannotBeShownFiresError) {
    load("<script>const bad = new Image(); bad.onerror = () => log.push('bad');"
         "bad.src = 'data:image/png;base64,AAAA';"
         "const empty = new Image(); empty.onerror = () => log.push('empty'); empty.src = '';"
         "const gone = new Image(); gone.onload = gone.onerror = () => log.push('gone');"
         "gone.src = 'PICTURE'; gone.removeAttribute('src');"
         "const game = new Image(); game.onload = () => log.push('game'); game.src = 'unity:minimap';</script>");
    frames(1);
    EXPECT_EQ(eval("log.join()"), "bad,empty,game")
        << "a src removed again asks for nothing, and a texture of the game is always there";
}

TEST_F(ImageEventsTest, DecodeSettlesItsPromise) {
    load("<script>const img = new Image(); img.src = 'PICTURE';"
         "img.decode().then(() => log.push('decoded'));"
         "const bad = new Image(); bad.src = 'data:image/png;base64,AAAA';"
         "bad.decode().catch(e => log.push(e.name)); new Image().decode().catch(e => log.push('no src'));</script>");
    frames(1);
    EXPECT_EQ(eval("log.join()"), "decoded,EncodingError,no src");
}

TEST_F(ImageEventsTest, ImageIsTheNamedConstructorOfImgElements) {
    load("");
    EXPECT_EQ(eval("[Image.prototype === HTMLImageElement.prototype, new Image() instanceof HTMLImageElement,"
                   " new Image().tagName, new Image(10, 20).outerHTML].join()"),
              "true,true,IMG,<img width=\"10\" height=\"20\">");
    EXPECT_EQ(eval("(() => { try { Image(); } catch (e) { return e.name; } })()"), "TypeError");
}

} // namespace
