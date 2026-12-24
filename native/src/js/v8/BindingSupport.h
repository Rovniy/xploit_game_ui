#pragma once

#include "dom/Document.h"
#include "dom/Element.h"
#include "js/v8/DomBindings.h"
#include "js/v8/Guarded.h"

#include <v8.h>

#include <optional>
#include <string>
#include <string_view>

namespace xgu::paint {
struct ImageSource;
}
namespace xgu::dom {
class ClipboardData;
}

// What the files that make up the DOM bindings share. Not for anyone else.
//
// Calls into V8 can fail at any point, because a script is ended when its view is
// closed or its page runs out of memory, so nothing here uses Check() or
// ToLocalChecked().
namespace xgu::js {

// Internal fields. The first two are the same in every wrapper: the native
// object, and a tag that says what it is. Without the tag an Event would unwrap
// as a Node.
enum WrapperField : int {
    kNativeField = 0,
    kTagField = 1,

    // Nodes: the wrappers of the neighbours, see DomBindings.
    kParentField = 2,
    kFirstChildField = 3,
    kPreviousField = 4,
    kNextField = 5,
    // A Map that keeps the listeners of the node alive.
    kListenersField = 6,
    kNodeFieldCount = 7,
    // Nodes with children: cached results.
    kChildNodesField = 7,
    kChildrenField = 8,
    kClassListField = 9,
    kStyleField = 10,
    kDatasetField = 11,
    // <canvas>: its CanvasRenderingContext2D.
    kCanvasContextField = 12,
    kContainerFieldCount = 13,

    // classList, style and dataset: the wrapper of their element.
    kViewOwnerField = 2,
    kViewFieldCount = 3,

    // Events: the wrapper of the target once a script asked for it, and
    // CustomEvent.detail.
    kEventTargetField = 2,
    kEventDetailField = 3,
    kEventFieldCount = 4,

    // localStorage and sessionStorage: which of the two (StorageKind).
    kStorageKindField = 2,
    kStorageFieldCount = 3,

    // CanvasGradient, Path2D and DataTransfer: the native object and the tag, nothing else.
    kObjectFieldCount = 2,

    // ResizeObserver: its callback, and a Set of the elements it observes, which
    // keeps their wrappers as the page left them.
    kObserverCallbackField = 2,
    kObserverTargetsField = 3,
    kObserverFieldCount = 4,

    // ResizeObserverEntry: what its getters return.
    kEntryTargetField = 2,
    kEntryContentRectField = 3,
    kEntryBorderBoxSizeField = 4,
    kEntryContentBoxSizeField = 5,
    kEntryDevicePixelContentBoxSizeField = 6,
    kEntryFieldCount = 7,
};

// Stored as aligned pointers, so the values have to be even.
constexpr uintptr_t kTagNode = 2;
constexpr uintptr_t kTagElementView = 4;
constexpr uintptr_t kTagEvent = 6;
constexpr uintptr_t kTagStorage = 8;
constexpr uintptr_t kTagResizeObserver = 10;
constexpr uintptr_t kTagResizeObserverEntry = 12;
constexpr uintptr_t kTagCanvasContext = 14;
constexpr uintptr_t kTagCanvasGradient = 16;
constexpr uintptr_t kTagPath2D = 18;
constexpr uintptr_t kTagCanvasPattern = 20;
constexpr uintptr_t kTagImageData = 22;
constexpr uintptr_t kTagDataTransfer = 24;

// The tag of a wrapper, or 0 for any other value.
uintptr_t typeTagOf(v8::Local<v8::Value> value);
void* nativeOf(v8::Local<v8::Value> value);
void setNative(v8::Local<v8::Object> wrapper, void* native, uintptr_t tag);

// The text of a value that is a string already.
std::string toUtf8(v8::Isolate* isolate, v8::Local<v8::Value> value);

// Any value as text, the way JavaScript converts it. That can run a toString of
// the page, which may change the document: convert all arguments first, and look at
// the tree after that. Nothing when the conversion throws. The exception then goes
// on to the script, and the caller has to return.
std::optional<std::string> textOf(v8::Isolate* isolate, v8::Local<v8::Value> value);
// An argument as text. Missing ones count as undefined.
std::optional<std::string> textArgument(const Args& info, int index);
// For the properties where assigning null clears the text.
std::optional<std::string> textOrNothing(v8::Isolate* isolate, v8::Local<v8::Value> value);
v8::Local<v8::String> toV8(v8::Isolate* isolate, std::string_view text);
// Text of JavaScript as it is, lone surrogates included.
v8::Local<v8::String> toV8Utf16(v8::Isolate* isolate, std::u16string_view text);

void throwTypeError(v8::Isolate* isolate, std::string_view message);
// A DOMException in a browser. Scripts look at `name`, so that is set too.
void throwDomError(v8::Isolate* isolate, const char* name, std::string_view message);

// For callbacks. Null when the page has been stopped, and the receivers below too;
// there is nothing to do then but to return (see V8Runtime::forScript).
DomBindings* bindingsOf(v8::Isolate* isolate);
v8::Local<v8::Value> wrapNode(v8::Isolate* isolate, dom::Node* node);

// The native object a member was called on. Null after throwing a TypeError.
dom::Node* receiverNode(const Args& info);
dom::Element* receiverElement(const Args& info);
dom::Document* receiverDocument(const Args& info);
dom::Element* receiverView(const Args& info);

// Reads a member of an options object. False when `options` is not an object or
// the member is missing or undefined.
bool readOption(v8::Local<v8::Context> context, v8::Local<v8::Value> options, const char* name,
                v8::Local<v8::Value>& out);

// Defines members on a prototype, or on the global object.
class Members {
public:
    Members(v8::Isolate* isolate, v8::Local<v8::ObjectTemplate> target) : isolate_(isolate), target_(target) {}

