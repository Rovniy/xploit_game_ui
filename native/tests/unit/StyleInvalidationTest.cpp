// Random trees, random rules and random changes: after each change, the styles the
// engine kept or computed again have to be those the selectors ask for.
//
// What a selector asks for comes from a matcher written here, which does what the
// specification says one element at a time and takes no shortcut. So the test also
// covers the shortcuts of css::SelectorMatcher.

#include "css/SelectorMatcher.h"
#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/TextControl.h"
#include "html/LexborHtmlParser.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace xgu;
using namespace xgu::css;

namespace {

// Reads the states off the elements, as the input router does.
class ElementStates final : public ElementStateProvider {
public:
    bool isHovered(const dom::Element& element) const override { return element.hasState(dom::Element::kStateHover); }
    bool isActive(const dom::Element& element) const override { return element.hasState(dom::Element::kStateActive); }
    bool isFocused(const dom::Element& element) const override { return element.hasState(dom::Element::kStateFocus); }
    bool isFocusWithin(const dom::Element& element) const override {
        return element.hasState(dom::Element::kStateFocus | dom::Element::kStateFocusWithin);
    }
    bool isFocusVisible(const dom::Element& element) const override {
        return element.hasState(dom::Element::kStateFocusVisible);
    }
};

// --- the reference ---------------------------------------------------------------

bool matchesReference(const dom::Element& element, const Selector& selector);

// How many siblings before the element, or after it, count along with it.
int placeOf(const dom::Element& element, bool fromEnd, bool sameType) {
    const dom::Node& parent = *element.parentNode();
    int place = 0;
    bool reached = false;
    for (size_t i = 0; i < parent.childCount(); ++i) {
        const dom::Node* child = parent.childAt(i);
        const bool self = child == &element;
        reached = reached || self;
        if (!child->isElement() || (!self && reached != fromEnd)) {
            continue;
        }
        place += self || !sameType || static_cast<const dom::Element*>(child)->tagName() == element.tagName();
    }
    return place;
}

bool inSeries(int place, const PseudoSelector& pseudo) {
    for (int n = 0; n <= 100; ++n) {
        if (pseudo.step * n + pseudo.offset == place) {
            return true;
        }
    }
    return false;
}

bool isEmpty(const dom::Element& element) {
    for (size_t i = 0; i < element.childCount(); ++i) {
        const dom::Node* child = element.childAt(i);
        if (child->isElement() || (child->isText() && !child->textContent().empty())) {
            return false;
        }
    }
    return true;
}

bool matchesReference(const dom::Element& element, const PseudoSelector& pseudo) {
    const bool child = element.parentElement() != nullptr;
    const bool isField = element.tagName() == Atom("input") || element.tagName() == Atom("textarea");
    const auto any = [&] {
        return std::any_of(pseudo.arguments.begin(), pseudo.arguments.end(),
                           [&](const Selector& argument) { return matchesReference(element, argument); });
    };
    switch (pseudo.kind) {
    case PseudoClass::Hover:
        return element.hasState(dom::Element::kStateHover);
    case PseudoClass::Active:
        return element.hasState(dom::Element::kStateActive);
    case PseudoClass::Focus:
        return element.hasState(dom::Element::kStateFocus);
    case PseudoClass::FocusWithin:
        return element.hasState(dom::Element::kStateFocus | dom::Element::kStateFocusWithin);
    case PseudoClass::Disabled:
        return (isField || element.tagName() == Atom("button")) && element.hasAttribute(Atom("disabled"));
    case PseudoClass::Enabled:
        return (isField || element.tagName() == Atom("button")) && !element.hasAttribute(Atom("disabled"));
    case PseudoClass::Checked:
        return element.hasAttribute(Atom("checked"));
    case PseudoClass::Required:
        return isField && element.hasAttribute(Atom("required"));
    case PseudoClass::Optional:
        return isField && !element.hasAttribute(Atom("required"));
    case PseudoClass::ReadOnly:
        return !isField || element.hasAttribute(Atom("readonly")) || element.hasAttribute(Atom("disabled"));
    case PseudoClass::ReadWrite:
        return isField && !element.hasAttribute(Atom("readonly")) && !element.hasAttribute(Atom("disabled"));
    case PseudoClass::PlaceholderShown:
        return isField && !element.getAttributeOrEmpty(Atom("placeholder")).empty() &&
               const_cast<dom::Element&>(element).ensureTextControl().value().empty();
    case PseudoClass::FirstChild:
        return child && placeOf(element, false, false) == 1;
    case PseudoClass::LastChild:
        return child && placeOf(element, true, false) == 1;
    case PseudoClass::OnlyChild:
        return child && placeOf(element, false, false) == 1 && placeOf(element, true, false) == 1;
    case PseudoClass::FirstOfType:
        return child && placeOf(element, false, true) == 1;
    case PseudoClass::LastOfType:
        return child && placeOf(element, true, true) == 1;
    case PseudoClass::OnlyOfType:
        return child && placeOf(element, false, true) == 1 && placeOf(element, true, true) == 1;
    case PseudoClass::NthChild:
        return child && inSeries(placeOf(element, false, false), pseudo);
    case PseudoClass::NthLastChild:
        return child && inSeries(placeOf(element, true, false), pseudo);
    case PseudoClass::NthOfType:
        return child && inSeries(placeOf(element, false, true), pseudo);
    case PseudoClass::NthLastOfType:
        return child && inSeries(placeOf(element, true, true), pseudo);
    case PseudoClass::Empty:
        return isEmpty(element);
    case PseudoClass::Not:
        return !any();
    case PseudoClass::Is:
    case PseudoClass::Where:
        return any();
    default:
        ADD_FAILURE() << "the reference does not know this pseudo-class";
        return false;
    }
}

bool matchesReference(const dom::Element& element, const CompoundSelector& compound) {
    if ((!compound.tagName.empty() && compound.tagName != element.tagName()) ||
        (!compound.id.empty() && compound.id != element.id())) {
        return false;
    }
    for (const Atom& name : compound.classes) {
        const std::vector<Atom>& classes = element.classList();
        if (std::find(classes.begin(), classes.end(), name) == classes.end()) {
            return false;
        }
    }
    for (const AttributeSelector& attribute : compound.attributes) {
        const std::string* value = element.getAttribute(attribute.name);
        const bool matches = value && (attribute.match == AttributeMatch::Present ||
                                       (attribute.match == AttributeMatch::Exact && *value == attribute.value) ||
                                       (attribute.match == AttributeMatch::Prefix &&
                                        value->compare(0, attribute.value.size(), attribute.value) == 0));
        if (!matches) {
            return false;
        }
    }
    return std::all_of(compound.pseudos.begin(), compound.pseudos.end(),
                       [&](const PseudoSelector& pseudo) { return matchesReference(element, pseudo); });
}

// Every element the compounds up to `last` could be told of by the combinator.
std::vector<const dom::Element*> reachedFrom(const dom::Element& element, Combinator combinator) {
    std::vector<const dom::Element*> reached;
    if (combinator == Combinator::Descendant || combinator == Combinator::Child) {
        for (const dom::Element* above = element.parentElement(); above; above = above->parentElement()) {
            reached.push_back(above);
            if (combinator == Combinator::Child) {
                break;
            }
        }
        return reached;
    }
    for (const dom::Element* before = element.previousElementSibling(); before;
         before = before->previousElementSibling()) {
        reached.push_back(before);
        if (combinator == Combinator::NextSibling) {
            break;
        }
    }
    return reached;
}

bool matchesReference(const dom::Element& element, const Selector& selector, size_t last) {
    if (!matchesReference(element, selector.compounds[last])) {
        return false;
    }
    if (last == 0) {
        return true;
    }
    const std::vector<const dom::Element*> reached =
        reachedFrom(element, selector.compounds[last].combinatorToLeft);
    return std::any_of(reached.begin(), reached.end(),
                       [&](const dom::Element* other) { return matchesReference(*other, selector, last - 1); });
}

bool matchesReference(const dom::Element& element, const Selector& selector) {
    return matchesReference(element, selector, selector.compounds.size() - 1);
}

// --- the generator ---------------------------------------------------------------

class Random {
public:
    explicit Random(uint32_t seed) : engine_(seed) {}
    // 0 to count - 1. Not a distribution of the library: those differ between
    // compilers, and a seed has to mean the same everywhere.
    int below(int count) { return static_cast<int>(engine_() % static_cast<uint32_t>(count)); }
    bool oneIn(int count) { return below(count) == 0; }
    template <typename Container>
    const auto& pick(const Container& from) {
        return from[static_cast<size_t>(below(static_cast<int>(std::size(from))))];
    }

private:
    std::mt19937 engine_;
};

const char* const kClasses[] = {"a", "b", "c", "d"};

class SelectorWriter {
public:
    SelectorWriter(Random& random, bool aboutForms) : random_(random), aboutForms_(aboutForms) {}

