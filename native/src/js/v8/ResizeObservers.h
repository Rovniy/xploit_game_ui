#pragma once

#include "core/RefCounted.h"

#include <v8.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace xgu::dom {
class Element;
}

namespace xgu::js {

class DomBindings;

// ResizeObserver: tells the page when an element it watches changes size.
//
// The sizes are compared once a frame, after layout and before paint, as in a
// browser. What a callback changes is laid out again and painted in the same
// frame, so a callback can place what it measured before anyone sees it.
//
// Every round reports only elements deeper in the tree than the shallowest one of
// the round before, so a page cannot keep a frame from ending. A callback that
// resizes what it watches, or something above it, hears about that in the next
// frame, and the log says so once.
//
// An observer that watches something lives as long as it does, even when the page
// keeps no reference to it, and it keeps the elements it watches. One that watches
// nothing goes with its last reference.
class ResizeObservers {
public:
    ResizeObservers(DomBindings& bindings, v8::Isolate* isolate);
    ~ResizeObservers();

    ResizeObservers(const ResizeObservers&) = delete;
    ResizeObservers& operator=(const ResizeObservers&) = delete;

    // ResizeObserver and ResizeObserverEntry on the global object.
    void install(v8::Local<v8::Context> context);
    // Lets go of every observer and every handle into the isolate.
    void dispose();

    // Something observed has another size than it last reported, or has not
    // reported yet: the next frame has to come although the document has not
    // changed. Cheap, and right only while layout is up to date.
    bool due() const;
    // Reports what changed size and lays the document out again after every round.
    // Layout has to be up to date. Returns whether any callback ran.
    bool deliver();

private:
    enum class Box : uint8_t { Content, Border, DevicePixelContent };

    struct Size {
        double inlineSize = 0.0;
        double blockSize = 0.0;
        bool operator==(const Size&) const = default;
    };

    // What an entry tells about an element.
    struct Measured {
        double x = 0.0; // of the content box, inside the padding
        double y = 0.0;
        Size content;
        Size border;
        Size devicePixels;
    };

    struct Observation {
        RefPtr<dom::Element> target;
        Box box = Box::Content;
        // No size an element can have, so that observing always brings one report.
        Size reported{-1.0, -1.0};
        bool active = false; // to be reported in this round
    };

    struct Observer {
        v8::Global<v8::Object> wrapper; // strong while it observes anything
        std::vector<Observation> observations;
        bool collected = false;
    };

    static void constructCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void observeCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void unobserveCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void disconnectCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void entryFieldCallback(const v8::FunctionCallbackInfo<v8::Value>& info);
    static void collectedCallback(const v8::WeakCallbackInfo<Observer>& info);
    // The observer a method was called on; null after throwing.
    static Observer* receiver(const v8::FunctionCallbackInfo<v8::Value>& info);

    void attach(v8::Local<v8::Object> wrapper, v8::Local<v8::Function> callback);
    void observe(Observer& observer, v8::Local<v8::Value> targetWrapper, dom::Element& target, Box box);
    void unobserve(Observer& observer, v8::Local<v8::Value> targetWrapper, const dom::Element& target);
    void disconnect(Observer& observer);
    void watchNothing(Observer& observer);
    v8::Local<v8::Set> targetsOf(Observer& observer) const;

    // Marks what changed size and lies deeper than `depth`. Returns whether there is
    // any; `skipped` tells whether something changed that is not as deep.
    bool gather(size_t depth, bool& skipped);
    // Runs the callbacks of what gather() marked. Returns the depth of the shallowest
    // element reported.
    size_t broadcast();
    Measured measure(const dom::Element& element, float ratio) const;
    static Size sizeOf(const Measured& measured, Box box);
    v8::Local<v8::Object> createEntry(v8::Local<v8::Context> context, dom::Element& target,
                                      const Measured& measured);
    // Forgets the observers the collector has taken.
    void sweep();

    DomBindings& bindings_;
    v8::Isolate* isolate_;
    v8::Global<v8::FunctionTemplate> observerTemplate_;
    v8::Global<v8::FunctionTemplate> entryTemplate_;
    std::vector<std::unique_ptr<Observer>> observers_;
    bool delivering_ = false;
};

} // namespace xgu::js
