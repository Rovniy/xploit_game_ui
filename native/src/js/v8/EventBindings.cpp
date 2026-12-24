// Listeners, on* handlers and the event objects.

#include "js/v8/BindingSupport.h"

#include "core/View.h"
#include "dom/Event.h"
#include "dom/EventTarget.h"
#include "input/ElementGeometry.h"
#include "js/v8/ErrorReports.h"
#include "js/v8/V8Runtime.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>

namespace xgu::js {
namespace {

// Events of the window. <body onload="..."> sets the window's handler, too.
bool isWindowEvent(std::string_view type) {
    return type == "load" || type == "resize" || type == "storage" || type == "error" ||
           type == "unhandledrejection" || type == "rejectionhandled";
}

// --- listeners --------------------------------------------------------------------------

// A registration made by a script: a listener, or the on* handler of a node.
//
// The function itself hangs off the wrapper of the node (DomBindings::listenersOf)
// and is only referred to weakly here. A strong handle would keep everything the
// function has closed over alive, the node and its wrapper included, for as long
// as the node exists, and the wrapper keeps the node: nothing would ever go.
class JsEventListener final : public dom::EventListener, public DomBindings::HandleOwner {
public:
    // A function, or an object with a handleEvent method.
    JsEventListener(DomBindings& bindings, v8::Local<v8::Object> callback, bool onWindow)
        : bindings_(&bindings), id_(bindings.nextListenerId()), onWindow_(onWindow),
          callback_(bindings.isolate(), callback) {
        callback_.SetWeak();
        bindings.addHandleOwner(*this);
    }
    // The handler called `name` ("onclick"), whatever it is when the event comes.
    JsEventListener(DomBindings& bindings, const Atom& name, bool onWindow)
        : bindings_(&bindings), onWindow_(onWindow), handlerName_(name) {
        bindings.addHandleOwner(*this);
    }
    ~JsEventListener() override {
        if (bindings_) {
            bindings_->removeHandleOwner(*this);
        }
    }

    // Keeps the callback alive as long as the node has the registration.
    void store(v8::Local<v8::Context> context, dom::Node& node) {
        v8::Isolate* isolate = context->GetIsolate();
        v8::Local<v8::Map> listeners = bindings_->listenersOf(context, node, true);
        if (!listeners.IsEmpty()) {
            (void)listeners->Set(context, v8::Integer::NewFromUnsigned(isolate, id_), callback_.Get(isolate));
        }
    }

    void handleEvent(dom::Event& event) override;

    bool isSameAs(const dom::EventListener& other) const override {
        if (other.typeTag() != tag()) {
            return false;
        }
        const auto& js = static_cast<const JsEventListener&>(other);
        if (onWindow_ != js.onWindow_ || handlerName_ != js.handlerName_) {
            return false;
        }
        return !handlerName_.empty() ||
               (!callback_.IsEmpty() && !js.callback_.IsEmpty() && callback_ == js.callback_);
    }

    const void* typeTag() const override { return tag(); }
    static const void* tag() {
        static const char kTag = 0;
        return &kTag;
    }

    void removedFrom(dom::Node& node) override {
        if (!bindings_ || !handlerName_.empty()) {
            return;
        }
        v8::Isolate* isolate = bindings_->isolate();
        v8::Isolate::Scope isolateScope(isolate);
        v8::HandleScope scope(isolate);
        v8::Local<v8::Context> context = bindings_->runtime().context();
        if (context.IsEmpty()) {
            return;
        }
        v8::Local<v8::Map> listeners = bindings_->listenersOf(context, node, false);
        if (!listeners.IsEmpty()) {
            (void)listeners->Delete(context, v8::Integer::NewFromUnsigned(isolate, id_));
        }
    }