    std::string complex(int nesting, int compounds) {
        static const char* const combinators[] = {" ", " ", " > ", " + ", " ~ "};
        std::string text = compound(nesting);
        for (int i = 1; i < compounds; ++i) {
            text += random_.pick(combinators) + compound(nesting);
        }
        return text;
    }

private:
    std::string compound(int nesting) {
        static const char* const tags[] = {"div", "p", "span"};
        std::string text = random_.oneIn(4) ? random_.pick(tags) : "";
        for (int i = random_.below(2); i >= 0; --i) {
            text += simple(nesting);
        }
        return text;
    }

    std::string simple(int nesting) {
        static const char* const attributes[] = {"[data-a]", "[data-a=x]", "[data-a^=y]", "[title]"};
        static const char* const places[] = {
            ":first-child",     ":last-child",         ":only-child",       ":empty",
            ":nth-child(odd)",  ":nth-child(3)",       ":nth-child(-n+2)",  ":nth-last-child(2)",
            ":nth-last-child(even)", ":first-of-type", ":last-of-type",     ":nth-of-type(2)",
            ":only-of-type",    ":nth-last-of-type(2)"};
        static const char* const controls[] = {":disabled",  ":enabled",    ":checked",          ":required",
                                               ":optional",  ":read-only",  ":read-write",       ":placeholder-shown",
                                               ":not(:placeholder-shown)"};
        static const char* const states[] = {":hover", ":active", ":focus", ":focus-within"};
        static const char* const functions[] = {":not", ":is", ":where"};
        const int kind = aboutForms_ && random_.oneIn(2) ? 20 : random_.below(28);
        if (kind < 9) {
            return std::string(".") + random_.pick(kClasses);
        }
        if (kind < 10) {
            return "#i" + std::to_string(random_.below(3));
        }
        if (kind < 12) {
            return random_.pick(attributes);
        }
        if (kind < 18) {
            return random_.pick(places);
        }
        if (kind < 21) {
            return random_.pick(controls);
        }
        if (kind < 24) {
            return random_.pick(states);
        }
        if (nesting == 0) {
            return std::string(".") + random_.pick(kClasses);
        }
        std::string text = std::string(random_.pick(functions)) + "(" + complex(nesting - 1, 1 + random_.below(2));
        if (random_.oneIn(2)) {
            text += ", " + complex(nesting - 1, 1 + random_.below(2));
        }
        return text + ")";
    }

