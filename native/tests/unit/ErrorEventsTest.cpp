// The errors nobody caught: the `error`, `unhandledrejection` and
// `rejectionhandled` events of the window, window.onerror and reportError().

#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace {

std::mutex g_logMutex;
std::vector<std::string> g_logs;

void captureLog(void*, int, const char* message) {
    std::lock_guard lock(g_logMutex);
    g_logs.emplace_back(message ? message : "");
}

// Stands for the lack of memory, which any function of the engine may meet.
void failingLog(void* user, int level, const char* message) {
    if (std::strstr(message, "fail now")) {
        throw std::bad_alloc();
    }
    captureLog(user, level, message);
}

class ErrorEventsTest : public ::testing::Test {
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
        desc.name = "error-events-test";
        view_ = xgu_view_create(&desc);
        ASSERT_NE(view_, XGU_INVALID_VIEW);
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_log_callback(nullptr, nullptr);
    }

    // A page whose scripts have log(...) for what they saw, joined by spaces.
    void load(const std::string& html) {
        const std::string page = "<script>const log = (...what) => console.log('saw: ' + what.join(' '));</script>" + html;
        ASSERT_EQ(xgu_view_load_html(view_, page.c_str(), nullptr), XGU_OK);
        frames(2);
    }

    void run(const std::string& script) {
        ASSERT_EQ(xgu_view_execute_js(view_, script.c_str(), nullptr), XGU_OK);
        frames(2);
    }

    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            clock_ += 1.0 / 60.0;
            xgu_tick(clock_);
        }
    }

    static int count(const std::string& needle) {
        std::lock_guard lock(g_logMutex);
        int found = 0;
        for (const std::string& line : g_logs) {
            found += line.find(needle) != std::string::npos ? 1 : 0;
        }
        return found;
    }

    static std::string transcript() {
        std::lock_guard lock(g_logMutex);
        std::string all;
        for (const std::string& line : g_logs) {
            all += line + "\n";
        }
        return all;
    }

    xgu_view_id view_ = XGU_INVALID_VIEW;
    double clock_ = 0.0;
};

} // namespace

TEST_F(ErrorEventsTest, TheWindowHearsOfAnErrorAndTheLogStillHasIt) {
    load(R"html(<script>
      window.addEventListener('error', function (e) {
        log(e.constructor.name, e instanceof Event, this === window, e.cancelable, e.bubbles, e.isTrusted);
        log(e.message, e.lineno, e.colno, e.error.name, e.filename.length > 0);
      });
      </script><script>

  null.missing;</script>)html");
    EXPECT_EQ(count("saw: ErrorEvent true true true false true"), 1) << transcript();
    EXPECT_EQ(count("saw: Uncaught TypeError: Cannot read properties of null (reading 'missing') 3 8 TypeError true"), 1)
        << transcript();
    EXPECT_EQ(count("Uncaught TypeError: Cannot read properties of null (reading 'missing')\n    at "), 1)
        << transcript();
}

