// Properties that mirror an attribute, form controls and the focus.

#include "js/v8/BindingSupport.h"

#include "core/HostTexture.h"
#include "dom/Document.h"
#include "dom/FocusController.h"
#include "js/v8/DomBindings.h"
#include "js/v8/V8Runtime.h"
#include "dom/FormControls.h"
#include "dom/TextControl.h"
#include "input/ElementGeometry.h"
#include "layout/LayoutBox.h"
#include "paint/ImageCache.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>

namespace xgu::js {
namespace {

// Url reads as an absolute URL, as in a browser: img.src is "file:///UI/a.png"
// for src="a.png" in UI/index.html.
enum class Kind : uint8_t { Text, Flag, Number, Url };

// element.title and the like: the property is the attribute under another name.
struct Reflected {
    const char* property;
    const char* attribute;
    Kind kind = Kind::Text;
    const char* missing = ""; // the value without the attribute
};

constexpr Reflected kElement[] = {{"id", "id"}};
constexpr Reflected kHtmlElement[] = {
    {"title", "title"}, {"hidden", "hidden", Kind::Flag}, {"lang", "lang"}, {"dir", "dir"}};
constexpr Reflected kInput[] = {{"type", "type", Kind::Text, "text"},
                                {"name", "name"},
                                {"placeholder", "placeholder"},
                                {"disabled", "disabled", Kind::Flag},
                                {"readOnly", "readonly", Kind::Flag},
                                {"required", "required", Kind::Flag},
                                {"defaultChecked", "checked", Kind::Flag},
                                {"defaultValue", "value"},
                                {"maxLength", "maxlength", Kind::Number, "-1"}};
constexpr Reflected kTextArea[] = {{"name", "name"},
                                   {"placeholder", "placeholder"},
                                   {"disabled", "disabled", Kind::Flag},
                                   {"readOnly", "readonly", Kind::Flag},
                                   {"required", "required", Kind::Flag},
                                   {"maxLength", "maxlength", Kind::Number, "-1"}};
constexpr Reflected kButton[] = {{"type", "type", Kind::Text, "submit"},
                                 {"name", "name"},
                                 {"value", "value"},
                                 {"disabled", "disabled", Kind::Flag}};
constexpr Reflected kImage[] = {{"src", "src", Kind::Url}, {"alt", "alt"}};
constexpr Reflected kAnchor[] = {{"href", "href", Kind::Url}, {"target", "target"}};
constexpr Reflected kLabel[] = {{"htmlFor", "for"}};
constexpr Reflected kLink[] = {{"href", "href", Kind::Url},
                               {"rel", "rel"},
                               {"type", "type"},
                               {"media", "media"},
                               {"disabled", "disabled", Kind::Flag}};
constexpr Reflected kStyle[] = {
    {"type", "type"}, {"media", "media"}, {"disabled", "disabled", Kind::Flag}};
constexpr Reflected kScript[] = {{"src", "src", Kind::Url},
                                 {"type", "type"},
                                 {"async", "async", Kind::Flag},
                                 {"defer", "defer", Kind::Flag}};

const Reflected& reflectedOf(const Args& info) {
    return *static_cast<const Reflected*>(info.Data().As<v8::External>()->Value());
}

int32_t toNumber(const std::string* text, const char* missing) {
    const std::string_view value = text ? std::string_view(*text) : std::string_view(missing);
    int32_t number = 0;
    if (std::from_chars(value.data(), value.data() + value.size(), number).ec != std::errc()) {
        std::from_chars(missing, missing + std::char_traits<char>::length(missing), number);
    }
    return number;
}

void getReflected(const Args& info) {
    const dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    const Reflected& reflected = reflectedOf(info);
    const std::string* value = element->getAttribute(Atom(reflected.attribute));
    switch (reflected.kind) {
    case Kind::Text:
        info.GetReturnValue().Set(toV8(info.GetIsolate(), value ? std::string_view(*value) : reflected.missing));
        break;
    case Kind::Flag:
        info.GetReturnValue().Set(value != nullptr);
        break;
    case Kind::Number:
        info.GetReturnValue().Set(toNumber(value, reflected.missing));
        break;
    case Kind::Url: {
        if (!value) {
            info.GetReturnValue().Set(toV8(info.GetIsolate(), ""));
            break;
        }
        // A copy: the URL is resolved by a script, and a page that has changed a
        // built-in prototype gets to run in it.
        const std::string reference = *value;
        V8Runtime* runtime = V8Runtime::fromIsolate(info.GetIsolate());
        const std::optional<std::string> url =
            runtime ? runtime->resolveUrl(info.GetIsolate()->GetCurrentContext(), reference) : std::nullopt;
        info.GetReturnValue().Set(toV8(info.GetIsolate(), url ? *url : reference));
        break;
    }
    }
}

void setReflected(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    const Reflected& reflected = reflectedOf(info);
    const Atom attribute(reflected.attribute);
    if (reflected.kind != Kind::Flag) {
        if (const std::optional<std::string> text = textArgument(info, 0)) {
            element->setAttribute(attribute, *text);
        }
    } else if (!info[0]->BooleanValue(info.GetIsolate())) {
        element->removeAttribute(attribute);
    } else if (!element->hasAttribute(attribute)) {
        element->setAttribute(attribute, "");
    }
}

template <size_t Count>
void reflect(const Members& members, const Reflected (&table)[Count]) {
    for (const Reflected& reflected : table) {
        members.property(reflected.property, guarded<getReflected>, guarded<setReflected>,
                         v8::External::New(members.isolate(), const_cast<Reflected*>(&reflected)));
    }
}

// --- text controls -----------------------------------------------------------------------

dom::TextControl* receiverControl(const Args& info) {
    dom::Element* element = receiverElement(info);
    return element && element->isTextControl() ? &element->ensureTextControl() : nullptr;
}

void valueCallback(const Args& info) {
    const dom::TextControl* control = receiverControl(info);
    if (!control) {
        return;
    }
    const dom::Element& element = *receiverElement(info);
    static const Atom valueAttribute("value");
    const bool isSwitch = dom::isCheckable(element) && !element.hasAttribute(valueAttribute);
    info.GetReturnValue().Set(toV8(info.GetIsolate(), isSwitch ? "on" : control->value()));
}

void setValueCallback(const Args& info) {
    dom::TextControl* control = receiverControl(info);
    const std::optional<std::string> value = control ? textOrNothing(info.GetIsolate(), info[0]) : std::nullopt;
    if (!value) {
        return;
    }
    dom::Element& element = *receiverElement(info);
    if (!control->acceptsText()) {
        element.setAttribute(Atom("value"), *value); // what a button shows, or a checkbox stands for
    } else if (control->setValue(*value)) {
        element.markDirty(dom::kDirtyText | dom::kDirtyPaintSelf);
    }
}

// Offsets count UTF-16 units, as everything about strings does in JavaScript.
// They are unsigned, so -1 is far behind the end. Nothing when the conversion threw:
// the selection has to stay as it was then.
std::optional<size_t> offsetArgument(const Args& info, int index) {
    uint32_t offset = 0;
    if (!info[index]->Uint32Value(info.GetIsolate()->GetCurrentContext()).To(&offset)) {
        return std::nullopt;
    }
    return offset;
}

void select(const Args& info, dom::TextControl& control, size_t start, size_t end) {
    control.setSelection(std::min(start, end), end);
    receiverElement(info)->markDirty(dom::kDirtyPaintSelf);
}

void defineTextControl(const Members& members) {
    members.property("value", guarded<valueCallback>, guarded<setValueCallback>);
    members.property(
        "selectionStart",
        [](const Args& info) {
            if (const dom::TextControl* control = receiverControl(info)) {
                info.GetReturnValue().Set(static_cast<uint32_t>(control->selectionStart()));
            }
        },
        [](const Args& info) {
            if (dom::TextControl* control = receiverControl(info)) {
                if (const std::optional<size_t> start = offsetArgument(info, 0)) {
                    select(info, *control, *start, std::max(*start, control->selectionEnd()));
                }
            }
        });
    members.property(
        "selectionEnd",
        [](const Args& info) {
            if (const dom::TextControl* control = receiverControl(info)) {
                info.GetReturnValue().Set(static_cast<uint32_t>(control->selectionEnd()));
            }
        },
        [](const Args& info) {
            if (dom::TextControl* control = receiverControl(info)) {
                if (const std::optional<size_t> end = offsetArgument(info, 0)) {
                    select(info, *control, control->selectionStart(), *end);
                }
            }
        });
    members.method("setSelectionRange", [](const Args& info) {
        if (dom::TextControl* control = receiverControl(info)) {
            const std::optional<size_t> start = offsetArgument(info, 0);
            const std::optional<size_t> end = start ? offsetArgument(info, 1) : std::nullopt;
            if (end) {
                select(info, *control, *start, *end);
            }
        }
    });
    members.method("select", [](const Args& info) {
        if (dom::TextControl* control = receiverControl(info)) {
            control->selectAll();
            receiverElement(info)->markDirty(dom::kDirtyPaintSelf);
        }
    });
}

// --- focus ---------------------------------------------------------------------------------

dom::FocusController* focusControllerOf(const dom::Element& element) {
    return element.document() ? element.document()->focusController() : nullptr;
}

void focusCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    dom::FocusController* controller = element ? focusControllerOf(*element) : nullptr;
    if (!controller || !element->isConnected()) {
        return;
    }
    v8::Local<v8::Value> value;
    const bool stay = readOption(info.GetIsolate()->GetCurrentContext(), info[0], "preventScroll", value) &&
                      value->BooleanValue(info.GetIsolate());
    RefPtr<dom::Element> keep(element);
    controller->requestFocus(element);
    if (stay || controller->focusedElement() != element) {
        return;
    }
    // A list that is walked through with a gamepad scrolls along.
    element->document()->updateLayout();
    for (const RefPtr<dom::Element>& scrolled : input::scrollIntoView(*element, input::ScrollAlignment::Nearest,
                                                                      input::ScrollAlignment::Nearest)) {
        if (DomBindings* bindings = bindingsOf(info.GetIsolate())) {
            bindings->queueScroll(*scrolled);
        }
    }
}

void blurCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    dom::FocusController* controller = element ? focusControllerOf(*element) : nullptr;
    if (controller && controller->focusedElement() == element) {
        controller->requestFocus(nullptr);
    }
}

void clickCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (dom::FocusController* controller = element ? focusControllerOf(*element) : nullptr) {
        controller->click(*element);
    }
}

// Elements that take the focus by themselves report 0, the others -1.
void tabIndexCallback(const Args& info) {
    const dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    const html::HtmlTag tag = element->knownTag();
    const bool focusable = element->isTextControl() || tag == html::HtmlTag::Button ||
                           (tag == html::HtmlTag::A && element->hasAttribute(Atom("href")));
    info.GetReturnValue().Set(toNumber(element->getAttribute(Atom("tabindex")), focusable ? "0" : "-1"));
}

// --- images and labels -------------------------------------------------------------------------

// The size of the picture itself. One that nothing lays out, such as a new
// Image(), is decoded to tell.
template <bool Width>
double naturalSize(dom::Element& element) {
    if (element.document()) {
        element.document()->updateLayout();
    }
    if (const layout::LayoutBox* box = element.layoutBox()) {
        return std::round(Width ? box->intrinsicWidth() : box->intrinsicHeight());
    }
    const paint::ImageSource source = pictureOf(element);
    return !source.image ? 0.0 : Width ? source.image->width() : source.image->height();
}

template <bool Width>
void naturalSizeCallback(const Args& info) {
    if (dom::Element* element = receiverElement(info)) {
        info.GetReturnValue().Set(naturalSize<Width>(*element));
    }
}

