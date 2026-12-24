// Stage 6: host input to DOM events.
//
// Every case drives the public C ABI, so it exercises the same path Unity uses:
// xgu_view_send_input -> hit test -> element state -> event dispatch -> JS.

#include "core/Runtime.h"
#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "html/LexborHtmlParser.h"
#include "input/InputRouter.h"
#include "layout/LayoutEngine.h"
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

class InputTest : public ::testing::Test {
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

    // Loads the markup into a 200x200 view and returns its id.
    xgu_view_id load(const std::string& html) {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 200;
        desc.height = 200;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "input-test";
        const xgu_view_id view = xgu_view_create(&desc);
        EXPECT_NE(view, XGU_INVALID_VIEW);
        const std::string page = "<style>html,body{margin:0;width:100%;height:100%}</style>" + html;
        EXPECT_EQ(xgu_view_load_html(view, page.c_str(), nullptr), XGU_OK);
        return view;
    }

    static xgu_input_event makeEvent(xgu_input_type type) {
        xgu_input_event event{};
        event.struct_size = sizeof(event);
        event.type = type;
        event.button = XGU_BUTTON_NONE;
        return event;
    }

    void mouseMove(xgu_view_id view, float x, float y) {
        xgu_input_event event = makeEvent(XGU_INPUT_MOUSE_MOVE);
        event.x = x;
        event.y = y;
        ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    }

    void mouseDown(xgu_view_id view, float x, float y, double time = 0.0) {
        xgu_input_event event = makeEvent(XGU_INPUT_MOUSE_DOWN);
        event.x = x;
        event.y = y;
        event.button = XGU_BUTTON_LEFT;
        event.buttons = XGU_BUTTONS_LEFT;
        event.time = time;
        ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    }

    void mouseUp(xgu_view_id view, float x, float y, double time = 0.0) {
        xgu_input_event event = makeEvent(XGU_INPUT_MOUSE_UP);
        event.x = x;
        event.y = y;
        event.button = XGU_BUTTON_LEFT;
        event.time = time;
        ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    }

    void click(xgu_view_id view, float x, float y, double time = 0.0) {
        mouseDown(view, x, y, time);
        mouseUp(view, x, y, time);
    }

    void key(xgu_view_id view, xgu_input_type type, const char* name, const char* code) {
        xgu_input_event event = makeEvent(type);
        event.key = name;
        event.code = code;
        ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    }

    void text(xgu_view_id view, const char* value, double time = 0.0) {
        xgu_input_event event = makeEvent(XGU_INPUT_TEXT);
        event.text = value;
        event.time = time;
        ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    }

    // A move with the left button held down.
    void drag(xgu_view_id view, float x, float y) {
        xgu_input_event event = makeEvent(XGU_INPUT_MOUSE_MOVE);
        event.x = x;
        event.y = y;
        event.buttons = XGU_BUTTONS_LEFT;
        ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    }

    void press(xgu_view_id view, const char* name, const char* code, uint32_t modifiers = 0) {
        xgu_input_event event = makeEvent(XGU_INPUT_KEY_DOWN);
        event.key = name;
        event.code = code;
        event.modifiers = modifiers;
        ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
        event.type = XGU_INPUT_KEY_UP;
        ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    }

    void run(xgu_view_id view, const char* script) {
        ASSERT_EQ(xgu_view_execute_js(view, script, nullptr), XGU_OK);
    }

