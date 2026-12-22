// Moving the focus up, down, left and right: window.navigate(), `navbeforefocus` and
// xgu_view_navigate().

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

class SpatialNavigationTest : public ::testing::Test {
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

    // A 200x200 view without margins. walk('down', 'left') in a script takes the steps
    // and names the element with the focus after each, "-" for none.
    void load(const std::string& html) {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 200;
        desc.height = 200;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "navigation-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
        const std::string page = R"html(<style>
              html, body { margin: 0; width: 100%; height: 100% }
              button { display: block; margin: 0; padding: 0; border: 0; width: 60px; height: 30px }
            </style><script>
              const $ = id => document.getElementById(id);
              const at = () => document.activeElement && document.activeElement.id || '-';
              const walk = (...steps) => steps.map(step => (navigate(step), at())).join(' ');
            </script>)html" + html;
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
    }

    // The value of a JavaScript expression, as text.
    std::string eval(const std::string& expression) {
        static int counter = 0;
        const std::string mark = "result" + std::to_string(++counter) + ":";
        EXPECT_EQ(xgu_view_execute_js(view_, ("console.log('" + mark + "' + (" + expression + "))").c_str(), nullptr),
                  XGU_OK);
        std::lock_guard lock(g_logMutex);
        for (const std::string& line : g_logs) {
            if (const size_t found = line.find(mark); found != std::string::npos) {
                return line.substr(found + mark.size());
            }
        }
        return g_logs.empty() ? "nothing" : "nothing; the last line is: " + g_logs.back();
    }

    void click(float x, float y) {
        xgu_input_event event{};
        event.struct_size = sizeof(event);
        event.type = XGU_INPUT_MOUSE_DOWN;
        event.x = x;
        event.y = y;
        event.button = XGU_BUTTON_LEFT;
        event.buttons = XGU_BUTTONS_LEFT;
        ASSERT_EQ(xgu_view_send_input(view_, &event), XGU_OK);
        event.type = XGU_INPUT_MOUSE_UP;
        event.buttons = 0;
        ASSERT_EQ(xgu_view_send_input(view_, &event), XGU_OK);
    }

    // The names of the messages that say nothing was found, and "?" for any other.
    std::string leftTo() {
        std::string names;
        xgu_message message{};
        message.struct_size = sizeof(message);
        while (xgu_view_poll_message(view_, &message)) {
            const bool expected = message.kind == XGU_MSG_NAVIGATE_OUT && message.id == 0 && !message.json;
            names += (names.empty() ? "" : " ") + std::string(expected ? message.name : "?");
        }
        return names;
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
};

constexpr const char* kGrid = R"html(
  <div style="display:grid; grid-template-columns:repeat(3,60px); gap:10px">
    <button id="a"></button><button id="b"></button><button id="c"></button>
    <button id="d"></button><button id="e"></button><button id="f"></button>
    <button id="g"></button><button id="h"></button><button id="i"></button>
  </div>)html";

} // namespace

TEST_F(SpatialNavigationTest, StepsThroughAGrid) {
    load(kGrid);
    eval("$('e').focus()");
    EXPECT_EQ(eval("walk('right', 'up', 'left', 'left', 'down', 'down', 'right')"), "f c b a d g h");
    EXPECT_EQ(eval("walk('down', 'right', 'right', 'down')"), "h i i i") << "nothing beyond the edge";
}

// The player has to see where they are before they go anywhere.
TEST_F(SpatialNavigationTest, TheFirstStepShowsTheFirstElement) {
    load(kGrid);
    EXPECT_EQ(eval("walk('down', 'down')"), "a d");
}

TEST_F(SpatialNavigationTest, PrefersWhatIsInLine) {
    load(R"html(
      <button id="from" style="position:absolute; left:0; top:80px"></button>
      <button id="near" style="position:absolute; left:70px; top:40px"></button>
      <button id="inline" style="position:absolute; left:130px; top:80px"></button>)html");
    eval("$('from').focus()");
    EXPECT_EQ(eval("walk('right')"), "inline");
    EXPECT_EQ(eval("walk('left', 'up', 'right')"), "from near inline");
}

