// Where things are and how far they are scrolled.

#include "js/v8/BindingSupport.h"

#include "input/ElementGeometry.h"
#include "input/HitTester.h"
#include "layout/LayoutBox.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace xgu::js {
namespace {

// Every read goes through here: the script may just have changed a style, and
// expects to measure the result.
void updateLayout(dom::Element& element) {
    if (dom::Document* document = element.document()) {
        document->updateLayout();
    }
}

v8::Local<v8::Object> toRect(v8::Isolate* isolate, const layout::Rect& rect) {
    // A plain object, not a live DOMRect: nothing in the engine updates it.
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    v8::Local<v8::Object> object = v8::Object::New(isolate);
    const auto set = [&](const char* name, float value) {
        (void)object->Set(context, toV8(isolate, name), v8::Number::New(isolate, value));
    };
    set("x", rect.x);
    set("y", rect.y);
    set("left", rect.x);
    set("top", rect.y);
    set("width", rect.width);
    set("height", rect.height);
    set("right", rect.x + rect.width);
    set("bottom", rect.y + rect.height);
    return object;
}

void getBoundingClientRectCallback(const Args& info) {
    if (dom::Element* element = receiverElement(info)) {
        updateLayout(*element);
        info.GetReturnValue().Set(toRect(info.GetIsolate(), input::boundingClientRect(*element)));
    }
}

void getClientRectsCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    updateLayout(*element);
    std::vector<v8::Local<v8::Value>> rects;
    for (const layout::Rect& rect : input::clientRects(*element)) {
        rects.push_back(toRect(info.GetIsolate(), rect));
    }
    info.GetReturnValue().Set(v8::Array::New(info.GetIsolate(), rects.data(), rects.size()));
}

// A number read off the laid-out box, 0 for an element without one.
template <float (*Measure)(const layout::LayoutBox&)>
void boxCallback(const Args& info) {
    if (dom::Element* element = receiverElement(info)) {
        updateLayout(*element);
        const layout::LayoutBox* box = element->layoutBox();
        info.GetReturnValue().Set(box ? static_cast<double>(Measure(*box)) : 0.0);
    }
}

// The border box in layout coordinates, where an inline element has the bounds of
// its lines.
layout::Rect frameOf(const dom::Element& element) {
    if (const layout::LayoutBox* box = element.layoutBox()) {
        return box->borderBox();
    }
    const dom::BoxProvider* boxes = element.document() ? element.document()->boxProvider() : nullptr;
    layout::Rect bounds;
    bool first = true;
    for (const layout::Rect& rect : boxes ? boxes->inlineRectsFor(element) : std::vector<layout::Rect>()) {
        const float right = first ? rect.x + rect.width : std::max(bounds.x + bounds.width, rect.x + rect.width);
        const float bottom = first ? rect.y + rect.height : std::max(bounds.y + bounds.height, rect.y + rect.height);
        bounds.x = first ? rect.x : std::min(bounds.x, rect.x);
        bounds.y = first ? rect.y : std::min(bounds.y, rect.y);
        bounds.width = right - bounds.x;
        bounds.height = bottom - bounds.y;
        first = false;
    }
    return bounds;
}

// The nearest positioned ancestor, or <body>.
dom::Element* offsetParentOf(const dom::Element& element) {
    const css::ComputedStyle* style = element.computedStyle();
    const dom::Document* document = element.document();
    if (!style || style->isDisplayNone() || style->position == css::PositionType::Fixed || !document ||
        &element == document->body()) {
        return nullptr;
    }
    for (dom::Element* ancestor = element.parentElement(); ancestor; ancestor = ancestor->parentElement()) {
        if (ancestor == document->body() ||
            (ancestor->computedStyle() && ancestor->computedStyle()->isPositioned())) {
            return ancestor;
        }
    }
    return nullptr;
}

template <bool Horizontal>
void offsetCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    updateLayout(*element);
    const layout::Rect frame = frameOf(*element);
    layout::Rect origin;
    if (const dom::Element* parent = offsetParentOf(*element); parent && parent->layoutBox()) {
        origin = parent->layoutBox()->paddingBox();
    }
    info.GetReturnValue().Set(
        static_cast<double>(std::round(Horizontal ? frame.x - origin.x : frame.y - origin.y)));
}

template <bool Horizontal>
void offsetSizeCallback(const Args& info) {
    if (dom::Element* element = receiverElement(info)) {
        updateLayout(*element);
        const layout::Rect frame = frameOf(*element);
        info.GetReturnValue().Set(static_cast<double>(std::round(Horizontal ? frame.width : frame.height)));
    }
}

// --- scrolling ------------------------------------------------------------------------

void noteScrolled(v8::Isolate* isolate, dom::Element& element) {
    if (DomBindings* bindings = bindingsOf(isolate)) {
        bindings->queueScroll(element);
    }
}

void scrollBox(v8::Isolate* isolate, dom::Element& element, double left, double top) {
    layout::LayoutBox* box = element.layoutBox();
    if (box && std::isfinite(left) && std::isfinite(top) &&
        box->setScroll(static_cast<float>(left), static_cast<float>(top))) {
        element.markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
        noteScrolled(isolate, element);
    }
}

struct Offsets {
    std::optional<double> left;
    std::optional<double> top;
};

