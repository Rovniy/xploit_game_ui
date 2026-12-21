#include "dom/Node.h"

// Node owns an EventTargetData by unique_ptr; ~Node needs the complete type.
#include "dom/EventTarget.h"

#include "dom/Document.h"
#include "dom/Element.h"

namespace xgu::dom {

Node::~Node() {
    for (RefPtr<Node>& child : children_) {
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

Node* Node::nextSibling() const {
    if (!parent_ || parent_->childAt(indexInParent_) != this) {
        return nullptr; // also a ::before or ::after, which has no siblings
    }
    const size_t next = indexInParent_ + 1;
    return next < parent_->children_.size() ? parent_->children_[next].get() : nullptr;
}

Node* Node::previousSibling() const {
    if (!parent_ || indexInParent_ == 0 || parent_->childAt(indexInParent_) != this) {
        return nullptr;
    }
    return parent_->children_[indexInParent_ - 1].get();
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
    for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
        if ((*it)->isElement()) {
            return static_cast<Element*>(it->get());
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

void Node::reindexFrom(size_t index) {
    for (size_t i = index; i < children_.size(); ++i) {
        children_[i]->indexInParent_ = i;
    }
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
    for (RefPtr<Node>& child : children_) {
        child->setConnectedRecursive(connected);
    }
}

bool Node::appendChild(Node& child) { return insertBefore(child, nullptr); }

bool Node::insertBefore(Node& child, Node* referenceChild) {
    if (!isContainer() || &child == this || child.contains(*this)) {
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

    const size_t index = referenceChild ? referenceChild->indexInParent_ : children_.size();
    children_.insert(children_.begin() + static_cast<ptrdiff_t>(index), protector);
    child.parent_ = this;
    child.document_ = document_ ? document_ : (isDocument() ? static_cast<Document*>(this) : nullptr);
    reindexFrom(index);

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
    const size_t index = child.indexInParent_;
    children_.erase(children_.begin() + static_cast<ptrdiff_t>(index));
    child.parent_ = nullptr;
    child.indexInParent_ = 0;
    child.setConnectedRecursive(false);
    reindexFrom(index);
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
        removeChild(*children_.back());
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
    if (children_.size() == 1 && children_.front()->isText() && !text.empty()) {
        static_cast<Text*>(children_.front().get())->setData(text);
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
    // Tell the ancestors there is work below, which is how the style and layout
    // passes find it. Paint has no such flag: it walks every box anyway.
    uint16_t propagate = kDirtyNone;
    if (bits & kDirtyStyleMask) {
        propagate |= kDirtyStyleChildren;
    }
    if (bits & kDirtyLayoutMask) {
        propagate |= kDirtyLayoutChildren;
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
