#include "js/v8/DomBindings.h"

#include "core/Log.h"
#include "core/Storage.h"
#include "core/View.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/Event.h"
#include "dom/EventTarget.h"
#include "js/v8/BindingSupport.h"
#include "js/v8/ExternalMemory.h"
#include "js/v8/ResizeObservers.h"
#include "js/v8/Timers.h"
#include "js/v8/V8Runtime.h"
#include "paint/ImageCache.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace xgu::js {
namespace {

// What a wrapper keeps alive besides itself, as far as the collector should know:
// the element, its attributes, its style and its box.
constexpr int64_t kNativeBytesPerWrapper = 2048;

constexpr size_t kMaxCachedSelectors = 256;
constexpr size_t kMaxRememberedWarnings = 256;

struct InterfaceInfo {
    const char* name;
    DomBindings::Interface parent; // Count for none
    int fieldCount;
};

const InterfaceInfo& infoOf(DomBindings::Interface interface) {
    using I = DomBindings::Interface;
    static const InterfaceInfo kInfos[] = {
        {"EventTarget", I::Count, kContainerFieldCount},
        {"Node", I::EventTarget, kContainerFieldCount},
        {"Text", I::Node, kNodeFieldCount},
        {"Comment", I::Node, kNodeFieldCount},
        {"Document", I::Node, kContainerFieldCount},
        {"DocumentFragment", I::Node, kContainerFieldCount},
        {"Element", I::Node, kContainerFieldCount},
        {"HTMLElement", I::Element, kContainerFieldCount},
        {"HTMLInputElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLTextAreaElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLButtonElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLImageElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLAnchorElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLLabelElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLTemplateElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLLinkElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLStyleElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLScriptElement", I::HTMLElement, kContainerFieldCount},
        {"HTMLCanvasElement", I::HTMLElement, kContainerFieldCount},
        {"SVGElement", I::Element, kContainerFieldCount}, // nothing is one, but frameworks ask
        {"DOMTokenList", I::Count, kViewFieldCount},
        {"CSSStyleDeclaration", I::Count, kViewFieldCount},
        {"CSSStyleDeclaration", I::Count, kViewFieldCount}, // of getComputedStyle
        {"DOMStringMap", I::Count, kViewFieldCount},
        {"Event", I::Count, kEventFieldCount},
        {"MouseEvent", I::Event, kEventFieldCount},
        {"WheelEvent", I::MouseEvent, kEventFieldCount},
        {"KeyboardEvent", I::Event, kEventFieldCount},
        {"InputEvent", I::Event, kEventFieldCount},
        {"FocusEvent", I::Event, kEventFieldCount},
        {"CustomEvent", I::Event, kEventFieldCount},
        {"TransitionEvent", I::Event, kEventFieldCount},
        {"AnimationEvent", I::Event, kEventFieldCount},
        {"NavigationEvent", I::Event, kEventFieldCount},
        {"ClipboardEvent", I::Event, kEventFieldCount},
        {"Storage", I::Count, kStorageFieldCount},
        {"CanvasRenderingContext2D", I::Count, kViewFieldCount},
        {"CanvasGradient", I::Count, kObjectFieldCount},
        {"CanvasPattern", I::Count, kObjectFieldCount},
        {"ImageData", I::Count, kObjectFieldCount},
        {"Path2D", I::Count, kObjectFieldCount},
        {"DataTransfer", I::Count, kObjectFieldCount},
    };
    static_assert(std::size(kInfos) == static_cast<size_t>(I::Count));
    return kInfos[static_cast<size_t>(interface)];
}

DomBindings::Interface interfaceOf(const dom::Node& node) {
    using I = DomBindings::Interface;
    switch (node.nodeType()) {
    case dom::NodeType::Text:
        return I::Text;
    case dom::NodeType::Comment:
        return I::Comment;
    case dom::NodeType::Document:
        return I::Document;
    case dom::NodeType::DocumentFragment:
        return I::DocumentFragment;
    case dom::NodeType::Element:
        break;
    }
    switch (static_cast<const dom::Element&>(node).knownTag()) {
    case html::HtmlTag::Input:
        return I::HTMLInputElement;
    case html::HtmlTag::Textarea:
        return I::HTMLTextAreaElement;
    case html::HtmlTag::Button:
        return I::HTMLButtonElement;
    case html::HtmlTag::Img:
        return I::HTMLImageElement;
    case html::HtmlTag::A:
        return I::HTMLAnchorElement;
    case html::HtmlTag::Label:
        return I::HTMLLabelElement;
    case html::HtmlTag::Template:
        return I::HTMLTemplateElement;
    case html::HtmlTag::Link:
        return I::HTMLLinkElement;
    case html::HtmlTag::Style:
        return I::HTMLStyleElement;
    case html::HtmlTag::Script:
        return I::HTMLScriptElement;
    case html::HtmlTag::Canvas:
        return I::HTMLCanvasElement;
    default:
        return I::HTMLElement;
    }
}

DomBindings::Interface interfaceOf(dom::EventCategory category) {
    using I = DomBindings::Interface;
    switch (category) {
    case dom::EventCategory::Mouse:
        return I::MouseEvent;
    case dom::EventCategory::Wheel:
        return I::WheelEvent;
    case dom::EventCategory::Keyboard:
        return I::KeyboardEvent;
    case dom::EventCategory::Input:
        return I::InputEvent;
    case dom::EventCategory::Focus:
        return I::FocusEvent;
    case dom::EventCategory::Custom:
        return I::CustomEvent;
    case dom::EventCategory::Transition:
        return I::TransitionEvent;
    case dom::EventCategory::Animation:
        return I::AnimationEvent;
    case dom::EventCategory::Navigation:
        return I::NavigationEvent;
    case dom::EventCategory::Clipboard:
        return I::ClipboardEvent;
    case dom::EventCategory::Plain:
        break;
    }
    return I::Event;
}

v8::Local<v8::Object> objectField(v8::Local<v8::Object> holder, int field) {
    v8::Local<v8::Value> value = holder->GetInternalField(field).As<v8::Value>();
    return value->IsObject() ? value.As<v8::Object>() : v8::Local<v8::Object>();
}

void listItemCallback(const Args& info) {
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    const uint32_t index = info.Length() > 0 ? info[0]->Uint32Value(context).FromMaybe(0) : 0;
    v8::Local<v8::Value> value;
    if (info.This()->Get(context, index).ToLocal(&value) && !value->IsUndefined()) {
        info.GetReturnValue().Set(value);
    } else {
        info.GetReturnValue().SetNull();
    }
}

} // namespace