    Random& random_;
    bool aboutForms_;
};

// --- one page --------------------------------------------------------------------

// The rules set one of these each, none of which is inherited or set by the user
// agent to this value, so a style tells which of the rules it has.
constexpr const char* kProperties[] = {"top",         "right",         "bottom",         "left",
                                       "padding-top", "padding-right", "padding-bottom", "padding-left",
                                       "margin-top",  "margin-right",  "margin-bottom",  "margin-left"};
constexpr float kMark = 77.0f;

bool isMarked(const ComputedStyle& style, size_t rule) {
    const std::array<Length, 4>& sides = rule < 4 ? style.inset : rule < 8 ? style.padding : style.margin;
    return sides[rule % 4] == Length::px(kMark);
}

class Page {
public:
    explicit Page(uint32_t seed) : random_(seed), isForm_(seed % 4 == 1) {
        document_ = makeRef<dom::Document>();
        document_->setElementStateProvider(&states_);
        html::LexborHtmlParser parser;
        parser.parseDocument("<body><div></div></body>", *document_);
        root_ = document_->body()->firstElementChild();
        engine_ = std::make_unique<StyleEngine>(*document_);
        writeRules();
        root_->appendChild(*tree(3));
        root_->appendChild(*tree(3));
        // Many siblings: the matcher counts their places in another way.
        for (int i = seed % 8 == 0 ? 20 : 0; i > 0; --i) {
            root_->appendChild(*tree(0));
        }
    }

