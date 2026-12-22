#include "js/v8/ErrorReports.h"

#include "core/Log.h"
#include "dom/Document.h"
#include "dom/Event.h"
#include "dom/EventTarget.h"
#include "js/v8/BindingSupport.h"
#include "js/v8/Inspector.h"
#include "js/v8/V8Runtime.h"

#include <algorithm>
#include <utility>

namespace xgu::js {
namespace {

// Rejections that were reported and could still be handled. A page that makes more
// hears nothing of the oldest.
constexpr size_t kMaxReported = 256;
// The `error` events of one frame. The errors after them are only logged.
constexpr int kMaxErrorEvents = 100;

ErrorReports* reportsOf(v8::Isolate* isolate) {
    V8Runtime* runtime = V8Runtime::forScript(isolate);
    return runtime ? runtime->errors() : nullptr;
}

} // namespace

void ErrorReports::install(v8::Local<v8::Context> context) {
    const std::pair<const char*, Callback> functions[] = {
        {"reportError", guarded<reportErrorCallback>},
        // Taken away by errors.js.
        {"__xguErrors", guarded<registerCallback>}};
    for (const auto& [name, callback] : functions) {
        v8::Local<v8::Function> function;
        if (v8::Function::New(context, callback, {}, 1, v8::ConstructorBehavior::kThrow).ToLocal(&function)) {
            function->SetName(toV8(isolate_, name));
            (void)context->Global()->DefineOwnProperty(context, toV8(isolate_, name), function, v8::DontEnum);
        }
    }
}

void ErrorReports::dispose() {
    makeErrorEvent_.Reset();
    makeRejectionEvent_.Reset();
    handlerArguments_.Reset();
    pending_.clear();
    reported_.clear();
    handledLate_.clear();
}

void ErrorReports::registerCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    ErrorReports* self = reportsOf(info.GetIsolate());
    if (self && info[0]->IsFunction() && info[1]->IsFunction() && info[2]->IsFunction()) {
        self->makeErrorEvent_.Reset(self->isolate_, info[0].As<v8::Function>());
        self->makeRejectionEvent_.Reset(self->isolate_, info[1].As<v8::Function>());
        self->handlerArguments_.Reset(self->isolate_, info[2].As<v8::Function>());
    }
}

void ErrorReports::reportErrorCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    if (info.Length() < 1) {
        throwTypeError(isolate, "Failed to execute 'reportError' on 'Window': 1 argument required, but only 0 present.");
        return;
    }
    if (ErrorReports* self = reportsOf(isolate)) {
        self->uncaught(isolate->GetCurrentContext(), info[0], v8::Exception::CreateMessage(isolate, info[0]));
    }
}

bool ErrorReports::fire(v8::Local<v8::Context> context, std::string_view type, const v8::Global<v8::Function>& maker,
                        bool& firing, int argc, v8::Local<v8::Value> argv[]) {
    DomBindings* bindings = runtime_.domBindings();
    dom::Document* document = bindings ? bindings->document() : nullptr;
    if (firing || maker.IsEmpty() || !document || !document->hasEventListener(Atom(type))) {
        return false;
    }
    firing = true;
    bool prevented = false;
    v8::Local<v8::Value> made;
    if (runtime_.callBuiltin(maker.Get(isolate_), argc, argv).ToLocal(&made)) {
        if (const RefPtr<dom::Event> event = DomBindings::unwrapEvent(made)) {
            const RefPtr<dom::Document> keep(document);
            event->trusted = true;
            prevented = !dom::dispatchEvent(*document, *event);
        }
    }
    firing = false;
    return prevented;
}

void ErrorReports::uncaught(v8::Local<v8::Context> context, v8::Local<v8::Value> error,
                            v8::Local<v8::Message> message) {
    std::string text;
    v8::Local<v8::Value> stack;
    if (v8::TryCatch::StackTrace(context, error).ToLocal(&stack) && stack->IsString()) {
        text = toUtf8(isolate_, stack);
    } else {
        text = runtime_.formatValue(context, error);
    }
    int line = 0;
    int column = 0;
    v8::Local<v8::Value> argv[5] = {toV8(isolate_, "Uncaught"), toV8(isolate_, ""), v8::Integer::New(isolate_, 0),
                                    v8::Integer::New(isolate_, 0), error};
    if (!message.IsEmpty()) {
        line = message->GetLineNumber(context).FromMaybe(0);
        column = message->GetStartColumn(context).FromMaybe(-1) + 1;
        argv[0] = message->Get();
        if (message->GetScriptResourceName()->IsString()) {
            argv[1] = message->GetScriptResourceName();
        }
        argv[2] = v8::Integer::New(isolate_, line);
        argv[3] = v8::Integer::New(isolate_, column);
        if (text.find("\n    at ") == std::string::npos) {
            text += " (" + toUtf8(isolate_, argv[1]) + ":" + std::to_string(line) + ":" + std::to_string(column) + ")";
        }
    }
    {
        // What the script queued before it failed runs after the handlers, when an
        // error in it is one of its own again.
        const V8Runtime::MicrotaskHold hold(runtime_);
        if (errorEvents_ < kMaxErrorEvents) {
            ++errorEvents_;
            if (fire(context, "error", makeErrorEvent_, firingError_, 5, argv)) {
                return;
            }
        }
    }
    Log::write(LogLevel::Error, "Uncaught " + text);
    if (Inspector* inspector = runtime_.inspector(); inspector && !V8Runtime::isStopped(isolate_)) {
        inspector->exceptionThrown(context, "Uncaught", error, message, text);
    }
}

