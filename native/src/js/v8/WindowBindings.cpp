// What a page finds on `window` besides the document and the events.

#include "js/v8/BindingSupport.h"

#include "core/Log.h"
#include "core/View.h"
#include "css/MediaQuery.h"
#include "js/v8/V8Runtime.h"

#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace xgu::js {
namespace {

// --- localStorage and sessionStorage --------------------------------------------------
//
// The entries live in a Map behind the object and go away with the page. It is
// there for libraries that expect the object to exist; what has to last belongs to
// the game's own save data.

v8::Local<v8::Map> storageMap(v8::Local<v8::Value> storage) {
    if (typeTagOf(storage) != kTagStorage) {
        return {};
    }
    return storage.As<v8::Object>()->GetInternalField(kStorageMapField).As<v8::Value>().As<v8::Map>();
}

v8::Local<v8::Map> receiverStorage(const Args& info) {
    v8::Local<v8::Map> map = storageMap(info.This());
    if (map.IsEmpty()) {
        throwTypeError(info.GetIsolate(), "not a Storage");
    }
    return map;
}

// Keys and values are text, whatever the script passes.
v8::Local<v8::Value> asText(v8::Isolate* isolate, v8::Local<v8::Value> value) {
    return value->ToString(isolate->GetCurrentContext()).FromMaybe(v8::String::Empty(isolate));
}

std::vector<v8::Local<v8::Value>> storageKeys(v8::Local<v8::Context> context, v8::Local<v8::Map> map) {
    std::vector<v8::Local<v8::Value>> keys;
    v8::Local<v8::Array> entries = map->AsArray(); // key, value, key, value, ...
    for (uint32_t i = 0; i < entries->Length(); i += 2) {
        v8::Local<v8::Value> key;
        if (entries->Get(context, i).ToLocal(&key)) {
            keys.push_back(key);
        }
    }
    return keys;
}

void getItemCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    v8::Local<v8::Map> map = receiverStorage(info);
    v8::Local<v8::Value> value;
    info.GetReturnValue().SetNull();
    if (!map.IsEmpty() && map->Get(isolate->GetCurrentContext(), asText(isolate, info[0])).ToLocal(&value) &&
        !value->IsUndefined()) {
        info.GetReturnValue().Set(value);
    }
}

v8::Intercepted storageGetter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Value>& info) {
    v8::Local<v8::Map> map = storageMap(info.This());
    v8::Local<v8::Value> value;
    if (map.IsEmpty() || !map->Get(info.GetIsolate()->GetCurrentContext(), name).ToLocal(&value) ||
        value->IsUndefined()) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(value);
    return v8::Intercepted::kYes;
}

v8::Intercepted storageSetter(v8::Local<v8::Name> name, v8::Local<v8::Value> value,
                              const v8::PropertyCallbackInfo<void>& info) {
    v8::Local<v8::Map> map = storageMap(info.This());
    if (map.IsEmpty()) {
        return v8::Intercepted::kNo;
    }
    (void)map->Set(info.GetIsolate()->GetCurrentContext(), name, asText(info.GetIsolate(), value));
    return v8::Intercepted::kYes;
}

v8::Intercepted storageDeleter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Boolean>& info) {
    v8::Local<v8::Map> map = storageMap(info.This());
    if (map.IsEmpty() || !map->Delete(info.GetIsolate()->GetCurrentContext(), name).FromMaybe(false)) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(true);
    return v8::Intercepted::kYes;
}

void storageEnumerator(const v8::PropertyCallbackInfo<v8::Array>& info) {
    v8::Local<v8::Map> map = storageMap(info.This());
    if (!map.IsEmpty()) {
        std::vector<v8::Local<v8::Value>> keys = storageKeys(info.GetIsolate()->GetCurrentContext(), map);
        info.GetReturnValue().Set(v8::Array::New(info.GetIsolate(), keys.data(), keys.size()));
    }
}

// Runs once, when the page first touches the object.
void createStorage(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    DomBindings* bindings = bindingsOf(isolate);
    v8::Local<v8::Object> storage;
    if (!bindings || !bindings->templateFor(Interface::Storage)
                          ->InstanceTemplate()
                          ->NewInstance(isolate->GetCurrentContext())
                          .ToLocal(&storage)) {
        return;
    }
    setNative(storage, nullptr, kTagStorage);
    storage->SetInternalField(kStorageMapField, v8::Map::New(isolate));
    bindings->warnOnce(toUtf8(isolate, name) + " is kept in memory and is empty again after a reload");
    info.GetReturnValue().Set(storage);
}

// --- what a game UI does not have --------------------------------------------------------

void missingGetter(const Args& info) {
    if (DomBindings* bindings = bindingsOf(info.GetIsolate())) {
        bindings->warnOnce(toUtf8(info.GetIsolate(), info.Data()) +
                           " is not available; ask the game through Unity.call()");
    }
}

