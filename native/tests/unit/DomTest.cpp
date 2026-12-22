#include "css/StyleSheet.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/Event.h"
#include "dom/EventTarget.h"
#include "dom/FormControls.h"
#include "dom/Node.h"
#include "dom/Serializer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <random>
#include <string>
#include <vector>

using namespace xgu;
using namespace xgu::dom;

namespace {

RefPtr<Document> makeDocument() { return makeRef<Document>(); }

// <html><body><div id="a" class="x y"><span>text</span></div></body></html>
RefPtr<Document> makeTree(Element** outDiv = nullptr) {
    RefPtr<Document> document = makeDocument();
    RefPtr<Element> html = document->createElement("html");
    RefPtr<Element> body = document->createElement("body");
    RefPtr<Element> div = document->createElement("div");
    RefPtr<Element> span = document->createElement("span");
    div->setAttribute(Atom("id"), "a");
    div->setAttribute(Atom("class"), "x y");
    span->appendChild(*document->createTextNode("text"));
    div->appendChild(*span);
    body->appendChild(*div);
    html->appendChild(*body);
    document->appendChild(*html);
    document->updateWellKnownElements();
    if (outDiv) {
        *outDiv = div.get();
    }
    return document;
}

} // namespace

TEST(Dom, TreeStructureAndSiblings) {
    RefPtr<Document> document = makeDocument();
    RefPtr<Element> parent = document->createElement("div");
    RefPtr<Element> a = document->createElement("span");
    RefPtr<Element> b = document->createElement("span");
    RefPtr<Element> c = document->createElement("span");
    document->appendChild(*parent);
    parent->appendChild(*a);
    parent->appendChild(*c);
    parent->insertBefore(*b, c.get());

    EXPECT_EQ(parent->childCount(), 3u);
    EXPECT_EQ(parent->childAt(0), a.get());
    EXPECT_EQ(parent->childAt(1), b.get());
    EXPECT_EQ(parent->childAt(2), c.get());
    EXPECT_EQ(a->nextSibling(), b.get());
    EXPECT_EQ(b->previousSibling(), a.get());
    EXPECT_EQ(c->nextSibling(), nullptr);
    EXPECT_EQ(a->previousSibling(), nullptr);
    EXPECT_EQ(parent->firstChild(), a.get());
    EXPECT_EQ(parent->lastChild(), c.get());
    EXPECT_EQ(b->parentNode(), parent.get());
    EXPECT_TRUE(parent->contains(*b));
    EXPECT_FALSE(b->contains(*parent));
}

TEST(Dom, MovingANodeDetachesItFromTheOldParent) {
    RefPtr<Document> document = makeDocument();
    RefPtr<Element> first = document->createElement("div");
    RefPtr<Element> second = document->createElement("div");
    RefPtr<Element> child = document->createElement("span");
    document->appendChild(*first);
    document->appendChild(*second);
    first->appendChild(*child);
    EXPECT_EQ(first->childCount(), 1u);

    second->appendChild(*child);
    EXPECT_EQ(first->childCount(), 0u);
    EXPECT_EQ(second->childCount(), 1u);
    EXPECT_EQ(child->parentNode(), second.get());
}

TEST(Dom, CyclesAreRejected) {
    RefPtr<Document> document = makeDocument();
    RefPtr<Element> parent = document->createElement("div");
    RefPtr<Element> child = document->createElement("div");
    parent->appendChild(*child);
    EXPECT_FALSE(child->appendChild(*parent));
    EXPECT_FALSE(parent->appendChild(*parent));
}

TEST(Dom, RemovedNodesStayAliveAndDisconnect) {
    RefPtr<Document> document = makeDocument();
    RefPtr<Element> parent = document->createElement("div");
    RefPtr<Element> child = document->createElement("span");
    document->appendChild(*parent);
    parent->appendChild(*child);
    EXPECT_TRUE(child->isConnected());

    parent->removeChild(*child);
    EXPECT_FALSE(child->isConnected());
    EXPECT_EQ(child->parentNode(), nullptr);
    EXPECT_EQ(child->nodeName(), "SPAN"); // still usable
}

TEST(Dom, TextContentReadsAndWrites) {
    Element* div = nullptr;
    RefPtr<Document> document = makeTree(&div);
    EXPECT_EQ(div->textContent(), "text");
    EXPECT_EQ(document->body()->textContent(), "text");

    div->setTextContent("replaced");
    EXPECT_EQ(div->childCount(), 1u);
    EXPECT_TRUE(div->firstChild()->isText());
    EXPECT_EQ(div->textContent(), "replaced");

    div->setTextContent("");
    EXPECT_EQ(div->childCount(), 0u);
    EXPECT_EQ(div->textContent(), "");
}

