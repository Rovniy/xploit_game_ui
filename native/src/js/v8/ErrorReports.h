#pragma once

#include <v8.h>

#include <string>
#include <string_view>
#include <vector>

namespace xgu::js {

class V8Runtime;

// What becomes of an error that nobody caught, and of a promise that was rejected
// while nobody listened. The window hears of it first (`error`,
// `unhandledrejection`, `rejectionhandled`), and unless the page prevents the
// default it goes to the log and to DevTools. One instance per isolate, owned by
// V8Runtime.
//
// A handler of these events may fail itself. An error in a handler of `error`, and
// a rejection in one of `unhandledrejection`, is logged and makes no event, or a
// broken handler would be called for ever. One that fails later, in a microtask it
// has queued, is an error like any other: the number of events in a frame ends that.
class ErrorReports {
public:
    ErrorReports(V8Runtime& runtime, v8::Isolate* isolate) : runtime_(runtime), isolate_(isolate) {}

    // reportError(), and what the built-in errors.js registers itself with.
    void install(v8::Local<v8::Context> context);
    void dispose();
    void beginFrame() { errorEvents_ = 0; }

    // An error that has ended a script or a callback.
    void uncaught(v8::Local<v8::Context> context, v8::Local<v8::Value> error, v8::Local<v8::Message> message);

    // V8 says that a promise was rejected without a handler, or got one after all.
    void promiseChanged(const v8::PromiseRejectMessage& message);
    // Reports what is still without a handler. After the microtasks, as in a browser:
    // they may add one.
    void deliverRejections(v8::Local<v8::Context> context);

    // What window.onerror is called with for `event`: message, file, line, column and
    // error. False when the event is not an ErrorEvent, and the handler gets that.
    bool handlerArguments(v8::Local<v8::Context> context, v8::Local<v8::Value> event, v8::Local<v8::Value> (&out)[5]);

private:
    struct Rejection {
        v8::Global<v8::Promise> promise;
        v8::Global<v8::Value> reason;
        v8::Global<v8::Message> message;
    };

    static void reportErrorCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void registerCallback(const v8::FunctionCallbackInfo<v8::Value>& info);

    // Makes an event with `maker` and dispatches it on the window, when somebody
    // listens. True when a handler has prevented the default.
    bool fire(v8::Local<v8::Context> context, std::string_view type, const v8::Global<v8::Function>& maker, bool& firing,
              int argc, v8::Local<v8::Value> argv[]);
    void report(v8::Local<v8::Context> context, Rejection& rejection);
    void remember(v8::Local<v8::Promise> promise);

    V8Runtime& runtime_;
    v8::Isolate* isolate_;
    // From errors.js.
    v8::Global<v8::Function> makeErrorEvent_;
    v8::Global<v8::Function> makeRejectionEvent_;
    v8::Global<v8::Function> handlerArguments_;
    bool firingError_ = false;
    bool firingRejection_ = false;
    int errorEvents_ = 0; // in this frame

    std::vector<Rejection> pending_;
    // Reported, and still without a handler. Weak: nobody can add one to a promise
    // that nobody has.
    std::vector<v8::Global<v8::Promise>> reported_;
    std::vector<v8::Global<v8::Promise>> handledLate_; // to be told in `rejectionhandled`
};

} // namespace xgu::js
