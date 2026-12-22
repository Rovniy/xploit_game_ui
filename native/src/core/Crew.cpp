#include "core/Crew.h"

#include "core/Log.h"

#include <system_error>
#include <utility>

namespace xgu {

Crew::Crew(int helpers) {
    try {
        for (int i = 0; i < helpers; ++i) {
            threads_.emplace_back([this] { help(); });
        }
    } catch (const std::system_error& error) {
        XGU_LOG_WARNING("only %d of %d helper threads started: %s", static_cast<int>(threads_.size()), helpers,
                        error.what());
    }
}

Crew::~Crew() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    for (std::thread& thread : threads_) {
        thread.join();
    }
}

void Crew::run(int parts, const std::function<void(int)>& work) {
    std::unique_lock lock(mutex_);
    work_ = &work;
    next_ = 0;
    parts_ = parts;
    if (parts > 1) {
        wake_.notify_all();
    }
    takeParts(lock);
    done_.wait(lock, [this] { return busy_ == 0; });
    work_ = nullptr;
    if (std::exception_ptr failure = std::exchange(failure_, nullptr)) {
        std::rethrow_exception(failure);
    }
}

void Crew::help() {
    std::unique_lock lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stopping_ || next_ < parts_; });
        if (stopping_) {
            return;
        }
        takeParts(lock);
    }
}

void Crew::takeParts(std::unique_lock<std::mutex>& lock) {
    while (next_ < parts_) {
        const int part = next_++;
        const std::function<void(int)>& work = *work_;
        ++busy_;
        lock.unlock();
        std::exception_ptr failure;
        try {
            work(part);
        } catch (...) {
            failure = std::current_exception();
        }
        lock.lock();
        if (failure && !failure_) {
            failure_ = failure;
        }
        if (--busy_ == 0) {
            done_.notify_one();
        }
    }
}

} // namespace xgu