// Ties a wrapper to its native object: holds the object for as long as the wrapper
// lives, and the wrapper weakly.
struct DomBindings::WrapperData {
    DomBindings* bindings = nullptr;
    WrapperData* previous = nullptr;
    WrapperData* next = nullptr;
    RefPtr<RefCounted> native;
    WrapperSlot* slot = nullptr; // of the native object
    v8::Global<v8::Object> handle;
};

// Sits in front of the style engine to learn about every change of the tree. The
// change may come from anywhere: a script, the parser, DevTools.
class DomBindings::TreeObserver final : public dom::MutationSink {
public:
    TreeObserver(DomBindings& bindings, dom::MutationSink* next) : bindings_(bindings), next_(next) {}

    dom::MutationSink* next() const { return next_; }

    void onNodeInserted(dom::Node& node) override {
        bindings_.nodeInserted(node);
        if (next_) {
            next_->onNodeInserted(node);
        }
    }
    void onNodeRemoved(dom::Node& node, dom::Node& formerParent, dom::Node* formerNext) override {
        bindings_.nodeRemoved(node, formerParent);
        if (next_) {
            next_->onNodeRemoved(node, formerParent, formerNext);
        }
    }
    void onAttributeChanged(dom::Element& element, const dom::AttributeChange& change) override {
        if (change.name.view().starts_with("on")) {
            eventAttributeChanged(bindings_, element, change.name);
        } else if (change.name.view() == "src" && element.knownTag() == html::HtmlTag::Img) {
            bindings_.queueImage(element);
        }
        if (next_) {
            next_->onAttributeChanged(element, change);
        }
    }
    void onStateChanged(dom::Element& element, uint8_t changed) override {
        if (next_) {
            next_->onStateChanged(element, changed);
        }
    }
    void onTextChanged(dom::CharacterData& node) override {
        if (next_) {
            next_->onTextChanged(node);
        }
    }
    RefPtr<css::ComputedStyle> styleOnDemand(dom::Element& element) override {
        return next_ ? next_->styleOnDemand(element) : dom::MutationSink::styleOnDemand(element);
    }

private:
    DomBindings& bindings_;
    dom::MutationSink* next_;
};

DomBindings::DomBindings(V8Runtime& runtime, v8::Isolate* isolate)
    : runtime_(runtime), isolate_(isolate), memory_(makeRef<ExternalMemory>(isolate)) {}

DomBindings::~DomBindings() { dispose(); }

void DomBindings::dispose() {
    if (observer_) {
        if (document_ && document_->mutationSink() == observer_.get()) {
            document_->setMutationSink(observer_->next());
        }
        observer_.reset();
    }
    if (resizeObservers_) {
        resizeObservers_->dispose();
        resizeObservers_.reset();
    }
    for (HandleOwner* owner : handleOwners_) {
        owner->releaseHandles();
    }
    handleOwners_.clear();
    documentWrapper_.Reset();
    listPrototype_.Reset();
    rectTemplate_.Reset();
    handlerCaller_.Reset();
    storageDispatcher_.Reset();
    for (auto& handle : templates_) {
        handle.Reset();
    }
    for (WrapperData* data = wrappers_; data; data = data->next) {
        data->handle.Reset();
        data->slot->data = nullptr;
    }
    scrolled_.clear();
    pendingImages_.clear();
    pendingDecodes_.clear();
    selectors_.clear();
    document_ = nullptr;
    release(std::exchange(wrappers_, nullptr));
    release(std::exchange(collected_, nullptr));
    memory_->close();
}

