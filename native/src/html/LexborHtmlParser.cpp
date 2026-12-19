#include "html/LexborHtmlParser.h"

#include "core/Log.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/Node.h"

#include <lexbor/dom/dom.h>
#include <lexbor/html/html.h>

#include <string>
#include <vector>

namespace xgu::html {
namespace {

std::string_view toView(const lxb_char_t* data, size_t length) {
    return data ? std::string_view(reinterpret_cast<const char*>(data), length) : std::string_view{};
}

// As deep as elements may be nested; browsers have the same limit. Whatever walks
// the tree calls itself for every level, and a stack ends.
constexpr size_t kMaxDepth = 512;

RefPtr<dom::Element> convertElement(lxb_dom_element_t* source, dom::Document& document) {
    size_t nameLength = 0;
    const lxb_char_t* name = lxb_dom_element_qualified_name(source, &nameLength);
    RefPtr<dom::Element> element = document.createElement(toView(name, nameLength));
    for (lxb_dom_attr_t* attribute = lxb_dom_element_first_attribute_noi(source); attribute != nullptr;
         attribute = lxb_dom_element_next_attribute_noi(attribute)) {
        size_t attrNameLength = 0;
        const lxb_char_t* attrName = lxb_dom_attr_qualified_name(attribute, &attrNameLength);
        size_t valueLength = 0;
        const lxb_char_t* value = lxb_dom_attr_value_noi(attribute, &valueLength);
        element->setAttribute(Atom::lowered(toView(attrName, attrNameLength)), toView(value, valueLength));
    }
    return element;
}

// Converts `first` and the lexbor nodes after it, with everything inside them, into
// engine nodes appended to `parent`, which is `depth` levels down.
// The scripts of a fragment count as run already.
void convertNodes(lxb_dom_node_t* first, dom::Node& parent, size_t depth, dom::Document& document,
                  bool isFragment = false) {
    struct Level {
        lxb_dom_node_t* next;
        dom::Node* parent;
        size_t depth;
    };
    std::vector<Level> open{{first, &parent, depth}};
    bool flattened = false;
    while (!open.empty()) {
        lxb_dom_node_t* source = open.back().next;
        if (!source) {
            open.pop_back();
            continue;
        }
        open.back().next = source->next;
        const Level level = open.back();

        switch (source->type) {
        case LXB_DOM_NODE_TYPE_ELEMENT: {
            RefPtr<dom::Element> element = convertElement(lxb_dom_interface_element(source), document);
            if (isFragment) {
                element->setScriptStarted();
            }
            level.parent->appendChild(*element);
            const bool tooDeep = level.depth + 1 >= kMaxDepth;
            flattened = flattened || (tooDeep && source->first_child && source->first_child->first_child);
            if (source->local_name == LXB_TAG_TEMPLATE && source->ns == LXB_NS_HTML && !tooDeep) {
                lxb_dom_document_fragment_t* content = lxb_html_interface_template(source)->content;
                if (dom::DocumentFragment* target = content ? element->templateContent() : nullptr) {
                    open.push_back({lxb_dom_interface_node(content)->first_child, target, level.depth + 1});
                }
            }
            // What is too deep becomes a sibling instead of a child.
            const bool isText = html::isRawTextTag(element->knownTag());
            open.push_back({source->first_child, tooDeep && !isText ? level.parent : element.get(),
                            tooDeep ? level.depth : level.depth + 1});
            break;
        }
        case LXB_DOM_NODE_TYPE_TEXT: {
            const lexbor_str_t& data = lxb_dom_interface_text(source)->char_data.data;
            level.parent->appendChild(*document.createTextNode(toView(data.data, data.length)));
            break;
        }
        case LXB_DOM_NODE_TYPE_COMMENT: {
            const lexbor_str_t& data = lxb_dom_interface_comment(source)->char_data.data;
            level.parent->appendChild(*document.createComment(toView(data.data, data.length)));
            break;
        }
        default:
            // Doctype, processing instructions and the rest are not represented.
            break;
        }
    }
    if (flattened) {
        XGU_LOG_WARNING("html parser: elements are nested more than %zu deep; the deeper ones became siblings", kMaxDepth);
    }
}

size_t depthOf(const dom::Node& node) {
    size_t depth = 0;
    for (const dom::Node* ancestor = node.parentNode(); ancestor; ancestor = ancestor->parentNode()) {
        ++depth;
    }
    return depth;
}

// RAII wrapper so early returns cannot leak the lexbor document.
struct LexborDocument {
    lxb_html_document_t* handle = lxb_html_document_create();
    ~LexborDocument() {
        if (handle) {
            lxb_html_document_destroy(handle);
        }
    }
    explicit operator bool() const { return handle != nullptr; }
};

} // namespace

bool LexborHtmlParser::parseDocument(std::string_view html, dom::Document& document) {
    LexborDocument source;
    if (!source) {
        XGU_LOG_ERROR("html parser: lxb_html_document_create failed");
        return false;
    }
    const lxb_status_t status = lxb_html_document_parse(
        source.handle, reinterpret_cast<const lxb_char_t*>(html.data()), html.size());
    if (status != LXB_STATUS_OK) {
        XGU_LOG_ERROR("html parser: parse failed (lexbor status %d)", static_cast<int>(status));
        return false;
    }

    document.removeAllChildren();
    lxb_dom_node_t* root = lxb_dom_interface_node(source.handle);
    convertNodes(root->first_child, document, 0, document);
    document.updateWellKnownElements();
    return true;
}

RefPtr<dom::DocumentFragment> LexborHtmlParser::parseFragment(std::string_view html, dom::Element& contextElement,
                                                              dom::Document& document) {
    LexborDocument source;
    if (!source) {
        XGU_LOG_ERROR("html parser: lxb_html_document_create failed");
        return nullptr;
    }
    // The fragment parsing algorithm needs a context element of the same tag.
    const std::string& tagName = contextElement.tagName().string();
    lxb_dom_element_t* context = lxb_dom_document_create_element(
        lxb_dom_interface_document(source.handle), reinterpret_cast<const lxb_char_t*>(tagName.data()),
        tagName.size(), nullptr);
    if (!context) {
        XGU_LOG_ERROR("html parser: failed to create the fragment context element <%s>", tagName.c_str());
        return nullptr;
    }
    lxb_dom_node_t* parsed = lxb_html_document_parse_fragment(
        source.handle, context, reinterpret_cast<const lxb_char_t*>(html.data()), html.size());
    if (!parsed) {
        XGU_LOG_ERROR("html parser: fragment parse failed");
        return nullptr;
    }

    RefPtr<dom::DocumentFragment> fragment = document.createDocumentFragment();
    convertNodes(parsed->first_child, *fragment, depthOf(contextElement) + 1, document, true);
    return fragment;
}

} // namespace xgu::html
