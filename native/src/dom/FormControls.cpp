#include "dom/FormControls.h"

#include "dom/Document.h"
#include "dom/Element.h"

#include <algorithm>
#include <array>
#include <vector>

namespace xgu::dom {
namespace {

const Atom& checkedAttribute() {
    static const Atom atom("checked");
    return atom;
}

const Atom& nameAttribute() {
    static const Atom atom("name");
    return atom;
}

bool hasType(const Element& element, std::string_view wanted) {
    static const Atom typeAttribute("type");
    if (element.knownTag() != html::HtmlTag::Input) {
        return false;
    }
    const std::string* type = element.getAttribute(typeAttribute);
    return type && Atom(*type).equalsIgnoringCase(wanted);
}

bool isLabelable(const Element& element) {
    switch (element.knownTag()) {
    case html::HtmlTag::Input:
        return !hasType(element, "hidden");
    case html::HtmlTag::Textarea:
    case html::HtmlTag::Button:
        return true;
    default:
        return false;
    }
}

// Every radio button with the same name in the tree, in document order, and the
// given one among them.
std::vector<Element*> groupOf(const Element& radio) {
    const std::string* name = radio.getAttribute(nameAttribute());
    if (!name || name->empty()) {
        return {}; // without a name there is no group
    }
    const Node* root = &radio;
    while (root->parentNode()) {
        root = root->parentNode();
    }
    std::vector<Element*> group;
    forEachElement(const_cast<Node&>(*root), [&](Element& other) {
        if (isRadioButton(other) && other.getAttributeOrEmpty(nameAttribute()) == *name) {
            group.push_back(&other);
        }
    });
    return group;
}

} // namespace

bool isDisabledControl(const Element& element) {
    static const Atom disabledAttribute("disabled");
    switch (element.knownTag()) {
    case html::HtmlTag::Input:
    case html::HtmlTag::Textarea:
    case html::HtmlTag::Button:
        return element.hasAttribute(disabledAttribute);
    default:
        return false;
    }
}

bool canBeDisabled(const Element& element) {
    static const std::array<Atom, 4> others = {Atom("select"), Atom("option"), Atom("optgroup"), Atom("fieldset")};
    return element.isTextControl() || element.knownTag() == html::HtmlTag::Button ||
           std::find(others.begin(), others.end(), element.tagName()) != others.end();
}

bool canBeRequired(const Element& element) {
    static const Atom select("select");
    return element.isTextControl() || element.tagName() == select;
}

bool isRadioButton(const Element& element) { return hasType(element, "radio"); }

bool isCheckable(const Element& element) { return hasType(element, "checkbox") || isRadioButton(element); }

bool setChecked(Element& element, bool checked) {
    if (element.hasAttribute(checkedAttribute()) == checked) {
        return false;
    }
    if (!checked) {
        element.removeAttribute(checkedAttribute());
        return true;
    }
    if (isRadioButton(element)) {
        for (Element* other : groupOf(element)) {
            other->removeAttribute(checkedAttribute());
        }
    }
    element.setAttribute(checkedAttribute(), {});
    return true;
}

Element* checkedInGroup(const Element& radio) {
    for (Element* other : groupOf(radio)) {
        if (other != &radio && other->hasAttribute(checkedAttribute())) {
            return other;
        }
    }
    return nullptr;
}

Element* neighbourInGroup(Element& radio, bool backward) {
    const std::vector<Element*> group = groupOf(radio);
    const size_t count = group.size();
    const auto own = static_cast<size_t>(std::find(group.begin(), group.end(), &radio) - group.begin());
    for (size_t step = 1; step < count; ++step) {
        Element* other = group[(own + (backward ? count - step : step)) % count];
        if (!isDisabledControl(*other)) {
            return other;
        }
    }
    return nullptr;
}

Element* labelledControl(Element& label) {
    static const Atom forAttribute("for");
    if (const std::string* id = label.getAttribute(forAttribute)) {
        Element* target = label.document() ? label.document()->getElementById(*id) : nullptr;
        return target && isLabelable(*target) ? target : nullptr;
    }
    for (Element* element = nextElementInTreeOrder(&label, &label); element;
         element = nextElementInTreeOrder(element, &label)) {
        if (isLabelable(*element)) {
            return element;
        }
    }
    return nullptr;
}

} // namespace xgu::dom
