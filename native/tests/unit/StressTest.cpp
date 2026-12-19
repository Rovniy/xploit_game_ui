// Pages that do everything at once, at random: scripts that rebuild the document
// from inside its own events, input that lands in the middle of it, and the
// garbage collector. Nothing here is about a result. It has to survive, and what
// the page can still reach has to be what it was.

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <iterator>
#include <mutex>
#include <random>
#include <string>
#include <vector>

namespace {

std::mutex g_logMutex;
std::vector<std::string> g_broken;

void captureLog(void*, int, const char* message) {
    if (message && std::string(message).find("BROKEN") != std::string::npos) {
        std::lock_guard lock(g_logMutex);
        g_broken.emplace_back(message);
    }
}

constexpr const char* kPage = R"html(
<style>
  html, body { margin: 0; height: 100% }
  .row { display: flex; gap: 2px }
  .abs { position: absolute; left: 20px; top: 10px }
  .fix { position: fixed; right: 2px; bottom: 2px }
  .hide { display: none }
  .move { transform: rotate(5deg) scale(1.2); transition: transform 0.05s }
  .scroll { overflow: auto; height: 20px }
  .fade { animation: fade 0.1s }
  .none { pointer-events: none }
  div:hover { background: #ffe0e0 }
  :focus { color: #ff0000 }
  @keyframes fade { from { opacity: 0 } to { opacity: 1 } }
</style>
<body><div id="a"><span>one</span> two</div><input id="i" value="text"><textarea id="t">more text</textarea>
<button id="b">press</button><label><input type="checkbox">check</label></body>
<script>
  let state = 1;
  function pick(n) { // xorshift: the same page for the same seed
    state ^= state << 13; state ^= state >>> 17; state ^= state << 5;
    return (state >>> 0) % n;
  }
  const tags = ['div', 'div', 'span', 'p', 'b', 'button', 'input', 'textarea', 'label', 'img', 'a'];
  const classes = ['row', 'abs', 'fix', 'hide', 'move', 'scroll', 'fade', 'none', ''];
  const types = ['click', 'mousedown', 'mouseup', 'mousemove', 'mouseover', 'mouseout', 'mouseenter', 'mouseleave',
                 'focus', 'blur', 'focusin', 'focusout', 'input', 'change', 'keydown', 'keyup', 'scroll', 'wheel',
                 'transitionend', 'animationend', 'custom'];
  const kept = []; // elements the page holds on to, wherever they are
  let made = 0;
  let depth = 0;

  function mark(element) { // the expando has to survive as long as the element
    element.serial = ++made;
    element.setAttribute('data-serial', String(element.serial));
    return element;
  }
  function any() {
    const all = document.querySelectorAll('body, body *');
    const from = kept.length && pick(4) === 0 ? kept : all;
    return from[pick(from.length)] || document.body;
  }
  function make() {
    const element = mark(document.createElement(tags[pick(tags.length)]));
    element.textContent = 'text ' + made;
    if (pick(2)) { element.className = classes[pick(classes.length)]; }
    if (pick(3) === 0) { listen(element); }
    return element;
  }
  function listen(element) {
    const listener = function (event) {
      if (event.currentTarget !== element) { console.error('BROKEN currentTarget of ' + event.type); }
      if (pick(3) === 0) { event.preventDefault(); }
      if (pick(5) === 0) { event.stopPropagation(); }
      if (pick(6) === 0) { element.removeEventListener(event.type, listener); }
      step();
    };
    element.addEventListener(types[pick(types.length)], listener, { once: pick(4) === 0, capture: pick(3) === 0 });
  }
  const operations = [
    () => any().appendChild(make()),
    () => { const parent = any(); parent.insertBefore(make(), parent.childNodes[pick(parent.childNodes.length + 1)] || null); },
    () => any().appendChild(any()), // also into itself, which has to throw
    () => { const element = any(); if (element !== document.body) { element.remove(); } },
    () => { const element = any(); if (element !== document.body) { kept.push(element); element.remove(); } },
    () => { if (kept.length) { document.body.appendChild(kept.splice(pick(kept.length), 1)[0]); } },
    () => { const element = any(); if (element !== document.body) { element.replaceWith(make(), 'some text', make()); } },
    () => { any().innerHTML = '<p>new <b>markup</b></p><input value="x"><div class="scroll">a<br>b<br>c</div>'; },
    () => { any().textContent = 'only text'; },
    () => { const copy = any().cloneNode(pick(2) === 0); if (copy.querySelectorAll('*').length < 40) { document.body.append(copy); } },
    () => { any().className = classes[pick(classes.length)]; },
    () => { any().classList.toggle(classes[pick(classes.length - 1)]); },
    () => { any().style.width = pick(80) + 'px'; },
    () => { any().style.cssText = 'color: red; --x: 3px; padding: var(--x)'; },
    () => { any().focus(); },
    () => { if (document.activeElement) { document.activeElement.blur(); } },
    () => { any().click(); },
    () => { any().dispatchEvent(new CustomEvent('custom', { bubbles: true, cancelable: true, detail: { deep: [1, 2] } })); },
    () => { any().scrollTop = pick(50); },
    () => { any().scrollIntoView(); },
    () => { const box = any().getBoundingClientRect(); if (!(box.width >= 0)) { console.error('BROKEN rectangle'); } },
    () => { getComputedStyle(any()).color; },
    () => { document.elementFromPoint(pick(100), pick(100)); },
    () => { const field = document.querySelector('input, textarea'); if (field) { field.value = 'значение 😀 ' + made; field.setSelectionRange(pick(9), pick(12)); } },
    () => { const fragment = document.createDocumentFragment(); fragment.append(make(), make()); any().prepend(fragment); },
    () => { setTimeout(step, pick(30)); },
    () => { requestAnimationFrame(step); },
    () => { Promise.resolve().then(step); },
    () => { listen(any()); },
    () => { const style = document.createElement('style'); style.textContent = 'p { margin: ' + pick(5) + 'px }'; document.head.appendChild(style);
            if (document.head.children.length > 6) { document.head.lastElementChild.remove(); } },
    () => { if (typeof gc === 'function') { gc(); } },
  ];
  function step() {
    if (depth > 3 || document.querySelectorAll('*').length > 250) {
      if (depth === 0) { document.body.replaceChildren(make(), make()); }
      return;
    }
    ++depth;
    try { operations[pick(operations.length)](); } catch (error) {
      if (error instanceof RangeError) { console.error('BROKEN ' + error.stack); }
    }
    --depth;
  }
  function check() {
    for (const element of document.querySelectorAll('[data-serial]')) {
      // A clone has the attribute and not the property.
      if (element.serial !== undefined && String(element.serial) !== element.dataset.serial) {
        console.error('BROKEN identity of ' + element.dataset.serial + ': ' + element.serial);
      }
      if (!element.parentNode || !element.parentNode.contains(element)) { console.error('BROKEN tree'); }
    }
    for (const element of kept) {
      if (element.serial !== undefined && String(element.serial) !== element.getAttribute('data-serial')) {
        console.error('BROKEN kept element');
      }
    }
  }
</script>)html";

class StressTest : public ::testing::TestWithParam<unsigned> {
protected:
    void SetUp() override {
        {
            std::lock_guard lock(g_logMutex);
            g_broken.clear();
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
        desc.width = 120;
        desc.height = 120;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "stress-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    void sendRandomInput(std::mt19937& random) {
        constexpr xgu_input_type kTypes[] = {XGU_INPUT_MOUSE_MOVE, XGU_INPUT_MOUSE_MOVE,    XGU_INPUT_MOUSE_DOWN,
                                             XGU_INPUT_MOUSE_UP,   XGU_INPUT_WHEEL,         XGU_INPUT_KEY_DOWN,
                                             XGU_INPUT_KEY_UP,     XGU_INPUT_TEXT,          XGU_INPUT_POINTER_LEAVE,
                                             XGU_INPUT_TOUCH_BEGIN, XGU_INPUT_TOUCH_MOVE,   XGU_INPUT_TOUCH_END,
                                             XGU_INPUT_WINDOW_BLUR};
        constexpr const char* kKeys[] = {"Tab",  "Enter", " ",         "Backspace", "Delete",
                                         "Home", "End",   "ArrowLeft", "ArrowRight", "a"};
        xgu_input_event event{};
        event.struct_size = sizeof(event);
        event.type = kTypes[random() % std::size(kTypes)];
        // Also outside the view, which is where a drag may end.
        event.x = static_cast<float>(random() % 160) - 20.0f;
        event.y = static_cast<float>(random() % 160) - 20.0f;
        event.delta_y = static_cast<float>(random() % 60) - 30.0f;
        event.button = event.type == XGU_INPUT_MOUSE_MOVE ? -1 : static_cast<int32_t>(random() % 3);
        event.buttons = static_cast<uint32_t>(random() % 8);
        event.modifiers = random() % 3 == 0 ? static_cast<uint32_t>(random() % 16) : 0;
        event.key = event.code = kKeys[random() % std::size(kKeys)];
        event.text = random() % 2 == 0 ? "ё" : "\xF0\x9F\x98\x80";
        event.touch_id = static_cast<int32_t>(random() % 2);
        event.time = time_;
        xgu_view_send_input(view_, &event);
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    double time_ = 0.0;
};

} // namespace

TEST_P(StressTest, ThePageSurvives) {
    std::mt19937 random(GetParam());
    const std::string seed = "state = " + std::to_string(GetParam() * 7919 + 1) + ";";
    for (int page = 0; page < 2; ++page) {
        ASSERT_EQ(xgu_view_load_html(view_, kPage, nullptr), XGU_OK);
        ASSERT_EQ(xgu_view_execute_js(view_, seed.c_str(), nullptr), XGU_OK);
        for (int frame = 0; frame < 60; ++frame) {
            xgu_view_execute_js(view_, "for (let i = 0; i < 12; ++i) { step(); }", nullptr);
            for (size_t i = random() % 4; i > 0; --i) {
                sendRandomInput(random);
            }
            xgu_view_execute_js(view_, "check();", nullptr);
            xgu_tick(time_ += 1.0 / 60.0);
            std::lock_guard lock(g_logMutex);
            ASSERT_TRUE(g_broken.empty()) << "page " << page << " frame " << frame << ": " << g_broken.front();
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, StressTest, ::testing::Range(1u, 17u));
