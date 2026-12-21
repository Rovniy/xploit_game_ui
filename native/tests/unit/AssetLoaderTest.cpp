#include "core/AssetLoader.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

using namespace xgu;

namespace {

class AssetLoaderTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = std::filesystem::temp_directory_path() / "xgu_assets_test";
        std::filesystem::remove_all(root_);
        std::filesystem::create_directories(root_ / "UI" / "Menu" / "images");
        write("UI/Menu/index.html", "<div>hi</div>");
        write("UI/Menu/app.js", "console.log('x')");
        write("UI/Menu/images/icon.txt", "icon");
        write("secret.txt", "top secret");
        loader_ = std::make_unique<FileAssetLoader>(root_.string());
    }

    void TearDown() override {
        loader_.reset();
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }

    void write(const std::string& relative, const std::string& contents) {
        const std::filesystem::path path = root_ / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary);
        file << contents;
    }

    std::filesystem::path root_;
    std::unique_ptr<FileAssetLoader> loader_;
};

} // namespace

TEST_F(AssetLoaderTest, ResolvesRelativeReferences) {
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "./app.js"), "UI/Menu/app.js");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "app.js"), "UI/Menu/app.js");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "images/icon.txt"), "UI/Menu/images/icon.txt");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "../Menu/app.js"), "UI/Menu/app.js");
    EXPECT_EQ(loader_->resolve("", "UI/Menu/app.js"), "UI/Menu/app.js");
}

TEST_F(AssetLoaderTest, RejectsEscapesAndAbsolutePaths) {
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "../../../secret.txt").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "C:/Windows/system.ini").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "\\\\server\\share\\file").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "//server/share/file").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "/C:/Windows/system.ini").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "/../secret.txt").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "file:///C:/Windows/system.ini").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "file:///../secret.txt").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "file:////server/share/file").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "file://server/share/file").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "file://localhost.example/x").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "file:x.png").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "file:///").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "https://example.com/x.js").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "javascript:alert(1)").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "").has_value());
}

// The URLs of a page start at the UI root, so a path from the root, and a file URL
// of the root, name a file in it and nothing outside.
TEST_F(AssetLoaderTest, PathsFromTheRootAndFileUrlsStayInTheRoot) {
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "/etc/passwd"), "etc/passwd");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "/img/../a.png"), "a.png");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "\\img\\a.png"), "img/a.png");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "file:///UI/Menu/a%20b.png?v=2"), "UI/Menu/a b.png");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "FILE://LocalHost/x.png"), "x.png");
    EXPECT_EQ(xgu::FileAssetLoader::toFileUrl("UI/My Menu/100% #1?.png"), "file:///UI/My%20Menu/100%25%20%231%3F.png");
    EXPECT_EQ(xgu::FileAssetLoader::toFileUrl(""), "file:///");
}

TEST_F(AssetLoaderTest, ReferencesAreUrls) {
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "app.js?v=1"), "UI/Menu/app.js");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "app.js#start"), "UI/Menu/app.js");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "my%20icon.png"), "UI/Menu/my icon.png");
    EXPECT_EQ(loader_->resolve("UI/Menu/index.html", "100%.png"), "UI/Menu/100%.png") << "not an escape, so literal";
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "?v=1").has_value());
}

TEST_F(AssetLoaderTest, EscapesDoNotGetAroundTheRoot) {
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "%2e%2e/%2e%2e/%2e%2e/secret.txt").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "..%2f..%5c..%2fsecret.txt").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "C%3A/Windows/system.ini").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "%2Fetc/passwd").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "app.js%00.png").has_value());
}

TEST_F(AssetLoaderTest, AHostPathIsNotAUrl) {
    const std::string path = "UI/C#/100%25?/index.html";
    EXPECT_EQ(loader_->resolve({}, FileAssetLoader::toReference(path)), path);
}

TEST_F(AssetLoaderTest, APathThatIsNotUtf8IsMissingRatherThanACrash) {
    EXPECT_FALSE(loader_->exists("UI/Menu/\xFC" "ber.css"));
    EXPECT_FALSE(loader_->read("UI/Menu/\xFC" "ber.css").has_value());
}

TEST_F(AssetLoaderTest, AByteOrderMarkIsNotPartOfTheFile) {
    write("UI/Menu/bom.css", "\xEF\xBB\xBF#box { color: red }");
    EXPECT_EQ(loader_->read("UI/Menu/bom.css"), "#box { color: red }");
}

TEST_F(AssetLoaderTest, NormalizeHandlesDotSegments) {
    EXPECT_EQ(FileAssetLoader::normalize("a/./b/../c"), "a/c");
    EXPECT_EQ(FileAssetLoader::normalize("a//b"), "a/b");
    EXPECT_EQ(FileAssetLoader::normalize("a\\b"), "a/b");
    EXPECT_FALSE(FileAssetLoader::normalize("../a").has_value());
    EXPECT_FALSE(FileAssetLoader::normalize("a/../../b").has_value());
}

TEST_F(AssetLoaderTest, ReadsFilesInsideTheRoot) {
    const auto contents = loader_->read("UI/Menu/index.html");
    ASSERT_TRUE(contents.has_value());
    EXPECT_EQ(*contents, "<div>hi</div>");
    EXPECT_TRUE(loader_->exists("UI/Menu/app.js"));
    EXPECT_FALSE(loader_->exists("UI/Menu/missing.js"));
    EXPECT_FALSE(loader_->read("UI/Menu/missing.js").has_value());
}

TEST_F(AssetLoaderTest, ReadRejectsEscapingPaths) {
    EXPECT_FALSE(loader_->read("../secret.txt").has_value());
    EXPECT_FALSE(loader_->exists("../secret.txt"));
    // The file exists, but only through a path inside the root.
    EXPECT_TRUE(loader_->exists("secret.txt"));
}
