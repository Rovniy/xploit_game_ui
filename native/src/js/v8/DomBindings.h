#pragma once

#include "core/RefCounted.h"
#include "core/WrapperSlot.h"
#include "css/SelectorMatcher.h"

#include <v8.h>

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xgu::dom {
class Document;
class Element;
class Event;
class Node;
} // namespace xgu::dom

namespace xgu::js {

class ExternalMemory;
class ResizeObservers;
class V8Runtime;

// Exposes the DOM to JavaScript: `document`, the wrappers of nodes and events,
// and what else a page expects to find on `window`. One instance per isolate,
// owned by V8Runtime.
//
// Wrapper lifetime. A wrapper owns a strong reference to its native object, and
// the object keeps a weak handle back, so a wrapper the script has let go of can
// be collected. For a node in the document that must not be noticeable:
// `document.body.foo = 1` has to stay. So the wrappers mirror the part of the
// tree that has any, parent to child and back, and the wrapper of the document is
// held for good. A subtree that was removed lives as long as the script reaches
// any node of it, and goes as a whole.
//
// Listeners hang off the wrapper of their node the same way, in a Map the
// collector can see. A closure that refers to its own element is then an ordinary
// cycle, and not a leak.
class DomBindings {
public:
    enum class Interface : uint8_t {
        EventTarget,
        Node,
        Text,
        Comment,
        Document,
        DocumentFragment,
        Element,
        HTMLElement,
        HTMLInputElement,
        HTMLTextAreaElement,
        HTMLButtonElement,
        HTMLImageElement,
        HTMLAnchorElement,
        HTMLLabelElement,
        HTMLTemplateElement,
        HTMLLinkElement,
        HTMLStyleElement,
        HTMLScriptElement,
        HTMLCanvasElement,
        SVGElement,
        TokenList,
        StyleDeclaration,
        ComputedStyle,
        StringMap,
        Event,
        MouseEvent,
        WheelEvent,
        KeyboardEvent,
        InputEvent,
        FocusEvent,
        CustomEvent,
        TransitionEvent,
        AnimationEvent,
        NavigationEvent,
        ClipboardEvent,
        Storage,
        CanvasRenderingContext2D,
        CanvasGradient,
        CanvasPattern,
        ImageData,
        Path2D,
        DataTransfer,
        Count,
    };

    DomBindings(V8Runtime& runtime, v8::Isolate* isolate);
    ~DomBindings();

    // Installs `document`, `window` and the DOM constructors on the context's
    // global, and starts to follow the document.
    void install(v8::Local<v8::Context> context, dom::Document& document);
    // Takes every handle into the isolate away from the DOM, which may outlive it.
    void dispose();

    // Once a frame, before the timers: the `resize` event, and the `scroll`
    // events of what the script has scrolled.
    void beginFrame();

    // Returns the wrapper for `node`, creating it on first use. Null nodes map
    // to JavaScript null.
    v8::Local<v8::Value> wrap(v8::Local<v8::Context> context, dom::Node* node);
    // Node behind a wrapper object, or nullptr when `value` is not a node
    // wrapper. Events and the views of an element are rejected by their tag.
    static dom::Node* unwrap(v8::Local<v8::Value> value);
    // What console.log shows for an object of the DOM ("<div#menu.open>"), which
    // as JSON would be an empty object. Empty for any other value.
    static std::string describe(v8::Local<v8::Value> value);

    // Now, as performance.now() has it, but in seconds.
    double pageSeconds() const;

    // Wrapper for an event, created on first use. The prototype comes from the
    // event's category, so `instanceof MouseEvent` works.
    v8::Local<v8::Value> wrapEvent(v8::Local<v8::Context> context, dom::Event* event);
    static dom::Event* unwrapEvent(v8::Local<v8::Value> value);
    // Makes the object a constructor is building the wrapper of `event`.
    void attachEvent(v8::Local<v8::Object> wrapper, dom::Event& event);

