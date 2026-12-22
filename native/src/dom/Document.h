#pragma once

#include "dom/Element.h"
#include "dom/BoxProvider.h"
#include "dom/FocusController.h"
#include "dom/Node.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <utility>

namespace xgu {
class HostTextureNames;
class IAssetLoader;
} // namespace xgu

namespace xgu::css {
struct ElementStateProvider;
}

namespace xgu::text {
class DocumentFonts;
}

namespace xgu::dom {

class Document;

// What an attribute held before it changed, for the two attributes selectors look
// at by value. The other attributes only need their name.
struct AttributeChange {
    const Atom& name;
    const std::vector<Atom>* oldClasses = nullptr; // set when `name` is "class"
    const Atom* oldId = nullptr;                   // set when `name` is "id"
};

// Notified on every tree change. The style engine is the one listener: it knows
// which selectors exist, so it decides how far a change reaches.
class MutationSink {
public:
    virtual ~MutationSink() = default;
    virtual void onNodeInserted(Node& node) {}
    // `formerNext` is the sibling that followed the node, or null.
    virtual void onNodeRemoved(Node& node, Node& formerParent, Node* formerNext) {}
    virtual void onAttributeChanged(Element& element, const AttributeChange& change) {}
    // `changed` holds the Element::State bits that flipped.
    virtual void onStateChanged(Element& element, uint8_t changed) {}
    virtual void onTextChanged(CharacterData& node) {}

    // Asked for rather than told: the style of an element inside something that is
    // not displayed, which is not computed otherwise.
    virtual RefPtr<css::ComputedStyle> styleOnDemand(Element& element);
};

// document.readyState.
enum class ReadyState : uint8_t { Loading, Interactive, Complete };

class Document final : public Node {
public:
    Document();
    ~Document() override;

    std::string nodeName() const override { return "#document"; }

    Element* documentElement() const { return documentElement_; }
    Element* head() const { return head_; }
    Element* body() const { return body_; }
    // Re-scans <html>/<head>/<body> after a parse.
    void updateWellKnownElements();

    // Keeps the three pointers above right when a script replaces <html>, <head>
    // or <body>. Called by Node for every change of a child list.
    void childListChanged(const Node& parent) {
        if (&parent == this || &parent == documentElement_) {
            updateWellKnownElements();
        }
    }

    ReadyState readyState() const { return readyState_; }
    void setReadyState(ReadyState state) { readyState_ = state; }

    // Path of this document relative to the UI root ("UI/Menu/index.html").
    const std::string& url() const { return url_; }
    void setUrl(std::string url) { url_ = std::move(url); }

    // The <script> whose code runs now, for document.currentScript; null between
    // scripts and in code that the host runs.
    Element* currentScript() const { return currentScript_.get(); }
    void setCurrentScript(Element* script) { currentScript_ = RefPtr<Element>(script); }
    std::string title() const;

    IAssetLoader* assetLoader() const { return assetLoader_; }
    void setAssetLoader(IAssetLoader* loader) { assetLoader_ = loader; }

    // What the text of this document is written with: its @font-face fonts and those
    // that every page can use.
    text::DocumentFonts& fonts();

    // What "unity:" references mean, or null where there is no host.
    HostTextureNames* hostTextures() const { return hostTextures_; }
    void setHostTextures(HostTextureNames* textures) { hostTextures_ = textures; }

    MutationSink* mutationSink() const { return sink_; }
    void setMutationSink(MutationSink* sink) { sink_ = sink; }

    // Interaction state behind :hover, :active, :focus and :focus-within,
    // provided by the input router. Style recalculation and Element.matches
    // both read it here, so they can never disagree.
    const css::ElementStateProvider* elementStateProvider() const { return elementState_; }
    void setElementStateProvider(const css::ElementStateProvider* provider) { elementState_ = provider; }

    // Where element.focus()/blur() go; the input router installs itself here.
    FocusController* focusController() const { return focus_; }
    void setFocusController(FocusController* controller) { focus_ = controller; }

    // Set by Node::markDirty whenever anything in this document changes, and
    // cleared once a frame has been produced from it. It is what lets an idle
    // view skip the whole restyle, layout, record and rasterise chain.
    bool dirty() const { return dirty_; }
    void noteDirty() { dirty_ = true; }
    void clearDirtyFlag() { dirty_ = false; }

