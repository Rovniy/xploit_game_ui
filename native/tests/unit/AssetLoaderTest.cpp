#include "core/AssetLoader.h"

#include "TestDirectory.h"
#include "core/Log.h"
#include "core/View.h"

#include <gtest/gtest.h>

#include <windows.h>
#include <winioctl.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>

using namespace xgu;

namespace {

class AssetLoaderTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = xgu::test::testDirectory("xgu_assets_test");
        std::filesystem::create_directories(root_ / "UI" / "Menu" / "images");
        write("UI/Menu/index.html", "<div>hi</div>");
        write("UI/Menu/app.js", "console.log('x')");
        write("UI/Menu/images/icon.txt", "icon");
        write("secret.txt", "top secret");
        loader_ = std::make_unique<FileAssetLoader>(root_.string());
    }

    void TearDown() override {
        loader_.reset();
        xgu::test::removeTestDirectory(root_);
    }

    void write(const std::string& relative, const std::string& contents) {
        const std::filesystem::path path = root_ / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary);
        file << contents;
    }

    // A junction, which, unlike a symbolic link, takes no rights to make.
    static bool makeJunction(const std::filesystem::path& link, const std::filesystem::path& target) {
        const std::wstring command = L"mklink /J \"" + link.native() + L"\" \"" + target.native() + L"\" >nul 2>nul";
        std::error_code ec;
        return _wsystem(command.c_str()) == 0 && std::filesystem::exists(link, ec);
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
    EXPECT_FALSE(FileAssetLoader::normalize("a/b:c").has_value());
    EXPECT_FALSE(FileAssetLoader::normalize("a/C:/../b").has_value());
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

TEST_F(AssetLoaderTest, ALinkOutOfTheRootIsNotRead) {
    const FileAssetLoader menu((root_ / "UI").string());
    write("outside/secret.js", "secret");
    write("UI/fonts/face.ttf", "font");
    if (!makeJunction(root_ / "UI" / "Menu" / "link", root_ / "outside")) {
        GTEST_SKIP() << "this volume has no junctions";
    }
    EXPECT_FALSE(menu.read("Menu/link/secret.js").has_value());
    EXPECT_FALSE(menu.exists("Menu/link/secret.js"));
    EXPECT_TRUE(menu.leadsOutside("Menu/link/secret.js"));
    EXPECT_TRUE(menu.leadsOutside("Menu/link"));
    EXPECT_FALSE(menu.leadsOutside("fonts"));
    EXPECT_FALSE(menu.leadsOutside("Menu/missing"));
    // A root that contains both ends of the link has nothing outside.
    EXPECT_EQ(loader_->read("UI/Menu/link/secret.js"), "secret");
}

TEST_F(AssetLoaderTest, ALinkInAFolderIsFound) {
    const FileAssetLoader ui((root_ / "UI").string());
    write("outside/face.ttf", "font");
    write("UI/shared/face.ttf", "font");
    write("UI/fonts/deep/er/face.ttf", "font");
    if (!makeJunction(root_ / "UI" / "fonts" / "deep" / "inside", root_ / "UI" / "shared")) {
        GTEST_SKIP() << "this volume has no junctions";
    }
    EXPECT_EQ(ui.linkOutside("fonts"), std::nullopt) << "a link that stays in the root";
    EXPECT_EQ(ui.linkOutside("missing"), std::nullopt);
    ASSERT_TRUE(makeJunction(root_ / "UI" / "fonts" / "deep" / "er" / L"ä", root_ / "outside"));
    EXPECT_EQ(ui.linkOutside("fonts"), "fonts/deep/er/ä");
    EXPECT_EQ(ui.linkOutside("fonts/deep/er/ä"), "fonts/deep/er/ä") << "the folder itself";
}

// Skia reads the folder of the fonts, and it follows every link.
TEST_F(AssetLoaderTest, FontsAreNotReadThroughALinkOutOfTheRoot) {
    write("UI/fonts/face.ttf", "font");
    write("outside/face.ttf", "font");
    if (!makeJunction(root_ / "UI" / "fonts" / "link", root_ / "outside")) {
        GTEST_SKIP() << "this volume has no junctions";
    }
    std::string logs;
    Log::setCallback([](void* out, int, const char* message) { *static_cast<std::string*>(out) += message; }, &logs);
    ViewDesc desc;
    desc.uiRoot = (root_ / "UI").string();
    { const View view(desc); }
    Log::setCallback(nullptr, nullptr);
    EXPECT_NE(logs.find("are not read: \"fonts/link\" is a link out of the UI root"), std::string::npos) << logs;
}

TEST_F(AssetLoaderTest, AFolderWhoseNameStartsLikeTheRootIsOutside) {
    write("UI2/secret.js", "secret");
    const FileAssetLoader ui((root_ / "UI").string());
    if (!makeJunction(root_ / "UI" / "link", root_ / "UI2")) {
        GTEST_SKIP() << "this volume has no junctions";
    }
    EXPECT_FALSE(ui.read("link/secret.js").has_value());
}

TEST_F(AssetLoaderTest, TheRootItselfMayBeALink) {
    if (!makeJunction(root_ / "linked", root_ / "UI")) {
        GTEST_SKIP() << "this volume has no junctions";
    }
    const FileAssetLoader linked((root_ / "linked").string());
    EXPECT_EQ(linked.read("Menu/app.js"), "console.log('x')");
    EXPECT_TRUE(linked.exists("Menu/app.js"));
}

TEST_F(AssetLoaderTest, TheRootIsFoundHoweverItIsWritten) {
    std::string upper = (root_ / "UI").string();
    for (char& c : upper) {
        c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    }
    EXPECT_EQ(FileAssetLoader(upper).read("Menu/app.js"), "console.log('x')");
    EXPECT_EQ(FileAssetLoader((root_ / "UI").string() + "\\").read("menu/APP.js"), "console.log('x')");
    EXPECT_EQ(FileAssetLoader((root_ / "UI" / "Menu" / "..").string()).read("Menu/app.js"), "console.log('x')");

    std::error_code ec;
    const std::filesystem::path relative = std::filesystem::relative(root_ / "UI", ec);
    if (!ec && !relative.empty()) { // empty when the test runs on another drive
        EXPECT_EQ(FileAssetLoader(relative.string()).read("Menu/app.js"), "console.log('x')");
    }
}

TEST_F(AssetLoaderTest, AStreamOfAFileIsNotAFile) {
    write("UI/Menu/plain.txt", "plain");
    write("UI/Menu/plain.txt:hidden", "hidden");
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "./plain.txt:hidden").has_value());
    EXPECT_FALSE(loader_->resolve("UI/Menu/index.html", "images/../plain.txt%3Ahidden").has_value());
    EXPECT_FALSE(loader_->read("UI/Menu/plain.txt:hidden").has_value());
    EXPECT_FALSE(loader_->exists("UI/Menu/plain.txt:hidden"));
    EXPECT_FALSE(loader_->read("UI/Menu/plain.txt::$DATA").has_value());
    EXPECT_EQ(loader_->read("UI/Menu/plain.txt"), "plain");
}

