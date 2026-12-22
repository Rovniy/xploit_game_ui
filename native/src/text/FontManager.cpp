#include "text/FontManager.h"

#include "core/Log.h"
#include "text/PlainUnicode.h"

#include <include/core/SkData.h>
#include <include/core/SkFontMgr.h>
#include <include/core/SkStream.h>
#include <include/core/SkTypeface.h>
#include <include/ports/SkFontMgr_directory.h>
#include <include/ports/SkFontMgr_empty.h>
#include <include/ports/SkTypeface_win.h>
#include <modules/skparagraph/include/FontCollection.h>
#include <modules/skunicode/include/SkUnicode_icu.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace xgu::text {
namespace {

// The faces of one family, matched by the style they were declared with.
class FamilyFaces final : public SkFontStyleSet {
public:
    struct Face {
        SkFontStyle style;
        sk_sp<SkTypeface> typeface;
        sk_sp<SkData> source; // of an @font-face font
    };

    explicit FamilyFaces(std::string name) : name_(std::move(name)) {}

    const std::string& name() const { return name_; }
    Face* find(const SkFontStyle& style) {
        const auto it = std::find_if(faces_.begin(), faces_.end(), [&](const Face& face) { return face.style == style; });
        return it == faces_.end() ? nullptr : &*it;
    }
    void add(Face face) { faces_.push_back(std::move(face)); }

    int count() override { return static_cast<int>(faces_.size()); }
    void getStyle(int index, SkFontStyle* style, SkString* styleName) override {
        if (style) *style = faces_[static_cast<size_t>(index)].style;
        if (styleName) styleName->reset();
    }
    sk_sp<SkTypeface> createTypeface(int index) override { return faces_[static_cast<size_t>(index)].typeface; }
    sk_sp<SkTypeface> matchStyle(const SkFontStyle& pattern) override { return matchStyleCSS3(pattern); }

private:
    std::string name_;
    std::vector<Face> faces_;
};

} // namespace

// A font manager over a list of faces from several sources. skparagraph's own
// TypefaceFontProvider would do, but it goes by the weight in the font file
// instead of the one in the @font-face rule, tells "Game UI" from "game ui", and
// never offers its fonts for characters the requested family lacks.
class FaceList final : public SkFontMgr {
public:
    // With `fallback`, a character missing from the requested family is looked up
    // in every face here.
    explicit FaceList(bool fallback) : fallback_(fallback) {}

    FamilyFaces& family(const std::string& name) {
        if (FamilyFaces* known = find(name.c_str())) {
            return *known;
        }
        families_.push_back(sk_make_sp<FamilyFaces>(name));
        return *families_.back();
    }
    bool empty() const { return families_.empty(); }

protected:
    int onCountFamilies() const override { return static_cast<int>(families_.size()); }
    void onGetFamilyName(int index, SkString* name) const override {
        name->set(families_[static_cast<size_t>(index)]->name().c_str());
    }
    sk_sp<SkFontStyleSet> onCreateStyleSet(int index) const override { return families_[static_cast<size_t>(index)]; }
    sk_sp<SkFontStyleSet> onMatchFamily(const char name[]) const override { return sk_ref_sp(find(name)); }
    sk_sp<SkTypeface> onMatchFamilyStyle(const char name[], const SkFontStyle& style) const override {
        FamilyFaces* known = find(name);
        return known ? known->matchStyle(style) : nullptr;
    }
    sk_sp<SkTypeface> onMatchFamilyStyleCharacter(const char[], const SkFontStyle& style, const char*[], int,
                                                  SkUnichar character) const override {
        if (fallback_) {
            for (const sk_sp<FamilyFaces>& candidate : families_) {
                sk_sp<SkTypeface> face = candidate->matchStyle(style);
                if (face && face->unicharToGlyph(character) != 0) {
                    return face;
                }
            }
        }
        return nullptr;
    }
    sk_sp<SkTypeface> onLegacyMakeTypeface(const char name[], SkFontStyle style) const override {
        if (sk_sp<SkTypeface> face = onMatchFamilyStyle(name, style)) {
            return face;
        }
        return families_.empty() ? nullptr : families_.front()->matchStyle(style);
    }
    sk_sp<SkTypeface> onMakeFromData(sk_sp<SkData>, int) const override { return nullptr; }
    sk_sp<SkTypeface> onMakeFromStreamIndex(std::unique_ptr<SkStreamAsset>, int) const override { return nullptr; }
    sk_sp<SkTypeface> onMakeFromStreamArgs(std::unique_ptr<SkStreamAsset>, const SkFontArguments&) const override {
        return nullptr;
    }
    sk_sp<SkTypeface> onMakeFromFile(const char[], int) const override { return nullptr; }

private:
    FamilyFaces* find(const char name[]) const {
        for (const sk_sp<FamilyFaces>& candidate : families_) {
            if (name && _stricmp(candidate->name().c_str(), name) == 0) {
                return candidate.get();
            }
        }
        return nullptr;
    }

    const bool fallback_;
    std::vector<sk_sp<FamilyFaces>> families_;
};

FontManager::FontManager() = default;
FontManager::~FontManager() = default;

