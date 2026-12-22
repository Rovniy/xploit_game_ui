// The DOM as scripts see it: properties, tree operations, styles, events and what
// hangs off `window`.

#include "core/Atom.h"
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

class DomApiTest : public ::testing::Test {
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
        desc.width = 200;
        desc.height = 200;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = "dom-api-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    void load(const std::string& html) {
        const std::string page = "<style>html,body{margin:0;width:100%;height:100%}</style>" + html;
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
    }

    void run(const std::string& script) {
        ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK);
    }

    static int count(const std::string& needle) {
        std::lock_guard lock(g_logMutex);
        int found = 0;
        for (const std::string& line : g_logs) {
            found += line.find(needle) != std::string::npos ? 1 : 0;
        }
        return found;
    }

    static bool logged(const std::string& needle) { return count(needle) > 0; }

    static std::string transcript() {
        std::lock_guard lock(g_logMutex);
        std::string all;
        for (const std::string& line : g_logs) {
            all += line + "\n";
        }
        return all;
    }

    // The value of an expression, as text.
    std::string eval(const std::string& expression) {
        run("console.log('=> ' + (" + expression + "));");
        std::lock_guard lock(g_logMutex);
        for (auto line = g_logs.rbegin(); line != g_logs.rend(); ++line) {
            if (const size_t at = line->find("=> "); at != std::string::npos) {
                return line->substr(at + 3);
            }
        }
        return "(nothing was logged)";
    }

    uint64_t framesPublished() {
        xgu_frame_stats stats{};
        stats.struct_size = sizeof(stats);
        EXPECT_TRUE(xgu_view_get_stats(view_, &stats));
        return stats.frames_published;
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
};

} // namespace

// --- properties ---------------------------------------------------------------------

TEST_F(DomApiTest, PropertiesMirrorTheirAttributes) {
    load(R"html(<input id="i" placeholder="name"><img id="p"><button id="b">x</button><label id="l" for="i">L</label>
      <script>
        const i = document.getElementById('i'), p = document.getElementById('p');
        const b = document.getElementById('b'), l = document.getElementById('l');
      </script>)html");
    EXPECT_EQ(eval("[i.type, i.placeholder, i.disabled, b.type, l.htmlFor, l.control === i].join()"),
              "text,name,false,submit,i,true");
    run("i.disabled = true; i.placeholder = 'other'; i.type = 'password'; i.title = 'tip'; b.hidden = true;"
        "p.src = 'a.png'; p.alt = 'A';");
    EXPECT_EQ(eval("[i.getAttribute('placeholder'), i.hasAttribute('disabled'), i.getAttribute('type'), i.title].join()"),
              "other,true,password,tip");
    EXPECT_EQ(eval("p.outerHTML"), R"(<img id="p" src="a.png" alt="A">)");
    EXPECT_EQ(eval("b.hidden + ' ' + b.offsetWidth"), "true 0") << "hidden elements have no box";
    run("i.disabled = false; b.hidden = false;");
    EXPECT_EQ(eval("i.hasAttribute('disabled') + ' ' + (b.offsetWidth > 0)"), "false true");
}

TEST_F(DomApiTest, CheckedIsAPropertyOfCheckboxesAndRadioButtons) {
    load(R"html(<input id="a" type="radio" name="n" checked><input id="b" type="radio" name="n"><input id="c" type="checkbox">
      <script>const el = id => document.getElementById(id);</script>)html");
    run("el('b').checked = true; el('c').checked = true;");
    EXPECT_EQ(eval("[el('a').checked, el('b').checked, el('c').checked, el('c').value].join()"), "false,true,true,on");
}

TEST_F(DomApiTest, SelectionOffsetsCountLikeStringsDo) {
    load(R"html(<input id="f"><script>const f = document.getElementById('f');</script>)html");
    run("f.value = 'größer'; f.setSelectionRange(2, 4);");
    EXPECT_EQ(eval("f.selectionStart + '-' + f.selectionEnd"), "2-4");
    EXPECT_EQ(eval("f.value.slice(f.selectionStart, f.selectionEnd)"), "öß");
    run("f.select();");
    EXPECT_EQ(eval("f.selectionStart + '-' + f.selectionEnd"), "0-6");
}

TEST_F(DomApiTest, DatasetReadsAndWritesDataAttributes) {
    load(R"html(<div id="d" data-item-id="7"></div><script>const d = document.getElementById('d');</script>)html");
    EXPECT_EQ(eval("d.dataset.itemId + ' ' + d.dataset.nothing"), "7 undefined");
    run("d.dataset.slotName = 'left'; delete d.dataset.itemId;");
    EXPECT_EQ(eval("d.getAttribute('data-slot-name') + ' ' + d.hasAttribute('data-item-id')"), "left false");
    EXPECT_EQ(eval("Object.keys(d.dataset).join() + ' ' + ('slotName' in d.dataset)"), "slotName true");
}

TEST_F(DomApiTest, AttributesCanBeToggledAndListed) {
    load(R"html(<div id="d" class="x"></div><script>const d = document.getElementById('d');</script>)html");
    EXPECT_EQ(eval("d.toggleAttribute('open') + ' ' + d.toggleAttribute('open') + ' ' + d.toggleAttribute('open', true)"),
              "true false true");
    EXPECT_EQ(eval("d.getAttributeNames().join()"), "id,class,open");
}

// --- the tree -----------------------------------------------------------------------------

TEST_F(DomApiTest, NodesAreInsertedInEveryWay) {
    load(R"html(<ul id="l"><li id="m">m</li></ul>
      <script>
        const l = document.getElementById('l'), m = document.getElementById('m');
        const li = text => { const e = document.createElement('li'); e.textContent = text; return e; };
        const texts = () => Array.from(l.childNodes, n => n.textContent).join();
      </script>)html");
    run("l.append(li('z'), 'text'); l.prepend(li('a')); m.before(li('b')); m.after(li('n'), li('o'));");
    EXPECT_EQ(eval("texts()"), "a,b,m,n,o,z,text");
    run("m.replaceWith(li('M')); l.replaceChild(li('Z'), l.children[5]); l.insertBefore(li('first'), l.firstChild);");
    EXPECT_EQ(eval("texts()"), "first,a,b,M,n,o,Z,text");
    run("l.replaceChildren(li('only'));");
    EXPECT_EQ(eval("texts() + ' ' + l.childElementCount"), "only 1");
    run("l.insertAdjacentHTML('beforeend', '<li>e1</li><li>e2</li>'); l.insertAdjacentText('afterbegin', 't');"
        "l.firstElementChild.insertAdjacentElement('afterend', li('i'));");
    EXPECT_EQ(eval("texts()"), "t,only,i,e1,e2");
}