    void releaseHandles() override {
        callback_.Reset();
        bindings_ = nullptr;
    }

private:
    DomBindings* bindings_; // null once the isolate is gone
    uint32_t id_ = 0;
    bool onWindow_ = false;
    Atom handlerName_;
    v8::Global<v8::Object> callback_;
};

// Where the handler of a node is kept in its listener map.
v8::Local<v8::String> handlerKey(v8::Isolate* isolate, const Atom& name, bool onWindow) {
    return toV8(isolate, onWindow ? "window." + name.string() : name.string());
}

void JsEventListener::handleEvent(dom::Event& event) {
    if (!bindings_ || !event.currentTarget()) {
        return;
    }
    V8Runtime& runtime = bindings_->runtime();
    v8::Isolate* isolate = bindings_->isolate();
    v8::Isolate::Scope isolateScope(isolate);
    v8::HandleScope scope(isolate);
    v8::Local<v8::Context> context = runtime.context();
    if (context.IsEmpty()) {
        return;
    }
    v8::Context::Scope contextScope(context);
    v8::Local<v8::Value> thisValue = context->Global();
    if (!onWindow_) {
        thisValue = bindings_->wrap(context, event.currentTarget());
    }
    event.currentTargetIsWindow = onWindow_;
    v8::Local<v8::Value> argv[2] = {bindings_->wrapEvent(context, &event), v8::Undefined(isolate)};

    if (!handlerName_.empty()) {
        argv[1] = handlerKey(isolate, handlerName_, onWindow_);
        runtime.callFunction(bindings_->handlerCaller(context), thisValue, 2, argv);
        return;
    }
    if (callback_.IsEmpty()) {
        return;
    }
    v8::Local<v8::Object> callback = callback_.Get(isolate);
    if (!callback->IsFunction()) {
        thisValue = callback;
        v8::TryCatch guard(isolate);
        v8::Local<v8::Value> method;
        if (!callback->Get(context, toV8(isolate, "handleEvent")).ToLocal(&method) || !method->IsFunction()) {
            runtime.reportException(guard, context); // when a getter threw
            return;
        }
        callback = method.As<v8::Object>();
    }
    runtime.callFunction(callback.As<v8::Function>(), thisValue, 1, argv);
}

// The node an EventTarget method was called on. A receiver that is not a wrapper
// is the window, which shares the document's listeners.
dom::Node* eventTargetReceiver(const Args& info, bool& onWindow) {
    if (dom::Node* node = DomBindings::unwrap(info.This())) {
        onWindow = false;
        return node;
    }
    onWindow = true;
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    return bindings ? bindings->document() : nullptr;
}

// The third argument is the capture flag or an object.
void readListenerOptions(const Args& info, bool& capture, bool& once) {
    v8::Isolate* isolate = info.GetIsolate();
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    if (!info[2]->IsObject()) {
        capture = info[2]->BooleanValue(isolate);
        return;
    }
    v8::Local<v8::Value> value;
    capture = readOption(context, info[2], "capture", value) && value->BooleanValue(isolate);
    once = readOption(context, info[2], "once", value) && value->BooleanValue(isolate);
    if (readOption(context, info[2], "signal", value)) {
        if (DomBindings* bindings = bindingsOf(isolate)) {
            bindings->warnOnce("addEventListener: the signal option is ignored; use removeEventListener");
        }
    }
}

// What authors commonly wait for in vain, and what there is instead.
void warnAboutUnsupportedEvent(DomBindings& bindings, std::string_view type) {
    static constexpr std::pair<std::string_view, std::string_view> kUnsupported[] = {
        {"pointerdown", "mousedown"},   {"pointerup", "mouseup"},       {"pointermove", "mousemove"},
        {"pointerenter", "mouseenter"}, {"pointerleave", "mouseleave"}, {"touchstart", "mousedown"},
        {"touchend", "mouseup"},        {"touchmove", "mousemove"},     {"keypress", "keydown"},
        {"dragstart", "mousedown"},     {"drop", "mouseup"},            {"submit", "click"},
        {"hashchange", ""},             {"popstate", ""},               {"compositionend", "input"}};
    for (const auto& [name, instead] : kUnsupported) {
        if (name == type) {
            bindings.warnOnce("\"" + std::string(type) + "\" events are not fired" +
                              (instead.empty() ? "" : "; listen to \"" + std::string(instead) + "\""));
        }
    }
}

void addEventListenerCallback(const Args& info) {
    bool onWindow = false;
    dom::Node* node = eventTargetReceiver(info, onWindow);
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    if (!node || !bindings || !info[1]->IsObject()) {
        return;
    }
    const std::optional<std::string> name = textArgument(info, 0);
    if (!name) {
        return;
    }
    bool capture = false;
    bool once = false;
    readListenerOptions(info, capture, once);
    const Atom type(*name);
    warnAboutUnsupportedEvent(*bindings, type.view());
    RefPtr<JsEventListener> listener = makeRef<JsEventListener>(*bindings, info[1].As<v8::Object>(), onWindow);
    if (node->addEventListener(type, listener, capture, once)) {
        listener->store(info.GetIsolate()->GetCurrentContext(), *node);
    }
}

void removeEventListenerCallback(const Args& info) {
    bool onWindow = false;
    dom::Node* node = eventTargetReceiver(info, onWindow);
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    if (!node || !bindings || !info[1]->IsObject()) {
        return;
    }
    const std::optional<std::string> name = textArgument(info, 0);
    if (!name) {
        return;
    }
    bool capture = false;
    bool once = false;
    readListenerOptions(info, capture, once);
    const std::optional<Atom> type = Atom::find(*name);
    if (!type) {
        return; // nobody has ever listened to it
    }
    const RefPtr<JsEventListener> same = makeRef<JsEventListener>(*bindings, info[1].As<v8::Object>(), onWindow);
    node->removeEventListener(*type, *same, capture);
}

void dispatchEventCallback(const Args& info) {
    bool onWindow = false;
    dom::Node* node = eventTargetReceiver(info, onWindow);
    dom::Event* event = DomBindings::unwrapEvent(info[0]);
    if (!node || !event) {
        throwTypeError(info.GetIsolate(), "dispatchEvent expects an Event");
        return;
    }
    if (event->dispatching()) {
        throwDomError(info.GetIsolate(), "InvalidStateError", "the event is already being dispatched");
        return;
    }
    RefPtr<dom::Node> keepNode(node);
    RefPtr<dom::Event> keepEvent(event);
    // A click does what it does for the user, also when a script makes it.
    dom::FocusController* controller = node->document() ? node->document()->focusController() : nullptr;
    const bool isClick = node->isElement() && event->category() == dom::EventCategory::Mouse &&
                         event->type() == dom::eventNames::click();
    info.GetReturnValue().Set(controller && isClick
                                  ? controller->dispatchClick(static_cast<dom::Element&>(*node), *event)
                                  : dom::dispatchEvent(*node, *event));
}

// --- on* handlers --------------------------------------------------------------------------

// window.onerror, which takes the parts of an ErrorEvent as arguments.
bool isWindowErrorHandler(v8::Isolate* isolate, v8::Local<v8::String> key) {
    return key->StringEquals(v8::String::NewFromUtf8Literal(isolate, "window.onerror"));
}

// The function behind a handler: what a script has assigned, or the attribute,
// compiled when it is first needed. Throws what the compiler throws.
v8::MaybeLocal<v8::Function> handlerOf(v8::Local<v8::Context> context, DomBindings& bindings, dom::Node& node,
                                       v8::Local<v8::String> key) {
    v8::Isolate* isolate = context->GetIsolate();
    v8::Local<v8::Map> listeners = bindings.listenersOf(context, node, false);
    v8::Local<v8::Value> known;
    if (!listeners.IsEmpty() && listeners->Get(context, key).ToLocal(&known) && !known->IsUndefined()) {
        return known->IsFunction() ? known.As<v8::Function>() : v8::Local<v8::Function>();
    }
    // The handlers of the window come from the attributes of <body>.
    const dom::Element* element = node.isElement() ? static_cast<dom::Element*>(&node) : nullptr;
    std::string name = toUtf8(isolate, key);
    if (constexpr std::string_view kWindow = "window."; name.starts_with(kWindow)) {
        name.erase(0, kWindow.size());
        element = bindings.document() ? bindings.document()->body() : nullptr;
    }
    const std::string* source = element ? element->getAttribute(Atom(name)) : nullptr;
    if (!source) {
        return {};
    }
    v8::ScriptOrigin origin(toV8(isolate, name + " attribute"));
    v8::ScriptCompiler::Source code(toV8(isolate, *source), origin);
    v8::Local<v8::String> parameters[] = {toV8(isolate, "event"), toV8(isolate, "source"), toV8(isolate, "lineno"),
                                          toV8(isolate, "colno"), toV8(isolate, "error")};
    const size_t count = isWindowErrorHandler(isolate, key) ? std::size(parameters) : 1;
    v8::Local<v8::Function> function;
    if (!v8::ScriptCompiler::CompileFunction(context, &code, count, parameters).ToLocal(&function)) {
        return {};
    }
    listeners = bindings.listenersOf(context, node, true);
    if (!listeners.IsEmpty()) {
        (void)listeners->Set(context, key, function);
    }
    return function;
}

// Called like a listener, with the event and the key of the handler. It is a
// function of its own so that whatever goes wrong inside is reported in one place.
void callHandlerCallback(const Args& info) {
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    dom::Event* event = DomBindings::unwrapEvent(info[0]);
    if (!bindings || !event || !event->currentTarget()) {
        return;
    }
    const v8::Local<v8::String> key = info[1].As<v8::String>();
    v8::Local<v8::Function> handler;
    if (!handlerOf(context, *bindings, *event->currentTarget(), key).ToLocal(&handler)) {
        return;
    }
    v8::Local<v8::Value> arguments[5];
    ErrorReports* errors = isWindowErrorHandler(info.GetIsolate(), key) ? bindings->runtime().errors() : nullptr;
    const bool isErrorEvent = errors && errors->handlerArguments(context, info[0], arguments);
    if (!isErrorEvent) {
        arguments[0] = info[0];
    }
    v8::Local<v8::Value> result;
    // True says that window.onerror has seen to the error, where false prevents
    // the default everywhere else.
    if (handler->Call(context, info.This(), isErrorEvent ? 5 : 1, arguments).ToLocal(&result) &&
        (isErrorEvent ? result->IsTrue() : result->IsFalse())) {
        event->preventDefault();
    }
}

// Registers the handler natively, or takes it away. The function is looked up when
// the event comes, so a handler that is replaced keeps its place among the listeners.
void listenForHandler(DomBindings& bindings, dom::Node& node, const Atom& name, bool onWindow, bool listen) {
    const Atom type(name.view().substr(2));
    RefPtr<JsEventListener> listener = makeRef<JsEventListener>(bindings, name, onWindow);
    if (listen) {
        node.addEventListener(type, listener, false, false);
    } else {
        node.removeEventListener(type, *listener, false);
    }
}

// The node whose handler a property is about. <body> hands some on to the window.
dom::Node* handlerReceiver(const Args& info, const Atom& name, bool& onWindow) {
    dom::Node* node = eventTargetReceiver(info, onWindow);
    dom::Document* document = node ? node->document() : nullptr;
    if (!onWindow && document && node == document->body() && isWindowEvent(name.view().substr(2))) {
        onWindow = true;
        return document;
    }
    return node;
}

void getHandlerCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    const Atom name(toUtf8(isolate, info.Data()));
    bool onWindow = false;
    dom::Node* node = handlerReceiver(info, name, onWindow);
    DomBindings* bindings = bindingsOf(isolate);
    info.GetReturnValue().SetNull();
    if (!node || !bindings) {
        return;
    }
    v8::TryCatch guard(isolate); // an attribute that does not compile is no handler
    v8::Local<v8::Function> handler;
    if (handlerOf(isolate->GetCurrentContext(), *bindings, *node, handlerKey(isolate, name, onWindow))
            .ToLocal(&handler)) {
        info.GetReturnValue().Set(handler);
    }
}

void setHandlerCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    const Atom name(toUtf8(isolate, info.Data()));
    bool onWindow = false;
    dom::Node* node = handlerReceiver(info, name, onWindow);
    DomBindings* bindings = bindingsOf(isolate);
    if (!node || !bindings) {
        return;
    }
    v8::Local<v8::Map> listeners = bindings->listenersOf(context, *node, true);
    if (listeners.IsEmpty()) {
        return;
    }
    // Null stays in the map: it says that the attribute does not count any more.
    const bool isFunction = info[0]->IsFunction();
    v8::Local<v8::Value> value = v8::Null(isolate);
    if (isFunction) {
        value = info[0];
    }
    (void)listeners->Set(context, handlerKey(isolate, name, onWindow), value);
    listenForHandler(*bindings, *node, name, onWindow, isFunction);
}