TEST(Dom, IdMapTracksConnectedElements) {
    Element* div = nullptr;
    RefPtr<Document> document = makeTree(&div);
    EXPECT_EQ(document->getElementById("a"), div);
    EXPECT_EQ(document->getElementById("missing"), nullptr);

    div->setAttribute(Atom("id"), "b");
    EXPECT_EQ(document->getElementById("a"), nullptr);
    EXPECT_EQ(document->getElementById("b"), div);

    RefPtr<Node> protector(div);
    div->remove();
    EXPECT_EQ(document->getElementById("b"), nullptr);

    document->body()->appendChild(*div);
    EXPECT_EQ(document->getElementById("b"), div);
}

TEST(Dom, ClassListOperations) {
    Element* div = nullptr;
    RefPtr<Document> document = makeTree(&div);
    EXPECT_TRUE(div->hasClass(Atom("x")));
    EXPECT_TRUE(div->hasClass(Atom("y")));
    EXPECT_FALSE(div->hasClass(Atom("z")));

    EXPECT_TRUE(div->addClass("z"));
    EXPECT_FALSE(div->addClass("z"));
    EXPECT_TRUE(div->hasClass(Atom("z")));
    EXPECT_TRUE(div->removeClass("x"));
    EXPECT_FALSE(div->hasClass(Atom("x")));
    EXPECT_TRUE(div->toggleClass("w"));
    EXPECT_FALSE(div->toggleClass("w"));
    EXPECT_EQ(div->classList().size(), 2u); // y, z
}

TEST(Dom, AttributesRoundTrip) {
    RefPtr<Document> document = makeDocument();
    RefPtr<Element> input = document->createElement("input");
    EXPECT_FALSE(input->hasAttribute(Atom("type")));
    input->setAttribute(Atom("type"), "text");
    EXPECT_TRUE(input->hasAttribute(Atom("type")));
    EXPECT_EQ(input->getAttributeOrEmpty(Atom("type")), "text");
    input->setAttribute(Atom("type"), "password");
    EXPECT_EQ(input->getAttributeOrEmpty(Atom("type")), "password");
    EXPECT_TRUE(input->removeAttribute(Atom("type")));
    EXPECT_FALSE(input->removeAttribute(Atom("type")));
    EXPECT_FALSE(input->hasAttribute(Atom("type")));
}

TEST(Dom, ElementNamesAreUppercaseTagsLowercase) {
    RefPtr<Document> document = makeDocument();
    RefPtr<Element> div = document->createElement("DiV");
    EXPECT_EQ(div->tagName().string(), "div");
    EXPECT_EQ(div->nodeName(), "DIV");
    EXPECT_EQ(div->knownTag(), html::HtmlTag::Div);
    RefPtr<Element> custom = document->createElement("my-widget");
    EXPECT_EQ(custom->knownTag(), html::HtmlTag::Unknown);
}

TEST(Dom, SerializerEscapesAndHandlesVoidElements) {
    RefPtr<Document> document = makeDocument();
    RefPtr<Element> div = document->createElement("div");
    document->appendChild(*div);
    div->setAttribute(Atom("title"), "a \"quoted\" & <value>");
    div->appendChild(*document->createTextNode("5 < 6 & 7 > 3"));
    div->appendChild(*document->createElement("br"));
    div->appendChild(*document->createComment("note"));

    const std::string html = div->outerHTML();
    EXPECT_NE(html.find("title=\"a &quot;quoted&quot; &amp; <value>\""), std::string::npos) << html;
    EXPECT_NE(html.find("5 &lt; 6 &amp; 7 &gt; 3"), std::string::npos) << html;
    EXPECT_NE(html.find("<br>"), std::string::npos) << html;
    EXPECT_EQ(html.find("</br>"), std::string::npos) << html;
    EXPECT_NE(html.find("<!--note-->"), std::string::npos) << html;
}

TEST(Dom, DirtyBitsPropagateToAncestors) {
    Element* div = nullptr;
    RefPtr<Document> document = makeTree(&div);
    for (dom::Node* node = document.get(); node; node = dom::nextInTreeOrder(node, document.get())) {
        node->clearDirty(0xFF);
    }

    div->markDirty(kDirtyPaintSelf);
    EXPECT_TRUE(div->dirtyBits() & kDirtyPaintSelf);
    EXPECT_FALSE(document->body()->dirtyBits() & kDirtyPaintChildren) << "paint-self does not propagate";

    div->markDirty(kDirtyStyleChildren);
    EXPECT_TRUE(document->body()->dirtyBits() & kDirtyStyleChildren);
    EXPECT_TRUE(document->dirtyBits() & kDirtyStyleChildren);
}