    static bool logged(const std::string& needle) {
        std::lock_guard lock(g_logMutex);
        for (const std::string& line : g_logs) {
            if (line.find(needle) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    // Everything logged, joined, for order-sensitive assertions.
    static std::string transcript() {
        std::lock_guard lock(g_logMutex);
        std::string all;
        for (const std::string& line : g_logs) {
            all += line;
            all += "\n";
        }
        return all;
    }
};

} // namespace

// No JS wrappers retain removed nodes here: removal releases their last owner.
TEST(InputRouterLifetime, RemovingPressedAndFocusedSubtreeClearsInteractionReferences) {
    using namespace xgu;
    constexpr int kRemovalCycles = 64;
    constexpr float kViewportSize = 200.0f;
    constexpr float kPointerPosition = 20.0f;
    auto document = makeRef<dom::Document>();
    html::LexborHtmlParser parser;
    ASSERT_TRUE(parser.parseDocument("<html><body></body></html>", *document));
    css::StyleEngine styles(*document);
    styles.addStyleSheet("html,body{margin:0;padding:0} button,input{width:100px;height:40px}");
    layout::LayoutEngine layout(*document);
    input::InputRouter router(*document, layout);
    document->setFocusController(&router);
    document->setElementStateProvider(&router);

    for (int cycle = 0; cycle < kRemovalCycles; ++cycle) {
        auto panel = document->createElement("div");
        auto control = document->createElement(cycle % 2 == 0 ? "button" : "input");
        dom::Element* removedControl = control.get();
        ASSERT_TRUE(panel->appendChild(*control));
        ASSERT_TRUE(document->body()->appendChild(*panel));
        styles.recalcStyles(kViewportSize, kViewportSize);
        layout.layout(kViewportSize, kViewportSize);
        input::InputEvent press;
        press.type = input::InputEventType::MouseDown;
        press.button = dom::kMouseButtonLeft;
        press.buttons = dom::kMouseButtonsLeft;
        press.x = press.y = kPointerPosition;
        ASSERT_TRUE(router.handle(press));
        ASSERT_EQ(router.focusedElement(), removedControl);
        ASSERT_EQ(router.hoveredElement(), removedControl);
        ASSERT_TRUE(router.isActive(*removedControl));
        if (cycle % 2 != 0) {
            input::InputEvent typed;
            typed.type = input::InputEventType::TextInput;
            typed.text = "edited";
            ASSERT_TRUE(router.handle(typed));
        }
        control.reset();
        panel.reset();
        document->body()->removeAllChildren();
        EXPECT_EQ(router.focusedElement(), nullptr);
        EXPECT_EQ(router.hoveredElement(), document->body()) << "the pointer is still over what is left";
        EXPECT_FALSE(router.isFocusWithin(*document->body()));
        EXPECT_TRUE(router.isHovered(*document->body()));
        EXPECT_TRUE(router.isActive(*document->body())) << "until the button is released";
        styles.recalcStyles(kViewportSize, kViewportSize);
        layout.layout(kViewportSize, kViewportSize);
        // Exercise the old press/drag references after the node was freed.
        input::InputEvent move = press;
        move.type = input::InputEventType::MouseMove;
        router.handle(move);
        input::InputEvent release = press;
        release.type = input::InputEventType::MouseUp;
        release.buttons = 0;
        router.handle(release);
        EXPECT_FALSE(router.isActive(*document->body()));
        router.reset();
        EXPECT_FALSE(router.isHovered(*document->body()));
    }
}

TEST_F(InputTest, RemovingButtonDuringMouseDownDoesNotRestoreDetachedFocus) {
    const xgu_view_id view = load(R"html(
      <button id="button" style="position:absolute;left:20px;top:20px;width:100px;height:40px">CLICK</button>
      <script>
        var button = document.getElementById('button');
        button.addEventListener('mousedown', function () {
          button.parentNode.removeChild(button);
        });
        button.addEventListener('focus', function () { console.log('detached-focus'); });
        button.addEventListener('click', function () { console.log('detached-click'); });
      </script>)html");
    click(view, 70.0f, 40.0f);
    EXPECT_FALSE(logged("detached-focus"));
    EXPECT_FALSE(logged("detached-click"));
}


// The stage's acceptance criterion: a mouse click from the host reaches a
// listener registered in page script.
TEST_F(InputTest, ClickOnAButtonCallsTheListener) {
    const xgu_view_id view = load(R"html(
      <button id="button" style="position:absolute;left:20px;top:20px;width:100px;height:40px">CLICK</button>
      <script>
        document.getElementById('button').addEventListener('click', function (e) {
          console.log('clicked id=' + e.target.id + ' button=' + e.button + ' detail=' + e.detail);
        });
      </script>)html");

    click(view, 70.0f, 40.0f);
    EXPECT_TRUE(logged("clicked id=button button=0 detail=1"));
}

TEST_F(InputTest, AClickOnABeforeOrAfterGoesToItsElement) {
    const xgu_view_id view = load(R"html(<style>
        #b { position: absolute; left: 0; top: 0; width: 50px; height: 20px }
        #b::after { content: "x"; position: absolute; left: 100px; top: 0; width: 40px; height: 20px }
        #b:hover::after { color: #010203 }
      </style><div id="b"></div><script>
        const b = document.getElementById('b');
        b.addEventListener('click', e => console.log('click on ' + e.target.id));
      </script>)html");
    mouseMove(view, 120.0f, 10.0f);
    click(view, 120.0f, 10.0f);
    run(view, "console.log('hover ' + b.matches(':hover') + ' ' + getComputedStyle(b, '::after').color);");
    EXPECT_TRUE(logged("click on b"));
    EXPECT_TRUE(logged("hover true rgb(1, 2, 3)"));
}

TEST_F(InputTest, ClickOutsideTheButtonDoesNotReachIt) {
    const xgu_view_id view = load(R"html(
      <button id="button" style="position:absolute;left:20px;top:20px;width:100px;height:40px">CLICK</button>
      <script>
        document.getElementById('button').addEventListener('click', function () { console.log('clicked'); });
      </script>)html");

    click(view, 180.0f, 180.0f);
    EXPECT_FALSE(logged("clicked"));
}

TEST_F(InputTest, TopmostElementWinsByPaintOrder) {
    const xgu_view_id view = load(R"html(
      <div id="under" style="position:absolute;left:0;top:0;width:100px;height:100px;z-index:1"></div>
      <div id="over" style="position:absolute;left:0;top:0;width:100px;height:100px;z-index:2"></div>
      <script>
        document.addEventListener('click', function (e) { console.log('hit=' + e.target.id); });
      </script>)html");

    click(view, 50.0f, 50.0f);
    EXPECT_TRUE(logged("hit=over")) << transcript();
}

TEST_F(InputTest, PointerEventsNoneIsSkipped) {
    const xgu_view_id view = load(R"html(
      <div id="under" style="position:absolute;left:0;top:0;width:100px;height:100px"></div>
      <div id="over" style="position:absolute;left:0;top:0;width:100px;height:100px;pointer-events:none"></div>
      <script>
        document.addEventListener('click', function (e) { console.log('hit=' + e.target.id); });
      </script>)html");

    click(view, 50.0f, 50.0f);
    EXPECT_TRUE(logged("hit=under")) << transcript();
}

TEST_F(InputTest, OverflowHiddenClipsHitTesting) {
    const xgu_view_id view = load(R"html(
      <div id="clip" style="position:absolute;left:0;top:0;width:50px;height:50px;overflow:hidden">
        <div id="big" style="width:150px;height:150px"></div>
      </div>
      <script>
        document.addEventListener('click', function (e) { console.log('hit=' + e.target.id); });
      </script>)html");

    click(view, 25.0f, 25.0f);
    EXPECT_TRUE(logged("hit=big"));
    click(view, 100.0f, 100.0f);
    EXPECT_FALSE(logged("hit=clip")) << transcript();
}

TEST_F(InputTest, TransformsAreInvertedWhenHitTesting) {
    const xgu_view_id view = load(R"html(
      <div id="moved" style="position:absolute;left:0;top:0;width:40px;height:40px;
                             transform:translate(100px, 100px)"></div>
      <script>
        document.addEventListener('click', function (e) { console.log('hit=' + (e.target.id || 'none')); });
      </script>)html");

    click(view, 120.0f, 120.0f);
    EXPECT_TRUE(logged("hit=moved")) << "the box is where the transform put it";
    click(view, 20.0f, 20.0f);
    EXPECT_FALSE(logged("hit=moved\nhit=moved")) << "and not where it was laid out";
}

TEST_F(InputTest, BorderRadiusCutsTheCorners) {
    const xgu_view_id view = load(R"html(
      <div id="round" style="position:absolute;left:0;top:0;width:100px;height:100px;border-radius:50px"></div>
      <script>
        document.addEventListener('click', function (e) { console.log('hit=' + (e.target.id || 'x')); });
      </script>)html");

    click(view, 50.0f, 50.0f);
    EXPECT_TRUE(logged("hit=round")) << "the middle is inside the circle";
    const std::string before = transcript();
    click(view, 2.0f, 2.0f);
    EXPECT_EQ(transcript().find("hit=round", before.size()), std::string::npos)
        << "the corner is outside it";
}

TEST_F(InputTest, ClipPathCutsTheElementAndWhatIsInIt) {
    const xgu_view_id view = load(R"html(
      <style>html,body{pointer-events:none}</style>
      <div id="cut" style="position:absolute;left:0;top:0;width:100px;height:100px;pointer-events:auto;
                           clip-path:polygon(0 0, 100% 0, 0 100%)">
        <div id="child" style="position:absolute;left:60px;top:0;width:100px;height:100px"></div>
      </div>
      <script>
        document.addEventListener('click', function (e) { console.log('hit=' + (e.target.id || 'none')); });
      </script>)html");

    click(view, 80.0f, 80.0f);
    EXPECT_FALSE(logged("hit=child")) << "below the diagonal";
    click(view, 120.0f, 10.0f);
    EXPECT_FALSE(logged("hit=child")) << "outside of the shape, which clips the child as well";
    EXPECT_EQ(xgu_view_hit_test(view, 150.0f, 10.0f), 0);
    click(view, 20.0f, 20.0f);
    EXPECT_TRUE(logged("hit=cut"));
    click(view, 70.0f, 10.0f);
    EXPECT_TRUE(logged("hit=child"));
    EXPECT_EQ(xgu_view_hit_test(view, 20.0f, 20.0f), 1);
}

TEST_F(InputTest, HoverMovesThroughOverOutEnterLeave) {
    const xgu_view_id view = load(R"html(
      <div id="a" style="position:absolute;left:0;top:0;width:50px;height:50px"></div>
      <div id="b" style="position:absolute;left:100px;top:0;width:50px;height:50px"></div>
      <script>
        for (const id of ['a', 'b']) {
          const el = document.getElementById(id);
          for (const type of ['mouseover', 'mouseout', 'mouseenter', 'mouseleave']) {
            el.addEventListener(type, function (e) {
              console.log(type + ':' + id + ':' + (e.relatedTarget ? e.relatedTarget.id : 'null'));
            });
          }
        }
      </script>)html");

    mouseMove(view, 25.0f, 25.0f);
    EXPECT_TRUE(logged("mouseover:a:null"));
    EXPECT_TRUE(logged("mouseenter:a:null"));

    mouseMove(view, 125.0f, 25.0f);
    EXPECT_TRUE(logged("mouseout:a:b"));
    EXPECT_TRUE(logged("mouseleave:a:b"));
    EXPECT_TRUE(logged("mouseover:b:a"));
    EXPECT_TRUE(logged("mouseenter:b:a"));
}

TEST_F(InputTest, ContentRebuiltUnderThePointerIsNoNewHover) {
    const xgu_view_id view = load(R"html(
      <style>
        body { pointer-events: auto }
        #panel { width: 100px; height: 100px; opacity: 0.5; transition: opacity 1s linear }
        #panel:hover { opacity: 1 }
        .item { height: 50px }
      </style>
      <div id="panel"><div id="list"><div class="item" id="old"></div></div></div>
      <script>
        const panel = document.getElementById('panel');
        const list = document.getElementById('list');
        for (const element of [panel, document.body]) {
          for (const type of ['mouseenter', 'mouseleave']) {
            element.addEventListener(type, () => console.log(type + ' ' + (element.id || 'body')));
          }
        }
        for (const type of ['mouseover', 'mouseout']) {
          list.addEventListener(type, e =>
              console.log(type + ' ' + e.target.id + ' ' + (e.relatedTarget ? e.relatedTarget.id : 'null')));
        }
      </script>)html");
    xgu_tick(1.0);
    mouseMove(view, 20.0f, 20.0f);
    xgu_tick(2.0);
    xgu_tick(4.0); // the transition is over
    EXPECT_EQ(transcript().find("mouseenter panel"), transcript().rfind("mouseenter panel"));
    run(view, "console.log('--- rebuilt'); list.innerHTML = '<div class=\"item\" id=\"new\"></div>';"
              "console.log('hovered ' + panel.matches(':hover') + ' ' + list.matches(':hover'));");
    xgu_tick(4.1);
    xgu_tick(4.2);
    run(view, "console.log('opacity ' + getComputedStyle(panel).opacity + ' ' + document.querySelector('#new:hover').id)");
    std::string after = transcript();
    after.erase(0, after.find("--- rebuilt"));
    EXPECT_NE(after.find("hovered true true"), std::string::npos) << "the pointer is still over what was around it";
    EXPECT_NE(after.find("opacity 1 new"), std::string::npos) << "nothing fades in again\n" << after;
    EXPECT_EQ(after.find("mouseenter"), std::string::npos) << after;
    EXPECT_EQ(after.find("mouseleave"), std::string::npos) << after;
    // What was removed hears nothing, and the new content comes from its parent.
    EXPECT_NE(after.find("mouseout list new"), std::string::npos) << after;
    EXPECT_NE(after.find("mouseover new list"), std::string::npos) << after;

    mouseMove(view, 150.0f, 20.0f);
    after = transcript();
    after.erase(0, after.find("--- rebuilt"));
    EXPECT_NE(after.find("mouseleave panel"), std::string::npos) << "and it is left once";
    EXPECT_EQ(after.find("mouseleave panel"), after.rfind("mouseleave panel"));
    EXPECT_EQ(after.find("mouseleave body"), std::string::npos) << after;
}

TEST_F(InputTest, ContentRebuiltUnderAPressLeavesTheRestActive) {
    const xgu_view_id view = load(R"html(
      <button id="button" style="position:absolute;left:0;top:0;width:100px;height:40px"><b id="label">Go</b></button>
      <script>
        const button = document.getElementById('button');
        const show = when => console.log(when + ' ' + button.matches(':active'));
        button.addEventListener('mousedown', () => { button.innerHTML = '<b>Going</b>'; show('pressed'); });
      </script>)html");
    mouseDown(view, 50.0f, 20.0f);
    xgu_tick(1.0);
    run(view, "show('held')");
    mouseUp(view, 50.0f, 20.0f);
    run(view, "show('released')");
    EXPECT_TRUE(logged("pressed true"));
    EXPECT_TRUE(logged("held true"));
    EXPECT_TRUE(logged("released false"));

    // The space bar presses what has the focus. Without it, nobody would release the rest.
    run(view, "const inner = document.createElement('div'); inner.tabIndex = 0; document.body.id = 'body';"
              "document.body.innerHTML = '<button id=\"other\">x</button>'; document.getElementById('other').focus();");
    key(view, XGU_INPUT_KEY_DOWN, " ", "Space");
    run(view, "console.log('space ' + document.body.matches(':active')); document.getElementById('other').remove();"
              "console.log('gone ' + document.body.matches(':active'));");
    EXPECT_TRUE(logged("space true"));
    EXPECT_TRUE(logged("gone false"));
}

TEST_F(InputTest, HoverRestylesThroughTheSelector) {
    const xgu_view_id view = load(R"html(
      <style>#box { background: #ff0000 } #box:hover { background: #0000ff }</style>
      <div id="box" style="position:absolute;left:0;top:0;width:100px;height:100px"></div>)html");

    xgu_view_repaint(view);
    const void* pixels = nullptr;
    uint32_t size = 0, w = 0, h = 0;
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &pixels, &size, &w, &h, nullptr));
    const auto* bytes = static_cast<const uint8_t*>(pixels);
    // Bottom-up rows; (50, 50) from the top is row h-1-50.
    const size_t offset = (static_cast<size_t>(h - 1 - 50) * w + 50) * 4;
    EXPECT_EQ(bytes[offset], 255) << "red before hovering";
    xgu_view_release_pixels(view);

