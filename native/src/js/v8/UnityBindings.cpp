#include "js/v8/UnityBindings.h"

#include "core/Log.h"
#include "core/View.h"
#include "js/v8/Guarded.h"
#include "js/v8/V8Runtime.h"

#include <algorithm>
#include <atomic>

namespace xgu::js {
namespace {

// One sequence for the whole process. The host may answer after the page was
// reloaded, and that answer must not settle a call the new page made.
std::atomic<uint64_t> g_nextCallId{1};

std::string toUtf8(v8::Isolate* isolate, v8::Local<v8::Value> value) {
    if (value.IsEmpty()) {
        return {};
    }
    v8::String::Utf8Value utf8(isolate, value);
    return *utf8 ? std::string(*utf8, static_cast<size_t>(utf8.length())) : std::string();
}

// The first argument as text: the name of a message, mostly. False when converting it throws.
bool readName(const v8::FunctionCallbackInfo<v8::Value>& info, std::string& out) {
    v8::Local<v8::String> name;
    if (!info[0]->ToString(info.GetIsolate()->GetCurrentContext()).ToLocal(&name)) {
        return false;
    }
    out = toUtf8(info.GetIsolate(), name);
    return true;
}

v8::Local<v8::String> toV8(v8::Isolate* isolate, std::string_view text) {
    return v8::String::NewFromUtf8(isolate, text.data(), v8::NewStringType::kNormal, static_cast<int>(text.size()))
        .FromMaybe(v8::String::Empty(isolate));
}

// The bindings behind the `Unity` object the callback was reached through.
UnityBindings* bindingsOf(v8::Isolate* isolate) {
    V8Runtime* runtime = V8Runtime::forScript(isolate);
    return runtime ? runtime->unityBindings() : nullptr;
}

// JSON gives a tree, so there is no cycle to look out for.
void freezeDeep(v8::Local<v8::Context> context, v8::Local<v8::Value> value, int depth = 0) {
    if (!value->IsObject() || depth > 256) {
        return;
    }
    v8::Local<v8::Object> object = value.As<v8::Object>();
    v8::Local<v8::Array> names;
    if (object->GetOwnPropertyNames(context).ToLocal(&names)) {
        for (uint32_t i = 0; i < names->Length(); ++i) {
            v8::Local<v8::Value> name;
            v8::Local<v8::Value> child;
            if (names->Get(context, i).ToLocal(&name) && object->Get(context, name).ToLocal(&child)) {
                freezeDeep(context, child, depth + 1);
            }
        }
    }
    (void)object->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen);
}

void throwTypeError(v8::Isolate* isolate, const char* message) {
    if (V8Runtime::isStopped(isolate)) {
        return; // the script is on its way out; an error could be caught
    }
    isolate->ThrowException(v8::Exception::TypeError(toV8(isolate, message)));
}

} // namespace

UnityBindings::UnityBindings(V8Runtime& runtime, v8::Isolate* isolate, IBridge& bridge, bridge::StateStore& state)
    : runtime_(runtime), isolate_(isolate), bridge_(bridge), state_(state) {}

UnityBindings::~UnityBindings() { dispose(); }

void UnityBindings::install(v8::Local<v8::Context> context) {
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Object> unity = v8::Object::New(isolate_);

    const auto method = [&](const char* name, Callback callback) {
        v8::Local<v8::Function> function;
        if (v8::FunctionTemplate::New(isolate_, callback)->GetFunction(context).ToLocal(&function)) {
            unity->Set(context, toV8(isolate_, name), function).Check();
        }
    };
    method("emit", guarded<emitCallback>);
    method("on", guarded<onCallback>);
    method("off", guarded<offCallback>);
    method("call", guarded<callCallback>);
    method("watch", guarded<watchCallback>);

    // Unity.state answers through an interceptor, so a key the host adds later is
    // there without the page asking for it. No prototype: `'toString' in
    // Unity.state` is about the state only.
    v8::Local<v8::ObjectTemplate> stateTemplate = v8::ObjectTemplate::New(isolate_);
    stateTemplate->SetHandler(v8::NamedPropertyHandlerConfiguration(
        guarded<stateGetter>, guarded<stateSetter>, guarded<stateQuery>, guarded<stateDeleter>,
        guarded<stateEnumerator>, v8::Local<v8::Value>(), v8::PropertyHandlerFlags::kOnlyInterceptStrings));
    v8::Local<v8::Object> state;
    if (stateTemplate->NewInstance(context).ToLocal(&state)) {
        (void)state->SetPrototype(context, v8::Null(isolate_));
        unity
            ->DefineOwnProperty(context, toV8(isolate_, "state"), state,
                                static_cast<v8::PropertyAttribute>(v8::ReadOnly | v8::DontDelete))
            .Check();
    }
    // The page reads what is there now; only what changes after this is news.
    deliveredVersion_ = state_.version();

    context->Global()->Set(context, toV8(isolate_, "Unity"), unity).Check();
}

