// The tree: Node, Element, Document and the rest, without style, geometry and
// form controls.

#include "js/v8/BindingSupport.h"

#include "core/AssetLoader.h"
#include "css/Selector.h"
#include "css/SelectorMatcher.h"
#include "dom/FocusController.h"
#include "html/LexborHtmlParser.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace xgu::js {
namespace {

using Nodes = std::vector<RefPtr<dom::Node>>;

void returnText(const Args& info, std::string_view text) {
    info.GetReturnValue().Set(toV8(info.GetIsolate(), text));
}

void returnNode(const Args& info, dom::Node* node) {
    info.GetReturnValue().Set(wrapNode(info.GetIsolate(), node));
}

void returnList(const Args& info, const std::vector<dom::Node*>& nodes) {
    if (DomBindings* bindings = bindingsOf(info.GetIsolate())) {
        info.GetReturnValue().Set(bindings->listOf(info.GetIsolate()->GetCurrentContext(), nodes));
    }
}

dom::Document* documentOf(const dom::Node& node) {
    return node.isDocument() ? static_cast<dom::Document*>(const_cast<dom::Node*>(&node)) : node.document();
}

// --- selectors --------------------------------------------------------------------

// The selector in the first argument. Null after throwing a SyntaxError, and when
// there are no bindings to ask for a matcher.
const css::SelectorList* selectorArgument(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    DomBindings* bindings = bindingsOf(isolate);
    if (!bindings || info.Length() < 1) {
        throwTypeError(isolate, "a selector is required");
        return nullptr;
    }
    const std::optional<std::string> text = textArgument(info, 0);
    if (!text) {
        return nullptr;
    }
    std::string error;
    const css::SelectorList* list = bindings->selector(*text, error);
    if (!list) {
        throwDomError(isolate, "SyntaxError", "'" + *text + "' is not a valid selector: " + error);
    }
    return list;
}

// The id, when the selector is nothing but "#id".
const Atom* onlyId(const css::SelectorList& list) {
    if (list.selectors.size() != 1 || list.selectors[0].compounds.size() != 1) {
        return nullptr;
    }
    const css::CompoundSelector& compound = list.selectors[0].compounds[0];
    const bool plain = compound.tagName.empty() && !compound.universal && compound.classes.empty() &&
                       compound.attributes.empty() && compound.pseudos.empty();
    return plain && !compound.id.empty() ? &compound.id : nullptr;
}

void querySelectorCallback(const Args& info) {
    dom::Node* root = receiverNode(info);
    const css::SelectorList* list = root ? selectorArgument(info) : nullptr;
    if (!list) {
        return;
    }
    if (const Atom* id = onlyId(*list); id && (root->isConnected() || root->isDocument())) {
        dom::Element* element = documentOf(*root)->getElementById(*id);
        if (!element || (element != root && root->contains(*element))) {
            returnNode(info, element);
            return;
        }
        // Another element outside has the same id; there may be one inside too.
    }
    returnNode(info, bindingsOf(info.GetIsolate())->matcher().queryFirst(*root, *list));
}

void querySelectorAllCallback(const Args& info) {
    dom::Node* root = receiverNode(info);
    if (const css::SelectorList* list = root ? selectorArgument(info) : nullptr) {
        const std::vector<dom::Element*> found = bindingsOf(info.GetIsolate())->matcher().queryAll(*root, *list);
        returnList(info, std::vector<dom::Node*>(found.begin(), found.end()));
    }
}

void matchesCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (const css::SelectorList* list = element ? selectorArgument(info) : nullptr) {
        info.GetReturnValue().Set(bindingsOf(info.GetIsolate())->matcher().matches(*element, *list));
    }
}

void closestCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (const css::SelectorList* list = element ? selectorArgument(info) : nullptr) {
        const css::SelectorMatcher& matcher = bindingsOf(info.GetIsolate())->matcher();
        returnNode(info, element->closest([&](const dom::Element& candidate) {
            return matcher.matches(candidate, *list);
        }));
    }
}

template <typename Predicate>
std::vector<dom::Node*> descendants(dom::Node& root, Predicate predicate) {
    std::vector<dom::Node*> result;
    dom::forEachElement(root, [&](dom::Element& element) {
        if (&element != &root && predicate(element)) {
            result.push_back(&element);
        }
    });
    return result;
}

void getElementsByTagNameCallback(const Args& info) {
    dom::Node* root = receiverNode(info);
    const std::optional<std::string> name = root ? textArgument(info, 0) : std::nullopt;
    if (name) {
        const std::optional<Atom> wanted = Atom::findLowered(*name); // none: the name of nothing
        returnList(info, descendants(*root, [&](const dom::Element& element) {
                       return *name == "*" || element.tagName() == wanted;
                   }));
    }
}