    mouseMove(view, 50.0f, 50.0f);
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &pixels, &size, &w, &h, nullptr)) << "hover should repaint";
    bytes = static_cast<const uint8_t*>(pixels);
    EXPECT_EQ(bytes[offset], 0) << "no red left";
    EXPECT_EQ(bytes[offset + 2], 255) << "blue while hovering";
    xgu_view_release_pixels(view);
}

TEST_F(InputTest, ActiveIsSetWhilePressed) {
    const xgu_view_id view = load(R"html(
      <div id="box" style="position:absolute;left:0;top:0;width:100px;height:100px"></div>
      <script>
        const box = document.getElementById('box');
        box.addEventListener('mousedown', function () { console.log('down matches=' + box.matches('#box')); });
      </script>)html");

    mouseDown(view, 50.0f, 50.0f);
    EXPECT_TRUE(logged("down matches=true"));
    mouseUp(view, 50.0f, 50.0f);
}

TEST_F(InputTest, PressFocusesTheNearestFocusableAncestor) {
    const xgu_view_id view = load(R"html(
      <div id="wrap" style="position:absolute;left:0;top:0;width:150px;height:60px">
        <button id="b" style="width:100px;height:40px"><span id="label">Go</span></button>
      </div>
      <script>
        for (const id of ['b', 'wrap']) {
          document.getElementById(id).addEventListener('focus', function () { console.log('focus=' + id); });
          document.getElementById(id).addEventListener('focusin', function (e) {
            console.log('focusin on ' + id + ' target=' + e.target.id);
          });
        }
      </script>)html");

    // The press lands on the span inside the button; focus goes to the button.
    mouseDown(view, 30.0f, 20.0f);
    EXPECT_TRUE(logged("focus=b")) << transcript();
    EXPECT_FALSE(logged("focus=wrap"));
    EXPECT_TRUE(logged("focusin on wrap target=b")) << "focusin bubbles";
}

TEST_F(InputTest, FocusAndFocusWithinMatchSelectors) {
    const xgu_view_id view = load(R"html(
      <div id="wrap" style="position:absolute;left:0;top:0;width:150px;height:60px">
        <button id="b" style="width:100px;height:40px">Go</button>
      </div>
      <script>
        document.getElementById('b').addEventListener('focus', function () {
          console.log('focus=' + document.getElementById('b').matches(':focus') +
                      ' within=' + document.getElementById('wrap').matches(':focus-within') +
                      ' wrapFocus=' + document.getElementById('wrap').matches(':focus'));
        });
      </script>)html");

    mouseDown(view, 30.0f, 20.0f);
    EXPECT_TRUE(logged("focus=true within=true wrapFocus=false")) << transcript();
}

TEST_F(InputTest, PreventingMouseDownKeepsFocusWhereItWas) {
    const xgu_view_id view = load(R"html(
      <button id="b" style="position:absolute;left:0;top:0;width:100px;height:40px">Go</button>
      <script>
        const b = document.getElementById('b');
        b.addEventListener('mousedown', function (e) { e.preventDefault(); });
        b.addEventListener('focus', function () { console.log('focused'); });
      </script>)html");

    mouseDown(view, 50.0f, 20.0f);
    EXPECT_FALSE(logged("focused"));
}

TEST_F(InputTest, ClickFiresOnTheCommonAncestorOfPressAndRelease) {
    const xgu_view_id view = load(R"html(
      <div id="wrap" style="position:absolute;left:0;top:0;width:200px;height:100px">
        <div id="left" style="position:absolute;left:0;top:0;width:100px;height:100px"></div>
        <div id="right" style="position:absolute;left:100px;top:0;width:100px;height:100px"></div>
      </div>
      <script>
        document.addEventListener('click', function (e) { console.log('click target=' + e.target.id); });
      </script>)html");

    mouseDown(view, 50.0f, 50.0f);
    mouseUp(view, 150.0f, 50.0f);
    EXPECT_TRUE(logged("click target=wrap")) << transcript();
}

TEST_F(InputTest, SecondClickInTimeMakesADoubleClick) {
    const xgu_view_id view = load(R"html(
      <div id="box" style="position:absolute;left:0;top:0;width:100px;height:100px"></div>
      <script>
        const box = document.getElementById('box');
        box.addEventListener('click', function (e) { console.log('click detail=' + e.detail); });
        box.addEventListener('dblclick', function () { console.log('dblclick'); });
      </script>)html");

    click(view, 50.0f, 50.0f, 1.0);
    EXPECT_TRUE(logged("click detail=1"));
    EXPECT_FALSE(logged("dblclick"));

    click(view, 50.0f, 50.0f, 1.2);
    EXPECT_TRUE(logged("click detail=2"));
    EXPECT_TRUE(logged("dblclick"));

    // Too late to continue the sequence.
    click(view, 50.0f, 50.0f, 5.0);
    EXPECT_TRUE(logged("click detail=1"));
}

TEST_F(InputTest, KeysGoToTheFocusedElementAndBubble) {
    const xgu_view_id view = load(R"html(
      <input id="field" style="position:absolute;left:0;top:0;width:100px;height:30px">
      <script>
        document.getElementById('field').addEventListener('keydown', function (e) {
          console.log('keydown key=' + e.key + ' code=' + e.code + ' shift=' + e.shiftKey);
        });
        document.addEventListener('keyup', function (e) { console.log('keyup at document key=' + e.key); });
      </script>)html");

    mouseDown(view, 50.0f, 15.0f);
    mouseUp(view, 50.0f, 15.0f);
    key(view, XGU_INPUT_KEY_DOWN, "Enter", "Enter");
    key(view, XGU_INPUT_KEY_UP, "Enter", "Enter");
    EXPECT_TRUE(logged("keydown key=Enter code=Enter shift=false")) << transcript();
    EXPECT_TRUE(logged("keyup at document key=Enter"));
}

TEST_F(InputTest, KeysWithoutFocusGoToTheBody) {
    const xgu_view_id view = load(R"html(
      <script>
        document.addEventListener('keydown', function (e) { console.log('target=' + e.target.tagName); });
      </script>)html");

    key(view, XGU_INPUT_KEY_DOWN, "a", "KeyA");
    EXPECT_TRUE(logged("target=BODY"));
}

TEST_F(InputTest, TextInputFiresBeforeInputThenInput) {
    const xgu_view_id view = load(R"html(
      <input id="field" style="position:absolute;left:0;top:0;width:100px;height:30px">
      <script>
        const field = document.getElementById('field');
        field.addEventListener('beforeinput', function (e) { console.log('beforeinput data=' + e.data); });
        field.addEventListener('input', function (e) { console.log('input data=' + e.data); });
      </script>)html");

    mouseDown(view, 50.0f, 15.0f);
    mouseUp(view, 50.0f, 15.0f);
    text(view, "hi");
    EXPECT_TRUE(logged("beforeinput data=hi")) << transcript();
    EXPECT_TRUE(logged("input data=hi"));
}

