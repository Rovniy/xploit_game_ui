#pragma once

#include "core/AssetLoader.h"
#include "core/Atom.h"
#include "core/HitMap.h"
#include "core/HostTexture.h"
#include "core/RefCounted.h"
#include "core/Storage.h"
#include "core/ViewSurface.h"
#include "bridge/QueueBridge.h"
#include "bridge/StateStore.h"
#include "core/interfaces/IJavaScriptRuntime.h"
#include "render/DisplayList.h"
#include "render/FrameMailbox.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace xgu::dom {
class Document;
}

namespace xgu::css {
class StyleEngine;
struct AnimationEvent;
} // namespace xgu::css

namespace xgu::layout {
class LayoutEngine;
}

namespace xgu::paint {
class Painter;
class PendingImage;
} // namespace xgu::paint

namespace xgu::input {
class InputRouter;
struct InputEvent;
enum class Direction : uint8_t;
} // namespace xgu::input

namespace xgu {

enum class ProviderKind : uint8_t { Auto = 0, D3D12External = 1, D3D12Copy = 2, Cpu = 3, None = 4 };

// Lifecycle states mirrored to the C ABI (xgu_view_state).
enum class ViewState : int {
    Created = 0,
    Loading = 1,
    DomReady = 2,
    JsReady = 3,
    Interactive = 4,
    Paused = 5,
    Destroyed = 6,
};

// What became of the newest load the host asked for (xgu_view_load_status).
enum class LoadStatus : int {
    None = 0,    // nothing was asked for yet
    Queued = 1,  // the runtime thread has not started on it
    Current = 2, // being loaded, or loaded: the view's state is about it
    Failed = 3,  // could not be read; the previous document is still there
};

struct ViewDesc {
    uint32_t width = 0;  // device pixels
    uint32_t height = 0; // device pixels
    float devicePixelRatio = 1.0f;
    TextureFormat format = TextureFormat::BGRA8;
    ProviderKind provider = ProviderKind::Auto;
    std::string uiRoot;
    std::string name;
};

// Status flags mirrored to the C ABI (xgu_view_status_flags).
enum ViewStatusFlags : uint32_t {
    kStatusTextureReady = 1u << 0,
    kStatusTextureRecreated = 1u << 1,
    kStatusDeviceLost = 1u << 2,
    kStatusPixelsReady = 1u << 3,
};

// A view is one HTML document rendered to one texture. Rendering state is
// touched from the main and submission threads through thread-safe members;
// the JavaScript runtime (and later DOM/CSS/layout) belongs to the runtime thread.
class View {
public:
    explicit View(ViewDesc desc);
    ~View();

    // Handle the registry gave this view; zero until it is registered.
    uint64_t id() const { return id_; }
    void setId(uint64_t id) { id_ = id; }

    View(const View&) = delete;
    View& operator=(const View&) = delete;

    const ViewDesc& desc() const { return desc_; }
    ProviderKind provider() const { return provider_.load(std::memory_order_acquire); }
    // Settles Auto; the first one to ask decides. Any thread.
    void resolveProvider(ProviderKind provider) {
        ProviderKind expected = ProviderKind::Auto;
        provider_.compare_exchange_strong(expected, provider, std::memory_order_acq_rel);
    }

    // Requested size (main thread writes, submission thread reads).
    void requestResize(uint32_t width, uint32_t height, float dpr);
    uint32_t width() const { return width_.load(std::memory_order_acquire); }
    uint32_t height() const { return height_.load(std::memory_order_acquire); }
    float devicePixelRatio() const { return dpr_.load(std::memory_order_acquire); }

    render::FrameMailbox& mailbox() { return mailbox_; }
    // Textures of the host this view's page can name. They outlive the document.
    HostTextureNames& hostTextures() { return hostTextures_; }