constexpr const char* kHandlers[] = {
    "onclick",          "ondblclick",    "onmousedown",  "onmouseup",     "onmousemove",     "onmouseover",
    "onmouseout",       "onmouseenter",  "onmouseleave", "oncontextmenu", "onwheel",         "onkeydown",
    "onkeyup",          "onbeforeinput", "oninput",      "onchange",      "onscroll",        "onfocus",
    "onblur",           "onload",        "onerror",      "onresize",      "ontransitionend", "onanimationend",
    "onanimationstart", "onstorage",     "oncopy",       "oncut",         "onpaste"};
constexpr const char* kWindowHandlers[] = {"onunhandledrejection", "onrejectionhandled"};

// --- event objects ---------------------------------------------------------------------------

dom::Event* receiverEvent(const Args& info) {
    dom::Event* event = bindingsOf(info.GetIsolate()) ? DomBindings::unwrapEvent(info.This()) : nullptr;
    if (!event) {
        throwTypeError(info.GetIsolate(), "not an Event");
    }
    return event;
}

// A getter for something the native event knows.
template <auto Read>
void eventCallback(const Args& info) {
    if (const dom::Event* event = receiverEvent(info)) {
        const auto value = Read(*event);
        if constexpr (std::is_convertible_v<decltype(value), std::string_view>) {
            info.GetReturnValue().Set(toV8(info.GetIsolate(), value));
        } else if constexpr (std::is_convertible_v<decltype(value), dom::Node*>) {
            info.GetReturnValue().Set(wrapNode(info.GetIsolate(), value));
        } else {
            info.GetReturnValue().Set(value);
        }
    }
}

