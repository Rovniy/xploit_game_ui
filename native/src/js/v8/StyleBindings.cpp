// classList, style, dataset and the result of getComputedStyle.

#include "js/v8/BindingSupport.h"

#include "css/StyleSheet.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace xgu::js {
namespace {

const Atom& styleAttribute() {
    static const Atom atom("style");
    return atom;
}

template <Interface View>
void viewCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    if (element && bindings) {
        info.GetReturnValue().Set(bindings->viewOf(info.GetIsolate()->GetCurrentContext(), *element, View));
    }
}

// The element behind a classList, a style or a dataset whose member is accessed by
// name. Null also when the page has been stopped.
template <typename Result>
dom::Element* viewBehind(const v8::PropertyCallbackInfo<Result>& info) {
    return bindingsOf(info.GetIsolate()) ? DomBindings::unwrapView(info.This()) : nullptr;
}

// --- classList ------------------------------------------------------------------------

// A class name in the arguments. False after throwing what a browser throws.
bool readToken(const Args& info, int index, std::string& token) {
    std::optional<std::string> given = textArgument(info, index);
    if (!given) {
        return false;
    }
    token = std::move(*given);
    if (token.empty()) {
        throwDomError(info.GetIsolate(), "SyntaxError", "a class name must not be empty");
        return false;
    }
    if (token.find_first_of(" \t\r\n\f") != std::string::npos) {
        throwDomError(info.GetIsolate(), "InvalidCharacterError",
                      "'" + token + "' contains white space; pass class names one by one");
        return false;
    }
    return true;
}

void setClasses(dom::Element& element, const std::vector<Atom>& classes) {
    std::string value;
    for (const Atom& name : classes) {
        value += value.empty() ? "" : " ";
        value += name.view();
    }
    element.setClassName(value);
}

// Writes the class attribute once for any number of names, and not at all when
// they change nothing.
void changeClasses(const Args& info, bool add) {
    dom::Element* element = receiverView(info);
    if (!element) {
        return;
    }
    // All of them first: reading one may run script that changes the list.
    std::vector<std::string> names(static_cast<size_t>(info.Length()));
    for (int i = 0; i < info.Length(); ++i) {
        if (!readToken(info, i, names[static_cast<size_t>(i)])) {
            return;
        }
    }
    std::vector<Atom> classes = element->classList();
    const size_t before = classes.size();
    for (const std::string& token : names) {
        const std::optional<Atom> name = add ? Atom(token) : Atom::find(token);
        if (!name) {
            continue; // no element has it
        }
        const auto existing = std::find(classes.begin(), classes.end(), *name);
        if (add && existing == classes.end()) {
            classes.push_back(*name);
        } else if (!add && existing != classes.end()) {
            classes.erase(existing);
        }
    }
    if (classes.size() == before) {
        return;
    }
    setClasses(*element, classes);
}

bool hasClass(const dom::Element& element, std::string_view name) {
    const std::optional<Atom> known = Atom::find(name);
    return known && element.hasClass(*known);
}

void toggleClassCallback(const Args& info) {
    dom::Element* element = receiverView(info);
    std::string name;
    if (!element || !readToken(info, 0, name)) {
        return;
    }
    const bool has = hasClass(*element, name);
    const bool on = info[1]->IsUndefined() ? !has : info[1]->BooleanValue(info.GetIsolate());
    if (on && !has) {
        element->addClass(name);
    } else if (!on && has) {
        element->removeClass(name);
    }
    info.GetReturnValue().Set(on);
}

void replaceClassCallback(const Args& info) {
    dom::Element* element = receiverView(info);
    std::string from;
    std::string to;
    if (!element || !readToken(info, 0, from) || !readToken(info, 1, to)) {
        return;
    }
    const bool found = hasClass(*element, from);
    if (found) {
        // The new name comes where the first of the two was.
        std::vector<Atom> classes = element->classList();
        const Atom oldName(from);
        const Atom newName(to);
        const auto isEither = [&](const Atom& name) { return name == oldName || name == newName; };
        const auto place = std::find_if(classes.begin(), classes.end(), isEither);
        *place = newName;
        classes.erase(std::remove_if(place + 1, classes.end(), isEither), classes.end());
        setClasses(*element, classes);
    }
    info.GetReturnValue().Set(found);
}