    // A native object of the bindings that is not a node, such as a
    // CanvasGradient: the wrapper holds `owner`, and the object finds its wrapper
    // again through `slot` while the wrapper lives. wrapObject makes a wrapper
    // when there is none; adoptObject makes the object a constructor is building
    // the wrapper.
    v8::Local<v8::Value> wrapObject(v8::Local<v8::Context> context, Interface interface, void* native,
                                    uintptr_t tag, RefPtr<RefCounted> owner, WrapperSlot& slot);
    void adoptObject(v8::Local<v8::Object> wrapper, void* native, uintptr_t tag, RefPtr<RefCounted> owner,
                     WrapperSlot& slot);

    // classList, style and dataset. Each element has one of each, made on first
    // use and kept on the wrapper.
    v8::Local<v8::Value> viewOf(v8::Local<v8::Context> context, dom::Element& element, Interface interface);
    // A read-only style object over the computed values.
    v8::Local<v8::Value> computedStyleOf(v8::Local<v8::Context> context, dom::Element& element);
    // Element behind one of them, or nullptr.
    static dom::Element* unwrapView(v8::Local<v8::Value> value);

    // A rectangle as scripts get it: a plain object, not a live DOMRect, because
    // nothing in the engine would update it.
    v8::Local<v8::Object> rectObject(v8::Local<v8::Context> context, double x, double y, double width, double height);

    // An array with the `item` method of a NodeList.
    v8::Local<v8::Value> listOf(v8::Local<v8::Context> context, const std::vector<dom::Node*>& nodes);
    // childNodes, or children. The array is frozen and stays the same object until
    // the child list changes.
    v8::Local<v8::Value> childList(v8::Local<v8::Context> context, dom::Node& node, bool elementsOnly);

    // The Map that keeps the listeners of a node alive. Empty when there is none
    // and `create` is false, or when V8 gave up.
    v8::Local<v8::Map> listenersOf(v8::Local<v8::Context> context, dom::Node& node, bool create);
    uint32_t nextListenerId() { return ++listenerId_; }
    // Runs an on* handler: (event, key in the listener map). See EventBindings.
    v8::Local<v8::Function> handlerCaller(v8::Local<v8::Context> context);

    // A selector, parsed once. Null when it is not valid; `error` says why. The next
    // call may take the list away.
    const css::SelectorList* selector(const std::string& text, std::string& error);
    // Knows about :hover, :active and :focus, so selectors behave the same from script
    // as they do in the cascade. One for the page: it keeps what it has counted for
    // :nth-child() until the tree changes, for a script that asks row after row.
    const css::SelectorMatcher& matcher();

    // `element` was scrolled by the script; its event comes with the next frame.
    void queueScroll(dom::Element& element);

    // An <img> whose src was set or changed: its `load` or `error` comes at the
    // start of the first frame that has the picture decoded, or before the `load` of
    // the window, which waits for it. Until then it is pending, and `complete` is false.
    void queueImage(dom::Element& image);
    bool imagePending(const dom::Element& image) const;
    void deliverImageEvents(bool wait);
    // For image.decode(): settles the promise at the start of the first frame that has the
    // picture. False when it need not wait, for it is there, or there is none.
    bool settleWhenDecoded(dom::Element& image, v8::Local<v8::Promise::Resolver> resolver);

    // What the bitmaps that scripts keep alive are charged to.
    ExternalMemory& memory() const { return *memory_; }

    // Logs a warning the first time it comes up in this page.
    void warnOnce(const std::string& message);

    // What fires `storage` on the window: (key, oldValue, newValue, url). From the
    // built-in storage.js.
    void setStorageDispatcher(v8::Local<v8::Function> dispatcher) { storageDispatcher_.Reset(isolate_, dispatcher); }

    // A native object of the DOM that holds handles into the isolate.
    class HandleOwner {
    public:
        virtual void releaseHandles() = 0;