void currentTargetCallback(const Args& info) {
    const dom::Event* event = receiverEvent(info);
    if (event && event->currentTarget() && event->currentTargetIsWindow) {
        info.GetReturnValue().Set(info.GetIsolate()->GetCurrentContext()->Global());
    } else if (event) {
        info.GetReturnValue().Set(wrapNode(info.GetIsolate(), event->currentTarget()));
    }
}

// The pointer relative to the padding edge of the target.
template <bool Horizontal>
void offsetCallback(const Args& info) {
    const dom::Event* event = receiverEvent(info);
    if (!event) {
        return;
    }
    const float own = Horizontal ? event->clientX : event->clientY;
    dom::Node* target = event->target();
    if (!target || !target->isElement() || !target->isConnected()) {
        info.GetReturnValue().Set(own);
        return;
    }
    target->document()->updateLayout();
    const SkPoint point =
        input::offsetWithin(static_cast<dom::Element&>(*target), event->clientX, event->clientY);
    info.GetReturnValue().Set(Horizontal ? point.x() : point.y());
}

// From the target up to the document, as an array.
void composedPathCallback(const Args& info) {
    const dom::Event* event = receiverEvent(info);
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    if (event && bindings) {
        std::vector<dom::Node*> path;
        for (dom::Node* node = event->dispatching() ? event->target() : nullptr; node; node = node->parentNode()) {
            path.push_back(node);
        }
        info.GetReturnValue().Set(bindings->listOf(info.GetIsolate()->GetCurrentContext(), path));
    }
}

