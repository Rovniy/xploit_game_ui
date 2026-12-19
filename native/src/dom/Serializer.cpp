#include "dom/Serializer.h"

#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/Node.h"

namespace xgu::dom {
namespace {

void appendEscaped(std::string& out, std::string_view text, bool attributeMode) {
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            if (attributeMode) {
                out.push_back(c);
            } else {
                out += "&lt;";
            }
            break;
        case '>':
            if (attributeMode) {
                out.push_back(c);
            } else {
                out += "&gt;";
            }
            break;
        case '"':
            if (attributeMode) {
                out += "&quot;";
            } else {
                out.push_back(c);
            }
            break;
        case '\xC2':
            // U+00A0 is C2 A0. The second byte alone also ends other characters,
            // such as the Cyrillic "\xD0\xA0".
            if (i + 1 < text.size() && text[i + 1] == '\xA0') {
                out += "&nbsp;";
                ++i;
            } else {
                out.push_back(c);
            }
            break;
        default:
            out.push_back(c);
            break;
        }
    }
}

void serializeInto(std::string& out, const Node& node);

void serializeChildrenInto(std::string& out, const Node& node) {
    for (size_t i = 0; i < node.childCount(); ++i) {
        serializeInto(out, *node.childAt(i));
    }
}

void serializeInto(std::string& out, const Node& node) {
    switch (node.nodeType()) {
    case NodeType::Text: {
        const auto& text = static_cast<const CharacterData&>(node);
        const Element* parent = node.parentElement();
        if (parent && html::isRawTextTag(parent->knownTag())) {
            out += text.data(); // script/style content is not escaped
        } else {
            appendEscaped(out, text.data(), false);
        }
        break;
    }
    case NodeType::Comment:
        out += "<!--";
        out += static_cast<const CharacterData&>(node).data();
        out += "-->";
        break;
    case NodeType::Element: {
        const auto& element = static_cast<const Element&>(node);
        out.push_back('<');
        out += element.tagName().string();
        for (const Attribute& attribute : element.attributes()) {
            out.push_back(' ');
            out += attribute.name.string();
            out += "=\"";
            appendEscaped(out, attribute.value, true);
            out.push_back('"');
        }
        out.push_back('>');
        if (html::isVoidTag(element.knownTag())) {
            break;
        }
        if (const DocumentFragment* content = element.templateContent()) {
            serializeChildrenInto(out, *content);
        }
        serializeChildrenInto(out, element);
        out += "</";
        out += element.tagName().string();
        out.push_back('>');
        break;
    }
    case NodeType::Document:
    case NodeType::DocumentFragment:
        serializeChildrenInto(out, node);
        break;
    }
}

} // namespace

std::string serializeNode(const Node& node) {
    std::string out;
    serializeInto(out, node);
    return out;
}

std::string serializeChildren(const Node& node) {
    std::string out;
    serializeChildrenInto(out, node);
    return out;
}

std::string escapeHtmlText(std::string_view text) {
    std::string out;
    appendEscaped(out, text, false);
    return out;
}

std::string escapeHtmlAttribute(std::string_view value) {
    std::string out;
    appendEscaped(out, value, true);
    return out;
}

} // namespace xgu::dom
