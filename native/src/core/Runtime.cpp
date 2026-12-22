#include "core/Runtime.h"

#include "devtools/DevToolsHub.h"

#include "core/CppRuntime.h"
#include "core/Storage.h"
#include "core/WarmUp.h"
#include "dom/Document.h"
#include "js/v8/V8Platform.h"
#include "js/v8/V8Runtime.h"
#include "paint/ImageCache.h"
#include "render/skia/TestFrame.h"

#include <include/core/SkData.h>
#include <include/core/SkImage.h>
#include <include/core/SkImageInfo.h>

#include <algorithm>
#include <cstring>
#include <thread>
#include <utility>
#include <vector>

namespace xgu {
namespace {

// How long a frame for a message or an input waits for the next tick. Longer than
// the frame of a game that runs at 30, and still short for a player who acts while
// the host does not tick.
constexpr std::chrono::milliseconds kLongestWaitForTick{50};

// What goes wrong in one page, out of memory say, is not to cost the others their frame.
// False when it did.
template <typename Work> bool onItsOwn(const View& view, const char* what, const Work& work) {
    const LogViewScope logScope(view.id());
    try {
        work();
        return true;
    } catch (...) {
        logException(what);
        return false;
    }
}

// Posts a task that something has been noted for: a count, or a flag that says there is
// one. `undo` takes the note back when there is no memory for the task, or everybody
// would wait for it for ever.
template <typename Task, typename Undo> void postOrUndo(RuntimeThread& thread, Task&& task, const Undo& undo) {
    try {
        thread.post(std::forward<Task>(task));
    } catch (...) {
        undo();
        throw;
    }
}

} // namespace

Runtime::Runtime() : render_(std::make_unique<render::RenderSystem>(views_)) {
    thread_.setTickHandler([this](double time) { onTick(time); });
    thread_.setBatchHandler([this] { paintRequested(); });
    thread_.setStallHandler([](double seconds) {
        if (devtools::DevToolsHub::instance().waitingAtBreakpoint()) {
            return;
        }
        XGU_LOG_WARNING("the UI runtime has been busy for %.0f s with one task; every view is frozen until it ends. "
                        "Is a script looping forever?",
                        seconds);
    });
    View::setJavaScriptRuntimeFactory(&js::V8Runtime::create);
}

Runtime::~Runtime() = default;

Runtime& Runtime::instance() {
    static Runtime* runtime = new Runtime(); // intentionally leaked: outlives static destructors
    return *runtime;
}

bool Runtime::initialize(const RuntimeInitDesc& desc) {
    if (desc.logCallback) {
        Log::setCallback(desc.logCallback, desc.logUser);
    }
    // V8 keeps what it was started with, and says so when this asks for something else.
    const auto startV8 = [dataDir = desc.dataDir, jit = desc.jit] {
        js::V8Platform::instance().ensureInitialized(dataDir, jit);
    };
    if (initialized_) {
        thread_.post(startV8);
        return true;
    }
    if (const std::string problem = cppRuntimeProblem(); !problem.empty()) {
        XGU_LOG_ERROR("%s", problem.c_str());
        return false;
    }
    desc_ = desc;
    render::registerImageCodecs();
    if (!thread_.start(desc.singleThreaded)) {
        return false;
    }
    if (!desc.singleThreaded) {
        paint::ImageCache::instance().startThreads([this] { onPictureDecoded(); });
        // As many as decode pictures: the game wants its cores too.
        render_->setRasterThreads(static_cast<int>(std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u)));
    }
    // DevTools messages go to the runtime thread; the single-threaded runtime
    // picks them up in tick() instead, never on the server's own thread.
    if (desc.singleThreaded) {
        devtools::DevToolsHub::instance().configure(nullptr);
    } else {
        devtools::DevToolsHub::instance().configure([this](std::function<void()> task) { thread_.post(std::move(task)); });
    }
    // Initialise V8 eagerly on the runtime thread so failures show up at start-up.
    thread_.post(startV8);
    initialized_ = true;
    XGU_LOG_INFO("xploit_game_ui %s initialized (%s)", XGU_VERSION_STRING,
                 desc.singleThreaded ? "single-threaded" : "runtime thread");
    return true;
}