TEST_F(DomApiTest, AFragmentMovesItsChildren) {
    load(R"html(<div id="d"><i></i></div>
      <script>
        const d = document.getElementById('d');
        const f = document.createDocumentFragment();
        f.append(document.createElement('b'), document.createElement('u'));
        d.insertBefore(f, d.firstChild);
      </script>)html");
    EXPECT_EQ(eval("d.innerHTML + ' ' + f.childNodes.length"), "<b></b><u></u><i></i> 0");
}

TEST_F(DomApiTest, ElementsAreFoundRelativeToEachOther) {
    load(R"html(<div id="d" class="panel"> <b id="b"></b> text <i id="i"></i> </div>
      <script>const d = document.getElementById('d'), b = document.getElementById('b');</script>)html");
    EXPECT_EQ(eval("[d.firstElementChild.id, d.lastElementChild.id, b.nextElementSibling.id, b.previousElementSibling,"
                   " b.closest('.panel').id, b.closest('.none')].join('|')"),
              "b|i|i||d|");
    EXPECT_EQ(eval("d.children.item(1).id + ' ' + (d.children === d.children)"), "i true");
    EXPECT_EQ(eval("document.querySelectorAll('#d > *').length"), "2");
}

TEST_F(DomApiTest, ACloneIsSeparateFromItsOriginal) {
    load(R"html(<div id="d" class="a" style="width: 5px"><b>t</b></div>
      <script>
        const d = document.getElementById('d');
        const shallow = d.cloneNode(), deep = d.cloneNode(true);
        deep.style.width = '9px';
        deep.classList.add('b');
      </script>)html");
    EXPECT_EQ(eval("shallow.outerHTML"), R"(<div id="d" class="a" style="width: 5px"></div>)");
    EXPECT_EQ(eval("deep.innerHTML + ' ' + deep.className + ' ' + d.className + ' ' + d.style.width"), "<b>t</b> a b a 5px");
}

TEST_F(DomApiTest, ImpossibleInsertionsThrow) {
    load(R"html(<div id="d"><b id="b"></b></div>
      <script>
        const d = document.getElementById('d'), b = document.getElementById('b');
        const nameOf = action => { try { action(); return 'nothing'; } catch (e) { return e.name; } };
      </script>)html");
    EXPECT_EQ(eval("nameOf(() => b.appendChild(d))"), "HierarchyRequestError");
    EXPECT_EQ(eval("nameOf(() => d.removeChild(d))"), "NotFoundError");
    EXPECT_EQ(eval("nameOf(() => d.appendChild('text'))"), "TypeError");
    EXPECT_EQ(eval("nameOf(() => d.classList.add('a b'))"), "InvalidCharacterError");
    EXPECT_EQ(eval("nameOf(() => new HTMLElement())"), "TypeError");
    EXPECT_EQ(eval("nameOf(() => Element.prototype.remove.call({}))"), "TypeError");
}

TEST_F(DomApiTest, WrappersTellWhatTheyAre) {
    load(R"html(<input id="i"><script>const i = document.getElementById('i');</script>)html");
    EXPECT_EQ(eval("[i instanceof HTMLInputElement, i instanceof HTMLElement, i instanceof Node, i instanceof Event,"
                   " document instanceof Document].join()"),
              "true,true,true,false,true");
    EXPECT_EQ(eval("Object.prototype.toString.call(i)"), "[object HTMLInputElement]");
    run("console.log(i);");
    EXPECT_TRUE(logged("<input#i>")) << transcript();
}

// --- class and style -------------------------------------------------------------------------

TEST_F(DomApiTest, ClassListHasItsWholeInterface) {
    load(R"html(<div id="d" class="a b"></div><script>const d = document.getElementById('d');</script>)html");
    run("d.classList.add('c', 'd'); d.classList.remove('a', 'x');");
    EXPECT_EQ(eval("d.className + '|' + d.classList.length + '|' + d.classList[1] + '|' + [...d.classList].join()"),
              "b c d|3|c|b,c,d");
    EXPECT_EQ(eval("d.classList.replace('c', 'C') + ' ' + d.classList.toggle('b', true) + ' ' + d.className"),
              "true true b C d");
}

TEST_F(DomApiTest, ReplacingAClassKeepsItsPlace) {
    load(R"html(<div id="d"></div><script>
      const d = document.getElementById('d');
      function replaced(list, from, to) {
        d.className = list;
        return d.classList.replace(from, to) + ':' + d.className;
      }
    </script>)html");
    EXPECT_EQ(eval("replaced('a b c', 'b', 'x')"), "true:a x c");
    EXPECT_EQ(eval("replaced('a b c', 'a', 'c')"), "true:c b") << "at the first of the two";
    EXPECT_EQ(eval("replaced('a b c', 'c', 'a')"), "true:a b");
    EXPECT_EQ(eval("replaced(' a  b ', 'b', 'b')"), "true:a b");
    EXPECT_EQ(eval("replaced(' a  b ', 'x', 'y')"), "false: a  b ");
}

TEST_F(DomApiTest, SettingWhatIsAlreadyThereDoesNotRedraw) {
    load(R"html(<div id="d" class="on" style="width: 50px; color: #ff0000"></div>
      <script>const d = document.getElementById('d');</script>)html");
    xgu_tick(0.1);
    const uint64_t before = framesPublished();
    run("d.style.width = '50px'; d.style.color = '#ff0000'; d.classList.add('on'); d.classList.remove('off');"
        "d.style.cssText = 'width: 50px; color: #ff0000';");
    xgu_tick(0.2);
    EXPECT_EQ(framesPublished(), before);
}

TEST_F(DomApiTest, CustomPropertiesLiveSideBySide) {
    load(R"html(<style>#d { width: var(--w); height: var(--myHeight) }</style><div id="d"></div>
      <script>const d = document.getElementById('d');</script>)html");
    run("d.style.setProperty('--w', '30px'); d.style.setProperty('--myHeight', '40px'); d.style.color = 'red';");
    EXPECT_EQ(eval("d.offsetWidth + 'x' + d.offsetHeight"), "30x40");
    EXPECT_EQ(eval("d.style.getPropertyValue('--w').trim()"), "30px");
    run("d.style.setProperty('--w', '60px');");
    EXPECT_EQ(eval("d.offsetWidth + 'x' + d.offsetHeight"), "60x40");
    run("d.style.removeProperty('--myHeight');");
    EXPECT_EQ(eval("d.offsetWidth + 'x' + d.offsetHeight"), "60x0");
}

