#pragma once

#include "core/interfaces/IBridge.h"

#include <deque>
#include <mutex>

namespace xgu::bridge {

// The default bridge: two queues behind a mutex, bounded in messages and in bytes.
//
// Calls and replies are never dropped when a queue is full; of the others the oldest go
// first: losing a stale notification is better than stalling the page, while a
// Call or a Reply must not vanish or a promise would hang for ever.
class QueueBridge final : public IBridge {
public:
    // Payloads above this are refused with an error in the page's console; a
    // game UI that needs to move more than this should stream it instead.
    static constexpr size_t kMaxPayloadBytes = 4u * 1024u * 1024u;
    // Per direction. Reached only when one side stops pumping.
    static constexpr size_t kMaxQueued = 10000;
    // The same of names and payloads together: ten thousand messages of the
    // largest size would be 40 GB.
    static constexpr size_t kMaxQueuedBytes = 64u * 1024u * 1024u;

    bool postToHost(BridgeMessage message) override;
    void drainToPage(std::vector<BridgeMessage>& out) override;
    bool postToPage(BridgeMessage message) override;
    bool pollFromPage(BridgeMessage& out) override;

    size_t droppedCount() const override;
    size_t maxPayloadBytes() const override { return kMaxPayloadBytes; }

    // Queue depths, for tests and diagnostics.
    size_t pendingForHost() const;
    size_t pendingForPage() const;

    // Drops everything; used when the document is replaced.
    void clear();

private:
    struct Queue {
        std::deque<BridgeMessage> messages;
        size_t bytes = 0;
        // The part of the calls and replies, which are never dropped.
        size_t keptMessages = 0;
        size_t keptBytes = 0;
        bool overflowing = false; // warned, until the queue has been emptied

        void push(BridgeMessage message);
        BridgeMessage take(std::deque<BridgeMessage>::iterator it);
        void clear();
    };

    // Makes room for one more message, dropping the oldest that may be dropped.
    // Returns false, and drops nothing, when the calls and replies alone leave none.
    bool makeRoom(Queue& queue, const BridgeMessage& next, const char* receiver);

    mutable std::mutex mutex_;
    Queue toHost_;
    Queue toPage_;
    size_t dropped_ = 0;
};

} // namespace xgu::bridge
