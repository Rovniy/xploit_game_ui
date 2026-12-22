#pragma once

#include "css/ComputedStyle.h"
#include "css/StyleSheet.h"
#include "dom/Canvas.h"
#include "dom/Node.h"
#include "dom/TextControl.h"
#include "html/HtmlTags.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace xgu::layout {
class LayoutBox;
}

namespace xgu::dom {

struct Attribute {
    Atom name; // lowercase
    std::string value;
};

class Element : public Node {
public:
    Element(Document* document, Atom tagName);
    ~Element() override;

    const Atom& tagName() const { return tagName_; }
    html::HtmlTag knownTag() const { return knownTag_; }
    // Uppercase, as the DOM reports it for HTML elements.
    std::string nodeName() const override;

    const Atom& id() const { return id_; }
    const std::vector<Atom>& classList() const { return classes_; }
    bool hasClass(const Atom& name) const;
    std::string className() const;
    void setClassName(std::string_view value);
    bool addClass(std::string_view name);
    bool removeClass(std::string_view name);
    bool toggleClass(std::string_view name);

    // --- interaction state ---------------------------------------------------
    // Set by the input router and read by the selector matcher for :hover,
    // :active, :focus, :focus-within and :focus-visible.
    enum State : uint8_t {
        kStateNone = 0,
        kStateHover = 1 << 0,
        kStateActive = 1 << 1,
        kStateFocus = 1 << 2,
        kStateFocusWithin = 1 << 3,
        kStateFocusVisible = 1 << 4, // only with kStateFocus
        // The placeholder came or went with the text of the control. Only told as a
        // change, never kept here: the text says it.
        kStatePlaceholder = 1 << 5,
    };

    uint8_t state() const { return state_; }
    bool hasState(uint8_t bits) const { return (state_ & bits) != 0; }
    // Returns true when the state actually changed. The style engine then decides
    // what that invalidates: nothing at all when no selector looks at the state.
    bool setState(uint8_t bits, bool on);

    const std::vector<Attribute>& attributes() const {
        refreshStyleAttribute();
        return attributes_;
    }
    bool hasAttribute(const Atom& name) const;
    const std::string* getAttribute(const Atom& name) const;
    std::string getAttributeOrEmpty(const Atom& name) const;
    void setAttribute(const Atom& name, std::string_view value);
    bool removeAttribute(const Atom& name);

    // Element children only, in tree order.
    std::vector<Element*> childElements() const;

    // --- style ---------------------------------------------------------------
    // Declarations of the style="" attribute (null when there are none).
    const css::DeclarationBlock* inlineStyle() const { return inlineStyle_.get(); }
    css::DeclarationBlock& ensureInlineStyle();
    // Tells that the declarations have changed. The style="" attribute is written
    // from them when somebody reads it: a script that animates an element changes
    // them every frame, and hardly ever reads the attribute.
    void syncInlineStyleAttribute();

    // Filled by css::StyleEngine; null until the first style recalculation.
    const css::ComputedStyle* computedStyle() const { return computedStyle_.get(); }
    // For whoever has to keep the style after the element moves on to another one.
    const RefPtr<css::ComputedStyle>& computedStyleRef() const { return computedStyle_; }
    void setComputedStyle(RefPtr<css::ComputedStyle> style) { computedStyle_ = std::move(style); }

    // --- ::before and ::after -------------------------------------------------
    // The style engine makes them for an element whose ::before or ::after has
    // content. They are no part of the DOM: no script or selector finds them,
    // and they have no document. Their parent is their element, so they inherit
    // from it, and layout and paint take them for its first and last child.
    Element* pseudoElement(css::PseudoElement which) const;
    Element& ensurePseudoElement(css::PseudoElement which);
    // The one that is shown: it has a style. Null otherwise.
    Element* shownPseudoElement(css::PseudoElement which) const;
    bool isPseudoElement() const { return pseudoKind_ != css::PseudoElement::None; }
    css::PseudoElement pseudoKind() const { return pseudoKind_; }
    // The element of a ::before or ::after; null for any other element, and once
    // the element has gone.
    Element* pseudoHost() const { return isPseudoElement() ? parentElement() : nullptr; }
    // What a ::before or ::after shows, as one text child.
    void setGeneratedText(std::string_view text);
    // The children the boxes are made of: ::before when it is shown, the
    // children in the DOM, and ::after.
    size_t boxChildCount() const;
    Node* boxChildAt(size_t index) const;

