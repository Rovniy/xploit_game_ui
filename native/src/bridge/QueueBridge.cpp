#include "bridge/QueueBridge.h"

#include "core/Log.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace xgu::bridge {

namespace {

bool droppable(const BridgeMessage& message) {
    return message.kind != BridgeMessageKind::Call && message.kind != BridgeMessageKind::Reply &&
           message.kind != BridgeMessageKind::ClipboardRead;
}

size_t bytesOf(const BridgeMessage& message) {
    return message.name.size() + message.json.size();
}

} // namespace

void QueueBridge::Queue::push(BridgeMessage message) {
    const size_t size = bytesOf(message);
    bytes += size;
    if (!droppable(message)) {
        ++keptMessages;
        keptBytes += size;
    }
    messages.push_back(std::move(message));
}

BridgeMessage QueueBridge::Queue::take(std::deque<BridgeMessage>::iterator it) {
    BridgeMessage message = std::move(*it);
    messages.erase(it);
    const size_t size = bytesOf(message);
    bytes -= size;
    if (!droppable(message)) {
        --keptMessages;
        keptBytes -= size;
    }
    return message;
}

void QueueBridge::Queue::clear() {
    *this = Queue{};
}

bool QueueBridge::makeRoom(Queue& queue, const BridgeMessage& next, const char* receiver) {
    const size_t size = bytesOf(next);
    if (queue.keptMessages >= kMaxQueued || queue.keptBytes + size > kMaxQueuedBytes) {
        return false; // the calls and replies fill it: refuse rather than lose one
    }
    while (queue.messages.size() >= kMaxQueued || queue.bytes + size > kMaxQueuedBytes) {
        const auto oldest = std::find_if(queue.messages.begin(), queue.messages.end(), droppable);
        if (!std::exchange(queue.overflowing, true)) {
            XGU_LOG_WARNING("bridge: %zu messages (%zu KB) are waiting for the %s; the oldest are being dropped, "
                            "\"%s\" first",
                            queue.messages.size(), queue.bytes / 1024, receiver, oldest->name.c_str());
        }
        queue.take(oldest);
        ++dropped_;
    }
    return true;
}

bool QueueBridge::postToHost(BridgeMessage message) {
    if (message.json.size() > kMaxPayloadBytes) {
        XGU_LOG_ERROR("bridge: \"%s\" carries %zu bytes, over the %zu byte limit", message.name.c_str(),
                      message.json.size(), kMaxPayloadBytes);
        return false;
    }
    std::lock_guard lock(mutex_);
    if (!makeRoom(toHost_, message, "host")) {
        XGU_LOG_ERROR("bridge: the queue to the host is full of calls; \"%s\" was refused", message.name.c_str());
        return false;
    }
    toHost_.push(std::move(message));
    return true;
}

bool QueueBridge::postToPage(BridgeMessage message) {
    if (message.json.size() > kMaxPayloadBytes) {
        XGU_LOG_ERROR("bridge: \"%s\" carries %zu bytes, over the %zu byte limit", message.name.c_str(),
                      message.json.size(), kMaxPayloadBytes);
        return false;
    }
    std::lock_guard lock(mutex_);
    if (!makeRoom(toPage_, message, "page")) {
        XGU_LOG_ERROR("bridge: the queue to the page is full of replies; \"%s\" was refused", message.name.c_str());
        return false;
    }
    toPage_.push(std::move(message));
    return true;
}

void QueueBridge::drainToPage(std::vector<BridgeMessage>& out) {
    std::lock_guard lock(mutex_);
    out.reserve(out.size() + toPage_.messages.size());
    std::move(toPage_.messages.begin(), toPage_.messages.end(), std::back_inserter(out));
    toPage_.clear();
}

bool QueueBridge::pollFromPage(BridgeMessage& out) {
    std::lock_guard lock(mutex_);
    if (toHost_.messages.empty()) {
        toHost_.overflowing = false;
        return false;
    }
    out = toHost_.take(toHost_.messages.begin());
    return true;
}

size_t QueueBridge::droppedCount() const {
    std::lock_guard lock(mutex_);
    return dropped_;
}

size_t QueueBridge::pendingForHost() const {
    std::lock_guard lock(mutex_);
    return toHost_.messages.size();
}

size_t QueueBridge::pendingForPage() const {
    std::lock_guard lock(mutex_);
    return toPage_.messages.size();
}

void QueueBridge::clear() {
    std::lock_guard lock(mutex_);
    toHost_.clear();
    toPage_.clear();
}

} // namespace xgu::bridge