using E = const dom::Event&;

void defineModifiers(const Members& members) {
    members.property("altKey", guarded<eventCallback<[](E e) { return e.modifiers.alt; }>>);
    members.property("ctrlKey", guarded<eventCallback<[](E e) { return e.modifiers.ctrl; }>>);
    members.property("shiftKey", guarded<eventCallback<[](E e) { return e.modifiers.shift; }>>);
    members.property("metaKey", guarded<eventCallback<[](E e) { return e.modifiers.meta; }>>);
}

void defineEvent(const Members& members) {
    members.property("type", guarded<eventCallback<[](E e) { return e.type().view(); }>>);
    members.property("bubbles", guarded<eventCallback<[](E e) { return e.bubbles(); }>>);
    members.property("cancelable", guarded<eventCallback<[](E e) { return e.cancelable(); }>>);
    members.property("eventPhase", guarded<eventCallback<[](E e) { return static_cast<int32_t>(e.phase()); }>>);
    members.property("defaultPrevented", guarded<eventCallback<[](E e) { return e.defaultPrevented(); }>>);
    members.property("timeStamp", guarded<eventCallback<[](E e) { return e.timeStamp() * 1000.0; }>>);
    members.property("isTrusted", guarded<eventCallback<[](E e) { return e.trusted; }>>);
    members.property("target", guarded<eventCallback<[](E e) { return e.target(); }>>);
    members.property("srcElement", guarded<eventCallback<[](E e) { return e.target(); }>>);
    members.property("currentTarget", guarded<currentTargetCallback>);
    members.method("composedPath", guarded<composedPathCallback>);
    members.method("preventDefault", [](const Args& info) {
        if (dom::Event* event = receiverEvent(info)) {
            event->preventDefault();
        }
    });
    members.method("stopPropagation", [](const Args& info) {
        if (dom::Event* event = receiverEvent(info)) {
            event->stopPropagation();
        }
    });
    members.method("stopImmediatePropagation", [](const Args& info) {
        if (dom::Event* event = receiverEvent(info)) {
            event->stopImmediatePropagation();
        }
    });
}

void defineMouseEvent(const Members& members) {
    // The view is the whole coordinate space here, so page and screen coordinates
    // are the client ones.
    for (const char* name : {"clientX", "pageX", "screenX", "x"}) {
        members.property(name, guarded<eventCallback<[](E e) { return e.clientX; }>>);
    }
    for (const char* name : {"clientY", "pageY", "screenY", "y"}) {
        members.property(name, guarded<eventCallback<[](E e) { return e.clientY; }>>);
    }
    members.property("offsetX", guarded<offsetCallback<true>>);
    members.property("offsetY", guarded<offsetCallback<false>>);
    members.property("movementX", guarded<eventCallback<[](E e) { return e.movementX; }>>);
    members.property("movementY", guarded<eventCallback<[](E e) { return e.movementY; }>>);
    // No button reads as the left one in a browser; `buttons` tells them apart.
    members.property("button", guarded<eventCallback<[](E e) { return std::max(e.button, 0); }>>);
    members.property("buttons", guarded<eventCallback<[](E e) { return e.buttons; }>>);
    members.property("detail", guarded<eventCallback<[](E e) { return e.detail; }>>);
    members.property("relatedTarget", guarded<eventCallback<[](E e) { return e.relatedTarget(); }>>);
    defineModifiers(members);
}

// What the init dictionary of a constructor may hold.
class InitReader {
public:
    InitReader(v8::Local<v8::Context> context, v8::Local<v8::Value> init) : context_(context), init_(init) {}

