#pragma once

#include <include/core/SkRefCnt.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace skia::textlayout {
class FontCollection;
}
class SkUnicode;

namespace xgu::text {

class FaceList;

// Fonts available to the engine, in the order they are asked: the fonts the
// pages' @font-face rules brought, the font files next to each view's UI
// ("<uiRoot>/fonts"), and the system fonts. One instance per process, so every
// view sees the fonts of all of them.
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

    // An @font-face rule: `bytes`, a font file, is what `family` looks like in
    // this weight and style, whatever the file says about itself. Registering
    // the same three again replaces the font.
    void registerFontFace(const std::string& family, int weight, bool italic, std::string bytes);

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
    // mutex_ held by the caller.
    void createCollection();
    void readDirectories();

    std::mutex mutex_;
    sk_sp<skia::textlayout::FontCollection> collection_;
    sk_sp<SkUnicode> unicode_;
    const std::string defaultFamily_ = "Segoe UI";
    std::vector<std::string> directories_;
    size_t directoriesRead_ = 0;
    sk_sp<FaceList> directoryFonts_;
    sk_sp<FaceList> webFonts_;
    bool testMode_ = false;
    std::atomic<uint32_t> generation_{0};
};

} // namespace xgu::text
