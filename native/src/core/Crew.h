#pragma once

#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace xgu {

// A few threads that help another one with work that falls into parts. They sleep in
// between, and are joined when the crew goes.
class Crew {
public:
    // Fewer when the system has no thread to give: the work is done all the same.
    explicit Crew(int helpers);
    ~Crew();

    Crew(const Crew&) = delete;
    Crew& operator=(const Crew&) = delete;

    // With the one that calls run().
    int size() const { return static_cast<int>(threads_.size()) + 1; }

    // Calls `work` once for every number below `parts`, on the calling thread and on the
    // helpers, and comes back when all of it is done. Throws what a part threw, the first
    // one, after the others. One thread at a time may call this.
    void run(int parts, const std::function<void(int)>& work);

private:
    void help();
    void takeParts(std::unique_lock<std::mutex>& lock);

    std::mutex mutex_; // guards what follows but the threads
    std::condition_variable wake_;
    std::condition_variable done_;
    const std::function<void(int)>* work_ = nullptr;
    int next_ = 0;
    int parts_ = 0;
    int busy_ = 0;
    std::exception_ptr failure_;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};

} // namespace xgu
