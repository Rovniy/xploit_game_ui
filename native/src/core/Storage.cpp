#include "core/Storage.h"

#include "core/Log.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>

namespace xgu {

// --- StorageArea ---------------------------------------------------------------

const std::u16string* StorageArea::keyAt(size_t index) const {
    return index < entries_.size() ? &entries_[index].first : nullptr;
}

const std::u16string* StorageArea::find(const std::u16string& key) const {
    const auto found = index_.find(key);
    return found == index_.end() ? nullptr : &entries_[found->second].second;
}

StorageArea::SetResult StorageArea::set(const std::u16string& key, const std::u16string& value,
                                        std::optional<std::u16string>& previous) {
    previous.reset();
    const auto found = index_.find(key);
    if (found == index_.end()) {
        if (used_ + key.size() + value.size() > kQuota) {
            return SetResult::OverQuota;
        }
        index_.emplace(key, entries_.size());
        entries_.emplace_back(key, value);
        used_ += key.size() + value.size();
        return SetResult::Changed;
    }
    std::u16string& current = entries_[found->second].second;
    previous = current;
    if (current == value) {
        return SetResult::Unchanged;
    }
    if (used_ - current.size() + value.size() > kQuota) {
        return SetResult::OverQuota;
    }
    used_ = used_ - current.size() + value.size();
    current = value;
    return SetResult::Changed;
}

bool StorageArea::remove(const std::u16string& key, std::optional<std::u16string>& previous) {
    previous.reset();
    const auto found = index_.find(key);
    if (found == index_.end()) {
        return false;
    }
    const size_t at = found->second;
    previous = std::move(entries_[at].second);
    used_ -= key.size() + previous->size();
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(at));
    reindex();
    return true;
}

bool StorageArea::clear() {
    if (entries_.empty()) {
        return false;
    }
    entries_.clear();
    index_.clear();
    used_ = 0;
    return true;
}

bool StorageArea::assign(Entries entries) {
    size_t used = 0;
    for (const auto& [key, value] : entries) {
        used += key.size() + value.size();
    }
    if (used > kQuota) {
        return false;
    }
    entries_ = std::move(entries);
    used_ = used;
    reindex();
    return true;
}

void StorageArea::reindex() {
    index_.clear();
    for (size_t i = 0; i < entries_.size(); ++i) {
        index_[entries_[i].first] = i;
    }
}

// --- the file ----------------------------------------------------------------------

namespace {

constexpr char kMagic[8] = {'X', 'G', 'U', 'S', 'T', 'O', 'R', '1'};

void putCount(std::string& out, uint32_t count) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>((count >> shift) & 0xFF));
    }
}

void putText(std::string& out, const std::u16string& text) {
    putCount(out, static_cast<uint32_t>(text.size()));
    for (const char16_t unit : text) {
        out.push_back(static_cast<char>(unit & 0xFF));
        out.push_back(static_cast<char>((unit >> 8) & 0xFF));
    }
}

class Reader {
public:
    explicit Reader(const std::string& bytes) : bytes_(bytes) {}

    bool count(uint32_t& out) {
        if (bytes_.size() - at_ < 4) {
            return false;
        }
        out = 0;
        for (int i = 0; i < 4; ++i) {
            out |= static_cast<uint32_t>(static_cast<uint8_t>(bytes_[at_ + i])) << (8 * i);
        }
        at_ += 4;
        return true;
    }

    bool text(std::u16string& out) {
        uint32_t units = 0;
        if (!count(units) || (bytes_.size() - at_) / 2 < units) {
            return false;
        }
        out.resize(units);
        for (uint32_t i = 0; i < units; ++i) {
            out[i] =
                static_cast<char16_t>(static_cast<uint8_t>(bytes_[at_]) | (static_cast<uint8_t>(bytes_[at_ + 1]) << 8));
            at_ += 2;
        }
        return true;
    }

    bool atEnd() const { return at_ == bytes_.size(); }
    void skip(size_t count) { at_ += count; }

private:
    const std::string& bytes_;
    size_t at_ = 0;
};

} // namespace

bool writeStorageFile(const std::filesystem::path& file, const StorageArea::Entries& entries, std::string& error) {
    std::string bytes(kMagic, sizeof(kMagic));
    putCount(bytes, static_cast<uint32_t>(entries.size()));
    for (const auto& [key, value] : entries) {
        putText(bytes, key);
        putText(bytes, value);
    }
    std::error_code code;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), code);
        if (code) {
            error = code.message();
            return false;
        }
    }
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) {
            error = "cannot write the temporary file";
            return false;
        }
    }
    std::filesystem::rename(temporary, file, code); // replaces the old file
    if (code) {
        error = code.message();
        std::filesystem::remove(temporary, code);
        return false;
    }
    return true;
}