    // False at the first element with another style than its rules give.
    bool check(const std::string& change) {
        engine_->recalcStyles(800.0f, 600.0f);
        // The rules see <body> and the root of the tree too, and may hide them.
        bool hidden = false;
        for (const dom::Element* above = root_; above; above = above->parentElement()) {
            hidden = hidden || std::any_of(rules_.begin(), rules_.end(), [&](const Rule& rule) {
                         return rule.property == kHides && matchesReference(*above, rule.selector);
                     });
        }
        return checkBelow(*root_, hidden, change);
    }

    std::string mutate() {
        std::vector<dom::Element*> all;
        dom::forEachElement(*root_, [&](dom::Element& element) {
            if (&element != root_) {
                all.push_back(&element);
            }
        });
        if (all.size() < 8) {
            root_->appendChild(*tree(3));
            return "append a tree";
        }
        // Held, because what replaces it may be all that kept it alive.
        const RefPtr<dom::Element> element(random_.pick(all));
        dom::Node& parent = *element->parentNode();
        // An <input> has no children, a <textarea> only text.
        const bool isVoid = element->knownTag() == html::HtmlTag::Input;
        const bool isField = element->isTextControl();
        switch (random_.below(12)) {
        case 0:
            parent.removeChild(*element);
            return "remove";
        case 1:
            parent.insertBefore(*tree(1), random_.oneIn(2) ? element.get() : element->nextSibling());
            return "insert";
        case 2: {
            dom::Element& target = *random_.pick(all);
            if (target.isTextControl() || element->contains(target)) {
                return "nothing";
            }
            target.insertBefore(*element, random_.oneIn(2) ? target.firstChild() : nullptr);
            return "move";
        }
        case 3:
            if (!isVoid) {
                element->setTextContent(random_.oneIn(2) ? "" : "text");
            }
            return "textContent";
        case 4:
            if (!isField) {
                element->setInnerHTML("<div class=a></div>text<p class='b c'>x</p><span></span>");
            }
            return "innerHTML";
        case 5:
            parent.insertBefore(*tree(1), element.get());
            parent.removeChild(*element);
            return "replace";
        case 6:
        case 7:
            return changeState(*element);
        default:
            return changeAttribute(*element);
        }
    }

    const std::string& css() const { return css_; }

private:
    struct Rule {
        std::string text;
        Selector selector;
        size_t property = 0;
    };

    void writeRules() {
        SelectorWriter writer(random_, isForm_);
        const auto add = [&](std::string text, const std::string& declarations, size_t property) {
            std::optional<SelectorList> parsed = SelectorList::parse(text);
            ASSERT_TRUE(parsed.has_value()) << text;
            css_ += text + " { " + declarations + " }\n";
            rules_.push_back(Rule{std::move(text), std::move(parsed->selectors.front()), property});
        };
        for (size_t i = 0; i < std::size(kProperties); ++i) {
            const std::string mark = std::string(kProperties[i]) + ": 77px";
            const std::string text = writer.complex(1, 1 + random_.below(3));
            if (random_.oneIn(4)) {
                add(text + "::before", "content: 'x'; " + mark, i);
            } else {
                add(text, mark, i);
            }
        }
        if (random_.oneIn(3)) {
            add(writer.complex(1, 1 + random_.below(3)), "display: none", kHides);
        }
        engine_->addStyleSheet(css_);
    }

    RefPtr<dom::Element> tree(int depth) {
        static const char* const tags[] = {"div", "div", "p", "span", "input", "button", "textarea"};
        static const char* const fields[] = {"input", "textarea"};
        RefPtr<dom::Element> element =
            document_->createElement(isForm_ && random_.oneIn(2) ? random_.pick(fields) : random_.pick(tags));
        changeAttribute(*element);
        changeAttribute(*element);
        if (!element->isTextControl() && depth > 0) {
            for (int i = random_.below(4); i > 0; --i) {
                if (random_.oneIn(6)) {
                    element->appendChild(*document_->createTextNode("t"));
                } else {
                    element->appendChild(*tree(depth - 1));
                }
            }
        }
        return element;
    }