TEST_F(SpatialNavigationTest, WalksThroughAListThatScrollsAndOutOfIt) {
    load(R"html(
      <button id="top"></button>
      <div id="list" style="overflow-y:auto; height:70px">
        <button id="l1"></button><button id="l2"></button><button id="l3"></button><button id="l4"></button>
      </div>
      <button id="below"></button>)html");
    eval("$('top').focus()");
    EXPECT_EQ(eval("walk('down', 'down')"), "l1 l2");
    EXPECT_EQ(eval("$('list').scrollTop"), "0");
    EXPECT_EQ(eval("walk('down') + ' ' + $('list').scrollTop"), "l3 20") << "the next one is scrolled into view";
    EXPECT_EQ(eval("walk('down', 'down') + ' ' + $('list').scrollTop"), "l4 below 50");
    EXPECT_EQ(eval("walk('up', 'up', 'up', 'up', 'up') + ' ' + $('list').scrollTop"), "l4 l3 l2 l1 top 0");
}

// A button at the end of a long text is not jumped to: the text would never be read.
TEST_F(SpatialNavigationTest, ScrollsThroughTextFirst) {
    load(R"html(
      <div id="box" style="overflow-y:auto; height:100px">
        <button id="first"></button><div style="height:200px"></div><button id="last"></button>
      </div>)html");
    eval("$('first').focus()");
    EXPECT_EQ(eval("walk('down') + ' ' + $('box').scrollTop"), "first 50");
    EXPECT_EQ(eval("walk('down') + ' ' + $('box').scrollTop"), "first 100");
    EXPECT_EQ(eval("walk('down') + ' ' + $('box').scrollTop"), "last 160");
    EXPECT_EQ(eval("walk('up') + ' ' + $('box').scrollTop"), "last 110");
}

TEST_F(SpatialNavigationTest, APanelOfTextWithTheFocusScrolls) {
    load(R"html(
      <div id="text" tabindex="0" style="overflow-y:auto; height:100px"><div style="height:180px"></div></div>
      <button id="ok"></button>)html");
    eval("window.scrolls = 0, $('text').onscroll = () => ++scrolls, $('text').focus()");
    EXPECT_EQ(eval("walk('down', 'down', 'down')"), "text text ok");
    EXPECT_EQ(eval("$('text').scrollTop + ' ' + scrolls"), "80 2");
}

TEST_F(SpatialNavigationTest, TextScrollsWithoutAnythingToFocus) {
    load(R"html(<div id="text" style="overflow-y:auto; height:200px"><div style="height:500px"></div></div>)html");
    EXPECT_EQ(eval("walk('down') + ' ' + $('text').scrollTop"), "- 100");
    EXPECT_EQ(eval("walk('up') + ' ' + $('text').scrollTop"), "- 0");
}

// The wheel has moved the list on. The step begins at what the player sees.
TEST_F(SpatialNavigationTest, GoesOnFromWhatIsInSight) {
    load(R"html(
      <div id="list" style="overflow-y:auto; height:70px">
        <button id="l1"></button><button id="l2"></button><button id="l3"></button><button id="l4"></button>
        <button id="l5"></button><button id="l6"></button><button id="l7"></button><button id="l8"></button>
      </div>)html");
    eval("$('l1').focus()");
    EXPECT_EQ(eval("$('list').scrollTop = 120, walk('down')"), "l5");
    EXPECT_EQ(eval("$('l1').focus(), $('list').scrollTop = 30, walk('up') + ' ' + $('list').scrollTop"), "l3 30");
}

TEST_F(SpatialNavigationTest, StaysInsideOfAWindowOverThePage) {
    load(std::string(kGrid) + R"html(
      <div id="layer" style="position:fixed; left:0; top:0; width:200px; height:200px; background:#0008; display:none">
        <button id="yes" style="position:absolute; left:20px; top:90px"></button>
        <button id="no" style="position:absolute; left:110px; top:90px"></button>
      </div>)html");
    eval("$('e').focus(), $('layer').style.display = 'block'");
    EXPECT_EQ(eval("walk('down')"), "yes") << "the focus was left behind the window";
    EXPECT_EQ(eval("walk('right', 'right', 'up', 'down', 'left', 'left')"), "no no no no yes yes");
    EXPECT_EQ(eval("$('layer').style.display = 'none', walk('up')"), "g") << "the window has closed over it";
}