TEST_F(InputTest, CtrlASelectsAllInEveryKeyboardLayoutAndAltGrTypes) {
    const xgu_view_id view = load(R"html(
      <input id="field" value="abc">
      <script>
        const field = document.getElementById('field');
        field.focus();
        const tell = () => console.log('selected=' + field.selectionStart + '-' + field.selectionEnd);
      </script>)html");

    press(view, "\xC4\x85", "KeyA", XGU_MOD_CTRL | XGU_MOD_ALT); // a with an ogonek, in a Polish layout
    run(view, "tell()");
    EXPECT_TRUE(logged("selected=3-3")) << transcript();
    press(view, "\xD1\x84", "KeyA", XGU_MOD_CTRL); // the same key in a Russian one
    run(view, "tell()");
    EXPECT_TRUE(logged("selected=0-3")) << transcript();
}

TEST_F(InputTest, BeforeInputTellsTheKindOfTheEdit) {
    const xgu_view_id view = load(R"html(
      <textarea id="field"></textarea>
      <script>
        const field = document.getElementById('field');
        field.focus();
        field.addEventListener('beforeinput', function (e) { console.log('before=' + e.inputType); });
      </script>)html");

    text(view, "a b");
    EXPECT_TRUE(logged("before=insertText")) << transcript();
    press(view, "Backspace", "Backspace");
    EXPECT_TRUE(logged("before=deleteContentBackward"));
    press(view, "Backspace", "Backspace", XGU_MOD_CTRL);
    EXPECT_TRUE(logged("before=deleteWordBackward"));
}

TEST_F(InputTest, CancellingBeforeInputSuppressesInput) {
    const xgu_view_id view = load(R"html(
      <input id="field" style="position:absolute;left:0;top:0;width:100px;height:30px">
      <script>
        const field = document.getElementById('field');
        field.addEventListener('beforeinput', function (e) { e.preventDefault(); });
        field.addEventListener('input', function () { console.log('input ran'); });
      </script>)html");

    mouseDown(view, 50.0f, 15.0f);
    mouseUp(view, 50.0f, 15.0f);
    text(view, "hi");
    EXPECT_FALSE(logged("input ran"));
}

TEST_F(InputTest, WheelCarriesItsDeltas) {
    const xgu_view_id view = load(R"html(
      <div id="box" style="position:absolute;left:0;top:0;width:100px;height:100px"></div>
      <script>
        document.getElementById('box').addEventListener('wheel', function (e) {
          console.log('wheel dx=' + e.deltaX + ' dy=' + e.deltaY + ' mode=' + e.deltaMode);
        });
      </script>)html");

    xgu_input_event event = makeEvent(XGU_INPUT_WHEEL);
    event.x = 50.0f;
    event.y = 50.0f;
    event.delta_y = -120.0f;
    ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    EXPECT_TRUE(logged("wheel dx=0 dy=-120 mode=0")) << transcript();
}

TEST_F(InputTest, WindowBlurClearsHoverAndFocus) {
    const xgu_view_id view = load(R"html(
      <button id="b" style="position:absolute;left:0;top:0;width:100px;height:40px">Go</button>
      <script>
        const b = document.getElementById('b');
        b.addEventListener('blur', function () { console.log('blurred'); });
        b.addEventListener('mouseleave', function () { console.log('left'); });
      </script>)html");

    mouseDown(view, 50.0f, 20.0f);
    mouseUp(view, 50.0f, 20.0f);

    xgu_input_event event = makeEvent(XGU_INPUT_WINDOW_BLUR);
    ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    EXPECT_TRUE(logged("blurred")) << transcript();
    EXPECT_TRUE(logged("left"));
}

TEST_F(InputTest, PointerLeaveEndsHover) {
    const xgu_view_id view = load(R"html(
      <div id="box" style="position:absolute;left:0;top:0;width:100px;height:100px"></div>
      <script>
        document.getElementById('box').addEventListener('mouseleave', function () { console.log('left'); });
      </script>)html");

    mouseMove(view, 50.0f, 50.0f);
    xgu_input_event event = makeEvent(XGU_INPUT_POINTER_LEAVE);
    ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    EXPECT_TRUE(logged("left"));
}

TEST_F(InputTest, TouchIsMirroredToTheMouse) {
    const xgu_view_id view = load(R"html(
      <button id="b" style="position:absolute;left:0;top:0;width:100px;height:40px">Go</button>
      <script>
        document.getElementById('b').addEventListener('click', function () { console.log('tapped'); });
      </script>)html");

    xgu_input_event begin = makeEvent(XGU_INPUT_TOUCH_BEGIN);
    begin.x = 50.0f;
    begin.y = 20.0f;
    ASSERT_EQ(xgu_view_send_input(view, &begin), XGU_OK);
    xgu_input_event end = makeEvent(XGU_INPUT_TOUCH_END);
    end.x = 50.0f;
    end.y = 20.0f;
    ASSERT_EQ(xgu_view_send_input(view, &end), XGU_OK);
    EXPECT_TRUE(logged("tapped")) << transcript();
}

TEST_F(InputTest, SetFocusFromTheHostFiresFocusEvents) {
    const xgu_view_id view = load(R"html(
      <button id="b" style="position:absolute;left:0;top:0;width:100px;height:40px">Go</button>
      <script>
        document.getElementById('b').addEventListener('focus', function () { console.log('focused'); });
        document.getElementById('b').addEventListener('blur', function () { console.log('blurred'); });
      </script>)html");

    ASSERT_EQ(xgu_view_set_focus(view, "b"), XGU_OK);
    EXPECT_TRUE(logged("focused"));
    ASSERT_EQ(xgu_view_set_focus(view, ""), XGU_OK);
    EXPECT_TRUE(logged("blurred"));
}

TEST_F(InputTest, RejectsMalformedEvents) {
    const xgu_view_id view = load("<div></div>");
    EXPECT_EQ(xgu_view_send_input(view, nullptr), XGU_ERR_INVALID_ARGUMENT);

    xgu_input_event tooSmall = makeEvent(XGU_INPUT_MOUSE_MOVE);
    tooSmall.struct_size = 4;
    EXPECT_EQ(xgu_view_send_input(view, &tooSmall), XGU_ERR_INVALID_ARGUMENT);

    xgu_input_event unknown = makeEvent(static_cast<xgu_input_type>(99));
    EXPECT_EQ(xgu_view_send_input(view, &unknown), XGU_ERR_INVALID_ARGUMENT);

    xgu_input_event fine = makeEvent(XGU_INPUT_MOUSE_MOVE);
    EXPECT_EQ(xgu_view_send_input(XGU_INVALID_VIEW, &fine), XGU_ERR_INVALID_VIEW);
}

// --- text editing end to end -------------------------------------------------

namespace {

// A focused single-line field, plus a listener that reports every edit.
constexpr const char* kFieldPage = R"html(
  <input id="field" style="position:absolute;left:0;top:0;width:150px;height:30px">
  <script>
    const field = document.getElementById('field');
    field.addEventListener('input', function (e) {
      console.log('input value=[' + field.value + '] type=' + e.inputType);
    });
    field.addEventListener('change', function () { console.log('change value=[' + field.value + ']'); });
  </script>)html";

} // namespace

TEST_F(InputTest, TypingIntoAFieldUpdatesTheValue) {
    const xgu_view_id view = load(kFieldPage);
    click(view, 50.0f, 15.0f);
    text(view, "abc");
    EXPECT_TRUE(logged("input value=[abc] type=insertText")) << transcript();
}

TEST_F(InputTest, BackspaceAndDeleteEditTheValue) {
    const xgu_view_id view = load(kFieldPage);
    click(view, 50.0f, 15.0f);
    text(view, "abcd");
    key(view, XGU_INPUT_KEY_DOWN, "Backspace", "Backspace");
    EXPECT_TRUE(logged("input value=[abc] type=deleteContentBackward")) << transcript();

    key(view, XGU_INPUT_KEY_DOWN, "ArrowLeft", "ArrowLeft");
    key(view, XGU_INPUT_KEY_DOWN, "Delete", "Delete");
    EXPECT_TRUE(logged("input value=[ab] type=deleteContentForward"));
}

TEST_F(InputTest, SelectAllThenTypingReplacesEverything) {
    const xgu_view_id view = load(kFieldPage);
    click(view, 50.0f, 15.0f);
    text(view, "old");

    xgu_input_event selectAll = makeEvent(XGU_INPUT_KEY_DOWN);
    selectAll.key = "a";
    selectAll.code = "KeyA";
    selectAll.modifiers = XGU_MOD_CTRL;
    ASSERT_EQ(xgu_view_send_input(view, &selectAll), XGU_OK);

    text(view, "new");
    EXPECT_TRUE(logged("input value=[new] type=insertText")) << transcript();
}