void DomBindings::release(WrapperData* list) {
    int64_t released = 0;
    while (list) {
        delete std::exchange(list, list->next);
        released += kNativeBytesPerWrapper;
    }
    if (released > 0) {
        isolate_->AdjustAmountOfExternalAllocatedMemory(-released);
    }
}

// --- templates ------------------------------------------------------------------

v8::Local<v8::FunctionTemplate> DomBindings::templateFor(Interface interface) {
    v8::Global<v8::FunctionTemplate>& cached = templates_[static_cast<size_t>(interface)];
    if (cached.IsEmpty()) {
        cached.Reset(isolate_, makeTemplate(interface));
    }
    return cached.Get(isolate_);
}

v8::Local<v8::FunctionTemplate> DomBindings::makeTemplate(Interface interface) {
    v8::EscapableHandleScope scope(isolate_);
    const InterfaceInfo& info = infoOf(interface);
    v8::Local<v8::FunctionTemplate> tmpl = v8::FunctionTemplate::New(isolate_, constructorOf(interface));
    tmpl->SetClassName(toV8(isolate_, info.name));
    if (info.parent != Interface::Count) {
        tmpl->Inherit(templateFor(info.parent));
    }
    tmpl->InstanceTemplate()->SetInternalFieldCount(info.fieldCount);
    tmpl->PrototypeTemplate()->Set(v8::Symbol::GetToStringTag(isolate_), toV8(isolate_, info.name),
                                   static_cast<v8::PropertyAttribute>(v8::ReadOnly | v8::DontEnum));

    const Members members(isolate_, tmpl->PrototypeTemplate());
    defineNodeMembers(interface, members);
    defineStyleMembers(interface, members);
    defineGeometryMembers(interface, members);
    defineFormMembers(interface, members);
    defineEventMembers(interface, members);
    defineCanvasMembers(interface, members);
    defineClipboardMembers(interface, members);
    if (interface == Interface::Storage) {
        defineStorageMembers(members);
        installStorageHandlers(tmpl->InstanceTemplate());
    }
    installNamedHandlers(interface, tmpl->InstanceTemplate());
    return scope.Escape(tmpl);
}

// --- wrappers -------------------------------------------------------------------

v8::Local<v8::Object> DomBindings::existingWrapper(WrapperSlot& slot) const {
    const auto* data = static_cast<const WrapperData*>(slot.data);
    return data ? data->handle.Get(isolate_) : v8::Local<v8::Object>();
}

void DomBindings::attach(v8::Local<v8::Object> wrapper, RefPtr<RefCounted> native, WrapperSlot& slot) {
    auto* data = new WrapperData();
    data->bindings = this;
    data->native = std::move(native);
    data->slot = &slot;
    data->handle.Reset(isolate_, wrapper);
    data->handle.SetWeak(data, firstPassWeakCallback, v8::WeakCallbackType::kParameter);
    data->next = wrappers_;
    if (wrappers_) {
        wrappers_->previous = data;
    }
    wrappers_ = data;
    // No `destroy`: the data outlives its place in the slot, because the collector
    // still refers to it between its two passes.
    slot.clear();
    slot.data = data;
    isolate_->AdjustAmountOfExternalAllocatedMemory(kNativeBytesPerWrapper);
}

void DomBindings::firstPassWeakCallback(const v8::WeakCallbackInfo<WrapperData>& info) {
    WrapperData* data = info.GetParameter();
    data->handle.Reset();
    // From here on the object has no wrapper, and may be given a new one before the
    // second pass, which can be much later.
    if (data->slot->data == data) {
        data->slot->data = nullptr;
    }
    DomBindings& self = *data->bindings;
    (data->previous ? data->previous->next : self.wrappers_) = data->next;
    if (data->next) {
        data->next->previous = data->previous;
    }
    data->previous = nullptr;
    data->next = std::exchange(self.collected_, data);
    info.SetSecondPassCallback(secondPassWeakCallback);
}

void DomBindings::secondPassWeakCallback(const v8::WeakCallbackInfo<WrapperData>& info) {
    // One call frees everything that waits, so the parameter of the others is stale.
    const V8Runtime* runtime = V8Runtime::fromIsolate(info.GetIsolate());
    if (DomBindings* self = runtime ? runtime->domBindings() : nullptr) {
        self->release(std::exchange(self->collected_, nullptr));
    }
}

v8::Local<v8::Object> DomBindings::createNodeWrapper(v8::Local<v8::Context> context, dom::Node& node) {
    v8::EscapableHandleScope scope(isolate_);
    v8::Local<v8::Object> wrapper;
    if (!templateFor(interfaceOf(node))->InstanceTemplate()->NewInstance(context).ToLocal(&wrapper)) {
        return {};
    }
    setNative(wrapper, &node, kTagNode);
    attach(wrapper, RefPtr<RefCounted>(&node), node.wrapperSlot());
    return scope.Escape(wrapper);
}

