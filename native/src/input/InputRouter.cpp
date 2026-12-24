#include "input/InputRouter.h"

#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/EventTarget.h"
#include "dom/FormControls.h"
#include "dom/TextControl.h"
#include "html/HtmlTags.h"
#include "text/InlineContent.h"
#include "input/ElementGeometry.h"
#include "input/HitTester.h"
#include "layout/LayoutEngine.h"
#include "layout/Scrollbars.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

namespace xgu::input {
namespace {

using dom::Element;

// Two clicks within this window at nearly the same place make a dblclick.
constexpr double kDoubleClickSeconds = 0.5;
constexpr float kDoubleClickSlopPx = 4.0f;

// How long a key that is already up may wait for its character. The host sends
// both in the same frame, and nobody types the same letter twice this fast.
constexpr double kTypedTextGraceSeconds = 0.05;

// How often a listener of `navbeforefocus` may navigate from inside of the event, to
// send the focus another way. One that always does so would never end.
constexpr int kDeepestNavigation = 8;

// Past the end of any line.
constexpr float kFarRight = 1.0e6f;

const Atom& hrefAttribute() {
    static const Atom atom("href");
    return atom;
}

const Atom& tabIndexAttribute() {
    static const Atom atom("tabindex");
    return atom;
}

bool isFocusable(const Element& element) {
    if (dom::isDisabledControl(element)) {
        return false;
    }
    switch (element.knownTag()) {
    case html::HtmlTag::Input:
    case html::HtmlTag::Textarea:
    case html::HtmlTag::Button:
        return true;
    case html::HtmlTag::A:
        return element.hasAttribute(hrefAttribute());
    default:
        return element.hasAttribute(tabIndexAttribute());
    }
}

// The position in the tab order: 0 for document order, negative for an element
// that Tab skips.
int tabIndexOf(const Element& element) {
    const std::string* value = element.getAttribute(tabIndexAttribute());
    int index = 0;
    if (value) {
        std::from_chars(value->data(), value->data() + value->size(), index);
    }
    return index;
}

// Needs up to date styles. An element in a hidden subtree keeps the style it had, so
// the ancestors are asked as well.
bool isShown(const Element& element) {
    for (const Element* current = &element; current; current = current->parentElement()) {
        const css::ComputedStyle* style = current->computedStyle();
        if (!style || style->display == css::Display::None) {
            return false;
        }
    }
    return element.computedStyle()->visibility == css::Visibility::Visible;
}

bool canHoldFocus(const Element& element) {
    return element.isConnected() && isFocusable(element) && isShown(element);
}

// Whether Tab and the directions of a gamepad stop at the element.
bool isStop(const Element& element) {
    return isFocusable(element) && isShown(element) && tabIndexOf(element) >= 0;
}

// An <input> that is clicked rather than typed into.
bool isButtonInput(const Element& element) {
    const dom::TextControl* control = element.textControl();
    return element.knownTag() == html::HtmlTag::Input && control && !control->acceptsText() &&
           !dom::isCheckable(element);
}

bool isLink(const Element& element) {
    return element.knownTag() == html::HtmlTag::A && element.hasAttribute(hrefAttribute());
}

bool enterClicks(const Element& element) {
    return element.knownTag() == html::HtmlTag::Button || isLink(element) || isButtonInput(element);
}

bool spaceClicks(const Element& element) {
    return element.knownTag() == html::HtmlTag::Button || dom::isCheckable(element) || isButtonInput(element);
}

bool isSpaceKey(const InputEvent& event) { return event.key == " " || event.code == "Space"; }

// The key of a shortcut such as Ctrl+C: the one that types `letter`. In a layout without
// Latin letters it is the one that is there on an English keyboard, as in a browser.
bool isLetterKey(const InputEvent& event, char letter) {
    const auto isLetter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    if (event.key.size() == 1 && isLetter(event.key[0])) {
        return (event.key[0] | 0x20) == letter;
    }
    return event.code.size() == 4 && event.code.compare(0, 3, "Key") == 0 && (event.code[3] | 0x20) == letter;
}

// The clipboard of Windows ends its lines with \r\n, and the value of a <textarea> with \n.
std::string withPlainLineEnds(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\r') {
            result.push_back(text[i]);
        } else if (i + 1 == text.size() || text[i + 1] != '\n') {
            result.push_back('\n');
        }
    }
    return result;
}

// The elements a click does something to by itself. The innermost one decides: a
// link inside a label is followed, and the label does nothing.
bool reactsToClick(const Element& element) {
    switch (element.knownTag()) {
    case html::HtmlTag::Input:
    case html::HtmlTag::Textarea:
    case html::HtmlTag::Button:
    case html::HtmlTag::Label:
        return true;
    default:
        return isLink(element);
    }
}

// Length in bytes of the UTF-8 sequence that starts with `lead`.
size_t utf8Length(char lead) {
    const auto byte = static_cast<unsigned char>(lead);
    return byte < 0x80 ? 1 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
}

// Whether a key value is the character the key types ("a", "Ж", " ") and not the
// name of a key ("Enter", "F5").
bool isCharacter(const std::string& key) {
    return !key.empty() && static_cast<unsigned char>(key[0]) >= 0x20 && key.size() <= utf8Length(key[0]);
}

// The element and its ancestors, deepest first.
std::vector<Element*> chainOf(Element* element) {
    std::vector<Element*> chain;
    for (Element* current = element; current; current = current->parentElement()) {
        chain.push_back(current);
    }
    return chain;
}

bool chainContains(const std::vector<Element*>& chain, const Element* element) {
    return std::find(chain.begin(), chain.end(), element) != chain.end();
}

// Deepest element that is an ancestor-or-self of both, or null.
Element* commonAncestor(Element* a, Element* b) {
    if (!a || !b) {
        return nullptr;
    }
    const std::vector<Element*> chain = chainOf(a);
    for (Element* current = b; current; current = current->parentElement()) {
        if (chainContains(chain, current)) {
            return current;
        }
    }
    return nullptr;
}

} // namespace

InputRouter::InputRouter(dom::Document& document, layout::LayoutEngine& layout)
    : document_(document), layout_(layout) {}

InputRouter::~InputRouter() {
    reset();
    if (document_.focusController() == this) {
        document_.setFocusController(nullptr);
    }
    if (document_.elementStateProvider() == this) {
        document_.setElementStateProvider(nullptr);
    }
}