v8::Local<v8::Array> classArray(v8::Isolate* isolate, const dom::Element& element) {
    std::vector<v8::Local<v8::Value>> names;
    for (const Atom& name : element.classList()) {
        names.push_back(toV8(isolate, name.view()));
    }
    return v8::Array::New(isolate, names.data(), names.size());
}

// forEach and the iterator are those of an array with the names.
void callOnClassArray(const Args& info, v8::Local<v8::Name> method) {
    const dom::Element* element = receiverView(info);
    if (!element) {
        return;
    }
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    v8::Local<v8::Array> names = classArray(info.GetIsolate(), *element);
    v8::Local<v8::Value> function;
    if (!names->Get(context, method).ToLocal(&function) || !function->IsFunction()) {
        return;
    }
    v8::Local<v8::Value> argument = info[0];
    v8::Local<v8::Value> result;
    if (function.As<v8::Function>()->Call(context, names, 1, &argument).ToLocal(&result)) {
        info.GetReturnValue().Set(result);
    }
}

void classItemCallback(const Args& info) {
    const dom::Element* element = receiverView(info);
    if (!element) {
        return;
    }
    const uint32_t index = info[0]->Uint32Value(info.GetIsolate()->GetCurrentContext()).FromMaybe(0);
    if (index < element->classList().size()) {
        info.GetReturnValue().Set(toV8(info.GetIsolate(), element->classList()[index].view()));
    } else {
        info.GetReturnValue().SetNull();
    }
}

v8::Intercepted classIndexedGetter(uint32_t index, const v8::PropertyCallbackInfo<v8::Value>& info) {
    const dom::Element* element = viewBehind(info);
    if (!element || index >= element->classList().size()) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(toV8(info.GetIsolate(), element->classList()[index].view()));
    return v8::Intercepted::kYes;
}

void defineTokenList(const Members& members) {
    const auto getValue = [](const Args& info) {
        if (const dom::Element* element = receiverView(info)) {
            info.GetReturnValue().Set(toV8(info.GetIsolate(), element->className()));
        }
    };
    members.property("value", getValue, [](const Args& info) {
        dom::Element* element = receiverView(info);
        if (const std::optional<std::string> text = element ? textArgument(info, 0) : std::nullopt) {
            element->setClassName(*text);
        }
    });
    members.method("toString", getValue);
    members.property("length", [](const Args& info) {
        if (const dom::Element* element = receiverView(info)) {
            info.GetReturnValue().Set(static_cast<uint32_t>(element->classList().size()));
        }
    });
    members.method("add", [](const Args& info) { changeClasses(info, true); });
    members.method("remove", [](const Args& info) { changeClasses(info, false); });
    members.method("toggle", guarded<toggleClassCallback>);
    members.method("replace", guarded<replaceClassCallback>);
    members.method("contains", [](const Args& info) {
        const dom::Element* element = receiverView(info);
        if (const std::optional<std::string> name = element ? textArgument(info, 0) : std::nullopt) {
            info.GetReturnValue().Set(hasClass(*element, *name));
        }
    });
    members.method("item", guarded<classItemCallback>);
    members.method("forEach", [](const Args& info) { callOnClassArray(info, toV8(info.GetIsolate(), "forEach")); });
    members.iterator([](const Args& info) { callOnClassArray(info, v8::Symbol::GetIterator(info.GetIsolate())); });
}

// --- style ------------------------------------------------------------------------------

// "backgroundColor" -> "background-color", "webkitFilter" -> "-webkit-filter". A name
// that is already in the CSS form passes through, and so does a custom property,
// whose case matters.
std::string toCssName(std::string name) {
    if (name.starts_with("--")) {
        return name;
    }
    std::string result = name.starts_with("webkit") ? "-" : "";
    result.reserve(name.size() + 4);
    for (const char c : name) {
        if (c >= 'A' && c <= 'Z') {
            result.push_back('-');
            result.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            result.push_back(c);
        }
    }
    return result;
}

bool sameValue(const css::CssValue& a, const css::CssValue& b) {
    return a.type == b.type && a.keyword == b.keyword && a.length == b.length && a.color == b.color &&
           a.text == b.text && std::equal(a.items.begin(), a.items.end(), b.items.begin(), b.items.end(), sameValue);
}

bool sameDeclaration(const css::Declaration& a, const css::Declaration& b) {
    return a.property == b.property && a.name == b.name && a.important == b.important && sameValue(a.value, b.value);
}