TEST_F(AssetLoaderTest, AFileThatDoesNotFitIntoMemoryIsMissingRatherThanAnException) {
    write("UI/Menu/video.mp4", "");
    const HANDLE file = CreateFileW((root_ / "UI" / "Menu" / "video.mp4").c_str(), GENERIC_WRITE, 0, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(file, INVALID_HANDLE_VALUE);
    DWORD ignored = 0;
    LARGE_INTEGER size{};
    size.QuadPart = 1ll << 42; // of zeros that take no room on the disk
    const bool made = DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &ignored, nullptr) &&
                      SetFilePointerEx(file, size, nullptr, FILE_BEGIN) && SetEndOfFile(file);
    CloseHandle(file);
    if (!made) {
        GTEST_SKIP() << "the disk of the temporary files has no sparse files";
    }
    EXPECT_TRUE(loader_->exists("UI/Menu/video.mp4"));
    std::optional<std::string> contents;
    EXPECT_NO_THROW(contents = loader_->read("UI/Menu/video.mp4"));
    EXPECT_FALSE(contents.has_value());
}

TEST_F(AssetLoaderTest, ReadsAPathLongerThanMaxPath) {
    std::string relative = "UI";
    for (int i = 0; i < 6; ++i) {
        relative += "/a folder with a name of more than fifty characters, no. " + std::to_string(i);
    }
    relative += "/page.html";
    const std::filesystem::path full(L"\\\\?\\" + (root_ / relative).make_preferred().native());
    std::error_code ec;
    std::filesystem::create_directories(full.parent_path(), ec);
    ASSERT_FALSE(ec) << ec.message();
    std::ofstream(full, std::ios::binary) << "deep";
    ASSERT_GT(full.native().size(), 300u);

    EXPECT_EQ(loader_->read(relative), "deep");
    EXPECT_TRUE(loader_->exists(relative));
    std::filesystem::remove_all(std::filesystem::path(L"\\\\?\\" + (root_ / "UI").make_preferred().native()), ec);
}