void Runtime::shutdown() {
    if (!initialized_) {
        return;
    }
    // First, so a script stopped at a breakpoint lets the runtime thread go.
    devtools::DevToolsHub::instance().shutdown();
    destroyAllViews();
    render_->textures().removeAll();
    paint::ImageCache::instance().stopThreads(); // before the thread they report to
    thread_.stop(); // drains the posted view disposals
    render_->setRasterThreads(1); // ends the others
    // What the last scripts set.
    LocalStorage::instance().flush();
    initialized_ = false;
    XGU_LOG_INFO("xploit_game_ui shut down");
}

ViewId Runtime::createView(ViewDesc desc) {
    const ViewId id = render_->addView(std::make_unique<View>(std::move(desc)));
    XGU_LOG_DEBUG("view %llu created (slot %u, generation %u)", static_cast<unsigned long long>(id),
                  ViewRegistry::indexOf(id), ViewRegistry::generationOf(id));
    return id;
}

void Runtime::disposeView(std::unique_ptr<View> view) {
    if (!view) {
        return;
    }
    onItsOwn(*view, "closing a page", [&view] {
        view->setState(ViewState::Destroyed);
        view->disposeJavaScript();
        LocalStorage::instance().forget(view->id());
        devtools::DevToolsHub::instance().forgetTarget(view->id());
    });
    render_->destroyView(std::move(view)); // in any case: the render thread may be painting it
}

bool Runtime::destroyView(ViewId id) {
    std::unique_ptr<View> view = views_.remove(id);
    if (!view) {
        return false;
    }
    scheduleDisposal(std::move(view));
    return true;
}

void Runtime::destroyAllViews() {
    for (auto& view : views_.removeAll()) {
        scheduleDisposal(std::move(view));
    }
    // The game may be on its way out: Unity leaves Play Mode, or quits.
    LocalStorage::instance().flush();
}

void Runtime::scheduleDisposal(std::unique_ptr<View> view) {
    if (!thread_.onRuntimeThread()) {
        // Nobody is waiting for what the page is doing any more, and it may be
        // stuck: in an endless loop, or at a breakpoint.
        view->terminateScripts();
        devtools::DevToolsHub::instance().abandonPause(view->id());
    }
    disposals_.fetch_add(1, std::memory_order_acq_rel);
    const auto done = [this] { disposals_.fetch_sub(1, std::memory_order_acq_rel); };
    // The JS isolate lives on the runtime thread; dispose it there. The view is
    // already unreachable from the registry, so no new work can target it.
    View* raw = view.release();
    onItsOwn(*raw, "a closed view is never freed", [&] { // which is better than on this thread
        postOrUndo(
            thread_,
            [this, raw, done] {
                onItsOwn(*raw, "closing a view", [&] { disposeView(std::unique_ptr<View>(raw)); });
                done();
            },
            done);
    });
}

bool Runtime::hasPendingGarbage() const {
    return disposals_.load(std::memory_order_acquire) > 0 || render_->hasGarbage();
}

int Runtime::warmUpRemaining() {
    if (!initialized_ || render_->activeProvider() != ProviderKind::D3D12External) {
        return 0;
    }
    if (!warmUpAsked_.exchange(true)) {
        render_->expectWarmUpFrames(warmUpFrameCount());
        // The frames stay for the next device: after a reset it starts over.
        postOrUndo(
            thread_,
            [this] {
                std::vector<render::DisplayList> frames;
                try {
                    frames = recordWarmUpFrames();
                } catch (...) {
                    logException("preparing the warm-up"); // without them, or the host would wait for ever
                }
                render_->setWarmUpFrames(std::move(frames));
            },
            [this] { warmUpAsked_ = false; });
    }
    return render_->warmUpRemaining();
}