// Gives the element the declarations, unless they are the ones it has: a script
// that sets the same value in every frame must not cost a restyle.
void replaceStyle(dom::Element& element, css::DeclarationBlock updated) {
    const css::DeclarationBlock* current = element.inlineStyle();
    if (current ? std::equal(current->begin(), current->end(), updated.begin(), updated.end(), sameDeclaration)
                : updated.empty()) {
        return;
    }
    element.ensureInlineStyle() = std::move(updated);
    element.syncInlineStyleAttribute();
}

void warnAbout(v8::Isolate* isolate, const std::vector<std::string>& warnings) {
    if (DomBindings* bindings = bindingsOf(isolate)) {
        for (const std::string& warning : warnings) {
            bindings->warnOnce("element.style: " + warning);
        }
    }
}

void writeStyle(v8::Isolate* isolate, dom::Element& element, const std::string& name, const std::string& value) {
    css::DeclarationBlock block = element.inlineStyle() ? *element.inlineStyle() : css::DeclarationBlock();
    if (value.find_first_not_of(" \t\r\n\f") == std::string::npos) {
        css::removeDeclaration(block, name);
    } else {
        std::vector<std::string> warnings;
        if (!css::setDeclaration(block, name, value, &warnings)) {
            warnAbout(isolate, warnings);
            return;
        }
    }
    replaceStyle(element, std::move(block));
}

void writeStyleText(v8::Isolate* isolate, dom::Element& element, const std::string& text) {
    std::vector<std::string> warnings;
    css::DeclarationBlock block = css::parseDeclarationBlock(text, &warnings);
    warnAbout(isolate, warnings);
    replaceStyle(element, std::move(block));
}

std::string readStyle(const dom::Element& element, const std::string& name) {
    const css::DeclarationBlock* block = element.inlineStyle();
    return block ? css::declarationText(*block, name) : std::string();
}

void setPropertyCallback(const Args& info) {
    dom::Element* element = receiverView(info);
    if (!element || info.Length() < 2) {
        return;
    }
    // Values are text, and null clears a property like an empty string does.
    const std::optional<std::string> name = textArgument(info, 0);
    std::optional<std::string> value = name ? textOrNothing(info.GetIsolate(), info[1]) : std::nullopt;
    const std::optional<std::string> priority =
        !value ? std::nullopt : info[2]->IsNullOrUndefined() ? std::string() : textArgument(info, 2);
    if (!priority) {
        return;
    }
    if (!value->empty() && *priority == "important") {
        *value += " !important";
    }
    writeStyle(info.GetIsolate(), *element, toCssName(*name), *value);
}

// For setters of the style as a whole.
void setStyleText(const Args& info, dom::Element* element) {
    if (const std::optional<std::string> text = element ? textOrNothing(info.GetIsolate(), info[0]) : std::nullopt) {
        writeStyleText(info.GetIsolate(), *element, *text);
    }
}

void getPropertyPriorityCallback(const Args& info) {
    const dom::Element* element = receiverView(info);
    const std::optional<std::string> given = element ? textArgument(info, 0) : std::nullopt;
    if (!given) {
        return;
    }
    const std::string name = toCssName(*given);
    bool important = false;
    if (const css::DeclarationBlock* block = element->inlineStyle()) {
        for (const css::Declaration& declaration : *block) {
            const bool about = declaration.property == css::PropertyId::Custom
                                   ? declaration.name.view() == name
                                   : css::propertyName(declaration.property) == name;
            important = about ? declaration.important : important;
        }
    }
    info.GetReturnValue().Set(toV8(info.GetIsolate(), important ? "important" : ""));
}

void defineStyleDeclaration(const Members& members) {
    members.property(
        "cssText",
        [](const Args& info) {
            if (const dom::Element* element = receiverView(info)) {
                info.GetReturnValue().Set(toV8(info.GetIsolate(), element->getAttributeOrEmpty(styleAttribute())));
            }
        },
        [](const Args& info) { setStyleText(info, receiverView(info)); });
    members.property("length", [](const Args& info) {
        if (const dom::Element* element = receiverView(info)) {
            const css::DeclarationBlock* block = element->inlineStyle();
            info.GetReturnValue().Set(block ? static_cast<uint32_t>(block->size()) : 0u);
        }
    });
    members.method("getPropertyValue", [](const Args& info) {
        const dom::Element* element = receiverView(info);
        if (const std::optional<std::string> name = element ? textArgument(info, 0) : std::nullopt) {
            info.GetReturnValue().Set(toV8(info.GetIsolate(), readStyle(*element, toCssName(*name))));
        }
    });
    members.method("getPropertyPriority", guarded<getPropertyPriorityCallback>);
    members.method("setProperty", guarded<setPropertyCallback>);
    members.method("removeProperty", [](const Args& info) {
        dom::Element* element = receiverView(info);
        if (const std::optional<std::string> given = element ? textArgument(info, 0) : std::nullopt) {
            const std::string name = toCssName(*given);
            const std::string previous = readStyle(*element, name);
            writeStyle(info.GetIsolate(), *element, name, {});
            info.GetReturnValue().Set(toV8(info.GetIsolate(), previous));
        }
    });
}