TEST_F(ErrorEventsTest, EveryWayIntoAScriptIsCovered) {
    load(R"html(<body><b id="b"></b><script>
      window.addEventListener('error', e => { log(e.error); e.preventDefault(); });
      const b = document.getElementById('b');
      setTimeout(() => { throw 'timer'; }, 0);
      requestAnimationFrame(() => { throw 'animation frame'; });
      queueMicrotask(() => { throw 'microtask'; });
      b.addEventListener('ping', () => { throw 'listener'; });
      b.addEventListener('ping', { handleEvent() { throw 'handleEvent'; } });
      b.addEventListener('ping', { get handleEvent() { throw 'getter of handleEvent'; } });
      b.onclick = () => { throw 'handler'; };
      new ResizeObserver(() => { throw 'resize observer'; }).observe(document.body);
      Unity.on('hello', () => { throw 'message of the game'; });
      Unity.watch('hp', () => { throw 'state of the game'; });
      matchMedia('(max-width: 150px)').addEventListener('change', () => { throw 'media query'; });
      b.dispatchEvent(new Event('ping'));
      b.click();
      try { reportError('reported'); log('went on'); } catch { log('threw'); }
      throw 'script';
    </script></body>)html");
    ASSERT_EQ(xgu_view_send_event(view_, "hello", "null"), XGU_OK);
    ASSERT_EQ(xgu_view_set_state(view_, "hp", "5"), XGU_OK);
    ASSERT_EQ(xgu_view_resize(view_, 200, 100, 1.0f), XGU_OK);
    frames(3);
    ASSERT_EQ(xgu_view_execute_js(view_, "throw 'from the host';", nullptr), XGU_OK);
    ASSERT_EQ(xgu_view_execute_js(view_, "this does not compile", nullptr), XGU_OK);
    frames(2);
    for (const char* what :
         {"timer", "animation frame", "microtask", "listener", "handleEvent", "getter of handleEvent", "handler",
          "message of the game", "media query", "reported", "went on", "script", "from the host",
          "SyntaxError: Unexpected identifier 'does'"}) {
        EXPECT_EQ(count(std::string("saw: ") + what), 1) << what << "\n" << transcript();
    }
    EXPECT_GE(count("saw: resize observer"), 1);
    EXPECT_GE(count("saw: state of the game"), 1);
    EXPECT_EQ(count("Uncaught"), 0) << "every one of them was prevented\n" << transcript();
}

TEST_F(ErrorEventsTest, OnerrorTakesTheFivePartsAndTrueSilencesTheLog) {
    load(R"html(<script>
      window.onerror = function (message, source, line, column, error) {
        log(arguments.length, message, line, error.message, this === window);
        return error.message === 'quiet';
      };
    </script>)html");
    run("throw new Error('loud');");
    run("throw new Error('quiet');");
    EXPECT_EQ(count("saw: 5 Uncaught Error: loud 1 loud true"), 1) << transcript();
    EXPECT_EQ(count("saw: 5 Uncaught Error: quiet 1 quiet true"), 1) << transcript();
    EXPECT_EQ(count("Uncaught Error: loud\n    at"), 1);
    EXPECT_EQ(count("Uncaught Error: quiet\n    at"), 0);
    // An event a page has made itself: an ErrorEvent is taken apart, any other is not.
    run("log(window.dispatchEvent(new ErrorEvent('error', { message: 'made', lineno: 1, error: { message: 'quiet' },"
        " cancelable: true })));");
    EXPECT_EQ(count("saw: 5 made 1 quiet true"), 1) << transcript();
    EXPECT_EQ(count("saw: false"), 1) << transcript();
    run("window.onerror = (e, ...more) => { log(e.type, more.length); return true; };"
        "log(window.dispatchEvent(new Event('error', { cancelable: true })));");
    EXPECT_EQ(count("saw: error 0"), 1) << transcript();
    EXPECT_EQ(count("saw: true"), 1) << "only false prevents an ordinary event\n" << transcript();
}

TEST_F(ErrorEventsTest, TheHandlerOfBodyIsThatOfTheWindow) {
    load(R"html(<body onerror="log('attribute', event, lineno, error.message); return true;"></body>)html");
    run("throw new Error('boom');");
    EXPECT_EQ(count("saw: attribute Uncaught Error: boom 1 boom"), 1) << transcript();
    EXPECT_EQ(count("Uncaught Error: boom\n    at"), 0);
    run("log(typeof window.onerror, window.onerror === document.body.onerror);");
    EXPECT_EQ(count("saw: function true"), 1) << transcript();
}

// The picture that does not load is not an error of the script.
TEST_F(ErrorEventsTest, AnImageThatFailsDoesNotReachOnerror) {
    load(R"html(<script>window.onerror = () => { log('window'); };</script>
                <img src="missing.png" onerror="log('image', arguments.length)">)html");
    EXPECT_EQ(count("saw: image 1"), 1) << transcript();
    EXPECT_EQ(count("saw: window"), 0) << transcript();
}