void UnityBindings::installClipboard(v8::Local<v8::Context> context) {
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Value> navigator;
    if (!context->Global()->Get(context, toV8(isolate_, "navigator")).ToLocal(&navigator) || !navigator->IsObject()) {
        return;
    }
    v8::Local<v8::Object> clipboard = v8::Object::New(isolate_);
    const std::pair<const char*, Callback> methods[] = {{"writeText", guarded<writeTextCallback>},
                                                        {"readText", guarded<readTextCallback>}};
    for (const auto& [name, callback] : methods) {
        v8::Local<v8::Function> function;
        if (v8::FunctionTemplate::New(isolate_, callback)->GetFunction(context).ToLocal(&function)) {
            (void)clipboard->Set(context, toV8(isolate_, name), function);
        }
    }
    (void)navigator.As<v8::Object>()->DefineOwnProperty(context, toV8(isolate_, "clipboard"), clipboard, v8::DontEnum);
}

void UnityBindings::dispose() {
    // Reject what is still waiting, so page code with `await Unity.call(...)`
    // sees a failure instead of hanging for ever.
    if (!pendingCalls_.empty() && isolate_) {
        v8::HandleScope scope(isolate_);
        v8::Local<v8::Context> context = runtime_.context();
        if (!context.IsEmpty()) {
            v8::Context::Scope contextScope(context);
            for (auto& [id, resolver] : pendingCalls_) {
                if (resolver.IsEmpty()) {
                    continue;
                }
                const v8::Local<v8::Value> error =
                    v8::Exception::Error(toV8(isolate_, "the view was closed before the call returned"));
                (void)resolver.Get(isolate_)->Reject(context, error);
            }
        }
    }
    pendingCalls_.clear();
    listeners_.clear();
    watchers_.clear();
    parsed_.clear();
}

bool UnityBindings::argumentsToJson(v8::Local<v8::Context> context,
                                    const v8::FunctionCallbackInfo<v8::Value>& info, int first, std::string& out) {
    const int count = info.Length() - first;
    if (count <= 0) {
        out.clear();
        return true;
    }
    v8::Local<v8::Array> array = v8::Array::New(isolate_, count);
    for (int i = 0; i < count; ++i) {
        if (array->Set(context, static_cast<uint32_t>(i), info[first + i]).IsNothing()) {
            return false;
        }
    }
    v8::Local<v8::String> json;
    if (!v8::JSON::Stringify(context, array).ToLocal(&json)) {
        return false; // a function, a cyclic object, ... the exception is pending
    }
    out = toUtf8(isolate_, json);
    return true;
}

bool UnityBindings::jsonToArguments(v8::Local<v8::Context> context, const std::string& json,
                                    std::vector<v8::Local<v8::Value>>& out) {
    if (json.empty()) {
        return true;
    }
    v8::Local<v8::Value> parsed;
    if (!v8::JSON::Parse(context, toV8(isolate_, json)).ToLocal(&parsed)) {
        XGU_LOG_ERROR("bridge: the host sent a payload that is not valid JSON");
        return false;
    }
    if (!parsed->IsArray()) {
        out.push_back(parsed);
        return true;
    }
    v8::Local<v8::Array> array = parsed.As<v8::Array>();
    for (uint32_t i = 0; i < array->Length(); ++i) {
        v8::Local<v8::Value> value;
        if (array->Get(context, i).ToLocal(&value)) {
            out.push_back(value);
        }
    }
    return true;
}

