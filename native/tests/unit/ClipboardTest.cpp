// Copy, cut and paste: the clipboard belongs to the host, which hands over its text with
// Ctrl+V and gets a message when the page has copied something.
//
// The cases drive the public C ABI, which is exactly what the C# layer calls.

#include "bridge/QueueBridge.h"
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

class ClipboardTest : public ::testing::Test {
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
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    // Loads the markup and focuses the element with the id "f", if there is one.
    void load(const std::string& html) {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 200;
        desc.height = 200;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "clipboard-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
        const std::string page = html + "<script>"
                                        "const f = document.getElementById('f'); if (f) f.focus();"
                                        "const log = (...words) => console.log(words.join(' '));"
                                        "</script>";
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
    }

    void run(const char* script) { ASSERT_EQ(xgu_view_execute_js(view_, script, nullptr), XGU_OK); }

    // Ctrl and a key, with what the host has in its clipboard.
    void ctrl(const char* key, const char* code, const char* clipboard = nullptr, uint32_t more = 0) {
        xgu_input_event event{};
        event.struct_size = sizeof(event);
        event.type = XGU_INPUT_KEY_DOWN;
        event.button = XGU_BUTTON_NONE;
        event.modifiers = XGU_MOD_CTRL | more;
        event.key = key;
        event.code = code;
        event.text = clipboard;
        ASSERT_EQ(xgu_view_send_input(view_, &event), XGU_OK);
        event.type = XGU_INPUT_KEY_UP;
        event.text = nullptr;
        ASSERT_EQ(xgu_view_send_input(view_, &event), XGU_OK);
    }
    void paste(const char* clipboard) { ctrl("v", "KeyV", clipboard); }

    struct Message {
        int kind = -1; // -1: there was none
        uint64_t id = 0;
        std::string json;
    };
    Message poll() {
        xgu_message message{};
        message.struct_size = sizeof(message);
        if (!xgu_view_poll_message(view_, &message)) {
            return {};
        }
        return {static_cast<int>(message.kind), message.id, message.json ? message.json : ""};
    }
    // What the page has put into the clipboard since the last call, as JSON.
    std::string copied() {
        const Message message = poll();
        return message.kind == XGU_MSG_CLIPBOARD_WRITE ? message.json : "nothing";
    }

    // Everything the page logged since the last call, one line for each.
    static std::string logs() {
        std::lock_guard lock(g_logMutex);
        std::string all;
        for (const std::string& line : g_logs) {
            all += line + "\n";
        }
        g_logs.clear();
        return all;
    }
    std::string value() {
        logs();
        run("console.log('<' + f.value + '>')");
        const std::string all = logs();
        const size_t start = all.find('<');
        const size_t end = all.rfind('>');
        return start == std::string::npos || end == std::string::npos ? all : all.substr(start + 1, end - start - 1);
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
};

bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

} // namespace

TEST_F(ClipboardTest, CtrlVPastesOverTheSelection) {
    load("<input id='f' value='one two'>");
    run("f.setSelectionRange(4, 7)");
    paste("\xD1\x82\xD1\x80\xD0\xB8");
    EXPECT_EQ(value(), "one \xD1\x82\xD1\x80\xD0\xB8");
}

TEST_F(ClipboardTest, ThePageHearsOfAPasteBeforeItHappens) {
    load("<input id='f' value='a'>");
    run("for (const type of ['keydown', 'paste', 'beforeinput', 'input'])"
        "  document.addEventListener(type, (e) => log(type, e.constructor.name, e.target.id, e.bubbles, e.cancelable,"
        "    e.clipboardData ? e.clipboardData.types.join() + '=' + e.clipboardData.getData('text/plain') : '',"
        "    e.inputType || '', e.data || '', f.value));");
    logs();
    paste("xy");
    const std::string all = logs();
    const size_t key = all.find("keydown KeyboardEvent f true true    a");
    const size_t pasted = all.find("paste ClipboardEvent f true true text/plain=xy   a");
    const size_t before = all.find("beforeinput InputEvent f true true  insertFromPaste xy a");
    const size_t input = all.find("input InputEvent f true false  insertFromPaste xy axy");
    ASSERT_NE(input, std::string::npos) << all;
    EXPECT_LT(key, pasted) << all;
    EXPECT_LT(pasted, before) << all;
    EXPECT_LT(before, input) << all;
}

TEST_F(ClipboardTest, APageCanPreventAPaste) {
    load("<input id='f' value='a'>");
    for (const char* type : {"keydown", "paste", "beforeinput"}) {
        run(("globalThis.stop = (e) => e.preventDefault(); f.addEventListener('" + std::string(type) + "', stop)")
                .c_str());
        paste("b");
        EXPECT_EQ(value(), "a") << type;
        run(("f.removeEventListener('" + std::string(type) + "', stop)").c_str());
    }
    paste("b");
    EXPECT_EQ(value(), "ab");
}