// --- promises ------------------------------------------------------------------------

void ErrorReports::promiseChanged(const v8::PromiseRejectMessage& message) {
    const v8::Local<v8::Promise> promise = message.GetPromise();
    if (message.GetEvent() == v8::kPromiseHandlerAddedAfterReject) {
        if (std::erase_if(pending_, [&](const Rejection& rejection) { return rejection.promise == promise; }) > 0) {
            return;
        }
        const auto found = std::find(reported_.begin(), reported_.end(), promise);
        if (found != reported_.end()) {
            reported_.erase(found);
            handledLate_.emplace_back(isolate_, promise);
        }
        return;
    }
    if (message.GetEvent() != v8::kPromiseRejectWithNoHandler) {
        return;
    }
    Rejection rejection;
    rejection.promise.Reset(isolate_, promise);
    rejection.reason.Reset(isolate_, message.GetValue());
    // Made now, while the stack is the one that rejected.
    rejection.message.Reset(isolate_, v8::Exception::CreateMessage(isolate_, message.GetValue()));
    pending_.push_back(std::move(rejection));
}

void ErrorReports::deliverRejections(v8::Local<v8::Context> context) {
    // Inside of a handler of these events only what it has rejected is left, which
    // makes no event; the rest waits for the end of the round that called it.
    if (!firingRejection_) {
        for (v8::Global<v8::Promise>& handled : std::exchange(handledLate_, {})) {
            const v8::Local<v8::Promise> promise = handled.Get(isolate_);
            v8::Local<v8::Value> argv[3] = {toV8(isolate_, "rejectionhandled"), promise, promise->Result()};
            fire(context, "rejectionhandled", makeRejectionEvent_, firingRejection_, 3, argv);
        }
    }
    for (Rejection& rejection : std::exchange(pending_, {})) {
        if (V8Runtime::isStopped(isolate_)) {
            return;
        }
        report(context, rejection);
    }
}

void ErrorReports::report(v8::Local<v8::Context> context, Rejection& rejection) {
    const v8::Local<v8::Promise> promise = rejection.promise.Get(isolate_);
    if (promise->HasHandler()) {
        return; // the handler of another one has seen to it
    }
    const v8::Local<v8::Value> reason = rejection.reason.Get(isolate_);
    const std::string text = runtime_.formatValue(context, reason);
    v8::Local<v8::Value> argv[3] = {toV8(isolate_, "unhandledrejection"), promise, reason};
    if (!fire(context, "unhandledrejection", makeRejectionEvent_, firingRejection_, 3, argv)) {
        Log::write(LogLevel::Error, "Unhandled promise rejection: " + text);
        if (Inspector* inspector = runtime_.inspector(); inspector && !V8Runtime::isStopped(isolate_)) {
            inspector->exceptionThrown(context, "Uncaught (in promise)", reason, rejection.message.Get(isolate_), text);
        }
    }
    if (!promise->HasHandler()) {
        remember(promise);
    }
}

void ErrorReports::remember(v8::Local<v8::Promise> promise) {
    if (reported_.size() >= kMaxReported) {
        std::erase_if(reported_, [](const v8::Global<v8::Promise>& known) { return known.IsEmpty(); });
        if (reported_.size() >= kMaxReported) {
            reported_.erase(reported_.begin());
        }
    }
    reported_.emplace_back(isolate_, promise);
    reported_.back().SetWeak();
}

// --- window.onerror --------------------------------------------------------------------

bool ErrorReports::handlerArguments(v8::Local<v8::Context> context, v8::Local<v8::Value> event,
                                    v8::Local<v8::Value> (&out)[5]) {
    v8::Local<v8::Value> values;
    if (handlerArguments_.IsEmpty() ||
        !runtime_.callBuiltin(handlerArguments_.Get(isolate_), 1, &event).ToLocal(&values) || !values->IsArray()) {
        return false;
    }
    for (uint32_t i = 0; i < 5; ++i) {
        if (!values.As<v8::Array>()->Get(context, i).ToLocal(&out[i])) {
            return false;
        }
    }
    return true;
}

} // namespace xgu::js