    std::string changeAttribute(dom::Element& element) {
        static const char* const classLists[] = {"", "a b", "c", "a b c d"};
        static const char* const values[] = {"x", "y", "yy"};
        if (element.isTextControl() && random_.oneIn(2)) {
            return changeField(element);
        }
        switch (random_.below(8)) {
        case 0:
        case 1:
        case 2:
            element.toggleClass(random_.pick(kClasses));
            return "toggle a class";
        case 3:
            element.setClassName(random_.pick(classLists));
            return "className";
        case 4:
            return flip(element, "data-a", random_.pick(values));
        case 5:
            return flip(element, "id", "i" + std::to_string(random_.below(3)));
        case 6:
            return flip(element, "disabled", "");
        default:
            return flip(element, random_.oneIn(2) ? "checked" : "title", "");
        }
    }

    std::string changeField(dom::Element& element) {
        dom::TextControl& control = element.ensureTextControl();
        switch (random_.below(8)) {
        case 0:
        case 1:
            return flip(element, "placeholder", random_.oneIn(4) ? "" : "p");
        case 2:
            return flip(element, "value", random_.oneIn(4) ? "" : "v");
        case 3:
            return flip(element, "readonly", "");
        case 4:
            return flip(element, "required", "");
        case 5:
            control.setValue(random_.oneIn(2) ? "" : "typed");
            return "value";
        case 6:
            control.insertText(u"t");
            return "typing";
        default:
            control.deleteBackward();
            return "deleting";
        }
    }

    std::string flip(dom::Element& element, const std::string& name, const std::string& value) {
        if (random_.oneIn(2)) {
            element.setAttribute(Atom(name), value);
        } else {
            element.removeAttribute(Atom(name));
        }
        return name;
    }

    std::string changeState(dom::Element& element) {
        static constexpr uint8_t bits[] = {dom::Element::kStateHover, dom::Element::kStateActive,
                                           dom::Element::kStateFocus, dom::Element::kStateFocusWithin};
        const uint8_t bit = random_.pick(bits);
        const bool on = random_.oneIn(2);
        // The whole chain, as the pointer does it, or one element alone.
        if (random_.oneIn(2)) {
            for (dom::Element* above = &element; above; above = above->parentElement()) {
                above->setState(bit, on);
            }
            return "state of the ancestors";
        }
        element.setState(bit, on);
        return "state";
    }

    bool checkBelow(dom::Element& parent, bool hidden, const std::string& change) {
        for (dom::Element* element = parent.firstElementChild(); element; element = element->nextElementSibling()) {
            bool hides = false;
            if (!checkElement(*element, hidden, change, hides) || !checkBelow(*element, hides, change)) {
                return false;
            }
        }
        return true;
    }

    // Whether the ::before or the element itself, which is the one or the other.
    static bool isFor(const Rule& rule, PseudoElement which) { return rule.selector.pseudoElement == which; }

    bool checkElement(const dom::Element& element, bool hidden, const std::string& change, bool& hides) {
        std::array<bool, std::size(kProperties)> own{};
        std::array<bool, std::size(kProperties)> before{};
        bool hasBefore = false;
        bool none = false;
        for (const Rule& rule : rules_) {
            const bool wanted = matchesReference(element, rule.selector);
            if (matcher_.matchesOriginatingElement(element, rule.selector) != wanted) {
                return fail(element, change, "the matcher disagrees about " + rule.text);
            }
            if (!wanted) {
                continue;
            }
            if (rule.property == kHides) {
                none = true;
            } else if (isFor(rule, PseudoElement::Before)) {
                hasBefore = before[rule.property] = true;
            } else {
                own[rule.property] = true;
            }
        }
        hides = hidden || none;
        const ComputedStyle* style = element.computedStyle();
        if (hidden) {
            return !style || fail(element, change, "it has a style although an ancestor is not displayed");
        }
        if (!style) {
            return fail(element, change, "it has no style");
        }
        if (style->isDisplayNone() != none) {
            return fail(element, change, "display");
        }
        if (!sameMarks(*style, own)) {
            return fail(element, change, "its own style");
        }
        const dom::Element* pseudo = element.shownPseudoElement(PseudoElement::Before);
        if ((pseudo != nullptr) != (hasBefore && !none)) {
            return fail(element, change, "whether it has a ::before");
        }
        return !pseudo || sameMarks(*pseudo->computedStyle(), before) || fail(element, change, "its ::before");
    }