void Runtime::requestPaint(ViewId id) {
    if (std::find(toPaint_.begin(), toPaint_.end(), id) == toPaint_.end()) {
        toPaint_.push_back(id);
    }
}

void Runtime::requestEarlyPaint(View& view) {
    if (thread_.inlineMode()) {
        requestPaint(view.id()); // nothing would wake up for a frame that waits
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto known = std::find_if(earlyFrames_.begin(), earlyFrames_.end(),
                                    [&view](const EarlyFrame& frame) { return frame.view == view.id(); });
    if (known == earlyFrames_.end()) {
        earlyFrames_.push_back({view.id(), now});
    } else if (now - known->paintedAt < kLongestWaitForTick) {
        known->another = true;
        view.publishFocus(); // which the host may ask for before that frame
        return;
    } else {
        known->paintedAt = now;
    }
    requestPaint(view.id());
}

void Runtime::onPictureDecoded() {
    if (pictureNoted_.exchange(true)) {
        return;
    }
    postOrUndo(
        thread_,
        [this] {
            pictureNoted_ = false;
            views_.forEach([this](ViewId id, const View& view) {
                if (view.picturesArrived()) {
                    requestPaint(id);
                }
            });
        },
        [this] { pictureNoted_ = false; });
}

void Runtime::paintRequested() {
    // A host that stops ticking, or ticks slowly, still gets to see the last change.
    const auto now = std::chrono::steady_clock::now();
    for (EarlyFrame& frame : earlyFrames_) {
        if (frame.another && now - frame.paintedAt >= kLongestWaitForTick) {
            frame.paintedAt = now;
            requestPaint(frame.view);
        }
    }
    std::erase_if(earlyFrames_, [now](const EarlyFrame& frame) {
        return !frame.another && now - frame.paintedAt >= kLongestWaitForTick;
    });
    const std::vector<ViewId> ids = std::exchange(toPaint_, {});
    std::optional<std::chrono::steady_clock::time_point> next;
    for (EarlyFrame& frame : earlyFrames_) {
        if (std::find(ids.begin(), ids.end(), frame.view) != ids.end()) {
            frame.another = false;
        } else if (frame.another) {
            const auto due = frame.paintedAt + kLongestWaitForTick;
            next = next ? std::min(*next, due) : due;
        }
    }
    if (next) {
        thread_.wakeAt(*next);
    }
    for (const ViewId id : ids) {
        View* view = views_.resolve(id);
        if (!view) {
            continue;
        }
        const bool done = onItsOwn(*view, "a frame of a page", [&] {
            if (view->updateAndPaint()) {
                // The software provider rasterises right here; GPU providers wait for
                // the host's render event.
                render_->paintIfCpu(*view);
            }
            view->publishFocus();
        });
        if (!done) {
            view->invalidateFrame(); // what it was asked to paint is no longer noted anywhere
        }
    }
}

bool Runtime::executeJavaScript(ViewId id, std::string source, std::string origin) {
    if (!views_.resolve(id)) {
        return false;
    }
    thread_.post([this, id, source = std::move(source), origin = std::move(origin)] {
        // Resolved without holding the registry lock during evaluation: views are
        // only deleted by tasks on this same thread, so the pointer stays valid.
        View* view = views_.resolve(id);
        if (!view) {
            return;
        }
        if (IJavaScriptRuntime* js = view->ensureJavaScript()) {
            js->evaluate(source, origin);
        }
        view->publishFocus();
    });
    return true;
}

bool Runtime::queueLoad(ViewId id, std::function<void(View&)> load) {
    View* target = views_.resolve(id);
    if (!target) {
        return false;
    }
    target->noteLoadQueued();
    postOrUndo(
        thread_,
        [this, id, load = std::move(load)] {
            if (View* view = views_.resolve(id)) {
                view->runLoad(load);
                requestPaint(id);
            }
        },
        [target] { target->noteLoadLost(); });
    return true;
}

bool Runtime::loadDocument(ViewId id, std::string relativePath) {
    return queueLoad(id, [path = std::move(relativePath)](View& view) { view.loadDocument(path); });
}

bool Runtime::loadHtml(ViewId id, std::string html, std::string basePath) {
    return queueLoad(id, [html = std::move(html), base = std::move(basePath)](View& view) { view.loadHtml(html, base); });
}

bool Runtime::reloadDocument(ViewId id) {
    return queueLoad(id, [](View& view) { view.reload(); });
}

bool Runtime::repaintView(ViewId id) {
    if (!views_.resolve(id)) {
        return false;
    }
    thread_.post([this, id] {
        if (View* view = views_.resolve(id)) {
            view->invalidateFrame(); // asked for, so it comes even if nothing has changed
            requestPaint(id);
        }
    });
    return true;
}

bool Runtime::sendInput(ViewId id, input::InputEvent event) {
    View* target = views_.resolve(id);
    if (!target) {
        return false;
    }
    if (target->paused()) {
        return true; // nobody sees the page, so nobody can have meant it
    }
    const uint64_t replaceKey = event.type == input::InputEventType::MouseMove ? id : 0;
    thread_.post(
        [this, id, event = std::move(event)] {
            View* view = views_.resolve(id);
            // Hover, focus and the page's own listeners can all change what is on screen.
            if (view && view->sendInput(event)) {
                requestEarlyPaint(*view);
            }
        },
        replaceKey);
    return true;
}

bool Runtime::sendEvent(ViewId id, std::string name, std::string json) {
    View* view = views_.resolve(id);
    if (!view) {
        return false;
    }
    BridgeMessage message;
    message.kind = BridgeMessageKind::Send;
    message.name = std::move(name);
    message.json = std::move(json);
    if (!view->bridge().postToPage(std::move(message))) {
        return false;
    }
    deliverMessages(*view);
    return true;
}

void Runtime::deliverMessages(View& view) {
    // Not with the next tick, so that a Send lands in the same frame the host made
    // it. One task takes everything that waits, so a page that is busy does not
    // gather a task for every message.
    if (view.deliveryQueued().exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    postOrUndo(
        thread_,
        [this, id = view.id()] {
            if (View* target = views_.resolve(id)) {
                // Before the messages are taken: one that comes later has its own task.
                target->deliveryQueued().store(false, std::memory_order_release);
                target->pumpBridge();
                requestEarlyPaint(*target);
            }
        },
        [&view] { view.deliveryQueued().store(false, std::memory_order_release); });
}

bool Runtime::setState(ViewId id, std::string_view key, std::optional<std::string> json) {
    View* view = views_.resolve(id);
    if (!view) {
        return false;
    }
    // Script reads the store itself, so a Send that follows sees the new value at
    // once. The watchers hear of it in the view's next frame, once, however often
    // the host changed it in between.
    view->hostState().set(key, std::move(json));
    return true;
}

bool Runtime::reply(ViewId id, uint64_t callId, bool ok, std::string json) {
    View* view = views_.resolve(id);
    if (!view) {
        return false;
    }
    BridgeMessage message;
    message.kind = BridgeMessageKind::Reply;
    message.id = callId;
    message.ok = ok;
    message.json = std::move(json);
    if (!view->bridge().postToPage(std::move(message))) {
        return false;
    }
    deliverMessages(*view);
    return true;
}

bool Runtime::pollMessage(ViewId id, BridgeMessage& out) {
    View* view = views_.resolve(id);
    return view && view->bridge().pollFromPage(out);
}

bool Runtime::setFocus(ViewId id, std::string elementId) {
    if (!views_.resolve(id)) {
        return false;
    }
    thread_.post([this, id, elementId = std::move(elementId)] {
        View* view = views_.resolve(id);
        if (!view || !view->inputRouter() || !view->documentOrNull()) {
            return;
        }
        dom::Element* element = elementId.empty() ? nullptr : view->documentOrNull()->getElementById(elementId);
        if (view->inputRouter()->setFocusFromHost(element)) {
            requestEarlyPaint(*view);
        }
    });
    return true;
}

bool Runtime::navigate(ViewId id, input::Direction direction) {
    const View* target = views_.resolve(id);
    if (!target) {
        return false;
    }
    if (target->paused()) {
        return true; // as for input
    }
    thread_.post([this, id, direction] {
        if (View* view = views_.resolve(id)) {
            view->navigate(direction);
            requestEarlyPaint(*view);
        }
    });
    return true;
}

bool Runtime::setTexturePixels(const std::shared_ptr<HostTexture>& texture, const void* rgba, size_t size) {
    const SkImageInfo info = SkImageInfo::Make(static_cast<int>(texture->width()), static_cast<int>(texture->height()),
                                               kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    const size_t rowBytes = info.minRowBytes();
    if (size != rowBytes * texture->height()) {
        return false;
    }
    sk_sp<SkData> data = SkData::MakeUninitialized(size);
    const auto* source = static_cast<const uint8_t*>(rgba);
    auto* target = static_cast<uint8_t*>(data->writable_data());
    for (size_t row = 0; row < texture->height(); ++row) {
        std::memcpy(target + row * rowBytes, source + size - (row + 1) * rowBytes, rowBytes);
    }
    thread_.post([this, texture, info, rowBytes, data = std::move(data)] {
        sk_sp<SkImage> image = SkImages::RasterFromData(info, data, rowBytes);
        // As for images from files: pages mostly show icons smaller than they are.
        if (sk_sp<SkImage> withMipmaps = image ? image->withDefaultMipmaps() : nullptr) {
            image = std::move(withMipmaps);
        }
        texture->setPixels(std::move(image));
        std::vector<ViewId> ids;
        views_.forEach([&](ViewId id, View& view) {
            if (view.mailbox().refresh(*texture)) {
                ids.push_back(id);
            }
        });
        for (const ViewId id : ids) {
            if (View* view = views_.resolve(id)) {
                render_->paintIfCpu(*view);
            }
        }
    });
    return true;
}

void Runtime::tick(double timeSeconds) {
    if (!initialized_) {
        return;
    }
    thread_.requestTick(timeSeconds);
}

void Runtime::onTick(double timeSeconds) {
    if (devtools::DevToolsHub::instance().drainsOnTick()) {
        devtools::DevToolsHub::instance().drainAll();
    }
    std::vector<ViewId> ids;
    views_.forEach([&ids](ViewId id, View&) { ids.push_back(id); });
    for (ViewId id : ids) {
        View* view = views_.resolve(id);
        if (!view) {
            continue;
        }
        if (view->paused() || view->waitsToAppear()) {
            view->restartClock(); // the pause must not count when it ends
            continue;
        }
        view->advanceClock(timeSeconds);
        if (IJavaScriptRuntime* js = view->javaScript()) {
            onItsOwn(*view, "the scripts of a page", [&] { js->tick(view->frameTime()); });
        }
        // Repaint when the document changed since the last frame. Style and
        // layout decide that by looking at the dirty bits they were given.
        requestPaint(id);
    }
    // The views above have asked already; this is for the ones that are paused.
    for (const EarlyFrame& frame : std::exchange(earlyFrames_, {})) {
        if (frame.another) {
            requestPaint(frame.view);
        }
    }
    LocalStorage::instance().saveIfDue(timeSeconds, thread_.inlineMode() ? LocalStorage::Where::Here
                                                                         : LocalStorage::Where::OtherThread);
}

} // namespace xgu