v8::Local<v8::Object> DomBindings::wrapperOf(v8::Local<v8::Context> context, dom::Node& node) {
    v8::Local<v8::Object> existing = existingWrapper(node.wrapperSlot());
    if (!existing.IsEmpty()) {
        return existing;
    }
    v8::EscapableHandleScope scope(isolate_);
    std::vector<dom::Node*> chain;
    dom::Node* ancestor = &node;
    for (; ancestor && !ancestor->wrapperSlot().data; ancestor = ancestor->parentNode()) {
        chain.push_back(ancestor);
    }
    v8::Local<v8::Object> parent = ancestor ? existingWrapper(ancestor->wrapperSlot()) : v8::Local<v8::Object>();
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        v8::Local<v8::Object> wrapper = createNodeWrapper(context, **it);
        if (wrapper.IsEmpty()) {
            return {};
        }
        if (!parent.IsEmpty()) {
            link(parent, wrapper);
        }
        parent = wrapper;
    }
    return scope.Escape(parent);
}

v8::Local<v8::Value> DomBindings::wrap(v8::Local<v8::Context> context, dom::Node* node) {
    v8::Local<v8::Object> wrapper = node ? wrapperOf(context, *node) : v8::Local<v8::Object>();
    if (wrapper.IsEmpty()) {
        return v8::Null(isolate_);
    }
    return wrapper;
}

void DomBindings::link(v8::Local<v8::Object> parent, v8::Local<v8::Object> child) {
    v8::Local<v8::Object> first = objectField(parent, kFirstChildField);
    child->SetInternalField(kParentField, parent);
    if (!first.IsEmpty()) {
        child->SetInternalField(kNextField, first);
        first->SetInternalField(kPreviousField, child);
    }
    parent->SetInternalField(kFirstChildField, child);
}

void DomBindings::unlink(v8::Local<v8::Object> child) {
    v8::Local<v8::Value> undefined = v8::Undefined(child->GetIsolate());
    v8::Local<v8::Object> parent = objectField(child, kParentField);
    v8::Local<v8::Object> previous = objectField(child, kPreviousField);
    v8::Local<v8::Object> next = objectField(child, kNextField);
    const v8::Local<v8::Value> following = next.IsEmpty() ? undefined : next.As<v8::Value>();
    if (!previous.IsEmpty()) {
        previous->SetInternalField(kNextField, following);
    } else if (!parent.IsEmpty()) {
        parent->SetInternalField(kFirstChildField, following);
    }
    if (!next.IsEmpty()) {
        next->SetInternalField(kPreviousField,
                               previous.IsEmpty() ? undefined : previous.As<v8::Value>());
    }
    child->SetInternalField(kParentField, undefined);
    child->SetInternalField(kPreviousField, undefined);
    child->SetInternalField(kNextField, undefined);
}

void DomBindings::nodeInserted(dom::Node& node) {
    dom::Node* parent = node.parentNode();
    const bool wrapped = node.wrapperSlot().data != nullptr;
    if (!parent || (!wrapped && !parent->wrapperSlot().data)) {
        return; // nothing below can have a wrapper either
    }
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Context> context = runtime_.context();
    if (context.IsEmpty()) {
        return;
    }
    v8::Context::Scope contextScope(context);
    if (wrapped) {
        v8::Local<v8::Object> parentWrapper = wrapperOf(context, *parent);
        if (!parentWrapper.IsEmpty()) {
            link(parentWrapper, existingWrapper(node.wrapperSlot()));
        }
    }
    forgetChildLists(*parent);
}

void DomBindings::nodeRemoved(dom::Node& node, dom::Node& formerParent) {
    if (!node.wrapperSlot().data && !formerParent.wrapperSlot().data) {
        return;
    }
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Object> wrapper = existingWrapper(node.wrapperSlot());
    if (!wrapper.IsEmpty()) {
        unlink(wrapper);
    }
    forgetChildLists(formerParent);
}

void DomBindings::forgetChildLists(dom::Node& parent) {
    v8::Local<v8::Object> wrapper = existingWrapper(parent.wrapperSlot());
    if (!wrapper.IsEmpty()) {
        wrapper->SetInternalField(kChildNodesField, v8::Undefined(isolate_));
        wrapper->SetInternalField(kChildrenField, v8::Undefined(isolate_));
    }
}

dom::Node* DomBindings::unwrap(v8::Local<v8::Value> value) {
    return typeTagOf(value) == kTagNode ? static_cast<dom::Node*>(nativeOf(value)) : nullptr;
}

dom::Element* DomBindings::unwrapView(v8::Local<v8::Value> value) {
    return typeTagOf(value) == kTagElementView ? static_cast<dom::Element*>(nativeOf(value)) : nullptr;
}

dom::Event* DomBindings::unwrapEvent(v8::Local<v8::Value> value) {
    return typeTagOf(value) == kTagEvent ? static_cast<dom::Event*>(nativeOf(value)) : nullptr;
}

