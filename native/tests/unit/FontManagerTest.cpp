// Where fonts come from: @font-face rules, the directories of several UI roots.
// The font files are the ones every Windows has.

#include "text/FontManager.h"

#include <include/core/SkString.h>
#include <include/core/SkTypeface.h>
#include <modules/skparagraph/include/FontCollection.h>

#include "TestDirectory.h"
#include "core/AssetLoader.h"
#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "html/LexborHtmlParser.h"
#include "layout/LayoutEngine.h"
#include "paint/Canvas2D.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

using namespace xgu;
using xgu::text::FontManager;

namespace {

const std::filesystem::path kSystemFonts = "C:/Windows/Fonts";

class FontManagerTest : public ::testing::Test {
protected:
    void SetUp() override {
        for (const char* file : {"consola.ttf", "arial.ttf"}) {
            if (!std::filesystem::exists(kSystemFonts / file)) {
                GTEST_SKIP() << file << " is not installed";
            }
        }
        directory_ = xgu::test::testDirectory("xgu_fonts_test");
        std::filesystem::create_directories(directory_ / "a");
        std::filesystem::create_directories(directory_ / "b");
        std::filesystem::copy_file(kSystemFonts / "consola.ttf", directory_ / "a" / "consola.ttf");
        std::filesystem::copy_file(kSystemFonts / "arial.ttf", directory_ / "b" / "arial.ttf");
        fonts_.useTestFontsOnly((directory_ / "a").string());
    }

    void TearDown() override {
        xgu::test::removeTestDirectory(directory_);
    }

    static std::string bytesOf(const char* file) {
        std::ifstream stream(kSystemFonts / file, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    }

    // The name in the font file that `family` ends up with.
    std::string fontFor(const char* family, int weight = 400, bool italic = false) {
        const SkFontStyle style(weight, SkFontStyle::kNormal_Width,
                                italic ? SkFontStyle::kItalic_Slant : SkFontStyle::kUpright_Slant);
        const auto faces = page_.fontCollection()->findTypefaces({SkString(family)}, style);
        if (faces.empty()) {
            return {};
        }
        SkString name;
        faces.front()->getFamilyName(&name);
        return name.c_str();
    }

    std::filesystem::path directory_;
    FontManager fonts_; // not the one of the process, which the other tests use
    text::DocumentFonts page_{fonts_};
};

} // namespace

TEST_F(FontManagerTest, EveryDirectoryCounts) {
    EXPECT_EQ(fontFor("Consolas"), "Consolas");
    EXPECT_NE(fontFor("Arial"), "Arial") << "not there yet";
    // The second view has another UI root; the collection is already in use.
    fonts_.addFontDirectory((directory_ / "b").string());
    EXPECT_EQ(fontFor("Arial"), "Arial");
    EXPECT_EQ(fontFor("Consolas"), "Consolas") << "the first view keeps its fonts";
}

TEST_F(FontManagerTest, APageWithFontsOfItsOwnSeesANewDirectoryToo) {
    page_.registerFontFace("Game UI", 400, false, bytesOf("consola.ttf"));
    EXPECT_NE(fontFor("Arial"), "Arial") << "not there yet";
    fonts_.addFontDirectory((directory_ / "b").string());
    EXPECT_EQ(fontFor("Arial"), "Arial");
    EXPECT_EQ(fontFor("Game UI"), "Consolas");
}

TEST_F(FontManagerTest, PagesWithTheSameFileShareTheFont) {
    const auto typeface = [](text::DocumentFonts& page) {
        return page.fontCollection()->findTypefaces({SkString("Game UI")}, SkFontStyle::Normal()).front();
    };
    page_.registerFontFace("Game UI", 400, false, bytesOf("arial.ttf"));
    text::DocumentFonts other(fonts_);
    other.registerFontFace("Game UI", 400, false, bytesOf("arial.ttf"));
    EXPECT_EQ(typeface(page_), typeface(other)) << "a font may take many megabytes";

    const uint32_t before = other.generation();
    other.registerFontFace("Game UI", 400, false, bytesOf("arial.ttf"));
    EXPECT_EQ(other.generation(), before) << "nothing to shape again";
    other.registerFontFace("Game UI", 400, false, bytesOf("consola.ttf"));
    EXPECT_NE(other.generation(), before);
    EXPECT_NE(typeface(page_), typeface(other));
}

TEST_F(FontManagerTest, AFontFaceGoesByTheWeightOfItsRule) {
    // Both files call themselves regular.
    page_.registerFontFace("Game UI", 400, false, bytesOf("arial.ttf"));
    page_.registerFontFace("Game UI", 700, false, bytesOf("consola.ttf"));
    EXPECT_EQ(fontFor("Game UI", 400), "Arial");
    EXPECT_EQ(fontFor("Game UI", 700), "Consolas");
    EXPECT_EQ(fontFor("Game UI", 900), "Consolas") << "the nearest one";
    EXPECT_EQ(fontFor("game ui", 700), "Consolas") << "family names ignore case";
}

TEST_F(FontManagerTest, RegisteringAFontFaceAgainReplacesIt) {
    page_.registerFontFace("Game UI", 400, false, bytesOf("arial.ttf"));
    EXPECT_EQ(fontFor("Game UI"), "Arial");
    page_.registerFontFace("Game UI", 400, false, bytesOf("consola.ttf"));
    EXPECT_EQ(fontFor("Game UI"), "Consolas") << "and nothing remembers the old one";
}

TEST_F(FontManagerTest, AFontFaceComesBeforeAnInstalledFontOfThatName) {
    page_.registerFontFace("Consolas", 400, false, bytesOf("arial.ttf"));
    EXPECT_EQ(fontFor("Consolas"), "Arial");
}

TEST_F(FontManagerTest, ADamagedFontIsIgnored) {
    page_.registerFontFace("Broken", 400, false, "this is not a font");
    page_.registerFontFace("Empty", 400, false, {});
    EXPECT_EQ(fontFor("Broken"), "Consolas") << "the default font stands in";
    EXPECT_EQ(fontFor("Empty"), "Consolas");
}

// --- pages --------------------------------------------------------------------

namespace {

// A page with one @font-face font, in the fonts of the process.
class FontPage {
public:
    FontPage(const std::string& face, const std::string& file) : files_(kSystemFonts.string()) {
        document_->setAssetLoader(&files_);
        html::LexborHtmlParser().parseDocument("<style>@font-face { font-family: \"" + face + "\"; src: url(" + file +
                                                   ") } span { font: 20px \"Game UI\" }</style><p><span>iiiiiiii</span></p>",
                                               *document_);
        style_ = std::make_unique<css::StyleEngine>(*document_);
        style_->reloadStyleSheets();
        layout_ = std::make_unique<layout::LayoutEngine>(*document_);
        update();
    }

