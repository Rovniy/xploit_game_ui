#pragma once

#include "core/RefCounted.h"
#include "css/SelectorMatcher.h"
#include "dom/Event.h"
#include "dom/FocusController.h"
#include "input/SpatialNavigation.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xgu::dom {
class Document;
class Element;
} // namespace xgu::dom

namespace xgu::layout {
class LayoutEngine;
}

namespace xgu::input {

// What the host sends in. One flat struct crosses the C ABI, so C# fills the
// fields that matter for the type it is sending.
enum class InputEventType : uint8_t {
    MouseMove,
    MouseDown,
    MouseUp,
    Wheel,
    PointerLeave, // the pointer left the view
    KeyDown,
    KeyUp,
    TextInput,
    TouchBegin,
    TouchMove,
    TouchEnd,
    WindowBlur, // the host window lost focus
};

struct InputEvent {
    InputEventType type = InputEventType::MouseMove;
    // Position in CSS pixels from the view's top-left.
    float x = 0.0f;
    float y = 0.0f;
    // Wheel movement in CSS pixels.
    float deltaX = 0.0f;
    float deltaY = 0.0f;
    int32_t button = dom::kMouseButtonNone;
    uint32_t buttons = 0;
    dom::Modifiers modifiers;
    // KeyDown/KeyUp: the produced value and the physical key.
    std::string key;
    std::string code;
    // TextInput: the composed text the host produced. KeyDown of Ctrl+V: what is in the
    // clipboard of the host.
    std::string text;
    int32_t touchId = 0;
    // Seconds since the runtime started.
    double time = 0.0;
    bool repeat = false;
};

// Turns host input into DOM events and keeps :hover/:active/:focus in step.
//
// Lives on the runtime thread with the document it serves. It is the document's
// ElementStateProvider, so a state change here is picked up by the next style
// recalculation.
class InputRouter final : public css::ElementStateProvider, public dom::FocusController {
public:
    InputRouter(dom::Document& document, layout::LayoutEngine& layout);
    ~InputRouter() override;

    // Returns true when the document may have changed and need a new frame.
    bool handle(const InputEvent& event);

    // Looks again at what is under a pointer that stands still: the page may have
    // moved, scrolled or gone from below it. The view calls it once layout is up
    // to date. Returns true when the hover changed, which fires events and may
    // need another style pass.
    bool refreshHover();

    // Drops hover, active and focus. Called when the document is replaced.
    void reset();

    // Clears interaction references before a DOM subtree loses its parent/owner.
    void subtreeWillDetach(dom::Node& subtree) override;

    // dom::FocusController: moves focus, firing blur/focusout and focus/focusin.
    // A null element just clears the focus.
    bool requestFocus(dom::Element* element) override { return setFocus(element); }
    dom::Element* focusedElement() const override { return focused_; }
    bool setFocus(dom::Element* element);
    // The game moves the focus, for a gamepad say: it shows as :focus-visible, as
    // after a key, also on an element that already has the focus.
    bool setFocusFromHost(dom::Element* element);
    // One step up, down, left or right: the focus goes to the next element there, or
    // what is around it scrolls. The page hears of it first, with `navbeforefocus`.
    // Returns false when there is nothing in that direction.
    bool navigate(Direction direction);
    void click(dom::Element& element) override;
    bool dispatchClick(dom::Element& target, dom::Event& event) override;

    // Takes the focus away from an element that can not have it any more, because
    // the page has hidden or disabled it. The view calls it once layout is up to
    // date. Returns true when it did, which fires events.
    bool refreshFocus();

    dom::Element* hoveredElement() const { return hovered_; }

    // Where the text goes that the user copies or cuts.
    void setClipboardWriter(std::function<void(std::string_view)> writer) { writeClipboard_ = std::move(writer); }