std::string DomBindings::describe(v8::Local<v8::Value> value) {
    if (const dom::Node* node = unwrap(value)) {
        if (!node->isElement()) {
            return node->nodeName();
        }
        const auto& element = static_cast<const dom::Element&>(*node);
        std::string text = "<" + element.tagName().string();
        if (!element.id().empty()) {
            text += "#" + element.id().string();
        }
        for (const Atom& name : element.classList()) {
            text += "." + name.string();
        }
        return text + ">";
    }
    if (const dom::Event* event = unwrapEvent(value)) {
        return std::string(infoOf(interfaceOf(event->category())).name) + " \"" + event->type().string() + "\"";
    }
    // Their members are getters on the prototype, which JSON does not show.
    if (typeTagOf(value) == kTagResizeObserverEntry) {
        return "ResizeObserverEntry " +
               describe(value.As<v8::Object>()->GetInternalField(kEntryTargetField).As<v8::Value>());
    }
    if (typeTagOf(value) == kTagResizeObserver) {
        return "ResizeObserver";
    }
    return {};
}

// --- views of an element ----------------------------------------------------------

v8::Local<v8::Object> DomBindings::createView(v8::Local<v8::Context> context, dom::Element& element,
                                              Interface interface) {
    v8::EscapableHandleScope scope(isolate_);
    // The style of a ::before or ::after keeps its element alive, which owns it;
    // the pseudo-element itself never gets a wrapper.
    dom::Element& kept = element.isPseudoElement() && element.pseudoHost() ? *element.pseudoHost() : element;
    v8::Local<v8::Object> owner = wrapperOf(context, kept);
    v8::Local<v8::Object> view;
    if (owner.IsEmpty() || !templateFor(interface)->InstanceTemplate()->NewInstance(context).ToLocal(&view)) {
        return {};
    }
    setNative(view, &element, interface == Interface::CanvasRenderingContext2D ? kTagCanvasContext : kTagElementView);
    view->SetInternalField(kViewOwnerField, owner); // keeps the element alive
    return scope.Escape(view);
}

v8::Local<v8::Value> DomBindings::viewOf(v8::Local<v8::Context> context, dom::Element& element,
                                         Interface interface) {
    v8::EscapableHandleScope scope(isolate_);
    v8::Local<v8::Object> owner = wrapperOf(context, element);
    if (owner.IsEmpty()) {
        return scope.Escape(v8::Null(isolate_).As<v8::Value>());
    }
    const int field = interface == Interface::TokenList                  ? kClassListField
                      : interface == Interface::StyleDeclaration         ? kStyleField
                      : interface == Interface::CanvasRenderingContext2D ? kCanvasContextField
                                                                         : kDatasetField;
    v8::Local<v8::Object> view = objectField(owner, field);
    if (view.IsEmpty()) {
        view = createView(context, element, interface);
        if (view.IsEmpty()) {
            return scope.Escape(v8::Null(isolate_).As<v8::Value>());
        }
        owner->SetInternalField(field, view);
    }
    return scope.Escape(view.As<v8::Value>());
}

v8::Local<v8::Value> DomBindings::computedStyleOf(v8::Local<v8::Context> context, dom::Element& element) {
    v8::Local<v8::Object> view = createView(context, element, Interface::ComputedStyle);
    if (view.IsEmpty()) {
        return v8::Null(isolate_);
    }
    return view;
}

// --- lists -----------------------------------------------------------------------

v8::Local<v8::Value> DomBindings::listOf(v8::Local<v8::Context> context, const std::vector<dom::Node*>& nodes) {
    v8::EscapableHandleScope scope(isolate_);
    std::vector<v8::Local<v8::Value>> elements;
    elements.reserve(nodes.size());
    for (dom::Node* node : nodes) {
        elements.push_back(wrap(context, node));
    }
    v8::Local<v8::Array> array = v8::Array::New(isolate_, elements.data(), elements.size());
    if (!listPrototype_.IsEmpty()) {
        (void)array->SetPrototypeV2(context, listPrototype_.Get(isolate_));
    }
    return scope.Escape(array.As<v8::Value>());
}

v8::Local<v8::Value> DomBindings::childList(v8::Local<v8::Context> context, dom::Node& node, bool elementsOnly) {
    v8::EscapableHandleScope scope(isolate_);
    v8::Local<v8::Object> owner = wrapperOf(context, node);
    const bool cacheable = !owner.IsEmpty() && node.isContainer();
    const int field = elementsOnly ? kChildrenField : kChildNodesField;
    if (cacheable) {
        v8::Local<v8::Object> cached = objectField(owner, field);
        if (!cached.IsEmpty()) {
            return scope.Escape(cached.As<v8::Value>());
        }
    }
    std::vector<dom::Node*> nodes;
    nodes.reserve(node.childCount());
    for (size_t i = 0; i < node.childCount(); ++i) {
        if (!elementsOnly || node.childAt(i)->isElement()) {
            nodes.push_back(node.childAt(i));
        }
    }
    v8::Local<v8::Value> list = listOf(context, nodes);
    // Frozen, because the next reader gets the same one.
    if (cacheable && list.As<v8::Object>()->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen).FromMaybe(false)) {
        owner->SetInternalField(field, list);
    }
    return scope.Escape(list);
}