// scrollTo(x, y) or scrollTo({ left, top }), where either may be missing. Reading
// them can run script, so it comes before anything that looks at the boxes.
Offsets readOffsets(const Args& info) {
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    const auto number = [context](v8::Local<v8::Value> value) {
        const v8::Maybe<double> result = value->NumberValue(context);
        return result.IsJust() ? std::optional<double>(result.FromJust()) : std::nullopt;
    };
    Offsets offsets;
    if (info[0]->IsObject()) {
        v8::Local<v8::Value> value;
        if (readOption(context, info[0], "left", value)) {
            offsets.left = number(value);
        }
        if (readOption(context, info[0], "top", value)) {
            offsets.top = number(value);
        }
        return offsets;
    }
    if (info.Length() >= 1) {
        offsets.left = number(info[0]);
    }
    if (info.Length() >= 2) {
        offsets.top = number(info[1]);
    }
    return offsets;
}

template <bool Horizontal>
void setScrollCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    const double target = info[0]->NumberValue(info.GetIsolate()->GetCurrentContext()).FromMaybe(0.0);
    updateLayout(*element);
    if (const layout::LayoutBox* box = element->layoutBox()) {
        scrollBox(info.GetIsolate(), *element, Horizontal ? target : box->scrollLeft(),
                  Horizontal ? box->scrollTop() : target);
    }
}

void scrollToCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    const Offsets target = readOffsets(info);
    updateLayout(*element);
    if (const layout::LayoutBox* box = element->layoutBox()) {
        scrollBox(info.GetIsolate(), *element, target.left.value_or(box->scrollLeft()),
                  target.top.value_or(box->scrollTop()));
    }
}

void scrollByCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    const Offsets distance = readOffsets(info);
    updateLayout(*element);
    if (const layout::LayoutBox* box = element->layoutBox()) {
        scrollBox(info.GetIsolate(), *element, box->scrollLeft() + distance.left.value_or(0.0),
                  box->scrollTop() + distance.top.value_or(0.0));
    }
}

input::ScrollAlignment readAlignment(const Args& info, const char* name, input::ScrollAlignment fallback) {
    v8::Local<v8::Value> value;
    if (!readOption(info.GetIsolate()->GetCurrentContext(), info[0], name, value)) {
        return fallback;
    }
    const std::string text = textOf(info.GetIsolate(), value).value_or(std::string());
    return text == "start"     ? input::ScrollAlignment::Start
           : text == "center"  ? input::ScrollAlignment::Center
           : text == "end"     ? input::ScrollAlignment::End
           : text == "nearest" ? input::ScrollAlignment::Nearest
                               : fallback;
}

// scrollIntoView(), scrollIntoView(false) for the end, scrollIntoView({ block, inline }).
void scrollIntoViewCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    const input::ScrollAlignment byDefault =
        info[0]->IsFalse() ? input::ScrollAlignment::End : input::ScrollAlignment::Start;
    const input::ScrollAlignment block = readAlignment(info, "block", byDefault);
    const input::ScrollAlignment inlineAxis = readAlignment(info, "inline", input::ScrollAlignment::Nearest);
    updateLayout(*element);
    for (const RefPtr<dom::Element>& scrolled : input::scrollIntoView(*element, block, inlineAxis)) {
        noteScrolled(info.GetIsolate(), *scrolled);
    }
}

void elementFromPointCallback(const Args& info) {
    dom::Document* document = receiverDocument(info);
    if (!document) {
        return;
    }
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    const double x = info[0]->NumberValue(context).FromMaybe(-1.0);
    const double y = info[1]->NumberValue(context).FromMaybe(-1.0);
    document->updateLayout();
    layout::LayoutBox* root = document->documentElement() ? document->documentElement()->layoutBox() : nullptr;
    const input::HitResult hit =
        root ? input::hitTest(*root, static_cast<float>(x), static_cast<float>(y)) : input::HitResult();
    info.GetReturnValue().Set(wrapNode(info.GetIsolate(), hit.element));
}

} // namespace

void defineGeometryMembers(Interface interface, const Members& members) {
    if (interface == Interface::Document) {
        members.method("elementFromPoint", elementFromPointCallback);
        return;
    }
    if (interface != Interface::Element) {
        return;
    }
    using Box = layout::LayoutBox;
    members.property("scrollLeft", boxCallback<[](const Box& box) { return box.scrollLeft(); }>,
                     setScrollCallback<true>);
    members.property("scrollTop", boxCallback<[](const Box& box) { return box.scrollTop(); }>,
                     setScrollCallback<false>);
    members.property("scrollWidth", boxCallback<[](const Box& box) { return std::round(box.scrollWidth()); }>);
    members.property("scrollHeight", boxCallback<[](const Box& box) { return std::round(box.scrollHeight()); }>);
    members.property("clientWidth", boxCallback<[](const Box& box) { return std::round(box.paddingBox().width); }>);
    members.property("clientHeight",
                     boxCallback<[](const Box& box) { return std::round(box.paddingBox().height); }>);
    members.property("clientLeft", boxCallback<[](const Box& box) { return std::round(box.borderEdge(css::kLeft)); }>);
    members.property("clientTop", boxCallback<[](const Box& box) { return std::round(box.borderEdge(css::kTop)); }>);
    members.property("offsetWidth", offsetSizeCallback<true>);
    members.property("offsetHeight", offsetSizeCallback<false>);
    members.property("offsetLeft", offsetCallback<true>);
    members.property("offsetTop", offsetCallback<false>);
    members.property("offsetParent", [](const Args& info) {
        if (dom::Element* element = receiverElement(info)) {
            updateLayout(*element);
            info.GetReturnValue().Set(wrapNode(info.GetIsolate(), offsetParentOf(*element)));
        }
    });
    members.method("getBoundingClientRect", getBoundingClientRectCallback);
    members.method("getClientRects", getClientRectsCallback);
    members.method("scrollTo", scrollToCallback);
    members.method("scroll", scrollToCallback);
    members.method("scrollBy", scrollByCallback);
    members.method("scrollIntoView", scrollIntoViewCallback);
}

} // namespace xgu::js