    v8::Local<v8::Value> value(const char* name) const {
        v8::Local<v8::Value> result;
        return readOption(context_, init_, name, result) ? result : v8::Local<v8::Value>();
    }
    void read(const char* name, bool& out) const {
        if (v8::Local<v8::Value> given = value(name); !given.IsEmpty()) {
            out = given->BooleanValue(context_->GetIsolate());
        }
    }
    void read(const char* name, float& out) const {
        if (v8::Local<v8::Value> given = value(name); !given.IsEmpty()) {
            out = static_cast<float>(given->NumberValue(context_).FromMaybe(0.0));
        }
    }
    void read(const char* name, double& out) const {
        if (v8::Local<v8::Value> given = value(name); !given.IsEmpty()) {
            out = given->NumberValue(context_).FromMaybe(0.0);
        }
    }
    void read(const char* name, int32_t& out) const {
        if (v8::Local<v8::Value> given = value(name); !given.IsEmpty()) {
            out = given->Int32Value(context_).FromMaybe(0);
        }
    }
    void read(const char* name, uint32_t& out) const {
        if (v8::Local<v8::Value> given = value(name); !given.IsEmpty()) {
            out = given->Uint32Value(context_).FromMaybe(0);
        }
    }
    void read(const char* name, std::string& out) const {
        if (v8::Local<v8::Value> given = value(name); !given.IsEmpty() && !given->IsNull()) {
            out = textOf(context_->GetIsolate(), given).value_or(std::string());
        }
    }

private:
    v8::Local<v8::Context> context_;
    v8::Local<v8::Value> init_;
};

void readPayload(const InitReader& init, dom::Event& event) {
    init.read("altKey", event.modifiers.alt);
    init.read("ctrlKey", event.modifiers.ctrl);
    init.read("shiftKey", event.modifiers.shift);
    init.read("metaKey", event.modifiers.meta);
    if (v8::Local<v8::Value> related = init.value("relatedTarget"); !related.IsEmpty()) {
        event.setRelatedTarget(DomBindings::unwrap(related));
    }
    switch (event.category()) {
    case dom::EventCategory::Mouse:
    case dom::EventCategory::Wheel:
        event.button = dom::kMouseButtonLeft;
        init.read("clientX", event.clientX);
        init.read("clientY", event.clientY);
        init.read("movementX", event.movementX);
        init.read("movementY", event.movementY);
        init.read("button", event.button);
        init.read("buttons", event.buttons);
        init.read("detail", event.detail);
        init.read("deltaX", event.deltaX);
        init.read("deltaY", event.deltaY);
        break;
    case dom::EventCategory::Keyboard:
        init.read("key", event.key);
        init.read("code", event.code);
        init.read("repeat", event.repeat);
        break;
    case dom::EventCategory::Input:
        init.read("data", event.data);
        init.read("inputType", event.inputType);
        break;
    case dom::EventCategory::Transition:
        init.read("propertyName", event.animationName);
        init.read("elapsedTime", event.elapsedTime);
        break;
    case dom::EventCategory::Animation:
        init.read("animationName", event.animationName);
        init.read("elapsedTime", event.elapsedTime);
        break;
    case dom::EventCategory::Navigation:
        init.read("dir", event.direction);
        break;
    case dom::EventCategory::Clipboard:
        event.clipboardData = clipboardDataOf(init.value("clipboardData"));
        break;
    default:
        break;
    }
}

// new Event(type, init) and its relatives.
template <dom::EventCategory Category>
void constructEvent(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    DomBindings* bindings = bindingsOf(isolate);
    if (!info.IsConstructCall() || info.Length() < 1 || !bindings) {
        throwTypeError(isolate, "an event is created with new and needs a type");
        return;
    }
    const std::optional<std::string> type = textArgument(info, 0);
    if (!type) {
        return;
    }
    const InitReader init(isolate->GetCurrentContext(), info[1]);
    bool bubbles = false;
    bool cancelable = false;
    init.read("bubbles", bubbles);
    init.read("cancelable", cancelable);
    RefPtr<dom::Event> event = makeRef<dom::Event>(Atom(*type), Category, bubbles, cancelable);
    event->trusted = false;
    event->setTimeStamp(bindings->pageSeconds());
    readPayload(init, *event);
    bindings->attachEvent(info.This(), *event);
    if constexpr (Category == dom::EventCategory::Custom) {
        v8::Local<v8::Value> detail = init.value("detail");
        info.This()->SetInternalField(kEventDetailField,
                                      detail.IsEmpty() ? v8::Null(isolate).As<v8::Value>() : detail);
    }
}

// document.createEvent(name), then event.initEvent(type, bubbles, cancelable): how
// events were made before the constructors, and how some libraries still do it.
void createEventCallback(const Args& info) {
    static constexpr std::pair<std::string_view, dom::EventCategory> kNames[] = {
        {"event", dom::EventCategory::Plain},          {"events", dom::EventCategory::Plain},
        {"htmlevents", dom::EventCategory::Plain},     {"uievent", dom::EventCategory::Plain},
        {"uievents", dom::EventCategory::Plain},       {"mouseevent", dom::EventCategory::Mouse},
        {"mouseevents", dom::EventCategory::Mouse},    {"keyboardevent", dom::EventCategory::Keyboard},
        {"focusevent", dom::EventCategory::Focus},     {"customevent", dom::EventCategory::Custom},
    };
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    const std::optional<std::string> name =
        bindings && receiverDocument(info) ? textArgument(info, 0) : std::nullopt;
    if (!name) {
        return;
    }
    const Atom wanted = Atom::lowered(*name);
    for (const auto& [known, category] : kNames) {
        if (wanted.view() == known) {
            RefPtr<dom::Event> event = makeRef<dom::Event>(Atom(), category, false, false);
            event->trusted = false;
            event->setTimeStamp(bindings->pageSeconds());
            info.GetReturnValue().Set(bindings->wrapEvent(info.GetIsolate()->GetCurrentContext(), event.get()));
            return;
        }
    }
    throwDomError(info.GetIsolate(), "NotSupportedError", "createEvent: there is no '" + *name + "'");
}