    // css::ElementStateProvider
    bool isHovered(const dom::Element& element) const override;
    bool isActive(const dom::Element& element) const override;
    bool isFocused(const dom::Element& element) const override;
    bool isFocusWithin(const dom::Element& element) const override;
    bool isFocusVisible(const dom::Element& element) const override;

private:
    // Brings layout up to date first, so the answer is about the page as it is.
    dom::Element* hitTestAt(float x, float y);
    // Fires one event at `target` and reports whether the default action stands.
    // Costs a walk up the tree when nobody listens.
    bool fire(dom::Element& target, const Atom& type, dom::EventCategory category, bool bubbles, bool cancelable,
              const InputEvent& source, dom::Element* relatedTarget = nullptr, int32_t detail = 0);

    void rememberPosition(const InputEvent& event);
    bool handleMouseMove(const InputEvent& event);
    bool handleMouseDown(const InputEvent& event);
    bool handleMouseUp(const InputEvent& event);
    bool handleWheel(const InputEvent& event);

    // A scrollbar thumb under the pointer: the element whose box shows it, and
    // which of its bars, LayoutBox::kScrollbarVertical or kScrollbarHorizontal.
    struct ScrollbarHit {
        dom::Element* element = nullptr;
        uint8_t bar = 0;

        explicit operator bool() const { return element != nullptr; }
        bool operator==(const ScrollbarHit& other) const { return element == other.element && bar == other.bar; }
    };
    // The innermost scroll container around `hit` whose thumb is at (x, y).
    ScrollbarHit scrollbarAt(dom::Element* hit, float x, float y);
    // Paints that thumb wider, and the one before it as it was.
    bool setActiveScrollbar(ScrollbarHit bar);
    // Moves the dragged thumb so that the point it was taken by is under (x, y).
    bool dragScrollbar(float x, float y);
    bool endScrollbarDrag();

    // Scrolls the nearest ancestor-or-self that can still move that way.
    bool scrollNearest(dom::Element& from, float deltaX, float deltaY);
    bool handleKey(const InputEvent& event);
    void handleKeyDefault(dom::Element& target, const InputEvent& event);
    bool handleTextInput(const InputEvent& event);

    void countClick(const InputEvent& event);
    // Ends what a mousedown started, whether or not its release was seen.
    void endPress();
    // Fires `click`, or `given` when a script made the event, and carries out what it
    // means for the element. Returns false when a listener prevented that.
    bool activate(dom::Element& target, const InputEvent& source, int32_t clickCount,
                  dom::Event* given = nullptr);
    void fireContextMenu(dom::Element& target, const InputEvent& source);
    void fireScroll(const std::vector<RefPtr<dom::Element>>& scrolled);
    // An event nobody sent: focus changes, scrolling, clicks made by the keyboard.
    InputEvent syntheticEvent() const;

    // Moves the focus to the next element in the tab order, or to the previous.
    bool moveFocus(bool backward);
    // The focus comes to an element without the pointer: its text is selected, and it
    // is scrolled into view. Returns false when it does not take the focus.
    bool arriveAt(dom::Element& element);
    // The focus has gone, and nobody took it away: see focusArea_.
    void loseFocus() { lostFocus_ = focusArea_; }

    // The host sends the key and the character it types separately. These two
    // tie them together again, so that a cancelled key types nothing.
    void noteKeyDown(const InputEvent& event, bool cancelled);
    void noteKeyUp(const InputEvent& event);
    std::string withoutCancelledKeys(const InputEvent& event);