void UnityBindings::emitCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    if (!bindings || info.Length() < 1) {
        throwTypeError(isolate, "Unity.emit needs an event name");
        return;
    }
    BridgeMessage message;
    message.kind = BridgeMessageKind::Emit;
    if (!readName(info, message.name) || !bindings->argumentsToJson(isolate->GetCurrentContext(), info, 1, message.json)) {
        return; // the conversion left an exception pending
    }
    bindings->bridge_.postToHost(std::move(message));
}

void UnityBindings::onCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    if (!bindings || info.Length() < 2 || !info[1]->IsFunction()) {
        throwTypeError(isolate, "Unity.on needs an event name and a function");
        return;
    }
    std::string name;
    if (!readName(info, name)) {
        return;
    }
    bindings->listeners_[name].emplace_back(isolate, info[1].As<v8::Function>());
}

void UnityBindings::offCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    if (!bindings || info.Length() < 1) {
        throwTypeError(isolate, "Unity.off needs an event name");
        return;
    }
    std::string name;
    if (!readName(info, name)) {
        return;
    }
    const auto it = bindings->listeners_.find(name);
    if (it == bindings->listeners_.end()) {
        return;
    }
    if (info.Length() < 2 || !info[1]->IsFunction()) {
        bindings->listeners_.erase(it); // no handler given: remove them all
        return;
    }
    v8::Local<v8::Function> target = info[1].As<v8::Function>();
    auto& handlers = it->second;
    for (auto handler = handlers.begin(); handler != handlers.end(); ++handler) {
        if (handler->Get(isolate) == target) {
            handlers.erase(handler);
            break;
        }
    }
    if (handlers.empty()) {
        bindings->listeners_.erase(it);
    }
}

void UnityBindings::callCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    if (!bindings || info.Length() < 1) {
        throwTypeError(isolate, "Unity.call needs a function name");
        return;
    }
    BridgeMessage message;
    message.kind = BridgeMessageKind::Call;
    v8::Local<v8::Promise::Resolver> resolver;
    if (!readName(info, message.name) || !v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
        return;
    }
    info.GetReturnValue().Set(resolver->GetPromise());
    bool converted = false;
    {
        // An error becomes a rejection: the caller is awaiting a promise, not a throw.
        v8::TryCatch tryCatch(isolate);
        converted = bindings->argumentsToJson(context, info, 1, message.json);
    }
    if (!bindingsOf(isolate)) {
        return; // stopped in a toJSON of the page, which the TryCatch swallows
    }
    if (!converted) {
        (void)resolver->Reject(context, v8::Exception::TypeError(toV8(isolate, "arguments are not JSON-serialisable")));
        return;
    }
    bindings->ask(context, resolver, std::move(message));
}

void UnityBindings::ask(v8::Local<v8::Context> context, v8::Local<v8::Promise::Resolver> resolver,
                        BridgeMessage message) {
    const uint64_t id = g_nextCallId.fetch_add(1, std::memory_order_relaxed);
    message.id = id;
    if (!bridge_.postToHost(std::move(message))) {
        (void)resolver->Reject(context, v8::Exception::Error(toV8(isolate_, "the bridge refused the call")));
        return;
    }
    pendingCalls_.emplace(id, v8::Global<v8::Promise::Resolver>(isolate_, resolver));
}

// ---- clipboard ----------------------------------------------------------------

void UnityBindings::writeTextCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    if (!bindings || info.Length() < 1) {
        throwTypeError(isolate, "navigator.clipboard.writeText needs a text");
        return;
    }
    std::string text;
    v8::Local<v8::Promise::Resolver> resolver;
    if (!readName(info, text) || !bindingsOf(isolate) || !v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
        return;
    }
    info.GetReturnValue().Set(resolver->GetPromise());
    if (bindings->runtime_.view().writeClipboard(text)) {
        (void)resolver->Resolve(context, v8::Undefined(isolate));
    } else {
        (void)resolver->Reject(context, v8::Exception::Error(toV8(isolate, "the text is too long for the clipboard")));
    }
}