    void update() {
        style_->recalcStyles(800.0f, 600.0f);
        layout_->layout(800.0f, 600.0f);
    }
    float textWidth() {
        return layout_->inlineRectsFor(*document_->getElementsByTagName("span").front()).front().width;
    }
    void setText(std::string_view text) {
        static_cast<dom::CharacterData*>(document_->getElementsByTagName("span").front()->firstChild())->setData(text);
        update();
    }
    // Lines with the same letters in new elements, as `innerHTML` makes them. Three times,
    // because a text that is there often is copied and not shaped.
    void writeLines() {
        for (int i = 0; i < 3; ++i) {
            clear();
            for (int line = 0; line < 3; ++line) {
                RefPtr<dom::Element> span = document_->createElement("span");
                span->appendChild(*document_->createTextNode("iiiiiiii"));
                RefPtr<dom::Element> block = document_->createElement("div");
                block->appendChild(*span);
                document_->getElementsByTagName("p").front()->appendChild(*block);
            }
            update();
        }
    }
    void clear() {
        dom::Element& paragraph = *document_->getElementsByTagName("p").front();
        while (paragraph.firstChild()) {
            paragraph.removeChild(*paragraph.firstChild());
        }
        update();
    }
    void addFontFace(const std::string& face, const std::string& file) {
        RefPtr<dom::Element> sheet = document_->createElement("style");
        sheet->appendChild(*document_->createTextNode("@font-face { font-family: \"" + face + "\"; src: url(" +
                                                      file + ") }"));
        document_->documentElement()->appendChild(*sheet);
        style_->reloadStyleSheets();
        update();
    }
    float canvasTextWidth() {
        RefPtr<dom::Element> canvas = document_->createElement("canvas");
        paint::Canvas2D context(*canvas);
        context.state().font = *paint::parseCanvasFont("20px \"Game UI\"", {});
        return context.measureText("iiiiiiii").width;
    }

private:
    FileAssetLoader files_;
    RefPtr<dom::Document> document_ = makeRef<dom::Document>();
    std::unique_ptr<css::StyleEngine> style_;
    std::unique_ptr<layout::LayoutEngine> layout_;
};

} // namespace

TEST_F(FontManagerTest, TwoPagesMayGiveOneNameToDifferentFonts) {
    FontPage narrow("Game UI", "arial.ttf");
    const float narrowWidth = narrow.textWidth();
    const float narrowCanvas = narrow.canvasTextWidth();
    FontPage wide("Game UI", "consola.ttf");
    EXPECT_GT(wide.textWidth(), narrowWidth * 1.5f) << "an i of a monospaced font is wide";
    EXPECT_GT(wide.canvasTextWidth(), narrowCanvas * 1.5f);

    narrow.setText("iiiiiii");
    narrow.setText("iiiiiiii"); // shaped again, after the other page brought its font
    EXPECT_EQ(narrow.textWidth(), narrowWidth);
    EXPECT_EQ(narrow.canvasTextWidth(), narrowCanvas);
}

TEST_F(FontManagerTest, AFontFaceIsForThePageThatHasTheRule) {
    FontPage with("Game UI", "consola.ttf");
    FontPage without("Another", "consola.ttf");
    EXPECT_LT(without.textWidth(), with.textWidth() / 1.5f) << "the default font stands in";
    EXPECT_LT(without.canvasTextWidth(), with.canvasTextWidth() / 1.5f);
}

TEST_F(FontManagerTest, PagesDoNotShareTheirShapedTexts) {
    FontPage narrow("Game UI", "arial.ttf");
    FontPage wide("Game UI", "consola.ttf");
    const float narrowWidth = narrow.textWidth();
    const float wideWidth = wide.textWidth();
    ASSERT_GT(wideWidth, narrowWidth * 1.5f);
    for (int i = 0; i < 3; ++i) {
        narrow.writeLines();
        EXPECT_EQ(narrow.textWidth(), narrowWidth);
        narrow.clear(); // what it had is there to be taken now
        wide.writeLines();
        EXPECT_EQ(wide.textWidth(), wideWidth);
        wide.clear();
    }
}

TEST_F(FontManagerTest, ATextWrittenAnewTakesTheFontThatCameInBetween) {
    FontPage page("Another", "consola.ttf");
    page.writeLines(); // so that there are shaped texts to take
    const float before = page.textWidth();
    page.addFontFace("Game UI", "consola.ttf");
    page.writeLines();
    const float after = page.textWidth();
    EXPECT_GT(after, before * 1.5f) << "the default font stood in";

    page.addFontFace("Game UI", "arial.ttf"); // another file for the same name
    page.writeLines();
    EXPECT_LT(page.textWidth(), after / 1.5f);
}