TEST_F(DomApiTest, StyleCanBeReplacedAndCleared) {
    load(R"html(<div id="d" style="width: 10px"></div><script>const d = document.getElementById('d');</script>)html");
    run("d.style.cssText = 'height: 4px; margin: 1px 2px';");
    EXPECT_EQ(eval("d.style.width + '|' + d.style.height + '|' + d.style.marginLeft"), "|4px|2px");
    run("d.style.margin = '';");
    EXPECT_EQ(eval("d.getAttribute('style')"), "height: 4px;");
    run("d.style.height = null;");
    EXPECT_EQ(eval("d.hasAttribute('style')"), "false");
    run("d.style.setProperty('width', '7px', 'important');");
    EXPECT_EQ(eval("d.style.getPropertyPriority('width') + ' ' + d.style.width"), "important 7px");
    run("d.style = 'height: 8px';");
    EXPECT_EQ(eval("'[' + d.style.height + '] [' + d.style.width + ']'"), "[8px] []");
}

TEST_F(DomApiTest, AValueThatDoesNotParseIsReportedOnceAndIgnored) {
    load(R"html(<div id="d" style="width: 10px"></div><script>const d = document.getElementById('d');</script>)html");
    run("for (let i = 0; i < 5; ++i) { d.style.width = 'wide'; }");
    EXPECT_EQ(eval("d.style.width"), "10px");
    EXPECT_EQ(count("element.style: "), 1) << transcript();
}

TEST_F(DomApiTest, ComputedStyleIsResolved) {
    load(R"html(<style>#d { width: 50%; color: #ff0000; display: flex; font-size: 20px; padding-left: 2em; --gap: 3px }</style>
      <div id="d"></div><script>const s = getComputedStyle(document.getElementById('d'));</script>)html");
    EXPECT_EQ(eval("[s.color, s.display, s.fontSize, s.paddingLeft].join('|')"), "rgb(255, 0, 0)|flex|20px|40px");
    EXPECT_EQ(eval("s.getPropertyValue('width')"), eval("s.width"));
    EXPECT_EQ(eval("s.getPropertyValue('--gap').trim()"), "3px");
    run("document.getElementById('d').style.color = '#0000ff';");
    EXPECT_EQ(eval("s.color"), "rgb(0, 0, 255)") << "it is a view, not a copy";
}

TEST_F(DomApiTest, ComputedBackgroundsListTheirLayersAndAZeroHasItsUnit) {
    load(R"html(<div id="d" style="background: url(a.png) no-repeat 0 0 / 0 10px, linear-gradient(red, blue)"></div>
      <script>const s = getComputedStyle(document.getElementById('d'));</script>)html");
    EXPECT_EQ(eval("s.backgroundPosition + ' | ' + s.backgroundSize + ' | ' + s.backgroundRepeat"),
              "0px 0px, 0% 0% | 0px 10px, auto | no-repeat, repeat")
        << "a unitless zero is 0px, as in a browser";
    EXPECT_EQ(eval("/^url\\(\".*a\\.png\"\\), linear-gradient\\(/.test(s.backgroundImage)"), "true")
        << eval("s.backgroundImage");
}

TEST_F(DomApiTest, TheCurrentTargetOfAListenerOfTheWindowIsTheWindow) {
    load(R"html(<body><p id="p"></p><script>
        const p = document.getElementById('p'), seen = [];
        const name = o => o === window ? 'window' : o === document ? 'document' : o === null ? 'null' : o.localName;
        const note = function (e) { seen.push(name(this) + '=' + name(e.currentTarget)); };
        window.addEventListener('ping', note, true);
        document.addEventListener('ping', note);
        window.addEventListener('ping', note);
        p.addEventListener('ping', note);
        window.addEventListener('ping', { handleEvent(e) { seen.push('object=' + name(e.currentTarget)); } });
        const event = new Event('ping', { bubbles: true });
        p.dispatchEvent(event);
        window.addEventListener('resize', note);
        window.onresize = note;
        window.dispatchEvent(new Event('resize'));</script>)html");
    EXPECT_EQ(eval("seen.join(' ')"),
              "window=window p=p document=document window=window object=window window=window window=window");
    EXPECT_EQ(eval("event.currentTarget"), "null") << "nobody runs any more";
}

// Nothing is drawn either way, but a script reads it.
TEST_F(DomApiTest, AnInheritedBackgroundKeepsTheColourOfFullTransparency) {
    load(R"html(<div style="background: rgba(9, 8, 7, 0)"><p id="d" style="background: inherit"></p></div>)html");
    EXPECT_EQ(eval("getComputedStyle(document.getElementById('d')).backgroundColor"), "rgba(9, 8, 7, 0)");
}

TEST_F(DomApiTest, FitContentIsAValueOfWidthAndHeightOnly) {
    load("<div id=\"d\">text</div>");
    EXPECT_EQ(eval("['width', 'height', 'min-width', 'max-height', 'flex-basis'].map(p => CSS.supports(p, "
                   "'fit-content')).join()"),
              "true,true,false,false,false");
    EXPECT_EQ(eval("CSS.supports('width', 'max-content') + ' ' + CSS.supports('width', 'fit-content 2px')"),
              "false false");
    run("d = document.getElementById('d'); d.style.width = 'FIT-CONTENT'; d.style.height = 'auto';");
    EXPECT_EQ(eval("d.style.width + ' ' + d.style.height"), "fit-content auto");
}

TEST_F(DomApiTest, CssSupportsAnswersAsTheAtRuleDoes) {
    load("<div></div>");
    EXPECT_EQ(eval("[CSS.supports('display', 'grid'), CSS.supports('float', 'left'), CSS.supports('--x', '1'),"
                   " CSS.supports('width', 10), CSS.supports('color', 'red !important')].join()"),
              "true,false,true,false,false");
    EXPECT_EQ(eval("[CSS.supports('(display: grid) and (not (float: left))'), CSS.supports('display: grid'),"
                   " CSS.supports('selector(a > b)'), CSS.supports('selector(:has(a))'), CSS.supports('(float: left)'),"
                   " CSS.supports('grid'), CSS.supports('')].join()"),
              "true,true,true,false,false,false,false");
    EXPECT_EQ(eval("(() => { try { CSS.supports(); return 'none'; } catch (e) { return e.name; } })()"), "TypeError");
    EXPECT_EQ(eval("Object.keys(window).includes('CSS')"), "false");
}

