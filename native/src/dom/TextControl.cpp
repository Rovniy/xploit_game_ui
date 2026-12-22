#include "dom/TextControl.h"

#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/FormControls.h"

#include <algorithm>
#include <charconv>

namespace xgu::dom {
namespace {

const Atom& typeAttribute() {
    static const Atom atom("type");
    return atom;
}

const Atom& valueAttribute() {
    static const Atom atom("value");
    return atom;
}

const Atom& placeholderAttribute() {
    static const Atom atom("placeholder");
    return atom;
}

const Atom& readOnlyAttribute() {
    static const Atom atom("readonly");
    return atom;
}

const Atom& maxLengthAttribute() {
    static const Atom atom("maxlength");
    return atom;
}

// A single-line field never holds newlines; a pasted one becomes a space.
void flattenNewlines(std::u16string& text) {
    std::replace(text.begin(), text.end(), u'\n', u' ');
    std::replace(text.begin(), text.end(), u'\r', u' ');
}

enum class CharacterClass { Space, Punctuation, Word };

CharacterClass classOf(char16_t unit) {
    if (unit == u' ' || unit == u'\t' || unit == u'\n' || unit == u'\r' || unit == 0x00A0) {
        return CharacterClass::Space;
    }
    if (unit >= 0x80 || unit == u'_' || (unit >= u'0' && unit <= u'9') || (unit >= u'A' && unit <= u'Z') ||
        (unit >= u'a' && unit <= u'z')) {
        return CharacterClass::Word;
    }
    return CharacterClass::Punctuation;
}

bool isHighSurrogate(char16_t unit) { return unit >= 0xD800 && unit <= 0xDBFF; }
bool isLowSurrogate(char16_t unit) { return unit >= 0xDC00 && unit <= 0xDFFF; }

char32_t codePointAt(const std::u16string& text, size_t offset) {
    if (isHighSurrogate(text[offset]) && offset + 1 < text.size() && isLowSurrogate(text[offset + 1])) {
        return 0x10000 + ((static_cast<char32_t>(text[offset]) - 0xD800) << 10) +
               (static_cast<char32_t>(text[offset + 1]) - 0xDC00);
    }
    return text[offset];
}

size_t previousCodePoint(const std::u16string& text, size_t offset) {
    --offset;
    return offset > 0 && isLowSurrogate(text[offset]) && isHighSurrogate(text[offset - 1]) ? offset - 1 : offset;
}

constexpr char32_t kJoiner = 0x200D;

bool isCombiningMark(char32_t code) {
    return (code >= 0x0300 && code <= 0x036F) || (code >= 0x0483 && code <= 0x0489) ||
           (code >= 0x1AB0 && code <= 0x1AFF) || (code >= 0x1DC0 && code <= 0x1DFF) ||
           (code >= 0x20D0 && code <= 0x20FF) || (code >= 0xFE20 && code <= 0xFE2F);
}

// What changes the emoji before it: a variation, a skin tone, the tags of a flag.
bool isEmojiModifier(char32_t code) {
    return (code >= 0xFE00 && code <= 0xFE0F) || (code >= 0x1F3FB && code <= 0x1F3FF) ||
           (code >= 0xE0020 && code <= 0xE007F) || code == kJoiner;
}

bool isRegionalIndicator(char32_t code) { return code >= 0x1F1E6 && code <= 0x1F1FF; }

// Whether the caret can stand at an offset: not inside of what is drawn as one
// character. The part of the Unicode rules that people meet in a text field.
bool isCharacterBoundary(const std::u16string& text, size_t offset) {
    if (offset == 0 || offset >= text.size()) {
        return true;
    }
    const char32_t next = codePointAt(text, offset);
    size_t at = previousCodePoint(text, offset);
    const char32_t previous = codePointAt(text, at);
    if (isCombiningMark(next) || isEmojiModifier(next) || previous == kJoiner) {
        return false;
    }
    if (!isRegionalIndicator(next) || !isRegionalIndicator(previous)) {
        return true;
    }
    // Two of them make a flag, so the number in front decides.
    size_t count = 1;
    while (at > 0 && isRegionalIndicator(codePointAt(text, previousCodePoint(text, at)))) {
        at = previousCodePoint(text, at);
        ++count;
    }
    return count % 2 == 0;
}

size_t previousCharacter(const std::u16string& text, size_t offset) {
    do {
        offset = previousCodePoint(text, offset);
    } while (!isCharacterBoundary(text, offset));
    return offset;
}

size_t nextCharacter(const std::u16string& text, size_t offset) {
    do {
        offset += codePointAt(text, offset) >= 0x10000 ? 2 : 1;
    } while (!isCharacterBoundary(text, offset));
    return offset;
}

} // namespace

std::u16string utf8ToUtf16(std::string_view text) {
    std::u16string result;
    result.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        const auto byte = static_cast<unsigned char>(text[i]);
        char32_t code = 0;
        size_t extra = 0;
        if (byte < 0x80) {
            code = byte;
        } else if ((byte & 0xE0) == 0xC0) {
            code = byte & 0x1Fu;
            extra = 1;
        } else if ((byte & 0xF0) == 0xE0) {
            code = byte & 0x0Fu;
            extra = 2;
        } else if ((byte & 0xF8) == 0xF0) {
            code = byte & 0x07u;
            extra = 3;
        } else {
            ++i; // stray continuation byte
            continue;
        }
        if (i + extra >= text.size() + (extra == 0 ? 1 : 0) && extra > 0 && i + extra >= text.size()) {
            break; // truncated sequence
        }
        for (size_t k = 1; k <= extra; ++k) {
            const auto continuation = static_cast<unsigned char>(text[i + k]);
            if ((continuation & 0xC0) != 0x80) {
                code = 0xFFFD;
                extra = k - 1;
                break;
            }
            code = (code << 6) | (continuation & 0x3Fu);
        }
        i += extra + 1;
        if (code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
            code = 0xFFFD;
        }
        if (code >= 0x10000) {
            code -= 0x10000;
            result.push_back(static_cast<char16_t>(0xD800 + (code >> 10)));
            result.push_back(static_cast<char16_t>(0xDC00 + (code & 0x3FF)));
        } else {
            result.push_back(static_cast<char16_t>(code));
        }
    }
    return result;
}