TEST_F(ErrorEventsTest, AnErrorInTheHandlerIsLoggedOnce) {
    load(R"html(<script>
      let calls = 0;
      window.addEventListener('error', () => { ++calls; throw new Error('in the handler'); });
      window.addEventListener('error', () => { ++calls; missing(); });
    </script>)html");
    run("setTimeout(() => { throw new Error('first'); }, 0);");
    frames(5);
    run("log('calls', calls);");
    EXPECT_EQ(count("saw: calls 2"), 1) << transcript();
    EXPECT_EQ(count("Uncaught Error: in the handler"), 1) << transcript();
    EXPECT_EQ(count("Uncaught ReferenceError: missing is not defined"), 1) << transcript();
    EXPECT_EQ(count("Uncaught Error: first"), 1) << transcript();
}

TEST_F(ErrorEventsTest, ARejectionWithoutAHandlerIsHeard) {
    load(R"html(<script>
      window.addEventListener('unhandledrejection', e => {
        log(e.constructor.name, e.cancelable, e.promise instanceof Promise, e.reason.message);
        if (e.reason.message === 'quiet') { e.preventDefault(); }
      });
      Promise.reject(new Error('handled in time')).catch(() => {});
      (async () => { throw new Error('loud'); })();
      Promise.reject(new Error('quiet'));
    </script>)html");
    EXPECT_EQ(count("saw: PromiseRejectionEvent true true loud"), 1) << transcript();
    EXPECT_EQ(count("saw: PromiseRejectionEvent true true quiet"), 1) << transcript();
    EXPECT_EQ(count("Unhandled promise rejection: Error: loud"), 1) << transcript();
    EXPECT_EQ(count("Unhandled promise rejection: Error: quiet"), 0) << transcript();
    EXPECT_EQ(count("handled in time"), 0) << transcript();
    run("window.onunhandledrejection = e => { log('handler', e.reason); return false; }; Promise.reject('again');");
    EXPECT_EQ(count("saw: handler again"), 1) << transcript();
    EXPECT_EQ(count("Unhandled promise rejection: again"), 0) << transcript();
}

TEST_F(ErrorEventsTest, AHandlerThatComesLateIsHeardToo) {
    load(R"html(<script>
      window.addEventListener('rejectionhandled', e => log(e.type, e.cancelable, e.reason, e.promise === late));
      const late = Promise.reject('late');
    </script>)html");
    EXPECT_EQ(count("Unhandled promise rejection: late"), 1) << transcript();
    EXPECT_EQ(count("saw: rejectionhandled"), 0);
    run("late.catch(() => {});");
    EXPECT_EQ(count("saw: rejectionhandled false late true"), 1) << transcript();
    run("late.catch(() => {});");
    EXPECT_EQ(count("saw: rejectionhandled"), 1) << "said once";
}

TEST_F(ErrorEventsTest, AHandlerOfRejectionsThatRejectsIsNotCalledForEver) {
    load(R"html(<script>
      let calls = 0;
      window.addEventListener('unhandledrejection', async () => { ++calls; throw new Error('at once'); });
      window.addEventListener('unhandledrejection', async () => { ++calls; await null; throw new Error('later'); });
      window.addEventListener('error', async () => { throw new Error('in the handler of errors'); });
      Promise.reject(new Error('first'));
    </script>)html");
    frames(10);
    run("log('calls', calls);");
    EXPECT_EQ(count("saw: calls 2"), 1) << transcript();
    for (const char* what : {"first", "at once", "later"}) {
        EXPECT_EQ(count(std::string("Unhandled promise rejection: Error: ") + what), 1) << transcript();
    }
    // An error, whose handler rejects, whose handlers reject: each is told once.
    run("throw new Error('an error');");
    frames(10);
    run("log('then', calls);");
    EXPECT_EQ(count("saw: then 4"), 1) << transcript();
    EXPECT_EQ(count("Unhandled promise rejection: Error: in the handler of errors"), 1) << transcript();
}

