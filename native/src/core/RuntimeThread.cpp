#include "core/RuntimeThread.h"

#include "core/Log.h"

#include <algorithm>
#include <cerrno>
#include <exception>
#include <utility>

#include <process.h>
#include <windows.h>

namespace xgu {
namespace {

int64_t nowNanoseconds() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

RuntimeThread::~RuntimeThread() { stop(); }

void RuntimeThread::setTickHandler(TickHandler handler) {
    std::lock_guard lock(mutex_);
    tickHandler_ = std::move(handler);
}

void RuntimeThread::setBatchHandler(BatchHandler handler) {
    std::lock_guard lock(mutex_);
    batchHandler_ = std::move(handler);
}

void RuntimeThread::setStallHandler(StallHandler handler, std::chrono::milliseconds threshold) {
    std::lock_guard lock(watchMutex_);
    stallHandler_ = std::move(handler);
    stallThreshold_ = threshold;
}

bool RuntimeThread::start(bool inlineMode) {
    if (running()) {
        return true;
    }
    inline_ = inlineMode;
    stopRequested_ = false;
    if (inline_) {
        threadId_.store(std::thread::id{});
        running_.store(true, std::memory_order_release);
        return true;
    }
    const auto entry = [](void* self) -> unsigned {
        static_cast<RuntimeThread*>(self)->loop();
        return 0;
    };
    thread_ = reinterpret_cast<void*>(_beginthreadex(nullptr, static_cast<unsigned>(kStackBytes), entry, this,
                                                     STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
    if (!thread_) {
        XGU_LOG_ERROR("cannot create the runtime thread (errno %d)", errno);
        return false;
    }
    running_.store(true, std::memory_order_release);
    {
        std::lock_guard lock(watchMutex_);
        watchStop_ = false;
        if (stallHandler_) {
            watchdog_ = std::thread([this] { watchLoop(); });
        }
    }
    return true;
}

void RuntimeThread::stop() {
    if (!running()) {
        return;
    }
    if (inline_) {
        running_.store(false, std::memory_order_release);
        return;
    }
    {
        std::lock_guard lock(mutex_);
        stopRequested_ = true;
    }
    cv_.notify_all();
    WaitForSingleObject(thread_, INFINITE);
    CloseHandle(thread_);
    thread_ = nullptr;
    {
        std::lock_guard lock(watchMutex_);
        watchStop_ = true;
    }
    watchCv_.notify_all();
    if (watchdog_.joinable()) {
        watchdog_.join();
    }
    running_.store(false, std::memory_order_release);
}

bool RuntimeThread::onRuntimeThread() const {
    if (inline_) {
        return true;
    }
    return std::this_thread::get_id() == threadId_.load(std::memory_order_acquire);
}

void RuntimeThread::guarded(const std::function<void()>& work) {
    busySince_.store(nowNanoseconds(), std::memory_order_release);
    // Nothing here throws on purpose, but an exception that left the thread
    // function (out of memory, say) would take the whole game down.
    try {
        work();
    } catch (const std::exception& error) {
        XGU_LOG_ERROR("runtime thread: a task failed: %s", error.what());
    } catch (...) {
        XGU_LOG_ERROR("runtime thread: a task failed");
    }
    busySince_.store(0, std::memory_order_release);
}

void RuntimeThread::runInline(const std::function<void()>& work) {
    ++inlineDepth_;
    guarded(work);
    --inlineDepth_;
    if (inlineDepth_ > 0) {
        return; // posted from inside another task, whose own batch is not over
    }
    BatchHandler batch;
    {
        std::lock_guard lock(mutex_);
        batch = batchHandler_;
    }
    if (batch) {
        guarded(batch);
    }
}

void RuntimeThread::post(Task task, uint64_t replaceKey) {
    if (!task) {
        return;
    }
    if (inline_) {
        runInline(task);
        return;
    }
    {
        std::lock_guard lock(mutex_);
        if (replaceKey != 0 && !tasks_.empty() && tasks_.back().replaceKey == replaceKey) {
            tasks_.back().run = std::move(task);
            return; // the thread was already woken for the one it replaces
        }
        tasks_.push_back(QueuedTask{std::move(task), replaceKey});
    }
    cv_.notify_one();
}

void RuntimeThread::requestTick(double timeSeconds) {
    if (inline_) {
        TickHandler handler;
        {
            std::lock_guard lock(mutex_);
            handler = tickHandler_;
        }
        if (handler) {
            runInline([&handler, timeSeconds] { handler(timeSeconds); });
        }
        return;
    }
    {
        std::lock_guard lock(mutex_);
        tickRequested_ = true;
        tickTime_ = timeSeconds;
    }
    cv_.notify_one();
}

size_t RuntimeThread::waitingTasks() const {
    std::lock_guard lock(mutex_);
    return tasks_.size();
}

void RuntimeThread::loop() {
    threadId_.store(std::this_thread::get_id(), std::memory_order_release);
    SetThreadDescription(GetCurrentThread(), L"xploit_game_ui runtime");
    for (;;) {
        std::deque<QueuedTask> tasks;
        bool runTick = false;
        double tickTime = 0.0;
        TickHandler handler;
        BatchHandler batch;
        {
            std::unique_lock lock(mutex_);
            const auto due = [this] { return stopRequested_ || !tasks_.empty() || tickRequested_; };
            if (const auto time = std::exchange(wakeAt_, std::nullopt)) {
                cv_.wait_until(lock, *time, due);
            } else {
                cv_.wait(lock, due);
            }
            tasks.swap(tasks_);
            runTick = tickRequested_;
            tickRequested_ = false;
            tickTime = tickTime_;
            handler = tickHandler_;
            batch = batchHandler_;
            if (stopRequested_ && tasks.empty()) {
                break;
            }
        }
        for (const QueuedTask& task : tasks) {
            guarded(task.run);
        }
        if (runTick && handler) {
            guarded([&handler, tickTime] { handler(tickTime); });
        }
        if (batch) {
            guarded(batch);
        }
    }
    threadId_.store(std::thread::id{}, std::memory_order_release);
}

void RuntimeThread::watchLoop() {
    SetThreadDescription(GetCurrentThread(), L"xploit_game_ui watchdog");
    int64_t reported = 0;
    std::unique_lock lock(watchMutex_);
    const auto interval = std::clamp(stallThreshold_ / 4, std::chrono::milliseconds(10), std::chrono::milliseconds(1000));
    while (!watchCv_.wait_for(lock, interval, [this] { return watchStop_; })) {
        const int64_t since = busySince_.load(std::memory_order_acquire);
        if (since == 0 || since == reported) {
            continue;
        }
        const std::chrono::nanoseconds elapsed(nowNanoseconds() - since);
        if (elapsed >= stallThreshold_) {
            reported = since;
            stallHandler_(std::chrono::duration<double>(elapsed).count());
        }
    }
}

} // namespace xgu
