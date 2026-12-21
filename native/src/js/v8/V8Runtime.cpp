#include "js/v8/V8Runtime.h"

#include "core/AssetLoader.h"
#include "core/Log.h"
#include "core/View.h"
#include "dom/Document.h"
#include "js/v8/DomBindings.h"
#include "js/v8/Inspector.h"
#include "js/v8/ResizeObservers.h"
#include "js/v8/Timers.h"
#include "js/v8/UnityBindings.h"
#include "js/v8/V8Platform.h"
#include "js/BuiltinScripts.h"

#include <libplatform/libplatform.h>

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace xgu::js {
namespace {

constexpr int kIsolateDataSlot = 0;

constexpr size_t kMaxHeapBytes = 512u * 1024u * 1024u;
// What a page that reached the limit may still use while its script unwinds.
constexpr size_t kHeapGraceBytes = 64u * 1024u * 1024u;

// Of the runtime thread's stack, script may use this much; the rest is for the
// native code it calls into. Every thread keeps at least the headroom.
constexpr uintptr_t kScriptStackBytes = 4u * 1024u * 1024u;
constexpr uintptr_t kStackHeadroomBytes = 256u * 1024u;

std::string toUtf8(v8::Isolate* isolate, v8::Local<v8::Value> value) {
    if (value.IsEmpty()) {
        return {};
    }
    v8::String::Utf8Value utf8(isolate, value);
    return *utf8 ? std::string(*utf8, static_cast<size_t>(utf8.length())) : std::string();
}

LogLevel toLogLevel(int consoleLevel) {
    switch (consoleLevel) {
    case 0:
        return LogLevel::Debug;
    case 2:
        return LogLevel::Warning;
    case 3:
        return LogLevel::Error;
    default:
        return LogLevel::Info;
    }
}

} // namespace

std::unique_ptr<IJavaScriptRuntime> V8Runtime::create(View& view) { return std::make_unique<V8Runtime>(view); }

V8Runtime::V8Runtime(View& view) : view_(view) {}

V8Runtime::~V8Runtime() { dispose(); }

bool V8Runtime::initialize() {
    if (isolate_) {
        return true;
    }
    if (!V8Platform::instance().ensureInitialized()) {
        return false;
    }

    allocator_.reset(v8::ArrayBuffer::Allocator::NewDefaultAllocator());
    v8::Isolate::CreateParams params;
    params.array_buffer_allocator = allocator_.get();
    params.constraints.set_max_old_generation_size_in_bytes(kMaxHeapBytes);
    isolate_ = v8::Isolate::New(params);
    if (!isolate_) {
        XGU_LOG_ERROR("V8: Isolate::New failed");
        allocator_.reset();
        return false;
    }
    isolate_->SetData(kIsolateDataSlot, this);
    isolate_->AddNearHeapLimitCallback(&V8Runtime::nearHeapLimitCallback, this);
    limitStack();
    isolate_->SetMicrotasksPolicy(v8::MicrotasksPolicy::kExplicit);
    isolate_->SetPromiseRejectCallback(&V8Runtime::promiseRejectCallback);
    // Uncaught errors carry their stack to DevTools.
    isolate_->SetCaptureStackTraceForUncaughtExceptions(true, 32);

    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope handleScope(isolate_);
    v8::Local<v8::ObjectTemplate> global = v8::ObjectTemplate::New(isolate_);
    v8::Local<v8::Context> context = v8::Context::New(isolate_, nullptr, global);
    if (context.IsEmpty()) {
        XGU_LOG_ERROR("V8: Context::New failed");
        dispose();
        return false;
    }
    context_.Reset(isolate_, context);
    {
        v8::Context::Scope contextScope(context);
        v8::Local<v8::Script> script;
        v8::Local<v8::Value> empty;
        if (v8::Script::Compile(context, v8::String::NewFromUtf8Literal(isolate_, "(function () {})"))
                .ToLocal(&script) &&
            script->Run(context).ToLocal(&empty)) {
            emptyFunction_.Reset(isolate_, empty.As<v8::Function>());
        }
    }
    // Before the globals: V8's built-in console reports to the inspector, and
    // installGlobals wraps that console.
    {
        const dom::Document* document = view_.documentOrNull();
        inspector_ = std::make_unique<Inspector>(*this, view_.id(), view_.desc().name,
                                                 document ? document->url() : std::string());
    }
    dom_ = std::make_unique<DomBindings>(*this, isolate_);
    unity_ = std::make_unique<UnityBindings>(*this, isolate_, view_.bridge(), view_.hostState());
    timers_ = std::make_unique<Timers>(*this, isolate_, view_.frameTime());
    {
        // V8 bootstraps its own no-op `console`; replace it after context creation.
        v8::Context::Scope contextScope(context);
        installGlobals(context);
        unity_->install(context);
        timers_->install(context);
        inspector_->contextCreated(context);
    }
    runBuiltins();
    XGU_LOG_DEBUG("view \"%s\": V8 isolate created", view_.desc().name.c_str());
    return true;
}

void V8Runtime::limitStack() {
    // V8 assumes a 1 MB stack and stops just short of it, which leaves nothing
    // for the native code under a deep script.
    ULONG_PTR low = 0;
    ULONG_PTR high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    const auto here = reinterpret_cast<uintptr_t>(&low);
    const uintptr_t floor = static_cast<uintptr_t>(low) + kStackHeadroomBytes;
    isolate_->SetStackLimit(here > floor + kScriptStackBytes ? here - kScriptStackBytes : floor);
}

size_t V8Runtime::nearHeapLimitCallback(void* data, size_t currentLimit, size_t) {
    auto* self = static_cast<V8Runtime*>(data);
    // Without this V8 aborts the process, and the game with it.
    if (!self->terminated_.exchange(true, std::memory_order_acq_rel)) {
        XGU_LOG_ERROR("the page has used up its %zu MB of JavaScript memory; its scripts are stopped until it is "
                      "loaded again",
                      kMaxHeapBytes / (1024u * 1024u));
    }
    // Takes effect at the next loop iteration or call.
    self->isolate_->TerminateExecution();
    return currentLimit + kHeapGraceBytes;
}

void V8Runtime::terminate() {
    std::lock_guard lock(terminateMutex_);
    terminated_.store(true, std::memory_order_release);
    if (isolate_) {
        isolate_->TerminateExecution();
    }
}

void V8Runtime::installGlobals(v8::Local<v8::Context> context) {
    // console.{debug,log,info,warn,error} -> log sink -> Unity Console, in our
    // own format, and on to V8's built-in console, which reports to the
    // inspector (DevTools). The rest of the built-in console (table, group,
    // time, count, assert, ...) stays as it is and reaches the log through
    // Inspector::consoleAPIMessage.
    v8::Local<v8::Object> global = context->Global();
    v8::Local<v8::Value> builtin;
    v8::Local<v8::Object> console;
    if (global->Get(context, v8::String::NewFromUtf8Literal(isolate_, "console")).ToLocal(&builtin) &&
        builtin->IsObject()) {
        console = builtin.As<v8::Object>();
    } else {
        console = v8::Object::New(isolate_);
        global->Set(context, v8::String::NewFromUtf8Literal(isolate_, "console"), console).Check();
    }
    const struct {
        const char* name;
        int level;
    } methods[] = {{"debug", 0}, {"log", 1}, {"info", 1}, {"warn", 2}, {"error", 3}};
    for (const auto& method : methods) {
        v8::Local<v8::String> name = v8::String::NewFromUtf8(isolate_, method.name).ToLocalChecked();
        v8::Local<v8::Value> original;
        if (!console->Get(context, name).ToLocal(&original) || !original->IsFunction()) {
            original = v8::Undefined(isolate_);
        }
        v8::Local<v8::Array> data = v8::Array::New(isolate_, 2);
        data->Set(context, 0, v8::Int32::New(isolate_, method.level)).Check();
        data->Set(context, 1, original).Check();
        v8::Local<v8::Function> wrapper;
        if (!v8::Function::New(context, &V8Runtime::consoleCallback, data).ToLocal(&wrapper)) {
            XGU_LOG_ERROR("V8: failed to create console.%s", method.name);
            continue;
        }
        wrapper->SetName(name);
        console->Set(context, name, wrapper).Check();
    }
    // `window` and `globalThis` name the same global object (DOM globals arrive in Stage 3).
    global->Set(context, v8::String::NewFromUtf8Literal(isolate_, "window"), global).Check();
}

v8::Local<v8::Context> V8Runtime::context() const {
    return context_.IsEmpty() ? v8::Local<v8::Context>() : context_.Get(isolate_);
}

void V8Runtime::callFunction(v8::Local<v8::Function> function, v8::Local<v8::Value> thisValue, int argc,
                             v8::Local<v8::Value> argv[]) {
    if (!isolate_ || terminated_ || function.IsEmpty() || context_.IsEmpty()) {
        return;
    }
    const LogViewScope logScope(view_.id());
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope handleScope(isolate_);
    v8::Local<v8::Context> context = context_.Get(isolate_);
    v8::Context::Scope contextScope(context);
    v8::TryCatch tryCatch(isolate_);
    v8::Local<v8::Value> result;
    ++callDepth_;
    const bool returned = function->Call(context, thisValue, argc, argv).ToLocal(&result);
    --callDepth_;
    if (!returned) {
        reportException(tryCatch, context);
    }
    performMicrotaskCheckpoint();
    if (tryCatch.HasCaught()) {
        reportException(tryCatch, context);
    }
}

void V8Runtime::deliverBridgeMessage(const BridgeMessage& message) {
    const LogViewScope logScope(view_.id());
    if (unity_ && !terminated_) {
        unity_->deliver(message);
    }
}

void V8Runtime::runBuiltins() {
    struct Builtin {
        const char* origin;
        const unsigned char* source;
        size_t size;
    };
    static constexpr Builtin kBuiltins[] = {{"xgu://builtins/url.js", builtins::k_url, builtins::k_urlSize}};
    for (const Builtin& builtin : kBuiltins) {
        evaluate(std::string_view(reinterpret_cast<const char*>(builtin.source), builtin.size), builtin.origin);
    }
    // URL as the engine made it, for element.src, whatever a page does to the global.
    v8::HandleScope handleScope(isolate_);
    v8::Local<v8::Context> context = context_.Get(isolate_);
    v8::Local<v8::Value> url;
    if (context->Global()->Get(context, v8::String::NewFromUtf8Literal(isolate_, "URL")).ToLocal(&url) &&
        url->IsFunction()) {
        urlConstructor_.Reset(isolate_, url.As<v8::Function>());
    } else {
        XGU_LOG_ERROR("V8: the built-in URL did not install");
    }
}

std::optional<std::string> V8Runtime::resolveUrl(v8::Local<v8::Context> context, std::string_view reference) {
    if (urlConstructor_.IsEmpty()) {
        return std::nullopt;
    }
    const dom::Document* document = view_.documentOrNull();
    const std::string base = FileAssetLoader::toFileUrl(document ? document->url() : std::string());
    v8::Local<v8::String> referenceString;
    v8::Local<v8::String> baseString;
    if (!v8::String::NewFromUtf8(isolate_, reference.data(), v8::NewStringType::kNormal,
                                 static_cast<int>(reference.size()))
             .ToLocal(&referenceString) ||
        !v8::String::NewFromUtf8(isolate_, base.data(), v8::NewStringType::kNormal, static_cast<int>(base.size()))
             .ToLocal(&baseString)) {
        return std::nullopt;
    }
    v8::TryCatch tryCatch(isolate_); // a reference that is not a URL is not an error of the page
    v8::Local<v8::Value> argv[] = {referenceString, baseString};
    v8::Local<v8::Object> url;
    v8::Local<v8::Value> href;
    if (!urlConstructor_.Get(isolate_)->NewInstance(context, 2, argv).ToLocal(&url) ||
        !url->Get(context, v8::String::NewFromUtf8Literal(isolate_, "href")).ToLocal(&href) || !href->IsString()) {
        return std::nullopt;
    }
    v8::String::Utf8Value text(isolate_, href);
    return std::string(*text, static_cast<size_t>(text.length()));
}

void V8Runtime::evaluate(std::string_view source, std::string_view originName) {
    if (!isolate_ || terminated_) {
        return;
    }
    const LogViewScope logScope(view_.id());
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope handleScope(isolate_);
    v8::Local<v8::Context> context = context_.Get(isolate_);
    v8::Context::Scope contextScope(context);
    v8::TryCatch tryCatch(isolate_);

    v8::Local<v8::String> sourceString;
    if (!v8::String::NewFromUtf8(isolate_, source.data(), v8::NewStringType::kNormal, static_cast<int>(source.size()))
             .ToLocal(&sourceString)) {
        XGU_LOG_ERROR("V8: script source is not valid UTF-8 or too large (%zu bytes)", source.size());
        return;
    }
    v8::Local<v8::String> nameString =
        v8::String::NewFromUtf8(isolate_, originName.empty() ? "<anonymous>" : originName.data(),
                                v8::NewStringType::kNormal, originName.empty() ? -1 : static_cast<int>(originName.size()))
            .ToLocalChecked();
    v8::ScriptOrigin origin(nameString);

    v8::Local<v8::Script> script;
    if (!v8::Script::Compile(context, sourceString, &origin).ToLocal(&script)) {
        reportException(tryCatch, context);
        return;
    }
    v8::Local<v8::Value> result;
    ++callDepth_;
    const bool completed = script->Run(context).ToLocal(&result);
    --callDepth_;
    if (!completed) {
        reportException(tryCatch, context);
    }
    performMicrotaskCheckpoint();
    if (tryCatch.HasCaught()) {
        reportException(tryCatch, context);
    }
}

void V8Runtime::tick(double timeSeconds) {
    if (!isolate_ || terminated_) {
        return;
    }
    const LogViewScope logScope(view_.id());
    if (timers_) {
        timers_->beginFrame(timeSeconds);
    }
    // A newly inserted script must see the same clock as the rest of this frame.
    view_.runInsertedScripts();
    if (terminated_) {
        return;
    }
    {
        v8::Isolate::Scope isolateScope(isolate_);
        v8::HandleScope handleScope(isolate_);
        v8::Local<v8::Context> context = context_.Get(isolate_);
        v8::Context::Scope contextScope(context);
        v8::Platform* platform = V8Platform::instance().platform();
        for (int i = 0; i < 64 && platform && v8::platform::PumpMessageLoop(platform, isolate_); ++i) {
        }
        performMicrotaskCheckpoint();
    }
    if (dom_) {
        dom_->beginFrame(); // `resize` and `scroll`
    }
    // The Unity.watch handlers of what the host changed since the last frame, once
    // for each key, before the timers and animation frames that may read it.
    if (unity_ && !terminated_) {
        unity_->deliverState();
    }
    // Timers and animation frames run after the engine's own work, before the
    // frame is restyled, which is where a browser fires them too.
    if (timers_) {
        timers_->runCallbacks();
    }
}

bool V8Runtime::deliverResizeObservations() {
    // Never from inside a script: the callbacks are part of the frame.
    if (!isolate_ || terminated_ || callDepth_ > 0 || !dom_) {
        return false;
    }
    ResizeObservers* observers = dom_->resizeObservers();
    if (!observers) {
        return false;
    }
    const LogViewScope logScope(view_.id());
    return observers->deliver();
}

void V8Runtime::deliverImageEvents() {
    if (!isolate_ || terminated_ || !dom_) {
        return;
    }
    const LogViewScope logScope(view_.id());
    dom_->deliverImageEvents();
}

bool V8Runtime::resizeObservationsDue() const {
    const ResizeObservers* observers = isolate_ && !terminated_ && dom_ ? dom_->resizeObservers() : nullptr;
    return observers && observers->due();
}

V8Runtime* V8Runtime::fromIsolate(v8::Isolate* isolate) {
    return isolate ? static_cast<V8Runtime*>(isolate->GetData(kIsolateDataSlot)) : nullptr;
}

V8Runtime* V8Runtime::forScript(v8::Isolate* isolate) {
    V8Runtime* runtime = fromIsolate(isolate);
    if (runtime && runtime->terminated_.load(std::memory_order_relaxed)) {
        runtime->endScriptAgain();
        return nullptr;
    }
    return runtime;
}

bool V8Runtime::isStopped(v8::Isolate* isolate) {
    const V8Runtime* runtime = fromIsolate(isolate);
    return runtime && runtime->terminated_.load(std::memory_order_relaxed);
}

void V8Runtime::endScriptAgain() {
    if (isolate_->IsExecutionTerminating() || emptyFunction_.IsEmpty()) {
        return;
    }
    isolate_->TerminateExecution();
    // The request becomes an exception at the next function that is entered, and
    // that one then also ends the script that called us.
    v8::HandleScope handleScope(isolate_);
    (void)emptyFunction_.Get(isolate_)->Call(context_.Get(isolate_), v8::Undefined(isolate_), 0, nullptr);
}

void V8Runtime::installDom(dom::Document& document) {
    if (!isolate_ || !dom_) {
        return;
    }
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope handleScope(isolate_);
    v8::Local<v8::Context> context = context_.Get(isolate_);
    v8::Context::Scope contextScope(context);
    dom_->install(context, document);
    // matchMedia listens to the resize of the window, which is here from now on.
    evaluate(std::string_view(reinterpret_cast<const char*>(builtins::k_media), builtins::k_mediaSize),
             "xgu://builtins/media.js");
    // StorageEvent, and the `storage` event when another view changes localStorage.
    evaluate(std::string_view(reinterpret_cast<const char*>(builtins::k_storage), builtins::k_storageSize),
             "xgu://builtins/storage.js");
    // new Image().
    evaluate(std::string_view(reinterpret_cast<const char*>(builtins::k_image), builtins::k_imageSize),
             "xgu://builtins/image.js");
}

void V8Runtime::dispose() {
    if (!isolate_) {
        return;
    }
    if (terminated_) {
        isolate_->CancelTerminateExecution(); // what follows needs a working isolate
    }
    {
        v8::Isolate::Scope isolateScope(isolate_);
        v8::HandleScope handleScope(isolate_);
        if (timers_) {
            timers_->dispose();
        }
        if (unity_) {
            // Rejects the calls still in flight before the context goes away.
            unity_->dispose();
        }
        if (dom_) {
            dom_->dispose();
        }
        if (inspector_) {
            // Sessions save their state first, so DevTools picks the view's next
            // document up where it left off.
            inspector_->shutdown();
            inspector_->contextDestroyed(context_.Get(isolate_));
        }
        pendingRejections_.clear();
        emptyFunction_.Reset();
        urlConstructor_.Reset();
        context_.Reset();
    }
    timers_.reset();
    unity_.reset();
    dom_.reset();
    {
        v8::Isolate::Scope isolateScope(isolate_);
        inspector_.reset();
    }
    v8::Isolate* isolate = nullptr;
    {
        std::lock_guard lock(terminateMutex_);
        isolate = std::exchange(isolate_, nullptr);
    }
    isolate->Dispose();
    allocator_.reset();
    XGU_LOG_DEBUG("view \"%s\": V8 isolate disposed", view_.desc().name.c_str());
}

std::string V8Runtime::formatValue(v8::Local<v8::Context> context, v8::Local<v8::Value> value) {
    if (value.IsEmpty()) {
        return "undefined";
    }
    if (terminated_) {
        return {}; // what runs below could not be ended a second time
    }
    if (value->IsString()) {
        return toUtf8(isolate_, value);
    }
    if (value->IsNativeError()) {
        v8::TryCatch guard(isolate_);
        v8::Local<v8::Value> stack;
        if (value.As<v8::Object>()
                ->Get(context, v8::String::NewFromUtf8Literal(isolate_, "stack"))
                .ToLocal(&stack) &&
            stack->IsString()) {
            return toUtf8(isolate_, stack);
        }
    }
    if (std::string text = DomBindings::describe(value); !text.empty()) {
        return text;
    }
    if (value->IsObject() && !value->IsFunction()) {
        v8::TryCatch guard(isolate_);
        v8::Local<v8::String> json;
        if (v8::JSON::Stringify(context, value).ToLocal(&json) && json->Length() > 0) {
            return toUtf8(isolate_, json);
        }
        if (guard.HasTerminated()) {
            return {};
        }
    }
    v8::TryCatch guard(isolate_);
    v8::Local<v8::String> text;
    if (value->ToDetailString(context).ToLocal(&text)) {
        return toUtf8(isolate_, text);
    }
    return "<unprintable>";
}

void V8Runtime::reportException(v8::TryCatch& tryCatch, v8::Local<v8::Context> context) {
    if (!tryCatch.HasCaught()) {
        return;
    }
    if (tryCatch.HasTerminated()) {
        // Not the page's error, and the engine refuses most calls until the script
        // is off the stack. The script that called this one has to end as well.
        if (callDepth_ > 0) {
            isolate_->TerminateExecution();
        }
        return;
    }
    std::string text;
    v8::Local<v8::Value> stack;
    if (tryCatch.StackTrace(context).ToLocal(&stack) && stack->IsString()) {
        text = toUtf8(isolate_, stack);
    } else {
        text = formatValue(context, tryCatch.Exception());
    }
    v8::Local<v8::Message> message = tryCatch.Message();
    if (!message.IsEmpty() && text.find("\n    at ") == std::string::npos) {
        const std::string resource = toUtf8(isolate_, message->GetScriptResourceName());
        const int line = message->GetLineNumber(context).FromMaybe(0);
        const int column = message->GetStartColumn(context).FromMaybe(-1) + 1;
        text += " (" + resource + ":" + std::to_string(line) + ":" + std::to_string(column) + ")";
    }
    Log::write(LogLevel::Error, "Uncaught " + text);
    if (inspector_) {
        inspector_->exceptionThrown(context, "Uncaught", tryCatch.Exception(), message, text);
    }
    tryCatch.Reset();
}

void V8Runtime::consoleCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    v8::HandleScope handleScope(isolate);
    V8Runtime* self = forScript(isolate);
    if (!self) {
        return;
    }
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    v8::Local<v8::Array> data = info.Data().As<v8::Array>();
    v8::Local<v8::Value> levelValue;
    v8::Local<v8::Value> original;
    if (!data->Get(context, 0).ToLocal(&levelValue) || !data->Get(context, 1).ToLocal(&original)) {
        return;
    }
    const int level = levelValue.As<v8::Int32>()->Value();
    std::string line;
    for (int i = 0; i < info.Length(); ++i) {
        if (i > 0) {
            line.push_back(' ');
        }
        line += self->formatValue(context, info[i]);
    }
    if (!forScript(isolate)) {
        return; // stopped while a value was being formatted, which swallows it
    }
    Log::write(toLogLevel(level), line);

    // Then the built-in method, for DevTools. Its echo to the log is muted,
    // because the line above already went there.
    if (original->IsFunction() && self->inspector_) {
        std::vector<v8::Local<v8::Value>> args;
        args.reserve(static_cast<size_t>(info.Length()));
        for (int i = 0; i < info.Length(); ++i) {
            args.push_back(info[i]);
        }
        self->inspector_->setConsoleEcho(false);
        v8::TryCatch guard(isolate);
        (void)original.As<v8::Function>()->Call(context, info.This(), static_cast<int>(args.size()), args.data());
        self->inspector_->setConsoleEcho(true);
        (void)forScript(isolate);
    }
}