// The size it is shown at; assigning sets the attribute.
template <bool Width>
void shownSizeCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    if (element->document()) {
        element->document()->updateLayout();
    }
    const layout::LayoutBox* box = element->layoutBox();
    if (!box) {
        // Not shown: the attribute, or else the size of the picture.
        const std::string* attribute = element->getAttribute(Atom(Width ? "width" : "height"));
        if (attribute || element->knownTag() != html::HtmlTag::Img) {
            info.GetReturnValue().Set(toNumber(attribute, "0"));
        } else {
            info.GetReturnValue().Set(naturalSize<Width>(*element));
        }
        return;
    }
    info.GetReturnValue().Set(
        static_cast<double>(std::round(Width ? box->contentBox().width : box->contentBox().height)));
}

template <bool Width>
void setShownSizeCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (const std::optional<std::string> text = element ? textArgument(info, 0) : std::nullopt) {
        element->setAttribute(Atom(Width ? "width" : "height"), *text);
    }
}

} // namespace

paint::ImageSource pictureOf(const dom::Element& image) {
    static const Atom srcAttribute("src");
    const std::string* src = image.getAttribute(srcAttribute);
    if (!src || src->empty() || !image.document()) {
        return {};
    }
    return paint::findImage(*image.document(), *src);
}

void settleDecode(v8::Isolate* isolate, v8::Local<v8::Promise::Resolver> resolver, bool shown) {
    const v8::Local<v8::Context> context = isolate->GetCurrentContext();
    if (shown) {
        (void)resolver->Resolve(context, v8::Undefined(isolate));
        return;
    }
    v8::Local<v8::Value> error = v8::Exception::Error(toV8(isolate, "The source image cannot be decoded."));
    (void)error.As<v8::Object>()->Set(context, toV8(isolate, "name"), toV8(isolate, "EncodingError"));
    (void)resolver->Reject(context, error);
}