void getElementsByClassNameCallback(const Args& info) {
    dom::Node* root = receiverNode(info);
    const std::optional<std::string> names = root ? textArgument(info, 0) : std::nullopt;
    if (!names) {
        return;
    }
    std::vector<std::optional<Atom>> wanted;
    constexpr const char* kSpaces = " \t\r\n\f";
    for (size_t start = names->find_first_not_of(kSpaces); start != std::string::npos;) {
        const size_t end = std::min(names->find_first_of(kSpaces, start), names->size());
        wanted.push_back(Atom::find(std::string_view(*names).substr(start, end - start)));
        start = names->find_first_not_of(kSpaces, end);
    }
    returnList(info, descendants(*root, [&](const dom::Element& element) {
                   return !wanted.empty() && std::all_of(wanted.begin(), wanted.end(), [&](const std::optional<Atom>& name) {
                       return name && element.hasClass(*name);
                   });
               }));
}

void getElementByIdCallback(const Args& info) {
    dom::Node* root = receiverNode(info);
    const std::optional<std::string> text = root ? textArgument(info, 0) : std::nullopt;
    if (!text) {
        return;
    }
    const std::optional<Atom> id = Atom::find(*text);
    if (!id || id->empty()) {
        returnNode(info, nullptr);
        return;
    }
    if (root->isDocument()) {
        returnNode(info, static_cast<dom::Document*>(root)->getElementById(*id));
        return;
    }
    const std::vector<dom::Node*> found =
        descendants(*root, [&](const dom::Element& element) { return element.id() == *id; });
    returnNode(info, found.empty() ? nullptr : found.front());
}

// --- changing the tree --------------------------------------------------------------

// A fragment stands for its children.
void addTo(Nodes& nodes, dom::Node& node) {
    if (node.nodeType() != dom::NodeType::DocumentFragment) {
        nodes.emplace_back(&node);
        return;
    }
    for (size_t i = 0; i < node.childCount(); ++i) {
        nodes.emplace_back(node.childAt(i));
    }
}

// The arguments of append() and its relatives: nodes, and text for anything else.
// Nothing when converting one throws.
std::optional<Nodes> nodeArguments(const Args& info, const dom::Node& near) {
    Nodes nodes;
    dom::Document* document = documentOf(near);
    for (int i = 0; document && i < info.Length(); ++i) {
        if (dom::Node* node = DomBindings::unwrap(info[i])) {
            addTo(nodes, *node);
        } else if (const std::optional<std::string> text = textArgument(info, i)) {
            nodes.emplace_back(document->createTextNode(*text));
        } else {
            return std::nullopt;
        }
    }
    return nodes;
}

bool holds(const Nodes& nodes, const dom::Node* node) {
    return std::any_of(nodes.begin(), nodes.end(),
                       [node](const RefPtr<dom::Node>& candidate) { return candidate.get() == node; });
}

bool canInsert(v8::Isolate* isolate, const dom::Node& parent, const Nodes& nodes) {
    const bool allowed = parent.isContainer() && std::none_of(nodes.begin(), nodes.end(), [&](const auto& node) {
        return node->isDocument() || node->contains(parent) || (parent.isDocument() && node->isText());
    });
    if (!allowed) {
        throwDomError(isolate, "HierarchyRequestError", "the node cannot be inserted here");
        return false;
    }
    if (!std::all_of(nodes.begin(), nodes.end(), [&](const auto& node) { return parent.hasRoomFor(*node); })) {
        throwDomError(isolate, "HierarchyRequestError",
                      "nodes cannot be nested more than " + std::to_string(dom::Node::kMaxDepth) + " deep");
        return false;
    }
    return true;
}

// Moves the nodes into `parent`, in front of `reference` or to the end. Throws and
// returns false when the tree does not allow it, before anything has moved.
bool insertNodes(v8::Isolate* isolate, dom::Node& parent, const Nodes& nodes, dom::Node* reference) {
    if (!canInsert(isolate, parent, nodes)) {
        return false;
    }
    while (reference && holds(nodes, reference)) {
        reference = reference->nextSibling();
    }
    RefPtr<dom::Node> keepParent(&parent);
    RefPtr<dom::Node> keepReference(reference);
    for (const RefPtr<dom::Node>& node : nodes) {
        parent.insertBefore(*node, reference);
    }
    return true;
}

dom::Node* nodeArgument(const Args& info, int index, const char* message) {
    dom::Node* node = info.Length() > index ? DomBindings::unwrap(info[index]) : nullptr;
    if (!node) {
        throwTypeError(info.GetIsolate(), message);
    }
    return node;
}

void appendChildCallback(const Args& info) {
    dom::Node* parent = receiverNode(info);
    dom::Node* child = parent ? nodeArgument(info, 0, "appendChild expects a node") : nullptr;
    if (!child) {
        return;
    }
    Nodes nodes;
    addTo(nodes, *child);
    if (insertNodes(info.GetIsolate(), *parent, nodes, nullptr)) {
        info.GetReturnValue().Set(info[0]);
    }
}

