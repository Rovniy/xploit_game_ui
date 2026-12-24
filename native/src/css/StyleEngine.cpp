#include "css/StyleEngine.h"

#include "core/AssetLoader.h"
#include "core/DataUrl.h"
#include "core/Log.h"
#include "css/UserAgentCss.h"
#include "dom/Element.h"
#include "text/FontManager.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

namespace xgu::css {
namespace {

// A url() in a style sheet from a file is relative to that file, as in a
// browser, and not to the page: it becomes the file: URL of the place it names,
// which the computed value shows too. One that is no path (data:, unity:, #id,
// another scheme) stays as it is, and so does one from the root.
std::string urlOfSheet(const IAssetLoader& loader, const std::string& sheetPath, std::string_view url) {
    size_t begin = 0;
    size_t end = url.size();
    while (begin < end && (url[begin] == ' ' || url[begin] == '\t' || url[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (url[end - 1] == ' ' || url[end - 1] == '\t' || url[end - 1] == '\n')) {
        --end;
    }
    const std::string_view reference = url.substr(begin, end - begin);
    const auto isSchemeChar = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '-' ||
               c == '.';
    };
    size_t schemeEnd = 0;
    while (schemeEnd < reference.size() && isSchemeChar(reference[schemeEnd])) {
        ++schemeEnd;
    }
    const bool scheme = schemeEnd > 0 && schemeEnd < reference.size() && reference[schemeEnd] == ':' &&
                        ((reference[0] >= 'a' && reference[0] <= 'z') || (reference[0] >= 'A' && reference[0] <= 'Z'));
    if (reference.empty() || reference.front() == '#' || reference.front() == '/' || reference.front() == '\\' ||
        scheme) {
        return std::string(url);
    }
    const size_t suffixAt = reference.find_first_of("?#");
    const std::string_view suffix = suffixAt == std::string_view::npos ? std::string_view() : reference.substr(suffixAt);
    if (const std::optional<std::string> path = loader.resolve(sheetPath, reference)) {
        return FileAssetLoader::toFileUrl(*path) + std::string(suffix);
    }
    // Out of the UI root: written from the root it is refused as such, with
    // the place it went to in the message.
    const size_t slash = sheetPath.rfind('/');
    const std::string directory = slash == std::string::npos ? std::string() : sheetPath.substr(0, slash + 1);
    return FileAssetLoader::toFileUrl(directory) + std::string(reference);
}

} // namespace

std::string_view userAgentStyleSheet() {
    return {reinterpret_cast<const char*>(embedded::k_userAgent), embedded::k_userAgentSize};
}

StyleEngine::StyleEngine(dom::Document& document) : document_(document) {
    userAgentSheet_ = parseStyleSheet(userAgentStyleSheet(), Origin::UserAgent);
    document_.setMutationSink(this);
}

StyleEngine::~StyleEngine() {
    if (document_.mutationSink() == this) {
        document_.setMutationSink(nullptr);
    }
}

void StyleEngine::addStyleSheet(std::string_view css, Origin origin) {
    addedSheets_.push_back(parseSheet(css, origin, {}));
    loadFontFaces(addedSheets_.back());
    sheetsChanged();
}

void StyleEngine::clearAuthorStyleSheets() {
    documentSheets_.clear();
    addedSheets_.clear();
    warnings_.clear();
    sheetsChanged();
}

StyleSheet StyleEngine::parseSheet(std::string_view css, Origin origin, std::string_view source) {
    StyleSheet sheet = parseStyleSheet(css, origin, 0, source);
    for (const std::string& warning : sheet.warnings) {
        warn(warning);
    }
    return sheet;
}

void StyleEngine::warn(const std::string& message) {
    if (warnings_.size() < 64) {
        warnings_.push_back(message);
    }
    XGU_LOG_WARNING("css: %s", message.c_str());
}

void StyleEngine::sheetsChanged() {
    indexDirty_ = true;
    forceFullRecalc_ = true;
    reportedVariables_.clear();
    substituted_.clear();
    mediaResults_.clear();

    orderLayers();
    std::vector<std::pair<uint32_t, KeyframesRule>> found;
    for (const std::vector<StyleSheet>* sheets : {&documentSheets_, &addedSheets_}) {
        for (const StyleSheet& sheet : *sheets) {
            if (!mediaMatches(sheet.media)) {
                continue;
            }
            for (const KeyframesRule& rule : sheet.keyframes) {
                if (mediaMatches(rule.media)) {
                    found.emplace_back(layerOrderOf(sheet, rule.layer), rule);
                }
            }
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<KeyframesRule> keyframes;
    for (auto& [order, rule] : found) {
        keyframes.push_back(std::move(rule));
    }
    animator_.setKeyframes(std::move(keyframes));
}

uint32_t StyleEngine::layerOrderOf(const StyleSheet& sheet, uint32_t layer) {
    return layer == CascadeLayer::kNone ? kUnlayered : sheet.layers[layer].order;
}

void StyleEngine::orderLayers() {
    // All layers as a tree, in the order they are first named: a layer comes after
    // the one it is in. The first stands for what is in no layer.
    struct Node {
        std::string_view name;
        uint32_t outer = 0;
        std::vector<uint32_t> inner;
        uint32_t size = 1; // with all that is in it
        uint32_t next = 1; // the order of the next one inside it
    };
    std::vector<Node> tree(1);
    std::vector<std::pair<CascadeLayer*, uint32_t>> places;
    for (std::vector<StyleSheet>* sheets : {&documentSheets_, &addedSheets_}) {
        for (StyleSheet& sheet : *sheets) {
            if (sheet.layers.empty() || !mediaMatches(sheet.media)) {
                continue;
            }
            std::vector<uint32_t> nodes(sheet.layers.size(), 0);
            for (size_t i = 0; i < sheet.layers.size(); ++i) {
                CascadeLayer& layer = sheet.layers[i];
                if (!mediaMatches(layer.media)) {
                    continue; // nor does what is in it: that has the same @media around it
                }
                const uint32_t outer = layer.outer == CascadeLayer::kNone ? 0 : nodes[layer.outer];
                const std::vector<uint32_t>& inner = tree[outer].inner;
                const auto known = std::find_if(inner.begin(), inner.end(), [&](uint32_t node) {
                    return !layer.name.empty() && tree[node].name == layer.name;
                });
                if (known != inner.end()) {
                    nodes[i] = *known;
                } else {
                    nodes[i] = static_cast<uint32_t>(tree.size());
                    tree[outer].inner.push_back(nodes[i]);
                    tree.push_back(Node{layer.name, outer, {}});
                }
                places.emplace_back(&layer, nodes[i]);
            }
        }
    }
    // The rules right in a layer win over those in the layers inside it, so it comes
    // after all of these.
    for (size_t i = tree.size() - 1; i > 0; --i) {
        tree[tree[i].outer].size += tree[i].size;
    }
    for (size_t i = 1; i < tree.size(); ++i) {
        uint32_t& next = tree[tree[i].outer].next;
        tree[i].next = next;
        next += tree[i].size;
    }
    for (const auto& [layer, node] : places) {
        // `next` has moved past what is inside by now, and that is its own place.
        layer->order = tree[node].next;
    }
}

bool StyleEngine::mediaMatches(const std::shared_ptr<const MediaQueryList>& media) {
    if (!media) {
        return true;
    }
    for (const auto& [list, result] : mediaResults_) {
        if (list == media) {
            return result;
        }
    }
    const bool result = media->matches(media_);
    mediaResults_.emplace_back(media, result);
    return result;
}

void StyleEngine::reloadStyleSheets() {
    loadedFonts_.clear(); // the files may have changed since
    documentSheets_.clear();
    documentSheetKeys_.clear();
    collectDocumentSheets();
}

bool StyleEngine::sheetEnabled(const dom::Element& element) const {
    static const Atom disabledAttribute("disabled");
    return !element.hasAttribute(disabledAttribute);
}

std::shared_ptr<const MediaQueryList> StyleEngine::sheetMedia(const dom::Element& element) {
    static const Atom mediaAttribute("media");
    const std::string media = element.getAttributeOrEmpty(mediaAttribute);
    if (media.find_first_not_of(" \t\r\n\f") == std::string::npos) {
        return nullptr;
    }
    std::vector<std::string> problems;
    std::shared_ptr<const MediaQueryList> list = MediaQueryList::parse(media, &problems);
    if (!problems.empty() && reportedMedia_.insert(media).second) {
        for (const std::string& problem : problems) {
            warn("media=\"" + media + "\": " + problem);
        }
    }
    return list;
}

void StyleEngine::collectDocumentSheets() {
    static const Atom relAttribute("rel");
    static const Atom hrefAttribute("href");

    documentSheetsDirty_ = false;
    std::vector<StyleSheet> oldSheets = std::exchange(documentSheets_, {});
    std::vector<std::string> oldKeys = std::exchange(documentSheetKeys_, {});
    warnings_.clear();
    const auto keep = [&](const std::string& key) {
        const auto found = std::find(oldKeys.begin(), oldKeys.end(), key);
        if (found == oldKeys.end()) {
            return false;
        }
        found->clear(); // once: the page may hold the same text twice
        documentSheets_.push_back(std::move(oldSheets[static_cast<size_t>(found - oldKeys.begin())]));
        const std::vector<std::string>& known = documentSheets_.back().warnings;
        warnings_.insert(warnings_.end(), known.begin(), known.end());
        return true;
    };
    // `file` is the path of a sheet from a file, whose URLs are relative to it.
    const auto add = [&](std::string_view css, std::string_view source, const std::string* file) {
        documentSheets_.push_back(parseSheet(css, Origin::Author, source));
        if (const IAssetLoader* loader = document_.assetLoader(); file && loader) {
            rewriteUrls(documentSheets_.back(),
                        [&](std::string_view url) { return urlOfSheet(*loader, *file, url); });
        }
        loadFontFaces(documentSheets_.back());
    };
    const auto load = [&](const std::string& href) {
        if (isDataUrl(href)) {
            std::optional<DataUrl> data = parseDataUrl(href);
            if (!data) {
                XGU_LOG_ERROR("css: <link href=\"%s\"> is not a valid data: URL", describeDataUrl(href).c_str());
                return false;
            }
            add(data->bytes, "data:", nullptr);
            return true;
        }
        const IAssetLoader* loader = document_.assetLoader();
        if (!loader) {
            XGU_LOG_ERROR("css: <link href=\"%s\"> needs a UI root", href.c_str());
            return false;
        }
        const std::optional<std::string> resolved = loader->resolve(document_.url(), href);
        if (!resolved) {
            XGU_LOG_ERROR("css: <link href=\"%s\"> was rejected", href.c_str());
            return false;
        }
        const std::optional<std::string> contents = loader->read(*resolved);
        if (!contents) {
            XGU_LOG_ERROR("css: cannot read stylesheet \"%s\"", resolved->c_str());
            return false;
        }
        add(*contents, *resolved, &*resolved);
        return true;
    };
    int styleCount = 0;

    for (dom::Node* node = &document_; node; node = dom::nextInTreeOrder(node, &document_)) {
        if (!node->isElement()) {
            continue;
        }
        const auto& element = static_cast<const dom::Element&>(*node);
        std::string key;
        if (element.knownTag() == html::HtmlTag::Style) {
            ++styleCount;
            if (!sheetEnabled(element)) {
                continue;
            }
            std::string text = element.textContent();
            key = "<style>" + text;
            if (!keep(key)) {
                add(text, styleCount == 1 ? "<style>" : "<style #" + std::to_string(styleCount) + ">", nullptr);
            }
            documentSheets_.back().media = sheetMedia(element);
        } else if (element.knownTag() == html::HtmlTag::Link &&
                   Atom(element.getAttributeOrEmpty(relAttribute)).equalsIgnoringCase("stylesheet")) {
            const std::string href = element.getAttributeOrEmpty(hrefAttribute);
            if (href.empty() || !sheetEnabled(element)) {
                continue;
            }
            key = "<link>" + href;
            if (!keep(key) && !load(href)) {
                documentSheets_.emplace_back(); // an empty one, so that the error is logged once
            }
            documentSheets_.back().media = sheetMedia(element);
        } else {
            continue;
        }
        documentSheetKeys_.push_back(std::move(key));
    }
    if (warnings_.size() > 64) {
        warnings_.resize(64);
    }
    sheetsChanged();
}

void StyleEngine::loadFontFaces(const StyleSheet& sheet) {
    const IAssetLoader* loader = document_.assetLoader();
    bool added = false;
    for (const FontFaceRule& face : sheet.fontFaces) {
        bool loaded = false;
        for (const std::string& source : face.sources) {
            const bool data = isDataUrl(source);
            std::optional<std::string> path;
            if (data) {
                // A data: URL may be long: its hash and length stand for it.
                path = "data:" + std::to_string(std::hash<std::string_view>{}(source)) + ':' +
                       std::to_string(source.size());
            } else if (loader) {
                path = loader->resolve(document_.url(), source);
            }
            if (!path) {
                continue;
            }
            const std::string key = face.family + '|' + std::to_string(face.weight) +
                                    (face.italic ? "|italic|" : "|normal|") + *path;
            if (loadedFonts_.count(key) != 0) {
                loaded = true;
                break;
            }
            std::optional<std::string> bytes;
            if (!data) {
                bytes = loader->read(*path);
            } else if (std::optional<DataUrl> url = parseDataUrl(source)) {
                bytes = std::move(url->bytes);
            }
            if (!bytes) {
                continue;
            }
            document_.fonts().registerFontFace(face.family, face.weight, face.italic, *bytes);
            loadedFonts_.insert(key);
            loaded = added = true;
            break;
        }
        if (!loaded) {
            XGU_LOG_ERROR("css: @font-face \"%s\": none of its files can be read", face.family.c_str());
        }
    }
    // Text that is already shaped used a fallback for the new family.
    if (dom::Element* root = document_.documentElement(); added && root && root->computedStyle()) {
        dom::forEachElement(*root, [](dom::Element& element) {
            element.markDirty(dom::kDirtyText);
            for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
                if (dom::Element* pseudo = element.shownPseudoElement(which)) {
                    pseudo->markDirty(dom::kDirtyText);
                }
            }
        });
    }
}

void StyleEngine::rebuildIndex() {
    index_.clear();
    uint32_t order = 0;
    const auto add = [&](StyleSheet& sheet) {
        const bool sheetMatches = mediaMatches(sheet.media);
        // The rules of one @media share their list.
        const MediaQueryList* last = nullptr;
        bool lastMatches = true;
        for (StyleRule& rule : sheet.rules) {
            rule.order = order++;
            rule.layerOrder = rule.origin == Origin::UserAgent ? 0 : layerOrderOf(sheet, rule.layer);
            if (rule.media.get() != last) {
                last = rule.media.get();
                lastMatches = mediaMatches(rule.media);
            }
            if (sheetMatches && (!last || lastMatches)) {
                index_.add(rule);
            }
        }
    };
    add(userAgentSheet_);
    for (StyleSheet& sheet : documentSheets_) {
        add(sheet);
    }
    for (StyleSheet& sheet : addedSheets_) {
        add(sheet);
    }
    indexDirty_ = false;
}

void StyleEngine::styleTextChanged(const dom::Node& node) {
    const dom::Node* owner = node.isElement() ? &node : node.parentNode();
    if (owner && owner->isConnected() && owner->isElement() &&
        static_cast<const dom::Element*>(owner)->knownTag() == html::HtmlTag::Style) {
        documentSheetsChanged();
    }
}

void StyleEngine::documentSheetsChanged() {
    documentSheetsDirty_ = true;
    // Nothing else may be dirty, and then no frame would come to notice this.
    if (dom::Element* root = document_.documentElement()) {
        root->markDirty(dom::kDirtyStyleSelf);
    }
}

void StyleEngine::invalidateAll() { forceFullRecalc_ = true; }

void StyleEngine::restyleFrom(dom::Element* first, uint8_t count, bool below) {
    if (count == StyleReach::kAll) {
        restyleSide(first, true, below);
        return;
    }
    dom::Element* element = first;
    for (unsigned left = count; element && left > 0; --left) {
        element->markDirty(below ? dom::kDirtyStyleSubtree : dom::kDirtyStyleSelf);
        element = element->nextElementSibling();
    }
}

void StyleEngine::restyleSide(dom::Element* from, bool after, bool below) {
    if (!from) {
        return;
    }
    MarkedSide& marked = after ? markedAfter_ : markedBefore_;
    const dom::Element* known = marked.from.get();
    if (known && (known->parentNode() != from->parentNode() || (below && !marked.below))) {
        known = nullptr;
    }
    if (known && (after ? known->indexInParent() <= from->indexInParent()
                        : known->indexInParent() >= from->indexInParent())) {
        return;
    }
    for (dom::Element* element = from; element && element != known;
         element = after ? element->nextElementSibling() : element->previousElementSibling()) {
        element->markDirty(below ? dom::kDirtyStyleSubtree : dom::kDirtyStyleSelf);
    }
    marked = MarkedSide{RefPtr<dom::Element>(from), below};
}

void StyleEngine::restyle(dom::Element& element, const StyleReach& reach) {
    if (reach.self || reach.below) {
        element.markDirty(reach.below ? dom::kDirtyStyleSubtree : dom::kDirtyStyleSelf);
    }
    if (reach.siblings != 0) {
        restyleFrom(element.nextElementSibling(), reach.siblings, reach.belowSiblings);
    }
}

void StyleEngine::placesChanged(const dom::Element& moved, dom::Element* previous, dom::Element* next) {
    if (next && !previous) {
        restyle(*next, index_.reachOf(Placement::First));
    }
    if (previous && !next) {
        restyle(*previous, index_.reachOf(Placement::Last));
    }
    // Of its tag, only the nearest can have become the first or the last, or have
    // stopped being it. A list that grows at its end must not restyle all of it.
    const auto nearestOfType = [&](dom::Element* from, Placement change, auto&& step) {
        const StyleReach reach = index_.reachOf(change);
        while (reach.any() && from && from->tagName() != moved.tagName()) {
            from = step(*from);
        }
        if (reach.any() && from) {
            restyle(*from, reach);
        }
    };
    nearestOfType(next, Placement::FirstOfType, [](dom::Element& element) { return element.nextElementSibling(); });
    nearestOfType(previous, Placement::LastOfType,
                  [](dom::Element& element) { return element.previousElementSibling(); });

    // Everything on one side has another number now. Where that decides about later
    // siblings too, those are on the same side, or all of them are marked.
    if (const StyleReach reach = index_.reachOf(Placement::FromStart); reach.any()) {
        restyleSide(next, true, reach.below || reach.belowSiblings);
    }
    if (const StyleReach reach = index_.reachOf(Placement::FromEnd); reach.any() && previous) {
        if (reach.siblings != 0) {
            restyleSide(previous->parentNode()->firstElementChild(), true, reach.below || reach.belowSiblings);
        } else {
            restyleSide(previous, false, reach.below);
        }
    }

    const StyleReach past = index_.reachPast(moved);
    restyleFrom(next, past.siblings, past.belowSiblings);
}

void StyleEngine::contentChanged(dom::Node& parent) {
    if (parent.isElement() && static_cast<dom::Element&>(parent).knownTag() == html::HtmlTag::Textarea) {
        // Its value, for as long as nobody typed or set another one.
        auto& textarea = static_cast<dom::Element&>(parent);
        restyle(textarea, index_.reachOf(textarea, dom::Element::kStatePlaceholder));
    }
    const StyleReach reach = index_.reachOf(Placement::Empty);
    if (!reach.any() || !parent.isElement()) {
        return;
    }
    // One change adds or takes at most one child, so with two left it was not
    // empty before either.
    int filled = 0;
    for (const dom::Node* child = parent.firstChild(); child; child = child->nextSibling()) {
        filled += child->isElement() ||
                  (child->isText() && !static_cast<const dom::CharacterData*>(child)->data().empty());
        if (filled == 2) {
            return;
        }
    }
    restyle(static_cast<dom::Element&>(parent), reach);
}

namespace {

bool holdsStyleSheet(dom::Node& subtree) {
    for (dom::Node* node = &subtree; node; node = dom::nextInTreeOrder(node, &subtree)) {
        if (node->isElement()) {
            const html::HtmlTag tag = static_cast<dom::Element*>(node)->knownTag();
            if (tag == html::HtmlTag::Style || tag == html::HtmlTag::Link) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

void StyleEngine::onNodeInserted(dom::Node& node) {
    if (node.isElement()) {
        // It may have been styled somewhere else, under other ancestors.
        node.markDirty(dom::kDirtyStyleSubtree);
    }
    if (dom::Node* parent = node.parentNode()) {
        if (node.isElement()) {
            placesChanged(static_cast<dom::Element&>(node), node.previousElementSibling(), node.nextElementSibling());
        }
        contentChanged(*parent);
        styleTextChanged(*parent);
    }
    if (node.isConnected() && holdsStyleSheet(node)) {
        documentSheetsChanged();
    }
}

void StyleEngine::onNodeRemoved(dom::Node& node, dom::Node& formerParent, dom::Node* formerNext) {
    // The whole subtree left, and the animator must not keep pointers into it.
    dom::forEachElement(node, [this](dom::Element& element) {
        animator_.forget(element);
        for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
            if (dom::Element* pseudo = element.pseudoElement(which)) {
                animator_.forget(*pseudo);
            }
        }
    });
    if (node.isElement()) {
        const auto elementOr = [](dom::Node* node, dom::Element* other) {
            return node && node->isElement() ? static_cast<dom::Element*>(node) : other;
        };
        dom::Node* formerPrevious = formerNext ? formerNext->previousSibling() : formerParent.lastChild();
        dom::Element* previous =
            elementOr(formerPrevious, formerPrevious ? formerPrevious->previousElementSibling() : nullptr);
        dom::Element* next = elementOr(formerNext, formerNext ? formerNext->nextElementSibling() : nullptr);
        // What is marked beside it stays marked without it.
        if (markedAfter_.from.get() == &node) {
            markedAfter_.from = next;
        }
        if (markedBefore_.from.get() == &node) {
            markedBefore_.from = previous;
        }
        placesChanged(static_cast<dom::Element&>(node), previous, next);
    }
    contentChanged(formerParent);
    styleTextChanged(formerParent);
    if ((formerParent.isConnected() || formerParent.isDocument()) && holdsStyleSheet(node)) {
        documentSheetsChanged();
    }
}

void StyleEngine::onTextChanged(dom::CharacterData& node) {
    styleTextChanged(node);
    if (node.isText() && node.parentNode()) {
        contentChanged(*node.parentNode());
    }
}

void StyleEngine::onAttributeChanged(dom::Element& element, const dom::AttributeChange& change) {
    static const Atom styleAttribute("style");
    static const Atom srcAttribute("src");
    static const Atom widthAttribute("width");
    static const Atom heightAttribute("height");

    if (change.name == styleAttribute) {
        element.markDirty(dom::kDirtyStyleSelf);
    }
    restyle(element, index_.reachOf(element, change));
    // A ::before or ::after that shows an attribute with attr().
    for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
        if (const dom::Element* pseudo = element.shownPseudoElement(which);
            pseudo && pseudo->computedStyle()->contentUsesAttr) {
            element.markDirty(dom::kDirtyStyleSelf);
        }
    }
    static const Atom disabledAttribute("disabled");
    static const Atom mediaAttribute("media");
    static const Atom hrefAttribute("href");
    static const Atom relAttribute("rel");
    const bool isLink = element.knownTag() == html::HtmlTag::Link;
    if ((isLink || element.knownTag() == html::HtmlTag::Style) && element.isConnected() &&
        (change.name == disabledAttribute || change.name == mediaAttribute ||
         (isLink && (change.name == hrefAttribute || change.name == relAttribute)))) {
        documentSheetsChanged();
    }
    // Attributes that change what the element shows, and not only through a rule.
    if (element.knownTag() == html::HtmlTag::Img) {
        if (change.name == widthAttribute || change.name == heightAttribute) {
            element.markDirty(dom::kDirtyStyleSelf);
        }
        if (change.name == srcAttribute || change.name == widthAttribute || change.name == heightAttribute) {
            element.markDirty(dom::kDirtyLayout | dom::kDirtyPaintSelf);
        }
    } else if (element.knownTag() == html::HtmlTag::Canvas) {
        if (change.name == widthAttribute || change.name == heightAttribute) {
            element.markDirty(dom::kDirtyLayout | dom::kDirtyPaintSelf);
        }
    } else if (element.isTextControl()) {
        element.markDirty(dom::kDirtyLayoutTree | dom::kDirtyPaintSelf);
    }
}

void StyleEngine::onStateChanged(dom::Element& element, uint8_t changed) {
    restyle(element, index_.reachOf(element, changed));
    // The caret and the selection follow the focus without any rule saying so.
    if ((changed & dom::Element::kStateFocus) && element.isTextControl()) {
        element.markDirty(dom::kDirtyPaintSelf);
    }
}

RefPtr<ComputedStyle> StyleEngine::styleOnDemand(dom::Element& element) {
    if (element.computedStyle()) {
        return element.computedStyleRef();
    }
    if (element.isPseudoElement()) {
        // One that shows nothing: getComputedStyle(element, "::before") still has an answer.
        dom::Element* host = element.pseudoHost();
        if (!host) {
            return nullptr;
        }
        const RefPtr<ComputedStyle> above = styleOnDemand(*host);
        return computeStyle(*host, above ? *above : ComputedStyle::initial(), nullptr, element.pseudoKind());
    }
    dom::Element* parent = element.parentElement();
    const RefPtr<ComputedStyle> above = parent ? styleOnDemand(*parent) : nullptr;
    return computeStyle(element, above ? *above : ComputedStyle::initial());
}

bool StyleEngine::noteStyleChange(dom::Element& element, const ComputedStyle& previous, const ComputedStyle& next) {
    const ComputedStyle::Diff difference = ComputedStyle::diff(previous, next);
    uint16_t bits = dom::kDirtyNone;
    if (difference.boxes || (difference.boxesInText && !element.layoutBox())) {
        // Whether and how the element takes part in its parent's layout
        // changed, so it is the parent's boxes that are out of date.
        if (dom::Node* parent = element.parentNode()) {
            parent->markDirty(dom::kDirtyLayoutTree);
        }
    }
    if (difference.layout) {
        bits |= dom::kDirtyLayout;
    }
    if (difference.text) {
        bits |= dom::kDirtyText;
    }
    if (difference.paint) {
        bits |= dom::kDirtyPaintSelf;
    }
    if (difference.paintSubtree) {
        bits |= dom::kDirtyPaintChildren;
    }
    if (bits != dom::kDirtyNone) {
        element.markDirty(bits);
    }
    return difference.inheritedChanged || (explicitInherit_ && difference.any());
}

void StyleEngine::recalcPseudoElements(dom::Element& element, std::optional<uint8_t> withContent, bool inherited) {
    for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
        dom::Element* pseudo = element.pseudoElement(which);
        const uint16_t dirty = pseudo ? pseudo->dirtyBits() & dom::kDirtyStyleMask : 0;
        if (pseudo) {
            pseudo->clearDirty(dom::kDirtyStyleMask);
        }
        const bool hasContent = withContent ? (*withContent & (1u << static_cast<unsigned>(which))) != 0
                                            : pseudo && pseudo->computedStyle();
        if (!hasContent) {
            hidePseudoElement(element, pseudo);
            continue;
        }
        const bool cascade = withContent || inherited || (dirty & ~dom::kDirtyStyleClock) != 0;
        if (!cascade && dirty == 0) {
            continue;
        }
        const ComputedStyle& elementStyle = *element.computedStyle();
        const auto resolve = [this, &element, &elementStyle, which](const DeclarationBlock* extra) {
            return computeStyle(element, elementStyle, extra, which);
        };
        RefPtr<ComputedStyle> computed = cascade ? resolve(nullptr) : animator_.tick(*pseudo, resolve);
        if (cascade && computed->generatesPseudoBox()) {
            computed = animator_.apply(element.ensurePseudoElement(which), std::move(computed), resolve);
        }
        pseudo = element.pseudoElement(which);
        if (!computed->generatesPseudoBox()) {
            hidePseudoElement(element, pseudo);
            continue;
        }
        if (const ComputedStyle* previous = pseudo->computedStyle()) {
            noteStyleChange(*pseudo, *previous, *computed);
        } else {
            element.markDirty(dom::kDirtyLayoutTree); // it has a box from now on
        }
        pseudo->setGeneratedText(computed->contentText);
        pseudo->setComputedStyle(std::move(computed));
    }
}

void StyleEngine::hidePseudoElement(dom::Element& element, dom::Element* pseudo) {
    if (!pseudo || !pseudo->computedStyle()) {
        return;
    }
    animator_.forget(*pseudo);
    pseudo->setComputedStyle(nullptr);
    element.markDirty(dom::kDirtyLayoutTree);
}

void StyleEngine::dropPseudoElements(dom::Element& element) {
    for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
        if (dom::Element* pseudo = element.pseudoElement(which)) {
            pseudo->clearDirty(dom::kDirtyStyleMask);
            animator_.forget(*pseudo);
            pseudo->setComputedStyle(nullptr);
        }
    }
}

void StyleEngine::dropStylesBelow(dom::Element& element) {
    dropPseudoElements(element);
    for (dom::Node* child = element.firstChild(); child; child = child->nextSibling()) {
        if (!child->isElement()) {
            continue;
        }
        auto& descendant = static_cast<dom::Element&>(*child);
        // Without a style nothing below it has one, unless an element that did was
        // moved in here, and that left its flag on the way down.
        const bool holdsStyles =
            descendant.computedStyle() || (descendant.dirtyBits() & dom::kDirtyStyleChildren) != 0;
        descendant.clearDirty(dom::kDirtyStyleMask);
        if (!holdsStyles) {
            continue;
        }
        animator_.forget(descendant);
        descendant.setComputedStyle(nullptr);
        dropStylesBelow(descendant);
    }
}

void StyleEngine::recalcSubtree(dom::Element& element, const ComputedStyle& parentStyle, Recalc recalc) {
    const uint16_t dirty = element.dirtyBits();
    const bool subtree = recalc == Recalc::Subtree || (dirty & dom::kDirtyStyleSubtree) != 0;
    const bool self = subtree || recalc == Recalc::Self || (dirty & dom::kDirtyStyleSelf) != 0 ||
                      !element.computedStyle();
    if (!self && (dirty & (dom::kDirtyStyleChildren | dom::kDirtyStyleClock)) == 0) {
        return;
    }
    element.clearDirty(dom::kDirtyStyleMask);

    Recalc forChildren = subtree ? Recalc::Subtree : Recalc::IfDirty;
    std::optional<uint8_t> withContent;
    bool inherited = false; // a value that what is below takes over is another one
    const auto resolve = [this, &element, &parentStyle](const DeclarationBlock* extra) {
        return computeStyle(element, parentStyle, extra);
    };
    if (self) {
        RefPtr<ComputedStyle> computed = computeStyle(element, parentStyle);
        if (depth_ > kMaxDepth && !computed->isDisplayNone()) {
            computed->display = Display::None;
            if (!reportedDepth_) {
                reportedDepth_ = true;
                XGU_LOG_WARNING("css: <%s> is nested more than %u deep; elements from there on are not shown",
                                element.tagName().string().c_str(), kMaxDepth);
            }
        }
        if (computed->isDisplayNone()) {
            // Nothing that is not shown animates; showing it again starts over.
            animator_.forget(element);
        } else {
            // Transitions and animations turn the cascade's result into what is
            // actually shown this frame.
            computed = animator_.apply(element, std::move(computed), resolve);
        }
        withContent = pseudoContent_;
        if (const ComputedStyle* previous = element.computedStyle()) {
            inherited = noteStyleChange(element, *previous, *computed);
        }
        element.setComputedStyle(std::move(computed));
    } else if (dirty & dom::kDirtyStyleClock) {
        RefPtr<ComputedStyle> computed = animator_.tick(element, resolve);
        inherited = noteStyleChange(element, *element.computedStyle(), *computed);
        element.setComputedStyle(std::move(computed));
    }
    if (inherited && forChildren == Recalc::IfDirty) {
        forChildren = Recalc::Self;
    }

    // The children of an element that is not displayed have no boxes, and most
    // of a game's screens are hidden most of the time: styling them is put off
    // until they are shown.
    if (element.computedStyle()->isDisplayNone()) {
        dropStylesBelow(element);
        return;
    }
    recalcPseudoElements(element, withContent, inherited);
    dom::Element* child = element.firstElementChild();
    if (!child) {
        return;
    }
    const ComputedStyle& style = *element.computedStyle();
    ++depth_;
    above_.push_back(above_.back());
    above_.back().add(element);
    for (; child; child = child->nextElementSibling()) {
        recalcSubtree(*child, style, forChildren);
    }
    above_.pop_back();
    --depth_;
}

void StyleEngine::recalcStyles(float viewportWidth, float viewportHeight, double timeSeconds,
                               float devicePixelRatio) {
    markedAfter_ = {};
    markedBefore_ = {};
    const bool clockMoved = timeSeconds != animator_.time();
    animator_.setTime(timeSeconds);
    animator_.dropEvents(); // nobody asked for the previous ones
    if (const MediaEnvironment media{viewportWidth, viewportHeight, devicePixelRatio > 0.0f ? devicePixelRatio : 1.0f};
        media != media_) {
        media_ = media;
        // Only a list whose answer changed makes other rules count.
        for (const auto& [list, result] : mediaResults_) {
            if (list->matches(media_) != result) {
                sheetsChanged();
                break;
            }
        }
    }
    if (documentSheetsDirty_) {
        collectDocumentSheets();
    }
    if (indexDirty_) {
        rebuildIndex();
    }
    matcher_ = SelectorMatcher(document_.elementStateProvider());

    dom::Element* root = document_.documentElement();
    if (!root) {
        return;
    }

    if (lengthContext_.viewportWidth != viewportWidth || lengthContext_.viewportHeight != viewportHeight) {
        // vw and vh are already pixels in a computed style (font sizes, shadows,
        // transforms), so a resize has to compute them again.
        lengthContext_.viewportWidth = viewportWidth;
        lengthContext_.viewportHeight = viewportHeight;
        forceFullRecalc_ = true;
    }

    // An element with something running gets a new style every frame, even when
    // nothing else touched it. Marking it lets the walk below go straight there.
    if (clockMoved) {
        animator_.forEachRunning([](dom::Element& element) { element.markDirty(dom::kDirtyStyleClock); });
    }

    bool force = forceFullRecalc_;
    if (force || (root->dirtyBits() & (dom::kDirtyStyleSelf | dom::kDirtyStyleSubtree)) != 0 ||
        !root->computedStyle()) {
        // rem is the root's font size, so that has to be known before anything
        // below is computed, and everything may depend on it.
        lengthContext_.fontSize = ComputedStyle::initial().fontSize;
        const float before = lengthContext_.rootFontSize;
        lengthContext_.rootFontSize = ComputedStyle::initial().fontSize;
        lengthContext_.rootFontSize = computeStyle(*root, ComputedStyle::initial())->fontSize;
        force = force || lengthContext_.rootFontSize != before;
    }

    above_.assign(1, AncestorNames());
    recalcSubtree(*root, ComputedStyle::initial(), force ? Recalc::Subtree : Recalc::IfDirty);
    above_.clear();
    document_.clearDirty(dom::kDirtyStyleMask);
    forceFullRecalc_ = false;
}

const ComputedStyle* StyleEngine::styleFor(const dom::Element& element) const { return element.computedStyle(); }

} // namespace xgu::css