void InputRouter::subtreeWillDetach(dom::Node& subtree) {
    const auto isRemoved = [&subtree](Element* element) {
        return element && subtree.contains(*element);
    };
    // Removal is not a blur/change dispatch: script must not re-enter removeChild.
    // Clear ancestor states before detachment, including :focus-within outside it.
    if (isRemoved(focused_)) {
        for (Element* element : chainOf(focused_)) {
            element->setState(Element::kStateFocus | Element::kStateFocusWithin | Element::kStateFocusVisible, false);
        }
        focused_ = nullptr;
        loseFocus();
    }
    if (isRemoved(leftFocus_)) {
        leftFocus_ = nullptr;
    }
    // The pointer is still over what the subtree was in, so that stays hovered and
    // active: a list that is filled anew under a resting pointer is not entered a second
    // time, and no :hover style of the panel around it starts over. What is under the
    // pointer now is found once the page is laid out, see refreshHover().
    if (isRemoved(hovered_)) {
        Element* around = subtree.parentElement();
        for (Element* element = hovered_; element && element != around; element = element->parentElement()) {
            element->setState(Element::kStateHover, false);
        }
        hovered_ = around;
    }
    std::erase_if(activeChain_, [&isRemoved](Element* element) {
        return isRemoved(element) && (element->setState(Element::kStateActive, false), true);
    });
    if (isRemoved(pressTarget_)) {
        pressTarget_ = nullptr;
        clickCount_ = 0;
        lastClickTime_ = -1.0;
    }
    if (isRemoved(draggingIn_)) {
        draggingIn_ = nullptr;
    }
    if (isRemoved(spaceTarget_)) {
        spaceTarget_ = nullptr;
        setActiveChain(nullptr); // the release of the key has nowhere to go
    }
    if (isRemoved(draggedBar_.element)) {
        draggedBar_ = {};
    }
    if (isRemoved(activeBar_.element)) {
        setActiveScrollbar({}); // a box that is only moved in the page is kept
    }
}

void InputRouter::reset() {
    for (Element* element : chainOf(hovered_)) {
        element->setState(Element::kStateHover, false);
    }
    for (Element* element : activeChain_) {
        element->setState(Element::kStateActive, false);
    }
    for (Element* element : chainOf(focused_)) {
        element->setState(Element::kStateFocus | Element::kStateFocusWithin | Element::kStateFocusVisible, false);
    }
    hovered_ = nullptr;
    focused_ = nullptr;
    focusArea_.reset();
    lostFocus_.reset();
    leftFocus_ = nullptr;
    pressTarget_ = nullptr;
    captured_ = false;
    draggingIn_ = nullptr;
    spaceTarget_ = nullptr;
    activeBar_ = {};
    draggedBar_ = {};
    activeChain_.clear();
    clickCount_ = 0;
    lastClickTime_ = -1.0;
    hasLastPosition_ = false;
    pointerInside_ = false;
    typingKeys_.clear();
    keyboardModality_ = true;
}

bool InputRouter::isHovered(const Element& element) const { return element.hasState(Element::kStateHover); }
bool InputRouter::isActive(const Element& element) const { return element.hasState(Element::kStateActive); }
bool InputRouter::isFocused(const Element& element) const { return element.hasState(Element::kStateFocus); }
bool InputRouter::isFocusWithin(const Element& element) const {
    return element.hasState(Element::kStateFocus | Element::kStateFocusWithin);
}
bool InputRouter::isFocusVisible(const Element& element) const {
    return element.hasState(Element::kStateFocusVisible);
}

Element* InputRouter::hitTestAt(float x, float y) {
    document_.updateLayout();
    layout::LayoutBox* root = layout_.root();
    Element* hit = root ? hitTest(*root, x, y).element : nullptr;
    return hit && hit->isConnected() ? hit : nullptr;
}

bool InputRouter::fire(Element& target, const Atom& type, dom::EventCategory category, bool bubbles, bool cancelable,
                       const InputEvent& source, Element* relatedTarget, int32_t detail) {
    if (!dom::hasListenerOnPath(target, type)) {
        return true;
    }
    RefPtr<dom::Event> event = makeRef<dom::Event>(type, category, bubbles, cancelable);
    event->modifiers = source.modifiers;
    event->clientX = source.x;
    event->clientY = source.y;
    event->button = source.button;
    event->buttons = source.buttons;
    event->detail = detail;
    event->deltaX = source.deltaX;
    event->deltaY = source.deltaY;
    event->key = source.key;
    event->code = source.code;
    event->repeat = source.repeat;
    event->setRelatedTarget(relatedTarget);
    if (hasLastPosition_) {
        event->movementX = source.x - lastX_;
        event->movementY = source.y - lastY_;
    }
    return dom::dispatchEvent(target, *event);
}

InputEvent InputRouter::syntheticEvent() const {
    InputEvent event;
    event.time = now_;
    return event;
}

Element* InputRouter::focusableFor(Element* element) {
    for (Element* current = element; current; current = current->parentElement()) {
        if (isFocusable(*current)) {
            return current;
        }
    }
    return nullptr;
}

bool InputRouter::setFocus(Element* element) {
    if (element == focused_) {
        return false;
    }
    std::optional<layout::Rect> area;
    if (element) {
        document_.updateLayout(); // a script may have shown it a moment ago
        if (!canHoldFocus(*element)) {
            return false;
        }
        area = boundingClientRect(*element);
    }
    if (spaceTarget_) {
        spaceTarget_ = nullptr;
        setActiveChain(nullptr);
    }
    Element* previous = focused_;
    // Keep both alive across the dispatches: a listener may detach either.
    RefPtr<Element> keepPrevious(previous);
    RefPtr<Element> keepNext(element);

    for (Element* node : chainOf(previous)) {
        node->setState(node == previous
                           ? (Element::kStateFocus | Element::kStateFocusWithin | Element::kStateFocusVisible)
                           : Element::kStateFocusWithin,
                       false);
    }
    // Nothing has the focus while the old element hears about it. A listener that
    // puts it somewhere itself, like back, then has the last word.
    focused_ = nullptr;

    const InputEvent synthetic = syntheticEvent();
    if (previous) {
        if (dom::TextControl* control = previous->textControl(); control && control->changedSinceCommit()) {
            control->markCommitted();
            fire(*previous, dom::eventNames::change(), dom::EventCategory::Plain, true, false, synthetic);
        }
        fire(*previous, dom::eventNames::blur(), dom::EventCategory::Focus, false, false, synthetic, element);
        fire(*previous, dom::eventNames::focusout(), dom::EventCategory::Focus, true, false, synthetic, element);
    }
    if (!element || focused_ || !element->isConnected()) {
        return true;
    }
    focused_ = element;
    focusArea_ = area;
    lostFocus_.reset();
    leftFocus_ = nullptr;
    // As browsers guess it: after a key, or before any input, the player wants to
    // see where the focus is; after a press of the pointer only in a text field.
    const bool visible = keyboardModality_ || element->isTextControl();
    for (Element* node : chainOf(element)) {
        node->setState(node == element ? (Element::kStateFocus | Element::kStateFocusWithin |
                                          (visible ? Element::kStateFocusVisible : Element::kStateNone))
                                       : Element::kStateFocusWithin,
                       true);
    }
    fire(*element, dom::eventNames::focus(), dom::EventCategory::Focus, false, false, synthetic, previous);
    if (focused_ == element) {
        fire(*element, dom::eventNames::focusin(), dom::EventCategory::Focus, true, false, synthetic, previous);
    }
    return true;
}

bool InputRouter::setFocusFromHost(Element* element) {
    keyboardModality_ = true;
    if (element && element == focused_) {
        return element->setState(Element::kStateFocusVisible, true);
    }
    return setFocus(element);
}

bool InputRouter::refreshFocus() {
    if (!focused_) {
        return false;
    }
    if (canHoldFocus(*focused_)) {
        focusArea_ = boundingClientRect(*focused_);
        return false;
    }
    setFocus(nullptr);
    if (!focused_) { // a listener of `blur` may have found it a new place
        loseFocus();
    }
    return true;
}