void UnityBindings::readTextCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    v8::Local<v8::Promise::Resolver> resolver;
    if (!bindings || !v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
        return;
    }
    info.GetReturnValue().Set(resolver->GetPromise());
    BridgeMessage message;
    message.kind = BridgeMessageKind::ClipboardRead;
    message.name = "clipboard";
    bindings->ask(context, resolver, std::move(message));
}

// ---- state --------------------------------------------------------------------

v8::Local<v8::Value> UnityBindings::stateValue(v8::Local<v8::Context> context, const std::string& key,
                                               uint64_t* outVersion) {
    if (outVersion) {
        *outVersion = 0;
    }
    const auto cached = parsed_.find(key);
    if (cached != parsed_.end() && cached->second.version == state_.versionOf(key)) {
        if (outVersion) {
            *outVersion = cached->second.version;
        }
        return cached->second.value.Get(isolate_);
    }
    std::string json;
    uint64_t version = 0;
    if (!state_.get(key, json, version)) {
        parsed_.erase(key);
        return {};
    }
    v8::Local<v8::Value> value;
    {
        v8::TryCatch tryCatch(isolate_);
        if (!v8::JSON::Parse(context, toV8(isolate_, json)).ToLocal(&value)) {
            XGU_LOG_ERROR("bridge: the state \"%s\" that the host set is not valid JSON", key.c_str());
            value = v8::Undefined(isolate_);
        }
        // Every reader and every watcher gets this one value, so none may change
        // it under the others.
        freezeDeep(context, value);
    }
    Parsed& entry = parsed_[key];
    entry.version = version;
    entry.value.Reset(isolate_, value);
    if (outVersion) {
        *outVersion = version;
    }
    return value;
}

v8::Intercepted UnityBindings::stateGetter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    if (!bindings) {
        return v8::Intercepted::kNo;
    }
    const v8::Local<v8::Value> value = bindings->stateValue(isolate->GetCurrentContext(), toUtf8(isolate, name));
    if (value.IsEmpty()) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(value);
    return v8::Intercepted::kYes;
}

v8::Intercepted UnityBindings::stateSetter(v8::Local<v8::Name>, v8::Local<v8::Value>,
                                           const v8::PropertyCallbackInfo<void>& info) {
    throwTypeError(info.GetIsolate(), "Unity.state is read-only: the game sets it with SetState");
    return v8::Intercepted::kYes;
}

v8::Intercepted UnityBindings::stateQuery(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Integer>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    if (!bindings || !bindings->state_.contains(toUtf8(isolate, name))) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(static_cast<int32_t>(v8::ReadOnly | v8::DontDelete));
    return v8::Intercepted::kYes;
}

v8::Intercepted UnityBindings::stateDeleter(v8::Local<v8::Name>, const v8::PropertyCallbackInfo<v8::Boolean>& info) {
    throwTypeError(info.GetIsolate(), "Unity.state is read-only: the game removes a key with RemoveState");
    return v8::Intercepted::kYes;
}

void UnityBindings::stateEnumerator(const v8::PropertyCallbackInfo<v8::Array>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    if (!bindings) {
        return;
    }
    const std::vector<std::string> keys = bindings->state_.keys();
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    v8::Local<v8::Array> names = v8::Array::New(isolate, static_cast<int>(keys.size()));
    for (size_t i = 0; i < keys.size(); ++i) {
        (void)names->Set(context, static_cast<uint32_t>(i), toV8(isolate, keys[i]));
    }
    info.GetReturnValue().Set(names);
}