TEST_F(InputTest, ShiftArrowSelectsAndTypingReplacesTheSelection) {
    const xgu_view_id view = load(kFieldPage);
    click(view, 50.0f, 15.0f);
    text(view, "abcd");

    xgu_input_event home = makeEvent(XGU_INPUT_KEY_DOWN);
    home.key = "Home";
    home.code = "Home";
    ASSERT_EQ(xgu_view_send_input(view, &home), XGU_OK);

    xgu_input_event extend = makeEvent(XGU_INPUT_KEY_DOWN);
    extend.key = "ArrowRight";
    extend.code = "ArrowRight";
    extend.modifiers = XGU_MOD_SHIFT;
    ASSERT_EQ(xgu_view_send_input(view, &extend), XGU_OK);
    ASSERT_EQ(xgu_view_send_input(view, &extend), XGU_OK);

    text(view, "X");
    EXPECT_TRUE(logged("input value=[Xcd] type=insertText")) << transcript();
}

TEST_F(InputTest, ChangeFiresOnBlurAfterAnEdit) {
    const xgu_view_id view = load(kFieldPage);
    click(view, 50.0f, 15.0f);
    text(view, "typed");
    EXPECT_FALSE(logged("change value="));

    ASSERT_EQ(xgu_view_set_focus(view, ""), XGU_OK);
    EXPECT_TRUE(logged("change value=[typed]")) << transcript();
}

TEST_F(InputTest, EnterCommitsASingleLineField) {
    const xgu_view_id view = load(kFieldPage);
    click(view, 50.0f, 15.0f);
    text(view, "typed");
    key(view, XGU_INPUT_KEY_DOWN, "Enter", "Enter");
    EXPECT_TRUE(logged("change value=[typed]")) << transcript();
}

TEST_F(InputTest, EnterInsertsANewlineInATextarea) {
    const xgu_view_id view = load(R"html(
      <textarea id="area" style="position:absolute;left:0;top:0;width:150px;height:60px"></textarea>
      <script>
        const area = document.getElementById('area');
        area.addEventListener('input', function () { console.log('lines=' + area.value.split('\n').length); });
      </script>)html");

    click(view, 50.0f, 20.0f);
    text(view, "one");
    key(view, XGU_INPUT_KEY_DOWN, "Enter", "Enter");
    text(view, "two");
    EXPECT_TRUE(logged("lines=2")) << transcript();
}

TEST_F(InputTest, ScriptCanReadAndWriteTheValue) {
    const xgu_view_id view = load(R"html(
      <input id="field" value="start" style="position:absolute;left:0;top:0;width:150px;height:30px">
      <script>
        const field = document.getElementById('field');
        console.log('initial=[' + field.value + ']');
        field.value = 'set from script';
        console.log('after=[' + field.value + '] selectionStart=' + field.selectionStart);
      </script>)html");
    (void)view;
    EXPECT_TRUE(logged("initial=[start]"));
    EXPECT_TRUE(logged("after=[set from script] selectionStart=15")) << transcript();
}

TEST_F(InputTest, TypingReplacesTheEmojiThatAScriptSelected) {
    const xgu_view_id view = load(R"html(
      <input id="field">
      <script>
        const field = document.getElementById('field');
        field.focus();
        field.value = 'Я🎮z';
        console.log('end=' + field.selectionEnd);
        field.setSelectionRange(1, 3);
        console.log('selected=' + field.value.slice(field.selectionStart, field.selectionEnd));
        field.addEventListener('input', () => console.log('replaced=' + field.value));
      </script>)html");

    EXPECT_TRUE(logged("end=4")) << transcript();
    EXPECT_TRUE(logged("selected=🎮")) << transcript();
    text(view, "X");
    EXPECT_TRUE(logged("replaced=ЯXz")) << transcript();
}

TEST_F(InputTest, ScriptSelectionClampsCollapsesAndSurvivesFailedConversion) {
    load(R"html(
      <textarea id="area"></textarea>
      <script>
        const area = document.getElementById('area');
        area.value = 'a🎮b';
        const range = () => area.selectionStart + ',' + area.selectionEnd;
        const attempt = (name, change) => {
          area.setSelectionRange(1, 3);
          try { change(); } catch (error) { console.log(name + ' threw ' + range()); }
        };
        area.setSelectionRange(2, 99);
        console.log('clamped=' + range());
        area.setSelectionRange(0, -1);
        console.log('unsigned=' + range());
        area.setSelectionRange(99, 1);
        console.log('collapsed=' + range());
        attempt('start', () => area.setSelectionRange(Symbol(), 4));
        attempt('end', () => area.setSelectionRange(0, Symbol()));
        attempt('selectionStart', () => { area.selectionStart = Symbol(); });
        attempt('selectionEnd', () => { area.selectionEnd = Symbol(); });
        area.setSelectionRange(1, 3);
        area.selectionEnd = -1;
        console.log('setter=' + range());
      </script>)html");

    EXPECT_TRUE(logged("clamped=1,4")) << transcript();
    EXPECT_TRUE(logged("unsigned=0,4")) << transcript();
    EXPECT_TRUE(logged("collapsed=1,1")) << transcript();
    EXPECT_TRUE(logged("start threw 1,3")) << transcript();
    EXPECT_TRUE(logged("end threw 1,3")) << transcript();
    EXPECT_TRUE(logged("selectionStart threw 1,3")) << transcript();
    EXPECT_TRUE(logged("selectionEnd threw 1,3")) << transcript();
    EXPECT_TRUE(logged("setter=1,4")) << transcript();
}

TEST_F(InputTest, ScriptCanMoveFocusAndReadActiveElement) {
    const xgu_view_id view = load(R"html(
      <input id="field" style="position:absolute;left:0;top:0;width:150px;height:30px">
      <script>
        const field = document.getElementById('field');
        field.addEventListener('focus', function () {
          console.log('active=' + document.activeElement.id);
        });
        field.focus();
        console.log('afterFocus=' + document.activeElement.id);
        field.blur();
        console.log('afterBlur=' + document.activeElement.tagName);
      </script>)html");
    (void)view;
    EXPECT_TRUE(logged("active=field")) << transcript();
    EXPECT_TRUE(logged("afterFocus=field"));
    EXPECT_TRUE(logged("afterBlur=BODY")) << "focus falls back to the body";
}

TEST_F(InputTest, DisabledFieldsDoNotTakeFocus) {
    const xgu_view_id view = load(R"html(
      <input id="field" disabled style="position:absolute;left:0;top:0;width:150px;height:30px">
      <script>
        document.getElementById('field').addEventListener('focus', function () { console.log('focused'); });
      </script>)html");

    click(view, 50.0f, 15.0f);
    EXPECT_FALSE(logged("focused"));
}

TEST_F(InputTest, TypedTextIsPainted) {
    const xgu_view_id view = load(R"html(
      <input id="field" style="position:absolute;left:0;top:0;width:150px;height:30px;
                               background:#ffffff;color:#000000;border:0">)html");

    click(view, 50.0f, 15.0f);
    text(view, "WWWW");

    const void* pixels = nullptr;
    uint32_t size = 0, w = 0, h = 0;
    ASSERT_TRUE(xgu_view_acquire_pixels(view, &pixels, &size, &w, &h, nullptr)) << "typing should repaint";
    const auto* bytes = static_cast<const uint8_t*>(pixels);
    // Count dark pixels inside the field: the glyphs and the caret.
    uint32_t dark = 0;
    for (uint32_t y = 0; y < 30; ++y) {
        for (uint32_t x = 0; x < 150; ++x) {
            const size_t offset = (static_cast<size_t>(h - 1 - y) * w + x) * 4;
            if (bytes[offset] < 128 && bytes[offset + 3] > 200) {
                ++dark;
            }
        }
    }
    xgu_view_release_pixels(view);
    EXPECT_GT(dark, 20u) << "the value is rendered inside the field";
}

// --- the mouse outside the view ------------------------------------------------

namespace {

constexpr const char* kDragPage = R"html(
  <div id="box" style="position:absolute;left:0;top:0;width:100px;height:100px"></div>
  <script>
    for (const type of ['mousemove', 'mouseup', 'click']) {
      document.addEventListener(type, function (e) {
        console.log(type + ' at ' + e.clientX + ' on ' + (e.target.id || e.target.tagName));
      });
    }
    document.getElementById('box').addEventListener('mousedown', function () {
      console.log('active=' + this.matches(':active'));
    });
  </script>)html";

} // namespace