FontManager& FontManager::instance() {
    static FontManager* manager = new FontManager(); // outlives static destructors
    return *manager;
}

void FontManager::createCollection() {
    generation_.fetch_add(1, std::memory_order_relaxed);
    collection_ = sk_make_sp<skia::textlayout::FontCollection>();
    if (testMode_) {
        collection_->disableFontFallback();
        return;
    }
    sk_sp<SkFontMgr> systemFonts = SkFontMgr_New_DirectWrite();
    if (!systemFonts) {
        XGU_LOG_WARNING("text: DirectWrite font manager unavailable; only asset fonts will be used");
    }
    collection_->setDefaultFontManager(systemFonts, defaultFamily_.c_str());
    collection_->enableFontFallback();
}

void FontManager::readDirectories() {
    for (; directoriesRead_ < directories_.size(); ++directoriesRead_) {
        const std::string& directory = directories_[directoriesRead_];
        const sk_sp<SkFontMgr> fonts = SkFontMgr_New_Custom_Directory(directory.c_str());
        if (!fonts) {
            XGU_LOG_WARNING("text: cannot read fonts from %s", directory.c_str());
            continue;
        }
        for (int i = 0; i < fonts->countFamilies(); ++i) {
            SkString name;
            fonts->getFamilyName(i, &name);
            const sk_sp<SkFontStyleSet> styles = fonts->createStyleSet(i);
            for (int j = 0; styles && j < styles->count(); ++j) {
                SkFontStyle style;
                styles->getStyle(j, &style, nullptr);
                if (!directoryFonts_) {
                    directoryFonts_ = sk_make_sp<FaceList>(true);
                }
                FamilyFaces& family = directoryFonts_->family(name.c_str());
                if (family.find(style)) {
                    continue; // the directory that came first keeps its fonts
                }
                if (sk_sp<SkTypeface> typeface = styles->createTypeface(j)) {
                    family.add({style, std::move(typeface), nullptr});
                }
            }
        }
    }
}

void FontManager::addFontDirectory(const std::string& directory) {
    std::lock_guard lock(mutex_);
    if (!directory.empty() && std::find(directories_.begin(), directories_.end(), directory) == directories_.end()) {
        directories_.push_back(directory); // read by fontCollection(), on the thread that uses the fonts
    }
}

void FontManager::registerFontFace(const std::string& family, int weight, bool italic, std::string bytes) {
    std::lock_guard lock(mutex_);
    const SkFontStyle style(weight, SkFontStyle::kNormal_Width,
                            italic ? SkFontStyle::kItalic_Slant : SkFontStyle::kUpright_Slant);
    if (!webFonts_) {
        webFonts_ = sk_make_sp<FaceList>(false);
    }
    FamilyFaces& faces = webFonts_->family(family);
    FamilyFaces::Face* known = faces.find(style);
    if (known && known->source->size() == bytes.size() &&
        std::memcmp(known->source->data(), bytes.data(), bytes.size()) == 0) {
        return; // a reload brings the same fonts again
    }
    sk_sp<SkData> data = SkData::MakeWithCopy(bytes.data(), bytes.size());
    sk_sp<SkTypeface> typeface = SkFontMgr_New_Custom_Empty()->makeFromData(data);
    if (!typeface) {
        XGU_LOG_ERROR("text: the font for \"%s\" (weight %d%s) is damaged or not in a supported format", family.c_str(),
                      weight, italic ? ", italic" : "");
        return;
    }
    if (known) {
        known->typeface = std::move(typeface);
        known->source = std::move(data);
    } else {
        faces.add({style, std::move(typeface), std::move(data)});
    }
    if (collection_) {
        collection_->setDynamicFontManager(webFonts_);
        collection_->clearCaches(); // they remember which font a family stood for
        generation_.fetch_add(1, std::memory_order_relaxed);
    }
}

void FontManager::useTestFontsOnly(const std::string& directory) {
    std::lock_guard lock(mutex_);
    testMode_ = true;
    directories_.assign(1, directory);
    directoriesRead_ = 0;
    directoryFonts_.reset();
    collection_.reset();
}

sk_sp<skia::textlayout::FontCollection> FontManager::fontCollection() {
    std::lock_guard lock(mutex_);
    const bool created = !collection_;
    if (created) {
        createCollection();
        collection_->setDynamicFontManager(webFonts_);
    }
    if (created || directoriesRead_ < directories_.size()) {
        readDirectories();
        collection_->setAssetFontManager(directoryFonts_);
        if (testMode_) {
            collection_->setDefaultFontManager(directoryFonts_, defaultFamily_.c_str());
            collection_->setTestFontManager(directoryFonts_);
        }
        collection_->clearCaches();
        generation_.fetch_add(1, std::memory_order_relaxed);
    }
    return collection_;
}

sk_sp<SkUnicode> FontManager::unicode() {
    std::lock_guard lock(mutex_);
    if (!unicode_) {
        unicode_ = SkUnicodes::ICU::Make();
        if (!unicode_) {
            XGU_LOG_ERROR("text: SkUnicodes::ICU::Make failed; text layout will not work");
        }
        unicode_ = withPlainTextFastPath(std::move(unicode_));
    }
    return unicode_;
}

} // namespace xgu::text
