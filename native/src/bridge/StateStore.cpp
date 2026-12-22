#include "bridge/StateStore.h"

#include <utility>

namespace xgu::bridge {

bool StateStore::set(std::string_view key, std::optional<std::string> json) {
    std::lock_guard lock(mutex_);
    auto it = entries_.find(key);
    const bool present = it != entries_.end() && it->second.present;
    if (!json && !present) {
        return false;
    }
    if (json && present && it->second.json == *json) {
        return false;
    }
    if (it == entries_.end()) {
        it = entries_.emplace(std::string(key), Entry{}).first;
    } else {
        changes_.erase(it->second.version);
        removed_.erase(it->second.version);
    }
    Entry& entry = it->second;
    entry.version = ++version_;
    entry.present = json.has_value();
    entry.json = json ? std::move(*json) : std::string();
    changes_.emplace(entry.version, it);
    if (!entry.present) {
        removed_.insert(entry.version);
    }
    return true;
}

bool StateStore::get(std::string_view key, std::string& json, uint64_t& version) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(key);
    if (it == entries_.end() || !it->second.present) {
        return false;
    }
    json = it->second.json;
    version = it->second.version;
    return true;
}

bool StateStore::contains(std::string_view key) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(key);
    return it != entries_.end() && it->second.present;
}

uint64_t StateStore::versionOf(std::string_view key) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(key);
    return it == entries_.end() || !it->second.present ? 0 : it->second.version;
}

std::vector<std::string> StateStore::keys() const {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    for (const auto& [key, entry] : entries_) {
        if (entry.present) {
            out.push_back(key);
        }
    }
    return out;
}

uint64_t StateStore::takeChanges(uint64_t since, std::vector<Change>& out) {
    std::lock_guard lock(mutex_);
    for (auto it = changes_.upper_bound(since); it != changes_.end(); ++it) {
        out.push_back(Change{it->second->first, it->first});
    }
    for (const uint64_t version : removed_) {
        const auto it = changes_.find(version);
        entries_.erase(it->second);
        changes_.erase(it);
    }
    removed_.clear();
    return version_;
}

uint64_t StateStore::version() const {
    std::lock_guard lock(mutex_);
    return version_;
}

} // namespace xgu::bridge