TEST(Dom, GetElementsByTagAndClass) {
    Element* div = nullptr;
    RefPtr<Document> document = makeTree(&div);
    EXPECT_EQ(document->getElementsByTagName("span").size(), 1u);
    EXPECT_EQ(document->getElementsByTagName("SPAN").size(), 1u);
    EXPECT_EQ(document->getElementsByTagName("div").size(), 1u);
    EXPECT_EQ(document->getElementsByClassName("x").size(), 1u);
    EXPECT_EQ(document->getElementsByClassName("nope").size(), 0u);
}

TEST(Dom, TheStyleAttributeFollowsTheInlineStyle) {
    RefPtr<Document> document = makeDocument();
    RefPtr<Element> div = document->createElement("div");
    const Atom style("style");
    div->setAttribute(style, "width:10px");
    EXPECT_EQ(div->getAttributeOrEmpty(style), "width:10px") << "as it was written";

    ASSERT_TRUE(css::setDeclaration(div->ensureInlineStyle(), "width", "20px", nullptr));
    div->syncInlineStyleAttribute();
    EXPECT_EQ(div->getAttributeOrEmpty(style), "width: 20px;");
    EXPECT_NE(div->outerHTML().find("width: 20px"), std::string::npos);

    css::removeDeclaration(div->ensureInlineStyle(), "width");
    div->syncInlineStyleAttribute();
    EXPECT_FALSE(div->hasAttribute(style));
}

TEST(Dom, AnEventIsDispatchedOnceAtATime) {
    Element* div = nullptr;
    RefPtr<Document> document = makeTree(&div);
    int runs = 0;
    bool nested = true;
    div->addEventListener(Atom("ping"), makeRef<FunctionEventListener>([&](Event& event) {
                              ++runs;
                              nested = event.dispatching() && dispatchEvent(*div, event);
                              event.stopPropagation();
                          }),
                          false, false);
    RefPtr<Event> event = makeRef<Event>(Atom("ping"), EventCategory::Plain, true, false);
    EXPECT_TRUE(dispatchEvent(*div, *event));
    EXPECT_EQ(runs, 1) << "a listener cannot send the event off again";
    EXPECT_FALSE(event->dispatching());
    EXPECT_EQ(event->target(), div);
    EXPECT_FALSE(event->propagationStopped()) << "the next dispatch starts afresh";
    dispatchEvent(*div, *event);
    EXPECT_EQ(runs, 2);
}

TEST(Dom, AnEventKeepsTheTargetThatAListenerRemoves) {
    RefPtr<Document> document = makeTree();
    RefPtr<Event> event = makeRef<Event>(Atom("ping"), EventCategory::Plain, true, false);
    std::string target;
    document->addEventListener(Atom("ping"), makeRef<FunctionEventListener>([&](Event& fired) {
                                   target = fired.target()->nodeName();
                               }),
                               false, false);
    {
        Node* div = document->getElementById("a");
        div->addEventListener(Atom("ping"),
                              makeRef<FunctionEventListener>([](Event& fired) { fired.target()->remove(); }), false, true);
        dispatchEvent(*div, *event);
    }
    EXPECT_EQ(target, "DIV");
    EXPECT_EQ(event->target()->nodeName(), "DIV");
}

TEST(Dom, ListenersOnThePathAreFoundWithoutAnEvent) {
    Element* div = nullptr;
    RefPtr<Document> document = makeTree(&div);
    EXPECT_FALSE(hasListenerOnPath(*div, Atom("ping")));
    const RefPtr<EventListener> listener = makeRef<FunctionEventListener>([](Event&) {});
    document->addEventListener(Atom("ping"), listener, false, false);
    EXPECT_TRUE(hasListenerOnPath(*div, Atom("ping")));
    EXPECT_FALSE(hasListenerOnPath(*div, Atom("pong")));
    document->removeEventListener(Atom("ping"), *listener, false);
    EXPECT_FALSE(hasListenerOnPath(*div, Atom("ping")));
}

TEST(Dom, ALabelKnowsItsControl) {
    RefPtr<Document> document = makeTree();
    RefPtr<Element> label = document->createElement("label");
    RefPtr<Element> inner = document->createElement("input");
    RefPtr<Element> named = document->createElement("textarea");
    named->setAttribute(Atom("id"), "named");
    document->body()->appendChild(*label);
    document->body()->appendChild(*named);
    EXPECT_EQ(labelledControl(*label), nullptr);
    label->appendChild(*inner);
    EXPECT_EQ(labelledControl(*label), inner.get());
    label->setAttribute(Atom("for"), "named");
    EXPECT_EQ(labelledControl(*label), named.get());
    label->setAttribute(Atom("for"), "missing");
    EXPECT_EQ(labelledControl(*label), nullptr);
}