    // Surface is owned by the view but created/destroyed by the active provider. Who
    // may do that, and when, is written at RenderSystem.
    ViewSurface* surface() const {
        std::lock_guard lock(hostTextureMutex_);
        return surface_.get();
    }
    std::unique_ptr<ViewSurface> takeSurface() { return setSurface(nullptr); }
    // Returns the surface it replaces.
    std::unique_ptr<ViewSurface> setSurface(std::unique_ptr<ViewSurface> surface);
    // The texture of the current surface, or null. Any thread: the host asks every
    // frame and must not wait for one that is being painted.
    void* hostTexture(uint32_t* outWidth, uint32_t* outHeight) const;
    // Held while the CPU provider swaps the surface or its buffers, so the host
    // can borrow pixels without waiting for a frame that is being rasterised.
    std::mutex& pixelsMutex() { return pixelsMutex_; }

    uint32_t status() const { return status_.load(std::memory_order_acquire); }
    void setStatus(uint32_t flags) { status_.fetch_or(flags, std::memory_order_acq_rel); }
    void clearStatus(uint32_t flags) { status_.fetch_and(~flags, std::memory_order_acq_rel); }
    // Returns the flags and clears the ones in `clearMask`.
    uint32_t readStatus(uint32_t clearMask);

    ViewState state() const { return static_cast<ViewState>(state_.load(std::memory_order_acquire)); }
    void setState(ViewState state) { state_.store(static_cast<int>(state), std::memory_order_release); }
    bool paused() const { return paused_.load(std::memory_order_acquire); }
    void setPaused(bool paused) { paused_.store(paused, std::memory_order_release); }

    uint64_t nextFrameId() { return ++frameCounter_; }

    // --- answers for the host's main thread, published by the runtime thread ---
    bool textInputFocused() const { return textInputFocused_.load(std::memory_order_acquire); }
    bool wantsPointerAt(float x, float y) const { return hitMap_.contains(x, y); }
    // False once creating the JavaScript runtime has failed; the page then
    // renders without its scripts.
    bool javaScriptAvailable() const { return jsAvailable_.load(std::memory_order_acquire); }

    // Main thread, before the load is handed to the runtime thread.
    void noteLoadQueued() { queuedLoads_.fetch_add(1, std::memory_order_acq_rel); }
    // Instead of the load, when it could not be handed over.
    void noteLoadLost() { settleLoad(LoadStatus::Failed); }
    LoadStatus loadStatus() const {
        return queuedLoads_.load(std::memory_order_acquire) > 0
                   ? LoadStatus::Queued
                   : static_cast<LoadStatus>(loadStatus_.load(std::memory_order_acquire));
    }

    // Any thread. Ends whatever script is running and lets no other one start;
    // the view is about to be destroyed and must not wait for an endless loop.
    void terminateScripts();

    // --- runtime thread only -------------------------------------------------
    // The document, created on first use. Never null after this call.
    dom::Document& ensureDocument();
    dom::Document* documentOrNull() const { return document_.get(); }
    IAssetLoader* assetLoader() const { return assetLoader_.get(); }

    css::StyleEngine* styleEngine() const { return styleEngine_.get(); }
    layout::LayoutEngine* layoutEngine() const { return layoutEngine_.get(); }
    input::InputRouter* inputRouter() const { return inputRouter_.get(); }

    // Messages between this view's page and the host. Outlives the document, so
    // the host can register handlers before anything is loaded.
    IBridge& bridge() { return bridge_; }
    // Hands the page everything the host queued. Runtime thread.
    void pumpBridge();
    // True while a task that will do so waits. Any thread.
    std::atomic<bool>& deliveryQueued() { return deliveryQueued_; }
    // The host's state for the page, Unity.state. Outlives the document as well.
    bridge::StateStore& hostState() { return hostState_; }
    // sessionStorage of its pages: it lasts across reloads, as in a tab of a
    // browser, and goes with the view. Runtime thread.
    StorageArea& sessionStorage() { return sessionStorage_; }

private:
    // Tears down the document, its engines and the isolate, so the next load
    // starts clean.
    void resetDocument();

public:

    // True when the pictures that the last frame lacked are there, so that it can be
    // made again.
    bool picturesArrived() const;
    // True while a frame is held back for its pictures.
    bool waitsForPictures() const { return !missingPictures_.empty(); }
    // True while the document has shown nothing yet because of them. Time stands still
    // for it, or its first animation would be half over when it appears. Not once they are
    // there: the frame that is made then may fail, and it is the tick that makes another.
    bool waitsToAppear() const { return !missingPictures_.empty() && !appeared_ && !picturesArrived(); }