// It would come out from below the bar only to be under it again.
TEST_F(SpatialNavigationTest, DoesNotScrollToWhatIsCoveredThere) {
    load(R"html(
      <div id="list" style="overflow-y:auto; height:100px">
        <button id="l1"></button><button id="l2"></button><button id="l3"></button><button id="l4"></button>
      </div>
      <div style="position:fixed; left:0; top:60px; width:200px; height:140px; background:#000"></div>)html");
    eval("$('l1').focus()");
    EXPECT_EQ(eval("walk('down') + ' ' + $('list').scrollTop"), "l2 0");
    EXPECT_EQ(eval("walk('down') + ' ' + $('list').scrollTop"), "l2 20") << "l4 is covered, so the list scrolls";
}

TEST_F(SpatialNavigationTest, SeesTransforms) {
    load(R"html(
      <style>.grow:focus { transform: scale(1.5) }</style>
      <button id="one" class="grow" style="position:absolute; left:50px; top:80px"></button>
      <button id="two" class="grow" style="position:absolute; left:112px; top:80px"></button>
      <button id="moved" style="position:absolute; left:50px; top:80px; transform:translate(0, -70px)"></button>)html");
    eval("$('one').focus()");
    EXPECT_EQ(eval("walk('right', 'left', 'up', 'down')"), "two one moved one")
        << "the grown one lies over a part of its neighbour";
}

TEST_F(SpatialNavigationTest, SkipsWhatCannotBeUsed) {
    load(R"html(
      <button id="from"></button>
      <button id="disabled" disabled></button>
      <button id="hidden" style="visibility:hidden"></button>
      <button id="none" style="display:none"></button>
      <button id="dead" style="pointer-events:none"></button>
      <button id="skipped" tabindex="-1"></button>
      <p style="margin:0">Read <a id="link" href="#">more</a></p>)html");
    eval("$('from').focus()");
    EXPECT_EQ(eval("walk('down', 'up')"), "link from");
}

// The middle of the box around both lines is not in the link.
TEST_F(SpatialNavigationTest, FindsALinkThatWraps) {
    load(R"html(
      <button id="from"></button>
      <p style="margin:0; font-size:16px; line-height:60px; width:120px">
        <span style="display:inline-block; width:90px"></span><a id="link" href="#">ab cd</a></p>)html");
    eval("$('from').focus()");
    EXPECT_EQ(eval("$('link').getClientRects().length + ' ' + walk('down')"), "2 link");
}

TEST_F(SpatialNavigationTest, FindsACheckboxUnderItsLabel) {
    load(R"html(
      <button id="from"></button>
      <label style="display:block; position:relative; width:60px; height:30px">
        <input id="box" type="checkbox" style="position:absolute; margin:0; width:20px; height:20px">
        <span style="position:absolute; left:0; top:0; width:60px; height:30px; background:#333"></span>
      </label>)html");
    eval("$('from').focus()");
    EXPECT_EQ(eval("walk('down') + ' ' + $('box').checked"), "box false");
}

TEST_F(SpatialNavigationTest, ReachesTheButtonsOnACard) {
    load(R"html(
      <style>.card { width:90px; height:60px } .card button { width:30px; margin-left:30px }</style>
      <div style="display:flex; gap:10px">
        <div class="card" id="c1" tabindex="0"><button id="b1"></button></div>
        <div class="card" id="c2" tabindex="0"><button id="b2"></button></div>
      </div>)html");
    eval("$('c1').focus()");
    EXPECT_EQ(eval("walk('right', 'right', 'right', 'left')"), "b1 c2 b2 c1");
}

TEST_F(SpatialNavigationTest, ThePageHearsOfItFirst) {
    load(kGrid);
    eval("$('a').focus()");
    eval(R"js(window.heard = [], document.addEventListener('navbeforefocus', e => heard.push(
        [e.target.id || e.target.tagName, e.dir, e.relatedTarget && e.relatedTarget.id, at(), e.cancelable,
         e instanceof NavigationEvent, e.constructor.name].join())))js");
    EXPECT_EQ(eval("walk('right', 'up') + ' ' + heard.join(' ')"),
              "b b a,right,b,a,true,true,NavigationEvent b,up,,b,true,true,NavigationEvent");
    EXPECT_EQ(eval("heard = [], document.activeElement.blur(), walk('up') + ' ' + heard"),
              "a BODY,up,a,-,true,true,NavigationEvent");
}