TEST_F(ClipboardTest, OnlyATextareaKeepsTheLines) {
    load("<input id='f'>");
    paste("one\r\ntwo\nthree");
    EXPECT_EQ(value(), "one two three");
    load("<textarea id='f'></textarea>");
    paste("one\r\ntwo\rthree");
    EXPECT_EQ(value(), "one\ntwo\nthree");
}

TEST_F(ClipboardTest, APasteKeepsToWhatTheFieldAllows) {
    load("<input id='f' maxlength='3' value='a'>");
    paste("bcdef");
    EXPECT_EQ(value(), "abc");
    load("<input id='f' readonly value='a'>");
    paste("b");
    EXPECT_EQ(value(), "a");
}

TEST_F(ClipboardTest, WithoutAFieldThePageStillHearsOfThePaste) {
    load("<p>text</p>");
    run("document.onpaste = (e) => log('pasted', e.target.tagName, e.clipboardData.getData('Text'));");
    paste("KEY-1");
    EXPECT_TRUE(has(logs(), "pasted BODY KEY-1"));
}

TEST_F(ClipboardTest, AnEmptyClipboardPastesNothing) {
    load("<input id='f' value='abc'>");
    run("f.select(); f.onpaste = (e) => log('types', e.clipboardData.types.length);");
    paste(nullptr);
    EXPECT_TRUE(has(logs(), "types 0"));
    EXPECT_EQ(value(), "abc") << "and what is selected stays";
}

TEST_F(ClipboardTest, TheKeyIsKnownInAnotherKeyboardLayout) {
    load("<input id='f'>");
    ctrl("\xD0\xBC", "KeyV", "a"); // the key V in a Russian layout
    EXPECT_EQ(value(), "a");
    ctrl("k", "KeyV", "b"); // and in Dvorak, where it is another letter
    EXPECT_EQ(value(), "a");
    ctrl("v", "Period", "c");
    EXPECT_EQ(value(), "ac");
    ctrl("v", "KeyV", "d", XGU_MOD_ALT); // AltGr
    EXPECT_EQ(value(), "ac");
}

TEST_F(ClipboardTest, CtrlCCopiesTheSelection) {
    load("<input id='f' value='say \"hi\" \\ \xD0\xB4\xD0\xB0'>");
    ctrl("c", "KeyC");
    EXPECT_EQ(copied(), "nothing") << "nothing is selected";
    run("f.select()");
    ctrl("c", "KeyC");
    EXPECT_EQ(copied(), "[\"say \\\"hi\\\" \\\\ \xD0\xB4\xD0\xB0\"]");
    EXPECT_EQ(copied(), "nothing");
    EXPECT_EQ(value(), "say \"hi\" \\ \xD0\xB4\xD0\xB0");
}

TEST_F(ClipboardTest, CtrlXTakesTheSelectionOut) {
    load("<textarea id='f'>one\ntwo</textarea>");
    run("f.setSelectionRange(2, 5); f.oninput = (e) => log(e.inputType);");
    ctrl("x", "KeyX");
    EXPECT_EQ(copied(), "[\"e\\nt\"]");
    EXPECT_TRUE(has(logs(), "deleteByCut"));
    EXPECT_EQ(value(), "onwo");
}

TEST_F(ClipboardTest, AReadOnlyFieldIsCopiedAndNotCut) {
    load("<input id='f' readonly value='code'>");
    run("f.select()");
    ctrl("x", "KeyX");
    EXPECT_EQ(copied(), "nothing");
    EXPECT_EQ(value(), "code");
    ctrl("c", "KeyC");
    EXPECT_EQ(copied(), "[\"code\"]");
}

TEST_F(ClipboardTest, APasswordStaysInItsField) {
    load("<input id='f' type='password' value='secret'>");
    run("f.select()");
    ctrl("c", "KeyC");
    ctrl("x", "KeyX");
    EXPECT_EQ(copied(), "nothing");
    EXPECT_EQ(value(), "secret");
    paste("new");
    EXPECT_EQ(value(), "new");
}