TEST_F(InputTest, AHeldButtonKeepsTheMouseOutsideTheView) {
    const xgu_view_id view = load(kDragPage);
    mouseDown(view, 50.0f, 50.0f);
    drag(view, -30.0f, 50.0f);
    EXPECT_TRUE(logged("mousemove at -30 on HTML")) << transcript();
    mouseUp(view, -40.0f, 50.0f);
    EXPECT_TRUE(logged("mouseup at -40 on HTML")) << transcript();
    EXPECT_FALSE(logged("click at")) << "nothing was under the release";

    drag(view, -50.0f, 50.0f);
    EXPECT_FALSE(logged("mousemove at -50")) << "the capture ended with the release";
    run(view, "console.log('still active=' + document.getElementById('box').matches(':active'));");
    EXPECT_TRUE(logged("still active=false"));
}

TEST_F(InputTest, AReleaseTheHostDidNotSeeEndsThePress) {
    const xgu_view_id view = load(kDragPage);
    mouseDown(view, 50.0f, 50.0f);
    mouseMove(view, 60.0f, 50.0f); // no button is down any more
    run(view, "console.log('still active=' + document.getElementById('box').matches(':active'));");
    EXPECT_TRUE(logged("still active=false")) << transcript();
    mouseUp(view, 60.0f, 50.0f);
    EXPECT_FALSE(logged("click at")) << transcript();
}

// --- keys and the text they type -------------------------------------------------

namespace {

// Refuses digits, like a field for a name would.
constexpr const char* kNoDigitsPage = R"html(
  <input id="field" style="position:absolute;left:0;top:0;width:150px;height:30px">
  <script>
    const field = document.getElementById('field');
    field.addEventListener('keydown', function (e) { if (e.key >= '0' && e.key <= '9') { e.preventDefault(); } });
    function show() { console.log('value=[' + field.value + ']'); }
  </script>)html";

} // namespace

TEST_F(InputTest, ACancelledKeyDoesNotTypeItsCharacter) {
    const xgu_view_id view = load(kNoDigitsPage);
    click(view, 50.0f, 15.0f);
    press(view, "1", "Digit1");
    text(view, "1");
    press(view, "a", "KeyA");
    text(view, "a");
    run(view, "show();");
    EXPECT_TRUE(logged("value=[a]")) << transcript();
}

TEST_F(InputTest, OnlyTheCancelledKeyOfAFrameIsLeftOut) {
    const xgu_view_id view = load(kNoDigitsPage);
    click(view, 50.0f, 15.0f);
    press(view, "a", "KeyA");
    press(view, "1", "Digit1");
    press(view, "b", "KeyB");
    text(view, "a1b");
    run(view, "show();");
    EXPECT_TRUE(logged("value=[ab]")) << transcript();
}

TEST_F(InputTest, ACancelledKeyDoesNotSwallowLaterText) {
    const xgu_view_id view = load(kNoDigitsPage);
    click(view, 50.0f, 15.0f);
    press(view, "1", "Digit1"); // its text never arrives
    text(view, "1", 1.0);       // pasted by the host, much later
    run(view, "show();");
    EXPECT_TRUE(logged("value=[1]")) << transcript();
}

TEST_F(InputTest, AHeldCancelledKeyTypesNothingWhenItRepeats) {
    const xgu_view_id view = load(kNoDigitsPage);
    click(view, 50.0f, 15.0f);
    key(view, XGU_INPUT_KEY_DOWN, "1", "Digit1");
    text(view, "1");
    text(view, "11", 0.6);
    run(view, "show();");
    EXPECT_TRUE(logged("value=[]")) << transcript();
}

TEST_F(InputTest, TextGoesNowhereWithoutATextField) {
    const xgu_view_id view = load(R"html(
      <button id="b" style="position:absolute;left:0;top:0;width:100px;height:40px">Go</button>
      <script>
        document.addEventListener('beforeinput', function () { console.log('heard before'); });
        document.addEventListener('input', function () { console.log('heard after'); });
      </script>)html");
    click(view, 50.0f, 20.0f);
    text(view, "x");
    EXPECT_FALSE(logged("heard")) << transcript();
}

TEST_F(InputTest, CtrlMovesAndDeletesByWord) {
    const xgu_view_id view = load(kFieldPage);
    click(view, 50.0f, 15.0f);
    text(view, "one two");
    press(view, "ArrowLeft", "ArrowLeft", XGU_MOD_CTRL);
    text(view, "x");
    EXPECT_TRUE(logged("value=[one xtwo]")) << transcript();
    press(view, "Backspace", "Backspace", XGU_MOD_CTRL);
    EXPECT_TRUE(logged("value=[one two] type=deleteWordBackward")) << transcript();
}

TEST_F(InputTest, ADoubleClickSelectsTheWord) {
    const xgu_view_id view = load(R"html(
      <input id="field" value="wwwwwwwwwwww iii"
             style="position:absolute;left:0;top:0;width:190px;height:30px;font-size:12px">)html");
    click(view, 20.0f, 15.0f, 1.0);
    click(view, 20.0f, 15.0f, 1.2);
    run(view, "const f = document.getElementById('field');"
              "console.log('selected ' + f.selectionStart + '-' + f.selectionEnd);");
    EXPECT_TRUE(logged("selected 0-12")) << transcript();
}

TEST_F(InputTest, TheTextScrollsAlongWithTheCaret) {
    const xgu_view_id view = load(R"html(
      <input id="line" style="position:absolute;left:0;top:0;width:80px;height:30px">
      <textarea id="area" style="position:absolute;left:0;top:50px;width:100px;height:40px;font-size:16px"></textarea>
      <script>
        function show(id) {
          const e = document.getElementById(id);
          // All of it can be reached, and the caret at the end is in sight.
          const end = e.scrollLeft + e.clientWidth >= e.scrollWidth - 1;
          console.log(id + ' x=' + (e.scrollLeft > 100 && end) + ' y=' + (e.scrollTop > 10));
        }
      </script>)html");
    click(view, 40.0f, 15.0f);
    text(view, "a name much longer than the field is wide");
    run(view, "show('line');");
    EXPECT_TRUE(logged("line x=true y=false")) << transcript();
    press(view, "Home", "Home");
    run(view, "show('line');");
    EXPECT_TRUE(logged("line x=false y=false")) << transcript();

    click(view, 50.0f, 70.0f, 5.0);
    for (int i = 0; i < 6; ++i) {
        press(view, "Enter", "Enter");
    }
    run(view, "show('area');");
    EXPECT_TRUE(logged("area x=false y=true")) << transcript();
}

// --- clicks on inline elements and controls -----------------------------------------

TEST_F(InputTest, AnInlineElementIsTheTargetOfItsText) {
    const xgu_view_id view = load(R"html(
      <p style="position:absolute;left:0;top:0;margin:0;width:200px;font-size:20px;line-height:30px"><a id="link">WWWW</a> and</p>
      <script>
        const link = document.getElementById('link');
        link.addEventListener('click', function (e) { console.log('clicked ' + e.target.id); });
        link.addEventListener('mouseenter', function () { console.log('entered'); });
        const r = link.getBoundingClientRect();
        console.log('measured=' + (r.width > 20 && r.width < 150 && r.height > 0));
      </script>)html");
    EXPECT_TRUE(logged("measured=true")) << transcript();
    mouseMove(view, 15.0f, 15.0f);
    EXPECT_TRUE(logged("entered")) << transcript();
    click(view, 15.0f, 15.0f);
    EXPECT_TRUE(logged("clicked link")) << transcript();
}

TEST_F(InputTest, ACheckboxIsSwitchedByAClickAndReportsIt) {
    const xgu_view_id view = load(R"html(
      <input id="box" type="checkbox" style="position:absolute;left:0;top:0;width:20px;height:20px">
      <script>
        const box = document.getElementById('box');
        box.addEventListener('click', function () { console.log('click ' + box.checked); });
        box.addEventListener('input', function () { console.log('input ' + box.checked); });
        box.addEventListener('change', function () { console.log('change ' + box.checked); });
      </script>)html");
    click(view, 10.0f, 10.0f, 1.0);
    EXPECT_TRUE(logged("click true")) << transcript();
    EXPECT_TRUE(logged("input true"));
    EXPECT_TRUE(logged("change true"));
    click(view, 10.0f, 10.0f, 9.0);
    EXPECT_TRUE(logged("change false")) << transcript();

    run(view, "box.addEventListener('click', function (e) { e.preventDefault(); }, { once: true });");
    click(view, 10.0f, 10.0f, 19.0);
    run(view, "console.log('prevented ' + box.checked);");
    EXPECT_TRUE(logged("prevented false")) << "a prevented click switches it back: " << transcript();
}

TEST_F(InputTest, RadioButtonsWithTheSameNameExcludeEachOther) {
    const xgu_view_id view = load(R"html(
      <input id="a" name="mode" type="radio" checked style="position:absolute;left:0;top:0;width:20px;height:20px">
      <input id="b" name="mode" type="radio" style="position:absolute;left:50px;top:0;width:20px;height:20px">
      <script>
        const state = () => document.getElementById('a').checked + '/' + document.getElementById('b').checked;
        document.addEventListener('change', function (e) { console.log('change on ' + e.target.id + ' ' + state()); });
      </script>)html");
    click(view, 60.0f, 10.0f);
    EXPECT_TRUE(logged("change on b false/true")) << transcript();
}

