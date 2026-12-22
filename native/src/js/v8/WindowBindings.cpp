// What a page finds on `window` besides the document and the events.

#include "js/v8/BindingSupport.h"

#include "core/AssetLoader.h"
#include "core/Log.h"
#include "core/Storage.h"
#include "core/View.h"
#include "css/MediaQuery.h"
#include "css/SupportsCondition.h"
#include "dom/Document.h"
#include "dom/TextControl.h"
#include "input/SpatialNavigation.h"
#include "js/v8/V8Runtime.h"

#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace xgu::js {
namespace {

// --- localStorage and sessionStorage --------------------------------------------------
//
// localStorage is one for the process (LocalStorage), and a file the host names
// keeps it; sessionStorage belongs to the view and lasts across its reloads. The
// object of the page only says which of them it is.

enum class StorageKind : int32_t { Local = 0, Session = 1 };

std::optional<StorageKind> storageKind(v8::Local<v8::Value> storage) {
    if (typeTagOf(storage) != kTagStorage) {
        return std::nullopt;
    }
    v8::Local<v8::Value> kind = storage.As<v8::Object>()->GetInternalField(kStorageKindField).As<v8::Value>();
    return kind->IsInt32() && kind.As<v8::Int32>()->Value() == static_cast<int32_t>(StorageKind::Session)
               ? StorageKind::Session
               : StorageKind::Local;
}

std::optional<StorageKind> receiverStorage(const Args& info) {
    std::optional<StorageKind> kind = storageKind(info.This());
    if (!kind) {
        throwTypeError(info.GetIsolate(), "not a Storage");
    }
    return kind;
}

// Keys and values are text, whatever the script passes. False when making text
// of it threw, as for a Symbol.
bool textOf16(v8::Isolate* isolate, v8::Local<v8::Value> value, std::u16string& out) {
    v8::Local<v8::String> text;
    if (!value->ToString(isolate->GetCurrentContext()).ToLocal(&text)) {
        return false;
    }
    out.resize(static_cast<size_t>(text->Length()));
    if (!out.empty()) {
        text->Write(isolate, reinterpret_cast<uint16_t*>(out.data()), 0, text->Length(),
                    v8::String::NO_NULL_TERMINATION);
    }
    return true;
}

View* viewOf(v8::Isolate* isolate) {
    DomBindings* bindings = bindingsOf(isolate);
    return bindings ? &bindings->runtime().view() : nullptr;
}

std::string documentUrl(v8::Isolate* isolate) {
    DomBindings* bindings = bindingsOf(isolate);
    return bindings && bindings->document() ? FileAssetLoader::toFileUrl(bindings->document()->url()) : std::string();
}

// Runs fn(const StorageArea&) over the area of `kind`.
template <typename Fn>
void readArea(v8::Isolate* isolate, StorageKind kind, Fn&& fn) {
    if (kind == StorageKind::Local) {
        LocalStorage::instance().read(fn);
    } else if (View* view = viewOf(isolate)) {
        fn(static_cast<const StorageArea&>(view->sessionStorage()));
    }
}

// The value of a key, or nothing.
std::optional<std::u16string> itemOf(v8::Isolate* isolate, StorageKind kind, const std::u16string& key) {
    std::optional<std::u16string> value;
    readArea(isolate, kind, [&](const StorageArea& area) {
        if (const std::u16string* found = area.find(key)) {
            value = *found;
        }
    });
    return value;
}

// False after throwing the QuotaExceededError of a browser.
bool setItem(v8::Isolate* isolate, StorageKind kind, const std::u16string& key, const std::u16string& value) {
    StorageArea::SetResult result = StorageArea::SetResult::Unchanged;
    if (kind == StorageKind::Local) {
        View* view = viewOf(isolate);
        result = LocalStorage::instance().set(view ? view->id() : 0, documentUrl(isolate), key, value);
    } else if (View* view = viewOf(isolate)) {
        std::optional<std::u16string> previous;
        result = view->sessionStorage().set(key, value, previous);
    }
    if (result == StorageArea::SetResult::OverQuota) {
        throwDomError(isolate, "QuotaExceededError",
                      "Failed to execute 'setItem' on 'Storage': Setting the value of '" +
                          dom::utf16ToUtf8(key.substr(0, 64)) + "' exceeded the quota.");
        return false;
    }
    return true;
}

// False when there was no such key.
bool removeItem(v8::Isolate* isolate, StorageKind kind, const std::u16string& key) {
    bool removed = false;
    readArea(isolate, kind, [&](const StorageArea& area) { removed = area.find(key) != nullptr; });
    if (!removed) {
        return false;
    }
    if (kind == StorageKind::Local) {
        View* view = viewOf(isolate);
        LocalStorage::instance().remove(view ? view->id() : 0, documentUrl(isolate), key);
    } else if (View* view = viewOf(isolate)) {
        std::optional<std::u16string> previous;
        view->sessionStorage().remove(key, previous);
    }
    return true;
}

void getItemCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    const std::optional<StorageKind> kind = receiverStorage(info);
    std::u16string key;
    if (!kind || !textOf16(isolate, info[0], key)) {
        return;
    }
    const std::optional<std::u16string> value = itemOf(isolate, *kind, key);
    if (value) {
        info.GetReturnValue().Set(toV8Utf16(isolate, *value));
    } else {
        info.GetReturnValue().SetNull();
    }
}

