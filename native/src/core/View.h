#pragma once

#include "core/AssetLoader.h"
#include "core/RefCounted.h"
#include "bridge/QueueBridge.h"
#include "core/interfaces/IJavaScriptRuntime.h"
#include "render/DisplayList.h"
#include "render/FrameMailbox.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace xgu::dom {
class Document;
}

namespace xgu::css {
class StyleEngine;
}

namespace xgu::layout {
class LayoutEngine;
}

namespace xgu::paint {
class Painter;
}

namespace xgu::input {
class InputRouter;
struct InputEvent;
} // namespace xgu::input

namespace xgu {

enum class TextureFormat : uint8_t { BGRA8 = 0, RGBA8 = 1 };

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

// Provider-owned per-view GPU/CPU surface state. Concrete types live in render/.
struct ViewSurface {
    virtual ~ViewSurface() = default;
    uint32_t width = 0;
    uint32_t height = 0;
    TextureFormat format = TextureFormat::BGRA8;
    // A new texture holds no content yet: the first paint must cover the whole viewport.
    bool needsFullPaint = true;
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
    ProviderKind provider() const { return provider_; }
    void setProvider(ProviderKind provider) { provider_ = provider; }

    // Requested size (main thread writes, submission thread reads).
    void requestResize(uint32_t width, uint32_t height, float dpr);
    uint32_t width() const { return width_.load(std::memory_order_acquire); }
    uint32_t height() const { return height_.load(std::memory_order_acquire); }
    float devicePixelRatio() const { return dpr_.load(std::memory_order_acquire); }

    render::FrameMailbox& mailbox() { return mailbox_; }

    // Surface is owned by the view but created/destroyed by the active provider.
    ViewSurface* surface() const { return surface_.get(); }
    std::unique_ptr<ViewSurface> takeSurface() { return std::move(surface_); }
    void setSurface(std::unique_ptr<ViewSurface> surface) { surface_ = std::move(surface); }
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

private:
    // Tears down the document, its engines and the isolate, so the next load
    // starts clean.
    void resetDocument();

public:

    // Routes one host input event into the DOM. Returns true when the document
    // changed and a repaint is due.
    bool sendInput(const input::InputEvent& event);

    // What the last frames cost, so the host and the benchmark can see where
    // the time goes without a profiler attached.
    struct FrameStats {
        uint64_t published = 0; // frames handed to the renderer
        uint64_t skipped = 0;   // ticks that produced nothing
        double styleMs = 0.0;
        double layoutMs = 0.0;
        double paintMs = 0.0;
        double rasterMs = 0.0;
        // The region the last published frame redrew, in device pixels.
        int32_t damageX = 0;
        int32_t damageY = 0;
        int32_t damageWidth = 0;
        int32_t damageHeight = 0;
    };
    const FrameStats& frameStats() const { return stats_; }
    void recordRasterMs(double milliseconds) { stats_.rasterMs = milliseconds; }

    // Recomputes styles and lays the document out for the current size.
    // Returns false when there is nothing to lay out.
    bool updateStyleAndLayout();

    // Styles, lays out and records a frame into the mailbox. Returns false when
    // there is nothing to show, which includes the case where nothing has
    // changed since the last frame.
    bool updateAndPaint();

    // Forces the next updateAndPaint to produce a frame even when the document
    // looks unchanged; a resize or a new surface needs one.
    void invalidateFrame() { frameInvalid_ = true; }

    // The host's clock for this frame; transitions and animations measure from
    // it, so it is the same time the JavaScript timers see.
    void setFrameTime(double seconds) { frameTime_ = seconds; }
    double frameTime() const { return frameTime_; }

    // Loads an HTML document relative to the UI root ("UI/Menu/index.html"):
    // reads it, parses it, exposes it to JavaScript and runs its <script> tags.
    bool loadDocument(std::string_view relativePath);
    // Same, for HTML that is already in memory; `baseRelative` anchors relative
    // references (may be empty).
    bool loadHtml(std::string_view html, std::string_view baseRelative);
    bool reload();

    // Factory used to create the JavaScript runtime lazily (installed by Runtime).
    static void setJavaScriptRuntimeFactory(JavaScriptRuntimeFactory factory);
    // Returns the runtime, creating it on first use; nullptr when unavailable.
    IJavaScriptRuntime* ensureJavaScript();
    IJavaScriptRuntime* javaScript() const { return js_.get(); }
    void disposeJavaScript();

    // Any thread. Ends whatever script is running and lets no other one start;
    // the view is about to be destroyed and must not wait for an endless loop.
    void terminateScripts();

private:
    ViewDesc desc_;
    ProviderKind provider_;
    std::atomic<uint32_t> width_;
    std::atomic<uint32_t> height_;
    std::atomic<float> dpr_;
    std::atomic<uint32_t> status_{0};
    std::atomic<int> state_{static_cast<int>(ViewState::Created)};
    std::atomic<bool> paused_{false};
    uint64_t frameCounter_ = 0;
    render::FrameMailbox mailbox_;
    std::unique_ptr<ViewSurface> surface_;
    std::mutex pixelsMutex_;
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
    uint64_t id_ = 0;
    double frameTime_ = 0.0;
    FrameStats stats_;
    bool frameInvalid_ = true;
    std::unique_ptr<IAssetLoader> assetLoader_;
    std::string loadedPath_;

    void runDocumentScripts();
};

} // namespace xgu
