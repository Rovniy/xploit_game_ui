#pragma once

namespace xgu::dom {

class Element;

// What form controls do no matter who asks: the input router when the user
// clicks, the bindings when a script does.

// The `disabled` attribute, on the elements it means something for.
bool isDisabledControl(const Element& element);

// The elements `disabled` and `required` mean something for in HTML, for :enabled
// and :optional. Of these the engine has no <select>, <option> and <fieldset> as
// controls, but a page may still style them.
bool canBeDisabled(const Element& element);
bool canBeRequired(const Element& element);

// <input type="checkbox"> and <input type="radio">.
bool isCheckable(const Element& element);
bool isRadioButton(const Element& element);

// Switches a checkbox or a radio button, through the `checked` attribute that
// :checked looks at. Turning a radio button on turns the rest of its group off.
// Returns whether anything changed.
bool setChecked(Element& element, bool checked);

// The radio button of the same group that is on, or null.
Element* checkedInGroup(const Element& radio);

// The radio button an arrow key goes to: the next one of the group that can be
// used, or the previous, around the ends. Null when there is no other.
Element* neighbourInGroup(Element& radio, bool backward);

// The control a <label> belongs to: the one `for` names, or the first one
// inside. Null when there is none.
Element* labelledControl(Element& label);

} // namespace xgu::dom