std::string utf16ToUtf8(std::u16string_view text) {
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        char32_t code = text[i];
        if (isHighSurrogate(text[i]) && i + 1 < text.size() && isLowSurrogate(text[i + 1])) {
            code = 0x10000 + ((static_cast<char32_t>(text[i]) - 0xD800) << 10) +
                   (static_cast<char32_t>(text[i + 1]) - 0xDC00);
            ++i;
        } else if (isHighSurrogate(text[i]) || isLowSurrogate(text[i])) {
            code = 0xFFFD; // unpaired surrogate
        }
        if (code < 0x80) {
            result.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
            result.push_back(static_cast<char>(0xC0 | (code >> 6)));
            result.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            result.push_back(static_cast<char>(0xE0 | (code >> 12)));
            result.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            result.push_back(static_cast<char>(0xF0 | (code >> 18)));
            result.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }
    return result;
}

TextControl::TextControl(Element& owner) : owner_(owner) { followDefault(); }

std::string TextControl::defaultValue() const {
    return isMultiline() ? owner_.textContent() : owner_.getAttributeOrEmpty(valueAttribute());
}

void TextControl::followDefault() const {
    if (dirty_) {
        return;
    }
    std::string initial = defaultValue();
    if (initial == default_) {
        return;
    }
    text_ = utf8ToUtf16(initial);
    if (!isMultiline()) {
        flattenNewlines(text_);
    }
    default_ = std::move(initial);
    committed_ = text_;
    caret_ = text_.size();
    anchor_ = caret_;
}

void TextControl::noteUserEdit() {
    dirty_ = true;
    userEdited_ = true;
}

void TextControl::noteText(bool wasEmpty) {
    if (Document* document = owner_.document(); document && wasEmpty != text_.empty()) {
        document->notifyStateChanged(owner_, Element::kStatePlaceholder);
    }
}

void TextControl::markCommitted() {
    committed_ = text_;
    userEdited_ = false;
}

bool TextControl::isMultiline() const { return owner_.knownTag() == html::HtmlTag::Textarea; }

