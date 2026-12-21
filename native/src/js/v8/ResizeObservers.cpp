#include "js/v8/ResizeObservers.h"

#include "core/View.h"
#include "js/v8/BindingSupport.h"
#include "js/v8/V8Runtime.h"
#include "layout/LayoutBox.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace xgu::js {
namespace {

// Rounds of one frame at most. The depth rule ends every loop already; this is for
// a page that keeps building deeper elements from its callbacks.
constexpr int kMaxRounds = 64;

// The node counts too, so that one outside the document is deeper than 0.
size_t depthOf(const dom::Node& node) {
    size_t depth = 1;
    for (const dom::Node* ancestor = node.parentNode(); ancestor; ancestor = ancestor->parentNode()) {
        ++depth;
    }
    return depth;
}

void illegalConstructor(const Args& info) { throwTypeError(info.GetIsolate(), "Illegal constructor"); }

ResizeObservers* observersOf(v8::Isolate* isolate) {
    DomBindings* bindings = bindingsOf(isolate);
    return bindings ? bindings->resizeObservers() : nullptr;
}

// A plain object, like the rectangles of getBoundingClientRect.
v8::Local<v8::Object> rectObject(v8::Local<v8::Context> context, double x, double y, double width, double height) {
    v8::Isolate* isolate = context->GetIsolate();
    v8::Local<v8::Object> rect = v8::Object::New(isolate);
    const auto set = [&](const char* name, double value) {
        (void)rect->Set(context, toV8(isolate, name), v8::Number::New(isolate, value));
    };
    set("x", x);
    set("y", y);
    set("width", width);
    set("height", height);
    set("top", y);
    set("right", x + width);
    set("bottom", y + height);
    set("left", x);
    (void)rect->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen);
    return rect;
}

} // namespace

ResizeObservers::ResizeObservers(DomBindings& bindings, v8::Isolate* isolate) : bindings_(bindings), isolate_(isolate) {}

ResizeObservers::~ResizeObservers() { dispose(); }

void ResizeObservers::install(v8::Local<v8::Context> context) {
    v8::HandleScope scope(isolate_);
    const auto tagged = [&](v8::Local<v8::FunctionTemplate> tmpl, const char* name) {
        tmpl->SetClassName(toV8(isolate_, name));
        tmpl->PrototypeTemplate()->Set(v8::Symbol::GetToStringTag(isolate_), toV8(isolate_, name),
                                       static_cast<v8::PropertyAttribute>(v8::ReadOnly | v8::DontEnum));
    };

    v8::Local<v8::FunctionTemplate> observer = v8::FunctionTemplate::New(isolate_, constructCallback);
    tagged(observer, "ResizeObserver");
    observer->InstanceTemplate()->SetInternalFieldCount(kObserverFieldCount);
    const Members observerMembers(isolate_, observer->PrototypeTemplate());
    observerMembers.method("observe", observeCallback);
    observerMembers.method("unobserve", unobserveCallback);
    observerMembers.method("disconnect", disconnectCallback);
    observerTemplate_.Reset(isolate_, observer);

    v8::Local<v8::FunctionTemplate> entry = v8::FunctionTemplate::New(isolate_, illegalConstructor);
    tagged(entry, "ResizeObserverEntry");
    entry->InstanceTemplate()->SetInternalFieldCount(kEntryFieldCount);
    const Members entryMembers(isolate_, entry->PrototypeTemplate());
    const std::pair<const char*, int> fields[] = {
        {"target", kEntryTargetField},
        {"contentRect", kEntryContentRectField},
        {"borderBoxSize", kEntryBorderBoxSizeField},
        {"contentBoxSize", kEntryContentBoxSizeField},
        {"devicePixelContentBoxSize", kEntryDevicePixelContentBoxSizeField},
    };
    for (const auto& [name, field] : fields) {
        entryMembers.property(name, entryFieldCallback, nullptr, v8::Int32::New(isolate_, field));
    }
    entryTemplate_.Reset(isolate_, entry);

    v8::Local<v8::Object> global = context->Global();
    for (const auto& [name, tmpl] : {std::pair{"ResizeObserver", observer}, std::pair{"ResizeObserverEntry", entry}}) {
        v8::Local<v8::Function> constructor;
        if (tmpl->GetFunction(context).ToLocal(&constructor)) {
            (void)global->DefineOwnProperty(context, toV8(isolate_, name), constructor, v8::DontEnum);
        }
    }
}

void ResizeObservers::dispose() {
    for (const std::unique_ptr<Observer>& observer : observers_) {
        observer->wrapper.Reset();
    }
    observers_.clear();
    observerTemplate_.Reset();
    entryTemplate_.Reset();
}