// style.width goes through these. kNo leaves the name to the object itself, which
// is where setProperty and cssText are found.
v8::Intercepted styleGetter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Value>& info) {
    const dom::Element* element = viewBehind(info);
    const std::string property = toCssName(toUtf8(info.GetIsolate(), name));
    if (!element || !css::isPropertyName(property)) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(toV8(info.GetIsolate(), readStyle(*element, property)));
    return v8::Intercepted::kYes;
}

v8::Intercepted styleSetter(v8::Local<v8::Name> name, v8::Local<v8::Value> value,
                            const v8::PropertyCallbackInfo<void>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    dom::Element* element = viewBehind(info);
    const std::string property = toCssName(toUtf8(isolate, name));
    if (!element) {
        return v8::Intercepted::kNo;
    }
    if (!css::isPropertyName(property)) {
        if (DomBindings* bindings = bindingsOf(isolate)) {
            bindings->warnOnce("element.style: unsupported property ignored: " + property);
        }
        return v8::Intercepted::kNo;
    }
    if (const std::optional<std::string> text = textOrNothing(isolate, value)) {
        writeStyle(isolate, *element, property, *text);
    }
    return v8::Intercepted::kYes;
}

// --- getComputedStyle ---------------------------------------------------------------------

std::string readComputed(dom::Element& element, const std::string& name) {
    // A ::before or ::after has no document of its own.
    dom::Element* owner = element.isPseudoElement() ? element.pseudoHost() : &element;
    if (!owner || !owner->document()) {
        return {};
    }
    owner->document()->updateLayout();
    return computedStyleText(element, name);
}

v8::Intercepted computedGetter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Value>& info) {
    dom::Element* element = viewBehind(info);
    const std::string property = toCssName(toUtf8(info.GetIsolate(), name));
    if (!element || !css::isPropertyName(property)) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(toV8(info.GetIsolate(), readComputed(*element, property)));
    return v8::Intercepted::kYes;
}

// --- dataset --------------------------------------------------------------------------------

// "itemId" -> "data-item-id".
std::string dataAttribute(v8::Isolate* isolate, v8::Local<v8::Name> name) {
    return "data-" + toCssName(toUtf8(isolate, name));
}

// The same for reading: none when no attribute of any element has the name.
std::optional<Atom> knownDataAttribute(v8::Isolate* isolate, v8::Local<v8::Name> name) {
    return Atom::find(dataAttribute(isolate, name));
}

v8::Intercepted datasetGetter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Value>& info) {
    const dom::Element* element = viewBehind(info);
    const std::optional<Atom> attribute = element ? knownDataAttribute(info.GetIsolate(), name) : std::nullopt;
    const std::string* value = attribute ? element->getAttribute(*attribute) : nullptr;
    if (!value) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(toV8(info.GetIsolate(), *value));
    return v8::Intercepted::kYes;
}

v8::Intercepted datasetSetter(v8::Local<v8::Name> name, v8::Local<v8::Value> value,
                              const v8::PropertyCallbackInfo<void>& info) {
    dom::Element* element = viewBehind(info);
    if (!element) {
        return v8::Intercepted::kNo;
    }
    if (const std::optional<std::string> text = textOf(info.GetIsolate(), value)) {
        element->setAttribute(Atom(dataAttribute(info.GetIsolate(), name)), *text);
    }
    return v8::Intercepted::kYes;
}

v8::Intercepted datasetQuery(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Integer>& info) {
    const dom::Element* element = viewBehind(info);
    const std::optional<Atom> attribute = element ? knownDataAttribute(info.GetIsolate(), name) : std::nullopt;
    if (!attribute || !element->hasAttribute(*attribute)) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(static_cast<int32_t>(v8::None));
    return v8::Intercepted::kYes;
}