void insertBeforeCallback(const Args& info) {
    dom::Node* parent = receiverNode(info);
    dom::Node* child = parent ? nodeArgument(info, 0, "insertBefore expects a node") : nullptr;
    if (!child) {
        return;
    }
    dom::Node* reference = nullptr;
    if (!info[1]->IsNullOrUndefined()) {
        reference = nodeArgument(info, 1, "insertBefore expects a node or null as its second argument");
        if (!reference) {
            return;
        }
        if (reference->parentNode() != parent) {
            throwDomError(info.GetIsolate(), "NotFoundError",
                          "the node to insert before is not a child of this node");
            return;
        }
    }
    Nodes nodes;
    addTo(nodes, *child);
    if (insertNodes(info.GetIsolate(), *parent, nodes, reference)) {
        info.GetReturnValue().Set(info[0]);
    }
}

void removeChildCallback(const Args& info) {
    dom::Node* parent = receiverNode(info);
    dom::Node* child = parent ? nodeArgument(info, 0, "removeChild expects a child of this node") : nullptr;
    if (!child) {
        return;
    }
    if (!parent->removeChild(*child)) {
        throwDomError(info.GetIsolate(), "NotFoundError", "removeChild expects a child of this node");
        return;
    }
    info.GetReturnValue().Set(info[0]);
}

void replaceChildCallback(const Args& info) {
    dom::Node* parent = receiverNode(info);
    dom::Node* child = parent ? nodeArgument(info, 0, "replaceChild expects a node") : nullptr;
    dom::Node* old = child ? nodeArgument(info, 1, "replaceChild expects a child to replace") : nullptr;
    if (!old) {
        return;
    }
    if (old->parentNode() != parent) {
        throwDomError(info.GetIsolate(), "NotFoundError", "the node to replace is not a child of this node");
        return;
    }
    Nodes nodes;
    addTo(nodes, *child);
    if (insertNodes(info.GetIsolate(), *parent, nodes, old)) {
        if (child != old) {
            parent->removeChild(*old);
        }
        info.GetReturnValue().Set(info[1]);
    }
}

void removeCallback(const Args& info) {
    if (dom::Node* node = receiverNode(info)) {
        node->remove();
    }
}

// The page's toString may run while the arguments are read, and move anything. So
// parents and siblings are looked up after that.
void appendCallback(const Args& info) {
    dom::Node* parent = receiverNode(info);
    if (const std::optional<Nodes> nodes = parent ? nodeArguments(info, *parent) : std::nullopt) {
        insertNodes(info.GetIsolate(), *parent, *nodes, nullptr);
    }
}

void prependCallback(const Args& info) {
    dom::Node* parent = receiverNode(info);
    if (const std::optional<Nodes> nodes = parent ? nodeArguments(info, *parent) : std::nullopt) {
        insertNodes(info.GetIsolate(), *parent, *nodes, parent->firstChild());
    }
}

void replaceChildrenCallback(const Args& info) {
    dom::Node* parent = receiverNode(info);
    const std::optional<Nodes> nodes = parent ? nodeArguments(info, *parent) : std::nullopt;
    if (nodes && canInsert(info.GetIsolate(), *parent, *nodes)) {
        parent->removeAllChildren();
        insertNodes(info.GetIsolate(), *parent, *nodes, nullptr);
    }
}

void beforeCallback(const Args& info) {
    dom::Node* node = receiverNode(info);
    const std::optional<Nodes> nodes = node ? nodeArguments(info, *node) : std::nullopt;
    if (nodes && node->parentNode()) {
        insertNodes(info.GetIsolate(), *node->parentNode(), *nodes, node);
    }
}

void afterCallback(const Args& info) {
    dom::Node* node = receiverNode(info);
    const std::optional<Nodes> nodes = node ? nodeArguments(info, *node) : std::nullopt;
    if (nodes && node->parentNode()) {
        insertNodes(info.GetIsolate(), *node->parentNode(), *nodes, node->nextSibling());
    }
}

void replaceWithCallback(const Args& info) {
    dom::Node* node = receiverNode(info);
    const std::optional<Nodes> nodes = node ? nodeArguments(info, *node) : std::nullopt;
    if (nodes && node->parentNode() && insertNodes(info.GetIsolate(), *node->parentNode(), *nodes, node) &&
        !holds(*nodes, node)) {
        node->remove();
    }
}

