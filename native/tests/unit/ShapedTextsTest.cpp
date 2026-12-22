#include "text/ShapedTexts.h"

#include "TestDirectory.h"
#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "html/LexborHtmlParser.h"
#include "text/FontManager.h"
#include "text/InlineContent.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

using namespace xgu;
using namespace xgu::text;

namespace {

class ShapedTextsTest : public ::testing::Test {
protected:
    void load(const std::string& body) {
        texts_.reset();
        style_.reset();
        document_ = makeRef<dom::Document>();
        texts_ = std::make_shared<ShapedTexts>(document_->fonts(), 1.0f);
        html::LexborHtmlParser parser;
        ASSERT_TRUE(parser.parseDocument("<body>" + body + "</body>", *document_));
        style_ = std::make_unique<css::StyleEngine>(*document_);
        style_->recalcStyles(800.0f, 600.0f);
    }

    // The text of an element as a box has it, laid out.
    std::unique_ptr<InlineContent> textOf(dom::Element& element, float width = 300.0f) {
        auto content = std::make_unique<InlineContent>(texts_);
        content->build(element, 0, element.childCount(), css::LengthContext{}, {});
        content->layout(width);
        return content;
    }
    std::unique_ptr<InlineContent> textOf(std::string_view id) { return textOf(*document_->getElementById(id)); }

    RefPtr<dom::Document> document_;
    std::unique_ptr<css::StyleEngine> style_;
    std::shared_ptr<ShapedTexts> texts_; // after the document, whose fonts it refers to
};

} // namespace

TEST_F(ShapedTextsTest, ATextThatGoesIsTakenByTheNextOneLikeIt) {
    load("<p id='a'>Gold <b>12</b></p><p id='b' style='color: #ff0000'>Gold <b>12</b></p>");
    std::unique_ptr<InlineContent> first = textOf("a");
    std::unique_ptr<InlineContent> second = textOf("b");
    EXPECT_EQ(texts_->parked(), 0u) << "both are shown, so each has its own";
    const InlineContent::Size size = first->layout(300.0f);

    first.reset();
    EXPECT_EQ(texts_->parked(), 1u);
    first = textOf("b");
    EXPECT_EQ(texts_->parked(), 0u) << "a colour is not part of the shape";
    EXPECT_EQ(first->layout(300.0f).width, size.width);
    EXPECT_EQ(first->layout(300.0f).height, size.height);

    first->invalidate();
    first.reset();
    second.reset();
    EXPECT_EQ(texts_->parked(), 1u) << "the first had nothing left to give";
}

TEST_F(ShapedTextsTest, ATextSetInAnotherWayIsNotTaken) {
    const std::vector<std::string> others = {
        "<p>Gold <b>13</b></p>",
        "<p>Gold <i>12</i></p>",
        "<p>Gold 12</p>",
        "<p><b>Gold 12</b></p>",
        "<p>Gold <b style='line-height: 30px'>12</b></p>",
        "<p>Gold <b style='padding: 0 3px'>12</b></p>",
        "<p style='font-size: 15px'>Gold <b>12</b></p>",
        "<p style='font-family: monospace'>Gold <b>12</b></p>",
        "<p style='font-weight: 700'>Gold <b>12</b></p>",
        "<p style='letter-spacing: 1px'>Gold <b>12</b></p>",
        "<p style='line-height: 30px'>Gold <b>12</b></p>",
        "<p style='text-align: center'>Gold <b>12</b></p>",
        "<p style='text-decoration: underline'>Gold <b>12</b></p>",
        "<p style='text-shadow: 1px 1px 0 #000000'>Gold <b>12</b></p>",
        "<p style='white-space: nowrap'>Gold <b>12</b></p>",
        "<p style='text-overflow: ellipsis'>Gold <b>12</b></p>",
    };
    std::string body = "<p>Gold <b>12</b></p><p>Gold <b>12</b></p>";
    for (const std::string& other : others) {
        body += other;
    }
    load(body);
    dom::Node& parent = *document_->body();
    const auto paragraph = [&parent](size_t index) -> dom::Element& {
        return static_cast<dom::Element&>(*parent.childAt(index));
    };

    textOf(paragraph(0));
    ASSERT_EQ(texts_->parked(), 1u);
    for (size_t i = 0; i < others.size(); ++i) {
        const std::unique_ptr<InlineContent> other = textOf(paragraph(i + 2));
        EXPECT_EQ(texts_->parked(), 1u) << others[i];
        other->invalidate(); // so that it is not left behind
    }
    const std::unique_ptr<InlineContent> same = textOf(paragraph(1));
    EXPECT_EQ(texts_->parked(), 0u);
}