TEST(Dom, ChildrenKeepTheirOrderWhereverTheyComeAndGo) {
    const RefPtr<Document> document = makeDocument();
    const std::array<RefPtr<Element>, 2> parents = {document->createElement("div"), document->createElement("div")};
    std::array<std::vector<Node*>, 2> expected;
    std::vector<RefPtr<Element>> nodes;
    for (int i = 0; i < 40; ++i) {
        nodes.push_back(document->createElement("p"));
    }
    std::minstd_rand random(7);
    const auto below = [&random](size_t count) { return static_cast<size_t>(random()) % count; };
    for (int step = 0; step < 20000; ++step) {
        Node& node = *nodes[below(nodes.size())];
        const size_t to = below(2);
        // Mostly at the ends, where a list has its free room.
        const size_t place = std::array<size_t, 3>{0, expected[to].size(), below(expected[to].size() + 1)}[below(3)];
        Node* reference = place < expected[to].size() ? expected[to][place] : nullptr;
        const bool insert = below(5) < 3;
        if (insert && reference == &node) {
            continue;
        }
        for (std::vector<Node*>& list : expected) {
            std::erase(list, &node);
        }
        if (insert) {
            ASSERT_TRUE(parents[to]->insertBefore(node, reference));
            expected[to].insert(std::find(expected[to].begin(), expected[to].end(), reference), &node);
        } else {
            node.remove();
        }
        for (size_t i = 0; i < 2; ++i) {
            const std::vector<Node*>& list = expected[i];
            ASSERT_EQ(parents[i]->childCount(), list.size());
            ASSERT_EQ(parents[i]->firstChild(), list.empty() ? nullptr : list.front());
            ASSERT_EQ(parents[i]->lastChild(), list.empty() ? nullptr : list.back());
            ASSERT_EQ(parents[i]->childAt(list.size()), nullptr);
            for (size_t j = 0; j < list.size(); ++j) {
                ASSERT_EQ(parents[i]->childAt(j), list[j]) << "step " << step;
                ASSERT_EQ(list[j]->indexInParent(), j);
                ASSERT_EQ(list[j]->previousSibling(), j == 0 ? nullptr : list[j - 1]);
                ASSERT_EQ(list[j]->nextSibling(), j + 1 == list.size() ? nullptr : list[j + 1]);
            }
        }
    }
}

TEST(Dom, ATreeHasALimitedDepth) {
    const RefPtr<Document> document = makeDocument();
    const auto bottomOf = [](Node& top) {
        Node* node = &top;
        while (node->lastChild()) {
            node = node->lastChild();
        }
        return node;
    };
    const auto deepen = [&](Node& top, size_t levels) {
        Node* bottom = bottomOf(top);
        for (; levels > 0; --levels) {
            const RefPtr<Element> element = document->createElement("div");
            EXPECT_TRUE(bottom->appendChild(*element));
            bottom = element.get();
        }
    };
    const auto chain = [&](size_t levels) {
        RefPtr<Element> top = document->createElement("div");
        deepen(*top, levels - 1);
        return top;
    };

    const RefPtr<Element> deep = chain(Node::kMaxDepth);
    EXPECT_FALSE(bottomOf(*deep)->appendChild(*document->createElement("div")));
    EXPECT_FALSE(document->appendChild(*deep)) << "the document is a level too";
    bottomOf(*deep)->remove();
    EXPECT_TRUE(document->appendChild(*deep)) << "what was taken out no longer counts";
    EXPECT_TRUE(bottomOf(*deep)->isConnected());

    const RefPtr<Element> half = chain(Node::kMaxDepth / 2);
    const RefPtr<Element> other = chain(Node::kMaxDepth / 2 + 1);
    EXPECT_FALSE(bottomOf(*half)->appendChild(*other)) << "two that fit only alone";
    EXPECT_EQ(other->parentNode(), nullptr);
    bottomOf(*other)->remove();
    EXPECT_TRUE(bottomOf(*half)->appendChild(*other));

    // What gets deeper far below its top counts there as well.
    const RefPtr<Element> small = chain(4);
    deepen(*small->firstChild(), 5);
    const RefPtr<Element> tall = chain(Node::kMaxDepth - 8);
    EXPECT_FALSE(bottomOf(*tall)->hasRoomFor(*small)) << "nine levels";
    bottomOf(*small)->remove();
    EXPECT_TRUE(bottomOf(*tall)->hasRoomFor(*small));
}