TEST_F(DomApiTest, NormalAlignmentReadsBackAsNormal) {
    load(R"html(<div id="d" style="align-items: normal; align-content: normal; align-self: auto"></div>
      <script>const s = getComputedStyle(document.getElementById('d'));</script>)html");
    EXPECT_EQ(eval("[s.alignItems, s.alignContent, s.alignSelf].join()"), "normal,normal,auto");
}

// --- geometry -----------------------------------------------------------------------------------

TEST_F(DomApiTest, GeometryIsMeasuredAfterPendingChanges) {
    load(R"html(<div id="p" style="position:absolute;left:20px;top:30px;width:100px;height:80px;border:5px solid red">
        <div id="c" style="position:absolute;left:10px;top:12px;width:40px;height:20px"></div></div>
      <script>const p = document.getElementById('p'), c = document.getElementById('c');</script>)html");
    EXPECT_EQ(eval("[p.offsetLeft, p.offsetTop, p.clientLeft, c.offsetLeft, c.offsetTop, c.offsetParent.id].join()"),
              "20,30,5,10,12,p");
    EXPECT_EQ(eval("(c.style.left = '50px', c.getBoundingClientRect().left)"), "75");
    EXPECT_EQ(eval("document.elementFromPoint(80, 50).id + ' ' + document.elementFromPoint(-5, 5)"), "c null");
}

TEST_F(DomApiTest, TransformsShowInTheBoundingRect) {
    load(R"html(<div id="d" style="position:absolute;left:0;top:0;width:100px;height:40px;transform:translate(10px, 20px) scale(0.5)"></div>
      <script>const r = document.getElementById('d').getBoundingClientRect();</script>)html");
    EXPECT_EQ(eval("[r.left, r.top, r.width, r.height].map(Math.round).join()"), "35,30,50,20");
    EXPECT_EQ(eval("document.getElementById('d').offsetWidth"), "100") << "offsetWidth is the size before the transform";
}

// --- events ----------------------------------------------------------------------------------------

TEST_F(DomApiTest, EventsAreCreatedWithWhatTheyCarry) {
    load(R"html(<div id="d"></div><script>const d = document.getElementById('d');</script>)html");
    run("d.addEventListener('a', e => console.log('=> ' + [e.detail.n, e.bubbles, e.isTrusted, e.target.id].join()));"
        "d.dispatchEvent(new CustomEvent('a', { detail: { n: 5 }, bubbles: true }));");
    EXPECT_TRUE(logged("=> 5,true,false,d")) << transcript();
    EXPECT_EQ(eval("new Event('x').bubbles + ' ' + new CustomEvent('x').detail"), "false null");
    EXPECT_EQ(eval("(e => [e.clientX, e.button, e.ctrlKey, e instanceof MouseEvent].join())"
                   "(new MouseEvent('click', { clientX: 12, button: 2, ctrlKey: true }))"),
              "12,2,true,true");
    EXPECT_EQ(eval("new KeyboardEvent('keydown', { key: 'Enter', code: 'Enter' }).key"), "Enter");
    EXPECT_EQ(eval("(e => [e.propertyName, e.elapsedTime, e.pseudoElement === ''].join())"
                   "(new TransitionEvent('transitionend', { propertyName: 'width', elapsedTime: 0.5 }))"),
              "width,0.5,true");
    EXPECT_EQ(eval("new AnimationEvent('animationend', { animationName: 'spin' }).animationName"), "spin");
}

TEST_F(DomApiTest, ATransitionReportsItsEnd) {
    load(R"html(<style>#d { width: 10px; transition: width 100ms linear }</style><div id="d"></div>
      <script>
        const d = document.getElementById('d');
        d.addEventListener('transitionend', e => console.log('ended ' + e.propertyName + ' ' + e.elapsedTime.toFixed(1)));
        d.ontransitionend = e => console.log('handler ' + (e instanceof TransitionEvent));
      </script>)html");
    xgu_tick(0.1);
    run("d.style.width = '90px';");
    for (int i = 2; i < 10; ++i) {
        xgu_tick(0.1 * i);
    }
    EXPECT_TRUE(logged("ended width 0.1")) << transcript();
    EXPECT_TRUE(logged("handler true"));
}

TEST_F(DomApiTest, BeforeAndAfterStayOutOfTheDom) {
    load(R"html(<style>
        #d::before { content: "<" attr(data-n) } #d::after { content: ">"; transition: opacity 100ms linear }
        #d.dim::after { opacity: 0 } #t::before { content: "ab" }
      </style><div id="d" data-n="1">x</div><span id="s">ab</span><br><span id="t">ab</span><script>
        const d = document.getElementById('d');
        d.addEventListener('transitionend', e => console.log('ended ' + e.target.id + ' ' + e.pseudoElement));
      </script>)html");
    EXPECT_EQ(eval("[d.childNodes.length, d.textContent, d.innerHTML, document.querySelectorAll('#d::before').length,"
                   " d.matches('#d::before')].join()"),
              "1,x,x,0,false");
    EXPECT_EQ(eval("getComputedStyle(d, '::before').content + getComputedStyle(d, ':after').content +"
                   " getComputedStyle(d).content"),
              "\"<1\"\">\"normal");
    EXPECT_EQ(eval("(d.setAttribute('data-n', '2'), getComputedStyle(d, '::before').content)"), "\"<2\"");
    EXPECT_EQ(eval("(w => Math.round(w('t') / w('s')))(id => document.getElementById(id).getBoundingClientRect().width)"),
              "2");
    xgu_tick(0.1);
    run("d.className = 'dim';");
    for (int i = 2; i < 10; ++i) {
        xgu_tick(0.1 * i);
    }
    EXPECT_TRUE(logged("ended d ::after")) << transcript();
}

TEST_F(DomApiTest, DispatchEventSaysWhetherTheDefaultIsPrevented) {
    load(R"html(<div id="d"></div><script>
        const d = document.getElementById('d');
        d.addEventListener('x', e => e.preventDefault());
      </script>)html");
    EXPECT_EQ(eval("d.dispatchEvent(new Event('x', { cancelable: true })) + ' ' + d.dispatchEvent(new Event('x'))"),
              "false true");
    EXPECT_EQ(eval("(() => { try { d.dispatchEvent({ type: 'x' }); } catch (e) { return e.name; } })()"), "TypeError");
}