v8::Intercepted storageGetter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    const std::optional<StorageKind> kind = storageKind(info.This());
    std::u16string key;
    if (!kind || !textOf16(isolate, name, key)) {
        return v8::Intercepted::kNo;
    }
    const std::optional<std::u16string> value = itemOf(isolate, *kind, key);
    if (!value) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(toV8Utf16(isolate, *value));
    return v8::Intercepted::kYes;
}

v8::Intercepted storageSetter(v8::Local<v8::Name> name, v8::Local<v8::Value> value,
                              const v8::PropertyCallbackInfo<void>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    const std::optional<StorageKind> kind = storageKind(info.This());
    std::u16string key;
    std::u16string text;
    if (!kind || !textOf16(isolate, name, key)) {
        return v8::Intercepted::kNo;
    }
    if (textOf16(isolate, value, text)) {
        setItem(isolate, *kind, key, text);
    }
    return v8::Intercepted::kYes;
}

v8::Intercepted storageDeleter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Boolean>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    const std::optional<StorageKind> kind = storageKind(info.This());
    std::u16string key;
    if (!kind || !textOf16(isolate, name, key) || !removeItem(isolate, *kind, key)) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(true);
    return v8::Intercepted::kYes;
}

void storageEnumerator(const v8::PropertyCallbackInfo<v8::Array>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    const std::optional<StorageKind> kind = storageKind(info.This());
    if (!kind) {
        return;
    }
    std::vector<std::u16string> keys;
    readArea(isolate, *kind, [&](const StorageArea& area) {
        for (const auto& [key, value] : area.entries()) {
            keys.push_back(key);
        }
    });
    std::vector<v8::Local<v8::Value>> names;
    names.reserve(keys.size());
    for (const std::u16string& key : keys) {
        names.push_back(toV8Utf16(isolate, key));
    }
    info.GetReturnValue().Set(v8::Array::New(isolate, names.data(), names.size()));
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
    const bool session = toUtf8(isolate, name) == "sessionStorage";
    storage->SetInternalField(
        kStorageKindField,
        v8::Integer::New(isolate, static_cast<int32_t>(session ? StorageKind::Session : StorageKind::Local)));
    info.GetReturnValue().Set(storage);
}

