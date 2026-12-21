#include "bridge/StateStore.h"

#include <algorithm>

namespace xgu::bridge {

bool StateStore::set(std::string_view key, std::optional<std::string> json) {
    std::lock_guard lock(mutex_);
    auto it = entries_.find(key);
    if (!json) {
        if (it == entries_.end() || !it->second.present) {
            return false;
        }
        it->second.present = false;
        it->second.json.clear();
        it->second.version = ++version_;
        return true;
    }
    if (it == entries_.end()) {
        it = entries_.emplace(std::string(key), Entry{}).first;
    } else if (it->second.present && it->second.json == *json) {
        return false;
    }
    it->second.json = std::move(*json);
    it->second.present = true;
    it->second.version = ++version_;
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

uint64_t StateStore::versionOf(std::string_view key) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(key);
    return it == entries_.end() ? 0 : it->second.version;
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

uint64_t StateStore::changesSince(uint64_t since, std::vector<Change>& out) const {
    std::lock_guard lock(mutex_);
    for (const auto& [key, entry] : entries_) {
        if (entry.version > since) {
            out.push_back(Change{key, entry.version});
        }
    }
    std::sort(out.begin(), out.end(), [](const Change& a, const Change& b) { return a.version < b.version; });
    return version_;
}

uint64_t StateStore::version() const {
    std::lock_guard lock(mutex_);
    return version_;
}

} // namespace xgu::bridge