bool InputRouter::updateHover(Element* target, const InputEvent& event) {
    if (target == hovered_) {
        return false;
    }
    Element* previous = hovered_;
    RefPtr<Element> keepPrevious(previous);
    RefPtr<Element> keepTarget(target);

    const std::vector<Element*> oldChain = chainOf(previous);
    const std::vector<Element*> newChain = chainOf(target);
    // Listeners can remove whole ancestors, not just the event target.
    std::vector<RefPtr<Element>> keepChains;
    keepChains.reserve(oldChain.size() + newChain.size());
    for (Element* element : oldChain) keepChains.emplace_back(element);
    for (Element* element : newChain) keepChains.emplace_back(element);
    hovered_ = target;

    for (Element* element : oldChain) {
        if (!chainContains(newChain, element)) {
            element->setState(Element::kStateHover, false);
        }
    }
    for (Element* element : newChain) {
        element->setState(Element::kStateHover, true);
    }

    // mouseout/mouseover bubble and carry the other side as relatedTarget;
    // mouseleave/mouseenter do not bubble and fire once per element left/entered.
    if (previous) {
        fire(*previous, dom::eventNames::mouseout(), dom::EventCategory::Mouse, true, false, event, target);
    }
    for (Element* element : oldChain) {
        if (!chainContains(newChain, element)) {
            fire(*element, dom::eventNames::mouseleave(), dom::EventCategory::Mouse, false, false, event, target);
        }
    }
    if (target) {
        fire(*target, dom::eventNames::mouseover(), dom::EventCategory::Mouse, true, false, event, previous);
    }
    // Outermost first, as the DOM specifies for mouseenter.
    for (auto it = newChain.rbegin(); it != newChain.rend(); ++it) {
        if (!chainContains(oldChain, *it)) {
            fire(**it, dom::eventNames::mouseenter(), dom::EventCategory::Mouse, false, false, event, previous);
        }
    }
    return true;
}

bool InputRouter::setActiveChain(Element* target) {
    bool changed = false;
    const std::vector<Element*> chain = chainOf(target);
    for (Element* element : activeChain_) {
        if (!chainContains(chain, element)) {
            changed |= element->setState(Element::kStateActive, false);
        }
    }
    for (Element* element : chain) {
        changed |= element->setState(Element::kStateActive, true);
    }
    activeChain_ = chain;
    return changed;
}

void InputRouter::endPress() {
    setActiveChain(nullptr);
    pressTarget_ = nullptr;
    draggingIn_ = nullptr;
    captured_ = false;
}

bool InputRouter::handleMouseMove(const InputEvent& event) {
    bool changed = false;
    if (draggedBar_) {
        if (!hostReportsButtons_ || event.buttons != 0) {
            rememberPosition(event);
            return dragScrollbar(event.x, event.y);
        }
        changed |= endScrollbarDrag(); // released where the host could not see it
    }
    if (captured_ && hostReportsButtons_ && event.buttons == 0) {
        endPress(); // released where the host could not see it
        changed = true;
    }
    Element* hit = hitTestAt(event.x, event.y);
    Element* target = hit ? hit : captured_ ? document_.documentElement() : nullptr;
    RefPtr<Element> keepTarget(target);
    changed |= updateHover(hit, event);
    changed |= setActiveScrollbar(captured_ ? ScrollbarHit{} : scrollbarAt(hit, event.x, event.y));
    if (draggingIn_) {
        RefPtr<Element> control(draggingIn_);
        placeCaretAt(*control, event.x, event.y, true);
        revealCaret(*control);
        changed = true;
    }
    if (target && dom::hasListenerOnPath(*target, dom::eventNames::mousemove())) {
        fire(*target, dom::eventNames::mousemove(), dom::EventCategory::Mouse, true, true, event);
        changed = true;
    }
    rememberPosition(event);
    return changed;
}

void InputRouter::rememberPosition(const InputEvent& event) {
    lastX_ = event.x;
    lastY_ = event.y;
    hasLastPosition_ = true;
    pointerInside_ = true;
}

bool InputRouter::refreshHover() {
    if (!pointerInside_ || captured_) {
        return false;
    }
    InputEvent event = syntheticEvent();
    event.x = lastX_;
    event.y = lastY_;
    Element* hit = hitTestAt(lastX_, lastY_);
    RefPtr<Element> keepHit(hit);
    const bool changed = updateHover(hit, event);
    return setActiveScrollbar(scrollbarAt(hit, lastX_, lastY_)) || changed;
}

namespace {

// The anonymous box holding a control's text, or null.
layout::LayoutBox* textBoxOf(const Element& control) {
    const layout::LayoutBox* box = control.layoutBox();
    if (!box) {
        return nullptr;
    }
    for (const std::unique_ptr<layout::LayoutBox>& child : box->children()) {
        if (child->inlineContent()) {
            return child.get();
        }
    }
    return nullptr;
}

} // namespace

void InputRouter::placeCaretAt(Element& element, float x, float y, bool extend) {
    dom::TextControl* control = element.textControl();
    if (!control) {
        return;
    }
    document_.updateLayout();
    layout::LayoutBox* textBox = textBoxOf(element);
    SkMatrix toContent;
    if (!textBox || control->showingPlaceholder() ||
        !contentToView(*element.layoutBox()).invert(&toContent)) {
        control->collapseTo(0);
        return;
    }
    const SkPoint point = toContent.mapPoint(SkPoint::Make(x, y));
    const layout::Rect origin = textBox->contentBox();
    const size_t offset = textBox->inlineContent()->offsetAtPoint(point.x() - origin.x, point.y() - origin.y);
    control->moveTo(offset, extend);
    element.markDirty(dom::kDirtyPaintSelf);
}

void InputRouter::revealCaret(Element& element) {
    document_.updateLayout();
    const dom::TextControl* control = element.textControl();
    layout::LayoutBox* box = element.layoutBox();
    layout::LayoutBox* textBox = control ? textBoxOf(element) : nullptr;
    if (!textBox || control->showingPlaceholder()) {
        return;
    }
    const layout::Rect viewport = box->paddingBox();
    const layout::Rect origin = textBox->contentBox();
    const layout::Rect caret = textBox->inlineContent()->caretRect(control->caret());
    // The caret keeps the distance of the padding to the edges.
    const float left = origin.x + caret.x - viewport.x - box->paddingEdge(css::kLeft);
    const float right = origin.x + caret.x + std::max(1.0f, caret.width) - viewport.x + box->paddingEdge(css::kRight);
    const float top = origin.y + caret.y - viewport.y - box->paddingEdge(css::kTop);
    const float bottom = origin.y + caret.y + caret.height - viewport.y + box->paddingEdge(css::kBottom);
    const float scrollLeft = std::min(std::max(box->scrollLeft(), right - viewport.width), left);
    const float scrollTop = std::min(std::max(box->scrollTop(), bottom - viewport.height), top);
    if (box->setScroll(scrollLeft, scrollTop)) {
        element.markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
    }
}

bool InputRouter::mayEdit(Element& element, const InputEvent& event, const char* inputType) {
    if (!dom::hasListenerOnPath(element, dom::eventNames::beforeinput())) {
        return true;
    }
    RefPtr<dom::Event> fired =
        makeRef<dom::Event>(dom::eventNames::beforeinput(), dom::EventCategory::Input, true, true);
    fired->data = event.text;
    fired->inputType = inputType;
    return dom::dispatchEvent(element, *fired) && element.isConnected();
}