TEST_F(DomApiTest, ListenersHaveOptionsAndMayBeObjects) {
    load(R"html(<div id="d"><b id="b"></b></div><script>
        const d = document.getElementById('d'), b = document.getElementById('b');
        const seen = [];
        const object = { name: 'object', handleEvent(e) { seen.push(this.name); } };
        d.addEventListener('x', object);
        d.addEventListener('x', object);
        d.addEventListener('x', () => seen.push('capture'), { capture: true, passive: true });
        d.addEventListener('x', () => seen.push('once'), { once: true });
        const fire = () => b.dispatchEvent(new Event('x', { bubbles: true }));
        fire(); fire();
        d.removeEventListener('x', object);
        fire();
      </script>)html");
    EXPECT_EQ(eval("seen.join()"), "capture,object,once,capture,object,capture");
}

TEST_F(DomApiTest, HandlersComeFromAttributesAndProperties) {
    load(R"html(<button id="b" onclick="seen.push('attribute ' + this.id + ' ' + event.type)">x</button>
      <script>
        const seen = [];
        const b = document.getElementById('b');
      </script>)html");
    run("b.click();");
    EXPECT_EQ(eval("seen.join()"), "attribute b click");
    run("seen.length = 0; b.onclick = () => { seen.push('property'); }; b.click();");
    EXPECT_EQ(eval("seen.join() + ' ' + typeof b.onclick"), "property function");
    run("seen.length = 0; b.onclick = null; b.click();");
    EXPECT_EQ(eval("seen.length + ' ' + b.onclick"), "0 null");
    run("b.setAttribute('onclick', 'seen.push(1); return false');"
        "b.addEventListener('click', e => seen.push(e.defaultPrevented)); b.click();");
    EXPECT_EQ(eval("seen.join()"), "1,true");
    run("seen.length = 0; b.removeAttribute('onclick'); b.click();");
    EXPECT_EQ(eval("seen.join()"), "false");
}

TEST_F(DomApiTest, AHandlerThatDoesNotCompileIsReported) {
    load(R"html(<button id="b" onclick="this is wrong">x</button>)html");
    run("document.getElementById('b').click();");
    EXPECT_TRUE(logged("SyntaxError")) << transcript();
}

TEST_F(DomApiTest, TheWindowHearsThatThePageIsLoaded) {
    load(R"html(<body onload="order.push('body')"><script>
        var order = [document.readyState];
        document.addEventListener('DOMContentLoaded', () => order.push('content'));
        window.addEventListener('load', function () { order.push(this === window ? 'window' : 'something else'); });
      </script></body>)html");
    EXPECT_EQ(eval("order.join() + ' ' + document.readyState"), "loading,content,body,window complete");
}

TEST_F(DomApiTest, TheWindowHearsOfItsSize) {
    load(R"html(<script>
        console.log('=> ' + innerWidth + 'x' + innerHeight + ' @' + devicePixelRatio);
        window.onresize = () => console.log('resized to ' + window.innerWidth + 'x' + innerHeight);
      </script>)html");
    EXPECT_TRUE(logged("=> 200x200 @1")) << transcript();
    xgu_tick(0.1);
    EXPECT_FALSE(logged("resized"));
    ASSERT_EQ(xgu_view_resize(view_, 300, 100, 2.0f), XGU_OK);
    xgu_tick(0.2);
    xgu_tick(0.3);
    EXPECT_EQ(count("resized to 150x50"), 1) << transcript();
}

TEST_F(DomApiTest, ScrollingByScriptIsHeardInTheNextFrame) {
    load(R"html(<div id="s" style="width:100px;height:50px;overflow-y:scroll"><div style="height:500px"></div></div>
      <script>
        const s = document.getElementById('s');
        s.addEventListener('scroll', () => console.log('scrolled to ' + s.scrollTop));
        s.scrollTop = 10;
        s.scrollTop = 30;
      </script>)html");
    xgu_tick(0.1);
    xgu_tick(0.2);
    EXPECT_EQ(count("scrolled to 30"), 1) << transcript();
    EXPECT_EQ(count("scrolled to"), 1) << "one event for a frame";
}

// --- window ------------------------------------------------------------------------------------------

TEST_F(DomApiTest, TheUsualGlobalsAreThere) {
    load("<script>const micro = [];</script>");
    EXPECT_EQ(eval("[window === globalThis, self === window, document.defaultView === window,"
                   " typeof navigator.userAgent].join()"),
              "true,true,true,string");
    run("queueMicrotask(() => micro.push('micro')); micro.push('sync');");
    EXPECT_EQ(eval("micro.join()"), "sync,micro");
    EXPECT_EQ(eval("(o => { const c = structuredClone(o); return c !== o && c.list !== o.list && JSON.stringify(c); })"
                   "({ list: [1, { a: 2 }] })"),
              R"({"list":[1,{"a":2}]})");
}

TEST_F(DomApiTest, StorageHoldsTextForThePage) {
    load("<p></p>");
    run("localStorage.clear(); localStorage.setItem('volume', 7); localStorage.name = 'x';");
    EXPECT_EQ(eval("localStorage.getItem('volume') + localStorage.volume.length + localStorage.getItem('none') +"
                   " localStorage.length + localStorage.key(1)"),
              "71null2name");
    run("localStorage.removeItem('volume'); delete localStorage.name;");
    EXPECT_EQ(eval("localStorage.length + ' ' + (localStorage === window.localStorage) + ' ' + sessionStorage.length"),
              "0 true 0");
}

TEST_F(DomApiTest, WhatIsMissingIsSaidOnce) {
    load("<p></p>");
    EXPECT_EQ(eval("typeof fetch + typeof fetch + typeof location"), "undefinedundefinedundefined");
    EXPECT_EQ(count("fetch is not available"), 1) << transcript();
    run("window.fetch = () => 'mine';");
    EXPECT_EQ(eval("fetch()"), "mine") << "a page may bring its own";
    run("document.addEventListener('pointerdown', () => {}); document.addEventListener('pointerdown', () => {});");
    EXPECT_EQ(count("listen to \"mousedown\""), 1) << transcript();
}

// --- scripts that interfere ---------------------------------------------------------------------------

