#pragma once

// localStorage and sessionStorage: their entries, and the file that keeps
// localStorage from one run of the game to the next.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xgu {

using ViewId = uint64_t; // as in ViewRegistry.h, which needs View.h and so this file

// The entries of a Storage. They are text of JavaScript, so UTF-16, kept in the
// order they were first set.
class StorageArea {
public:
    using Entries = std::vector<std::pair<std::u16string, std::u16string>>;

    // Keys and values together, in UTF-16 code units: about what browsers allow.
    static constexpr size_t kQuota = 5'000'000;

    enum class SetResult { Unchanged, Changed, OverQuota };

    size_t size() const { return entries_.size(); }
    const std::u16string* keyAt(size_t index) const;
    const std::u16string* find(const std::u16string& key) const;
    // Over the quota the entry stays as it was. `previous` gets the old value.
    SetResult set(const std::u16string& key, const std::u16string& value, std::optional<std::u16string>& previous);
    // False when there was no such key.
    bool remove(const std::u16string& key, std::optional<std::u16string>& previous);
    // False when it was empty already.
    bool clear();

    const Entries& entries() const { return entries_; }
    // Takes what a file held; false when it is over the quota.
    bool assign(Entries entries);
    size_t used() const { return used_; }

private:
    void reindex();

    Entries entries_;
    std::unordered_map<std::u16string, size_t> index_;
    size_t used_ = 0;
};

// What changed in localStorage, for the `storage` event of the other views.
struct StorageChange {
    std::optional<std::u16string> key; // none: everything was removed
    std::optional<std::u16string> oldValue;
    std::optional<std::u16string> newValue;
    std::string url; // of the document that made the change; empty for the host
};

// localStorage: one for the process, shared by every view, as the pages of one
// site share theirs. A file that the host names keeps it between runs; without
// one it lasts until the process ends. Any thread.
class LocalStorage {
public:
    static LocalStorage& instance();

    LocalStorage() = default;
    LocalStorage(const LocalStorage&) = delete;
    LocalStorage& operator=(const LocalStorage&) = delete;

    // What waits to be written goes to the old file first. Then the entries of the
    // new file replace those in memory. An empty path keeps them in memory only.
    void setFile(const std::filesystem::path& file);
    std::filesystem::path file() const;

    // fn(const StorageArea&) under the lock.
    template <typename Fn> decltype(auto) read(Fn&& fn) {
        std::lock_guard lock(mutex_);
        return fn(static_cast<const StorageArea&>(area_));
    }

    // The changes of a page: `by` does not hear of them, every other view does.
    StorageArea::SetResult set(ViewId by, std::string_view url, const std::u16string& key, const std::u16string& value);
    void remove(ViewId by, std::string_view url, const std::u16string& key);
    void clear(ViewId by, std::string_view url);

    // What others changed since the view last asked. A view hears of changes from
    // its first question on.
    std::vector<StorageChange> takeChanges(ViewId view);
    void forget(ViewId view);

    // Writes the file when something changed and a second has passed since the last
    // write. `now` is the clock of xgu_tick.
    void saveIfDue(double now);
    // Writes it now, when something changed.
    void flush();

    // How long a page waits at most until what it set is in the file.
    static constexpr double kSaveInterval = 1.0;
    // Changes a view that does not take them keeps at most: a paused one.
    static constexpr size_t kMaxPendingChanges = 1000;

private:
    void changedLocked(ViewId by, StorageChange change);
    void saveLocked();

    mutable std::mutex mutex_;
    StorageArea area_;
    std::filesystem::path file_;
    bool dirty_ = false;
    bool failed_ = false; // the last write failed, and said so
    double lastSave_ = -std::numeric_limits<double>::infinity();
    std::unordered_map<ViewId, std::vector<StorageChange>> pending_;
};

// The file: "XGUSTOR1", the number of entries, then each key and value as a
// count of UTF-16 code units and the units, all little-endian. Written to a
// temporary file first and renamed, so a crash leaves the old file or the new one.
bool writeStorageFile(const std::filesystem::path& file, const StorageArea::Entries& entries, std::string& error);
// Nothing when there is no file; `error` says why a file could not be read.
std::optional<StorageArea::Entries> readStorageFile(const std::filesystem::path& file, std::string& error);

// A path from the UTF-8 that the C ABI takes.
std::filesystem::path pathFromUtf8(std::string_view utf8);

} // namespace xgu