void V8Runtime::promiseRejectCallback(v8::PromiseRejectMessage message) {
    v8::Isolate* isolate = message.GetPromise()->GetIsolate();
    v8::HandleScope handleScope(isolate);
    auto* self = static_cast<V8Runtime*>(isolate->GetData(kIsolateDataSlot));
    if (!self) {
        return;
    }
    v8::Local<v8::Promise> promise = message.GetPromise();
    if (message.GetEvent() == v8::kPromiseHandlerAddedAfterReject) {
        std::erase_if(self->pendingRejections_,
                      [&](const PendingRejection& pending) { return pending.promise == promise; });
        return;
    }
    if (message.GetEvent() != v8::kPromiseRejectWithNoHandler) {
        return;
    }
    PendingRejection pending;
    pending.promise.Reset(isolate, promise);
    pending.reason.Reset(isolate, message.GetValue());
    // Made now, while the stack is the one that rejected.
    pending.message.Reset(isolate, v8::Exception::CreateMessage(isolate, message.GetValue()));
    self->pendingRejections_.push_back(std::move(pending));
}

void V8Runtime::performMicrotaskCheckpoint() {
    if (!isolate_ || terminated_ || callDepth_ > 0) {
        return;
    }
    ++callDepth_; // a reaction that dispatches an event is inside script too
    isolate_->PerformMicrotaskCheckpoint();
    --callDepth_;
    if (terminated_ || pendingRejections_.empty() || context_.IsEmpty()) {
        return;
    }
    v8::HandleScope handleScope(isolate_);
    v8::Local<v8::Context> context = context_.Get(isolate_);
    v8::Context::Scope contextScope(context);
    std::vector<PendingRejection> unhandled;
    unhandled.swap(pendingRejections_);
    for (PendingRejection& pending : unhandled) {
        v8::Local<v8::Value> reason = pending.reason.Get(isolate_);
        const std::string text = formatValue(context, reason);
        Log::write(LogLevel::Error, "Unhandled promise rejection: " + text);
        if (inspector_) {
            inspector_->exceptionThrown(context, "Uncaught (in promise)", reason, pending.message.Get(isolate_), text);
        }
    }
}

} // namespace xgu::js