TEST_F(DomApiTest, AnArgumentMayMoveTheNodesItIsMeantFor) {
    // toString() runs script, and that script takes the tree apart.
    for (const char* call : {"a.before(x)", "a.after(x)", "a.replaceWith(x)", "p.prepend(x)", "p.append(x)",
                             "p.replaceChildren(x)", "a.insertAdjacentHTML('afterend', x)",
                             "a.insertAdjacentText('beforebegin', x)", "a.outerHTML = x", "a.innerHTML = x",
                             "p.textContent = x", "a.setAttribute('id', x)", "a.className = x", "a.title = x"}) {
        load("<div id=\"p\"><i id=\"a\">a</i><b id=\"b\">b</b></div>");
        run(std::string("{ let a = document.getElementById('a'), p = document.getElementById('p');"
                        " const x = { toString() { a.remove(); p.innerHTML = ''; p.remove(); return 'text'; } };"
                        " try { ") +
            call + "; } catch (error) {} a = p = null; console.log('survived'); }");
        EXPECT_EQ(count("survived"), 1) << call << "\n" << transcript();
        std::lock_guard lock(g_logMutex);
        g_logs.clear();
    }
}

// The scripts of the engine use the built-in prototypes, which a page may change.
TEST_F(DomApiTest, ARectangleIsAPlainObject) {
    load("<div id='a' style='position:absolute;left:10px;top:20px;width:30px;height:40px'></div>");
    run("const a = document.getElementById('a'); const r = a.getBoundingClientRect(); const q = a.getBoundingClientRect();");
    EXPECT_EQ(eval("JSON.stringify(r)"),
              R"({"x":10,"y":20,"width":30,"height":40,"top":20,"right":40,"bottom":60,"left":10})");
    EXPECT_EQ(eval("[Object.getPrototypeOf(r) === Object.prototype, r !== q, (r.x = 5, r.extra = 1, q.x), 'extra' in q,"
                   "Object.keys({ ...a.getClientRects()[0] }).length].join()"),
              "true,true,10,false,8");
}

TEST_F(DomApiTest, TheBlankWhereALineEndsIsNotInARectangleOfAnElement) {
    load("<body style='font: 12px Consolas'><span id='line'>span over</span>"
         "<div id='box'><span id='wrapped'>span over it</span></div></body>");
    run("const rects = (id) => document.getElementById(id).getClientRects(); const line = rects('line')[0].width;"
        "const box = document.getElementById('box'); box.style.width = Math.ceil(line) + 'px';"
        "const widths = () => { const all = rects('wrapped'); return [all.length, Math.round(all[0].width - line)].join(' '); };");
    EXPECT_EQ(eval("widths()"), "2 0");
    run("box.style.whiteSpace = 'pre-wrap'");
    EXPECT_NE(eval("widths()"), "2 0") << "there it is a letter as any other";
}

// An atom lives as long as the process, so only a name that something has may get one.
TEST_F(DomApiTest, LookingForWhatIsNotThereLeavesNothingBehind) {
    load("<div id='box' class='a b'><p id='p' data-x='1'></p></div>");
    run("const box = document.getElementById('box'); const fragment = new DocumentFragment();"
        "fragment.append(document.createElement('p')); const nop = () => {};"
        "let found = 0; const no = value => { found += value === null || value === undefined || value === false ||"
        " value?.length === 0 ? 0 : 1; };"
        "function look(name) {"
        "  no(document.getElementById(name)); no(fragment.getElementById(name));"
        "  no(document.getElementsByClassName(name)); no(document.getElementsByClassName('a ' + name));"
        "  no(document.getElementsByTagName(name));"
        "  no(document.querySelector('#' + name)); no(document.querySelectorAll('.' + name));"
        "  no(box.matches('#' + name)); no(box.closest('.' + name));"
        "  no(document.querySelector('#box > p#' + name + ', p .' + name)); no(box.matches('div.' + name));"
        "  no(document.querySelector('[' + name + ']')); no(document.querySelector(name + ' p'));"
        "  no(box.closest('.a:is(.' + name + ', #' + name + ')')); no(!box.matches('.a:not(.' + name + ')'));"
        "  no(box.hasAttribute(name)); no(box.getAttribute(name)); no(box.removeAttribute(name));"
        "  no(box.dataset[name]); no(name in box.dataset); delete box.dataset[name];"
        "  no(box.classList.contains(name)); no(box.classList.remove(name)); no(box.classList.toggle(name, false));"
        "  no(box.classList.replace(name, 'c')); no(box.removeEventListener(name, nop));"
        "}"
        "look('warm-up');");
    const size_t before = xgu::Atom::internedCount();
    run("for (let i = 0; i < 100; ++i) { look('Missing-' + i); }");
    EXPECT_LE(xgu::Atom::internedCount(), before + 5) << "each of 100 names was asked for in 26 ways";
    EXPECT_EQ(eval("found"), "0");

    // What is there is found as before, by the same calls.
    run("box.id = 'Missing-7'; box.className = 'Missing-8 a'; box.setAttribute('MISSING-9', 'x');"
        "box.dataset.missingTen = 'y';");
    EXPECT_EQ(eval("[document.getElementById('Missing-7') === box, document.querySelector('#Missing-7') === box,"
                   "document.querySelectorAll('.Missing-8').length, document.getElementsByClassName('a Missing-8').length,"
                   "document.getElementsByTagName('P').length, box.getAttribute('Missing-9'), box.dataset.missingTen,"
                   "box.classList.contains('Missing-8'), box.classList.replace('Missing-8', 'Missing-11'), box.classList.contains('Missing-11'), box.classList.length]"
                   ".join()"),
              "true,true,1,1,1,x,y,true,true,true,2");
    run("box.className = 'Missing-8 a';");
    EXPECT_EQ(eval("[box.matches('div.Missing-8'), box.matches('.a:not(.Missing-8)'), box.matches('[Missing-9]')].join()"),
              "true,false,true")
        << "the same texts were asked for while nothing had the names";
    EXPECT_EQ(eval("(() => { try { box.matches('.Missing-50 >'); return 'none'; } catch (e) { return e.name; } })()"),
              "SyntaxError");
    EXPECT_EQ(eval("(() => { try { document.querySelector('#1st'); return 'none'; } catch (e) { return e.name; } })()"),
              "SyntaxError");
    EXPECT_EQ(eval("document.getElementById('')"), "null");
}

