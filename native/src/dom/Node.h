#pragma once

#include "core/Atom.h"
#include "core/RefCounted.h"
#include "core/WrapperSlot.h"
#include "dom/EventTarget.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xgu::dom {

class Document;
class Element;
class Event;

enum class NodeType : uint8_t {
    Element = 1,
    Text = 3,
    Comment = 8,
    Document = 9,
    DocumentFragment = 11,
};

// Invalidation flags. Most of them describe the node they sit on; the two
// "somewhere below" flags are set on every ancestor, so the style and layout
// stages can walk straight to what changed and never look at a clean subtree.
enum DirtyBits : uint16_t {
    kDirtyNone = 0,

    // This element has to run the cascade again.
    kDirtyStyleSelf = 1 << 0,
    // Somewhere below there is an element to restyle. Set on ancestors.
    kDirtyStyleChildren = 1 << 1,
    // This element and everything below it: a selector looked at something here
    // to decide the style of a descendant (".open .item", ":hover .label").
    kDirtyStyleSubtree = 1 << 2,

    // The boxes this node's children generate have to be built again.
    kDirtyLayoutTree = 1 << 3,
    // The box model of this element changed; the box itself stays.
    kDirtyLayout = 1 << 4,
    // The paragraph that shows this node has to be shaped again.
    kDirtyText = 1 << 5,
    // Somewhere below there is layout work. Set on ancestors.
    kDirtyLayoutChildren = 1 << 6,

    // This element's box has to be redrawn.
    kDirtyPaintSelf = 1 << 7,
    // The box and everything it contains: opacity, stacking, scrolling.
    kDirtyPaintChildren = 1 << 8,
    // A script drew into this <canvas>, which knows where; see CanvasContext::takeDrawn.
    kDirtyPaintCanvas = 1 << 10,

    // Time passed for a transition or an animation of this element. What the
    // cascade said about it still holds.
    kDirtyStyleClock = 1 << 9,
};

constexpr uint16_t kDirtyStyleMask = kDirtyStyleSelf | kDirtyStyleChildren | kDirtyStyleSubtree | kDirtyStyleClock;
constexpr uint16_t kDirtyLayoutMask = kDirtyLayoutTree | kDirtyLayout | kDirtyText | kDirtyLayoutChildren;

// Base class of every node. Children are owned by their parent (strong), the
// parent pointer is raw. Single-threaded: runtime thread only.
class Node : public RefCounted {
public:
    NodeType nodeType() const { return type_; }
    bool isElement() const { return type_ == NodeType::Element; }
    bool isText() const { return type_ == NodeType::Text; }
    bool isComment() const { return type_ == NodeType::Comment; }
    bool isDocument() const { return type_ == NodeType::Document; }
    bool isContainer() const { return type_ != NodeType::Text && type_ != NodeType::Comment; }

    // "DIV" for elements, "#text", "#comment", "#document", "#document-fragment".
    virtual std::string nodeName() const;

    Document* document() const { return document_; }
    Node* parentNode() const { return parent_; }
    Element* parentElement() const;
    bool isConnected() const { return connected_; }

    size_t childCount() const { return children_.size(); }
    Node* childAt(size_t index) const { return index < children_.size() ? children_[index].get() : nullptr; }
    Node* firstChild() const { return children_.empty() ? nullptr : children_.front().get(); }
    Node* lastChild() const { return children_.empty() ? nullptr : children_.back().get(); }
    Node* nextSibling() const;
    Node* previousSibling() const;
    Element* firstElementChild() const;
    Element* lastElementChild() const;
    Element* nextElementSibling() const;
    Element* previousElementSibling() const;
    size_t indexInParent() const { return indexInParent_; }

    // Mutation. `child` may come from another parent; it is moved.
    // Returns false when the operation is invalid (cycle, wrong document, ...).
    bool appendChild(Node& child);
    bool insertBefore(Node& child, Node* referenceChild);
    bool removeChild(Node& child);
    void removeAllChildren();
    // Detaches this node from its parent, if any.
    void remove();
    bool contains(const Node& other) const;

    // Concatenated text of this subtree; setter replaces all children with one
    // text node (or clears them for an empty string).
    std::string textContent() const;
    void setTextContent(std::string_view text);

    uint16_t dirtyBits() const { return dirty_; }
    void markDirty(uint16_t bits);
    void clearDirty(uint16_t bits) { dirty_ = static_cast<uint16_t>(dirty_ & ~bits); }

    WrapperSlot& wrapperSlot() { return wrapper_; }

    // --- EventTarget ---------------------------------------------------------
    // Returns false when an identical registration already exists, as the DOM
    // requires (same type, same handler, same capture flag).
    bool addEventListener(const Atom& type, RefPtr<EventListener> listener, bool capture, bool once);
    bool removeEventListener(const Atom& type, const EventListener& listener, bool capture);
    // True when this node has a listener for `type` in either phase. The input
    // router uses it to skip work nobody is listening for.
    bool hasEventListener(const Atom& type) const;
    // Runs this node's listeners for the event's current phase. The dispatcher
    // calls it; use dom::dispatchEvent to fire an event properly.
    void runEventListeners(Event& event, bool capture);

protected:
    Node(NodeType type, Document* document) : type_(type), document_(document) {}
    ~Node() override;

    virtual void didConnect() {}
    virtual void didDisconnect() {}

    // For a ::before or ::after: its parent is its element, which does not have
    // it among its children.
    void setPseudoParent(Node* element) { parent_ = element; }

private:
    void setConnectedRecursive(bool connected);
    void reindexFrom(size_t index);

    NodeType type_;
    Document* document_ = nullptr;
    Node* parent_ = nullptr;
    size_t indexInParent_ = 0;
    bool connected_ = false;
    uint16_t dirty_ = kDirtyNone;
    std::vector<RefPtr<Node>> children_;
    WrapperSlot wrapper_;
    // Allocated on the first addEventListener: most nodes never have one.
    std::unique_ptr<EventTargetData> events_;
};

class CharacterData : public Node {
public:
    const std::string& data() const { return data_; }
    void setData(std::string_view data);

protected:
    CharacterData(NodeType type, Document* document, std::string_view data) : Node(type, document), data_(data) {}

private:
    std::string data_;
};

class Text final : public CharacterData {
public:
    Text(Document* document, std::string_view data) : CharacterData(NodeType::Text, document, data) {}
    std::string nodeName() const override { return "#text"; }
};

class Comment final : public CharacterData {
public:
    Comment(Document* document, std::string_view data) : CharacterData(NodeType::Comment, document, data) {}
    std::string nodeName() const override { return "#comment"; }
};

class DocumentFragment final : public Node {
public:
    explicit DocumentFragment(Document* document) : Node(NodeType::DocumentFragment, document) {}
    std::string nodeName() const override { return "#document-fragment"; }
};

} // namespace xgu::dom