    // Something that decides where the page takes the pointer may have changed: the
    // place of a box, how far it is scrolled, or a style such as pointer-events. Most
    // frames change none of it, and then the HitMap of the view stays as it is.
    void noteHitAreas() { hitAreasChanged_ = true; }
    bool takeHitAreasChanged() { return std::exchange(hitAreasChanged_, false); }

    // Where the geometry and scroll properties read from; the layout engine
    // installs itself here.
    const BoxProvider* boxProvider() const { return boxes_; }
    void setBoxProvider(const BoxProvider* provider) { boxes_ = provider; }

    // Runs style and layout now when something changed since they last ran.
    // Everything that reads geometry calls it first: a script that writes a style
    // and measures the element, and an input event that arrives before the next
    // frame. Costs a flag test when there is nothing to do. The view installs the
    // updater; it must not run script.
    void setLayoutUpdater(std::function<void()> updater) { layoutUpdater_ = std::move(updater); }
    void updateLayout() {
        if (layoutUpdater_ && (dirtyBits() & (kDirtyStyleMask | kDirtyLayoutMask)) != 0) {
            layoutUpdater_();
        }
    }

    RefPtr<Element> createElement(std::string_view tagName);
    RefPtr<Text> createTextNode(std::string_view data);
    RefPtr<Comment> createComment(std::string_view data);
    RefPtr<DocumentFragment> createDocumentFragment();

    Element* getElementById(const Atom& id) const;
    Element* getElementById(std::string_view id) const { return getElementById(Atom(id)); }
    std::vector<Element*> getElementsByTagName(std::string_view tagName) const;
    std::vector<Element*> getElementsByClassName(std::string_view className) const;

    // Bumped on every structural change; caches can use it to detect staleness.
    uint64_t treeVersion() const { return treeVersion_; }
    void bumpTreeVersion() { ++treeVersion_; }

    // The <script> elements that came into the document since the last call, in
    // the order they did, and have not run. The view runs them.
    std::vector<RefPtr<Element>> takeInsertedScripts() { return std::exchange(insertedScripts_, {}); }

    // --- called by Node/Element, not by users ---
    void scriptInserted(Element& element);
    void registerId(const Atom& id, Element& element);
    void unregisterId(const Atom& id, Element& element);
    void notifyInserted(Node& node);
    void notifyRemoved(Node& node, Node& formerParent, Node* formerNext);
    void notifyAttributeChanged(Element& element, const AttributeChange& change);
    void notifyStateChanged(Element& element, uint8_t changed);
    void notifyTextChanged(CharacterData& node);

private:
    Element* documentElement_ = nullptr;
    Element* head_ = nullptr;
    Element* body_ = nullptr;
    std::string url_;
    RefPtr<Element> currentScript_;
    IAssetLoader* assetLoader_ = nullptr;
    std::unique_ptr<text::DocumentFonts> fonts_;
    HostTextureNames* hostTextures_ = nullptr;
    MutationSink* sink_ = nullptr;
    const css::ElementStateProvider* elementState_ = nullptr;
    FocusController* focus_ = nullptr;
    const BoxProvider* boxes_ = nullptr;
    std::function<void()> layoutUpdater_;
    bool dirty_ = true;
    bool hitAreasChanged_ = true;
    ReadyState readyState_ = ReadyState::Loading;
    uint64_t treeVersion_ = 0;
    std::vector<RefPtr<Element>> insertedScripts_;
    // Documents may hold several elements with the same id; the first in tree
    // order wins, matching browsers.
    std::unordered_map<Atom, std::vector<Element*>> idMap_;
};

// Depth-first traversal helpers (pre-order, tree order).
Node* nextInTreeOrder(Node* node, const Node* root);
Element* nextElementInTreeOrder(Node* node, const Node* root);

template <typename Visitor>
void forEachElement(Node& root, Visitor visitor) {
    for (Node* node = &root; node; node = nextInTreeOrder(node, &root)) {
        if (node->isElement()) {
            visitor(static_cast<Element&>(*node));
        }
    }
}

} // namespace xgu::dom
