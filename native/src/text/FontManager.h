#pragma once

#include <include/core/SkRefCnt.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace skia::textlayout {
class FontCollection;
}
class SkFontMgr;
class SkUnicode;

namespace xgu::text {

class FaceList;
struct FontFile;

// Fonts that every page can use, in the order they are asked: the font files next
// to each view's UI ("<uiRoot>/fonts"), and the system fonts. One instance per
// process, so every view sees the fonts of all of them. What a page brings with
// @font-face is its own, see DocumentFonts.
//
// Directories may be added from any thread. They are read, and everything else
// happens, on the runtime thread.
class FontManager {
public:
    FontManager();
    ~FontManager();

    static FontManager& instance();

    // Adds a directory of font files (ttf/otf). Call once per UI root; the same
    // path again is ignored.
    void addFontDirectory(const std::string& directory);

    // Leaves the system fonts out and disables fallback, so text measurements do
    // not depend on the machine. Drops the directories added before.
    void useTestFontsOnly(const std::string& directory);

    sk_sp<skia::textlayout::FontCollection> fontCollection();
    // Changes whenever the fonts do, so what was shaped before can be thrown away.
    uint32_t generation() const { return generation_.load(std::memory_order_relaxed); }
    sk_sp<SkUnicode> unicode();

    // Family used when a document asks for something unavailable.
    const std::string& defaultFamily() const { return defaultFamily_; }

private:
    friend class DocumentFonts;

    // The font in `bytes`, or null when there is none. Pages that bring the same file
    // share it, also a page with the one it was reloaded from.
    std::shared_ptr<const FontFile> openFont(std::string_view bytes);
    // The fonts of the process, and before them `webFonts`.
    sk_sp<skia::textlayout::FontCollection> collectionWith(sk_sp<SkFontMgr> webFonts);

    // mutex_ held by the caller.
    sk_sp<skia::textlayout::FontCollection> makeCollection(sk_sp<SkFontMgr> webFonts);
    void readDirectories();

    std::mutex mutex_;
    sk_sp<skia::textlayout::FontCollection> collection_;
    sk_sp<SkUnicode> unicode_;
    const std::string defaultFamily_ = "Segoe UI";
    std::vector<std::string> directories_;
    size_t directoriesRead_ = 0;
    sk_sp<FaceList> directoryFonts_;
    sk_sp<SkFontMgr> systemFonts_;
    std::vector<std::shared_ptr<const FontFile>> openFonts_;
    bool testMode_ = false;
    std::atomic<uint32_t> generation_{0};
};

// The fonts of one document: those of its @font-face rules, and then the ones of the
// process. Two pages may give the same name to different fonts. Lives on the runtime
// thread.
class DocumentFonts {
public:
    explicit DocumentFonts(FontManager& manager = FontManager::instance());
    ~DocumentFonts();
    DocumentFonts(const DocumentFonts&) = delete;
    DocumentFonts& operator=(const DocumentFonts&) = delete;

    // An @font-face rule: `bytes`, a font file, is what `family` looks like in
    // this weight and style, whatever the file says about itself. Registering
    // the same three again replaces the font.
    void registerFontFace(const std::string& family, int weight, bool italic, std::string_view bytes);

    sk_sp<skia::textlayout::FontCollection> fontCollection();
    // Changes whenever the fonts do, so what was shaped before can be thrown away.
    uint32_t generation() const { return manager_.generation() + registered_; }

private:
    FontManager& manager_;
    sk_sp<FaceList> faces_; // null until there is a rule: most pages share one collection
    sk_sp<skia::textlayout::FontCollection> collection_;
    uint32_t collectionGeneration_ = 0; // of the fonts of the process in it
    uint32_t registered_ = 0;
};

} // namespace xgu::text