    protected:
        ~HandleOwner() = default;
    };
    void addHandleOwner(HandleOwner& owner) { handleOwners_.insert(&owner); }
    void removeHandleOwner(HandleOwner& owner) { handleOwners_.erase(&owner); }

    v8::Local<v8::FunctionTemplate> templateFor(Interface interface);

    v8::Isolate* isolate() const { return isolate_; }
    V8Runtime& runtime() const { return runtime_; }
    dom::Document* document() const { return document_; }
    // Null before install() and after dispose().
    ResizeObservers* resizeObservers() const { return resizeObservers_.get(); }

private:
    struct WrapperData;
    class TreeObserver;

    v8::Local<v8::FunctionTemplate> makeTemplate(Interface interface);
    // The wrapper of a node, and before it those of its ancestors. Empty when V8
    // gave up, which it does once a script is being stopped.
    v8::Local<v8::Object> wrapperOf(v8::Local<v8::Context> context, dom::Node& node);
    v8::Local<v8::Object> createNodeWrapper(v8::Local<v8::Context> context, dom::Node& node);
    v8::Local<v8::Object> createView(v8::Local<v8::Context> context, dom::Element& element, Interface interface);
    void attach(v8::Local<v8::Object> wrapper, RefPtr<RefCounted> native, WrapperSlot& slot);
    v8::Local<v8::Object> existingWrapper(WrapperSlot& slot) const;
    static void link(v8::Local<v8::Object> parent, v8::Local<v8::Object> child);
    static void unlink(v8::Local<v8::Object> child);
    void nodeInserted(dom::Node& node);
    void nodeRemoved(dom::Node& node, dom::Node& formerParent);
    void forgetChildLists(dom::Node& parent);

    static void firstPassWeakCallback(const v8::WeakCallbackInfo<WrapperData>& info);
    static void secondPassWeakCallback(const v8::WeakCallbackInfo<WrapperData>& info);
    static void unpinEvent(dom::Event& event);
    // Deletes the data of wrappers that are gone, and with it their hold on the DOM.
    void release(WrapperData* list);

    V8Runtime& runtime_;
    v8::Isolate* isolate_;
    RefPtr<ExternalMemory> memory_;
    dom::Document* document_ = nullptr;
    std::unique_ptr<TreeObserver> observer_;
    std::unique_ptr<ResizeObservers> resizeObservers_;
    v8::Global<v8::Object> documentWrapper_; // strong: the root of the mirrored tree
    v8::Global<v8::Object> listPrototype_;
    v8::Global<v8::DictionaryTemplate> rectTemplate_;
    v8::Global<v8::Function> handlerCaller_;
    v8::Global<v8::Function> storageDispatcher_;
    std::array<v8::Global<v8::FunctionTemplate>, static_cast<size_t>(Interface::Count)> templates_;

    WrapperData* wrappers_ = nullptr;  // intrusive list of everything alive
    WrapperData* collected_ = nullptr; // and of what waits for the second GC pass
    std::unordered_set<HandleOwner*> handleOwners_;
    uint32_t listenerId_ = 0;

    std::unordered_map<std::string, css::SelectorList> selectors_;
    css::SelectorList passingSelector_; // one that is not kept, with a name nothing has yet
    css::SelectorMatcher matcher_;
    std::unordered_set<std::string> warnings_;
    std::vector<RefPtr<dom::Element>> scrolled_;
    // Pictures whose event is due. The wrapper holds the listeners, and is kept
    // for a picture that is not in the document, such as a new Image().
    struct PendingImage {
        RefPtr<dom::Element> element;
        v8::Global<v8::Object> wrapper;
    };
    std::vector<PendingImage> pendingImages_;
    struct PendingDecode {
        RefPtr<dom::Element> element;
        std::string src;
        v8::Global<v8::Promise::Resolver> resolver;
    };
    std::vector<PendingDecode> pendingDecodes_;
    void settleDecodes();
    // The size of the view the page was last told about.
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    float devicePixelRatio_ = 0.0f;
};

} // namespace xgu::js