void UnityBindings::watchCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    if (!bindings || info.Length() < 2 || !info[1]->IsFunction()) {
        throwTypeError(isolate, "Unity.watch needs a key and a function");
        return;
    }
    std::string key;
    if (!readName(info, key)) {
        return;
    }
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    const v8::Local<v8::Function> handler = info[1].As<v8::Function>();
    Watcher watcher;
    watcher.id = bindings->nextWatcher_++;
    watcher.seen = bindings->state_.version(); // whatever comes after this is news
    watcher.handler.Reset(isolate, handler);
    const uint64_t id = watcher.id;
    bindings->watchers_[key].push_back(std::move(watcher));

    // What it returns stops the watching.
    v8::Local<v8::Array> data = v8::Array::New(isolate, 2);
    (void)data->Set(context, 0, toV8(isolate, key));
    (void)data->Set(context, 1, v8::Number::New(isolate, static_cast<double>(id)));
    v8::Local<v8::Function> stop;
    if (v8::Function::New(context, guarded<unwatchCallback>, data, 0).ToLocal(&stop)) {
        info.GetReturnValue().Set(stop);
    }
    // The value there is now, so the page needs no second way to read it.
    const v8::Local<v8::Value> value = bindings->stateValue(context, key);
    v8::Local<v8::Value> argv[] = {value.IsEmpty() ? v8::Undefined(isolate).As<v8::Value>() : value};
    bindings->runtime_.callFunction(handler, context->Global(), 1, argv);
}

void UnityBindings::unwatchCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    UnityBindings* bindings = bindingsOf(isolate);
    if (!bindings || !info.Data()->IsArray()) {
        return;
    }
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    v8::Local<v8::Array> data = info.Data().As<v8::Array>();
    v8::Local<v8::Value> keyValue;
    v8::Local<v8::Value> idValue;
    if (!data->Get(context, 0).ToLocal(&keyValue) || !data->Get(context, 1).ToLocal(&idValue)) {
        return;
    }
    const std::string key = toUtf8(isolate, keyValue);
    const auto id = static_cast<uint64_t>(idValue.As<v8::Number>()->Value());
    const auto it = bindings->watchers_.find(key);
    if (it == bindings->watchers_.end()) {
        return;
    }
    std::erase_if(it->second, [id](const Watcher& watcher) { return watcher.id == id; });
    if (it->second.empty()) {
        bindings->watchers_.erase(it);
    }
}

void UnityBindings::deliverState() {
    if (!isolate_) {
        return;
    }
    std::vector<bridge::StateStore::Change> changes;
    deliveredVersion_ = state_.takeChanges(deliveredVersion_, changes);
    if (changes.empty()) {
        return;
    }
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope scope(isolate_);
    // The value parsed before is out of date, and a key that is gone may never be
    // asked for again.
    for (const bridge::StateStore::Change& change : changes) {
        const auto known = parsed_.find(change.key);
        if (known != parsed_.end() && known->second.version < change.version) {
            parsed_.erase(known);
        }
    }
    if (watchers_.empty()) {
        return;
    }
    v8::Local<v8::Context> context = runtime_.context();
    if (context.IsEmpty()) {
        return;
    }
    v8::Context::Scope contextScope(context);
    for (const bridge::StateStore::Change& change : changes) {
        const auto it = watchers_.find(change.key);
        if (it == watchers_.end()) {
            continue;
        }
        // The value of now: the host may have changed it again in the meantime. The
        // version comes with it: the host may be changing it at this very moment, and
        // whoever asked the store for it afterwards would take note of a value that
        // the watchers were never given.
        uint64_t version = 0;
        const v8::Local<v8::Value> value = stateValue(context, change.key, &version);
        const uint64_t current = std::max(change.version, version);
        // A copy: a handler may watch or stop watching while it runs.
        std::vector<std::pair<uint64_t, v8::Local<v8::Function>>> due;
        for (Watcher& watcher : it->second) {
            if (watcher.seen < change.version) {
                watcher.seen = current;
                due.emplace_back(watcher.id, watcher.handler.Get(isolate_));
            }
        }
        v8::Local<v8::Value> argv[] = {value.IsEmpty() ? v8::Undefined(isolate_).As<v8::Value>() : value};
        for (auto& [id, handler] : due) {
            const auto still = watchers_.find(change.key);
            if (still == watchers_.end() ||
                std::none_of(still->second.begin(), still->second.end(),
                             [id = id](const Watcher& watcher) { return watcher.id == id; })) {
                continue; // stopped by a handler before it
            }
            runtime_.callFunction(handler, context->Global(), 1, argv);
            if (!bindingsOf(isolate_)) {
                return; // the page was stopped
            }
        }
    }
}