bool TextControl::isPassword() const {
    if (owner_.knownTag() != html::HtmlTag::Input) {
        return false;
    }
    const std::string* type = owner_.getAttribute(typeAttribute());
    return type && Atom(*type).equalsIgnoringCase("password");
}

bool TextControl::isEditable() const {
    return acceptsText() && !owner_.hasAttribute(readOnlyAttribute()) && !isDisabledControl(owner_);
}

bool TextControl::acceptsText() const {
    if (owner_.knownTag() == html::HtmlTag::Textarea) {
        return true;
    }
    if (owner_.knownTag() != html::HtmlTag::Input) {
        return false;
    }
    const std::string* type = owner_.getAttribute(typeAttribute());
    if (!type) {
        return true; // text is the default
    }
    const Atom value(*type);
    return value.equalsIgnoringCase("text") || value.equalsIgnoringCase("password") ||
           value.equalsIgnoringCase("search") || value.equalsIgnoringCase("email") ||
           value.equalsIgnoringCase("url") || value.equalsIgnoringCase("tel") ||
           value.equalsIgnoringCase("number");
}

std::string TextControl::value() const { return utf16ToUtf8(text()); }

bool TextControl::setValue(std::string_view utf8) {
    followDefault();
    dirty_ = true;
    std::u16string updated = utf8ToUtf16(utf8);
    if (!isMultiline()) {
        flattenNewlines(updated);
    }
    if (updated == text_) {
        return false;
    }
    const bool wasEmpty = text_.empty();
    text_ = std::move(updated);
    if (!userEdited_) {
        committed_ = text_;
    }
    caret_ = text_.size();
    anchor_ = caret_;
    noteText(wasEmpty);
    return true;
}

bool TextControl::showingPlaceholder() const {
    return empty() && acceptsText() && !owner_.getAttributeOrEmpty(placeholderAttribute()).empty();
}

std::u16string TextControl::displayText() const {
    if (isCheckable(owner_)) {
        return {}; // the value of a checkbox is for the script, not for the eye
    }
    if (empty()) {
        return acceptsText() ? utf8ToUtf16(owner_.getAttributeOrEmpty(placeholderAttribute())) : std::u16string();
    }
    if (!isPassword()) {
        return text_;
    }
    // One bullet per code point, so the caret offsets still line up.
    std::u16string masked;
    masked.reserve(text_.size());
    for (size_t i = 0; i < text_.size(); ++i) {
        masked.push_back(u'•');
        if (isHighSurrogate(text_[i]) && i + 1 < text_.size() && isLowSurrogate(text_[i + 1])) {
            masked.push_back(u'•'); // keep the offset mapping one-to-one
            ++i;
        }
    }
    return masked;
}

size_t TextControl::clamp(size_t offset) const {
    offset = std::min(offset, text().size());
    // Never land between the halves of a surrogate pair.
    if (offset > 0 && offset < text_.size() && isLowSurrogate(text_[offset]) && isHighSurrogate(text_[offset - 1])) {
        --offset;
    }
    return offset;
}

void TextControl::setSelection(size_t start, size_t end) {
    anchor_ = clamp(start);
    caret_ = clamp(end);
}

void TextControl::collapseTo(size_t offset) {
    caret_ = clamp(offset);
    anchor_ = caret_;
}

void TextControl::selectAll() {
    anchor_ = 0;
    caret_ = text().size();
}

void TextControl::selectWordAt(size_t offset) {
    if (empty()) {
        return;
    }
    const size_t at = std::min(offset, text_.size() - 1);
    const CharacterClass wanted = classOf(text_[at]);
    size_t start = at;
    while (start > 0 && classOf(text_[start - 1]) == wanted) {
        --start;
    }
    size_t end = at + 1;
    while (end < text_.size() && classOf(text_[end]) == wanted) {
        ++end;
    }
    setSelection(start, end);
}

// Both stop where Windows does: at the beginning of a word.
size_t TextControl::wordLeftOf(size_t offset) const {
    while (offset > 0 && classOf(text_[offset - 1]) == CharacterClass::Space) {
        --offset;
    }
    if (offset > 0) {
        const CharacterClass wanted = classOf(text_[offset - 1]);
        while (offset > 0 && classOf(text_[offset - 1]) == wanted) {
            --offset;
        }
    }
    return offset;
}