    static bool sameMarks(const ComputedStyle& style, const std::array<bool, std::size(kProperties)>& wanted) {
        for (size_t i = 0; i < wanted.size(); ++i) {
            if (isMarked(style, i) != wanted[i]) {
                return false;
            }
        }
        return true;
    }

    bool fail(const dom::Element& element, const std::string& change, const std::string& what) {
        ADD_FAILURE() << "after: " << change << "\nwrong: " << what << "\non: " << element.outerHTML()
                      << "\nin: " << root_->outerHTML() << "\nrules:\n" << css_;
        return false;
    }

    static constexpr size_t kHides = std::size(kProperties);

    ElementStates states_;
    Random random_;
    bool isForm_; // mostly fields, and rules about their states
    RefPtr<dom::Document> document_;
    dom::Element* root_ = nullptr;
    std::unique_ptr<StyleEngine> engine_;
    SelectorMatcher matcher_{&states_};
    std::string css_;
    std::vector<Rule> rules_;
};

// XGU_STYLE_SEEDS=60000 looks further than there is time for in every run.
uint32_t seedCount() {
    char text[16] = {};
    size_t length = 0;
    const bool given = getenv_s(&length, text, sizeof(text), "XGU_STYLE_SEEDS") == 0 && length > 1;
    return given ? static_cast<uint32_t>(std::strtoul(text, nullptr, 10)) : 1200;
}

} // namespace

TEST(StyleInvalidation, ChangesLeaveTheStylesTheSelectorsAskFor) {
    for (uint32_t seed = 1; seed <= seedCount(); ++seed) {
        Page page(seed);
        if (HasFatalFailure() || !page.check("nothing")) {
            FAIL() << "seed " << seed;
        }
        for (int step = 0; step < 25; ++step) {
            std::string change = page.mutate();
            // Several changes before one restyle meet each other's flags.
            for (int more = step % 3 == 0 ? 1 + step % 5 : 0; more > 0; --more) {
                change += ", then " + page.mutate();
            }
            if (!page.check(change)) {
                FAIL() << "seed " << seed << ", step " << step;
            }
        }
    }
}

// Long selectors over few names, so that most compounds fit in several places and
// the search has to go back.
TEST(StyleInvalidation, TheMatcherGoesBackAsFarAsItHasTo) {
    static const char* const compounds[] = {".a", ".b", "div", "p", ".a.b", "*"};
    static const char* const combinators[] = {" ", " ", " > ", " + ", " ~ "};
    static const char* const tags[] = {"div", "p"};
    const SelectorMatcher matcher;
    int matched = 0;
    for (uint32_t seed = 1; seed <= 200; ++seed) {
        Random random(seed);
        const RefPtr<dom::Document> document = makeRef<dom::Document>();
        std::vector<RefPtr<dom::Element>> elements{document->createElement("div")};
        for (int i = 0; i < 24; ++i) {
            RefPtr<dom::Element> element = document->createElement(random.pick(tags));
            element->setClassName(random.oneIn(3) ? "a" : random.oneIn(2) ? "b" : "a b");
            // Near the last one, for a tree that is deep as well as wide.
            const size_t back = static_cast<size_t>(random.below(4));
            elements[elements.size() - 1 - std::min(back, elements.size() - 1)]->appendChild(*element);
            elements.push_back(std::move(element));
        }
        for (int i = 0; i < 40; ++i) {
            std::string text = random.pick(compounds);
            for (int more = 1 + random.below(5); more > 0; --more) {
                text += std::string(random.pick(combinators)) + random.pick(compounds);
            }
            const std::optional<SelectorList> list = SelectorList::parse(text);
            ASSERT_TRUE(list.has_value()) << text;
            for (const RefPtr<dom::Element>& element : elements) {
                const bool wanted = matchesReference(*element, list->selectors.front());
                matched += wanted;
                ASSERT_EQ(matcher.matches(*element, list->selectors.front()), wanted)
                    << text << "\non: " << element->outerHTML() << "\nin: " << elements.front()->outerHTML();
            }
        }
    }
    EXPECT_GT(matched, 10000) << "the selectors have become too hard to say anything";
}