// --- script ------------------------------------------------------------------------

void ResizeObservers::constructCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    ResizeObservers* self = observersOf(isolate);
    if (!self) {
        return;
    }
    if (!info.IsConstructCall()) {
        throwTypeError(isolate, "Failed to construct 'ResizeObserver': use the 'new' operator");
        return;
    }
    if (!info[0]->IsFunction()) {
        throwTypeError(isolate, "Failed to construct 'ResizeObserver': the callback is not a function");
        return;
    }
    self->attach(info.This(), info[0].As<v8::Function>());
}

ResizeObservers::Observer* ResizeObservers::receiver(const Args& info) {
    if (!observersOf(info.GetIsolate())) {
        return nullptr;
    }
    if (typeTagOf(info.This()) != kTagResizeObserver) {
        throwTypeError(info.GetIsolate(), "Illegal invocation: not a ResizeObserver");
        return nullptr;
    }
    return static_cast<Observer*>(nativeOf(info.This()));
}

void ResizeObservers::observeCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    Observer* observer = receiver(info);
    if (!observer) {
        return;
    }
    dom::Node* node = DomBindings::unwrap(info[0]);
    if (!node || !node->isElement()) {
        throwTypeError(isolate, "Failed to execute 'observe' on 'ResizeObserver': parameter 1 is not of type 'Element'");
        return;
    }
    // Held, because reading the options can run script that removes the element.
    const RefPtr<dom::Element> target(static_cast<dom::Element*>(node));
    Box box = Box::Content;
    v8::Local<v8::Value> value;
    if (readOption(isolate->GetCurrentContext(), info[1], "box", value)) {
        const std::optional<std::string> name = textOf(isolate, value);
        if (!name) {
            return; // the conversion threw
        }
        if (*name == "border-box") {
            box = Box::Border;
        } else if (*name == "device-pixel-content-box") {
            box = Box::DevicePixelContent;
        } else if (*name != "content-box") {
            throwTypeError(isolate, "Failed to execute 'observe' on 'ResizeObserver': '" + *name +
                                        "' is not a valid value for 'box'");
            return;
        }
    }
    if (ResizeObservers* self = observersOf(isolate)) {
        self->observe(*observer, info[0], *target, box);
    }
}

void ResizeObservers::unobserveCallback(const Args& info) {
    Observer* observer = receiver(info);
    if (!observer) {
        return;
    }
    dom::Node* node = DomBindings::unwrap(info[0]);
    if (!node || !node->isElement()) {
        throwTypeError(info.GetIsolate(),
                       "Failed to execute 'unobserve' on 'ResizeObserver': parameter 1 is not of type 'Element'");
        return;
    }
    observersOf(info.GetIsolate())->unobserve(*observer, info[0], static_cast<dom::Element&>(*node));
}

void ResizeObservers::disconnectCallback(const Args& info) {
    if (Observer* observer = receiver(info)) {
        observersOf(info.GetIsolate())->disconnect(*observer);
    }
}

void ResizeObservers::entryFieldCallback(const Args& info) {
    if (typeTagOf(info.This()) != kTagResizeObserverEntry) {
        throwTypeError(info.GetIsolate(), "Illegal invocation: not a ResizeObserverEntry");
        return;
    }
    const int field = info.Data().As<v8::Int32>()->Value();
    info.GetReturnValue().Set(info.This()->GetInternalField(field).As<v8::Value>());
}

// --- observers -----------------------------------------------------------------------

void ResizeObservers::attach(v8::Local<v8::Object> wrapper, v8::Local<v8::Function> callback) {
    if (!delivering_) {
        sweep(); // a page may make a great many and never let a frame run
    }
    auto observer = std::make_unique<Observer>();
    setNative(wrapper, observer.get(), kTagResizeObserver);
    // On the wrapper, where the collector sees them: a callback that refers to its
    // own observer is then an ordinary cycle.
    wrapper->SetInternalField(kObserverCallbackField, callback);
    wrapper->SetInternalField(kObserverTargetsField, v8::Set::New(isolate_));
    observer->wrapper.Reset(isolate_, wrapper);
    watchNothing(*observer);
    observers_.push_back(std::move(observer));
}

void ResizeObservers::collectedCallback(const v8::WeakCallbackInfo<Observer>& info) {
    // Forgotten in sweep(), which never runs while the list is being walked.
    Observer* observer = info.GetParameter();
    observer->wrapper.Reset();
    observer->collected = true;
}

void ResizeObservers::watchNothing(Observer& observer) {
    observer.wrapper.SetWeak(&observer, collectedCallback, v8::WeakCallbackType::kParameter);
}

