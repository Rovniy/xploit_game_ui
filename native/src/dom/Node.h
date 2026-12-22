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
    kDirtyPaintCanvas = 1 << 9,
    // Somewhere below there is one of the three above. Set on ancestors, so that the
    // painter can leave out what is off the surface and has not changed.
    kDirtyPaintBelow = 1 << 10,

    // Time passed for a transition or an animation of this element. What the
    // cascade said about it still holds.
    kDirtyStyleClock = 1 << 11,
};

constexpr uint16_t kDirtyStyleMask = kDirtyStyleSelf | kDirtyStyleChildren | kDirtyStyleSubtree | kDirtyStyleClock;
constexpr uint16_t kDirtyLayoutMask = kDirtyLayoutTree | kDirtyLayout | kDirtyText | kDirtyLayoutChildren;
constexpr uint16_t kDirtyPaintMask = kDirtyPaintSelf | kDirtyPaintChildren | kDirtyPaintCanvas | kDirtyPaintBelow;

// The children of a node: an array with free room at either end, so that a child
// comes and goes at the front as cheaply as at the back. A script that empties a list
// from the front, and the move of a fragment, do that once for every child.
class ChildList {
public:
    ChildList() = default;
    ChildList(const ChildList&) = delete;
    ChildList& operator=(const ChildList&) = delete;
    ~ChildList();

    size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    Node* operator[](size_t index) const { return slots_[first_ + index].get(); }
    const RefPtr<Node>* begin() const { return slots_.get() + first_; }
    const RefPtr<Node>* end() const { return begin() + size_; }

    // The place of a node, or size() when it is not one of these.
    size_t indexOf(const Node& node) const;
    void insert(size_t index, RefPtr<Node> node);
    void erase(size_t index);

private:
    void move(uint32_t from, uint32_t to);
    void relocate(uint32_t capacity, uint32_t first);

    std::unique_ptr<RefPtr<Node>[]> slots_; // null outside of [first_, first_ + size_)
    uint32_t first_ = 0;
    uint32_t size_ = 0;
    uint32_t capacity_ = 0;
};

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
    Node* childAt(size_t index) const { return index < children_.size() ? children_[index] : nullptr; }
    Node* firstChild() const { return childAt(0); }
    Node* lastChild() const { return children_.empty() ? nullptr : children_[children_.size() - 1]; }
    Node* nextSibling() const;
    Node* previousSibling() const;
    Element* firstElementChild() const;
    Element* lastElementChild() const;
    Element* nextElementSibling() const;
    Element* previousElementSibling() const;
    // 0 for one without a parent, and for a ::before or ::after.
    size_t indexInParent() const;

    // Much of the engine, and the destructor of a node, walk a tree on the stack. The
    // 16 MB of the runtime thread hold several times this many levels.
    static constexpr size_t kMaxDepth = 10000;
    // Whether a tree is not deeper than that with `child`, and what is in it, below
    // this node.
    bool hasRoomFor(Node& child) const;

    // Mutation. `child` may come from another parent; it is moved.
    // Returns false when the operation is invalid (cycle, too deep, ...).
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
    bool hasEventListener(const Atom& type, bool capturing = false) const; // only such ones, or any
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
    friend class ChildList;

    void setConnectedRecursive(bool connected);
    // Counts the levels of this subtree again: a removal leaves them as they were.
    void measureLevels();

    NodeType type_;
    Document* document_ = nullptr;
    Node* parent_ = nullptr;
    uint32_t slot_ = 0; // in the ChildList of the parent
    bool connected_ = false;
    uint16_t dirty_ = kDirtyNone;
    // Of this subtree, itself included; at least as many as there are, and more than
    // those of any child.
    uint16_t levels_ = 1;
    ChildList children_;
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