RefPtr<dom::Node> cloneOf(const dom::Node& node, dom::Document& document, bool deep) {
    RefPtr<dom::Node> clone;
    switch (node.nodeType()) {
    case dom::NodeType::Element: {
        const auto& source = static_cast<const dom::Element&>(node);
        RefPtr<dom::Element> element = document.createElement(source.tagName().view());
        for (const dom::Attribute& attribute : source.attributes()) {
            element->setAttribute(attribute.name, attribute.value);
        }
        if (dom::DocumentFragment* content = deep ? const_cast<dom::Element&>(source).templateContent() : nullptr) {
            for (size_t i = 0; i < content->childCount(); ++i) {
                element->templateContent()->appendChild(*cloneOf(*content->childAt(i), document, true));
            }
        }
        if (source.scriptStarted()) {
            element->setScriptStarted();
        }
        clone = element;
        break;
    }
    case dom::NodeType::Text:
        return document.createTextNode(static_cast<const dom::CharacterData&>(node).data());
    case dom::NodeType::Comment:
        return document.createComment(static_cast<const dom::CharacterData&>(node).data());
    case dom::NodeType::DocumentFragment:
        clone = document.createDocumentFragment();
        break;
    case dom::NodeType::Document:
        return nullptr;
    }
    for (size_t i = 0; deep && clone && i < node.childCount(); ++i) {
        if (RefPtr<dom::Node> child = cloneOf(*node.childAt(i), document, true)) {
            clone->appendChild(*child);
        }
    }
    return clone;
}

void cloneNodeCallback(const Args& info) {
    dom::Node* node = receiverNode(info);
    if (!node) {
        return;
    }
    if (node->isDocument()) {
        throwDomError(info.GetIsolate(), "NotSupportedError", "the document cannot be cloned");
        return;
    }
    const RefPtr<dom::Node> clone =
        cloneOf(*node, *node->document(), info[0]->BooleanValue(info.GetIsolate()));
    returnNode(info, clone.get());
}

// --- markup ------------------------------------------------------------------------

RefPtr<dom::DocumentFragment> parseMarkup(const Args& info, dom::Element& context, std::string_view markup) {
    html::LexborHtmlParser parser;
    RefPtr<dom::DocumentFragment> fragment = parser.parseFragment(markup, context, *context.document());
    if (!fragment) {
        throwDomError(info.GetIsolate(), "SyntaxError", "the markup could not be parsed");
    }
    return fragment;
}

void setInnerHtmlCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    const std::optional<std::string> markup = element ? textOrNothing(info.GetIsolate(), info[0]) : std::nullopt;
    if (markup && !element->setInnerHTML(*markup)) {
        throwDomError(info.GetIsolate(), "SyntaxError", "the markup could not be parsed");
    }
}

void setOuterHtmlCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    const std::optional<std::string> markup = element ? textOrNothing(info.GetIsolate(), info[0]) : std::nullopt;
    dom::Element* parent = markup ? element->parentElement() : nullptr;
    if (!parent) {
        return;
    }
    if (RefPtr<dom::DocumentFragment> fragment = parseMarkup(info, *parent, *markup)) {
        Nodes nodes;
        addTo(nodes, *fragment);
        RefPtr<dom::Element> keep(element);
        if (insertNodes(info.GetIsolate(), *parent, nodes, element)) {
            element->remove();
        }
    }
}

// Where insertAdjacentHTML and its relatives put something.
struct Place {
    dom::Node* parent = nullptr;
    dom::Node* reference = nullptr;
};

bool readPlace(const Args& info, std::string_view name, dom::Element& element, Place& out) {
    const Atom position = Atom::lowered(name);
    if (position.view() == "beforebegin") {
        out = {element.parentNode(), &element};
    } else if (position.view() == "afterbegin") {
        out = {&element, element.firstChild()};
    } else if (position.view() == "beforeend") {
        out = {&element, nullptr};
    } else if (position.view() == "afterend") {
        out = {element.parentNode(), element.nextSibling()};
    } else {
        throwDomError(info.GetIsolate(), "SyntaxError",
                      "'" + position.string() + "' is not beforebegin, afterbegin, beforeend or afterend");
        return false;
    }
    return true;
}

void insertAdjacentHtmlCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    const std::optional<std::string> position = element ? textArgument(info, 0) : std::nullopt;
    const std::optional<std::string> markup = position ? textArgument(info, 1) : std::nullopt;
    Place place;
    if (!markup || !readPlace(info, *position, *element, place)) {
        return;
    }
    if (!place.parent || !place.parent->isElement()) {
        throwDomError(info.GetIsolate(), "NoModificationAllowedError", "the element has no parent element");
        return;
    }
    if (RefPtr<dom::DocumentFragment> fragment =
            parseMarkup(info, static_cast<dom::Element&>(*place.parent), *markup)) {
        Nodes nodes;
        addTo(nodes, *fragment);
        insertNodes(info.GetIsolate(), *place.parent, nodes, place.reference);
    }
}

void insertAdjacentElementCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    const std::optional<std::string> position = element ? textArgument(info, 0) : std::nullopt;
    dom::Node* node =
        position ? nodeArgument(info, 1, "insertAdjacentElement expects an element") : nullptr;
    Place place;
    if (!node || !readPlace(info, *position, *element, place)) {
        return;
    }
    if (place.parent && insertNodes(info.GetIsolate(), *place.parent, Nodes{RefPtr<dom::Node>(node)},
                                    place.reference)) {
        info.GetReturnValue().Set(info[1]);
    } else {
        info.GetReturnValue().SetNull();
    }
}

void insertAdjacentTextCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    const std::optional<std::string> position = element ? textArgument(info, 0) : std::nullopt;
    const std::optional<std::string> text = position ? textArgument(info, 1) : std::nullopt;
    Place place;
    if (text && readPlace(info, *position, *element, place) && place.parent) {
        insertNodes(info.GetIsolate(), *place.parent, Nodes{element->document()->createTextNode(*text)},
                    place.reference);
    }
}

// --- attributes --------------------------------------------------------------------

// Empty when converting it throws.
Atom nameArgument(const Args& info) { return Atom::lowered(textArgument(info, 0).value_or(std::string())); }

// The same for reading: none when no attribute of any element has the name.
std::optional<Atom> knownNameArgument(const Args& info) {
    return Atom::findLowered(textArgument(info, 0).value_or(std::string()));
}

void getAttributeCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    const std::optional<Atom> name = knownNameArgument(info);
    if (const std::string* value = name ? element->getAttribute(*name) : nullptr) {
        returnText(info, *value);
    } else {
        info.GetReturnValue().SetNull();
    }
}

void setAttributeCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    if (info.Length() < 2) {
        throwTypeError(info.GetIsolate(), "setAttribute expects a name and a value");
        return;
    }
    const std::optional<std::string> name = textArgument(info, 0);
    const std::optional<std::string> value = name ? textArgument(info, 1) : std::nullopt;
    if (value && name->empty()) {
        throwDomError(info.GetIsolate(), "InvalidCharacterError", "the name of an attribute must not be empty");
    } else if (value) {
        element->setAttribute(Atom::lowered(*name), *value);
    }
}

void removeAttributeCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (const std::optional<Atom> name = element ? knownNameArgument(info) : std::nullopt) {
        element->removeAttribute(*name);
    }
}

void hasAttributeCallback(const Args& info) {
    if (dom::Element* element = receiverElement(info)) {
        const std::optional<Atom> name = knownNameArgument(info);
        info.GetReturnValue().Set(name && element->hasAttribute(*name));
    }
}

void toggleAttributeCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    const Atom name = element ? nameArgument(info) : Atom();
    if (name.empty()) {
        return;
    }
    const bool on = info[1]->IsUndefined() ? !element->hasAttribute(name) : info[1]->BooleanValue(info.GetIsolate());
    if (!on) {
        element->removeAttribute(name);
    } else if (!element->hasAttribute(name)) {
        element->setAttribute(name, "");
    }
    info.GetReturnValue().Set(on);
}

// A copy of the list, with the two members everybody reads.
void attributesCallback(const Args& info) {
    const dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    v8::Isolate* isolate = info.GetIsolate();
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    std::vector<v8::Local<v8::Value>> list;
    for (const dom::Attribute& attribute : element->attributes()) {
        v8::Local<v8::Object> entry = v8::Object::New(isolate);
        (void)entry->CreateDataProperty(context, toV8(isolate, "name"), toV8(isolate, attribute.name.view()));
        (void)entry->CreateDataProperty(context, toV8(isolate, "value"), toV8(isolate, attribute.value));
        list.push_back(entry);
    }
    info.GetReturnValue().Set(v8::Array::New(isolate, list.data(), list.size()));
}

void getAttributeNamesCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    std::vector<v8::Local<v8::Value>> names;
    for (const dom::Attribute& attribute : element->attributes()) {
        names.push_back(toV8(info.GetIsolate(), attribute.name.view()));
    }
    info.GetReturnValue().Set(v8::Array::New(info.GetIsolate(), names.data(), names.size()));
}

// --- document ----------------------------------------------------------------------

void createElementCallback(const Args& info) {
    dom::Document* document = receiverDocument(info);
    if (!document) {
        return;
    }
    const std::optional<std::string> name = textArgument(info, 0);
    if (!name) {
        return;
    }
    if (info.Length() < 1 || name->empty()) {
        throwTypeError(info.GetIsolate(), "createElement expects a tag name");
        return;
    }
    returnNode(info, document->createElement(*name).get());
}

// Frameworks create everything through this one. There is only HTML here, so the
// namespace does not matter.
void createElementNsCallback(const Args& info) {
    dom::Document* document = receiverDocument(info);
    if (const std::optional<std::string> name = document ? textArgument(info, 1) : std::nullopt) {
        returnNode(info, document->createElement(*name).get());
    }
}

void createTextNodeCallback(const Args& info) {
    dom::Document* document = receiverDocument(info);
    if (const std::optional<std::string> text = document ? textArgument(info, 0) : std::nullopt) {
        returnNode(info, document->createTextNode(*text).get());
    }
}

void createCommentCallback(const Args& info) {
    dom::Document* document = receiverDocument(info);
    if (const std::optional<std::string> text = document ? textArgument(info, 0) : std::nullopt) {
        returnNode(info, document->createComment(*text).get());
    }
}