v8::Local<v8::Set> ResizeObservers::targetsOf(Observer& observer) const {
    v8::Local<v8::Object> wrapper = observer.wrapper.Get(isolate_);
    v8::Local<v8::Value> targets = wrapper->GetInternalField(kObserverTargetsField).As<v8::Value>();
    return targets->IsSet() ? targets.As<v8::Set>() : v8::Local<v8::Set>();
}

void ResizeObservers::observe(Observer& observer, v8::Local<v8::Value> targetWrapper, dom::Element& target,
                              Box box) {
    auto existing = std::find_if(observer.observations.begin(), observer.observations.end(),
                                 [&](const Observation& observation) { return observation.target == &target; });
    if (existing != observer.observations.end()) {
        if (existing->box == box) {
            return; // as in a browser: no second report
        }
        observer.observations.erase(existing);
    } else if (v8::Local<v8::Set> targets = targetsOf(observer); !targets.IsEmpty()) {
        // Keeps the wrapper, and with it what the page has put on it.
        (void)targets->Add(isolate_->GetCurrentContext(), targetWrapper);
    }
    Observation observation;
    observation.target = RefPtr<dom::Element>(&target);
    observation.box = box;
    observer.observations.push_back(std::move(observation));
    observer.wrapper.ClearWeak();
}

void ResizeObservers::unobserve(Observer& observer, v8::Local<v8::Value> targetWrapper, const dom::Element& target) {
    const size_t removed = std::erase_if(observer.observations,
                                         [&](const Observation& observation) { return observation.target == &target; });
    if (removed == 0) {
        return;
    }
    if (v8::Local<v8::Set> targets = targetsOf(observer); !targets.IsEmpty()) {
        (void)targets->Delete(isolate_->GetCurrentContext(), targetWrapper);
    }
    if (observer.observations.empty()) {
        watchNothing(observer);
    }
}

void ResizeObservers::disconnect(Observer& observer) {
    if (observer.observations.empty()) {
        return;
    }
    observer.observations.clear();
    if (v8::Local<v8::Set> targets = targetsOf(observer); !targets.IsEmpty()) {
        targets->Clear();
    }
    watchNothing(observer);
}

void ResizeObservers::sweep() {
    std::erase_if(observers_, [](const std::unique_ptr<Observer>& observer) { return observer->collected; });
}

// --- the frame -----------------------------------------------------------------------

ResizeObservers::Size ResizeObservers::sizeOf(const Measured& measured, Box box) {
    switch (box) {
    case Box::Border:
        return measured.border;
    case Box::DevicePixelContent:
        return measured.devicePixels;
    case Box::Content:
        break;
    }
    return measured.content;
}

ResizeObservers::Measured ResizeObservers::measure(const dom::Element& element, float ratio) const {
    Measured measured;
    // No box: not in the document, display: none, or an inline element, which has
    // no size of its own in a browser either. All of them are 0 by 0.
    const layout::LayoutBox* box = element.isConnected() ? element.layoutBox() : nullptr;
    if (!box) {
        return measured;
    }
    // Horizontal writing only, so the inline size is the width.
    const layout::Rect border = box->borderBox();
    const layout::Rect content = box->contentBox();
    measured.x = box->paddingEdge(css::kLeft);
    measured.y = box->paddingEdge(css::kTop);
    measured.content = {content.width, content.height};
    measured.border = {border.width, border.height};
    // What the content box covers on the surface, without transforms.
    const auto pixels = [ratio](float start, float length) {
        return std::round(static_cast<double>(start + length) * ratio) - std::round(static_cast<double>(start) * ratio);
    };
    measured.devicePixels = {pixels(content.x, content.width), pixels(content.y, content.height)};
    return measured;
}

bool ResizeObservers::due() const {
    const float ratio = bindings_.runtime().view().devicePixelRatio();
    for (const std::unique_ptr<Observer>& observer : observers_) {
        for (const Observation& observation : observer->observations) {
            if (sizeOf(measure(*observation.target, ratio), observation.box) != observation.reported) {
                return true;
            }
        }
    }
    return false;
}

bool ResizeObservers::gather(size_t depth, bool& skipped) {
    skipped = false;
    bool any = false;
    const float ratio = bindings_.runtime().view().devicePixelRatio();
    for (const std::unique_ptr<Observer>& observer : observers_) {
        for (Observation& observation : observer->observations) {
            observation.active = false;
            if (observer->collected || sizeOf(measure(*observation.target, ratio), observation.box) ==
                                           observation.reported) {
                continue;
            }
            if (depthOf(*observation.target) > depth) {
                observation.active = true;
                any = true;
            } else {
                skipped = true;
            }
        }
    }
    return any;
}