size_t TextControl::wordRightOf(size_t offset) const {
    if (offset < text_.size()) {
        const CharacterClass wanted = classOf(text_[offset]);
        while (offset < text_.size() && classOf(text_[offset]) == wanted) {
            ++offset;
        }
    }
    while (offset < text_.size() && classOf(text_[offset]) == CharacterClass::Space) {
        ++offset;
    }
    return offset;
}

bool TextControl::deleteSelection() {
    if (!hasSelection()) {
        return false;
    }
    const size_t start = selectionStart();
    const size_t end = selectionEnd();
    noteUserEdit();
    text_.erase(start, end - start);
    collapseTo(start);
    noteText(false);
    return true;
}

bool TextControl::insertText(std::u16string_view text) {
    if (text.empty()) {
        return deleteSelection();
    }
    std::u16string insertion(text);
    if (!isMultiline()) {
        flattenNewlines(insertion);
    }
    if (const std::string* limit = owner_.getAttribute(maxLengthAttribute())) {
        size_t most = 0;
        if (std::from_chars(limit->data(), limit->data() + limit->size(), most).ec == std::errc()) {
            const size_t kept = this->text().size() - (selectionEnd() - selectionStart());
            size_t room = most > kept ? most - kept : 0;
            if (room < insertion.size() && room > 0 && isHighSurrogate(insertion[room - 1])) {
                --room;
            }
            insertion.resize(std::min(room, insertion.size()));
            if (insertion.empty()) {
                return false;
            }
        }
    }
    deleteSelection();
    noteUserEdit();
    const bool wasEmpty = text_.empty();
    text_.insert(caret_, insertion);
    collapseTo(caret_ + insertion.size());
    noteText(wasEmpty);
    return true;
}

bool TextControl::deleteBackward() {
    if (deleteSelection()) {
        return true;
    }
    if (caret_ == 0) {
        return false;
    }
    // An accent goes before its letter does, as everywhere on Windows.
    size_t start = previousCodePoint(text_, caret_);
    if (!isCombiningMark(codePointAt(text_, start))) {
        start = previousCharacter(text_, caret_);
    }
    noteUserEdit();
    text_.erase(start, caret_ - start);
    collapseTo(start);
    noteText(false);
    return true;
}

bool TextControl::deleteWordBackward() {
    if (!hasSelection()) {
        anchor_ = wordLeftOf(caret_);
    }
    return deleteSelection();
}

bool TextControl::deleteWordForward() {
    if (!hasSelection()) {
        anchor_ = wordRightOf(caret_);
    }
    return deleteSelection();
}

bool TextControl::deleteForward() {
    if (deleteSelection()) {
        return true;
    }
    if (caret_ >= text_.size()) {
        return false;
    }
    const size_t end = nextCharacter(text_, caret_);
    noteUserEdit();
    text_.erase(caret_, end - caret_);
    collapseTo(caret_);
    noteText(false);
    return true;
}

void TextControl::moveTo(size_t offset, bool extend) {
    caret_ = clamp(offset);
    if (!extend) {
        anchor_ = caret_;
    }
}

void TextControl::moveWordLeft(bool extend) { moveTo(wordLeftOf(caret()), extend); }

void TextControl::moveWordRight(bool extend) { moveTo(wordRightOf(caret()), extend); }

void TextControl::moveLeft(bool extend) {
    size_t target = caret();
    if (!extend && hasSelection()) {
        target = selectionStart();
    } else if (target > 0) {
        target = previousCharacter(text_, target);
    }
    caret_ = clamp(target);
    if (!extend) {
        anchor_ = caret_;
    }
}

void TextControl::moveRight(bool extend) {
    size_t target = caret();
    if (!extend && hasSelection()) {
        target = selectionEnd();
    } else if (target < text_.size()) {
        target = nextCharacter(text_, target);
    }
    caret_ = clamp(target);
    if (!extend) {
        anchor_ = caret_;
    }
}

void TextControl::moveToStart(bool extend) { moveTo(0, extend); }

void TextControl::moveToEnd(bool extend) { moveTo(text().size(), extend); }

} // namespace xgu::dom