    // Routes one host input event into the DOM. Returns true when the document
    // changed and a repaint is due.
    bool sendInput(const input::InputEvent& event);
    // Moves the focus one step in a direction, see InputRouter::navigate(). The host
    // hears of it when there is nothing.
    void navigate(input::Direction direction);
    // Hands text to the host for its clipboard. False when there is too much of it.
    bool writeClipboard(std::string_view text);

    // What the last frames cost, so the host and the benchmark can see where
    // the time goes without a profiler attached.
    struct FrameStats {
        uint64_t published = 0; // frames handed to the renderer
        uint64_t skipped = 0;   // ticks that produced nothing
        double styleMs = 0.0;
        double layoutMs = 0.0;
        double paintMs = 0.0;
        double rasterMs = 0.0;
        // The rectangle around everything that the last published frame redrew, in
        // device pixels, and how many pixels that were.
        int32_t damageX = 0;
        int32_t damageY = 0;
        int32_t damageWidth = 0;
        int32_t damageHeight = 0;
        uint64_t damagePixels = 0;
    };
    // Any thread.
    FrameStats frameStats() const {
        std::lock_guard lock(statsMutex_);
        return stats_;
    }
    void recordRasterMs(double milliseconds) {
        std::lock_guard lock(statsMutex_);
        stats_.rasterMs = milliseconds;
    }

    // Recomputes styles and lays the document out for the current size.
    // Returns false when there is nothing to lay out. The DOM calls it too, when
    // a script or an event needs geometry before the next frame, so it does
    // nothing else.
    bool updateStyleAndLayout();

    // Styles, lays out and records a frame into the mailbox. Returns false when
    // there is nothing new to show.
    bool updateAndPaint();

    // Forces the next updateAndPaint to produce a frame even when the document
    // looks unchanged; a resize or a new surface needs one. Any thread.
    void invalidateFrame() { frameInvalid_.store(true, std::memory_order_release); }

    // Whether a frame taken from the mailbox has reached the surface. One that has
    // not is made again, although the page stays the same: in the next frame, and
    // while it goes on failing (no memory, a size the GPU does not take) after half
    // a second, a second, two and so on up to 16, because every attempt logs an
    // error. The thread that paints.
    void framePainted(bool ok);

    // The view's own clock, in seconds: transitions, animations, timers and
    // performance.now all read it. It only moves with the host's ticks, and
    // stands still while the view is paused.
    double frameTime() const { return frameTime_; }
    void advanceClock(double hostSeconds);
    // The next tick only sets the point to measure from. A document starts this
    // way, so the time its loading took does not eat its first animation.
    void restartClock() { clockRunning_ = false; }

    // Runs one of the three below for a load that noteLoadQueued() has counted. The load
    // has failed when that ends with an exception, which goes on to the caller.
    void runLoad(const std::function<void(View&)>& load);

    // Loads an HTML document relative to the UI root ("UI/Menu/index.html"):
    // reads it, parses it, exposes it to JavaScript and runs its <script> tags.
    // False when it cannot be read; whatever was loaded before stays.
    bool loadDocument(std::string_view relativePath);
    // Same, for HTML that is already in memory; `baseRelative` anchors relative
    // references (may be empty).
    bool loadHtml(std::string_view html, std::string_view baseRelative);
    // Loads the last document again, from its file or from the same HTML.
    bool reload();

    // Runs the <script> elements that came into the document since the last call.
    // False when there were none.
    bool runInsertedScripts();

    // Refreshes textInputFocused(). Runtime thread, after anything that may have
    // moved the focus.
    void publishFocus();

    // Factory used to create the JavaScript runtime lazily (installed by Runtime).
    static void setJavaScriptRuntimeFactory(JavaScriptRuntimeFactory factory);
    // Returns the runtime, creating it on first use; nullptr when unavailable.
    IJavaScriptRuntime* ensureJavaScript();
    IJavaScriptRuntime* javaScript() const { return js_.get(); }
    void disposeJavaScript();

private:
    struct Viewport {
        uint32_t width = 0;
        uint32_t height = 0;
        float devicePixelRatio = 1.0f;
        bool operator==(const Viewport&) const = default;
    };

