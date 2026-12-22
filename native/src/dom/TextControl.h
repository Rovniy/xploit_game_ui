#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace xgu::dom {

class Element;

// Editing state of an <input> or a <textarea>.
//
// The text is held as UTF-16 because that is what skparagraph measures, what its
// caret queries speak and what JavaScript counts selection offsets in. Offsets in
// this class are UTF-16 code units and always sit on code-point boundaries.
class TextControl {
public:
    explicit TextControl(Element& owner);

    bool isMultiline() const;
    bool isPassword() const;
    // An <input type="checkbox"/"radio"/"button"/...> has no text to edit.
    bool acceptsText() const;
    // Whether the user can change the text right now: not when the control is
    // read-only or disabled. Script can, always.
    bool isEditable() const;

    // The value, as the DOM reports it. Until a user or a script changes it, it
    // is the `value` attribute, or the content of a <textarea>.
    std::string value() const;
    // Returns true when the value changed. The caret goes to the end, which is
    // what assigning to `value` does in a browser.
    bool setValue(std::string_view utf8);

    const std::u16string& text() const {
        followDefault();
        return text_;
    }
    bool empty() const { return text().empty(); }

    // What should be painted: the value, dots for a password, or the
    // placeholder when the field is empty.
    std::u16string displayText() const;
    bool showingPlaceholder() const;

    size_t caret() const {
        followDefault();
        return caret_;
    }
    size_t anchor() const {
        followDefault();
        return anchor_;
    }
    size_t selectionStart() const { return caret() < anchor() ? caret_ : anchor_; }
    size_t selectionEnd() const { return caret() < anchor() ? anchor_ : caret_; }
    bool hasSelection() const { return caret() != anchor(); }

    void setSelection(size_t start, size_t end);
    void collapseTo(size_t offset);
    void selectAll();
    // The word, or the run of spaces or punctuation, around `offset`.
    void selectWordAt(size_t offset);

    // --- editing; each returns true when the text changed -------------------
    bool insertText(std::u16string_view text);
    bool deleteBackward();
    bool deleteForward();
    bool deleteWordBackward();
    bool deleteWordForward();
    // Replaces the selection, or inserts at the caret when there is none.
    bool deleteSelection();

    // --- caret movement; `extend` keeps the anchor (shift-selection) ---------
    void moveLeft(bool extend);
    void moveRight(bool extend);
    void moveToStart(bool extend);
    void moveToEnd(bool extend);
    void moveWordLeft(bool extend);
    void moveWordRight(bool extend);
    void moveTo(size_t offset, bool extend);

    // `change` fires when the user edited the text since the last commit, and
    // the text is not back to what it was. A script that assigns the value does
    // not count as an edit.
    void markCommitted();
    bool changedSinceCommit() const { return userEdited_ && committed_ != text_; }

private:
    std::string defaultValue() const;
    // Takes over a new default value as long as nothing has changed the text.
    // Every reader goes through here, so the markup may change at any time.
    void followDefault() const;
    void noteUserEdit();
    // For :placeholder-shown, once the text is another one.
    void noteText(bool wasEmpty);
    // Keeps offsets inside the text and off the middle of a surrogate pair.
    size_t clamp(size_t offset) const;
    size_t wordLeftOf(size_t offset) const;
    size_t wordRightOf(size_t offset) const;

    Element& owner_;
    mutable std::u16string text_;
    mutable std::u16string committed_;
    mutable std::string default_;
    mutable size_t caret_ = 0;
    mutable size_t anchor_ = 0;
    bool dirty_ = false; // the text no longer follows the default value
    bool userEdited_ = false;
};

// UTF-8 <-> UTF-16 for the text the controls and the paragraph exchange.
std::u16string utf8ToUtf16(std::string_view text);
std::string utf16ToUtf8(std::u16string_view text);

} // namespace xgu::dom