v8::Local<v8::Object> ResizeObservers::createEntry(v8::Local<v8::Context> context, dom::Element& target,
                                                   const Measured& measured) {
    v8::EscapableHandleScope scope(isolate_);
    v8::Local<v8::Object> entry;
    if (!entryTemplate_.Get(isolate_)->InstanceTemplate()->NewInstance(context).ToLocal(&entry)) {
        return {};
    }
    setNative(entry, nullptr, kTagResizeObserverEntry);
    // One size in each list: an element is not broken into fragments here.
    const auto sizes = [&](const Size& size) {
        v8::Local<v8::Object> item = v8::Object::New(isolate_);
        (void)item->Set(context, toV8(isolate_, "inlineSize"), v8::Number::New(isolate_, size.inlineSize));
        (void)item->Set(context, toV8(isolate_, "blockSize"), v8::Number::New(isolate_, size.blockSize));
        (void)item->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen);
        v8::Local<v8::Value> items[1] = {item};
        v8::Local<v8::Array> list = v8::Array::New(isolate_, items, 1);
        (void)list->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen);
        return list;
    };
    entry->SetInternalField(kEntryTargetField, bindings_.wrap(context, &target));
    entry->SetInternalField(kEntryContentRectField, rectObject(context, measured.x, measured.y,
                                                               measured.content.inlineSize,
                                                               measured.content.blockSize));
    entry->SetInternalField(kEntryBorderBoxSizeField, sizes(measured.border));
    entry->SetInternalField(kEntryContentBoxSizeField, sizes(measured.content));
    entry->SetInternalField(kEntryDevicePixelContentBoxSizeField, sizes(measured.devicePixels));
    return scope.Escape(entry);
}

size_t ResizeObservers::broadcast() {
    size_t shallowest = std::numeric_limits<size_t>::max();
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Context> context = bindings_.runtime().context();
    if (context.IsEmpty()) {
        return shallowest;
    }
    v8::Context::Scope contextScope(context);
    const float ratio = bindings_.runtime().view().devicePixelRatio();
    // By index: a callback may make new observers, which have nothing to report yet.
    for (size_t i = 0; i < observers_.size(); ++i) {
        Observer& observer = *observers_[i];
        if (observer.collected) {
            continue;
        }
        v8::HandleScope round(isolate_);
        std::vector<v8::Local<v8::Value>> entries;
        for (Observation& observation : observer.observations) {
            if (!observation.active) {
                continue;
            }
            observation.active = false;
            const Measured measured = measure(*observation.target, ratio);
            v8::Local<v8::Object> entry = createEntry(context, *observation.target, measured);
            if (entry.IsEmpty()) {
                return shallowest; // V8 gave up: the script is being stopped
            }
            entries.push_back(entry);
            observation.reported = sizeOf(measured, observation.box);
            shallowest = std::min(shallowest, depthOf(*observation.target));
        }
        if (entries.empty()) {
            continue;
        }
        // Nothing below may touch `observer`: the callback can change its list.
        v8::Local<v8::Object> wrapper = observer.wrapper.Get(isolate_);
        v8::Local<v8::Value> callback = wrapper->GetInternalField(kObserverCallbackField).As<v8::Value>();
        if (!callback->IsFunction()) {
            continue;
        }
        v8::Local<v8::Value> args[2] = {v8::Array::New(isolate_, entries.data(), entries.size()), wrapper};
        bindings_.runtime().callFunction(callback.As<v8::Function>(), wrapper, 2, args);
        if (V8Runtime::isStopped(isolate_)) {
            break;
        }
    }
    return shallowest;
}

bool ResizeObservers::deliver() {
    if (delivering_) {
        return false;
    }
    sweep();
    dom::Document* document = bindings_.document();
    if (observers_.empty() || !document) {
        return false;
    }
    v8::Isolate::Scope isolateScope(isolate_);
    delivering_ = true;
    const RefPtr<dom::Document> keep(document);
    bool skipped = false;
    bool delivered = false;
    size_t depth = 0;
    for (int round = 0; gather(depth, skipped); ++round) {
        if (round == kMaxRounds || V8Runtime::isStopped(isolate_)) {
            skipped = true;
            break;
        }
        depth = broadcast();
        delivered = true;
        // What the callbacks changed, laid out before it is measured or painted.
        document->updateLayout();
    }
    delivering_ = false;
    if (skipped) {
        // Reported in the next frame: due() makes it come.
        bindings_.warnOnce("ResizeObserver loop completed with undelivered notifications: a callback changed the "
                           "size of an element it was told about, or of one above it. The rest is reported in the "
                           "next frame.");
    }
    return delivered;
}

} // namespace xgu::js
