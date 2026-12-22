#pragma once

#include "core/RefCounted.h"

#include <cstdint>
#include <utility>

namespace xgu {

// Where an object says how much memory it holds, when that is far more than what
// the scripting layer sees of it: the wrapper of a <canvas> is a few bytes, its
// bitmap megabytes. A collector that is not told has no reason to run.
class MemoryAccount : public RefCounted {
public:
    // May run the collector, which destroys other objects of the page: the last
    // thing to do, once the caller is in order.
    virtual void adjust(int64_t bytes) = 0;
};

// What one object has on an account, taken off again when the object goes.
class MemoryCharge {
public:
    explicit MemoryCharge(RefPtr<MemoryAccount> account = nullptr) : account_(std::move(account)) {}
    MemoryCharge(const MemoryCharge&) = delete;
    MemoryCharge& operator=(const MemoryCharge&) = delete;
    ~MemoryCharge() { set(0); }

    void set(int64_t bytes) {
        const int64_t change = bytes - std::exchange(bytes_, bytes);
        if (account_ && change != 0) {
            account_->adjust(change);
        }
    }

private:
    RefPtr<MemoryAccount> account_;
    int64_t bytes_ = 0;
};

} // namespace xgu