TEST_F(SpatialNavigationTest, ThePageCanSendItElsewhere) {
    load(kGrid);
    eval("$('a').focus()");
    // Round and round in the first row, which Down does not leave.
    eval(R"js(document.addEventListener('navbeforefocus', e => {
        if (e.dir === 'down') e.preventDefault();
        if (e.dir === 'right' && !e.relatedTarget) { e.preventDefault(); $('a').focus(); }
        if (e.dir === 'left') { e.preventDefault(); navigate('right'); }
      }))js");
    EXPECT_EQ(eval("walk('down', 'right', 'right', 'right', 'left')"), "a b c a b");
}

TEST_F(SpatialNavigationTest, AListenerThatAlwaysNavigatesEnds) {
    load(kGrid);
    eval("$('a').focus(), window.calls = 0, document.addEventListener('navbeforefocus', () => { ++calls; navigate('right'); })");
    EXPECT_EQ(eval("walk('right') !== '-' && calls"), "8");
}

// There is no <input type=range>; a page makes its own out of the event.
TEST_F(SpatialNavigationTest, ASliderOfThePageKeepsLeftAndRight) {
    load(R"html(
      <button id="up"></button>
      <div id="slider" tabindex="0" style="width:60px; height:30px"></div>
      <button id="beside" style="position:absolute; left:100px; top:30px"></button>)html");
    eval(R"js(window.value = 5, $('slider').addEventListener('navbeforefocus', e => {
        const by = { left: -1, right: 1 }[e.dir];
        if (by) { e.preventDefault(); value += by; }
      }), $('slider').focus())js");
    EXPECT_EQ(eval("walk('right', 'right', 'left', 'left', 'left') + ' ' + value"),
              "slider slider slider slider slider 4");
    EXPECT_EQ(eval("walk('up')"), "up");
}

TEST_F(SpatialNavigationTest, LeavesATextFieldAndChecksNoRadioButton) {
    load(R"html(
      <div style="display:flex">
        <input id="field" value="abc" style="width:60px"><button id="next"></button>
      </div>
      <input id="r1" type="radio" name="r" checked><input id="r2" type="radio" name="r">)html");
    eval("$('next').focus()");
    EXPECT_EQ(eval("walk('left') + ' ' + $('field').selectionStart + $('field').selectionEnd"), "field 03")
        << "as Tab does it";
    EXPECT_EQ(eval("walk('right')"), "next");
    EXPECT_EQ(eval("$('r1').focus(), walk('down') + ' ' + $('r1').checked + $('r2').checked"), "r2 truefalse");
}

// What the player has just bought is gone from the shelf.
TEST_F(SpatialNavigationTest, GoesOnFromWhereTheFocusWasLost) {
    load(kGrid);
    eval("$('e').focus()");
    eval("$('e').disabled = true");
    EXPECT_EQ(eval("walk('right')"), "f");
    eval("$('h').focus()");
    eval("$('h').remove()");
    EXPECT_EQ(eval("at() + ' ' + walk('up')"), "- b") << "e is disabled";
    eval("$('f').focus(), $('f').blur()");
    EXPECT_EQ(eval("walk('down')"), "a") << "given up by the page: from the top again";
}

TEST_F(SpatialNavigationTest, ShowsTheFocusLikeAKey) {
    load(kGrid);
    click(80.0f, 10.0f);
    EXPECT_EQ(eval("at() + $('b').matches(':focus-visible')"), "bfalse");
    EXPECT_EQ(eval("walk('up') + $('b').matches(':focus-visible')"), "btrue") << "even if it goes nowhere";
    EXPECT_EQ(eval("walk('down') + $('e').matches(':focus-visible')"), "etrue");
}

TEST_F(SpatialNavigationTest, SaysWhatItDoesNotKnow) {
    load(kGrid);
    EXPECT_EQ(eval("(() => { try { navigate('forward'); } catch (e) { return e.name + ' ' + at(); } })()"),
              "TypeError -");
    EXPECT_EQ(eval("(e => e.dir + e.relatedTarget.id + e.bubbles)("
                   "new NavigationEvent('navbeforefocus', { dir: 'up', relatedTarget: $('a'), bubbles: true }))"),
              "upatrue");
    EXPECT_EQ(eval("typeof window.navigate + Object.keys(window).includes('navigate')"), "functionfalse");
}

// --- from the host ---------------------------------------------------------------------------

