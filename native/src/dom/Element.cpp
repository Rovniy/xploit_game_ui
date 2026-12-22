#include "dom/Element.h"

#include "core/Log.h"
#include "dom/Document.h"
#include "dom/Serializer.h"
#include "html/LexborHtmlParser.h"

#include <algorithm>
#include <cctype>

namespace xgu::dom {
namespace {

const Atom& idAttribute() {
    static const Atom atom("id");
    return atom;
}

const Atom& classAttribute() {
    static const Atom atom("class");
    return atom;
}

const Atom& styleAttribute() {
    static const Atom atom("style");
    return atom;
}

bool isHtmlSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

std::vector<Atom> splitClasses(std::string_view value) {
    std::vector<Atom> result;
    size_t i = 0;
    while (i < value.size()) {
        while (i < value.size() && isHtmlSpace(value[i])) {
            ++i;
        }
        const size_t start = i;
        while (i < value.size() && !isHtmlSpace(value[i])) {
            ++i;
        }
        if (i > start) {
            Atom name(value.substr(start, i - start));
            if (std::find(result.begin(), result.end(), name) == result.end()) {
                result.push_back(name);
            }
        }
    }
    return result;
}

} // namespace

Element::Element(Document* document, Atom tagName)
    : Node(NodeType::Element, document), tagName_(tagName), knownTag_(html::tagFromAtom(tagName)) {
    // Born without a style, so the first pass that reaches it has to compute one.
    markDirty(kDirtyStyleSelf);
}

Element::~Element() {
    // A script may still hold the computed style of one.
    if (pseudoElements_) {
        for (Element* pseudo : {pseudoElements_->before.get(), pseudoElements_->after.get()}) {
            if (pseudo) {
                pseudo->setPseudoParent(nullptr);
            }
        }
    }
}

Element* Element::pseudoElement(css::PseudoElement which) const {
    if (!pseudoElements_) {
        return nullptr;
    }
    switch (which) {
    case css::PseudoElement::Before:
        return pseudoElements_->before.get();
    case css::PseudoElement::After:
        return pseudoElements_->after.get();
    default:
        return nullptr;
    }
}

Element& Element::ensurePseudoElement(css::PseudoElement which) {
    if (Element* existing = pseudoElement(which)) {
        return *existing;
    }
    if (!pseudoElements_) {
        pseudoElements_ = std::make_unique<PseudoElements>();
    }
    RefPtr<Element> pseudo =
        makeRef<Element>(nullptr, Atom(which == css::PseudoElement::Before ? "::before" : "::after"));
    pseudo->pseudoKind_ = which;
    // The text goes in before the pseudo-element has a parent, so that no flag
    // reaches the elements above.
    RefPtr<Text> text = makeRef<Text>(nullptr, "");
    pseudo->appendChild(*text);
    pseudo->clearDirty(0xFFFF);
    pseudo->setPseudoParent(this);
    Element& result = *pseudo;
    (which == css::PseudoElement::Before ? pseudoElements_->before : pseudoElements_->after) = std::move(pseudo);
    return result;
}

Element* Element::shownPseudoElement(css::PseudoElement which) const {
    Element* pseudo = pseudoElement(which);
    return pseudo && pseudo->computedStyle() ? pseudo : nullptr;
}

void Element::setGeneratedText(std::string_view text) {
    if (Node* child = firstChild(); child && child->isText()) {
        static_cast<Text*>(child)->setData(text);
    }
}

size_t Element::boxChildCount() const {
    if (!pseudoElements_) {
        return childCount();
    }
    return childCount() + (shownPseudoElement(css::PseudoElement::Before) ? 1 : 0) +
           (shownPseudoElement(css::PseudoElement::After) ? 1 : 0);
}

Node* Element::boxChildAt(size_t index) const {
    if (!pseudoElements_) {
        return childAt(index);
    }
    if (Element* before = shownPseudoElement(css::PseudoElement::Before)) {
        if (index == 0) {
            return before;
        }
        --index;
    }
    if (index < childCount()) {
        return childAt(index);
    }
    return index == childCount() ? shownPseudoElement(css::PseudoElement::After) : nullptr;
}

std::string Element::nodeName() const {
    std::string upper = tagName_.string();
    for (char& c : upper) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return upper;
}

bool Element::hasClass(const Atom& name) const {
    return std::find(classes_.begin(), classes_.end(), name) != classes_.end();
}

std::string Element::className() const { return getAttributeOrEmpty(classAttribute()); }

void Element::setClassName(std::string_view value) { setAttribute(classAttribute(), value); }

bool Element::addClass(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    const Atom atom(name);
    if (hasClass(atom)) {
        return false;
    }
    std::string value = className();
    if (!value.empty()) {
        value.push_back(' ');
    }
    value.append(name);
    setClassName(value);
    return true;
}

bool Element::removeClass(std::string_view name) {
    const Atom atom(name);
    if (!hasClass(atom)) {
        return false;
    }
    std::string value;
    for (const Atom& existing : classes_) {
        if (existing == atom) {
            continue;
        }
        if (!value.empty()) {
            value.push_back(' ');
        }
        value.append(existing.string());
    }
    setClassName(value);
    return true;
}

bool Element::toggleClass(std::string_view name) {
    if (hasClass(Atom(name))) {
        removeClass(name);
        return false;
    }
    addClass(name);
    return true;
}

bool Element::hasAttribute(const Atom& name) const { return getAttribute(name) != nullptr; }

void Element::refreshStyleAttribute() const {
    if (!styleAttributeStale_) {
        return;
    }
    styleAttributeStale_ = false;
    for (Attribute& attribute : attributes_) {
        if (attribute.name == styleAttribute()) {
            attribute.value = css::serializeDeclarations(*inlineStyle_);
        }
    }
}

const std::string* Element::getAttribute(const Atom& name) const {
    if (name == styleAttribute()) {
        refreshStyleAttribute();
    }
    for (const Attribute& attribute : attributes_) {
        if (attribute.name == name) {
            return &attribute.value;
        }
    }
    return nullptr;
}

std::string Element::getAttributeOrEmpty(const Atom& name) const {
    const std::string* value = getAttribute(name);
    return value ? *value : std::string();
}

void Element::setAttribute(const Atom& name, std::string_view value) {
    if (name == styleAttribute()) {
        refreshStyleAttribute();
    }
    bool found = false;
    for (Attribute& attribute : attributes_) {
        if (attribute.name == name) {
            if (attribute.value == value) {
                if (canvasContext_ && (name.view() == "width" || name.view() == "height")) {
                    // A page clears a canvas by setting its size, even to the size it had.
                    canvasContext_->reset(canvasSize(*this));
                }
                return;
            }
            attribute.value.assign(value);
            found = true;
            break;
        }
    }
    if (!found) {
        attributes_.push_back(Attribute{name, std::string(value)});
    }
    attributeChanged(name, value);
}

void Element::attributeChanged(const Atom& name, std::string_view value) {
    AttributeChange change{name};
    std::vector<Atom> oldClasses;
    const Atom oldId = id_;
    if (name == idAttribute()) {
        updateIdFromAttribute(value);
        change.oldId = &oldId;
    } else if (name == classAttribute()) {
        oldClasses = std::move(classes_);
        updateClassesFromAttribute(value);
        change.oldClasses = &oldClasses;
    } else if (name == styleAttribute()) {
        updateInlineStyleFromAttribute(value);
    } else if (canvasContext_ && (name.view() == "width" || name.view() == "height")) {
        canvasContext_->reset(canvasSize(*this));
    }
    if (Document* doc = document()) {
        doc->notifyAttributeChanged(*this, change);
    }
}

void Element::setCanvasContext(std::unique_ptr<CanvasContext> context) { canvasContext_ = std::move(context); }

bool Element::removeAttribute(const Atom& name) {
    const auto it = std::find_if(attributes_.begin(), attributes_.end(),
                                 [&](const Attribute& attribute) { return attribute.name == name; });
    if (it == attributes_.end()) {
        return false;
    }
    attributes_.erase(it);
    if (name == styleAttribute()) {
        styleAttributeStale_ = false;
    }
    attributeChanged(name, {});
    return true;
}

void Element::updateIdFromAttribute(std::string_view value) {
    const Atom newId = value.empty() ? Atom() : Atom(value);
    if (newId == id_) {
        return;
    }
    Document* doc = isConnected() ? document() : nullptr;
    if (doc && !id_.empty()) {
        doc->unregisterId(id_, *this);
    }
    id_ = newId;
    if (doc && !id_.empty()) {
        doc->registerId(id_, *this);
    }
}

void Element::updateClassesFromAttribute(std::string_view value) { classes_ = splitClasses(value); }

void Element::updateInlineStyleFromAttribute(std::string_view value) {
    if (value.empty()) {
        inlineStyle_.reset();
        return;
    }
    std::vector<std::string> warnings;
    inlineStyle_ = std::make_unique<css::DeclarationBlock>(css::parseDeclarationBlock(value, &warnings));
    for (const std::string& warning : warnings) {
        XGU_LOG_WARNING("style=\"\" of <%s>: %s", tagName().string().c_str(), warning.c_str());
    }
}

css::DeclarationBlock& Element::ensureInlineStyle() {
    if (!inlineStyle_) {
        inlineStyle_ = std::make_unique<css::DeclarationBlock>();
    }
    return *inlineStyle_;
}

void Element::syncInlineStyleAttribute() {
    if (!inlineStyle_ || inlineStyle_->empty()) {
        removeAttribute(styleAttribute());
        return;
    }
    const bool present = std::any_of(attributes_.begin(), attributes_.end(), [](const Attribute& attribute) {
        return attribute.name == styleAttribute();
    });
    if (!present) {
        attributes_.push_back(Attribute{styleAttribute(), {}});
    }
    styleAttributeStale_ = true;
    if (Document* doc = document()) {
        doc->notifyAttributeChanged(*this, AttributeChange{styleAttribute()});
    }
}

void Element::didConnect() {
    if (knownTag_ == html::HtmlTag::Script && !scriptStarted_ && document()) {
        document()->scriptInserted(*this);
    }
    if (!id_.empty()) {
        if (Document* doc = document()) {
            doc->registerId(id_, *this);
        }
    }
}

void Element::didDisconnect() {
    if (!id_.empty()) {
        if (Document* doc = document()) {
            doc->unregisterId(id_, *this);
        }
    }
}

TextControl& Element::ensureTextControl() {
    if (!textControl_) {
        textControl_ = std::make_unique<TextControl>(*this);
    }
    return *textControl_;
}

namespace {

// Whether a box takes the pointer in the same places with both styles, as far as the
// style decides that; the layout knows when the box itself moves. See HitMap.
bool sameHitArea(const css::ComputedStyle* before, const css::ComputedStyle* after, bool coversTheView) {
    if (!before || !after) {
        return before == after;
    }
    // <html> and <body> only count when they show.
    if (coversTheView && (before->backgroundColor.isTransparent() != after->backgroundColor.isTransparent() ||
                          before->hasBackgroundImage() != after->hasBackgroundImage())) {
        return false;
    }
    return before->display == after->display && before->pointerEvents == after->pointerEvents &&
           before->visibility == after->visibility && before->transform == after->transform &&
           before->transformOrigin == after->transformOrigin && before->clipPath == after->clipPath &&
           before->overflowX == after->overflowX && before->overflowY == after->overflowY;
}

} // namespace

void Element::setComputedStyle(RefPtr<css::ComputedStyle> style) {
    // A ::before or ::after has no document of its own.
    const Element* host = pseudoHost();
    Document* shownIn = host ? host->document() : document();
    if (shownIn && !sameHitArea(computedStyle_.get(), style.get(),
                                knownTag() == html::HtmlTag::Html || knownTag() == html::HtmlTag::Body)) {
        shownIn->noteHitAreas();
    }
    computedStyle_ = std::move(style);
}

bool Element::setState(uint8_t bits, bool on) {
    const uint8_t updated = on ? static_cast<uint8_t>(state_ | bits) : static_cast<uint8_t>(state_ & ~bits);
    if (updated == state_) {
        return false;
    }
    const auto changed = static_cast<uint8_t>(state_ ^ updated);
    state_ = updated;
    if (Document* doc = document()) {
        doc->notifyStateChanged(*this, changed);
    }
    return true;
}

std::vector<Element*> Element::childElements() const {
    std::vector<Element*> result;
    for (size_t i = 0; i < childCount(); ++i) {
        Node* child = childAt(i);
        if (child->isElement()) {
            result.push_back(static_cast<Element*>(child));
        }
    }
    return result;
}

DocumentFragment* Element::templateContent() {
    if (knownTag_ == html::HtmlTag::Template && !templateContent_ && document()) {
        templateContent_ = document()->createDocumentFragment();
    }
    return templateContent_.get();
}

std::string Element::innerHTML() const {
    return templateContent_ ? serializeChildren(*templateContent_) : serializeChildren(*this);
}

std::string Element::outerHTML() const { return serializeNode(*this); }

bool Element::setInnerHTML(std::string_view htmlText) {
    Document* doc = document();
    if (!doc) {
        return false;
    }
    html::LexborHtmlParser parser;
    RefPtr<DocumentFragment> fragment = parser.parseFragment(htmlText, *this, *doc);
    if (!fragment) {
        return false;
    }
    Node& target = templateContent() ? static_cast<Node&>(*templateContent()) : *this;
    target.removeAllChildren();
    bool complete = true;
    while (Node* child = fragment->firstChild()) {
        if (!target.appendChild(*child)) {
            child->remove(); // from the fragment, or this never ends
            complete = false;
        }
    }
    if (!complete) {
        XGU_LOG_WARNING("dom: innerHTML of <%s>: what would be nested more than %zu deep is left out",
                        tagName().string().c_str(), kMaxDepth);
    }
    return true;
}

} // namespace xgu::dom