// A reporter that fails after its handler has returned would run for ever inside of
// one frame, and hold up every view.
TEST_F(ErrorEventsTest, AHandlerThatFailsInAMicrotaskDoesNotStopTheFrame) {
    load(R"html(<script>
      let calls = 0;
      window.onerror = () => { ++calls; queueMicrotask(() => { throw new Error('the reporter'); }); return true; };
    </script>)html");
    run("throw new Error('first');");
    run("window.onerror = () => { log('heard'); return true; }; log('calls', calls);");
    EXPECT_EQ(count("saw: calls 100"), 1) << transcript();
    EXPECT_EQ(count("Uncaught Error: the reporter"), 1) << "the one after the last event";
    run("throw new Error('later');");
    EXPECT_EQ(count("saw: heard"), 1) << "the next frame starts anew";
}

// What a script has queued before it fails is not the doing of the error handler.
TEST_F(ErrorEventsTest, TheMicrotasksOfAFailedScriptHaveErrorsOfTheirOwn) {
    load(R"html(<script>
      window.addEventListener('error', e => log('error', e.error));
      window.addEventListener('unhandledrejection', e => log('rejection', e.reason));
      Promise.reject('a promise');
      queueMicrotask(() => { throw 'a microtask'; });
      throw 'the script';
    </script>)html");
    EXPECT_EQ(count("saw: error the script"), 1) << transcript();
    EXPECT_EQ(count("saw: error a microtask"), 1) << transcript();
    EXPECT_EQ(count("saw: rejection a promise"), 1) << transcript();
}

TEST_F(ErrorEventsTest, TheConstructorsAndReportErrorCheckTheirArguments) {
    load(R"html(<script>
      const name = f => { try { f(); return 'none'; } catch (e) { return e.name; } };
      const e = new ErrorEvent('error', { message: 'm', filename: 'f', lineno: 3, colno: 4, error: 5 });
      log(e.message, e.filename, e.lineno, e.colno, e.error, e.cancelable, String(e));
      const p = Promise.resolve();
      const r = new PromiseRejectionEvent('unhandledrejection', { promise: p, reason: 1 });
      log(r.promise === p, r.reason, String(r));
      log(name(() => new ErrorEvent()), name(() => new PromiseRejectionEvent('x')),
          name(() => new PromiseRejectionEvent('x', {})), name(() => reportError()));
      log(Object.keys(window).includes('ErrorEvent'), '__xguErrors' in window);
    </script>)html");
    EXPECT_EQ(count("saw: m f 3 4 5 false [object ErrorEvent]"), 1) << transcript();
    EXPECT_EQ(count("saw: true 1 [object PromiseRejectionEvent]"), 1) << transcript();
    EXPECT_EQ(count("saw: TypeError TypeError TypeError TypeError"), 1) << transcript();
    EXPECT_EQ(count("saw: false false"), 1) << transcript();
}

TEST_F(ErrorEventsTest, AnExceptionOfTheEngineIsAnErrorOfTheScript) {
    xgu_set_log_callback(&failingLog, nullptr);
    // From deep inside a script, from a listener that a native function calls, and from
    // the console of V8 itself, which the script does not hear of.
    load(R"html(<body><script>
      const deep = n => n > 0 ? deep(n - 1) + 1 : console.log('fail now');
      try { deep(20); } catch (e) { log(e instanceof Error, e.message); }
      document.body.addEventListener('ping', () => console.log('fail now'));
      [1, 2].forEach(() => document.body.dispatchEvent(new Event('ping')));
      console.table('fail now');
      log('went on');
      let frame = 0;
      requestAnimationFrame(function next() {
        for (let i = 0, sum = 0; i < 20000; ++i) {
          sum += document.body.childNodes.length;
        }
        if (++frame < 5) requestAnimationFrame(next); else console.log('fail now');
      });
      </script>)html");
    frames(10);
    run("log('still here', frame, document.body.tagName)");
    EXPECT_EQ(count("saw: true the engine failed in this call, see the log"), 1) << transcript();
    EXPECT_EQ(count("Uncaught Error: the engine failed in this call, see the log"), 3) << transcript();
    EXPECT_EQ(count("a function that a script has called: bad allocation"), 4) << transcript();
    EXPECT_EQ(count("a line of the console: bad allocation"), 1) << transcript();
    EXPECT_EQ(count("saw: went on"), 1) << transcript();
    EXPECT_EQ(count("saw: still here 5 BODY"), 1) << transcript();
}
