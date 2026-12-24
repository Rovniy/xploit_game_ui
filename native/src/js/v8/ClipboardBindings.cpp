// DataTransfer, the clipboardData of a `copy`, `cut` or `paste` event. Only plain text goes
// through the clipboard, so that is the one format it knows.

#include "core/Atom.h"
#include "dom/Event.h"
#include "js/v8/BindingSupport.h"

#include <optional>
#include <string>

namespace xgu::js {
namespace {

dom::ClipboardData* receiverData(const Args& info) {
    dom::ClipboardData* data = bindingsOf(info.GetIsolate()) ? clipboardDataOf(info.This()) : nullptr;
    if (!data) {
        throwTypeError(info.GetIsolate(), "Illegal invocation");
    }
    return data;
}

// "text" is an old name for it, and a charset may follow.
bool isPlainText(std::string_view format) {
    const Atom lowered = Atom::lowered(format);
    const std::string_view name = lowered.view();
    return name == "text" || name == "text/plain" || name.substr(0, 11) == "text/plain;";
}

void typesCallback(const Args& info) {
    if (const dom::ClipboardData* data = receiverData(info)) {
        v8::Isolate* isolate = info.GetIsolate();
        v8::Local<v8::Value> format = toV8(isolate, "text/plain");
        info.GetReturnValue().Set(v8::Array::New(isolate, &format, data->text ? 1 : 0));
    }
}

void getDataCallback(const Args& info) {
    const std::optional<std::string> format = textArgument(info, 0);
    const dom::ClipboardData* data = format ? receiverData(info) : nullptr;
    if (data) {
        const bool known = data->text && isPlainText(*format);
        info.GetReturnValue().Set(toV8(info.GetIsolate(), known ? std::string_view(*data->text) : std::string_view()));
    }
}

void setDataCallback(const Args& info) {
    const std::optional<std::string> format = textArgument(info, 0);
    std::optional<std::string> text = format ? textArgument(info, 1) : std::nullopt;
    dom::ClipboardData* data = text ? receiverData(info) : nullptr;
    if (!data || data->readOnly) {
        return;
    }
    if (isPlainText(*format)) {
        data->text = std::move(text);
    } else if (DomBindings* bindings = bindingsOf(info.GetIsolate())) {
        bindings->warnOnce("DataTransfer.setData(): only \"text/plain\" goes into the clipboard, not \"" +
                           format->substr(0, 60) + "\"");
    }
}

void clearDataCallback(const Args& info) {
    std::optional<std::string> format = "text";
    if (info.Length() > 0 && !info[0]->IsUndefined()) {
        format = textArgument(info, 0);
    }
    dom::ClipboardData* data = format ? receiverData(info) : nullptr;
    if (data && !data->readOnly && isPlainText(*format)) {
        data->text.reset();
    }
}

} // namespace

v8::Local<v8::Value> wrapClipboardData(v8::Isolate* isolate, dom::ClipboardData* data) {
    DomBindings* bindings = bindingsOf(isolate);
    if (!bindings || !data) {
        return v8::Null(isolate);
    }
    return bindings->wrapObject(isolate->GetCurrentContext(), Interface::DataTransfer, data, kTagDataTransfer,
                                RefPtr<RefCounted>(data), data->wrapperSlot());
}

dom::ClipboardData* clipboardDataOf(v8::Local<v8::Value> value) {
    return typeTagOf(value) == kTagDataTransfer ? static_cast<dom::ClipboardData*>(nativeOf(value)) : nullptr;
}

void constructDataTransfer(const Args& info) {
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    if (!info.IsConstructCall() || !bindings) {
        throwTypeError(info.GetIsolate(), "Failed to construct 'DataTransfer': Please use the 'new' operator, this DOM "
                                          "object constructor cannot be called as a function.");
        return;
    }
    const RefPtr<dom::ClipboardData> data = makeRef<dom::ClipboardData>();
    bindings->adoptObject(info.This(), data.get(), kTagDataTransfer, RefPtr<RefCounted>(data.get()),
                          data->wrapperSlot());
}

void defineClipboardMembers(Interface interface, const Members& members) {
    if (interface != Interface::DataTransfer) {
        return;
    }
    members.property("types", guarded<typesCallback>);
    members.method("getData", guarded<getDataCallback>);
    members.method("setData", guarded<setDataCallback>);
    members.method("clearData", guarded<clearDataCallback>);
}

} // namespace xgu::js