TEST_F(ShapedTextsTest, AFontThatComesLaterIsUsed) {
    std::ifstream file("C:/Windows/Fonts/consola.ttf", std::ios::binary);
    if (!file) {
        GTEST_SKIP() << "this needs Consolas";
    }
    const std::string bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    load("<p id='a' style='font-family: \"Comes Later\", Arial; font-size: 20px'>Illicit</p>");

    const float before = textOf("a")->layout(300.0f).width;
    ASSERT_EQ(texts_->parked(), 1u);
    document_->fonts().registerFontFace("Comes Later", 400, false, bytes);
    const std::unique_ptr<InlineContent> after = textOf("a");
    EXPECT_EQ(texts_->parked(), 0u);
    EXPECT_GT(after->layout(300.0f).width, before * 1.5f) << "letters as wide as an m now";
}

TEST_F(ShapedTextsTest, AFontDirectoryEmptiesThemToo) {
    const std::filesystem::path directory = xgu::test::testDirectory("xgu_shaped_texts_test");
    load("<p id='a'>Gold</p><p id='b'>Iron</p>");
    FontManager manager; // not the one of the process, which the other tests use
    DocumentFonts fonts(manager);
    texts_ = std::make_shared<ShapedTexts>(fonts, 1.0f);

    textOf("a");
    ASSERT_EQ(texts_->parked(), 1u);
    manager.addFontDirectory(directory.string());
    const std::unique_ptr<InlineContent> other = textOf("b");
    EXPECT_EQ(texts_->parked(), 0u) << "the family of the other text may be a font of that directory now";
    xgu::test::removeTestDirectory(directory);
    other->invalidate();
}

TEST_F(ShapedTextsTest, OnlyTheLastFewStay) {
    std::string body;
    for (int i = 0; i < 1000; ++i) {
        body += "<p>Row " + std::to_string(i) + "</p>";
    }
    body += "<p>" + std::string(ShapedTexts::kKeptBytes / 4, 'x') + "</p>";
    body += "<p>" + std::string(ShapedTexts::kKeptBytes + 1, 'x') + "</p>";
    load(body);
    dom::Node& parent = *document_->body();
    const auto paragraph = [&parent](size_t index) -> dom::Element& {
        return static_cast<dom::Element&>(*parent.childAt(index));
    };

    std::vector<std::unique_ptr<InlineContent>> shown;
    for (size_t i = 0; i < 1000; ++i) {
        shown.push_back(textOf(paragraph(i)));
    }
    shown.clear();
    EXPECT_EQ(texts_->parked(), 1000u) << "a list that is written anew takes them back in the same layout";
    texts_->trim();
    EXPECT_EQ(texts_->parked(), ShapedTexts::kKeptTexts);
    textOf(paragraph(999));
    EXPECT_EQ(texts_->parked(), ShapedTexts::kKeptTexts) << "one of the last, so it was taken and came back";
    textOf(paragraph(0));
    EXPECT_EQ(texts_->parked(), ShapedTexts::kKeptTexts + 1) << "long gone, so it was shaped again";

    // A few long ones weigh as much as many short ones.
    for (int i = 0; i < 6; ++i) {
        shown.push_back(textOf(paragraph(1000)));
    }
    shown.clear();
    texts_->trim();
    EXPECT_LE(texts_->parked(), 4u);
    const size_t kept = texts_->parked();
    textOf(paragraph(1001));
    EXPECT_EQ(texts_->parked(), kept) << "too long to be kept at all";
}