// --- listeners -------------------------------------------------------------------

v8::Local<v8::Map> DomBindings::listenersOf(v8::Local<v8::Context> context, dom::Node& node, bool create) {
    v8::EscapableHandleScope scope(isolate_);
    v8::Local<v8::Object> wrapper =
        create ? wrapperOf(context, node) : existingWrapper(node.wrapperSlot());
    if (wrapper.IsEmpty()) {
        return {};
    }
    v8::Local<v8::Value> listeners = wrapper->GetInternalField(kListenersField).As<v8::Value>();
    if (listeners->IsMap()) {
        return scope.Escape(listeners.As<v8::Map>());
    }
    if (!create) {
        return {};
    }
    v8::Local<v8::Map> map = v8::Map::New(isolate_);
    wrapper->SetInternalField(kListenersField, map);
    return scope.Escape(map);
}

// --- events ----------------------------------------------------------------------

void DomBindings::attachEvent(v8::Local<v8::Object> wrapper, dom::Event& event) {
    setNative(wrapper, &event, kTagEvent);
    attach(wrapper, RefPtr<RefCounted>(&event), event.wrapperSlot());
}

v8::Local<v8::Value> DomBindings::wrapObject(v8::Local<v8::Context> context, Interface interface, void* native,
                                             uintptr_t tag, RefPtr<RefCounted> owner, WrapperSlot& slot) {
    v8::EscapableHandleScope scope(isolate_);
    v8::Local<v8::Object> wrapper = existingWrapper(slot);
    if (wrapper.IsEmpty()) {
        if (!templateFor(interface)->InstanceTemplate()->NewInstance(context).ToLocal(&wrapper)) {
            return scope.Escape(v8::Null(isolate_).As<v8::Value>());
        }
        adoptObject(wrapper, native, tag, std::move(owner), slot);
    }
    return scope.Escape(wrapper.As<v8::Value>());
}

void DomBindings::adoptObject(v8::Local<v8::Object> wrapper, void* native, uintptr_t tag, RefPtr<RefCounted> owner,
                              WrapperSlot& slot) {
    setNative(wrapper, native, tag);
    attach(wrapper, std::move(owner), slot);
}

void DomBindings::unpinEvent(dom::Event& event) {
    if (auto* data = static_cast<WrapperData*>(event.wrapperSlot().data)) {
        data->handle.SetWeak(data, firstPassWeakCallback, v8::WeakCallbackType::kParameter);
    }
}

v8::Local<v8::Value> DomBindings::wrapEvent(v8::Local<v8::Context> context, dom::Event* event) {
    v8::EscapableHandleScope scope(isolate_);
    if (!event) {
        return scope.Escape(v8::Null(isolate_).As<v8::Value>());
    }
    v8::Local<v8::Object> wrapper = existingWrapper(event->wrapperSlot());
    if (wrapper.IsEmpty()) {
        v8::Local<v8::ObjectTemplate> instance =
            templateFor(interfaceOf(event->category()))->InstanceTemplate();
        if (!instance->NewInstance(context).ToLocal(&wrapper)) {
            return scope.Escape(v8::Null(isolate_).As<v8::Value>());
        }
        attachEvent(wrapper, *event);
        if (event->trusted) {
            event->setTimeStamp(pageSeconds()); // the engine knows nothing of the page's clock
        }
    }
    if (event->dispatching()) {
        // What one listener leaves on the event has to reach the next, and the
        // target its listeners, even if the first of them removes it.
        static_cast<WrapperData*>(event->wrapperSlot().data)->handle.ClearWeak();
        event->setDispatchEndHook(&DomBindings::unpinEvent);
        v8::Local<v8::Object> target = objectField(wrapper, kEventTargetField);
        if (target.IsEmpty() || unwrap(target) != event->target()) {
            wrapper->SetInternalField(kEventTargetField, wrap(context, event->target()));
        }
    }
    return scope.Escape(wrapper.As<v8::Value>());
}

double DomBindings::pageSeconds() const {
    const Timers* timers = runtime_.timers();
    return timers ? timers->elapsedSeconds() : 0.0;
}

void DomBindings::queueScroll(dom::Element& element) {
    if (std::find(scrolled_.begin(), scrolled_.end(), &element) == scrolled_.end()) {
        scrolled_.emplace_back(&element);
    }
}

void DomBindings::queueImage(dom::Element& image) {
    if (imagePending(image)) {
        return; // one event, for the src it has when it comes
    }
    PendingImage pending{RefPtr<dom::Element>(&image), {}};
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope scope(isolate_);
    const v8::Local<v8::Object> wrapper = existingWrapper(image.wrapperSlot());
    if (!wrapper.IsEmpty()) {
        pending.wrapper.Reset(isolate_, wrapper);
    }
    pendingImages_.push_back(std::move(pending));
}