// A page may bring its own.
void missingSetter(const Args& info) {
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    (void)context->Global()->DefineOwnProperty(context, info.Data().As<v8::String>(), info[0]);
}

// --- the rest ------------------------------------------------------------------------------

template <bool Width>
void innerSizeCallback(const Args& info) {
    if (const V8Runtime* runtime = V8Runtime::forScript(info.GetIsolate())) {
        const View& view = runtime->view();
        const float ratio = view.devicePixelRatio() > 0.0f ? view.devicePixelRatio() : 1.0f;
        const auto pixels = static_cast<float>(Width ? view.width() : view.height());
        info.GetReturnValue().Set(static_cast<double>(std::round(pixels / ratio)));
    }
}

// What the built-in media.js asks: [whether the query matches the view now, its
// text]. With a true second argument, what is wrong with it is logged.
void evaluateMediaCallback(const Args& info) {
    const V8Runtime* runtime = V8Runtime::forScript(info.GetIsolate());
    if (!runtime) {
        return;
    }
    v8::Isolate* isolate = info.GetIsolate();
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    v8::String::Utf8Value text(isolate, info[0]);
    const std::string_view query(*text ? *text : "", *text ? static_cast<size_t>(text.length()) : 0);
    std::vector<std::string> problems;
    const std::shared_ptr<const css::MediaQueryList> list = css::MediaQueryList::parse(query, &problems);
    if (info[1]->IsTrue()) {
        for (const std::string& problem : problems) {
            XGU_LOG_WARNING("matchMedia(\"%s\"): %s", std::string(query).c_str(), problem.c_str());
        }
    }
    const View& view = runtime->view();
    const float ratio = view.devicePixelRatio() > 0.0f ? view.devicePixelRatio() : 1.0f;
    const css::MediaEnvironment environment{static_cast<float>(view.width()) / ratio,
                                            static_cast<float>(view.height()) / ratio, ratio};
    v8::Local<v8::Array> result = v8::Array::New(isolate, 2);
    (void)result->Set(context, 0, v8::Boolean::New(isolate, list->matches(environment)));
    (void)result->Set(context, 1, toV8(isolate, list->text()));
    info.GetReturnValue().Set(result);
}

void devicePixelRatioCallback(const Args& info) {
    if (const V8Runtime* runtime = V8Runtime::forScript(info.GetIsolate())) {
        info.GetReturnValue().Set(static_cast<double>(runtime->view().devicePixelRatio()));
    }
}

void getComputedStyleCallback(const Args& info) {
    dom::Node* node = DomBindings::unwrap(info[0]);
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    if (!node || !node->isElement() || !bindings) {
        throwTypeError(info.GetIsolate(), "getComputedStyle expects an element");
        return;
    }
    auto& element = static_cast<dom::Element&>(*node);
    // The second argument names a pseudo-element; ::before and ::after are the ones there are.
    css::PseudoElement pseudo = css::PseudoElement::None;
    if (info.Length() > 1 && info[1]->IsString()) {
        const std::string name = toUtf8(info.GetIsolate(), info[1]);
        if (name == "::before" || name == ":before") {
            pseudo = css::PseudoElement::Before;
        } else if (name == "::after" || name == ":after") {
            pseudo = css::PseudoElement::After;
        }
    }
    dom::Element& target = pseudo == css::PseudoElement::None ? element : element.ensurePseudoElement(pseudo);
    info.GetReturnValue().Set(bindings->computedStyleOf(info.GetIsolate()->GetCurrentContext(), target));
}

void queueMicrotaskCallback(const Args& info) {
    if (!info[0]->IsFunction()) {
        throwTypeError(info.GetIsolate(), "queueMicrotask expects a function");
        return;
    }
    // Through a promise, so that an error in the function is reported like one in
    // any other promise reaction.
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    v8::Local<v8::Promise::Resolver> resolver;
    if (v8::Promise::Resolver::New(context).ToLocal(&resolver) &&
        resolver->Resolve(context, v8::Undefined(info.GetIsolate())).FromMaybe(false)) {
        (void)resolver->GetPromise()->Then(context, info[0].As<v8::Function>());
    }
}

void structuredCloneCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    v8::ValueSerializer serializer(isolate);
    serializer.WriteHeader();
    if (!serializer.WriteValue(context, info[0]).FromMaybe(false)) {
        return; // a function or a DOM object; the exception is pending
    }
    const std::pair<uint8_t*, size_t> data = serializer.Release();
    v8::Local<v8::Value> copy;
    {
        v8::ValueDeserializer deserializer(isolate, data.first, data.second);
        if (deserializer.ReadHeader(context).FromMaybe(false) && deserializer.ReadValue(context).ToLocal(&copy)) {
            info.GetReturnValue().Set(copy);
        }
    }
    std::free(data.first);
}

} // namespace