void InputRouter::afterEdit(Element& element, const InputEvent& event, const char* inputType) {
    element.markDirty(dom::kDirtyText | dom::kDirtyPaintSelf);
    if (dom::hasListenerOnPath(element, dom::eventNames::input())) {
        RefPtr<dom::Event> fired =
            makeRef<dom::Event>(dom::eventNames::input(), dom::EventCategory::Input, true, false);
        fired->data = event.text;
        fired->inputType = inputType;
        dom::dispatchEvent(element, *fired);
    }
    if (element.isConnected()) {
        revealCaret(element);
    }
}

bool InputRouter::moveCaretWithKey(Element& element, const InputEvent& event) {
    dom::TextControl& control = *element.textControl();
    const bool extend = event.modifiers.shift;
    const bool ctrl = event.modifiers.ctrl;
    const bool isEdge = event.key == "Home" || event.key == "End";
    const bool isVertical = event.key == "ArrowUp" || event.key == "ArrowDown";

    if (event.key == "ArrowLeft") {
        ctrl ? control.moveWordLeft(extend) : control.moveLeft(extend);
    } else if (event.key == "ArrowRight") {
        ctrl ? control.moveWordRight(extend) : control.moveRight(extend);
    } else if (isEdge || isVertical) {
        const bool backward = event.key == "Home" || event.key == "ArrowUp";
        document_.updateLayout();
        layout::LayoutBox* textBox = textBoxOf(element);
        if (!control.isMultiline() || (isEdge && ctrl) || !textBox) {
            backward ? control.moveToStart(extend) : control.moveToEnd(extend);
        } else {
            text::InlineContent& content = *textBox->inlineContent();
            const std::u16string& text = control.text();
            const layout::Rect caret = content.caretRect(control.caret());
            if (isVertical) {
                const float y = caret.y + caret.height * (backward ? -0.5f : 1.5f);
                if (y < 0.0f) {
                    control.moveToStart(extend);
                } else if (y > textBox->contentBox().height) {
                    control.moveToEnd(extend);
                } else {
                    control.moveTo(content.offsetAtPoint(caret.x, y), extend);
                }
            } else {
                // The edge of the line as it is shown, which may be wrapped, but
                // never past the line break the paragraph counts as part of it.
                const float y = caret.y + caret.height * 0.5f;
                if (backward) {
                    const size_t previous = control.caret() > 0 ? text.rfind(u'\n', control.caret() - 1)
                                                                : std::u16string::npos;
                    const size_t lineStart = previous == std::u16string::npos ? 0 : previous + 1;
                    control.moveTo(std::max(lineStart, content.offsetAtPoint(0.0f, y)), extend);
                } else {
                    const size_t lineEnd = std::min(text.find(u'\n', control.caret()), text.size());
                    control.moveTo(std::min(lineEnd, content.offsetAtPoint(kFarRight, y)),
                                   extend);
                }
            }
        }
    } else {
        return false;
    }
    element.markDirty(dom::kDirtyPaintSelf);
    revealCaret(element);
    return true;
}

bool InputRouter::editWithKey(Element& element, const InputEvent& event) {
    dom::TextControl* control = element.textControl();
    if (!control || !control->acceptsText()) {
        return false;
    }
    const bool ctrl = event.modifiers.ctrl;

    if (ctrl && !event.modifiers.alt && isLetterKey(event, 'a')) {
        control->selectAll();
        element.markDirty(dom::kDirtyPaintSelf);
        return true;
    }
    if (moveCaretWithKey(element, event)) {
        return true;
    }
    if (!control->isEditable()) {
        return false; // read-only: the text can be selected, and that is all
    }
    if (event.key == "Backspace" || event.key == "Delete") {
        const bool backward = event.key == "Backspace";
        const char* const inputType = ctrl ? (backward ? "deleteWordBackward" : "deleteWordForward")
                                           : (backward ? "deleteContentBackward" : "deleteContentForward");
        InputEvent probe = event;
        probe.text.clear();
        if (!mayEdit(element, probe, inputType)) {
            return true;
        }
        const bool edited = ctrl       ? (backward ? control->deleteWordBackward() : control->deleteWordForward())
                            : backward ? control->deleteBackward()
                                       : control->deleteForward();
        if (edited) {
            afterEdit(element, probe, inputType);
        }
        return true;
    }
    if (event.key == "Enter") {
        if (control->isMultiline()) {
            InputEvent insertion = event;
            insertion.text = "\n";
            if (!mayEdit(element, insertion, "insertText")) {
                return true;
            }
            if (control->insertText(u"\n")) {
                afterEdit(element, insertion, "insertText");
            }
            return true;
        }
        // A single-line field commits on Enter, as browsers do.
        if (control->changedSinceCommit()) {
            control->markCommitted();
            fire(element, dom::eventNames::change(), dom::EventCategory::Plain, true, false, event);
        }
        return false; // the page still sees keydown
    }
    return false;
}

bool InputRouter::handleClipboardKey(Element& target, const InputEvent& event) {
    if (!event.modifiers.ctrl || event.modifiers.alt || event.modifiers.meta) {
        return false; // with Alt it is AltGr, which types something
    }
    if (isLetterKey(event, 'v')) {
        paste(target, event);
        return true;
    }
    const bool cut = isLetterKey(event, 'x');
    if (event.modifiers.shift || !(cut || isLetterKey(event, 'c'))) {
        return false;
    }
    copySelection(target, event, cut);
    return true;
}

void InputRouter::copySelection(Element& target, const InputEvent& event, bool cut) {
    const auto write = [this](std::string_view text) {
        if (writeClipboard_) {
            writeClipboard_(text);
        }
    };
    const Atom& type = cut ? dom::eventNames::cut() : dom::eventNames::copy();
    if (dom::hasListenerOnPath(target, type)) {
        RefPtr<dom::Event> fired = makeRef<dom::Event>(type, dom::EventCategory::Clipboard, true, true);
        const RefPtr<dom::ClipboardData> chosen = makeRef<dom::ClipboardData>();
        fired->clipboardData = chosen;
        const bool allowed = dom::dispatchEvent(target, *fired);
        chosen->readOnly = true;
        if (!allowed) {
            if (chosen->text) {
                write(*chosen->text);
            }
            return;
        }
    }
    dom::TextControl* control = &target == focused_ && target.isConnected() ? target.textControl() : nullptr;
    if (!control || !control->acceptsText() || control->isPassword() || !control->hasSelection() ||
        (cut && !control->isEditable())) {
        return;
    }
    const size_t start = control->selectionStart();
    write(dom::utf16ToUtf8(std::u16string_view(control->text()).substr(start, control->selectionEnd() - start)));
    if (!cut) {
        return;
    }
    InputEvent deletion = event;
    deletion.text.clear();
    if (mayEdit(target, deletion, "deleteByCut") && control->deleteSelection()) {
        afterEdit(target, deletion, "deleteByCut");
    }
}