// The positions of many siblings are kept from one call to the next.
TEST_F(DomApiTest, PositionsAreCountedAgainWhenTheTreeChanges) {
    load("<ul id='list'></ul><script>const list = document.getElementById('list');"
         "const fill = parent => { for (let i = 0; i < 40; ++i) parent.append(document.createElement('li')); };"
         "const at = (node, n) => [node.matches(`:nth-child(${n})`), node.matches(`:nth-last-child(${41 - n})`),"
         "                         node.closest(`li:nth-of-type(${n})`) === node].join();"
         "fill(list);</script>");
    const auto everyRow = [this](const std::string& parent) {
        return eval("[...new Set([..." + parent + ".children].map((row, i) => at(row, i + 1)))].join(' ')");
    };
    EXPECT_EQ(everyRow("list"), "true,true,true");
    EXPECT_EQ(everyRow("list"), "true,true,true");
    run("list.prepend(list.lastChild);");
    EXPECT_EQ(everyRow("list"), "true,true,true") << "a row moved to the front";
    run("list.children[5].remove(); list.children[9].after(document.createElement('li'));");
    EXPECT_EQ(everyRow("list"), "true,true,true") << "one went, and another came";
    run("list.replaceChildren(); fill(list);");
    EXPECT_EQ(everyRow("list"), "true,true,true");

    // Trees outside of the document, made and dropped, may get the addresses of others.
    run("const seen = new Set(); for (let round = 0; round < 50; ++round) {"
        "  const loose = document.createElement('ol'); fill(loose);"
        "  [...loose.children].forEach((row, i) => seen.add(at(row, i + 1)));"
        "  loose.firstChild.remove(); loose.append(document.createElement('li'));"
        "  [...loose.children].forEach((row, i) => seen.add(at(row, i + 1))); }");
    EXPECT_EQ(eval("[...seen].join(' ')"), "true,true,true");
}

TEST_F(DomApiTest, ReadingAUrlMayTakeItsAttributeAway) {
    load(R"html(<a id="a" href="somewhere-quite-far-away.html" title="another-attribute-of-the-same-size"></a>
      <script>const a = document.getElementById('a');</script>)html");
    run("const replace = String.prototype.replace;"
        "String.prototype.replace = function () { a.removeAttribute('href'); throw new Error('no'); };"
        "const href = a.href; String.prototype.replace = replace;");
    EXPECT_EQ(eval("href + ' ' + a.hasAttribute('href')"), "somewhere-quite-far-away.html false") << transcript();
}

TEST_F(DomApiTest, ClassNamesAreReadBeforeTheListIsChanged) {
    load(R"html(<div id="a" class="old"></div><script>const a = document.getElementById('a');</script>)html");
    run("a.classList.add('x', { toString() { a.className = 'new'; return 'y'; } });");
    EXPECT_EQ(eval("a.className"), "new x y");
    run("a.classList.remove('x', { toString() { a.className += ' z'; return 'y'; } });");
    EXPECT_EQ(eval("a.className"), "new z");
}

TEST_F(DomApiTest, AnErrorInAnArgumentReachesTheCaller) {
    load("<p id=\"p\"></p>");
    run("const p = document.getElementById('p'), bad = { toString() { throw new Error('boom'); } };"
        "const caught = f => { try { f(); return 'nothing'; } catch (error) { return error.message; } };");
    EXPECT_EQ(eval("[() => p.setAttribute('a', bad), () => p.append(bad), () => p.title = bad,"
                   " () => p.classList.add(bad), () => document.createElement(bad), () => p.style.color = bad,"
                   " () => p.closest(bad)].map(caught).join()"),
              "boom,boom,boom,boom,boom,boom,boom");
    EXPECT_EQ(eval("p.outerHTML"), "<p id=\"p\"></p>") << "nothing has changed";
}

TEST_F(DomApiTest, StoppingAtTheTargetKeepsTheOtherListenersOut) {
    load("<p id=\"p\"></p>");
    run("const p = document.getElementById('p'), heard = [];"
        "p.addEventListener('x', () => heard.push('bubble'));"
        "p.addEventListener('x', event => { heard.push('capture'); event.stopPropagation(); }, true);"
        "p.addEventListener('x', () => heard.push('capture 2'), true);"
        "p.dispatchEvent(new Event('x'));");
    EXPECT_EQ(eval("heard.join()"), "capture,capture 2");
}

// --- click and focus from a script --------------------------------------------------------------------

TEST_F(DomApiTest, AClickListenerMayClickItsOwnElement) {
    load("<div id=\"row\"><input type=\"checkbox\" id=\"c\"></div>");
    run("const c = document.getElementById('c'), row = document.getElementById('row'); let clicks = 0;"
        "row.addEventListener('click', () => { ++clicks; c.click(); }); row.click();");
    EXPECT_EQ(eval("clicks + ' ' + c.checked"), "2 true") << transcript();
}

TEST_F(DomApiTest, AClickEventFromAScriptDoesWhatAClickDoes) {
    load("<label id=\"l\"><input type=\"checkbox\" id=\"c\"></label>");
    run("const c = document.getElementById('c'), heard = [];"
        "for (const type of ['click', 'input', 'change']) c.addEventListener(type, () => heard.push(type));");
    EXPECT_EQ(eval("c.dispatchEvent(new MouseEvent('click', { bubbles: true, cancelable: true })) + ' ' + c.checked"),
              "true true");
    EXPECT_EQ(eval("heard.join()"), "click,input,change");
}

TEST_F(DomApiTest, APreventedClickLeavesACheckboxAsItWas) {
    load("<input type=\"checkbox\" id=\"c\">");
    run("const c = document.getElementById('c');"
        "c.addEventListener('click', event => { event.preventDefault(); c.checked = false; }); c.click();");
    EXPECT_EQ(eval("c.checked"), "false");
}

TEST_F(DomApiTest, OnlyWhatIsShownAndFocusableTakesTheFocus) {
    load(R"html(<input id="a"><div id="plain"></div><div id="tab" tabindex="-1"></div>
      <div style="display:none"><input id="inside"></div><input id="hidden" style="visibility:hidden">)html");
    run("const focusOn = id => { document.getElementById(id).focus(); return document.activeElement.id; };");
    EXPECT_EQ(eval("['a', 'plain', 'inside', 'hidden', 'tab'].map(focusOn).join()"), "a,a,a,a,tab");
    EXPECT_EQ(eval("(document.getElementById('inside').parentNode.style.display = 'block', focusOn('inside'))"),
              "inside")
        << "shown a moment ago";
}