    // --- layout --------------------------------------------------------------
    // The box this element generated, or null when it has none. Owned by the
    // layout tree; a box registers itself here and clears the pointer when it
    // goes away, which makes looking one up free.
    layout::LayoutBox* layoutBox() const { return layoutBox_; }
    void setLayoutBox(layout::LayoutBox* box) { layoutBox_ = box; }

    // The scroll offset outlives the box: rebuilding the boxes, or hiding the
    // element and showing it again, must not send a list back to the top.
    float savedScrollLeft() const { return scrollLeft_; }
    float savedScrollTop() const { return scrollTop_; }
    void saveScroll(float left, float top) {
        scrollLeft_ = left;
        scrollTop_ = top;
    }

    // --- form controls -------------------------------------------------------
    bool isTextControl() const {
        return knownTag_ == html::HtmlTag::Input || knownTag_ == html::HtmlTag::Textarea;
    }
    // Editing state, created on first use for <input> and <textarea>.
    TextControl* textControl() const { return textControl_.get(); }
    TextControl& ensureTextControl();

    // --- <canvas> --------------------------------------------------------------
    // What it draws into, once a script asked for a context. Setting its width or
    // height attribute resets it.
    CanvasContext* canvasContext() const { return canvasContext_.get(); }
    void setCanvasContext(std::unique_ptr<CanvasContext> context);

    // A <script> runs once, and not at all when innerHTML brought it.
    bool scriptStarted() const { return scriptStarted_; }
    void setScriptStarted() { scriptStarted_ = true; }

    // What a <template> holds. It is no part of the document: nothing in it is shown,
    // found by a selector or run. Null for any other element.
    DocumentFragment* templateContent();
    const DocumentFragment* templateContent() const { return templateContent_.get(); }

    // Both are about the content in the case of a <template>.
    std::string innerHTML() const;
    // Replaces the children with the parsed fragment. Returns false on a parse error.
    bool setInnerHTML(std::string_view html);
    std::string outerHTML() const;

    // Closest ancestor-or-self matching the predicate; used by the event and
    // selector code.
    template <typename Predicate>
    Element* closest(Predicate predicate) {
        for (Element* element = this; element; element = element->parentElement()) {
            if (predicate(*element)) {
                return element;
            }
        }
        return nullptr;
    }

protected:
    void didConnect() override;
    void didDisconnect() override;

private:
    void attributeChanged(const Atom& name, std::string_view value);
    void updateIdFromAttribute(std::string_view value);
    void updateClassesFromAttribute(std::string_view value);
    void updateInlineStyleFromAttribute(std::string_view value);
    void refreshStyleAttribute() const;

    Atom tagName_;
    html::HtmlTag knownTag_;
    Atom id_;
    uint8_t state_ = kStateNone;
    std::vector<Atom> classes_;
    mutable std::vector<Attribute> attributes_;
    std::unique_ptr<css::DeclarationBlock> inlineStyle_;
    std::unique_ptr<TextControl> textControl_;
    std::unique_ptr<CanvasContext> canvasContext_;
    RefPtr<DocumentFragment> templateContent_;
    RefPtr<css::ComputedStyle> computedStyle_;
    // ::before and ::after, once there has been one.
    struct PseudoElements {
        RefPtr<Element> before;
        RefPtr<Element> after;
    };
    std::unique_ptr<PseudoElements> pseudoElements_;
    css::PseudoElement pseudoKind_ = css::PseudoElement::None;
    layout::LayoutBox* layoutBox_ = nullptr;
    float scrollLeft_ = 0.0f;
    float scrollTop_ = 0.0f;
    mutable bool styleAttributeStale_ = false;
    bool scriptStarted_ = false;
};

} // namespace xgu::dom