void InputRouter::paste(Element& target, const InputEvent& event) {
    if (dom::hasListenerOnPath(target, dom::eventNames::paste())) {
        RefPtr<dom::Event> fired =
            makeRef<dom::Event>(dom::eventNames::paste(), dom::EventCategory::Clipboard, true, true);
        fired->clipboardData = makeRef<dom::ClipboardData>();
        fired->clipboardData->readOnly = true;
        if (!event.text.empty()) {
            fired->clipboardData->text = event.text;
        }
        if (!dom::dispatchEvent(target, *fired)) {
            return;
        }
    }
    dom::TextControl* control = &target == focused_ && target.isConnected() ? target.textControl() : nullptr;
    if (!control || !control->isEditable() || event.text.empty()) {
        return;
    }
    InputEvent insertion = event;
    insertion.text = withPlainLineEnds(event.text);
    if (mayEdit(target, insertion, "insertFromPaste") && control->insertText(dom::utf8ToUtf16(insertion.text))) {
        afterEdit(target, insertion, "insertFromPaste");
    }
}

void InputRouter::countClick(const InputEvent& event) {
    const bool nearLast = std::fabs(event.x - lastClickX_) <= kDoubleClickSlopPx &&
                          std::fabs(event.y - lastClickY_) <= kDoubleClickSlopPx;
    if (lastClickTime_ >= 0.0 && event.time - lastClickTime_ <= kDoubleClickSeconds && nearLast &&
        event.button == lastClickButton_) {
        ++clickCount_;
    } else {
        clickCount_ = 1;
    }
    lastClickTime_ = event.time;
    lastClickButton_ = event.button;
    lastClickX_ = event.x;
    lastClickY_ = event.y;
}

bool InputRouter::handleMouseDown(const InputEvent& event) {
    keyboardModality_ = false;
    lostFocus_.reset();
    leftFocus_ = nullptr;
    Element* target = hitTestAt(event.x, event.y);
    RefPtr<Element> keepTarget(target);
    rememberPosition(event);
    updateHover(target, event);
    if (target && !target->isConnected()) {
        return true;
    }
    const bool primary = event.button == dom::kMouseButtonLeft;
    if (draggedBar_) {
        if (!primary) {
            return true; // the thumb has the pointer until its button goes up
        }
        endScrollbarDrag(); // its release was lost
    }
    if (primary && !captured_) {
        if (const ScrollbarHit bar = scrollbarAt(target, event.x, event.y)) {
            // The thumb is taken where it was pressed, so it does not jump.
            const layout::LayoutBox* box = layout_.boxFor(*bar.element);
            const layout::Scrollbars bars = layout::scrollbarsOf(*box);
            const bool vertical = bar.bar == layout::LayoutBox::kScrollbarVertical;
            SkMatrix toBox;
            const SkPoint point = boxToView(*box).invert(&toBox) ? toBox.mapPoint(SkPoint::Make(event.x, event.y))
                                                                 : SkPoint::Make(event.x, event.y);
            grabOffset_ = vertical ? point.y() - bars.vertical->thumb.y : point.x() - bars.horizontal->thumb.x;
            draggedBar_ = bar;
            hostReportsButtons_ = event.buttons != 0;
            setActiveScrollbar(bar);
            return true;
        }
    }
    if (captured_ && pressButton_ == dom::kMouseButtonLeft && !primary) {
        // Another button during a drag does not take the drag over.
        if (target) {
            fire(*target, dom::eventNames::mousedown(), dom::EventCategory::Mouse, true, true, event);
        }
        return true;
    }
    draggingIn_ = nullptr;
    captured_ = target != nullptr;
    pressButton_ = event.button;
    hostReportsButtons_ = event.buttons != 0;
    pressTarget_ = target;
    countClick(event);
    const int32_t clickCount = clickCount_;
    setActiveChain(target);

    bool defaultAllowed = true;
    if (target) {
        defaultAllowed = fire(*target, dom::eventNames::mousedown(), dom::EventCategory::Mouse, true, true, event,
                              nullptr, clickCount);
    }
    if (defaultAllowed && primary && (!target || target->isConnected())) {
        // Focus follows the press, and lands on the nearest focusable ancestor.
        Element* focusTarget = focusableFor(target);
        RefPtr<Element> keepFocusTarget(focusTarget);
        setFocus(focusTarget);
        dom::TextControl* control = focusTarget ? focusTarget->textControl() : nullptr;
        if (control && focused_ == focusTarget && focusTarget->isConnected() && control->acceptsText()) {
            placeCaretAt(*focusTarget, event.x, event.y, event.modifiers.shift);
            if (clickCount == 2) {
                control->selectWordAt(control->caret());
            } else if (clickCount > 2) {
                control->selectAll();
            } else if (captured_) {
                draggingIn_ = focusTarget;
            }
            focusTarget->markDirty(dom::kDirtyPaintSelf);
        }
    }
    return true;
}

bool InputRouter::handleMouseUp(const InputEvent& event) {
    if (draggedBar_) {
        if (event.button == dom::kMouseButtonLeft) {
            endScrollbarDrag();
            Element* hit = hitTestAt(event.x, event.y);
            RefPtr<Element> keepHit(hit);
            updateHover(hit, event);
            setActiveScrollbar(scrollbarAt(hit, event.x, event.y));
        }
        return true;
    }
    Element* hit = hitTestAt(event.x, event.y);
    Element* target = hit ? hit : captured_ ? document_.documentElement() : nullptr;
    RefPtr<Element> keepReleaseTarget(target);
    RefPtr<Element> pressed(pressTarget_);
    updateHover(hit, event);
    const bool endsPress = event.button == pressButton_;
    const int32_t clickCount = clickCount_;
    if (endsPress) {
        endPress();
        setActiveScrollbar(scrollbarAt(hit, event.x, event.y)); // none was during the press
    }

    if (target) {
        fire(*target, dom::eventNames::mouseup(), dom::EventCategory::Mouse, true, true, event, nullptr, clickCount);
    }
    if (!hit || !hit->isConnected()) {
        return true;
    }
    if (event.button == dom::kMouseButtonRight) {
        fireContextMenu(*hit, event); // on the release, as Windows does it
        return true;
    }
    if (!endsPress || event.button != dom::kMouseButtonLeft) {
        return true;
    }

    // A click fires on the deepest element that saw both the press and release.
    Element* clickTarget = commonAncestor(pressed.get(), hit);
    if (!clickTarget) {
        return true;
    }
    RefPtr<Element> keepTarget(clickTarget);
    activate(*clickTarget, event, clickCount);
    if (clickCount == 2 && clickTarget->isConnected() && !clickTarget->closest(dom::isDisabledControl)) {
        fire(*clickTarget, dom::eventNames::dblclick(), dom::EventCategory::Mouse, true, true, event, nullptr, 2);
    }
    return true;
}

void InputRouter::fireContextMenu(Element& target, const InputEvent& source) {
    InputEvent event = source;
    event.button = dom::kMouseButtonRight;
    fire(target, dom::eventNames::contextmenu(), dom::EventCategory::Mouse, true, true, event);
}

void InputRouter::click(Element& element) {
    if (std::find(clicking_.begin(), clicking_.end(), &element) != clicking_.end()) {
        return;
    }
    RefPtr<Element> keepElement(&element);
    clicking_.push_back(&element);
    InputEvent event = syntheticEvent();
    event.button = dom::kMouseButtonLeft;
    activate(element, event, 0);
    clicking_.pop_back();
}