TEST_F(SpatialNavigationTest, TheHostMovesTheFocus) {
    load(kGrid);
    click(80.0f, 45.0f);
    EXPECT_EQ(eval("at() + $('e').matches(':focus-visible')"), "efalse");
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_UP), XGU_OK);
    EXPECT_EQ(eval("at() + $('b').matches(':focus-visible')"), "btrue");
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_LEFT), XGU_OK);
    EXPECT_EQ(eval("at()"), "a");
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_DOWN), XGU_OK);
    EXPECT_EQ(eval("at()"), "d");
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_RIGHT), XGU_OK);
    EXPECT_EQ(eval("at()"), "e");
    EXPECT_EQ(leftTo(), "");
}

// So that the game can go on to another view.
TEST_F(SpatialNavigationTest, TheHostHearsThatThereIsNothing) {
    load(std::string(kGrid) + R"html(<div id="text" tabindex="0" style="position:absolute; left:0; top:120px;
        width:200px; height:40px; overflow-y:auto"><div style="height:60px"></div></div>)html");
    eval("$('a').focus()");
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_LEFT), XGU_OK);
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_UP), XGU_OK);
    EXPECT_EQ(leftTo(), "left up");
    EXPECT_EQ(eval("walk('up', 'right')"), "a b");
    EXPECT_EQ(leftTo(), "up") << "also when the page asked for the step";

    eval("$('text').focus()");
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_DOWN), XGU_OK);
    EXPECT_EQ(leftTo(), "") << "the text has scrolled";
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_DOWN), XGU_OK);
    EXPECT_EQ(leftTo(), "down");

    eval("document.addEventListener('navbeforefocus', e => e.preventDefault())");
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_DOWN), XGU_OK);
    EXPECT_EQ(leftTo(), "") << "the page has done something else";
}

TEST_F(SpatialNavigationTest, TheHostLeavesATextField) {
    load(R"html(
      <div style="display:flex"><input id="field" value="abc" style="width:60px"><button id="next"></button></div>)html");
    eval("$('field').focus()");
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_RIGHT), XGU_OK);
    EXPECT_EQ(eval("at()"), "next");
}

// The game gave the keyboard to something else, a button of its own for example, and back.
TEST_F(SpatialNavigationTest, TheFirstStepBackInTheViewShowsWhereTheFocusWas) {
    load(kGrid);
    const auto leaveAndComeBack = [this](int32_t direction) {
        xgu_input_event event{};
        event.struct_size = sizeof(event);
        event.type = XGU_INPUT_WINDOW_BLUR;
        EXPECT_EQ(xgu_view_send_input(view_, &event), XGU_OK);
        EXPECT_EQ(eval("at()"), "-");
        EXPECT_EQ(xgu_view_navigate(view_, direction), XGU_OK);
        return eval("at()");
    };
    eval("$('h').focus()");
    EXPECT_EQ(leaveAndComeBack(XGU_DIR_UP), "h") << "and not e, one further";
    EXPECT_EQ(leaveAndComeBack(XGU_DIR_LEFT), "h");
    ASSERT_EQ(xgu_view_navigate(view_, XGU_DIR_UP), XGU_OK);
    EXPECT_EQ(eval("at()"), "e");
    EXPECT_EQ(leftTo(), "");

    eval("$('e').addEventListener('blur', () => { $('e').disabled = true; })");
    EXPECT_EQ(leaveAndComeBack(XGU_DIR_UP), "b") << "it cannot have the focus any more: on from its place";
    eval("$('b').addEventListener('blur', () => $('b').remove())");
    EXPECT_EQ(leaveAndComeBack(XGU_DIR_RIGHT), "d") << "the grid has closed up, and c is where b was";
}

TEST_F(SpatialNavigationTest, TheHostGetsAnErrorForWhatIsNoDirection) {
    EXPECT_EQ(xgu_view_navigate(XGU_INVALID_VIEW, XGU_DIR_UP), XGU_ERR_INVALID_VIEW);
    load(kGrid);
    EXPECT_EQ(xgu_view_navigate(view_, -1), XGU_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(xgu_view_navigate(view_, 4), XGU_ERR_INVALID_ARGUMENT);

    ASSERT_EQ(xgu_view_set_paused(view_, true), XGU_OK);
    EXPECT_EQ(xgu_view_navigate(view_, XGU_DIR_UP), XGU_OK);
    ASSERT_EQ(xgu_view_set_paused(view_, false), XGU_OK);
    EXPECT_EQ(eval("at()"), "-") << "nobody saw the page";
    EXPECT_EQ(leftTo(), "");
}
