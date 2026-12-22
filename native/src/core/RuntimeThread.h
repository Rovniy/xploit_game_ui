#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace xgu {

// The runtime thread executes everything that touches DOM/CSS/layout/JS: tasks
// posted from the host thread and one "tick" per host frame (coalesced).
//
// In inline mode (tests, CLI) there is no thread: post() and requestTick() run
// their work immediately on the calling thread.
class RuntimeThread {
public:
    using Task = std::function<void()>;
    using TickHandler = std::function<void(double timeSeconds)>;
    using BatchHandler = std::function<void()>;
    using StallHandler = std::function<void(double seconds)>;

    // Style, layout, paint and script all recurse with the depth of the page, and
    // the default 1 MB does not hold a few hundred nested elements. Only address
    // space is reserved; the pages are committed as they are touched.
    static constexpr size_t kStackBytes = 16u * 1024u * 1024u;

    RuntimeThread() = default;
    ~RuntimeThread();

    RuntimeThread(const RuntimeThread&) = delete;
    RuntimeThread& operator=(const RuntimeThread&) = delete;

    void setTickHandler(TickHandler handler);
    // Runs on the runtime thread when the tasks and the tick that were waiting are
    // done, so work they only asked for (painting) happens once for all of them.
    // In inline mode it follows every post() and requestTick().
    void setBatchHandler(BatchHandler handler);
    // Called once, on a thread of its own, when one task or tick has been running
    // for longer than `threshold`. Inline mode has no such thread.
    void setStallHandler(StallHandler handler, std::chrono::milliseconds threshold = std::chrono::seconds(5));

    // Starts the worker thread, or configures inline mode when `inlineMode` is
    // true. False when the thread could not be created.
    bool start(bool inlineMode);
    // Drains pending tasks and joins the thread. Idempotent.
    void stop();

    bool running() const { return running_.load(std::memory_order_acquire); }
    bool inlineMode() const { return inline_; }
    // True on the runtime thread (always true in inline mode).
    bool onRuntimeThread() const;

    // Any thread. Runs `task` on the runtime thread (immediately in inline mode).
    // With a non-zero `replaceKey` the task takes the place of the newest waiting
    // one when that has the same key: of several mouse moves in a row only the
    // last matters. Nothing is ever moved past another task.
    void post(Task task, uint64_t replaceKey = 0);
    // Any thread. Requests one tick with the given time; multiple requests before
    // the tick runs are coalesced (latest time wins).
    void requestTick(double timeSeconds);

    // Runtime thread. Runs the batch handler at `time` even if nothing is posted
    // until then. Holds until the thread wakes up next, for whatever reason: the
    // batch handler asks again when it still needs it. Nothing in inline mode.
    void wakeAt(std::chrono::steady_clock::time_point time) { wakeAt_ = time; }

    // Any thread. How many tasks wait to be run.
    size_t waitingTasks() const;

private:
    struct QueuedTask {
        Task run;
        uint64_t replaceKey = 0;
    };

    void loop();
    void watchLoop();
    // Runs `work`, keeping the watchdog informed and any exception inside.
    void guarded(const std::function<void()>& work);
    void runInline(const std::function<void()>& work);

    TickHandler tickHandler_;
    BatchHandler batchHandler_;
    StallHandler stallHandler_;
    std::chrono::milliseconds stallThreshold_{5000};
    void* thread_ = nullptr; // HANDLE: std::thread cannot set the stack size
    std::thread watchdog_;
    std::mutex watchMutex_;
    std::condition_variable watchCv_;
    bool watchStop_ = false;
    // When the running task started, in steady_clock nanoseconds; 0 while idle.
    std::atomic<int64_t> busySince_{0};
    int inlineDepth_ = 0;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::optional<std::chrono::steady_clock::time_point> wakeAt_; // runtime thread only
    std::deque<QueuedTask> tasks_;
    std::atomic<bool> running_{false};
    bool stopRequested_ = false;
    bool tickRequested_ = false;
    double tickTime_ = 0.0;
    bool inline_ = false;
    std::atomic<std::thread::id> threadId_{};
};

} // namespace xgu