bool InputRouter::dispatchClick(Element& target, dom::Event& event) {
    InputEvent source = syntheticEvent();
    source.button = event.button;
    return activate(target, source, event.detail, &event);
}

bool InputRouter::activate(Element& target, const InputEvent& source, int32_t clickCount, dom::Event* given) {
    const auto dispatch = [&] {
        return given ? dom::dispatchEvent(target, *given)
                     : fire(target, dom::eventNames::click(), dom::EventCategory::Mouse, true, true, source,
                            nullptr, clickCount);
    };
    if (target.closest(dom::isDisabledControl)) {
        // A disabled control hears nothing of it, and neither does the page, unless
        // a script insists. It does nothing then either.
        return !given || dispatch();
    }
    RefPtr<Element> keepTarget(&target);
    RefPtr<Element> actor(target.closest(reactsToClick));

    // A checkbox is switched before the event, so that listeners see the new
    // state, and switched back when one of them prevents the default.
    const bool checkable = actor && dom::isCheckable(*actor);
    bool wasChecked = false;
    bool switched = false;
    RefPtr<Element> previousRadio;
    if (checkable) {
        static const Atom checkedAttribute("checked");
        wasChecked = actor->hasAttribute(checkedAttribute);
        if (dom::isRadioButton(*actor)) {
            previousRadio = dom::checkedInGroup(*actor);
            switched = dom::setChecked(*actor, true);
        } else {
            switched = dom::setChecked(*actor, !wasChecked);
        }
    }
    const bool allowed = dispatch();
    if (checkable) {
        if (!allowed) {
            dom::setChecked(*actor, wasChecked); // whatever the listeners have made of it
            if (previousRadio) {
                dom::setChecked(*previousRadio, true);
            }
            return false;
        }
        if (!switched) {
            return true;
        }
        if (actor->isConnected()) {
            fire(*actor, dom::eventNames::input(), dom::EventCategory::Plain, true, false, source);
        }
        if (actor->isConnected()) {
            fire(*actor, dom::eventNames::change(), dom::EventCategory::Plain, true, false, source);
        }
        return true;
    }
    if (!allowed || !actor || actor->knownTag() != html::HtmlTag::Label) {
        return allowed;
    }
    RefPtr<Element> control(dom::labelledControl(*actor));
    if (control && !control->contains(target) && !dom::isDisabledControl(*control)) {
        setFocus(control.get());
        activate(*control, source, clickCount);
    }
    return true;
}

bool InputRouter::handleWheel(const InputEvent& event) {
    Element* target = hitTestAt(event.x, event.y);
    if (!target) {
        return false;
    }
    RefPtr<Element> keepTarget(target);
    if (!fire(*target, dom::eventNames::wheel(), dom::EventCategory::Wheel, true, true, event)) {
        return true; // the page handled the wheel itself
    }
    // Default action: scroll the nearest ancestor that can still move in this
    // direction, the way a browser chains scrolling outwards.
    if (!scrollNearest(*target, event.deltaX, event.deltaY)) {
        return false;
    }
    updateHover(hitTestAt(event.x, event.y), event); // something else is there now
    return true;
}

void InputRouter::fireScroll(const std::vector<RefPtr<Element>>& scrolled) {
    for (const RefPtr<Element>& element : scrolled) {
        // `scroll` does not bubble in the DOM; listeners go on the box itself.
        fire(*element, dom::eventNames::scroll(), dom::EventCategory::Plain, false, false, syntheticEvent());
    }
}

bool InputRouter::scrollNearest(Element& from, float deltaX, float deltaY) {
    for (Element* element = &from; element; element = element->parentElement()) {
        layout::LayoutBox* box = layout_.boxFor(*element);
        if (!box) {
            continue;
        }
        const bool canX = deltaX != 0.0f && box->scrollsHorizontally() &&
                          ((deltaX > 0.0f && box->scrollLeft() < box->maxScrollLeft()) ||
                           (deltaX < 0.0f && box->scrollLeft() > 0.0f));
        const bool canY = deltaY != 0.0f && box->scrollsVertically() &&
                          ((deltaY > 0.0f && box->scrollTop() < box->maxScrollTop()) ||
                           (deltaY < 0.0f && box->scrollTop() > 0.0f));
        if (!canX && !canY) {
            continue;
        }
        if (!box->setScroll(box->scrollLeft() + (canX ? deltaX : 0.0f),
                            box->scrollTop() + (canY ? deltaY : 0.0f))) {
            continue;
        }
        element->markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
        fireScroll({RefPtr<Element>(element)});
        return true;
    }
    return false;
}

InputRouter::ScrollbarHit InputRouter::scrollbarAt(Element* hit, float x, float y) {
    // The bars are painted over the content of their box, so whatever is hit
    // there is the box or something inside it.
    for (Element* element = hit; element; element = element->parentElement()) {
        const layout::LayoutBox* box = layout_.boxFor(*element);
        if (!box || (!box->scrollsVertically() && !box->scrollsHorizontally())) {
            continue;
        }
        const layout::Scrollbars bars = layout::scrollbarsOf(*box);
        SkMatrix toBox;
        if ((!bars.vertical && !bars.horizontal) || !boxToView(*box).invert(&toBox)) {
            continue;
        }
        const SkPoint point = toBox.mapPoint(SkPoint::Make(x, y));
        if (bars.vertical && bars.vertical->grab.contains(point.x(), point.y())) {
            return {element, layout::LayoutBox::kScrollbarVertical};
        }
        if (bars.horizontal && bars.horizontal->grab.contains(point.x(), point.y())) {
            return {element, layout::LayoutBox::kScrollbarHorizontal};
        }
    }
    return {};
}

bool InputRouter::setActiveScrollbar(ScrollbarHit bar) {
    if (draggedBar_) {
        bar = draggedBar_; // the dragged thumb stays wide wherever the pointer goes
    }
    bool changed = false;
    const auto show = [this, &changed](Element* element, uint8_t bars) {
        layout::LayoutBox* box = element ? layout_.boxFor(*element) : nullptr;
        if (box && box->activeScrollbars() != bars) {
            box->setActiveScrollbars(bars);
            element->markDirty(dom::kDirtyPaintSelf);
            changed = true;
        }
    };
    if (!(activeBar_ == bar)) {
        show(activeBar_.element, 0);
    }
    activeBar_ = bar;
    show(bar.element, bar.bar);
    return changed;
}

bool InputRouter::dragScrollbar(float x, float y) {
    document_.updateLayout();
    RefPtr<Element> element(draggedBar_.element);
    layout::LayoutBox* box = layout_.boxFor(*element);
    if (!box) {
        return false;
    }
    const layout::Scrollbars bars = layout::scrollbarsOf(*box);
    const bool vertical = draggedBar_.bar == layout::LayoutBox::kScrollbarVertical;
    const std::optional<layout::ScrollbarPart>& part = vertical ? bars.vertical : bars.horizontal;
    SkMatrix toBox;
    if (!part || part->travel <= 0.0f || !boxToView(*box).invert(&toBox)) {
        return false;
    }
    const SkPoint point = toBox.mapPoint(SkPoint::Make(x, y));
    const float start = (vertical ? point.y() - part->track.y : point.x() - part->track.x) - grabOffset_;
    const float fraction = std::clamp(start / part->travel, 0.0f, 1.0f);
    const float left = vertical ? box->scrollLeft() : fraction * box->maxScrollLeft();
    const float top = vertical ? fraction * box->maxScrollTop() : box->scrollTop();
    if (!box->setScroll(left, top)) {
        return false;
    }
    element->markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
    fireScroll({element});
    return true;
}

