#pragma once

#include "core/Log.h"
#include "core/RuntimeThread.h"
#include "core/View.h"
#include "core/ViewRegistry.h"
#include "input/InputRouter.h"
#include "render/RenderSystem.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xgu {

struct RuntimeInitDesc {
    LogCallback logCallback = nullptr;
    void* logUser = nullptr;
    std::string dataDir;
    bool singleThreaded = false; // run the runtime inline on the calling thread (tests, CLI)
    bool jit = true;             // V8 may compile scripts to machine code
};

// Process-wide singleton. Exists from first use so the Unity plugin can
// configure the graphics device before C# calls xgu_initialize.
class Runtime {
public:
    static Runtime& instance();

    bool initialize(const RuntimeInitDesc& desc);
    void shutdown();
    bool initialized() const { return initialized_; }

    ViewRegistry& views() { return views_; }
    render::RenderSystem& render() { return *render_; }
    RuntimeThread& thread() { return thread_; }

    // --- main thread ---------------------------------------------------------
    ViewId createView(ViewDesc desc);
    bool destroyView(ViewId id);
    void destroyAllViews();
    // Runs the script on the runtime thread; returns false for unknown views.
    bool executeJavaScript(ViewId id, std::string source, std::string origin);
    // Document loading, also on the runtime thread.
    bool loadDocument(ViewId id, std::string relativePath);
    bool loadHtml(ViewId id, std::string html, std::string basePath);
    bool reloadDocument(ViewId id);
    // Forces one repaint; normally tick() does this for views that changed.
    bool repaintView(ViewId id);

    // Queues one host input event for the view; handled on the runtime thread.
    bool sendInput(ViewId id, input::InputEvent event);

    // --- bridge, called from the host's main thread --------------------------
    bool sendEvent(ViewId id, std::string name, std::string json);
    bool reply(ViewId id, uint64_t callId, bool ok, std::string json);
    // Sets a key of the view's state, or removes it when there is no `json`.
    bool setState(ViewId id, std::string_view key, std::optional<std::string> json);
    // Takes the next message the page queued; false when there is none.
    bool pollMessage(ViewId id, BridgeMessage& out);
    // Focuses the element with `elementId`, or clears focus when it is empty.
    bool setFocus(ViewId id, std::string elementId);
    bool navigate(ViewId id, input::Direction direction);
    // New contents of a texture that has them in main memory: `rgba` is premultiplied,
    // bottom row first, and covers the whole texture. False for another size.
    bool setTexturePixels(const std::shared_ptr<HostTexture>& texture, const void* rgba, size_t size);

    // Advances all views by one frame (JS message loop, later timers/rAF/layout).
    void tick(double timeSeconds);

    // True while closed views still hold GPU memory that only a render event can
    // free: when the last view is gone, no PAINT event comes to do it.
    bool hasPendingGarbage() const;

    // Any thread. How many XGU_EVT_WARM_UP are left until the shaders of the usual
    // effects are compiled. The first call has the runtime thread record the frames.
    int warmUpRemaining();

private:
    Runtime();
    ~Runtime();

    // --- runtime thread ------------------------------------------------------
    void onTick(double timeSeconds);
    void disposeView(std::unique_ptr<View> view);
    // Asks for a frame of this view once the waiting tasks are done, however many
    // of them ask.
    void requestPaint(ViewId id);
    // The same for a message or an input, of which any number may come between two
    // ticks. Nobody sees more than one frame of them, so only the first is painted
    // at once and the others wait for the tick.
    void requestEarlyPaint(View& view);
    // Any thread. Makes the frames that waited for a picture.
    void onPictureDecoded();
    void paintRequested();
    // Has the runtime thread hand the page what waits in the bridge.
    void deliverMessages(View& view);

    // Takes a removed view to the runtime thread, where its isolate lives. Throws nothing.
    void scheduleDisposal(std::unique_ptr<View> view);
    // Hands one of the loads of a view to the runtime thread.
    bool queueLoad(ViewId id, std::function<void(View&)> load);

    std::atomic<bool> initialized_{false};
    std::atomic<bool> warmUpAsked_{false};
    RuntimeInitDesc desc_;
    ViewRegistry views_;
    std::unique_ptr<render::RenderSystem> render_;
    // A view that was painted between two ticks, and when.
    struct EarlyFrame {
        ViewId view = 0;
        std::chrono::steady_clock::time_point paintedAt;
        bool another = false; // the page has changed since
    };

    std::vector<ViewId> toPaint_;        // runtime thread only
    std::vector<EarlyFrame> earlyFrames_; // runtime thread only, since the last tick
    std::atomic<int> disposals_{0};
    std::atomic<bool> pictureNoted_{false}; // a task that looks at the views is queued
    RuntimeThread thread_;
};

} // namespace xgu