    bool openDocument(std::string_view html, std::string_view baseRelative);
    void fireDocumentEvent(const Atom& type, bool bubbles);
    // Tells the page which transitions and animations ended.
    void fireAnimationEvents();
    // Lays out again what shows a name that got another texture, or lost it.
    void applyHostTextures();
    // False, for updateAndPaint to return.
    bool skipFrame();
    // True once when a frame that failed is due again.
    bool takeRetry();
    // Ends the Queued phase of one load.
    void settleLoad(LoadStatus status);

    ViewDesc desc_;
    std::atomic<ProviderKind> provider_;
    std::atomic<uint32_t> width_;
    std::atomic<uint32_t> height_;
    std::atomic<float> dpr_;
    std::atomic<uint32_t> status_{0};
    std::atomic<int> state_{static_cast<int>(ViewState::Created)};
    std::atomic<bool> paused_{false};
    uint64_t frameCounter_ = 0;
    render::FrameMailbox mailbox_;
    mutable std::mutex hostTextureMutex_; // guards the four below, and only for a moment
    std::unique_ptr<ViewSurface> surface_;
    void* hostTexture_ = nullptr;
    uint32_t hostTextureWidth_ = 0;
    uint32_t hostTextureHeight_ = 0;
    std::mutex pixelsMutex_;
    HostTextureNames hostTextures_;
    // Only the runtime thread changes js_; the mutex is for terminateScripts.
    std::mutex jsMutex_;
    std::unique_ptr<IJavaScriptRuntime> js_;
    bool scriptsTerminated_ = false; // guarded by jsMutex_
    bool jsFailed_ = false;
    std::atomic<bool> jsAvailable_{true};
    RefPtr<dom::Document> document_;
    std::unique_ptr<css::StyleEngine> styleEngine_;
    std::unique_ptr<layout::LayoutEngine> layoutEngine_;
    std::unique_ptr<paint::Painter> painter_;
    std::unique_ptr<input::InputRouter> inputRouter_;
    bridge::QueueBridge bridge_;
    std::atomic<bool> deliveryQueued_{false};
    bridge::StateStore hostState_;
    StorageArea sessionStorage_;
    uint64_t id_ = 0;
    double frameTime_ = 0.0;
    double lastHostTime_ = 0.0;
    bool clockRunning_ = false;
    // What the last frame lacked. There is no other one until it is decoded.
    std::vector<std::shared_ptr<paint::PendingImage>> missingPictures_;
    bool appeared_ = false; // a frame of this document was published
    // Ended since the last frame, and not told to the page yet.
    std::vector<css::AnimationEvent> animationEvents_;
    mutable std::mutex statsMutex_;
    FrameStats stats_; // guarded by statsMutex_
    // Style and layout can run several times for one frame; their cost adds up.
    double pendingStyleMs_ = 0.0;
    double pendingLayoutMs_ = 0.0;
    std::atomic<bool> frameInvalid_{true};
    std::atomic<int64_t> retryAt_{0}; // when to make a frame that failed again, in steady_clock ticks; 0 for never
    int failedPaints_ = 0;            // in a row; the thread that paints
    Viewport laidOut_; // what the last layout was for
    Viewport painted_; // what the last painted frame was for
    HitMap hitMap_;
    std::atomic<bool> textInputFocused_{false};
    std::atomic<int> queuedLoads_{0};
    std::atomic<int> loadStatus_{static_cast<int>(LoadStatus::None)};
    std::shared_ptr<IAssetLoader> assetLoader_; // shared with the threads that decode pictures
    // What reload() loads: a file, or HTML the host handed over.
    std::string loadedPath_;
    std::string loadedHtml_;
    std::string loadedBase_;
    bool hasLoadedHtml_ = false;
    bool loadSettled_ = true; // the load that runs has ended its Queued phase
};

} // namespace xgu