v8::Intercepted datasetDeleter(v8::Local<v8::Name> name, const v8::PropertyCallbackInfo<v8::Boolean>& info) {
    dom::Element* element = viewBehind(info);
    const std::optional<Atom> attribute = element ? knownDataAttribute(info.GetIsolate(), name) : std::nullopt;
    if (!attribute || !element->removeAttribute(*attribute)) {
        return v8::Intercepted::kNo;
    }
    info.GetReturnValue().Set(true);
    return v8::Intercepted::kYes;
}

void datasetEnumerator(const v8::PropertyCallbackInfo<v8::Array>& info) {
    std::vector<v8::Local<v8::Value>> names;
    if (const dom::Element* element = DomBindings::unwrapView(info.This())) {
        constexpr std::string_view kPrefix = "data-";
        for (const dom::Attribute& attribute : element->attributes()) {
            const std::string_view name = attribute.name.view();
            if (!name.starts_with(kPrefix)) {
                continue;
            }
            std::string key;
            for (size_t i = kPrefix.size(); i < name.size(); ++i) {
                const bool joins = name[i] == '-' && i + 1 < name.size() && name[i + 1] >= 'a' && name[i + 1] <= 'z';
                key.push_back(joins ? static_cast<char>(name[++i] - 'a' + 'A') : name[i]);
            }
            names.push_back(toV8(info.GetIsolate(), key));
        }
    }
    info.GetReturnValue().Set(v8::Array::New(info.GetIsolate(), names.data(), names.size()));
}

} // namespace

void defineStyleMembers(Interface interface, const Members& members) {
    switch (interface) {
    case Interface::Element:
        members.property("classList", guarded<viewCallback<Interface::TokenList>>, [](const Args& info) {
            dom::Element* element = receiverElement(info);
            if (const std::optional<std::string> text = element ? textArgument(info, 0) : std::nullopt) {
                element->setClassName(*text);
            }
        });
        members.property("style", guarded<viewCallback<Interface::StyleDeclaration>>,
                         [](const Args& info) { setStyleText(info, receiverElement(info)); });
        members.property("dataset", guarded<viewCallback<Interface::StringMap>>);
        break;
    case Interface::TokenList:
        defineTokenList(members);
        break;
    case Interface::StyleDeclaration:
        defineStyleDeclaration(members);
        break;
    case Interface::ComputedStyle:
        members.method("getPropertyValue", [](const Args& info) {
            dom::Element* element = receiverView(info);
            if (const std::optional<std::string> name = element ? textArgument(info, 0) : std::nullopt) {
                info.GetReturnValue().Set(toV8(info.GetIsolate(), readComputed(*element, toCssName(*name))));
            }
        });
        break;
    default:
        break;
    }
}

void installNamedHandlers(Interface interface, v8::Local<v8::ObjectTemplate> instance) {
    constexpr auto kOnlyUnknownNames = static_cast<v8::PropertyHandlerFlags>(
        static_cast<int>(v8::PropertyHandlerFlags::kNonMasking) |
        static_cast<int>(v8::PropertyHandlerFlags::kOnlyInterceptStrings));
    switch (interface) {
    case Interface::TokenList:
        instance->SetHandler(v8::IndexedPropertyHandlerConfiguration(guarded<classIndexedGetter>));
        break;
    case Interface::StyleDeclaration:
        instance->SetHandler(v8::NamedPropertyHandlerConfiguration(guarded<styleGetter>, guarded<styleSetter>, nullptr,
                                                                   nullptr, nullptr, v8::Local<v8::Value>(),
                                                                   kOnlyUnknownNames));
        break;
    case Interface::ComputedStyle:
        instance->SetHandler(v8::NamedPropertyHandlerConfiguration(guarded<computedGetter>, nullptr, nullptr, nullptr,
                                                                   nullptr, v8::Local<v8::Value>(),
                                                                   kOnlyUnknownNames));
        break;
    case Interface::StringMap:
        instance->SetHandler(v8::NamedPropertyHandlerConfiguration(
            guarded<datasetGetter>, guarded<datasetSetter>, guarded<datasetQuery>, guarded<datasetDeleter>,
            guarded<datasetEnumerator>, v8::Local<v8::Value>(), v8::PropertyHandlerFlags::kOnlyInterceptStrings));
        break;
    default:
        break;
    }
}

} // namespace xgu::js