bool InputRouter::endScrollbarDrag() {
    if (!draggedBar_) {
        return false;
    }
    draggedBar_ = {};
    return true;
}

bool InputRouter::handleKey(const InputEvent& event) {
    // Keys go to the focused element, or to the body when nothing has focus.
    Element* target = focused_ ? focused_ : document_.body();
    if (!target) {
        target = document_.documentElement();
    }
    if (!target) {
        return false;
    }
    RefPtr<Element> keepTarget(target);
    const bool down = event.type == InputEventType::KeyDown;
    if (down && !event.modifiers.ctrl && !event.modifiers.alt && !event.modifiers.meta && event.key != "Shift" &&
        event.key != "Control" && event.key != "Alt" && event.key != "Meta") {
        // A key shows where the focus is, also on what a press of the pointer focused.
        keyboardModality_ = true;
        if (focused_ && focused_->hasState(Element::kStateFocus)) {
            focused_->setState(Element::kStateFocusVisible, true);
        }
    }
    const bool defaultAllowed = fire(*target, down ? dom::eventNames::keydown() : dom::eventNames::keyup(),
                                     dom::EventCategory::Keyboard, true, true, event);
    if (down) {
        noteKeyDown(event, !defaultAllowed);
        if (defaultAllowed && target->isConnected()) {
            handleKeyDefault(*target, event);
        }
        return true;
    }
    noteKeyUp(event);
    if (isSpaceKey(event) && spaceTarget_) {
        RefPtr<Element> pressed(std::exchange(spaceTarget_, nullptr));
        setActiveChain(nullptr);
        if (defaultAllowed && pressed == focused_) {
            click(*pressed);
        }
    }
    return true;
}

void InputRouter::handleKeyDefault(Element& target, const InputEvent& event) {
    if (event.key == "Tab" && !event.modifiers.ctrl && !event.modifiers.alt && !event.modifiers.meta) {
        moveFocus(event.modifiers.shift);
        return;
    }
    if (event.key == "ContextMenu" || (event.key == "F10" && event.modifiers.shift)) {
        const layout::Rect bounds = boundingClientRect(target);
        InputEvent menu = event;
        menu.x = bounds.x + bounds.width * 0.5f;
        menu.y = bounds.y + bounds.height * 0.5f;
        fireContextMenu(target, menu);
        return;
    }
    if (handleClipboardKey(target, event)) {
        return;
    }
    if (&target != focused_ || (target.textControl() && editWithKey(target, event)) || !target.isConnected()) {
        return;
    }
    if (dom::isRadioButton(target)) {
        const bool backward = event.key == "ArrowUp" || event.key == "ArrowLeft";
        if (backward || event.key == "ArrowDown" || event.key == "ArrowRight") {
            RefPtr<Element> next(dom::neighbourInGroup(target, backward));
            if (next && setFocus(next.get()) && focused_ == next.get()) {
                click(*next);
            }
            return;
        }
    }
    // Holding the key must not click again and again.
    // Without a code no key of a keyboard was pressed: it is the button of a gamepad, which
    // has no Space beside it.
    const bool presses = enterClicks(target) || (event.code.empty() && dom::isCheckable(target));
    if (event.key == "Enter" && !event.repeat && presses) {
        click(target);
    } else if (isSpaceKey(event) && !event.repeat && spaceClicks(target)) {
        spaceTarget_ = &target; // the click comes with the release
        setActiveChain(&target);
    }
}

bool InputRouter::moveFocus(bool backward) {
    document_.updateLayout(); // brings the styles up to date, which say what is shown
    struct Stop {
        Element* element;
        int tabIndex;
        size_t position; // in the document
    };
    std::vector<Stop> stops;
    size_t position = 0;
    size_t focusedPosition = 0;
    dom::forEachElement(document_, [&](Element& element) {
        ++position;
        if (&element == focused_) {
            focusedPosition = position;
        }
        if (isStop(element)) {
            stops.push_back({&element, tabIndexOf(element), position});
        }
    });
    if (stops.empty()) {
        return false;
    }
    // Positive indices come first, in their order; the rest follow the document.
    const auto rank = [](const Stop& stop) {
        return stop.tabIndex > 0 ? stop.tabIndex : std::numeric_limits<int>::max();
    };
    std::stable_sort(stops.begin(), stops.end(), [&rank](const Stop& a, const Stop& b) { return rank(a) < rank(b); });

    const size_t count = stops.size();
    const auto current = std::find_if(stops.begin(), stops.end(),
                                      [this](const Stop& stop) { return stop.element == focused_; });
    size_t next = backward ? count - 1 : 0;
    if (current != stops.end()) {
        next = (static_cast<size_t>(current - stops.begin()) + (backward ? count - 1 : 1)) % count;
    } else if (focused_) {
        // The focus is on something Tab skips: go on from where that is.
        const auto isAfter = [&](const Stop& stop) { return stop.tabIndex == 0 && stop.position > focusedPosition; };
        const size_t after = static_cast<size_t>(std::find_if(stops.begin(), stops.end(), isAfter) - stops.begin());
        next = backward ? (after + count - 1) % count : after % count;
    }

    RefPtr<Element> element(stops[next].element);
    return element.get() != focused_ && arriveAt(*element);
}

bool InputRouter::arriveAt(Element& element) {
    if (&element != focused_) {
        if (!setFocus(&element) || focused_ != &element) {
            return false;
        }
        if (dom::TextControl* control = element.textControl(); control && control->acceptsText()) {
            control->selectAll();
            element.markDirty(dom::kDirtyPaintSelf);
        }
    }
    document_.updateLayout();
    fireScroll(scrollIntoView(element, ScrollAlignment::Nearest, ScrollAlignment::Nearest));
    return true;
}

bool InputRouter::navigate(Direction direction) {
    Element* root = document_.documentElement();
    if (!root) {
        return false;
    }
    if (navigationDepth_ >= kDeepestNavigation) {
        return true;
    }
    document_.updateLayout();
    if (refreshFocus()) {
        document_.updateLayout();
    }
    // As after a key, the player wants to see where the focus is.
    keyboardModality_ = true;
    if (focused_) {
        focused_->setState(Element::kStateFocusVisible, true);
    }
    std::vector<Element*> stops;
    dom::forEachElement(document_, [&stops](Element& element) {
        if (isStop(element)) {
            stops.push_back(&element);
        }
    });
    const NavigationStep step = findNavigationStep(layout_, stops, {focused_, lostFocus_, leftFocus_}, direction);

    RefPtr<Element> target(step.target);
    RefPtr<Element> scroller(step.scroller);
    RefPtr<Element> from(focused_ ? focused_ : document_.body() ? document_.body() : root);
    if (dom::hasListenerOnPath(*from, dom::eventNames::navbeforefocus())) {
        RefPtr<dom::Event> event =
            makeRef<dom::Event>(dom::eventNames::navbeforefocus(), dom::EventCategory::Navigation, true, true);
        event->direction = directionName(direction);
        event->setRelatedTarget(step.target);
        ++navigationDepth_;
        const bool allowed = dom::dispatchEvent(*from, *event);
        --navigationDepth_;
        if (!allowed) {
            return true;
        }
    }
    if (target) {
        arriveAt(*target); // a listener may have removed it, and the focus stays then
        return true;
    }
    if (!scroller) {
        return false;
    }
    document_.updateLayout();
    layout::LayoutBox* box = scroller->isConnected() ? layout_.boxFor(*scroller) : nullptr;
    if (box && box->setScroll(step.scrollLeft, step.scrollTop)) {
        scroller->markDirty(dom::kDirtyPaintSelf | dom::kDirtyPaintChildren);
        fireScroll({scroller});
    }
    return true;
}

