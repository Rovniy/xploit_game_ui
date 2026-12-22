#include "dom/Node.h"

// Node owns an EventTargetData by unique_ptr; ~Node needs the complete type.
#include "dom/EventTarget.h"

#include "dom/Document.h"
#include "dom/Element.h"

#include <algorithm>

namespace xgu::dom {

// --- ChildList -----------------------------------------------------------------------

ChildList::~ChildList() = default;

size_t ChildList::indexOf(const Node& node) const {
    const bool here = node.slot_ >= first_ && node.slot_ < first_ + size_ && slots_[node.slot_].get() == &node;
    return here ? node.slot_ - first_ : size_;
}

void ChildList::move(uint32_t from, uint32_t to) {
    slots_[to] = std::move(slots_[from]);
    slots_[to]->slot_ = to;
}

void ChildList::relocate(uint32_t capacity, uint32_t first) {
    auto slots = std::make_unique<RefPtr<Node>[]>(capacity);
    for (uint32_t i = 0; i < size_; ++i) {
        slots[first + i] = std::move(slots_[first_ + i]);
        slots[first + i]->slot_ = first + i;
    }
    slots_ = std::move(slots);
    first_ = first;
    capacity_ = capacity;
}

void ChildList::insert(size_t index, RefPtr<Node> node) {
    const auto place = static_cast<uint32_t>(index);
    const bool nearFront = place < size_ - place;
    if (nearFront ? first_ == 0 : first_ + size_ == capacity_) {
        const uint32_t free = capacity_ - size_;
        if (free > size_ / 2) {
            // Half of it for each end, for a list that grows at both in turn.
            relocate(capacity_, nearFront ? (free + 1) / 2 : free / 2);
        } else {
            const uint32_t capacity = size_ + size_ / 2 + 1;
            relocate(capacity, nearFront ? capacity - size_ : 0);
        }
    }
    if (nearFront) {
        for (uint32_t i = 0; i < place; ++i) {
            move(first_ + i, first_ + i - 1);
        }
        --first_;
    } else {
        for (uint32_t i = size_; i > place; --i) {
            move(first_ + i - 1, first_ + i);
        }
    }
    ++size_;
    node->slot_ = first_ + place;
    slots_[first_ + place] = std::move(node);
}

void ChildList::erase(size_t index) {
    const auto place = static_cast<uint32_t>(index);
    slots_[first_ + place] = nullptr;
    if (place < size_ - 1 - place) {
        for (uint32_t i = place; i > 0; --i) {
            move(first_ + i - 1, first_ + i);
        }
        ++first_;
    } else {
        for (uint32_t i = place + 1; i < size_; ++i) {
            move(first_ + i, first_ + i - 1);
        }
    }
    --size_;
}

// --- Node ----------------------------------------------------------------------------

Node::~Node() {
    for (const RefPtr<Node>& child : children_) {
        child->parent_ = nullptr;
        child->connected_ = false;
    }
}

std::string Node::nodeName() const {
    switch (type_) {
    case NodeType::Text:
        return "#text";
    case NodeType::Comment:
        return "#comment";
    case NodeType::Document:
        return "#document";
    case NodeType::DocumentFragment:
        return "#document-fragment";
    case NodeType::Element:
        break;
    }
    return "#unknown";
}

Element* Node::parentElement() const {
    return parent_ && parent_->isElement() ? static_cast<Element*>(parent_) : nullptr;
}

size_t Node::indexInParent() const {
    const size_t index = parent_ ? parent_->children_.indexOf(*this) : 0;
    return parent_ && index < parent_->children_.size() ? index : 0;
}

Node* Node::nextSibling() const {
    // A ::before or ::after is not in the list, and has no siblings.
    return parent_ ? parent_->childAt(parent_->children_.indexOf(*this) + 1) : nullptr;
}

Node* Node::previousSibling() const {
    const size_t index = indexInParent();
    return index != 0 ? parent_->children_[index - 1] : nullptr;
}

Element* Node::firstElementChild() const {
    for (const RefPtr<Node>& child : children_) {
        if (child->isElement()) {
            return static_cast<Element*>(child.get());
        }
    }
    return nullptr;
}

Element* Node::lastElementChild() const {
    for (size_t i = children_.size(); i > 0; --i) {
        if (children_[i - 1]->isElement()) {
            return static_cast<Element*>(children_[i - 1]);
        }
    }
    return nullptr;
}

Element* Node::nextElementSibling() const {
    for (Node* node = nextSibling(); node; node = node->nextSibling()) {
        if (node->isElement()) {
            return static_cast<Element*>(node);
        }
    }
    return nullptr;
}

Element* Node::previousElementSibling() const {
    for (Node* node = previousSibling(); node; node = node->previousSibling()) {
        if (node->isElement()) {
            return static_cast<Element*>(node);
        }
    }
    return nullptr;
}

bool Node::contains(const Node& other) const {
    for (const Node* node = &other; node; node = node->parent_) {
        if (node == this) {
            return true;
        }
    }
    return false;
}

void Node::setConnectedRecursive(bool connected) {
    if (connected_ == connected) {
        return;
    }
    connected_ = connected;
    if (connected) {
        didConnect();
    } else {
        didDisconnect();
    }
    for (const RefPtr<Node>& child : children_) {
        child->setConnectedRecursive(connected);
    }
}

void Node::measureLevels() {
    Node* node = this;
    node->levels_ = 1;
    for (;;) {
        if (Node* child = node->firstChild()) {
            node = child;
            node->levels_ = 1;
            continue;
        }
        for (;;) {
            if (node == this) {
                return;
            }
            node->parent_->levels_ = std::max(node->parent_->levels_, static_cast<uint16_t>(node->levels_ + 1));
            if (Node* next = node->nextSibling()) {
                node = next;
                node->levels_ = 1;
                break;
            }
            node = node->parent_;
        }
    }
}

bool Node::hasRoomFor(Node& child) const {
    size_t above = 0;
    for (const Node* node = this; node; node = node->parent_) {
        ++above;
    }
    if (above + child.levels_ > kMaxDepth) {
        child.measureLevels();
    }
    return above + child.levels_ <= kMaxDepth;
}

bool Node::appendChild(Node& child) { return insertBefore(child, nullptr); }

bool Node::insertBefore(Node& child, Node* referenceChild) {
    if (!isContainer() || &child == this || (!child.children_.empty() && child.contains(*this)) || !hasRoomFor(child)) {
        return false;
    }
    if (referenceChild && referenceChild->parent_ != this) {
        return false;
    }
    // Inserting a node before itself leaves it where it is; without this the
    // removal below would lose the position it is asked to take.
    if (referenceChild == &child) {
        referenceChild = child.nextSibling();
    }
    // Keep the node alive while it moves between parents.
    RefPtr<Node> protector(&child);
    if (child.parent_) {
        child.parent_->removeChild(child);
    }

    children_.insert(referenceChild ? children_.indexOf(*referenceChild) : children_.size(), protector);
    child.parent_ = this;
    size_t levels = child.levels_ + size_t{1};
    for (Node* node = this; node && node->levels_ < levels; node = node->parent_) {
        node->levels_ = static_cast<uint16_t>(levels++);
    }
    child.document_ = document_ ? document_ : (isDocument() ? static_cast<Document*>(this) : nullptr);

    const bool nowConnected = isDocument() || connected_;
    if (nowConnected) {
        child.setConnectedRecursive(true);
    }
    markDirty(kDirtyLayoutTree | kDirtyStyleChildren);
    if (Document* doc = document_ ? document_ : (isDocument() ? static_cast<Document*>(this) : nullptr)) {
        doc->bumpTreeVersion();
        doc->childListChanged(*this);
        doc->notifyInserted(child);
    }
    return true;
}

bool Node::removeChild(Node& child) {
    if (child.parent_ != this) {
        return false;
    }
    RefPtr<Node> protector(&child);
    // Drop input references while the entire ancestor chain is still alive.
    if (Document* doc = child.document_; doc && doc->focusController()) {
        doc->focusController()->subtreeWillDetach(child);
    }
    Node* next = child.nextSibling();
    children_.erase(children_.indexOf(child));
    child.parent_ = nullptr;
    child.setConnectedRecursive(false);
    markDirty(kDirtyLayoutTree | kDirtyStyleChildren);
    if (Document* doc = child.document_) {
        doc->bumpTreeVersion();
        doc->childListChanged(*this);
        doc->notifyRemoved(child, *this, next);
    }
    return true;
}

void Node::removeAllChildren() {
    while (!children_.empty()) {
        removeChild(*lastChild());
    }
}

void Node::remove() {
    if (parent_) {
        parent_->removeChild(*this);
    }
}

std::string Node::textContent() const {
    if (type_ == NodeType::Text || type_ == NodeType::Comment) {
        return static_cast<const CharacterData*>(this)->data();
    }
    std::string result;
    for (const RefPtr<Node>& child : children_) {
        if (child->isComment()) {
            continue;
        }
        result += child->textContent();
    }
    return result;
}

void Node::setTextContent(std::string_view text) {
    if (type_ == NodeType::Text || type_ == NodeType::Comment) {
        static_cast<CharacterData*>(this)->setData(text);
        return;
    }
    // A HUD writes the same counter every frame. Keeping the text node means the
    // paragraph is reshaped at most, and nothing at all happens when the text is
    // what it already was.
    if (children_.size() == 1 && children_[0]->isText() && !text.empty()) {
        static_cast<Text*>(children_[0])->setData(text);
        return;
    }
    removeAllChildren();
    if (text.empty()) {
        return;
    }
    Document* doc = document_ ? document_ : (isDocument() ? static_cast<Document*>(this) : nullptr);
    if (!doc) {
        return;
    }
    RefPtr<Text> node = doc->createTextNode(text);
    appendChild(*node);
}

void Node::markDirty(uint16_t bits) {
    dirty_ = static_cast<uint16_t>(dirty_ | bits);
    if (document_) {
        // One flag on the document answers "does this frame need producing at
        // all", without walking the tree to find out.
        document_->noteDirty();
    }
    // Tell the ancestors there is work below, which is how the passes find it.
    uint16_t propagate = kDirtyNone;
    if (bits & kDirtyStyleMask) {
        propagate |= kDirtyStyleChildren;
    }
    if (bits & kDirtyLayoutMask) {
        propagate |= kDirtyLayoutChildren;
    }
    if (bits & kDirtyPaintMask) {
        propagate |= kDirtyPaintBelow;
    }
    if (propagate == kDirtyNone) {
        return;
    }
    // No early-out when an ancestor already carries the flags: clearDirty may be
    // called on any node, so "an ancestor has it" does not imply the root does.
    for (Node* ancestor = parent_; ancestor; ancestor = ancestor->parent_) {
        ancestor->dirty_ = static_cast<uint16_t>(ancestor->dirty_ | propagate);
    }
}

void CharacterData::setData(std::string_view data) {
    if (data_ == data) {
        return;
    }
    // White space between blocks generates no box, so text that becomes blank or
    // stops being blank adds or removes one; anything else only reshapes.
    const auto isBlank = [](std::string_view text) {
        return text.find_first_not_of(" \t\n\r\f") == std::string_view::npos;
    };
    const bool boxesChange = isBlank(data_) != isBlank(data);
    data_.assign(data);
    if (isText()) {
        markDirty(kDirtyText);
        if (boxesChange && parentNode()) {
            parentNode()->markDirty(kDirtyLayoutTree);
        }
    }
    if (Document* doc = document()) {
        doc->notifyTextChanged(*this);
    }
}

} // namespace xgu::dom