TEST_F(InputTest, ALabelPassesTheClickOn) {
    const xgu_view_id view = load(R"html(
      <label for="box" style="position:absolute;left:0;top:0;width:100px;height:40px">Sound</label>
      <input id="box" type="checkbox" style="position:absolute;left:150px;top:0;width:20px;height:20px">
      <label style="position:absolute;left:0;top:50px;width:100px;height:40px">Name
        <input id="name" style="position:absolute;left:60px;top:0;width:30px;height:20px"></label>
      <script>
        const box = document.getElementById('box');
        box.addEventListener('change', function () { console.log('box ' + box.checked); });
        document.getElementById('name').addEventListener('focus', function () { console.log('name focused'); });
      </script>)html");
    click(view, 50.0f, 35.0f, 1.0);
    EXPECT_TRUE(logged("box true")) << transcript();
    click(view, 5.0f, 85.0f, 9.0);
    EXPECT_TRUE(logged("name focused")) << transcript();
}

TEST_F(InputTest, ADisabledButtonIsNotClicked) {
    const xgu_view_id view = load(R"html(
      <button id="b" disabled style="position:absolute;left:0;top:0;width:100px;height:40px">Go</button>
      <script>
        document.addEventListener('click', function () { console.log('clicked'); });
        document.getElementById('b').click();
      </script>)html");
    click(view, 50.0f, 20.0f);
    EXPECT_FALSE(logged("clicked")) << transcript();
}

// --- the keyboard without a mouse -----------------------------------------------------

TEST_F(InputTest, EnterAndSpacePressTheFocusedButton) {
    const xgu_view_id view = load(R"html(
      <button id="b" style="position:absolute;left:0;top:0;width:100px;height:40px">Go</button>
      <script>
        let clicks = 0;
        document.getElementById('b').addEventListener('click', function () { console.log('click ' + ++clicks); });
      </script>)html");
    ASSERT_EQ(xgu_view_set_focus(view, "b"), XGU_OK);
    key(view, XGU_INPUT_KEY_DOWN, "Enter", "Enter");
    EXPECT_TRUE(logged("click 1")) << transcript();
    key(view, XGU_INPUT_KEY_UP, "Enter", "Enter");
    key(view, XGU_INPUT_KEY_DOWN, " ", "Space");
    EXPECT_FALSE(logged("click 2")) << "space clicks when it is released";
    key(view, XGU_INPUT_KEY_UP, " ", "Space");
    EXPECT_TRUE(logged("click 2")) << transcript();
}

// A gamepad has one button for all of them, and the host cannot see which it is on.
TEST_F(InputTest, EnterThatComesFromNoKeyAlsoChecks) {
    const xgu_view_id view = load(R"html(
      <input type="checkbox" id="box"><input type="radio" id="radio"><button id="b">Go</button>
      <script>
        const $ = id => document.getElementById(id);
        $('b').addEventListener('click', () => { console.log('button'); });
        const state = label => console.log(label + '=' + $('box').checked + $('radio').checked);
      </script>)html");
    const auto pressOn = [&](const char* id, const char* code) {
        ASSERT_EQ(xgu_view_set_focus(view, id), XGU_OK);
        press(view, "Enter", code);
    };
    pressOn("box", "Enter");
    pressOn("radio", "NumpadEnter");
    run(view, "state('keyboard');");
    EXPECT_TRUE(logged("keyboard=falsefalse")) << "as in a browser" << transcript();
    pressOn("box", nullptr);
    pressOn("radio", nullptr);
    pressOn("b", nullptr);
    run(view, "state('gamepad');");
    EXPECT_TRUE(logged("gamepad=truetrue")) << transcript();
    EXPECT_TRUE(logged("button")) << transcript();
    pressOn("box", nullptr);
    run(view, "state('again');");
    EXPECT_TRUE(logged("again=falsetrue")) << transcript();
}

TEST_F(InputTest, TabWalksThroughTheFocusableElements) {
    const xgu_view_id view = load(R"html(
      <button id="second">2</button>
      <button id="off" disabled>-</button>
      <button id="hidden" style="display:none">-</button>
      <button id="skipped" tabindex="-1">-</button>
      <div id="third" tabindex="0">3</div>
      <button id="first" tabindex="5">1</button>
      <script>
        document.addEventListener('focusin', function (e) { order.push(e.target.id); });
        const order = [];
      </script>)html");
    for (int i = 0; i < 4; ++i) {
        press(view, "Tab", "Tab");
    }
    press(view, "Tab", "Tab", XGU_MOD_SHIFT);
    run(view, "console.log('order=' + order.join());");
    EXPECT_TRUE(logged("order=first,second,third,first,third")) << transcript();
}

