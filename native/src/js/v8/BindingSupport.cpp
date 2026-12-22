#include "js/v8/BindingSupport.h"

#include "core/Log.h"
#include "js/v8/V8Runtime.h"

namespace xgu::js {

void callbackFailed(v8::Isolate* isolate) noexcept {
    logException("a function that a script has called");
    if (!V8Runtime::isStopped(isolate)) {
        isolate->ThrowException(v8::Exception::Error(toV8(isolate, "the engine failed in this call, see the log")));
    }
}

uintptr_t typeTagOf(v8::Local<v8::Value> value) {
    if (value.IsEmpty() || !value->IsObject()) {
        return 0;
    }
    v8::Local<v8::Object> object = value.As<v8::Object>();
    if (object->InternalFieldCount() <= kTagField) {
        return 0;
    }
    return reinterpret_cast<uintptr_t>(object->GetAlignedPointerFromInternalField(kTagField));
}

void* nativeOf(v8::Local<v8::Value> value) {
    return value.As<v8::Object>()->GetAlignedPointerFromInternalField(kNativeField);
}

void setNative(v8::Local<v8::Object> wrapper, void* native, uintptr_t tag) {
    wrapper->SetAlignedPointerInInternalField(kNativeField, native);
    wrapper->SetAlignedPointerInInternalField(kTagField, reinterpret_cast<void*>(tag));
}

std::string toUtf8(v8::Isolate* isolate, v8::Local<v8::Value> value) {
    if (value.IsEmpty()) {
        return {};
    }
    v8::String::Utf8Value utf8(isolate, value);
    return *utf8 ? std::string(*utf8, static_cast<size_t>(utf8.length())) : std::string();
}

std::optional<std::string> textOf(v8::Isolate* isolate, v8::Local<v8::Value> value) {
    v8::Local<v8::String> text;
    if (!value->ToString(isolate->GetCurrentContext()).ToLocal(&text)) {
        return std::nullopt;
    }
    return toUtf8(isolate, text);
}

std::optional<std::string> textArgument(const Args& info, int index) {
    return textOf(info.GetIsolate(), info[index]);
}

std::optional<std::string> textOrNothing(v8::Isolate* isolate, v8::Local<v8::Value> value) {
    return value->IsNull() ? std::string() : textOf(isolate, value);
}

v8::Local<v8::String> toV8(v8::Isolate* isolate, std::string_view text) {
    return v8::String::NewFromUtf8(isolate, text.data(), v8::NewStringType::kNormal, static_cast<int>(text.size()))
        .FromMaybe(v8::String::Empty(isolate));
}

v8::Local<v8::String> toV8Utf16(v8::Isolate* isolate, std::u16string_view text) {
    return v8::String::NewFromTwoByte(isolate, reinterpret_cast<const uint16_t*>(text.data()),
                                      v8::NewStringType::kNormal, static_cast<int>(text.size()))
        .FromMaybe(v8::String::Empty(isolate));
}

void throwTypeError(v8::Isolate* isolate, std::string_view message) {
    if (V8Runtime::isStopped(isolate)) {
        return; // the script is on its way out; an error could be caught
    }
    isolate->ThrowException(v8::Exception::TypeError(toV8(isolate, message)));
}

void throwDomError(v8::Isolate* isolate, const char* name, std::string_view message) {
    if (V8Runtime::isStopped(isolate)) {
        return;
    }
    v8::Local<v8::Value> error = v8::Exception::Error(toV8(isolate, message));
    (void)error.As<v8::Object>()->Set(isolate->GetCurrentContext(), toV8(isolate, "name"), toV8(isolate, name));
    isolate->ThrowException(error);
}

DomBindings* bindingsOf(v8::Isolate* isolate) {
    V8Runtime* runtime = V8Runtime::forScript(isolate);
    return runtime ? runtime->domBindings() : nullptr;
}

v8::Local<v8::Value> wrapNode(v8::Isolate* isolate, dom::Node* node) {
    DomBindings* bindings = bindingsOf(isolate);
    if (!bindings) {
        return v8::Null(isolate);
    }
    return bindings->wrap(isolate->GetCurrentContext(), node);
}

dom::Node* receiverNode(const Args& info) {
    dom::Node* node = bindingsOf(info.GetIsolate()) ? DomBindings::unwrap(info.This()) : nullptr;
    if (!node) {
        throwTypeError(info.GetIsolate(), "not a DOM node");
    }
    return node;
}

dom::Element* receiverElement(const Args& info) {
    dom::Node* node = bindingsOf(info.GetIsolate()) ? DomBindings::unwrap(info.This()) : nullptr;
    if (!node || !node->isElement()) {
        throwTypeError(info.GetIsolate(), "not an Element");
        return nullptr;
    }
    return static_cast<dom::Element*>(node);
}

dom::Document* receiverDocument(const Args& info) {
    dom::Node* node = bindingsOf(info.GetIsolate()) ? DomBindings::unwrap(info.This()) : nullptr;
    if (!node || !node->isDocument()) {
        throwTypeError(info.GetIsolate(), "not a Document");
        return nullptr;
    }
    return static_cast<dom::Document*>(node);
}

dom::Element* receiverView(const Args& info) {
    dom::Element* element = bindingsOf(info.GetIsolate()) ? DomBindings::unwrapView(info.This()) : nullptr;
    if (!element) {
        throwTypeError(info.GetIsolate(), "not a view of an element");
    }
    return element;
}

bool readOption(v8::Local<v8::Context> context, v8::Local<v8::Value> options, const char* name,
                v8::Local<v8::Value>& out) {
    if (options.IsEmpty() || !options->IsObject()) {
        return false;
    }
    return options.As<v8::Object>()->Get(context, toV8(context->GetIsolate(), name)).ToLocal(&out) &&
           !out->IsUndefined();
}

void Members::property(const char* name, Callback getter, Callback setter, v8::Local<v8::Value> data) const {
    v8::Local<v8::FunctionTemplate> get = v8::FunctionTemplate::New(isolate_, getter, data);
    v8::Local<v8::FunctionTemplate> set;
    if (setter) {
        set = v8::FunctionTemplate::New(isolate_, setter, data);
    }
    target_->SetAccessorProperty(toV8(isolate_, name), get, set);
}

void Members::method(const char* name, Callback callback) const {
    target_->Set(isolate_, name, v8::FunctionTemplate::New(isolate_, callback));
}

void Members::iterator(Callback callback) const {
    target_->Set(v8::Symbol::GetIterator(isolate_), v8::FunctionTemplate::New(isolate_, callback), v8::DontEnum);
}

} // namespace xgu::js
