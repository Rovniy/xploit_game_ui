#include "dom/EventTarget.h"

#include "dom/Event.h"
#include "dom/Node.h"

#include <algorithm>
#include <utility>

namespace xgu::dom {
namespace {

// Drops the registrations marked as removed and lets the listeners know.
void compact(Node& node, EventTargetData& data) {
    std::vector<RefPtr<EventListener>> dropped;
    std::erase_if(data.listeners, [&dropped](RegisteredListener& entry) {
        if (entry.removed) {
            dropped.push_back(std::move(entry.listener));
        }
        return entry.removed;
    });
    for (const RefPtr<EventListener>& listener : dropped) {
        if (listener) {
            listener->removedFrom(node);
        }
    }
}

} // namespace

bool Node::addEventListener(const Atom& type, RefPtr<EventListener> listener, bool capture, bool once) {
    if (!listener) {
        return false;
    }
    if (!events_) {
        events_ = std::make_unique<EventTargetData>();
    }
    for (const RegisteredListener& entry : events_->listeners) {
        if (!entry.removed && entry.type == type && entry.capture == capture && entry.listener &&
            entry.listener->isSameAs(*listener)) {
            return false; // the DOM ignores an identical re-registration
        }
    }
    events_->listeners.push_back(RegisteredListener{type, std::move(listener), capture, once, false});
    return true;
}

bool Node::removeEventListener(const Atom& type, const EventListener& listener, bool capture) {
    if (!events_) {
        return false;
    }
    for (RegisteredListener& entry : events_->listeners) {
        if (!entry.removed && entry.type == type && entry.capture == capture && entry.listener &&
            entry.listener->isSameAs(listener)) {
            entry.removed = true;
            if (events_->running == 0) {
                compact(*this, *events_);
            }
            return true;
        }
    }
    return false;
}

bool Node::hasEventListener(const Atom& type, bool capturing) const {
    if (!events_) {
        return false;
    }
    for (const RegisteredListener& entry : events_->listeners) {
        if (!entry.removed && entry.type == type && (entry.capture || !capturing)) {
            return true;
        }
    }
    return false;
}

void Node::runEventListeners(Event& event, bool capture) {
    if (!events_ || events_->listeners.empty()) {
        return;
    }

    // Snapshot: a listener may add or remove registrations, and the DOM says
    // the set is fixed when the phase starts.
    std::vector<RefPtr<EventListener>> toRun;
    std::vector<size_t> indices;
    for (size_t i = 0; i < events_->listeners.size(); ++i) {
        const RegisteredListener& entry = events_->listeners[i];
        if (!entry.removed && entry.capture == capture && entry.type == event.type() && entry.listener) {
            toRun.push_back(entry.listener);
            indices.push_back(i);
        }
    }
    if (toRun.empty()) {
        return;
    }

    // Keep the node alive: a listener may detach it and drop the last reference.
    RefPtr<Node> self(this);
    ++events_->running;
    for (size_t i = 0; i < toRun.size(); ++i) {
        if (event.immediatePropagationStopped()) {
            break;
        }
        // The registration may have been removed by an earlier listener in this
        // same phase, in which case it must not run.
        const size_t index = indices[i];
        if (index < events_->listeners.size()) {
            RegisteredListener& entry = events_->listeners[index];
            if (entry.removed || entry.listener != toRun[i]) {
                continue;
            }
            if (entry.once) {
                entry.removed = true;
            }
        }
        toRun[i]->handleEvent(event);
    }
    --events_->running;
    if (events_->running == 0) {
        compact(*this, *events_);
    }
}

bool hasListenerOnPath(const Node& target, const Atom& type, bool bubbles) {
    for (const Node* node = &target; node; node = node->parentNode()) {
        if (node->hasEventListener(type, node != &target && !bubbles)) {
            return true;
        }
    }
    return false;
}

bool dispatchEvent(Node& target, Event& event) {
    if (event.dispatching()) {
        return !event.defaultPrevented();
    }
    event.dispatching_ = true;
    event.target_ = &target;

    // Hold the whole path: a listener may detach nodes from the tree, and the
    // remaining phases still have to reach the targets the path was built from.
    std::vector<RefPtr<Node>> path;
    for (Node* node = target.parentNode(); node; node = node->parentNode()) {
        path.emplace_back(node);
    }

    // Capture: outermost ancestor first.
    event.phase_ = EventPhase::Capturing;
    for (auto it = path.rbegin(); it != path.rend() && !event.propagationStopped(); ++it) {
        event.currentTarget_ = it->get();
        (*it)->runEventListeners(event, true);
    }

    if (!event.propagationStopped()) {
        event.phase_ = EventPhase::AtTarget;
        event.currentTarget_ = &target;
        // Both capture and bubble listeners run on the target itself, the first as
        // a part of the way down. So stopping there also keeps the others out.
        target.runEventListeners(event, true);
        if (!event.propagationStopped()) {
            target.runEventListeners(event, false);
        }
    }

    if (event.bubbles()) {
        event.phase_ = EventPhase::Bubbling;
        for (auto it = path.begin(); it != path.end() && !event.propagationStopped(); ++it) {
            event.currentTarget_ = it->get();
            (*it)->runEventListeners(event, false);
        }
    }

    event.phase_ = EventPhase::None;
    event.currentTarget_ = nullptr;
    event.dispatching_ = false;
    // Where the event got to is a matter of this dispatch; that a listener
    // prevented the default stays visible to whoever keeps the event.
    event.propagationStopped_ = false;
    event.immediateStopped_ = false;
    if (void (*hook)(Event&) = std::exchange(event.dispatchEndHook_, nullptr)) {
        hook(event);
    }
    return !event.defaultPrevented();
}

} // namespace xgu::dom