std::optional<StorageArea::Entries> readStorageFile(const std::filesystem::path& file, std::string& error) {
    std::error_code code;
    if (!std::filesystem::exists(file, code)) {
        return std::nullopt;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = "cannot open it";
        return std::nullopt;
    }
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() < sizeof(kMagic) || std::memcmp(bytes.data(), kMagic, sizeof(kMagic)) != 0) {
        error = "it is not a localStorage file";
        return std::nullopt;
    }
    Reader reader(bytes);
    reader.skip(sizeof(kMagic));
    uint32_t count = 0;
    if (!reader.count(count)) {
        error = "it ends too early";
        return std::nullopt;
    }
    StorageArea::Entries entries;
    entries.reserve(std::min<uint32_t>(count, 4096));
    for (uint32_t i = 0; i < count; ++i) {
        std::u16string key;
        std::u16string value;
        if (!reader.text(key) || !reader.text(value)) {
            error = "it ends too early";
            return std::nullopt;
        }
        entries.emplace_back(std::move(key), std::move(value));
    }
    if (!reader.atEnd()) {
        error = "there is more in it than its entries";
        return std::nullopt;
    }
    return entries;
}

std::filesystem::path pathFromUtf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

// --- LocalStorage ----------------------------------------------------------------

LocalStorage& LocalStorage::instance() {
    static LocalStorage storage;
    return storage;
}

void LocalStorage::setFile(const std::filesystem::path& file) {
    std::lock_guard lock(mutex_);
    saveLocked();
    file_ = file;
    failed_ = false;
    lastSave_ = -std::numeric_limits<double>::infinity();
    if (file_.empty()) {
        return;
    }
    std::string error;
    std::optional<StorageArea::Entries> entries = readStorageFile(file_, error);
    if (!error.empty() || (entries && !area_.assign(std::move(*entries)))) {
        if (error.empty()) {
            error = "it holds more than the quota";
        }
        std::filesystem::path aside = file_;
        aside += ".broken";
        std::error_code code;
        std::filesystem::rename(file_, aside, code);
        XGU_LOG_WARNING("localStorage: %s cannot be read (%s), so the pages start without it; it is kept as %s",
                        reinterpret_cast<const char*>(file_.u8string().c_str()), error.c_str(),
                        reinterpret_cast<const char*>(aside.u8string().c_str()));
        area_.clear();
    } else if (!entries) {
        area_.clear(); // a new file
    }
    dirty_ = false;
}

std::filesystem::path LocalStorage::file() const {
    std::lock_guard lock(mutex_);
    return file_;
}

StorageArea::SetResult LocalStorage::set(ViewId by, std::string_view url, const std::u16string& key,
                                         const std::u16string& value) {
    std::lock_guard lock(mutex_);
    std::optional<std::u16string> previous;
    const StorageArea::SetResult result = area_.set(key, value, previous);
    if (result == StorageArea::SetResult::Changed) {
        changedLocked(by, StorageChange{key, std::move(previous), value, std::string(url)});
    }
    return result;
}

void LocalStorage::remove(ViewId by, std::string_view url, const std::u16string& key) {
    std::lock_guard lock(mutex_);
    std::optional<std::u16string> previous;
    if (area_.remove(key, previous)) {
        changedLocked(by, StorageChange{key, std::move(previous), std::nullopt, std::string(url)});
    }
}

void LocalStorage::clear(ViewId by, std::string_view url) {
    std::lock_guard lock(mutex_);
    if (area_.clear()) {
        changedLocked(by, StorageChange{std::nullopt, std::nullopt, std::nullopt, std::string(url)});
    }
}

void LocalStorage::changedLocked(ViewId by, StorageChange change) {
    dirty_ = true;
    for (auto& [view, changes] : pending_) {
        if (view == by) {
            continue;
        }
        if (changes.size() >= kMaxPendingChanges) {
            changes.erase(changes.begin());
        }
        changes.push_back(change);
    }
}

std::vector<StorageChange> LocalStorage::takeChanges(ViewId view) {
    std::lock_guard lock(mutex_);
    return std::exchange(pending_[view], {});
}

void LocalStorage::forget(ViewId view) {
    std::lock_guard lock(mutex_);
    pending_.erase(view);
}

void LocalStorage::saveIfDue(double now) {
    std::lock_guard lock(mutex_);
    if (!dirty_) {
        return;
    }
    if (now < lastSave_) {
        lastSave_ = now; // the host's clock started again
    }
    if (now - lastSave_ >= kSaveInterval) {
        saveLocked();
        lastSave_ = now;
    }
}

void LocalStorage::flush() {
    std::lock_guard lock(mutex_);
    saveLocked();
}

void LocalStorage::saveLocked() {
    if (!dirty_ || file_.empty()) {
        return;
    }
    std::string error;
    if (!writeStorageFile(file_, area_.entries(), error)) {
        if (!failed_) {
            XGU_LOG_WARNING("localStorage: cannot write %s: %s",
                            reinterpret_cast<const char*>(file_.u8string().c_str()), error.c_str());
        }
        failed_ = true;
        return;
    }
    failed_ = false;
    dirty_ = false;
}

} // namespace xgu
