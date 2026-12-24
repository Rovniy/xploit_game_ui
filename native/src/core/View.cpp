#include "core/View.h"

#include "core/DataUrl.h"
#include "core/JsonText.h"
#include "core/Log.h"
#include "css/ComputedStyle.h"
#include "css/StyleEngine.h"
#include "dom/Document.h"
#include "dom/Element.h"
#include "dom/Event.h"
#include "dom/EventTarget.h"
#include "dom/TextControl.h"
#include "html/LexborHtmlParser.h"
#include "js/v8/V8Runtime.h"
#include "input/InputRouter.h"

#include "layout/LayoutEngine.h"
#include "paint/ImageCache.h"
#include "paint/Painter.h"
#include "text/FontManager.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <utility>
#include <vector>

namespace xgu {
namespace {

JavaScriptRuntimeFactory& jsFactory() {
    static JavaScriptRuntimeFactory factory;
    return factory;
}

} // namespace

View::View(ViewDesc desc)
    : desc_(std::move(desc)), provider_(desc_.provider), width_(desc_.width), height_(desc_.height),
      dpr_(desc_.devicePixelRatio) {
    if (!desc_.uiRoot.empty()) {
        auto loader = std::make_shared<FileAssetLoader>(desc_.uiRoot);
        // Fonts shipped with the UI live next to it. Skia reads them, and not the loader,
        // and it follows every link.
        if (const std::optional<std::string> link = loader->linkOutside("fonts")) {
            XGU_LOG_ERROR("the fonts of \"fonts\" are not read: \"%s\" is a link out of the UI root %s", link->c_str(),
                          desc_.uiRoot.c_str());
        } else {
            text::FontManager::instance().addFontDirectory(desc_.uiRoot + "/fonts");
        }
        assetLoader_ = std::move(loader);
    }
}

View::~View() {
    disposeJavaScript();
    inputRouter_.reset();
    painter_.reset();
    layoutEngine_.reset();
    styleEngine_.reset();
    document_.reset();
}

std::unique_ptr<ViewSurface> View::setSurface(std::unique_ptr<ViewSurface> surface) {
    std::lock_guard lock(hostTextureMutex_);
    hostTexture_ = surface ? surface->hostTexture() : nullptr;
    hostTextureWidth_ = hostTexture_ ? surface->width : 0;
    hostTextureHeight_ = hostTexture_ ? surface->height : 0;
    return std::exchange(surface_, std::move(surface));
}

void* View::hostTexture(uint32_t* outWidth, uint32_t* outHeight) const {
    std::lock_guard lock(hostTextureMutex_);
    if (outWidth) *outWidth = hostTextureWidth_;
    if (outHeight) *outHeight = hostTextureHeight_;
    return hostTexture_;
}

void View::requestResize(uint32_t width, uint32_t height, float dpr) {
    const bool changed = width_.load(std::memory_order_acquire) != width ||
                         height_.load(std::memory_order_acquire) != height ||
                         dpr_.load(std::memory_order_acquire) != dpr;
    width_.store(width, std::memory_order_release);
    height_.store(height, std::memory_order_release);
    dpr_.store(dpr, std::memory_order_release);
    if (changed) {
        // The document has not changed, but the surface has, so the next frame
        // must be produced even though nothing is dirty. Set after the size: the
        // runtime thread clears it before it reads the size.
        invalidateFrame();
    }
}

void View::framePainted(bool ok) {
    if (ok) {
        retryAt_.store(0, std::memory_order_release);
    } else {
        const std::chrono::milliseconds delay(failedPaints_ == 0 ? 0 : 500 << std::min(failedPaints_ - 1, 5));
        retryAt_.store((std::chrono::steady_clock::now() + delay).time_since_epoch().count(),
                       std::memory_order_release);
    }
    failedPaints_ = ok ? 0 : failedPaints_ + 1;
}

bool View::takeRetry() {
    int64_t due = retryAt_.load(std::memory_order_acquire);
    return due != 0 && std::chrono::steady_clock::now().time_since_epoch().count() >= due &&
           retryAt_.compare_exchange_strong(due, 0, std::memory_order_acq_rel);
}

uint32_t View::readStatus(uint32_t clearMask) {
    // In one step: a flag that another thread sets in between must not be cleared
    // without anybody having seen it.
    return status_.fetch_and(~clearMask, std::memory_order_acq_rel);
}

void View::setJavaScriptRuntimeFactory(JavaScriptRuntimeFactory factory) { jsFactory() = std::move(factory); }

IJavaScriptRuntime* View::ensureJavaScript() {
    if (js_) {
        return js_->ready() ? js_.get() : nullptr;
    }
    if (jsFailed_) {
        return nullptr;
    }
    JavaScriptRuntimeFactory& factory = jsFactory();
    if (!factory) {
        XGU_LOG_ERROR("view \"%s\": no JavaScript runtime factory installed", desc_.name.c_str());
        jsFailed_ = true;
        jsAvailable_.store(false, std::memory_order_release);
        return nullptr;
    }
    std::unique_ptr<IJavaScriptRuntime> js = factory(*this);
    if (!js || !js->initialize()) {
        XGU_LOG_ERROR("view \"%s\": JavaScript runtime initialisation failed; the page renders without its scripts",
                      desc_.name.c_str());
        jsFailed_ = true;
        jsAvailable_.store(false, std::memory_order_release);
        return nullptr;
    }
    jsAvailable_.store(true, std::memory_order_release);
    {
        std::lock_guard lock(jsMutex_);
        js_ = std::move(js);
        if (scriptsTerminated_) {
            js_->terminate();
        }
    }
    // Every isolate starts with `document` bound to this view's document.
    if (auto* v8Runtime = dynamic_cast<js::V8Runtime*>(js_.get())) {
        v8Runtime->installDom(ensureDocument());
    }
    if (state() == ViewState::Created) {
        setState(ViewState::JsReady);
    }
    return js_.get();
}

void View::disposeJavaScript() {
    if (!js_) {
        return;
    }
    // Outside the lock: the page's last promise handlers run in here, and
    // terminateScripts has to be able to end them.
    js_->dispose();
    std::lock_guard lock(jsMutex_);
    js_.reset();
}

void View::terminateScripts() {
    std::lock_guard lock(jsMutex_);
    scriptsTerminated_ = true;
    if (js_) {
        js_->terminate();
    }
}

dom::Document& View::ensureDocument() {
    if (!document_) {
        document_ = makeRef<dom::Document>();
        document_->setAssetLoader(assetLoader_.get());
        document_->setHostTextures(&hostTextures_);
        styleEngine_ = std::make_unique<css::StyleEngine>(*document_);
        layoutEngine_ = std::make_unique<layout::LayoutEngine>(*document_);
        painter_ = std::make_unique<paint::Painter>(*document_, *layoutEngine_);
        painter_->doNotWaitForPictures();
        inputRouter_ = std::make_unique<input::InputRouter>(*document_, *layoutEngine_);
        inputRouter_->setClipboardWriter([this](std::string_view text) { writeClipboard(text); });
        document_->setElementStateProvider(inputRouter_.get());
        document_->setFocusController(inputRouter_.get());
        document_->setBoxProvider(layoutEngine_.get());
        document_->setLayoutUpdater([this] { updateStyleAndLayout(); });
    }
    return *document_;
}

bool View::updateStyleAndLayout() {
    if (!document_ || !styleEngine_ || !layoutEngine_ || !document_->documentElement()) {
        return false;
    }
    // Read once: the host may resize at any moment, and the frame has to be
    // painted for the size it was laid out for.
    const float dpr = devicePixelRatio() > 0.0f ? devicePixelRatio() : 1.0f;
    laidOut_ = Viewport{width(), height(), dpr};
    if (hostTextures_.changed()) {
        applyHostTextures();
    }
    // Layout works in CSS pixels; the painter scales to device pixels.
    const float cssWidth = static_cast<float>(laidOut_.width) / dpr;
    const float cssHeight = static_cast<float>(laidOut_.height) / dpr;

    const auto styleStart = std::chrono::steady_clock::now();
    styleEngine_->recalcStyles(cssWidth, cssHeight, frameTime_, dpr);
    // Kept for the next frame: this may be running because a script asked for a
    // size, and no listener may run in the middle of that.
    std::vector<css::AnimationEvent> ended = styleEngine_->takeAnimationEvents();
    std::move(ended.begin(), ended.end(), std::back_inserter(animationEvents_));
    const auto layoutStart = std::chrono::steady_clock::now();
    layoutEngine_->layout(cssWidth, cssHeight, dpr);
    const auto layoutEnd = std::chrono::steady_clock::now();

    pendingStyleMs_ += std::chrono::duration<double, std::milli>(layoutStart - styleStart).count();
    pendingLayoutMs_ += std::chrono::duration<double, std::milli>(layoutEnd - layoutStart).count();
    return true;
}

bool View::loadDocument(std::string_view relativePath) {
    const LogViewScope logScope(id_);
    if (!assetLoader_) {
        XGU_LOG_ERROR("view \"%s\": no UI root configured; cannot load \"%.*s\"", desc_.name.c_str(),
                      static_cast<int>(relativePath.size()), relativePath.data());
        settleLoad(LoadStatus::Failed);
        return false;
    }
    // The path is relative to the UI root, so resolve it against the root itself.
    const std::optional<std::string> resolved =
        assetLoader_->resolve({}, FileAssetLoader::toReference(relativePath));
    if (!resolved) {
        XGU_LOG_ERROR("view \"%s\": load of \"%.*s\" was rejected (outside the UI root)", desc_.name.c_str(),
                      static_cast<int>(relativePath.size()), relativePath.data());
        settleLoad(LoadStatus::Failed);
        return false;
    }
    const std::optional<std::string> html = assetLoader_->read(*resolved);
    if (!html) {
        XGU_LOG_ERROR("view \"%s\": cannot read \"%s\" under %s", desc_.name.c_str(), resolved->c_str(),
                      assetLoader_->root().c_str());
        settleLoad(LoadStatus::Failed);
        return false;
    }
    loadedPath_ = *resolved;
    loadedHtml_.clear();
    hasLoadedHtml_ = false;
    return openDocument(*html, *resolved);
}

bool View::loadHtml(std::string_view html, std::string_view baseRelative) {
    loadedPath_.clear();
    loadedHtml_ = html;
    loadedBase_ = baseRelative;
    hasLoadedHtml_ = true;
    return openDocument(loadedHtml_, loadedBase_);
}

void View::runLoad(const std::function<void(View&)>& load) {
    loadSettled_ = false;
    try {
        load(*this);
    } catch (...) {
        if (loadSettled_) {
            loadStatus_.store(static_cast<int>(LoadStatus::Failed), std::memory_order_release);
        } else {
            settleLoad(LoadStatus::Failed);
        }
        throw;
    }
}

void View::settleLoad(LoadStatus status) {
    loadSettled_ = true;
    // In this order, so the host never reads the status of the load before.
    loadStatus_.store(static_cast<int>(status), std::memory_order_release);
    if (queuedLoads_.load(std::memory_order_acquire) > 0) {
        queuedLoads_.fetch_sub(1, std::memory_order_acq_rel);
    }
}

bool View::openDocument(std::string_view html, std::string_view baseRelative) {
    const LogViewScope logScope(id_);
    setState(ViewState::Loading);
    settleLoad(LoadStatus::Current);
    resetDocument();
    restartClock();
    if (assetLoader_) {
        // An image that was missing may have been added since.
        paint::ImageCache::instance().forgetFailures(assetLoader_->root());
    }
    hostTextures_.forgetRequests();
    dom::Document& document = ensureDocument();
    document.setUrl(std::string(baseRelative));

    html::LexborHtmlParser parser;
    if (!parser.parseDocument(html, document)) {
        XGU_LOG_ERROR("view \"%s\": failed to parse \"%.*s\"", desc_.name.c_str(),
                      static_cast<int>(baseRelative.size()), baseRelative.data());
        loadStatus_.store(static_cast<int>(LoadStatus::Failed), std::memory_order_release);
        return false;
    }
    setState(ViewState::DomReady);
    XGU_LOG_DEBUG("view \"%s\": DOM ready (%.*s)", desc_.name.c_str(), static_cast<int>(baseRelative.size()),
                  baseRelative.data());

    // <style> blocks and <link rel=stylesheet> are collected before scripts run,
    // so scripts already see the styled tree.
    styleEngine_->reloadStyleSheets();
    updateStyleAndLayout();

    // Creating the runtime also binds `document`. Without one the page is static
    // and the state stays at DomReady, but it is still painted.
    const bool scripted = ensureJavaScript() != nullptr;
    if (scripted) {
        runInsertedScripts();
    }
    document.setReadyState(dom::ReadyState::Interactive);
    fireDocumentEvent(dom::eventNames::domContentLoaded(), true);
    // `load` waits for the scripts that scripts have inserted, and for theirs; not
    // for ever, should they never end.
    for (int round = 0; scripted && round < 64 && runInsertedScripts(); ++round) {
    }
    // And for the pictures: their `load` and `error` come first.
    if (scripted && js_) {
        js_->deliverImageEvents();
    }
    // Scripts may have changed the DOM, and `load` promises measurable boxes.
    updateStyleAndLayout();
    document.setReadyState(dom::ReadyState::Complete);
    fireDocumentEvent(dom::eventNames::load(), false);
    if (scripted) {
        setState(ViewState::JsReady);
        // What the host sent before the page could listen.
        pumpBridge();
    }
    return true;
}

void View::fireDocumentEvent(const Atom& type, bool bubbles) {
    RefPtr<dom::Event> event = makeRef<dom::Event>(type, dom::EventCategory::Plain, bubbles, false);
    dom::dispatchEvent(*document_, *event);
}

void View::fireAnimationEvents() {
    static const Atom transitionEnd("transitionend");
    // A listener may end up in here again, with new ones.
    const std::vector<css::AnimationEvent> events = std::exchange(animationEvents_, {});
    for (const css::AnimationEvent& ended : events) {
        // What a ::before or ::after ran goes to its element, as in a browser.
        dom::Element* target = ended.target->isPseudoElement() ? ended.target->pseudoHost() : ended.target.get();
        if (!target || !target->isConnected()) {
            continue; // removed since, perhaps by a listener before this one
        }
        RefPtr<dom::Event> event = makeRef<dom::Event>(
            ended.type,
            ended.type == transitionEnd ? dom::EventCategory::Transition : dom::EventCategory::Animation, true, false);
        event->animationName = ended.name;
        event->elapsedTime = ended.elapsedSeconds;
        if (ended.target->isPseudoElement()) {
            event->pseudoElement = ended.target->pseudoKind() == css::PseudoElement::Before ? "::before" : "::after";
        }
        dom::dispatchEvent(*target, *event);
    }
}

void View::applyHostTextures() {
    static const Atom srcAttribute("src");
    const std::unordered_set<std::string> names = hostTextures_.takeChanged();
    const auto shows = [&names](const std::string& reference) {
        const std::optional<std::string> name = HostTextureNames::nameIn(reference);
        return name && names.contains(*name);
    };
    // A style that is out of date is looked at again when it is recalculated.
    const auto repaintStyled = [&shows](dom::Element& element) {
        const css::ComputedStyle* style = element.computedStyle();
        if (!style) {
            return;
        }
        for (size_t i = 0; i < style->backgroundCount(); ++i) {
            if (const std::string& image = style->backgroundLayer(i).image; !image.empty() && shows(image)) {
                element.markDirty(dom::kDirtyPaintSelf);
            }
        }
        if (!style->mask.image.empty() && shows(style->mask.image)) {
            element.markDirty(dom::kDirtyPaintChildren);
        }
    };
    dom::forEachElement(*document_, [&](dom::Element& element) {
        if (const std::string* source = element.getAttribute(srcAttribute); source && shows(*source)) {
            element.markDirty(dom::kDirtyLayout | dom::kDirtyPaintSelf);
        }
        repaintStyled(element);
        for (const css::PseudoElement which : {css::PseudoElement::Before, css::PseudoElement::After}) {
            if (dom::Element* generated = element.shownPseudoElement(which)) {
                repaintStyled(*generated);
            }
        }
    });
}

void View::pumpBridge() {
    IJavaScriptRuntime* js = javaScript();
    if (!js || !js->ready()) {
        return; // the messages stay queued until a document is running
    }
    std::vector<BridgeMessage> messages;
    bridge_.drainToPage(messages);
    for (const BridgeMessage& message : messages) {
        js->deliverBridgeMessage(message);
    }
}

bool View::sendInput(const input::InputEvent& event) {
    if (!inputRouter_) {
        return false;
    }
    return inputRouter_->handle(event);
}

void View::navigate(input::Direction direction) {
    if (!inputRouter_ || inputRouter_->navigate(direction)) {
        return;
    }
    BridgeMessage message;
    message.kind = BridgeMessageKind::NavigateOut;
    message.name = input::directionName(direction);
    bridge().postToHost(std::move(message));
}

bool View::writeClipboard(std::string_view text) {
    BridgeMessage message;
    message.kind = BridgeMessageKind::ClipboardWrite;
    message.name = "clipboard";
    message.json = "[";
    appendJsonString(message.json, text);
    message.json += "]";
    return bridge().postToHost(std::move(message));
}

void View::advanceClock(double hostSeconds) {
    // A host clock that went backwards is a new clock (Unity starts one over with
    // every play mode), and says nothing about how much time passed.
    if (clockRunning_ && hostSeconds > lastHostTime_) {
        frameTime_ += hostSeconds - lastHostTime_;
    }
    lastHostTime_ = hostSeconds;
    clockRunning_ = true;
}

void View::publishFocus() {
    const dom::Element* element = inputRouter_ ? inputRouter_->focusedElement() : nullptr;
    const dom::TextControl* control = element ? element->textControl() : nullptr;
    textInputFocused_.store(control && control->isEditable(), std::memory_order_release);
}

bool View::updateAndPaint() {
    if (!document_ || !painter_ || (!missingPictures_.empty() && !picturesArrived())) {
        return skipFrame();
    }
    // An idle document costs nothing: no restyle, no layout, no recording and
    // no rasterising. Animations keep asking for frames on their own.
    const bool animating = (styleEngine_ && styleEngine_->hasRunningAnimations()) || !animationEvents_.empty();
    // Taken before the size is read: a resize that lands after this sets the flag
    // again, and the next frame picks the new size up.
    const bool retry = takeRetry();
    const bool invalid = frameInvalid_.exchange(false, std::memory_order_acq_rel) || retry;
    const bool unchanged = !invalid && !document_->dirty() && !animating && !hostTextures_.changed();
    // Layout is up to date when nothing has changed, so the observed sizes can be
    // compared: one that was not reported yet still needs this frame.
    if (unchanged && !(js_ && js_->resizeObservationsDue())) {
        return skipFrame();
    }
    if (!updateStyleAndLayout()) {
        if (invalid) {
            invalidateFrame();
        }
        return skipFrame();
    }
    if (!animationEvents_.empty()) {
        fireAnimationEvents();
        if (document_->dirty()) {
            updateStyleAndLayout(); // or what a listener changes shows a frame late
        }
    }
    // What has gone from the screen gives up the focus, and what moved may have left
    // the pointer over something else. Both may look different or run a listener.
    const auto refreshInput = [this] {
        if (inputRouter_->refreshFocus()) {
            updateStyleAndLayout();
        }
        if (inputRouter_->refreshHover()) {
            updateStyleAndLayout();
        }
    };
    refreshInput();
    // Last before paint, as in a browser: a callback that places what it measured
    // is laid out again and shows in this frame, not a frame later. What the
    // callbacks moved is looked at again; a size that changes with that is reported
    // in the next frame.
    if (js_ && js_->deliverResizeObservations()) {
        refreshInput();
    }
    if (document_->takeHitAreasChanged()) {
        hitMap_.rebuild(layoutEngine_->root());
    }

    const bool wholeFrame = invalid || !(laidOut_ == painted_);
    const auto paintStart = std::chrono::steady_clock::now();
    render::DisplayList frame =
        painter_->paint(static_cast<int>(laidOut_.width), static_cast<int>(laidOut_.height),
                        laidOut_.devicePixelRatio, nextFrameId(), wholeFrame);
    const std::chrono::duration<double, std::milli> paintTime = std::chrono::steady_clock::now() - paintStart;
    {
        std::lock_guard lock(statsMutex_);
        stats_.paintMs = paintTime.count();
        stats_.styleMs = std::exchange(pendingStyleMs_, 0.0);
        stats_.layoutMs = std::exchange(pendingLayoutMs_, 0.0);
    }
    // Held until then: what is decoded must not be dropped before a frame shows it.
    missingPictures_ = painter_->takeMissingPictures();
    if (!frame.valid() || !missingPictures_.empty()) {
        invalidateFrame(); // the painter may have taken note of damage nobody will see
        return skipFrame();
    }
    painted_ = laidOut_;
    if (frame.damage.isEmpty()) {
        // What changed does not show. In the mailbox no damage would mean the
        // opposite, the whole surface.
        document_->clearDirtyFlag();
        return skipFrame();
    }
    {
        const SkIRect damage = frame.damage.bounds();
        std::lock_guard lock(statsMutex_);
        ++stats_.published;
        stats_.damageX = damage.left();
        stats_.damageY = damage.top();
        stats_.damageWidth = damage.width();
        stats_.damageHeight = damage.height();
        stats_.damagePixels = static_cast<uint64_t>(frame.damage.area());
    }
    document_->clearDirtyFlag();
    mailbox_.publish(std::move(frame));
    appeared_ = true;
    if (state() == ViewState::JsReady) {
        setState(ViewState::Interactive);
    }
    return true;
}

bool View::picturesArrived() const {
    return !missingPictures_.empty() && std::all_of(missingPictures_.begin(), missingPictures_.end(),
                                                    [](const auto& picture) { return picture->done(); });
}

bool View::skipFrame() {
    std::lock_guard lock(statsMutex_);
    ++stats_.skipped;
    return false;
}

void View::resetDocument() {
    // A new document must not inherit the previous one's globals, timers, event
    // listeners or DOM, so everything that belongs to a document goes at once.
    // The bridge survives: the host registers its handlers on the view, not on
    // whatever page happens to be loaded.
    disposeJavaScript();
    jsFailed_ = false;
    hitMap_.rebuild(nullptr);
    invalidateFrame(); // the surface still shows the old document
    animationEvents_.clear();
    missingPictures_.clear();
    appeared_ = false;
    inputRouter_.reset();
    painter_.reset();
    layoutEngine_.reset();
    styleEngine_.reset();
    document_.reset();
}

bool View::reload() {
    const LogViewScope logScope(id_);
    if (loadedPath_.empty() && !hasLoadedHtml_) {
        XGU_LOG_WARNING("view \"%s\": nothing was loaded, so there is nothing to reload", desc_.name.c_str());
        settleLoad(LoadStatus::Failed);
        return false;
    }
    if (assetLoader_) {
        // The point of a reload is to see what changed on disk.
        paint::ImageCache::instance().evict(assetLoader_->root());
    }
    if (loadedPath_.empty()) {
        return openDocument(loadedHtml_, loadedBase_);
    }
    const std::string path = loadedPath_;
    return loadDocument(path);
}

namespace {

bool isJavaScript(const std::string& type) {
    const Atom name(type);
    return type.empty() || name.equalsIgnoringCase("text/javascript") ||
           name.equalsIgnoringCase("application/javascript");
}

} // namespace

bool View::runInsertedScripts() {
    if (!document_ || !js_) {
        return false;
    }
    static const Atom srcAttribute("src");
    static const Atom typeAttribute("type");
    static const Atom errorEvent("error");

    const RefPtr<dom::Document> document = document_;
    const std::vector<RefPtr<dom::Element>> elements = document->takeInsertedScripts();
    // Read first: running a script may change the others.
    struct PendingScript {
        dom::Element* element;
        std::optional<std::string> source; // none when it could not be read
        std::string origin;
        bool external = false;
    };
    std::vector<PendingScript> scripts;
    for (const RefPtr<dom::Element>& element : elements) {
        if (element->scriptStarted() || !element->isConnected()) {
            continue;
        }
        if (const std::string type = element->getAttributeOrEmpty(typeAttribute); !isJavaScript(type)) {
            if (Atom(type).equalsIgnoringCase("module")) {
                XGU_LOG_WARNING("view \"%s\": <script type=\"module\"> is not supported yet; skipped",
                                desc_.name.c_str());
            }
            continue;
        }
        const std::string* src = element->getAttribute(srcAttribute);
        if (!src) {
            if (std::string source = element->textContent(); !source.empty()) {
                element->setScriptStarted();
                scripts.push_back({element.get(), std::move(source), document->url() + " (inline)"});
            }
            continue;
        }
        element->setScriptStarted();
        PendingScript& script = scripts.emplace_back(PendingScript{element.get(), std::nullopt, *src, true});
        if (isDataUrl(*src)) {
            script.origin = document->url() + " (data: URL)";
            if (std::optional<DataUrl> data = parseDataUrl(*src)) {
                script.source = std::move(data->bytes);
            } else {
                XGU_LOG_ERROR("view \"%s\": <script src=\"%s\"> is not a valid data: URL", desc_.name.c_str(),
                              describeDataUrl(*src).c_str());
            }
            continue;
        }
        if (!assetLoader_) {
            XGU_LOG_ERROR("view \"%s\": <script src> needs a UI root", desc_.name.c_str());
            continue;
        }
        const std::optional<std::string> resolved = assetLoader_->resolve(document->url(), *src);
        if (!resolved) {
            XGU_LOG_ERROR("view \"%s\": <script src=\"%s\"> was rejected", desc_.name.c_str(), src->c_str());
            continue;
        }
        script.origin = *resolved;
        script.source = assetLoader_->read(*resolved);
        if (!script.source) {
            XGU_LOG_ERROR("view \"%s\": cannot read script \"%s\"", desc_.name.c_str(), resolved->c_str());
        }
    }

    for (const PendingScript& script : scripts) {
        if (script.source) {
            const RefPtr<dom::Element> previous(document->currentScript());
            document->setCurrentScript(script.element);
            js_->evaluate(*script.source, script.origin);
            document->setCurrentScript(previous.get());
        }
        if (script.external) {
            RefPtr<dom::Event> event = makeRef<dom::Event>(script.source ? dom::eventNames::load() : errorEvent,
                                                           dom::EventCategory::Plain, false, false);
            dom::dispatchEvent(*script.element, *event);
        }
    }
    return !elements.empty();
}

} // namespace xgu