void createDocumentFragmentCallback(const Args& info) {
    if (dom::Document* document = receiverDocument(info)) {
        returnNode(info, document->createDocumentFragment().get());
    }
}

void setTitleCallback(const Args& info) {
    dom::Document* document = receiverDocument(info);
    const std::optional<std::string> title = document ? textArgument(info, 0) : std::nullopt;
    if (!title) {
        return;
    }
    const std::vector<dom::Element*> existing = document->getElementsByTagName("title");
    if (!existing.empty()) {
        existing.front()->setTextContent(*title);
    } else if (document->head()) {
        RefPtr<dom::Element> element = document->createElement("title");
        element->setTextContent(*title);
        document->head()->appendChild(*element);
    }
}

void readyStateCallback(const Args& info) {
    if (const dom::Document* document = receiverDocument(info)) {
        switch (document->readyState()) {
        case dom::ReadyState::Loading:
            returnText(info, "loading");
            break;
        case dom::ReadyState::Interactive:
            returnText(info, "interactive");
            break;
        case dom::ReadyState::Complete:
            returnText(info, "complete");
            break;
        }
    }
}

void activeElementCallback(const Args& info) {
    if (const dom::Document* document = receiverDocument(info)) {
        const dom::FocusController* controller = document->focusController();
        dom::Element* focused = controller ? controller->focusedElement() : nullptr;
        returnNode(info, focused ? focused : document->body());
    }
}

// new Text("..."), new Comment("...") and new DocumentFragment(). The wrapper of the
// node takes the place of the object the engine has made.
template <Interface Kind>
void constructNode(const Args& info) {
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    dom::Document* document = bindings ? bindings->document() : nullptr;
    if (!document || !info.IsConstructCall()) {
        throwTypeError(info.GetIsolate(), "a node is created with new");
        return;
    }
    if constexpr (Kind == Interface::DocumentFragment) {
        returnNode(info, document->createDocumentFragment().get());
    } else {
        const std::optional<std::string> data = info[0]->IsUndefined() ? std::string() : textArgument(info, 0);
        if (!data) {
            return;
        }
        if constexpr (Kind == Interface::Text) {
            returnNode(info, document->createTextNode(*data).get());
        } else {
            returnNode(info, document->createComment(*data).get());
        }
    }
}

// --- the tables ----------------------------------------------------------------------

// Getters that hand out one node related to the receiver.
template <dom::Node* (*Relative)(dom::Node&)>
void relativeCallback(const Args& info) {
    if (dom::Node* node = receiverNode(info)) {
        returnNode(info, Relative(*node));
    }
}

template <bool ElementsOnly>
void childListCallback(const Args& info) {
    dom::Node* node = receiverNode(info);
    DomBindings* bindings = bindingsOf(info.GetIsolate());
    if (node && bindings) {
        info.GetReturnValue().Set(
            bindings->childList(info.GetIsolate()->GetCurrentContext(), *node, ElementsOnly));
    }
}

void textContentCallback(const Args& info) {
    const dom::Node* node = receiverNode(info);
    if (!node) {
        return;
    }
    if (node->isDocument()) {
        info.GetReturnValue().SetNull();
    } else {
        returnText(info, node->textContent());
    }
}

void setTextContentCallback(const Args& info) {
    dom::Node* node = receiverNode(info);
    if (!node || node->isDocument()) {
        return;
    }
    const std::optional<std::string> text = info[0]->IsNullOrUndefined() ? std::string() : textArgument(info, 0);
    if (text) {
        node->setTextContent(*text);
    }
}

void nodeValueCallback(const Args& info) {
    const dom::Node* node = receiverNode(info);
    if (node && (node->isText() || node->isComment())) {
        returnText(info, static_cast<const dom::CharacterData*>(node)->data());
    } else if (node) {
        info.GetReturnValue().SetNull();
    }
}

void setNodeValueCallback(const Args& info) {
    dom::Node* node = receiverNode(info);
    if (!node || !(node->isText() || node->isComment())) {
        return;
    }
    if (const std::optional<std::string> text = textOrNothing(info.GetIsolate(), info[0])) {
        static_cast<dom::CharacterData*>(node)->setData(*text);
    }
}