void defineStorageMembers(const Members& members) {
    members.property("length", [](const Args& info) {
        if (v8::Local<v8::Map> map = receiverStorage(info); !map.IsEmpty()) {
            info.GetReturnValue().Set(static_cast<uint32_t>(map->Size()));
        }
    });
    members.method("getItem", getItemCallback);
    members.method("setItem", [](const Args& info) {
        v8::Isolate* isolate = info.GetIsolate();
        if (v8::Local<v8::Map> map = receiverStorage(info); !map.IsEmpty()) {
            (void)map->Set(isolate->GetCurrentContext(), asText(isolate, info[0]), asText(isolate, info[1]));
        }
    });
    members.method("removeItem", [](const Args& info) {
        v8::Isolate* isolate = info.GetIsolate();
        if (v8::Local<v8::Map> map = receiverStorage(info); !map.IsEmpty()) {
            (void)map->Delete(isolate->GetCurrentContext(), asText(isolate, info[0]));
        }
    });
    members.method("clear", [](const Args& info) {
        if (v8::Local<v8::Map> map = receiverStorage(info); !map.IsEmpty()) {
            map->Clear();
        }
    });
    members.method("key", [](const Args& info) {
        v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
        info.GetReturnValue().SetNull();
        if (v8::Local<v8::Map> map = receiverStorage(info); !map.IsEmpty()) {
            const std::vector<v8::Local<v8::Value>> keys = storageKeys(context, map);
            const uint32_t index = info[0]->Uint32Value(context).FromMaybe(0);
            if (index < keys.size()) {
                info.GetReturnValue().Set(keys[index]);
            }
        }
    });
}

void installStorageHandlers(v8::Local<v8::ObjectTemplate> instance) {
    instance->SetHandler(v8::NamedPropertyHandlerConfiguration(
        storageGetter, storageSetter, nullptr, storageDeleter, storageEnumerator, v8::Local<v8::Value>(),
        static_cast<v8::PropertyHandlerFlags>(static_cast<int>(v8::PropertyHandlerFlags::kNonMasking) |
                                              static_cast<int>(v8::PropertyHandlerFlags::kOnlyInterceptStrings))));
}

void installWindow(DomBindings& bindings, v8::Local<v8::Context> context) {
    v8::Isolate* isolate = bindings.isolate();
    v8::Local<v8::Object> global = context->Global();
    const auto functionOf = [&](v8::FunctionCallback callback, v8::Local<v8::Value> data) {
        return v8::Function::New(context, callback, data).FromMaybe(v8::Local<v8::Function>());
    };
    const auto define = [&](v8::Local<v8::Object> object, const char* name, v8::Local<v8::Value> value) {
        (void)object->DefineOwnProperty(context, toV8(isolate, name), value, v8::DontEnum);
    };
    // Accessors stay configurable, so a page may declare a variable of that name.
    const auto accessor = [&](const char* name, v8::FunctionCallback getter, v8::FunctionCallback setter) {
        v8::Local<v8::String> key = toV8(isolate, name);
        v8::Local<v8::Function> get = functionOf(getter, key);
        v8::Local<v8::Function> set = setter ? functionOf(setter, key) : v8::Local<v8::Function>();
        if (!get.IsEmpty()) {
            global->SetAccessorProperty(key, get, set, v8::DontEnum);
        }
    };

    define(global, "self", global);
    accessor("innerWidth", innerSizeCallback<true>, missingSetter);
    accessor("innerHeight", innerSizeCallback<false>, missingSetter);
    accessor("devicePixelRatio", devicePixelRatioCallback, missingSetter);

    const std::pair<const char*, v8::FunctionCallback> methods[] = {
        {"getComputedStyle", getComputedStyleCallback},
        {"queueMicrotask", queueMicrotaskCallback},
        {"structuredClone", structuredCloneCallback},
        // Taken away by the built-in media.js, which makes matchMedia of it.
        {"__xguMedia", evaluateMediaCallback}};
    for (const auto& [name, callback] : methods) {
        if (v8::Local<v8::Function> function = functionOf(callback, {}); !function.IsEmpty()) {
            define(global, name, function);
        }
    }

    v8::Local<v8::Object> navigator = v8::Object::New(isolate);
    define(navigator, "userAgent", toV8(isolate, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) xploit_game_ui"));
    define(navigator, "platform", toV8(isolate, "Win32"));
    define(global, "navigator", navigator);

    for (const char* name : {"localStorage", "sessionStorage"}) {
        (void)global->SetLazyDataProperty(context, toV8(isolate, name), createStorage, v8::Local<v8::Value>(),
                                          v8::DontEnum);
    }
    for (const char* name : {"fetch", "XMLHttpRequest", "WebSocket", "location", "history", "alert"}) {
        accessor(name, missingGetter, missingSetter);
    }
}

} // namespace xgu::js