TEST_F(DomApiTest, WhatIsHiddenLosesTheFocus) {
    load("<div id=\"menu\"><input id=\"a\"></div>");
    run("const a = document.getElementById('a'); a.addEventListener('blur', () => console.log('blurred'));"
        "a.focus(); document.getElementById('menu').style.display = 'none';");
    xgu_tick(0.1);
    EXPECT_EQ(count("blurred"), 1) << transcript();
    EXPECT_EQ(eval("document.activeElement === document.body"), "true");
}

TEST_F(DomApiTest, ABlurListenerHasTheLastWord) {
    load("<input id=\"a\"><input id=\"b\">");
    run("const a = document.getElementById('a'), b = document.getElementById('b'), heard = [];"
        "for (const type of ['focus', 'blur']) for (const e of [a, b])"
        "  e.addEventListener(type, () => heard.push(type + ' ' + e.id));"
        "a.addEventListener('blur', () => { heard.push(document.activeElement === document.body); a.focus(); });"
        "a.focus(); b.focus();");
    EXPECT_EQ(eval("document.activeElement.id + ': ' + heard.join()"), "a: focus a,blur a,true,focus a");
}

// --- what frameworks need -----------------------------------------------------------------------------

TEST_F(DomApiTest, ATemplateHoldsItsContentApart) {
    load("<template id=\"t\"><li class=\"row\">1</li><li>2</li></template><ul id=\"list\"></ul>");
    run("const t = document.getElementById('t'), list = document.getElementById('list');");
    EXPECT_EQ(eval("[t instanceof HTMLTemplateElement, t.childNodes.length, t.content.children.length,"
                   " document.querySelector('li') === null, t.content === t.content].join()"),
              "true,0,2,true,true");
    EXPECT_EQ(eval("t.innerHTML"), R"(<li class="row">1</li><li>2</li>)");
    run("list.append(t.content.cloneNode(true)); list.append(t.content.cloneNode(true));");
    EXPECT_EQ(eval("list.querySelectorAll('li').length + ' ' + t.content.children.length"), "4 2");
    EXPECT_EQ(eval("t.cloneNode(true).outerHTML === t.outerHTML"), "true");
    run("t.innerHTML = '<b>new</b>';");
    EXPECT_EQ(eval("t.content.firstChild.tagName + t.childNodes.length"), "B0");
    run("const made = document.createElement('template'); made.innerHTML = '<tr><td>cell</td></tr>';");
    EXPECT_EQ(eval("made.content.querySelector('td').textContent"), "cell") << transcript();
}

TEST_F(DomApiTest, EventsAreCreatedTheOldWayToo) {
    load("<p id=\"p\"></p>");
    run("const p = document.getElementById('p'), heard = [];"
        "p.addEventListener('x', event => heard.push(event.type, event.bubbles, event.cancelable, event.detail));"
        "const plain = document.createEvent('HTMLEvents'); plain.initEvent('x', true, false); p.dispatchEvent(plain);"
        "const custom = document.createEvent('CustomEvent'); custom.initCustomEvent('x', false, true, 7);"
        "p.dispatchEvent(custom);");
    EXPECT_EQ(eval("heard.join()"), "x,true,false,,x,false,true,7");
    EXPECT_EQ(eval("(() => { try { document.createEvent('nonsense'); } catch (error) { return error.name; } })()"),
              "NotSupportedError");
}

TEST_F(DomApiTest, NodesAreCreatedWithNew) {
    load("<p id=\"p\" title=\"t\"></p>");
    run("const p = document.getElementById('p'), fragment = new DocumentFragment();"
        "fragment.append(new Text('text'), new Comment('note'), new Text()); p.append(fragment);");
    EXPECT_EQ(eval("p.innerHTML + p.childNodes.length + (p.firstChild instanceof Text)"), "text<!--note-->3true");
    EXPECT_EQ(eval("[...p.attributes].map(a => a.name + '=' + a.value).join()"), "id=p,title=t");
    EXPECT_EQ(eval("p instanceof SVGElement"), "false");
}

TEST_F(DomApiTest, ComputedStylesExistInsideWhatIsHidden) {
    load(R"html(<style>#menu { display: none; font-size: 20px; --gap: 7px }
                       #item { transition: opacity 0.3s; padding-left: var(--gap); width: 2em }</style>
                <div id="menu"><p><b id="item">x</b></p></div>)html");
    const std::string style = "getComputedStyle(document.getElementById('item'))";
    EXPECT_EQ(eval(style + ".transitionDuration"), "0.3s");
    EXPECT_EQ(eval(style + ".paddingLeft"), "7px");
    EXPECT_EQ(eval(style + ".fontSize"), "20px");
    EXPECT_EQ(eval(style + ".getPropertyValue('--gap')"), "7px");
    EXPECT_EQ(eval("getComputedStyle(document.createElement('p')).display"), "");
}

TEST_F(DomApiTest, ComputedStyleOfAGridGivesTheSizesOfItsTracks) {
    load(R"html(<div id="g"><i></i><i id="i"></i><i></i></div>
      <style>#g { display: grid; grid-template-columns: [a] 50px repeat(auto-fill, 40px) [b]; width: 200px;
                   grid-auto-rows: 15px }
             #i { grid-area: 2 / 3; }</style>
      <script>const g = document.getElementById('g'); const i = document.getElementById('i');</script>)html");
    EXPECT_EQ(eval("getComputedStyle(document.createElement('div')).gridTemplateColumns"), "")
        << "an element outside the document has no style";
    run("g.style.gridTemplateColumns = '[a] 50px repeat(auto-fill, 40px) [b]';");
    EXPECT_EQ(eval("(g.getBoundingClientRect(), getComputedStyle(g).gridTemplateColumns)"),
              "[a] 50px 40px 40px 40px [b]")
        << "three repetitions fit into 200px, written out, with the names of the lines";
    EXPECT_EQ(eval("getComputedStyle(g).gridTemplateRows"), "15px 15px") << "implicit rows count too";
    EXPECT_EQ(eval("g.style.gridTemplateColumns"), "[a] 50px repeat(auto-fill, 40px) [b]");
    EXPECT_EQ(eval("getComputedStyle(i).gridArea + ' | ' + getComputedStyle(i).gridColumn"), "2 / 3 | 3");
    EXPECT_EQ(eval("getComputedStyle(i).justifySelf + ' ' + getComputedStyle(g).justifyItems + ' ' +"
                   " getComputedStyle(g).justifyContent + ' ' + getComputedStyle(g).display"),
              "auto normal normal grid");
}
