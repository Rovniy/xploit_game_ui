#pragma once

#include "core/interfaces/IBridge.h"

#include <functional>
#include <memory>
#include <string_view>

namespace xgu {

class View;

// Per-view JavaScript engine. All methods run on the runtime thread (the same
// thread that owns the view's DOM); the default implementation is js::V8Runtime
// with one V8 isolate per view.
class IJavaScriptRuntime {
public:
    virtual ~IJavaScriptRuntime() = default;

    // Creates the engine instance (isolate, global object). Returns false when
    // the engine is unavailable; the view then runs without scripting.
    virtual bool initialize() = 0;
    virtual bool ready() const = 0;

    // Compiles and runs a classic script. Errors are reported through the log
    // sink as "Uncaught ..." with a stack trace; they never propagate.
    virtual void evaluate(std::string_view source, std::string_view origin) = 0;

    // Advance the page clock before running inserted scripts, pumping the
    // engine's message loop and dispatching timers and animation frames.
    virtual void tick(double timeSeconds) = 0;

    // After the frame is laid out and before it is painted: tells the page's
    // ResizeObservers what changed size. What their callbacks change is laid out
    // again before this returns. True when a callback ran.
    virtual bool deliverResizeObservations() { return false; }
    // True when an observed element has a size it has not reported yet, so a frame
    // has to come although the document has not changed. Asked only while layout
    // is up to date.
    virtual bool resizeObservationsDue() const { return false; }

    // Fires the `load` or `error` of the pictures whose src was set since the
    // last frame. The view asks before the `load` of the window, which waits for
    // them as in a browser.
    virtual void deliverImageEvents() {}

    // Hands the page one message the host queued: a Send to deliver to the
    // Unity.on listeners, or a Reply that settles a Unity.call promise.
    virtual void deliverBridgeMessage(const BridgeMessage& message) = 0;

    // Any thread, unlike the rest. Ends the script that is running, if any, and
    // lets no other one start; the host is done with the page.
    virtual void terminate() = 0;

    // Releases every engine object. Safe to call twice.
    virtual void dispose() = 0;
};

using JavaScriptRuntimeFactory = std::function<std::unique_ptr<IJavaScriptRuntime>(View&)>;

} // namespace xgu
