#pragma once

#include "core/interfaces/IJavaScriptRuntime.h"

#include <v8.h>

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace xgu {
class View;
}

namespace xgu::dom {
class Document;
}

namespace xgu::js {

class DomBindings;
class Inspector;
class Timers;
class UnityBindings;

// One V8 isolate + context per view. Runtime thread only, except for terminate().
class V8Runtime final : public IJavaScriptRuntime {
public:
    explicit V8Runtime(View& view);
    ~V8Runtime() override;

    bool initialize() override;
    bool ready() const override { return isolate_ != nullptr; }
    void evaluate(std::string_view source, std::string_view origin) override;
    void tick(double timeSeconds) override;
    bool deliverResizeObservations() override;
    void deliverImageEvents() override;
    bool resizeObservationsDue() const override;
    void deliverBridgeMessage(const BridgeMessage& message) override;
    void terminate() override;
    void dispose() override;

    View& view() const { return view_; }
    v8::Isolate* isolate() const { return isolate_; }
    DomBindings* domBindings() const { return dom_.get(); }
    UnityBindings* unityBindings() const { return unity_.get(); }
    Timers* timers() const { return timers_.get(); }
    Inspector* inspector() const { return inspector_.get(); }
    // The view's context; empty before initialize() or after dispose().
    v8::Local<v8::Context> context() const;

    // Calls a script function, reporting anything it throws the way an uncaught
    // error is reported. Event listeners and timers go through here so one bad
    // handler cannot break the frame. The outermost call drains the microtasks;
    // one that script made itself (el.click()) must not run them in the middle
    // of its caller's statement.
    void callFunction(v8::Local<v8::Function> function, v8::Local<v8::Value> thisValue, int argc,
                      v8::Local<v8::Value> argv[]);

    // Runs the queued promise reactions, then reports every rejection that is
    // still without a handler. Browsers wait for the microtasks the same way,
    // because a handler added later in the same turn (an awaiting caller, the
    // DevTools console) makes the rejection a handled one after all.
    // Does nothing while script is running.
    void performMicrotaskCheckpoint();

    // Exposes `document` (and the DOM interfaces) for this view's document.
    void installDom(dom::Document& document);

    // `reference` as an absolute URL against the document, the way the URL of
    // img.src or a.href reads; nullopt when it is not a URL.
    std::optional<std::string> resolveUrl(v8::Local<v8::Context> context, std::string_view reference);

    // The runtime that owns `isolate`, or nullptr.
    static V8Runtime* fromIsolate(v8::Isolate* isolate);

    // The same for a callback that script has called. Null also when the page has
    // been stopped for good. The script is told to end again then, and the callback
    // has to return at once: V8 forgets about the first time when the script ran
    // inside of a native call that catches exceptions, and a loop may be compiled
    // without looking for it at all.
    static V8Runtime* forScript(v8::Isolate* isolate);
    static bool isStopped(v8::Isolate* isolate);

    // Formats a JS value the way console.log does (strings raw, errors with stack,
    // objects as JSON, everything else via ToDetailString).
    std::string formatValue(v8::Local<v8::Context> context, v8::Local<v8::Value> value);

    static std::unique_ptr<IJavaScriptRuntime> create(View& view);

private:
    void limitStack();
    void endScriptAgain();
    static size_t nearHeapLimitCallback(void* data, size_t currentLimit, size_t initialLimit);
    void installGlobals(v8::Local<v8::Context> context);
    // URL and URLSearchParams, which are scripts of their own (builtins/*.js).
    void runBuiltins();
    void reportException(v8::TryCatch& tryCatch, v8::Local<v8::Context> context);
    static void consoleCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void promiseRejectCallback(v8::PromiseRejectMessage message);

    View& view_;
    std::unique_ptr<v8::ArrayBuffer::Allocator> allocator_;
    // Guards the isolate's end of life against terminate().
    std::mutex terminateMutex_;
    // No script runs in this isolate any more: the view is going away, or the
    // page used up its memory.
    std::atomic<bool> terminated_{false};
    int callDepth_ = 0; // how many of our own calls into script are on the stack
    v8::Isolate* isolate_ = nullptr;
    v8::Global<v8::Context> context_;
    v8::Global<v8::Function> emptyFunction_; // calling it makes V8 notice a termination
    v8::Global<v8::Function> urlConstructor_; // the built-in URL, for resolveUrl
    std::unique_ptr<DomBindings> dom_;
    std::unique_ptr<UnityBindings> unity_;
    std::unique_ptr<Timers> timers_;
    std::unique_ptr<Inspector> inspector_;
    struct PendingRejection {
        v8::Global<v8::Promise> promise;
        v8::Global<v8::Value> reason;
        v8::Global<v8::Message> message;
    };
    std::vector<PendingRejection> pendingRejections_;
};

} // namespace xgu::js