    // The setter gets the value as its first argument. Without one, assigning
    // does nothing, as with any read-only DOM property.
    void property(const char* name, Callback getter, Callback setter = nullptr, v8::Local<v8::Value> data = {}) const;
    void method(const char* name, Callback callback) const;
    // What `for (const item of object)` and `[...object]` run.
    void iterator(Callback callback) const;

    v8::Isolate* isolate() const { return isolate_; }

private:
    v8::Isolate* isolate_;
    v8::Local<v8::ObjectTemplate> target_;
};

// One of these per file; each defines the members of the interfaces it knows.
using Interface = DomBindings::Interface;
void defineNodeMembers(Interface interface, const Members& members);     // NodeBindings.cpp
void defineStyleMembers(Interface interface, const Members& members);    // StyleBindings.cpp
void defineGeometryMembers(Interface interface, const Members& members); // GeometryBindings.cpp
void defineFormMembers(Interface interface, const Members& members);     // FormBindings.cpp
void defineEventMembers(Interface interface, const Members& members);    // EventBindings.cpp
void defineCanvasMembers(Interface interface, const Members& members);   // CanvasBindings.cpp
void constructPath2D(const Args& info);                                  // CanvasBindings.cpp
void constructImageData(const Args& info);                              // CanvasBindings.cpp
void defineClipboardMembers(Interface interface, const Members& members); // ClipboardBindings.cpp
void constructDataTransfer(const Args& info);                             // ClipboardBindings.cpp

// The clipboardData of an event for a script, and what an object is that a script gives
// for one. Null for null, and for anything else.
v8::Local<v8::Value> wrapClipboardData(v8::Isolate* isolate, dom::ClipboardData* data);
dom::ClipboardData* clipboardDataOf(v8::Local<v8::Value> value);

// What the src of an <img> shows, decoded when it is first asked for; empty
// without a src. pictureLoads: it can be shown, or it names a texture of the
// game, which shows whenever the game sets it. In FormBindings.cpp.
paint::ImageSource pictureOf(const dom::Element& image);
bool pictureLoads(const dom::Element& image);
// The promise of image.decode(). In the context of the page.
void settleDecode(v8::Isolate* isolate, v8::Local<v8::Promise::Resolver> resolver, bool shown);

// What `new X()` does: builds an event or one of the few nodes, or throws.
Callback constructorOf(Interface interface);     // EventBindings.cpp
Callback nodeConstructorOf(Interface interface); // NodeBindings.cpp

// Named access on the instances: style.color, dataset.itemId, localStorage.name.
void installNamedHandlers(Interface interface, v8::Local<v8::ObjectTemplate> instance); // StyleBindings.cpp
void installStorageHandlers(v8::Local<v8::ObjectTemplate> instance);                     // WindowBindings.cpp
void defineStorageMembers(const Members& members);                                       // WindowBindings.cpp

// window: its own members, and what it shares with the document.
void installWindow(DomBindings& bindings, v8::Local<v8::Context> context); // WindowBindings.cpp
void installWindowEvents(v8::Local<v8::Context> context);                  // EventBindings.cpp

// on* attributes (EventBindings.cpp).
void eventAttributeChanged(DomBindings& bindings, dom::Element& element, const Atom& name);

// The value getComputedStyle reports for a property or a shorthand, or an empty
// string (ComputedStyleText.cpp). Layout has to be up to date.
std::string computedStyleText(const dom::Element& element, std::string_view name);

} // namespace xgu::js