void defineNode(const Members& members) {
    members.property("nodeType", [](const Args& info) {
        if (const dom::Node* node = receiverNode(info)) {
            info.GetReturnValue().Set(static_cast<int32_t>(node->nodeType()));
        }
    });
    members.property("nodeName", [](const Args& info) {
        if (const dom::Node* node = receiverNode(info)) {
            returnText(info, node->nodeName());
        }
    });
    members.property("isConnected", [](const Args& info) {
        if (const dom::Node* node = receiverNode(info)) {
            info.GetReturnValue().Set(node->isConnected() || node->isDocument());
        }
    });
    members.property("ownerDocument", [](const Args& info) {
        if (const dom::Node* node = receiverNode(info)) {
            returnNode(info, node->isDocument() ? nullptr : node->document());
        }
    });
    members.property("baseURI", [](const Args& info) {
        if (const dom::Node* node = receiverNode(info)) {
            const dom::Document* document =
                node->isDocument() ? static_cast<const dom::Document*>(node) : node->document();
            returnText(info, FileAssetLoader::toFileUrl(document ? document->url() : std::string()));
        }
    });
    members.property("nodeValue", guarded<nodeValueCallback>, guarded<setNodeValueCallback>);
    members.property("textContent", guarded<textContentCallback>, guarded<setTextContentCallback>);
    members.property("childNodes", guarded<childListCallback<false>>);
    members.property("parentNode", guarded<relativeCallback<[](dom::Node& node) { return node.parentNode(); }>>);
    members.property("parentElement", guarded<relativeCallback<[](dom::Node& node) -> dom::Node* {
                         return node.parentElement();
                     }>>);
    members.property("firstChild", guarded<relativeCallback<[](dom::Node& node) { return node.firstChild(); }>>);
    members.property("lastChild", guarded<relativeCallback<[](dom::Node& node) { return node.lastChild(); }>>);
    members.property("nextSibling", guarded<relativeCallback<[](dom::Node& node) { return node.nextSibling(); }>>);
    members.property("previousSibling",
                     guarded<relativeCallback<[](dom::Node& node) { return node.previousSibling(); }>>);
    members.method("appendChild", guarded<appendChildCallback>);
    members.method("insertBefore", guarded<insertBeforeCallback>);
    members.method("removeChild", guarded<removeChildCallback>);
    members.method("replaceChild", guarded<replaceChildCallback>);
    members.method("cloneNode", guarded<cloneNodeCallback>);
    members.method("contains", [](const Args& info) {
        if (const dom::Node* node = receiverNode(info)) {
            const dom::Node* other = DomBindings::unwrap(info[0]);
            info.GetReturnValue().Set(other && node->contains(*other));
        }
    });
    members.method("hasChildNodes", [](const Args& info) {
        if (const dom::Node* node = receiverNode(info)) {
            info.GetReturnValue().Set(node->childCount() > 0);
        }
    });
    members.method("getRootNode", guarded<relativeCallback<[](dom::Node& node) {
                       dom::Node* root = &node;
                       while (root->parentNode()) {
                           root = root->parentNode();
                       }
                       return root;
                   }>>);
}

// Elements, documents and fragments.
void defineParent(const Members& members) {
    members.property("children", guarded<childListCallback<true>>);
    members.property("childElementCount", [](const Args& info) {
        if (const dom::Node* node = receiverNode(info)) {
            uint32_t count = 0;
            for (size_t i = 0; i < node->childCount(); ++i) {
                count += node->childAt(i)->isElement() ? 1 : 0;
            }
            info.GetReturnValue().Set(count);
        }
    });
    members.property("firstElementChild", guarded<relativeCallback<[](dom::Node& node) -> dom::Node* {
                         return node.firstElementChild();
                     }>>);
    members.property("lastElementChild", guarded<relativeCallback<[](dom::Node& node) -> dom::Node* {
                         return node.lastElementChild();
                     }>>);
    members.method("append", guarded<appendCallback>);
    members.method("prepend", guarded<prependCallback>);
    members.method("replaceChildren", guarded<replaceChildrenCallback>);
    members.method("querySelector", guarded<querySelectorCallback>);
    members.method("querySelectorAll", guarded<querySelectorAllCallback>);
    members.method("getElementsByTagName", guarded<getElementsByTagNameCallback>);
    members.method("getElementsByClassName", guarded<getElementsByClassNameCallback>);
}

// Elements, texts and comments.
void defineChild(const Members& members) {
    members.property("nextElementSibling", guarded<relativeCallback<[](dom::Node& node) -> dom::Node* {
                         return node.nextElementSibling();
                     }>>);
    members.property("previousElementSibling", guarded<relativeCallback<[](dom::Node& node) -> dom::Node* {
                         return node.previousElementSibling();
                     }>>);
    members.method("before", guarded<beforeCallback>);
    members.method("after", guarded<afterCallback>);
    members.method("replaceWith", guarded<replaceWithCallback>);
    members.method("remove", guarded<removeCallback>);
}

