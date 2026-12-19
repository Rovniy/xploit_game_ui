// Where fonts come from: @font-face rules, the directories of several UI roots.
// The font files are the ones every Windows has.

#include "text/FontManager.h"

#include <include/core/SkString.h>
#include <include/core/SkTypeface.h>
#include <modules/skparagraph/include/FontCollection.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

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
        directory_ = std::filesystem::temp_directory_path() / "xgu_fonts_test";
        std::filesystem::remove_all(directory_);
        std::filesystem::create_directories(directory_ / "a");
        std::filesystem::create_directories(directory_ / "b");
        std::filesystem::copy_file(kSystemFonts / "consola.ttf", directory_ / "a" / "consola.ttf");
        std::filesystem::copy_file(kSystemFonts / "arial.ttf", directory_ / "b" / "arial.ttf");
        fonts_.useTestFontsOnly((directory_ / "a").string());
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(directory_, ec);
    }

    static std::string bytesOf(const char* file) {
        std::ifstream stream(kSystemFonts / file, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    }

    // The name in the font file that `family` ends up with.
    std::string fontFor(const char* family, int weight = 400, bool italic = false) {
        const SkFontStyle style(weight, SkFontStyle::kNormal_Width,
                                italic ? SkFontStyle::kItalic_Slant : SkFontStyle::kUpright_Slant);
        const auto faces = fonts_.fontCollection()->findTypefaces({SkString(family)}, style);
        if (faces.empty()) {
            return {};
        }
        SkString name;
        faces.front()->getFamilyName(&name);
        return name.c_str();
    }

    std::filesystem::path directory_;
    FontManager fonts_; // not the one of the process, which the other tests use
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

TEST_F(FontManagerTest, AFontFaceGoesByTheWeightOfItsRule) {
    // Both files call themselves regular.
    fonts_.registerFontFace("Game UI", 400, false, bytesOf("arial.ttf"));
    fonts_.registerFontFace("Game UI", 700, false, bytesOf("consola.ttf"));
    EXPECT_EQ(fontFor("Game UI", 400), "Arial");
    EXPECT_EQ(fontFor("Game UI", 700), "Consolas");
    EXPECT_EQ(fontFor("Game UI", 900), "Consolas") << "the nearest one";
    EXPECT_EQ(fontFor("game ui", 700), "Consolas") << "family names ignore case";
}

TEST_F(FontManagerTest, RegisteringAFontFaceAgainReplacesIt) {
    fonts_.registerFontFace("Game UI", 400, false, bytesOf("arial.ttf"));
    EXPECT_EQ(fontFor("Game UI"), "Arial");
    fonts_.registerFontFace("Game UI", 400, false, bytesOf("consola.ttf"));
    EXPECT_EQ(fontFor("Game UI"), "Consolas") << "and nothing remembers the old one";
}

TEST_F(FontManagerTest, AFontFaceComesBeforeAnInstalledFontOfThatName) {
    fonts_.registerFontFace("Consolas", 400, false, bytesOf("arial.ttf"));
    EXPECT_EQ(fontFor("Consolas"), "Arial");
}

TEST_F(FontManagerTest, ADamagedFontIsIgnored) {
    fonts_.registerFontFace("Broken", 400, false, "this is not a font");
    fonts_.registerFontFace("Empty", 400, false, {});
    EXPECT_EQ(fontFor("Broken"), "Consolas") << "the default font stands in";
    EXPECT_EQ(fontFor("Empty"), "Consolas");
}