TEST_F(ClipboardTest, APageDecidesWhatIsCopied) {
    load("<input id='f' value='abc'><p>text</p>");
    run("f.select(); document.oncopy = (e) => { e.clipboardData.setData('text/plain', 'mine'); e.preventDefault(); };");
    ctrl("c", "KeyC");
    EXPECT_EQ(copied(), "[\"mine\"]");
    run("document.oncopy = (e) => e.clipboardData.setData('text/plain', 'mine');");
    ctrl("c", "KeyC");
    EXPECT_EQ(copied(), "[\"abc\"]") << "as in a browser, only what prevents the copy replaces it";
    run("document.oncopy = (e) => e.preventDefault();");
    ctrl("c", "KeyC");
    EXPECT_EQ(copied(), "nothing");
    run("f.blur(); document.oncopy = (e) => { log(e.target.tagName); e.clipboardData.setData('text', 'x'); "
        "e.preventDefault(); };");
    ctrl("c", "KeyC");
    EXPECT_TRUE(has(logs(), "BODY"));
    EXPECT_EQ(copied(), "[\"x\"]");
}

TEST_F(ClipboardTest, WhatIsPastedCannotBeChanged) {
    load("<input id='f'>");
    run("f.onpaste = (e) => { globalThis.kept = e.clipboardData; kept.setData('text/plain', 'other'); "
        "kept.clearData(); };");
    paste("text");
    EXPECT_EQ(value(), "text");
    run("log('kept', kept.getData('text/plain'), kept === kept, kept.getData('text/html') === '')");
    EXPECT_TRUE(has(logs(), "kept text true true"));
}

TEST_F(ClipboardTest, AScriptCanMakeTheEvent) {
    load("<input id='f'>");
    run("const data = new DataTransfer(); data.setData('text/plain', 'made');"
        "f.addEventListener('paste', (e) => log(e.isTrusted, e.clipboardData === data, "
        "e.clipboardData.getData('text')));"
        "f.dispatchEvent(new ClipboardEvent('paste', {clipboardData: data, bubbles: true}));"
        "log('without', new ClipboardEvent('copy').clipboardData === null);"
        "data.clearData(); log('types', data.types.length);");
    const std::string all = logs();
    EXPECT_TRUE(has(all, "false true made")) << all;
    EXPECT_TRUE(has(all, "without true")) << all;
    EXPECT_TRUE(has(all, "types 0")) << all;
    EXPECT_EQ(value(), "") << "it inserts nothing, as in a browser";
}

TEST_F(ClipboardTest, WriteTextGoesToTheHost) {
    load("<p></p>");
    run("navigator.clipboard.writeText('a\\n\"b\"').then((v) => log('written', v));");
    EXPECT_EQ(copied(), "[\"a\\n\\\"b\\\"\"]");
    EXPECT_TRUE(has(logs(), "written"));
    run("navigator.clipboard.writeText(42);");
    EXPECT_EQ(copied(), "[\"42\"]");
    run("navigator.clipboard.writeText('x'.repeat(5 * 1024 * 1024)).catch((e) => log('refused', e.name));");
    EXPECT_EQ(copied(), "nothing");
    EXPECT_TRUE(has(logs(), "refused"));
}

TEST_F(ClipboardTest, ReadTextAsksTheHost) {
    load("<p></p>");
    run("navigator.clipboard.readText().then((text) => log('read', text));");
    const Message asked = poll();
    ASSERT_EQ(asked.kind, XGU_MSG_CLIPBOARD_READ);
    ASSERT_NE(asked.id, 0u);
    ASSERT_EQ(xgu_view_reply(view_, asked.id, true, "\"from the host\""), XGU_OK);
    xgu_tick(0.0);
    EXPECT_TRUE(has(logs(), "read from the host"));

    run("navigator.clipboard.readText().catch((e) => log('refused', e.name, e.message));");
    const Message again = poll();
    ASSERT_EQ(again.kind, XGU_MSG_CLIPBOARD_READ);
    ASSERT_EQ(xgu_view_reply(view_, again.id, false, R"({"name":"NotAllowedError","message":"no"})"), XGU_OK);
    xgu_tick(0.1);
    EXPECT_TRUE(has(logs(), "refused NotAllowedError no"));
}

// A page that waits for an answer must not lose its question to a flood of events.
TEST(ClipboardBridge, AReadIsNotDropped) {
    xgu::bridge::QueueBridge bridge;
    xgu::BridgeMessage read;
    read.kind = xgu::BridgeMessageKind::ClipboardRead;
    read.id = 7;
    ASSERT_TRUE(bridge.postToHost(read));
    for (int i = 0; i < 100000; ++i) {
        xgu::BridgeMessage emit;
        emit.name = "tick";
        bridge.postToHost(std::move(emit));
    }
    ASSERT_GT(bridge.droppedCount(), 0u);
    xgu::BridgeMessage first;
    ASSERT_TRUE(bridge.pollFromPage(first));
    EXPECT_EQ(first.id, 7u);
}