// initEvent, and initCustomEvent with one more argument.
template <bool Custom>
void initEventCallback(const Args& info) {
    dom::Event* event = receiverEvent(info);
    const std::optional<std::string> type = event ? textArgument(info, 0) : std::nullopt;
    if (!type || event->dispatching()) {
        return;
    }
    event->initialize(Atom(*type), info[1]->BooleanValue(info.GetIsolate()), info[2]->BooleanValue(info.GetIsolate()));
    if constexpr (Custom) {
        info.This()->SetInternalField(kEventDetailField, info[3]);
    }
}

void illegalConstructor(const Args& info) { throwTypeError(info.GetIsolate(), "Illegal constructor"); }

} // namespace

Callback constructorOf(Interface interface) {
    switch (interface) {
    case Interface::Text:
    case Interface::Comment:
    case Interface::DocumentFragment:
        return nodeConstructorOf(interface);
    case Interface::Event:
        return guarded<constructEvent<dom::EventCategory::Plain>>;
    case Interface::MouseEvent:
        return guarded<constructEvent<dom::EventCategory::Mouse>>;
    case Interface::WheelEvent:
        return guarded<constructEvent<dom::EventCategory::Wheel>>;
    case Interface::KeyboardEvent:
        return guarded<constructEvent<dom::EventCategory::Keyboard>>;
    case Interface::InputEvent:
        return guarded<constructEvent<dom::EventCategory::Input>>;
    case Interface::FocusEvent:
        return guarded<constructEvent<dom::EventCategory::Focus>>;
    case Interface::CustomEvent:
        return guarded<constructEvent<dom::EventCategory::Custom>>;
    case Interface::TransitionEvent:
        return guarded<constructEvent<dom::EventCategory::Transition>>;
    case Interface::AnimationEvent:
        return guarded<constructEvent<dom::EventCategory::Animation>>;
    case Interface::NavigationEvent:
        return guarded<constructEvent<dom::EventCategory::Navigation>>;
    case Interface::ClipboardEvent:
        return guarded<constructEvent<dom::EventCategory::Clipboard>>;
    case Interface::DataTransfer:
        return guarded<constructDataTransfer>;
    case Interface::Path2D:
        return guarded<constructPath2D>;
    case Interface::ImageData:
        return guarded<constructImageData>;
    default:
        return guarded<illegalConstructor>;
    }
}

v8::Local<v8::Function> DomBindings::handlerCaller(v8::Local<v8::Context> context) {
    if (handlerCaller_.IsEmpty()) {
        v8::Local<v8::Function> function;
        if (!v8::Function::New(context, guarded<callHandlerCallback>).ToLocal(&function)) {
            return {};
        }
        handlerCaller_.Reset(isolate_, function);
    }
    return handlerCaller_.Get(isolate_);
}

void eventAttributeChanged(DomBindings& bindings, dom::Element& element, const Atom& name) {
    if (name.size() <= 2) {
        return;
    }
    const bool present = element.hasAttribute(name);
    const dom::Document* document = element.document();
    const bool onWindow = document && &element == document->body() && isWindowEvent(name.view().substr(2));
    dom::Node& node = onWindow ? static_cast<dom::Node&>(*bindings.document()) : element;
    if (node.wrapperSlot().data) {
        // Forget the function that was compiled from the old text, or assigned.
        v8::Isolate* isolate = bindings.isolate();
        v8::Isolate::Scope isolateScope(isolate);
        v8::HandleScope scope(isolate);
        v8::Local<v8::Context> context = bindings.runtime().context();
        v8::Local<v8::Map> listeners =
            context.IsEmpty() ? v8::Local<v8::Map>() : bindings.listenersOf(context, node, false);
        if (!listeners.IsEmpty()) {
            (void)listeners->Delete(context, handlerKey(isolate, name, onWindow));
        }
    }
    listenForHandler(bindings, node, name, onWindow, present);
}