// The built-in storage.js hands over the function that fires `storage` on the
// window; the frames of the view call it for what other views changed.
void registerStorageEventsCallback(const Args& info) {
    if (DomBindings* bindings = bindingsOf(info.GetIsolate()); bindings && info[0]->IsFunction()) {
        bindings->setStorageDispatcher(info[0].As<v8::Function>());
    }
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

// CSS.supports(property, value) and CSS.supports(condition).
void supportsCallback(const Args& info) {
    if (info.Length() < 1) {
        throwTypeError(info.GetIsolate(), "CSS.supports expects a condition, or a property and a value");
        return;
    }
    const std::optional<std::string> first = textArgument(info, 0);
    const std::optional<std::string> value =
        first && info.Length() > 1 ? textArgument(info, 1) : std::optional<std::string>();
    if (!first || (info.Length() > 1 && !value)) {
        return;
    }
    // A condition may be a declaration without its parentheses.
    info.GetReturnValue().Set(value ? css::supportsDeclaration(*first, *value)
                                    : css::supportsCondition(*first).value_or(false) ||
                                          css::supportsCondition("(" + *first + ")").value_or(false));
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

// A promise reaction that runs what queueMicrotask was given. An error in there is
// an uncaught one, not a rejected promise.
void runMicrotaskCallback(const Args& info) {
    if (V8Runtime* runtime = V8Runtime::forScript(info.GetIsolate())) {
        runtime->callFunction(info.Data().As<v8::Function>(), v8::Undefined(info.GetIsolate()), 0, nullptr);
    }
}

void queueMicrotaskCallback(const Args& info) {
    if (!info[0]->IsFunction()) {
        throwTypeError(info.GetIsolate(), "queueMicrotask expects a function");
        return;
    }
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    v8::Local<v8::Promise::Resolver> resolver;
    v8::Local<v8::Function> run;
    if (v8::Function::New(context, guarded<runMicrotaskCallback>, info[0], 0, v8::ConstructorBehavior::kThrow)
            .ToLocal(&run) &&
        v8::Promise::Resolver::New(context).ToLocal(&resolver) &&
        resolver->Resolve(context, v8::Undefined(info.GetIsolate())).FromMaybe(false)) {
        (void)resolver->GetPromise()->Then(context, run);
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

void navigateCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    const std::optional<std::string> name = textArgument(info, 0);
    if (!name) {
        return;
    }
    const std::optional<input::Direction> direction = input::directionNamed(*name);
    if (!direction) {
        throwTypeError(isolate, "Failed to execute 'navigate' on 'Window': '" + *name +
                                    "' is not a direction; there are 'up', 'down', 'left' and 'right'.");
        return;
    }
    if (View* view = viewOf(isolate)) {
        view->navigate(*direction);
    }
}

} // namespace

void defineStorageMembers(const Members& members) {
    members.property("length", [](const Args& info) {
        if (const std::optional<StorageKind> kind = receiverStorage(info)) {
            size_t size = 0;
            readArea(info.GetIsolate(), *kind, [&](const StorageArea& area) { size = area.size(); });
            info.GetReturnValue().Set(static_cast<uint32_t>(size));
        }
    });
    members.method("getItem", guarded<getItemCallback>);
    members.method("setItem", [](const Args& info) {
        v8::Isolate* isolate = info.GetIsolate();
        const std::optional<StorageKind> kind = receiverStorage(info);
        std::u16string key;
        std::u16string value;
        if (kind && textOf16(isolate, info[0], key) && textOf16(isolate, info[1], value)) {
            setItem(isolate, *kind, key, value);
        }
    });
    members.method("removeItem", [](const Args& info) {
        v8::Isolate* isolate = info.GetIsolate();
        const std::optional<StorageKind> kind = receiverStorage(info);
        std::u16string key;
        if (kind && textOf16(isolate, info[0], key)) {
            removeItem(isolate, *kind, key);
        }
    });
    members.method("clear", [](const Args& info) {
        v8::Isolate* isolate = info.GetIsolate();
        const std::optional<StorageKind> kind = receiverStorage(info);
        if (kind == StorageKind::Local) {
            View* view = viewOf(isolate);
            LocalStorage::instance().clear(view ? view->id() : 0, documentUrl(isolate));
        } else if (View* view = kind ? viewOf(isolate) : nullptr) {
            view->sessionStorage().clear();
        }
    });
    members.method("key", [](const Args& info) {
        v8::Isolate* isolate = info.GetIsolate();
        info.GetReturnValue().SetNull();
        const std::optional<StorageKind> kind = receiverStorage(info);
        if (!kind) {
            return;
        }
        const uint32_t index = info[0]->Uint32Value(isolate->GetCurrentContext()).FromMaybe(0);
        std::optional<std::u16string> key;
        readArea(isolate, *kind, [&](const StorageArea& area) {
            if (const std::u16string* found = area.keyAt(index)) {
                key = *found;
            }
        });
        if (key) {
            info.GetReturnValue().Set(toV8Utf16(isolate, *key));
        }
    });
}

void installStorageHandlers(v8::Local<v8::ObjectTemplate> instance) {
    instance->SetHandler(v8::NamedPropertyHandlerConfiguration(
        guarded<storageGetter>, guarded<storageSetter>, nullptr, guarded<storageDeleter>, guarded<storageEnumerator>,
        v8::Local<v8::Value>(),
        static_cast<v8::PropertyHandlerFlags>(static_cast<int>(v8::PropertyHandlerFlags::kNonMasking) |
                                              static_cast<int>(v8::PropertyHandlerFlags::kOnlyInterceptStrings))));
}

void installWindow(DomBindings& bindings, v8::Local<v8::Context> context) {
    v8::Isolate* isolate = bindings.isolate();
    v8::Local<v8::Object> global = context->Global();
    const auto functionOf = [&](Callback callback, v8::Local<v8::Value> data) {
        return v8::Function::New(context, callback, data).FromMaybe(v8::Local<v8::Function>());
    };
    const auto define = [&](v8::Local<v8::Object> object, const char* name, v8::Local<v8::Value> value) {
        (void)object->DefineOwnProperty(context, toV8(isolate, name), value, v8::DontEnum);
    };
    // Accessors stay configurable, so a page may declare a variable of that name.
    const auto accessor = [&](const char* name, Callback getter, Callback setter) {
        v8::Local<v8::String> key = toV8(isolate, name);
        v8::Local<v8::Function> get = functionOf(getter, key);
        v8::Local<v8::Function> set = setter ? functionOf(setter, key) : v8::Local<v8::Function>();
        if (!get.IsEmpty()) {
            global->SetAccessorProperty(key, get, set, v8::DontEnum);
        }
    };

    define(global, "self", global);
    accessor("innerWidth", guarded<innerSizeCallback<true>>, guarded<missingSetter>);
    accessor("innerHeight", guarded<innerSizeCallback<false>>, guarded<missingSetter>);
    accessor("devicePixelRatio", guarded<devicePixelRatioCallback>, guarded<missingSetter>);

    const std::pair<const char*, Callback> methods[] = {
        {"getComputedStyle", guarded<getComputedStyleCallback>},
        {"queueMicrotask", guarded<queueMicrotaskCallback>},
        {"structuredClone", guarded<structuredCloneCallback>},
        {"navigate", guarded<navigateCallback>},
        // Taken away by the built-in media.js, which makes matchMedia of it.
        {"__xguMedia", guarded<evaluateMediaCallback>},
        // And by storage.js, which hands over what fires `storage`.
        {"__xguStorage", guarded<registerStorageEventsCallback>}};
    for (const auto& [name, callback] : methods) {
        if (v8::Local<v8::Function> function = functionOf(callback, {}); !function.IsEmpty()) {
            define(global, name, function);
        }
    }

    v8::Local<v8::Object> css = v8::Object::New(isolate);
    if (v8::Local<v8::Function> supports = functionOf(guarded<supportsCallback>, {}); !supports.IsEmpty()) {
        define(css, "supports", supports);
    }
    define(global, "CSS", css);

    v8::Local<v8::Object> navigator = v8::Object::New(isolate);
    define(navigator, "userAgent", toV8(isolate, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) xploit_game_ui"));
    define(navigator, "platform", toV8(isolate, "Win32"));
    define(global, "navigator", navigator);

    for (const char* name : {"localStorage", "sessionStorage"}) {
        (void)global->SetLazyDataProperty(context, toV8(isolate, name), guarded<createStorage>, v8::Local<v8::Value>(),
                                          v8::DontEnum);
    }
    for (const char* name : {"fetch", "XMLHttpRequest", "WebSocket", "location", "history", "alert"}) {
        accessor(name, guarded<missingGetter>, guarded<missingSetter>);
    }
}

} // namespace xgu::js