bool DomBindings::imagePending(const dom::Element& image) const {
    return std::any_of(pendingImages_.begin(), pendingImages_.end(),
                       [&image](const PendingImage& pending) { return pending.element.get() == &image; });
}

void DomBindings::deliverImageEvents(bool wait) {
    if (!document_ || pendingImages_.empty()) {
        return;
    }
    static const Atom srcAttribute("src");
    RefPtr<dom::Document> document(document_);
    std::vector<PendingImage> images = std::exchange(pendingImages_, {});
    // All of them are decoded side by side, and only one that has a listener is waited for.
    for (const PendingImage& pending : images) {
        const std::string* src = pending.element->getAttribute(srcAttribute);
        if (src && !HostTextureNames::nameIn(*src)) { // asking for a texture has the game told
            paint::findImageLater(*document, *src);
        }
    }
    for (PendingImage& pending : images) {
        if (document_ != document.get()) {
            return; // the page was replaced
        }
        dom::Element& image = *pending.element;
        if (!image.getAttribute(srcAttribute)) {
            continue; // removed again: nothing was asked for
        }
        // Not the `load` listener of the window, which nearly every page has.
        if (!dom::hasListenerOnPath(image, dom::eventNames::load(), false) &&
            !dom::hasListenerOnPath(image, dom::eventNames::error(), false)) {
            continue;
        }
        const std::string& src = *image.getAttribute(srcAttribute);
        if (!wait && !HostTextureNames::nameIn(src) && paint::findImageLater(*document, src).pending) {
            if (!imagePending(image)) {
                pendingImages_.push_back(std::move(pending)); // looked at again in the next frame
            }
            continue;
        }
        const Atom& type = pictureLoads(image) ? dom::eventNames::load() : dom::eventNames::error();
        RefPtr<dom::Event> event = makeRef<dom::Event>(type, dom::EventCategory::Plain, false, false);
        dom::dispatchEvent(image, *event);
    }
}

bool DomBindings::settleWhenDecoded(dom::Element& image, v8::Local<v8::Promise::Resolver> resolver) {
    static const Atom srcAttribute("src");
    const std::string* src = image.getAttribute(srcAttribute);
    if (!document_ || !src || src->empty() || HostTextureNames::nameIn(*src) ||
        !paint::findImageLater(*document_, *src).pending) {
        return false;
    }
    pendingDecodes_.push_back({RefPtr<dom::Element>(&image), *src, {isolate_, resolver}});
    return true;
}

void DomBindings::settleDecodes() {
    if (pendingDecodes_.empty()) {
        return;
    }
    static const Atom srcAttribute("src");
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope scope(isolate_);
    const v8::Local<v8::Context> context = runtime_.context();
    v8::Context::Scope contextScope(context);
    std::erase_if(pendingDecodes_, [this](const PendingDecode& pending) {
        const std::string* src = pending.element->getAttribute(srcAttribute);
        const bool same = src && *src == pending.src;
        if (same && paint::findImageLater(*document_, pending.src).pending) {
            return false;
        }
        settleDecode(isolate_, pending.resolver.Get(isolate_), same && pictureLoads(*pending.element));
        return true;
    });
    runtime_.performMicrotaskCheckpoint(); // may have asked for the next one, or have replaced the page
}

void DomBindings::beginFrame() {
    if (!document_) {
        return;
    }
    settleDecodes();
    deliverImageEvents(false);
    if (!document_) {
        return;
    }
    RefPtr<dom::Document> document(document_);
    const auto fire = [this](dom::Node& target, const Atom& type) {
        if (dom::hasListenerOnPath(target, type)) {
            RefPtr<dom::Event> event = makeRef<dom::Event>(type, dom::EventCategory::Plain, false, false);
            dom::dispatchEvent(target, *event);
        }
    };
    const View& view = runtime_.view();
    const uint32_t width = view.width();
    const uint32_t height = view.height();
    const float ratio = view.devicePixelRatio();
    if (width != width_ || height != height_ || ratio != devicePixelRatio_) {
        width_ = width;
        height_ = height;
        devicePixelRatio_ = ratio;
        fire(*document, dom::eventNames::resize());
    }
    for (const RefPtr<dom::Element>& element : std::exchange(scrolled_, {})) {
        fire(*element, dom::eventNames::scroll());
    }
    // What other views changed in localStorage. Asked every frame, also without a
    // listener, so that what changed before one was added is not told.
    const std::vector<StorageChange> changes = LocalStorage::instance().takeChanges(view.id());
    if (changes.empty() || storageDispatcher_.IsEmpty() || document_ != document.get() ||
        !dom::hasListenerOnPath(*document, dom::eventNames::storage())) {
        return;
    }
    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Context> context = runtime_.context();
    if (context.IsEmpty()) {
        return;
    }
    v8::Context::Scope contextScope(context);
    const auto text = [this](const std::optional<std::u16string>& value) -> v8::Local<v8::Value> {
        return value ? toV8Utf16(isolate_, *value).As<v8::Value>() : v8::Null(isolate_).As<v8::Value>();
    };
    const v8::Local<v8::Function> dispatcher = storageDispatcher_.Get(isolate_);
    for (const StorageChange& change : changes) {
        v8::Local<v8::Value> argv[] = {text(change.key), text(change.oldValue), text(change.newValue),
                                       toV8(isolate_, change.url)};
        runtime_.callFunction(dispatcher, context->Global(), 4, argv);
        if (!bindingsOf(isolate_) || document_ != document.get()) {
            return; // the page was stopped, or replaced
        }
    }
}