void defineEventMembers(Interface interface, const Members& members) {
    switch (interface) {
    case Interface::EventTarget:
        members.method("addEventListener", guarded<addEventListenerCallback>);
        members.method("removeEventListener", guarded<removeEventListenerCallback>);
        members.method("dispatchEvent", guarded<dispatchEventCallback>);
        break;
    case Interface::Document:
        members.method("createEvent", guarded<createEventCallback>);
        [[fallthrough]];
    case Interface::HTMLElement:
        for (const char* name : kHandlers) {
            members.property(name, guarded<getHandlerCallback>, guarded<setHandlerCallback>,
                             toV8(members.isolate(), name));
        }
        break;
    case Interface::Event:
        defineEvent(members);
        members.method("initEvent", guarded<initEventCallback<false>>);
        break;
    case Interface::MouseEvent:
        defineMouseEvent(members);
        break;
    case Interface::WheelEvent:
        members.property("deltaX", guarded<eventCallback<[](E e) { return e.deltaX; }>>);
        members.property("deltaY", guarded<eventCallback<[](E e) { return e.deltaY; }>>);
        // Always pixels: the host converts wheel notches for us.
        members.property("deltaMode", [](const Args& info) { info.GetReturnValue().Set(0); });
        break;
    case Interface::KeyboardEvent:
        members.property("key", guarded<eventCallback<[](E e) -> const std::string& { return e.key; }>>);
        members.property("code", guarded<eventCallback<[](E e) -> const std::string& { return e.code; }>>);
        members.property("repeat", guarded<eventCallback<[](E e) { return e.repeat; }>>);
        defineModifiers(members);
        break;
    case Interface::InputEvent:
        members.property("data", guarded<eventCallback<[](E e) -> const std::string& { return e.data; }>>);
        members.property("inputType", guarded<eventCallback<[](E e) -> const std::string& { return e.inputType; }>>);
        break;
    case Interface::FocusEvent:
        members.property("relatedTarget", guarded<eventCallback<[](E e) { return e.relatedTarget(); }>>);
        break;
    case Interface::NavigationEvent:
        members.property("dir", guarded<eventCallback<[](E e) -> const std::string& { return e.direction; }>>);
        members.property("relatedTarget", guarded<eventCallback<[](E e) { return e.relatedTarget(); }>>);
        break;
    case Interface::ClipboardEvent:
        members.property("clipboardData", [](const Args& info) {
            if (const dom::Event* event = receiverEvent(info)) {
                info.GetReturnValue().Set(wrapClipboardData(info.GetIsolate(), event->clipboardData.get()));
            }
        });
        break;
    case Interface::TransitionEvent:
    case Interface::AnimationEvent:
        members.property(interface == Interface::TransitionEvent ? "propertyName" : "animationName",
                         guarded<eventCallback<[](E e) -> const std::string& { return e.animationName; }>>);
        members.property("elapsedTime", guarded<eventCallback<[](E e) { return e.elapsedTime; }>>);
        members.property("pseudoElement",
                         guarded<eventCallback<[](E e) -> const std::string& { return e.pseudoElement; }>>);
        break;
    case Interface::CustomEvent:
        members.method("initCustomEvent", guarded<initEventCallback<true>>);
        members.property("detail", [](const Args& info) {
            if (receiverEvent(info)) {
                info.GetReturnValue().Set(info.This()->GetInternalField(kEventDetailField).As<v8::Value>());
            }
        });
        break;
    default:
        break;
    }
}

void installWindowEvents(v8::Local<v8::Context> context) {
    v8::Isolate* isolate = context->GetIsolate();
    v8::Local<v8::Object> global = context->Global();
    const auto functionOf = [&](Callback callback, v8::Local<v8::Value> data) {
        return v8::Function::New(context, callback, data).FromMaybe(v8::Local<v8::Function>());
    };
    const std::pair<const char*, Callback> methods[] = {
        {"addEventListener", guarded<addEventListenerCallback>},
        {"removeEventListener", guarded<removeEventListenerCallback>},
        {"dispatchEvent", guarded<dispatchEventCallback>}};
    for (const auto& [name, callback] : methods) {
        if (v8::Local<v8::Function> function = functionOf(callback, {}); !function.IsEmpty()) {
            (void)global->Set(context, toV8(isolate, name), function);
        }
    }
    const auto handler = [&](const char* name) {
        v8::Local<v8::String> key = toV8(isolate, name);
        v8::Local<v8::Function> getter = functionOf(guarded<getHandlerCallback>, key);
        v8::Local<v8::Function> setter = functionOf(guarded<setHandlerCallback>, key);
        if (!getter.IsEmpty() && !setter.IsEmpty()) {
            global->SetAccessorProperty(key, getter, setter, v8::DontEnum);
        }
    };
    std::for_each(std::begin(kHandlers), std::end(kHandlers), handler);
    std::for_each(std::begin(kWindowHandlers), std::end(kWindowHandlers), handler);
}

} // namespace xgu::js