void UnityBindings::deliverSend(v8::Local<v8::Context> context, const BridgeMessage& message) {
    const auto it = listeners_.find(message.name);
    if (it == listeners_.end() || it->second.empty()) {
        return;
    }
    std::vector<v8::Local<v8::Value>> args;
    if (!jsonToArguments(context, message.json, args)) {
        return;
    }
    // Snapshot: a handler may call Unity.off while it runs.
    std::vector<v8::Local<v8::Function>> handlers;
    handlers.reserve(it->second.size());
    for (const v8::Global<v8::Function>& handler : it->second) {
        handlers.push_back(handler.Get(isolate_));
    }
    const bool changeable = std::any_of(args.begin(), args.end(), [](v8::Local<v8::Value> arg) { return arg->IsObject(); });
    for (size_t i = 0; i < handlers.size(); ++i) {
        // Of its own for each handler: one that sorts the list it was given, or makes it
        // the state of a framework, must not change what the next one gets.
        if (i > 0 && changeable) {
            args.clear();
            if (!bindingsOf(isolate_) || !jsonToArguments(context, message.json, args)) {
                return; // the page was stopped
            }
        }
        runtime_.callFunction(handlers[i], context->Global(), static_cast<int>(args.size()),
                              args.empty() ? nullptr : args.data());
    }
}

void UnityBindings::deliverReply(v8::Local<v8::Context> context, const BridgeMessage& message) {
    const auto it = pendingCalls_.find(message.id);
    if (it == pendingCalls_.end()) {
        return; // already settled, or from a previous document
    }
    v8::Local<v8::Promise::Resolver> resolver = it->second.Get(isolate_);
    pendingCalls_.erase(it);

    v8::Local<v8::Value> value = v8::Undefined(isolate_);
    if (!message.json.empty()) {
        v8::Local<v8::Value> parsed;
        if (v8::JSON::Parse(context, toV8(isolate_, message.json)).ToLocal(&parsed)) {
            value = parsed;
        }
    }
    if (message.ok) {
        (void)resolver->Resolve(context, value);
        return;
    }
    // The host sends {name, message, stack}; rebuild it as an Error so the page
    // sees a normal rejection.
    v8::Local<v8::Value> reason = value;
    if (value->IsObject()) {
        v8::Local<v8::Object> object = value.As<v8::Object>();
        v8::Local<v8::Value> text;
        if (object->Get(context, toV8(isolate_, "message")).ToLocal(&text) && !text->IsUndefined()) {
            v8::Local<v8::Value> error = v8::Exception::Error(toV8(isolate_, toUtf8(isolate_, text)));
            v8::Local<v8::Value> name;
            if (error->IsObject() && object->Get(context, toV8(isolate_, "name")).ToLocal(&name) &&
                !name->IsUndefined()) {
                (void)error.As<v8::Object>()->Set(context, toV8(isolate_, "name"), name);
            }
            reason = error;
        }
    }
    (void)resolver->Reject(context, reason);
}

void UnityBindings::deliver(const BridgeMessage& message) {
    if (!isolate_) {
        return;
    }
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Context> context = runtime_.context();
    if (context.IsEmpty()) {
        return;
    }
    v8::Context::Scope contextScope(context);

    switch (message.kind) {
    case BridgeMessageKind::Send:
        deliverSend(context, message);
        break;
    case BridgeMessageKind::Reply:
        deliverReply(context, message);
        break;
    case BridgeMessageKind::Emit:
    case BridgeMessageKind::Call:
    case BridgeMessageKind::NavigateOut:
    case BridgeMessageKind::ClipboardWrite:
    case BridgeMessageKind::ClipboardRead:
        break; // page to host only
    }
    runtime_.performMicrotaskCheckpoint();
}

} // namespace xgu::js