// --- the rest --------------------------------------------------------------------

v8::Local<v8::Object> DomBindings::rectObject(v8::Local<v8::Context> context, double x, double y, double width,
                                              double height) {
    // Scripts ask for many of these in a row, and setting the members one by one
    // takes longer than measuring the element.
    if (rectTemplate_.IsEmpty()) {
        constexpr std::string_view kNames[] = {"x", "y", "width", "height", "top", "right", "bottom", "left"};
        rectTemplate_.Reset(isolate_, v8::DictionaryTemplate::New(isolate_, kNames));
    }
    const auto number = [this](double value) { return v8::Number::New(isolate_, value).As<v8::Value>(); };
    v8::MaybeLocal<v8::Value> values[] = {number(x), number(y),         number(width),      number(height),
                                          number(y), number(x + width), number(y + height), number(x)};
    return rectTemplate_.Get(isolate_)->NewInstance(context, values);
}

const css::SelectorList* DomBindings::selector(const std::string& text, std::string& error) {
    const auto found = selectors_.find(text);
    if (found != selectors_.end()) {
        return &found->second;
    }
    bool namesNothing = false;
    std::optional<css::SelectorList> parsed = css::SelectorList::parseQuery(text, namesNothing, &error);
    if (!parsed) {
        return nullptr;
    }
    if (namesNothing) {
        passingSelector_ = std::move(*parsed);
        return &passingSelector_;
    }
    if (selectors_.size() >= kMaxCachedSelectors) {
        selectors_.clear(); // a page that builds its selectors from data
    }
    return &selectors_.emplace(text, std::move(*parsed)).first->second;
}

const css::SelectorMatcher& DomBindings::matcher() {
    matcher_.setState(document_ ? document_->elementStateProvider() : nullptr);
    return matcher_;
}

void DomBindings::warnOnce(const std::string& message) {
    if (warnings_.size() < kMaxRememberedWarnings && warnings_.insert(message).second) {
        XGU_LOG_WARNING("%s", message.c_str());
    }
}

void DomBindings::install(v8::Local<v8::Context> context, dom::Document& document) {
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Object> global = context->Global();
    document_ = &document;
    width_ = runtime_.view().width();
    height_ = runtime_.view().height();
    devicePixelRatio_ = runtime_.view().devicePixelRatio();

    v8::Local<v8::Object> wrapper = wrapperOf(context, document);
    if (wrapper.IsEmpty()) {
        XGU_LOG_ERROR("V8: cannot create the document object");
        return;
    }
    documentWrapper_.Reset(isolate_, wrapper);
    (void)global->Set(context, toV8(isolate_, "document"), wrapper);

    v8::Local<v8::Object> listPrototype = v8::Object::New(isolate_);
    (void)listPrototype->SetPrototypeV2(context, v8::Array::New(isolate_)->GetPrototypeV2());
    v8::Local<v8::Function> item;
    if (v8::Function::New(context, guarded<listItemCallback>).ToLocal(&item)) {
        (void)listPrototype->DefineOwnProperty(context, toV8(isolate_, "item"), item, v8::DontEnum);
    }
    listPrototype_.Reset(isolate_, listPrototype);

    // The interfaces, for `instanceof` and `new Event(...)`.
    for (size_t i = 0; i < static_cast<size_t>(Interface::Count); ++i) {
        const auto interface = static_cast<Interface>(i);
        v8::Local<v8::Function> constructor;
        if (interface != Interface::ComputedStyle &&
            templateFor(interface)->GetFunction(context).ToLocal(&constructor)) {
            (void)global->DefineOwnProperty(context, toV8(isolate_, infoOf(interface).name), constructor,
                                            v8::DontEnum);
        }
    }
    installWindow(*this, context);
    installWindowEvents(context);
    resizeObservers_ = std::make_unique<ResizeObservers>(*this, isolate_);
    resizeObservers_->install(context);

    observer_ = std::make_unique<TreeObserver>(*this, document.mutationSink());
    document.setMutationSink(observer_.get());
    // What the parser has put into the document so far.
    dom::forEachElement(document, [this](dom::Element& element) {
        for (const dom::Attribute& attribute : element.attributes()) {
            if (attribute.name.view().starts_with("on")) {
                eventAttributeChanged(*this, element, attribute.name);
            } else if (attribute.name.view() == "src" && element.knownTag() == html::HtmlTag::Img) {
                queueImage(element);
            }
        }
    });
}

} // namespace xgu::js