void defineElement(const Members& members) {
    members.property("tagName", [](const Args& info) {
        if (const dom::Element* element = receiverElement(info)) {
            returnText(info, element->nodeName());
        }
    });
    members.property("localName", [](const Args& info) {
        if (const dom::Element* element = receiverElement(info)) {
            returnText(info, element->tagName().view());
        }
    });
    members.property("namespaceURI", [](const Args& info) { returnText(info, "http://www.w3.org/1999/xhtml"); });
    members.property(
        "className",
        [](const Args& info) {
            if (const dom::Element* element = receiverElement(info)) {
                returnText(info, element->className());
            }
        },
        [](const Args& info) {
            dom::Element* element = receiverElement(info);
            if (const std::optional<std::string> text = element ? textArgument(info, 0) : std::nullopt) {
                element->setClassName(*text);
            }
        });
    members.property(
        "innerHTML",
        [](const Args& info) {
            if (const dom::Element* element = receiverElement(info)) {
                returnText(info, element->innerHTML());
            }
        },
        guarded<setInnerHtmlCallback>);
    members.property(
        "outerHTML",
        [](const Args& info) {
            if (const dom::Element* element = receiverElement(info)) {
                returnText(info, element->outerHTML());
            }
        },
        guarded<setOuterHtmlCallback>);
    members.property("attributes", guarded<attributesCallback>);
    members.method("getAttribute", guarded<getAttributeCallback>);
    members.method("setAttribute", guarded<setAttributeCallback>);
    members.method("removeAttribute", guarded<removeAttributeCallback>);
    members.method("hasAttribute", guarded<hasAttributeCallback>);
    members.method("toggleAttribute", guarded<toggleAttributeCallback>);
    members.method("getAttributeNames", guarded<getAttributeNamesCallback>);
    members.method("matches", guarded<matchesCallback>);
    members.method("closest", guarded<closestCallback>);
    members.method("insertAdjacentHTML", guarded<insertAdjacentHtmlCallback>);
    members.method("insertAdjacentElement", guarded<insertAdjacentElementCallback>);
    members.method("insertAdjacentText", guarded<insertAdjacentTextCallback>);
}

template <dom::Element* (dom::Document::*Getter)() const>
void documentElementCallback(const Args& info) {
    if (const dom::Document* document = receiverDocument(info)) {
        returnNode(info, (document->*Getter)());
    }
}

void defineDocument(const Members& members) {
    members.property("documentElement", guarded<documentElementCallback<&dom::Document::documentElement>>);
    members.property("head", guarded<documentElementCallback<&dom::Document::head>>);
    members.property("body", guarded<documentElementCallback<&dom::Document::body>>);
    members.property(
        "title",
        [](const Args& info) {
            if (const dom::Document* document = receiverDocument(info)) {
                returnText(info, document->title());
            }
        },
        guarded<setTitleCallback>);
    // The URLs of the document start at the UI root: file:///UI/Menu/index.html.
    // There is no <base>, so the base URL is the URL of the document.
    for (const char* name : {"URL", "documentURI"}) {
        members.property(name, [](const Args& info) {
            if (const dom::Document* document = receiverDocument(info)) {
                returnText(info, FileAssetLoader::toFileUrl(document->url()));
            }
        });
    }
    members.property("currentScript", [](const Args& info) {
        if (const dom::Document* document = receiverDocument(info)) {
            returnNode(info, document->currentScript());
        }
    });
    members.property("readyState", guarded<readyStateCallback>);
    members.property("activeElement", guarded<activeElementCallback>);
    members.property("defaultView", [](const Args& info) {
        info.GetReturnValue().Set(info.GetIsolate()->GetCurrentContext()->Global());
    });
    // The engine is not told when the game loses the keyboard, other than through
    // the blur event, so a page that asks is told that it has it.
    members.method("hasFocus", [](const Args& info) { info.GetReturnValue().Set(true); });
    members.method("getElementById", guarded<getElementByIdCallback>);
    members.method("createElement", guarded<createElementCallback>);
    members.method("createElementNS", guarded<createElementNsCallback>);
    members.method("createTextNode", guarded<createTextNodeCallback>);
    members.method("createComment", guarded<createCommentCallback>);
    members.method("createDocumentFragment", guarded<createDocumentFragmentCallback>);
}

} // namespace

Callback nodeConstructorOf(Interface interface) {
    return interface == Interface::Text      ? Callback(guarded<constructNode<Interface::Text>>)
           : interface == Interface::Comment ? Callback(guarded<constructNode<Interface::Comment>>)
                                             : Callback(guarded<constructNode<Interface::DocumentFragment>>);
}

void defineNodeMembers(Interface interface, const Members& members) {
    switch (interface) {
    case Interface::Node:
        defineNode(members);
        break;
    case Interface::Text:
    case Interface::Comment:
        defineChild(members);
        members.property("data", guarded<nodeValueCallback>, guarded<setNodeValueCallback>);
        break;
    case Interface::Element:
        defineParent(members);
        defineChild(members);
        defineElement(members);
        break;
    case Interface::HTMLElement:
        // Without the layout a browser takes into account: the text as it is.
        members.property("innerText", guarded<textContentCallback>, guarded<setTextContentCallback>);
        break;
    case Interface::HTMLTemplateElement:
        members.property("content", [](const Args& info) {
            if (dom::Element* element = receiverElement(info)) {
                returnNode(info, element->templateContent());
            }
        });
        break;
    case Interface::DocumentFragment:
        defineParent(members);
        members.method("getElementById", guarded<getElementByIdCallback>);
        break;
    case Interface::Document:
        defineParent(members);
        defineDocument(members);
        break;
    default:
        break;
    }
}

} // namespace xgu::js