// An element that animates is not taken through the cascade for every frame. The
// same page with everything restyled each time has to look the same.
TEST(StyleInvalidation, TheClockAloneGivesTheStylesOfTheCascade) {
    static const char* const css = R"(
        @keyframes grow { from { font-size: 10px; left: 1em } 40% { left: 50% } to { font-size: 20px } }
        @keyframes tint { from { color: rgb(200, 0, 0); padding-left: var(--pad) } to { color: inherit } }
        @keyframes fade { 50% { opacity: 0; width: 3em; border-color: currentcolor } }
        div { --pad: 10px; border: 1px solid }
        .a { animation: grow 1s linear infinite alternate }
        .b { animation: tint .7s ease-in .2s 2 both }
        .c { transition: opacity .4s, color .6s linear .1s, font-size .3s; opacity: .2 }
        .d { color: rgb(0, 0, 250); font-size: 1.5em; --pad: 30px }
        .c.d { opacity: 1 }
        .e::before { content: 'x'; width: 2em; animation: fade .5s linear 3 }
        .e.d::after { content: 'y'; border: inherit; transition: color .5s; color: inherit }
    )";
    static const char* const classes[] = {"a", "b", "c", "d", "e"};
    struct Side {
        RefPtr<dom::Document> document = makeRef<dom::Document>();
        std::unique_ptr<StyleEngine> engine;
        std::vector<dom::Element*> elements;
    };
    const auto same = [](const dom::Element* one, const dom::Element* other) {
        return (one == nullptr) == (other == nullptr) &&
               (!one || !ComputedStyle::diff(*one->computedStyle(), *other->computedStyle()).any());
    };
    size_t compared = 0;
    for (uint32_t seed = 1; seed <= 60; ++seed) {
        std::array<Side, 2> sides; // the first is left alone
        for (Side& side : sides) {
            Random random(seed);
            html::LexborHtmlParser parser;
            parser.parseDocument("<body></body>", *side.document);
            side.engine = std::make_unique<StyleEngine>(*side.document);
            side.engine->addStyleSheet(css);
            side.elements.push_back(side.document->body());
            for (int i = 0; i < 6; ++i) {
                RefPtr<dom::Element> element = side.document->createElement("div");
                element->addClass(random.pick(classes));
                random.pick(side.elements)->appendChild(*element);
                side.elements.push_back(element.get());
            }
        }
        Random random(seed + 1000);
        for (int frame = 0; frame < 60; ++frame) {
            const bool changes = random.oneIn(6);
            const size_t element = static_cast<size_t>(1 + random.below(6));
            const char* const name = random.pick(classes);
            for (Side& side : sides) {
                if (changes) {
                    side.elements[element]->toggleClass(name);
                }
                if (&side != &sides[0]) {
                    side.engine->invalidateAll();
                }
                side.engine->recalcStyles(800.0f, 600.0f, frame * 0.05);
            }
            ASSERT_EQ(sides[0].engine->hasRunningAnimations(), sides[1].engine->hasRunningAnimations());
            ASSERT_EQ(sides[0].engine->takeAnimationEvents().size(), sides[1].engine->takeAnimationEvents().size());
            for (size_t i = 1; i < sides[0].elements.size(); ++i) {
                const dom::Element* one = sides[0].elements[i];
                const dom::Element* other = sides[1].elements[i];
                ASSERT_TRUE(same(one, other) && same(one->shownPseudoElement(PseudoElement::Before),
                                                     other->shownPseudoElement(PseudoElement::Before)) &&
                            same(one->shownPseudoElement(PseudoElement::After),
                                 other->shownPseudoElement(PseudoElement::After)))
                    << "seed " << seed << ", frame " << frame << ", " << one->outerHTML();
                ++compared;
            }
        }
        for (Side& side : sides) {
            side.engine.reset();
        }
    }
    EXPECT_EQ(compared, 60u * 60u * 6u);
}
