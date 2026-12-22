#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace xgu::bridge {

// The state the host gives a view: JSON values under names, which every document
// of the view reads as `Unity.state`, and whose changes reach the handlers of
// `Unity.watch`. It outlives the documents, so a page reads the state from its
// first script on and no message can be missed. The host writes it on its own
// thread and the page reads it on the runtime thread.
//
// Like the rest of the bridge it never looks into the JSON: the page parses it.
class StateStore {
public:
    struct Change {
        std::string key;
        uint64_t version = 0;
    };

    // Sets a key to a JSON value, or removes it when there is no `json`. False when
    // that is what it was already, so that nothing has to be told.
    bool set(std::string_view key, std::optional<std::string> json);

    // The JSON of a key and the version it was given with. False for a key that
    // is not there.
    bool get(std::string_view key, std::string& json, uint64_t& version) const;
    bool contains(std::string_view key) const;
    // The version a key was last set with; zero for one that is not there.
    uint64_t versionOf(std::string_view key) const;
    // The keys that have a value, in alphabetical order.
    std::vector<std::string> keys() const;

    // The keys set or removed after `since`, in the order it happened. Returns
    // the version of the store, the `since` of the next question. For the one page
    // of the view: a removed key is forgotten once this has told of it, so that a
    // game with a key for each of its units does not fill the store. Costs nothing
    // when nothing has changed.
    uint64_t takeChanges(uint64_t since, std::vector<Change>& out);
    uint64_t version() const;

private:
    struct Entry {
        std::string json;
        uint64_t version = 0;
        bool present = false; // a removed key stays until its removal is told
    };
    using Entries = std::map<std::string, Entry, std::less<>>;

    mutable std::mutex mutex_;
    Entries entries_;
    std::map<uint64_t, Entries::iterator> changes_; // by the version of each entry
    std::set<uint64_t> removed_;                    // the versions of those that are gone
    uint64_t version_ = 0;
};

} // namespace xgu::bridge