    // Text control editing. Returns true when the key was consumed.
    bool editWithKey(dom::Element& element, const InputEvent& event);
    bool moveCaretWithKey(dom::Element& element, const InputEvent& event);
    // Puts the caret where the pointer is, and starts a drag selection.
    void placeCaretAt(dom::Element& element, float x, float y, bool extend);
    // Scrolls the control so that its caret shows.
    void revealCaret(dom::Element& element);
    // Ctrl+C, Ctrl+X and Ctrl+V. The page hears of each and may do something else. False
    // for any other key.
    bool handleClipboardKey(dom::Element& target, const InputEvent& event);
    void copySelection(dom::Element& target, const InputEvent& event, bool cut);
    void paste(dom::Element& target, const InputEvent& event);
    // Fires `beforeinput`. False when the edit is not to happen: a listener prevented it,
    // or took the control away.
    bool mayEdit(dom::Element& element, const InputEvent& event, const char* inputType);
    // Tells layout the value changed and fires `input`.
    void afterEdit(dom::Element& element, const InputEvent& event, const char* inputType);

    // Replaces the hover chain, firing mouseover/out and mouseenter/leave.
    bool updateHover(dom::Element* target, const InputEvent& event);
    bool setActiveChain(dom::Element* target);
    // Nearest ancestor-or-self that can take focus, or null.
    static dom::Element* focusableFor(dom::Element* element);

    dom::Document& document_;
    layout::LayoutEngine& layout_;
    std::function<void(std::string_view)> writeClipboard_;

    // Deepest hovered element; its ancestors carry kStateHover too.
    dom::Element* hovered_ = nullptr;
    dom::Element* focused_ = nullptr;
    // Where the focused element was in the last frame. When the page removes, hides or
    // disables it, a gamepad goes on from there and not from the top of the page.
    std::optional<layout::Rect> focusArea_;
    std::optional<layout::Rect> lostFocus_;
    // The element that had the focus when the host took the keyboard from the view.
    dom::Element* leftFocus_ = nullptr;
    int navigationDepth_ = 0; // a listener of `navbeforefocus` may navigate itself
    // The last input was a key, or there was none yet: a focus that comes now
    // matches :focus-visible. A press of the pointer clears it.
    bool keyboardModality_ = true;
    // Elements currently carrying :active, deepest first.
    std::vector<dom::Element*> activeChain_;
    // Where the last mousedown landed, for synthesising click.
    dom::Element* pressTarget_ = nullptr;
    // From a mousedown on the page to its mouseup. The page gets every move and
    // the release then, also outside of anything it shows. Outlives pressTarget_,
    // which a listener may remove.
    bool captured_ = false;
    int32_t pressButton_ = dom::kMouseButtonNone;
    // The host told which buttons are down, so a move without any means that the
    // release was lost.
    bool hostReportsButtons_ = false;
    // The focused control while the space bar holds it pressed.
    dom::Element* spaceTarget_ = nullptr;
    double lastClickTime_ = -1.0;
    float lastClickX_ = 0.0f;
    float lastClickY_ = 0.0f;
    int32_t clickCount_ = 0;
    int32_t lastClickButton_ = dom::kMouseButtonNone;
    // Elements whose click() is running. A listener that clicks an element inside
    // of its own gets there again otherwise, and never out.
    std::vector<dom::Element*> clicking_;
    // Set between mousedown and mouseup inside a text control, so dragging
    // extends the selection.
    dom::Element* draggingIn_ = nullptr;
    // The thumb that is painted wider, and the one being dragged. A thumb takes
    // the pointer from its press to its release: the page sees none of it.
    ScrollbarHit activeBar_;
    ScrollbarHit draggedBar_;
    float grabOffset_ = 0.0f; // from the start of the thumb to the pointer, along the bar
    float lastX_ = 0.0f;
    float lastY_ = 0.0f;
    bool hasLastPosition_ = false;
    bool pointerInside_ = false;
    double now_ = 0.0; // of the event being handled, in seconds

    // A key that went down and types a character.
    struct TypingKey {
        std::string code;
        std::string text;
        bool cancelled = false;
        bool typed = false;    // its character has arrived; more may, while it is held
        bool released = false; // still waiting for the character
        double releasedAt = 0.0;
    };
    std::vector<TypingKey> typingKeys_;
};

} // namespace xgu::input
