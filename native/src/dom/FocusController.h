#pragma once

namespace xgu::dom {

class Element;
class Event;
class Node;

// Lets the DOM move focus without knowing about the input layer: element.focus()
// and element.blur() go through here, and the input router implements it.
class FocusController {
public:
    virtual ~FocusController() = default;

    // Focuses `element`, or clears the focus when it is null. Returns true when
    // the focus actually moved.
    virtual bool requestFocus(Element* element) = 0;
    virtual Element* focusedElement() const = 0;

    // element.click(): fires `click`, then does what a click means for the
    // element, such as switching a checkbox.
    virtual void click(Element&) {}

    // element.dispatchEvent() with a `click` the script made: runs the listeners,
    // and then does the same. Returns false when one of them prevented it.
    virtual bool dispatchClick(Element& target, Event& event) = 0;

    // Called before removal while nodes and their ancestor chains are alive.
    // Implementations must not dispatch script or mutate the tree here.
    virtual void subtreeWillDetach(Node&) {}
};

} // namespace xgu::dom
