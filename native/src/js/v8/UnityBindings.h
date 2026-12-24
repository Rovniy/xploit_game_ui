#pragma once

#include "bridge/StateStore.h"
#include "core/interfaces/IBridge.h"

#include <v8.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace xgu::js {

class V8Runtime;

// The `Unity` global: the page's half of the bridge.
//
//   Unity.emit(name, ...args)   fire and forget, the host receives a WebEvent
//   Unity.on(name, handler)     receives view.Send(name, ...args)
//   Unity.off(name, handler?)   removes one handler, or all of them for a name
//   Unity.call(name, ...args)   returns a Promise the host settles
//   Unity.state[key]            the host's state, read-only
//   Unity.watch(key, handler)   runs handler with the value now and after each change
//
// Arguments cross as a JSON array produced by v8::JSON, so the engine never has
// to understand them and the host can use its own reader.
class UnityBindings {
public:
    UnityBindings(V8Runtime& runtime, v8::Isolate* isolate, IBridge& bridge, bridge::StateStore& state);
    ~UnityBindings();

    // Installs `Unity` on the context's global object.
    void install(v8::Local<v8::Context> context);
    // navigator.clipboard, once there is a navigator. The clipboard belongs to the host, and
    // the bridge is the way there.
    void installClipboard(v8::Local<v8::Context> context);
    // Releases every handle; the pending calls are rejected first, so no promise
    // is left hanging when a document is replaced.
    void dispose();

    // Runs one message the host queued.
    void deliver(const BridgeMessage& message);
    // Runs the watch handlers of the keys that changed since the last time.
    void deliverState();

    IBridge& bridge() const { return bridge_; }

private:
    static void emitCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void onCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void offCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void callCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void watchCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void unwatchCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void writeTextCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void readTextCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static v8::Intercepted stateGetter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Value>& info);
    static v8::Intercepted stateSetter(v8::Local<v8::Name> name, v8::Local<v8::Value> value,
                                       const v8::PropertyCallbackInfo<void>& info);
    static v8::Intercepted stateQuery(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Integer>& info);
    static v8::Intercepted stateDeleter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Boolean>& info);
    static void stateEnumerator(const v8::PropertyCallbackInfo<v8::Array>& info);

    // The value of a state key, parsed once for each version; empty when the host has
    // not set it. `outVersion` gets the version of just this value, zero for none.
    v8::Local<v8::Value> stateValue(v8::Local<v8::Context> context, const std::string& key,
                                    uint64_t* outVersion = nullptr);

    // Serialises the call arguments from `first` onwards into a JSON array.
    // Returns false and leaves an exception pending when a value cannot be
    // converted (a function, a cyclic object).
    bool argumentsToJson(v8::Local<v8::Context> context, const v8::FunctionCallbackInfo<v8::Value>& info, int first,
                         std::string& out);
    // Parses a JSON array into `out`; an empty string means no arguments.
    bool jsonToArguments(v8::Local<v8::Context> context, const std::string& json, std::vector<v8::Local<v8::Value>>& out);

    // Sends a message that the host answers, which settles the promise.
    void ask(v8::Local<v8::Context> context, v8::Local<v8::Promise::Resolver> resolver, BridgeMessage message);
    void deliverSend(v8::Local<v8::Context> context, const BridgeMessage& message);
    void deliverReply(v8::Local<v8::Context> context, const BridgeMessage& message);

    V8Runtime& runtime_;
    v8::Isolate* isolate_;
    IBridge& bridge_;
    bridge::StateStore& state_;

    struct Watcher {
        uint64_t id = 0;
        uint64_t seen = 0; // the version of the key it was last given
        v8::Global<v8::Function> handler;
    };
    struct Parsed {
        uint64_t version = 0;
        v8::Global<v8::Value> value;
    };
    // key -> handlers, in registration order.
    std::unordered_map<std::string, std::vector<Watcher>> watchers_;
    std::unordered_map<std::string, Parsed> parsed_;
    uint64_t nextWatcher_ = 1;
    uint64_t deliveredVersion_ = 0; // of the state, as far as the watchers were told

    // name -> handlers, in registration order.
    std::unordered_map<std::string, std::vector<v8::Global<v8::Function>>> listeners_;
    // Calls waiting for a reply, by id.
    std::unordered_map<uint64_t, v8::Global<v8::Promise::Resolver>> pendingCalls_;
};

} // namespace xgu::js