void InputRouter::noteKeyDown(const InputEvent& event, bool cancelled) {
    // With Ctrl or Alt a key is a shortcut and types nothing; with both it is
    // AltGr, which does.
    if (!isCharacter(event.key) || event.modifiers.ctrl != event.modifiers.alt || event.modifiers.meta) {
        return;
    }
    std::erase_if(typingKeys_, [&event](const TypingKey& key) {
        return key.code == event.code && (key.typed || !key.released);
    });
    typingKeys_.push_back(TypingKey{event.code, event.key, cancelled});
}

void InputRouter::noteKeyUp(const InputEvent& event) {
    for (TypingKey& key : typingKeys_) {
        if (key.code == event.code && !key.released) {
            key.released = true;
            key.releasedAt = event.time;
        }
    }
    std::erase_if(typingKeys_, [](const TypingKey& key) { return key.released && key.typed; });
}

std::string InputRouter::withoutCancelledKeys(const InputEvent& event) {
    std::erase_if(typingKeys_, [&event](const TypingKey& key) {
        return key.released && event.time - key.releasedAt > kTypedTextGraceSeconds;
    });
    if (std::none_of(typingKeys_.begin(), typingKeys_.end(), [](const TypingKey& key) { return key.cancelled; })) {
        for (TypingKey& key : typingKeys_) {
            key.typed = true;
        }
        return event.text;
    }

    struct Character {
        std::string text;
        const TypingKey* key = nullptr;
    };
    std::vector<Character> characters;
    for (size_t i = 0; i < event.text.size();) {
        const size_t length = utf8Length(event.text[i]);
        characters.push_back({event.text.substr(i, length)});
        i += length;
    }
    // Every key types one character, in the order they were pressed.
    for (Character& character : characters) {
        const auto key = std::find_if(typingKeys_.begin(), typingKeys_.end(), [&](const TypingKey& candidate) {
            return !candidate.typed && candidate.text == character.text;
        });
        if (key != typingKeys_.end()) {
            key->typed = true;
            character.key = &*key;
        }
    }
    // On another keyboard layout the key may be called differently than what it
    // types. Then the order tells, as long as the numbers agree.
    std::vector<TypingKey*> waiting;
    for (TypingKey& key : typingKeys_) {
        if (!key.typed) {
            waiting.push_back(&key);
        }
    }
    const auto unmatched = std::count_if(characters.begin(), characters.end(),
                                         [](const Character& character) { return character.key == nullptr; });
    if (static_cast<size_t>(unmatched) == waiting.size()) {
        auto next = waiting.begin();
        for (Character& character : characters) {
            if (!character.key) {
                (*next)->typed = true;
                (*next)->text = character.text;
                character.key = *next++;
            }
        }
    }
    // What is left repeats a key that is held down.
    std::string kept;
    for (Character& character : characters) {
        if (!character.key) {
            const auto held = std::find_if(typingKeys_.rbegin(), typingKeys_.rend(), [&](const TypingKey& candidate) {
                return candidate.typed && candidate.text == character.text;
            });
            character.key = held != typingKeys_.rend() ? &*held : nullptr;
        }
        if (!character.key || !character.key->cancelled) {
            kept += character.text;
        }
    }
    return kept;
}

bool InputRouter::handleTextInput(const InputEvent& source) {
    InputEvent event = source;
    event.text = withoutCancelledKeys(source);
    Element* target = focused_;
    dom::TextControl* control = target ? target->textControl() : nullptr;
    if (!control || !control->isEditable() || event.text.empty()) {
        return false;
    }
    RefPtr<Element> keepTarget(target);
    if (!mayEdit(*target, event, "insertText")) {
        return true; // the page cancelled the insertion or removed the control
    }
    if (control->insertText(dom::utf8ToUtf16(event.text))) {
        afterEdit(*target, event, "insertText");
    }
    return true;
}

bool InputRouter::handle(const InputEvent& event) {
    if (!document_.documentElement()) {
        return false;
    }
    now_ = event.time;
    switch (event.type) {
    case InputEventType::MouseMove:
        return handleMouseMove(event);
    case InputEventType::MouseDown:
        return handleMouseDown(event);
    case InputEventType::MouseUp:
        return handleMouseUp(event);
    case InputEventType::Wheel:
        return handleWheel(event);
    case InputEventType::PointerLeave: {
        pointerInside_ = false;
        hasLastPosition_ = hasLastPosition_ && (captured_ || draggedBar_); // a drag goes on outside
        const bool changed = setActiveScrollbar({});
        return updateHover(nullptr, event) || changed;
    }
    case InputEventType::KeyDown:
    case InputEventType::KeyUp:
        return handleKey(event);
    case InputEventType::TextInput:
        return handleTextInput(event);
    case InputEventType::TouchBegin:
    case InputEventType::TouchMove:
    case InputEventType::TouchEnd: {
        // The first finger is mirrored to the mouse, which is what game UI
        // pages expect; multi-touch is not exposed.
        if (event.touchId != 0) {
            return false;
        }
        InputEvent mouse = event;
        mouse.button = dom::kMouseButtonLeft;
        mouse.buttons = event.type == InputEventType::TouchEnd ? 0u : dom::kMouseButtonsLeft;
        mouse.type = event.type == InputEventType::TouchBegin  ? InputEventType::MouseDown
                     : event.type == InputEventType::TouchMove ? InputEventType::MouseMove
                                                               : InputEventType::MouseUp;
        const bool changed = handle(mouse);
        if (mouse.type == InputEventType::MouseUp) {
            // The finger is gone, so it hovers over nothing.
            pointerInside_ = false;
            hasLastPosition_ = false;
            const bool barChanged = setActiveScrollbar({});
            return updateHover(nullptr, event) || changed || barChanged;
        }
        return changed;
    }
    case InputEventType::WindowBlur: {
        pointerInside_ = false;
        typingKeys_.clear();
        bool changed = updateHover(nullptr, event);
        changed |= setActiveChain(nullptr);
        endPress();
        changed |= endScrollbarDrag();
        changed |= setActiveScrollbar({});
        RefPtr<Element> left(focused_);
        if (focused_ && setFocus(nullptr)) {
            changed = true;
            if (!focused_) { // a listener of `blur` may have found it a new place
                loseFocus(); // the player comes back to where they were
                leftFocus_ = left->isConnected() ? left.get() : nullptr;
            }
        }
        return changed;
    }
    }
    return false;
}

} // namespace xgu::input