bool pictureLoads(const dom::Element& image) {
    static const Atom srcAttribute("src");
    const std::string* src = image.getAttribute(srcAttribute);
    if (!src || src->empty()) {
        return false;
    }
    // A texture of the game is shown whenever the game sets it.
    return HostTextureNames::nameIn(*src) || pictureOf(image).image;
}

void defineFormMembers(Interface interface, const Members& members) {
    switch (interface) {
    case Interface::Element:
        reflect(members, kElement);
        break;
    case Interface::HTMLElement:
        reflect(members, kHtmlElement);
        members.property("tabIndex", guarded<tabIndexCallback>, [](const Args& info) {
            dom::Element* element = receiverElement(info);
            if (const std::optional<std::string> text = element ? textArgument(info, 0) : std::nullopt) {
                element->setAttribute(Atom("tabindex"), *text);
            }
        });
        members.method("focus", guarded<focusCallback>);
        members.method("blur", guarded<blurCallback>);
        members.method("click", guarded<clickCallback>);
        break;
    case Interface::HTMLInputElement:
        reflect(members, kInput);
        defineTextControl(members);
        members.property(
            "checked",
            [](const Args& info) {
                if (const dom::Element* element = receiverElement(info)) {
                    info.GetReturnValue().Set(element->hasAttribute(Atom("checked")));
                }
            },
            [](const Args& info) {
                if (dom::Element* element = receiverElement(info)) {
                    dom::setChecked(*element, info[0]->BooleanValue(info.GetIsolate()));
                }
            });
        break;
    case Interface::HTMLTextAreaElement:
        reflect(members, kTextArea);
        defineTextControl(members);
        members.property("defaultValue",
                         [](const Args& info) {
                             if (const dom::Element* element = receiverElement(info)) {
                                 info.GetReturnValue().Set(toV8(info.GetIsolate(), element->textContent()));
                             }
                         },
                         [](const Args& info) {
                             dom::Element* element = receiverElement(info);
                             if (const std::optional<std::string> text =
                                     element ? textArgument(info, 0) : std::nullopt) {
                                 element->setTextContent(*text);
                             }
                         });
        break;
    case Interface::HTMLButtonElement:
        reflect(members, kButton);
        break;
    case Interface::HTMLImageElement:
        reflect(members, kImage);
        members.property("naturalWidth", guarded<naturalSizeCallback<true>>);
        members.property("naturalHeight", guarded<naturalSizeCallback<false>>);
        members.property("width", guarded<shownSizeCallback<true>>, guarded<setShownSizeCallback<true>>);
        members.property("height", guarded<shownSizeCallback<false>>, guarded<setShownSizeCallback<false>>);
        members.property("complete", [](const Args& info) {
            const dom::Element* element = receiverElement(info);
            DomBindings* bindings = bindingsOf(info.GetIsolate());
            if (element && bindings) {
                info.GetReturnValue().Set(!bindings->imagePending(*element));
            }
        });
        members.method("decode", [](const Args& info) {
            dom::Element* element = receiverElement(info);
            v8::Isolate* isolate = info.GetIsolate();
            v8::Local<v8::Context> context = isolate->GetCurrentContext();
            v8::Local<v8::Promise::Resolver> resolver;
            if (!element || !v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
                return;
            }
            DomBindings* bindings = bindingsOf(isolate);
            if (!bindings || !bindings->settleWhenDecoded(*element, resolver)) {
                settleDecode(isolate, resolver, pictureLoads(*element));
            }
            info.GetReturnValue().Set(resolver->GetPromise());
        });
        break;
    case Interface::HTMLAnchorElement:
        reflect(members, kAnchor);
        break;
    case Interface::HTMLLinkElement:
        reflect(members, kLink);
        break;
    case Interface::HTMLStyleElement:
        reflect(members, kStyle);
        break;
    case Interface::HTMLScriptElement:
        reflect(members, kScript);
        members.property("text",
                         [](const Args& info) {
                             if (const dom::Element* element = receiverElement(info)) {
                                 info.GetReturnValue().Set(toV8(info.GetIsolate(), element->textContent()));
                             }
                         },
                         [](const Args& info) {
                             dom::Element* element = receiverElement(info);
                             if (const std::optional<std::string> text =
                                     element ? textArgument(info, 0) : std::nullopt) {
                                 element->setTextContent(*text);
                             }
                         });
        break;
    case Interface::HTMLLabelElement:
        reflect(members, kLabel);
        members.property("control", [](const Args& info) {
            if (dom::Element* element = receiverElement(info)) {
                info.GetReturnValue().Set(wrapNode(info.GetIsolate(), dom::labelledControl(*element)));
            }
        });
        break;
    default:
        break;
    }
}

} // namespace xgu::js