// As browsers do: a key shows where the focus is, a click does not, except in a
// text field, and a script focuses the way the last input did.
TEST_F(InputTest, FocusVisibleFollowsTheKeyboard) {
    const xgu_view_id view = load(R"html(
      <style>:focus-visible { outline: 2px solid #ff0000 }</style>
      <button id="a" style="position:absolute;left:0;top:0;width:50px;height:20px">a</button>
      <button id="b" style="position:absolute;left:0;top:30px;width:50px;height:20px">b</button>
      <input id="t" style="position:absolute;left:0;top:60px;width:50px;height:20px">
      <script>
        function seen(label) {
          const focused = document.activeElement;
          console.log(label + '=' + focused.id + ':' + focused.matches(':focus-visible') + ' ' +
                      getComputedStyle(focused).outlineStyle + ' all=' + document.querySelectorAll(':focus-visible').length);
        }
      </script>)html");
    run(view, "document.getElementById('a').focus(); seen('script');");
    click(view, 10, 40);
    run(view, "seen('click');");
    press(view, "Tab", "Tab");
    run(view, "seen('tab');");
    click(view, 10, 10);
    run(view, "seen('click again');");
    press(view, "Shift", "ShiftLeft");
    run(view, "seen('shift');");
    press(view, "ArrowDown", "ArrowDown");
    run(view, "seen('key');");
    click(view, 10, 40);
    run(view, "document.getElementById('a').focus(); seen('script after a click');");
    click(view, 10, 70);
    run(view, "seen('text field');");
    click(view, 10, 10);
    ASSERT_EQ(xgu_view_set_focus(view, "b"), XGU_OK);
    run(view, "seen('the game');");
    click(view, 10, 40);
    ASSERT_EQ(xgu_view_set_focus(view, "b"), XGU_OK);
    run(view, "seen('the game again');");
    EXPECT_TRUE(logged("script=a:true solid all=1")) << "before any input" << transcript();
    EXPECT_TRUE(logged("click=b:false none all=0"));
    EXPECT_TRUE(logged("tab=t:true solid all=1"));
    EXPECT_TRUE(logged("click again=a:false none all=0"));
    EXPECT_TRUE(logged("shift=a:false none all=0")) << "a modifier alone moves no focus";
    EXPECT_TRUE(logged("key=a:true solid all=1")) << "a key shows the focus that a click gave";
    EXPECT_TRUE(logged("script after a click=a:false none all=0"));
    EXPECT_TRUE(logged("text field=t:true solid all=1"));
    EXPECT_TRUE(logged("the game=b:true solid all=1")) << "a gamepad moves the focus through the host";
    EXPECT_TRUE(logged("the game again=b:true solid all=1")) << "also onto what a click focused";
}

TEST_F(InputTest, TheRightButtonOpensTheContextMenu) {
    const xgu_view_id view = load(R"html(
      <div id="box" style="position:absolute;left:0;top:0;width:100px;height:100px"></div>
      <script>
        document.addEventListener('contextmenu', function (e) { console.log('menu on ' + e.target.id + ' ' + e.button); });
        document.addEventListener('click', function () { console.log('clicked'); });
      </script>)html");
    xgu_input_event event = makeEvent(XGU_INPUT_MOUSE_DOWN);
    event.x = event.y = 50.0f;
    event.button = XGU_BUTTON_RIGHT;
    ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    event.type = XGU_INPUT_MOUSE_UP;
    ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    EXPECT_TRUE(logged("menu on box 2")) << transcript();
    EXPECT_FALSE(logged("clicked"));
}

// --- what is under the pointer ----------------------------------------------------------

TEST_F(InputTest, AClickSeesWhatAScriptHasJustMoved) {
    const xgu_view_id view = load(R"html(
      <div id="box" style="position:absolute;left:0;top:0;width:50px;height:50px"></div>
      <script>
        const box = document.getElementById('box');
        document.addEventListener('mousedown', function () { box.style.left = '100px'; });
        document.addEventListener('mouseup', function (e) { console.log('up on ' + (e.target.id || 'page')); });
      </script>)html");
    mouseDown(view, 120.0f, 20.0f);
    mouseUp(view, 120.0f, 20.0f);
    EXPECT_TRUE(logged("up on box")) << transcript();
}

TEST_F(InputTest, HoverFollowsWhatTheWheelScrollsUnderThePointer) {
    const xgu_view_id view = load(R"html(
      <div style="position:absolute;left:0;top:0;width:100px;height:100px;overflow-y:scroll">
        <div id="a" style="height:100px"></div><div id="b" style="height:100px"></div>
      </div>
      <script>
        document.getElementById('b').addEventListener('mouseenter', function () { console.log('over b'); });
      </script>)html");
    mouseMove(view, 50.0f, 50.0f);
    xgu_input_event event = makeEvent(XGU_INPUT_WHEEL);
    event.x = event.y = 50.0f;
    event.delta_y = 100.0f;
    ASSERT_EQ(xgu_view_send_input(view, &event), XGU_OK);
    EXPECT_TRUE(logged("over b")) << transcript();
}

TEST_F(InputTest, HoverFollowsWhatMovesUnderARestingPointer) {
    const xgu_view_id view = load(R"html(
      <div id="box" style="position:absolute;left:100px;top:0;width:50px;height:50px"></div>
      <script>
        document.getElementById('box').addEventListener('mouseenter', function () { console.log('entered'); });
      </script>)html");
    mouseMove(view, 20.0f, 20.0f);
    EXPECT_FALSE(logged("entered"));
    run(view, "document.getElementById('box').style.left = '0px';");
    xgu_tick(0.1);
    EXPECT_TRUE(logged("entered")) << transcript();
}

// --- fields that can not be edited, and groups ------------------------------------------

TEST_F(InputTest, AReadOnlyFieldCanBeSelectedButNotChanged) {
    const xgu_view_id view = load(R"html(
      <input id="field" readonly value="abc" style="position:absolute;left:0;top:0;width:100px;height:20px">
      <script>const field = document.getElementById('field');
        const say = () => console.log('[' + field.value + ' ' + field.selectionStart + '-' + field.selectionEnd + ']');
      </script>)html");
    click(view, 50.0f, 10.0f);
    press(view, "Home", "Home");
    press(view, "ArrowRight", "ArrowRight", XGU_MOD_SHIFT);
    press(view, "Delete", "Delete");
    text(view, "x");
    run(view, "say()");
    EXPECT_TRUE(logged("[abc 0-1]")) << transcript();
    press(view, "a", "KeyA", XGU_MOD_CTRL);
    press(view, "Backspace", "Backspace");
    run(view, "say()");
    EXPECT_TRUE(logged("[abc 0-3]")) << transcript();
    EXPECT_FALSE(xgu_view_is_text_input_focused(view)) << "the game need not open a keyboard for it";
}

TEST_F(InputTest, ArrowsMoveWithinAGroupOfRadioButtons) {
    const xgu_view_id view = load(R"html(
      <input type="radio" name="g" id="a"><input type="radio" name="g" id="b" disabled>
      <input type="radio" name="other" id="x"><input type="radio" name="g" id="c">
      <script>
        for (const radio of document.querySelectorAll('input')) {
          radio.addEventListener('change', () => console.log('[changed ' + radio.id + ']'));
        }
        const say = () => console.log('[now ' + document.activeElement.id + ' '
                                      + document.querySelector('input[checked]').id + ']');
        document.getElementById('a').focus();
      </script>)html");
    press(view, "ArrowDown", "ArrowDown");
    run(view, "say()");
    EXPECT_TRUE(logged("[changed c]")) << transcript();
    EXPECT_TRUE(logged("[now c c]")) << transcript();
    press(view, "ArrowRight", "ArrowRight");
    run(view, "say()");
    EXPECT_TRUE(logged("[now a a]")) << "around the end: " << transcript();
    press(view, "ArrowLeft", "ArrowLeft");
    press(view, "ArrowUp", "ArrowUp");
    EXPECT_FALSE(logged("changed x"));
}

TEST_F(InputTest, ClicksOfTwoButtonsAreNoDoubleClick) {
    const xgu_view_id view = load(R"html(
      <div style="width:100px;height:100px" ondblclick="console.log('double')"></div>)html");
    xgu_input_event right = makeEvent(XGU_INPUT_MOUSE_DOWN);
    right.x = right.y = 20.0f;
    right.button = XGU_BUTTON_RIGHT;
    right.buttons = XGU_BUTTONS_RIGHT;
    right.time = 1.0;
    ASSERT_EQ(xgu_view_send_input(view, &right), XGU_OK);
    right.type = XGU_INPUT_MOUSE_UP;
    right.buttons = 0;
    ASSERT_EQ(xgu_view_send_input(view, &right), XGU_OK);
    click(view, 20.0f, 20.0f, 1.1);
    EXPECT_FALSE(logged("double")) << transcript();
    click(view, 20.0f, 20.0f, 1.2);
    EXPECT_TRUE(logged("double")) << transcript();
}

TEST_F(InputTest, ThePointerFindsWhatZIndexPutsOnTop) {
    load(R"html(<style>
        .card { position: relative; width: 100px; height: 40px }
        .tip { position: absolute; left: 10px; top: 20px; width: 40px; height: 40px; z-index: 5 }
      </style><div class="card"><div class="tip" id="tip"></div></div><div class="card" id="next"></div>
      <div id="list" style="width:100px;height:40px;overflow:auto"><div style="position:relative;height:200px">
        <div id="deep" style="position:absolute;z-index:3;top:30px;width:50px;height:60px"></div></div></div>
      <script>
        document.getElementById('list').scrollTop = 20;
        const at = (x, y) => document.elementFromPoint(x, y).id || document.elementFromPoint(x, y).tagName;
        console.log('tip:', at(20, 50), 'next:', at(80, 50), 'deep:', at(20, 95), 'above:', at(20, 85) !== 'deep',
                    'below:', at(20, 125));
      </script>)html");
    EXPECT_TRUE(logged("tip: tip next: next deep: deep above: true below: BODY")) << transcript();
}

TEST_F(InputTest, WhatIsPositionedInALineLiesOverWhatComesBeforeItThere) {
    // The menu is over the first button and under the second one, all in one line; the
    // last one is in front of a text that has no such box before it.
    load(R"html(<style>
        body { margin: 0; font-size: 0 }
        .button { display: inline-block; position: relative; width: 60px; height: 30px }
        .menu { position: absolute; left: 40px; top: 10px; width: 40px; height: 40px }
      </style><div id="front" class="menu"></div>a<span class="button" id="one"></span><b><div class="menu" id="menu"></div></b
      ><span class="button" id="two"></span>
      <script>
        const at = (x, y) => document.elementFromPoint(x, y).id;
        console.log('one:', at(20, 20), 'over one:', at(50, 20), 'over the menu:', at(70, 20), 'below:', at(70, 40));
        document.getElementById('menu').remove();
        console.log('then:', at(50, 20), at(70, 20), at(70, 40));
      </script>)html");
    EXPECT_TRUE(logged("one: one over one: menu over the menu: two below: menu")) << transcript();
    EXPECT_TRUE(logged("then: one two front")) << transcript();
}

TEST_F(InputTest, AnInlineElementIsFoundWhereItIsPainted) {
    load(R"html(<style>
        body { font-size: 20px; line-height: 30px }
        u { display: inline-block; width: 40px; height: 10px; pointer-events: none }
        #cover { position: absolute; left: 0; top: 0; width: 40px; height: 30px }
      </style><div id="line"><span id="a"><u></u></span><span id="b"><u></u>&nbsp;<i id="dot"></i></span></div><div id="cover"></div>
      <script>
        const by = (id) => document.getElementById(id);
        const at = (x, y) => document.elementFromPoint(x, y).id || document.elementFromPoint(x, y).tagName;
        console.log('text:', at(20, 15), at(60, 15));
        by('a').style.cssText = 'position: relative; z-index: 1';
        console.log('over:', at(20, 15));
        by('a').style.cssText = 'position: relative; z-index: 1; left: 100px; top: 40px';
        console.log('moved:', at(20, 15), at(120, 55));
        by('a').style.pointerEvents = 'none';
        console.log('through:', at(120, 55));
        by('b').style.position = 'relative';
        by('dot').style.cssText = 'position: absolute; right: -10px; top: 0; width: 20px; height: 10px';
        const right = by('b').getBoundingClientRect().right;
        console.log('inside:', at(right - 5, 8), at(right + 5, 8), at(60, 15));
        by('b').style.cssText = 'opacity: 0.5; clip-path: inset(0 20px 0 0)';
        console.log('clipped:', at(50, 15), at(right - 10, 15));
      </script>)html");
    EXPECT_TRUE(logged("text: cover b")) << transcript();
    EXPECT_TRUE(logged("over: a")) << transcript();
    EXPECT_TRUE(logged("moved: cover a")) << transcript();
    EXPECT_TRUE(logged("through: BODY")) << transcript();
    EXPECT_TRUE(logged("inside: dot dot b")) << transcript();
    EXPECT_TRUE(logged("clipped: b line")) << transcript();
}
