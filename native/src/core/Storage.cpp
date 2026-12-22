#include "core/Storage.h"

#include "core/Log.h"

#include <windows.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <exception>
#include <system_error>

namespace xgu {

// --- StorageArea ---------------------------------------------------------------

const std::u16string* StorageArea::keyAt(size_t index) const {
    return index < items_.size() ? &items_[index]->entry.first : nullptr;
}

const std::u16string* StorageArea::find(const std::u16string& key) const {
    const auto found = index_.find(key);
    return found == index_.end() ? nullptr : &found->second->entry.second;
}

StorageArea::SetResult StorageArea::set(const std::u16string& key, const std::u16string& value,
                                        std::optional<std::u16string>& previous) {
    previous.reset();
    const auto found = index_.find(key);
    if (found == index_.end()) {
        if (used_ + key.size() + value.size() > kQuota) {
            return SetResult::OverQuota;
        }
        append({key, value});
        return SetResult::Changed;
    }
    std::u16string& current = found->second->entry.second;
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
    Item& item = *found->second;
    index_.erase(found); // first: its key is the one in the item
    const auto at = std::ranges::lower_bound(items_, item.number, {}, [](const auto& other) { return other->number; });
    previous = std::move(item.entry.second);
    used_ -= key.size() + previous->size();
    items_.erase(at);
    return true;
}

bool StorageArea::clear() {
    if (items_.empty()) {
        return false;
    }
    index_.clear();
    items_.clear();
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
    clear();
    for (Entry& entry : entries) {
        std::optional<std::u16string> previous;
        set(entry.first, entry.second, previous);
    }
    return true;
}

void StorageArea::append(Entry entry) {
    used_ += entry.first.size() + entry.second.size();
    items_.push_back(std::make_unique<Item>(++lastNumber_, std::move(entry)));
    index_.emplace(items_.back()->entry.first, items_.back().get());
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
    static_assert(std::endian::native == std::endian::little);
    putCount(out, static_cast<uint32_t>(text.size()));
    out.append(reinterpret_cast<const char*>(text.data()), text.size() * sizeof(char16_t));
}

template <typename Entries> std::string fileBytes(const Entries& entries, size_t count, size_t units) {
    std::string bytes(kMagic, sizeof(kMagic));
    bytes.reserve(sizeof(kMagic) + 4 + count * 8 + units * sizeof(char16_t));
    putCount(bytes, static_cast<uint32_t>(count));
    for (const StorageArea::Entry& entry : entries) {
        putText(bytes, entry.first);
        putText(bytes, entry.second);
    }
    return bytes;
}

constexpr std::wstring_view kTemporary = L".tmp";

bool writeOntoDisk(const std::filesystem::path& file, const std::string& bytes, std::string& error) {
    const auto failed = [&error](DWORD code) {
        error = std::system_category().message(static_cast<int>(code));
        return false;
    };
    std::error_code code;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), code);
        if (code) {
            error = code.message();
            return false;
        }
    }
    std::filesystem::path temporary = file;
    temporary += L"." + std::to_wstring(GetCurrentProcessId());
    temporary += kTemporary;
    const HANDLE out =
        CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        return failed(GetLastError());
    }
    DWORD written = 0;
    // Without the flush the new name may be on the disk before the contents are, and
    // a power cut then leaves a file of zeros.
    const bool complete = WriteFile(out, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                          written == bytes.size() && FlushFileBuffers(out);
    DWORD reason = complete ? ERROR_SUCCESS : GetLastError();
    CloseHandle(out);
    if (complete && MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }
    if (complete) {
        reason = GetLastError();
    }
    DeleteFileW(temporary.c_str());
    return failed(reason);
}

// What a game that was stopped in the middle of a write has left there. A game that
// still runs may be writing its own right now.
void removeLeftOvers(const std::filesystem::path& file) {
    const std::wstring prefix = file.filename().native() + L".";
    std::error_code error;
    std::filesystem::directory_iterator entry(file.parent_path(), error);
    for (; !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
        const std::wstring name = entry->path().filename().native();
        const size_t end = name.find_first_not_of(L"0123456789", prefix.size());
        if (!name.starts_with(prefix) || end == prefix.size() || end == std::wstring::npos ||
            name.substr(end) != kTemporary) {
            continue;
        }
        const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, std::wcstoul(name.c_str() + prefix.size(), nullptr, 10));
        if (process) {
            CloseHandle(process);
        } else if (GetLastError() == ERROR_INVALID_PARAMETER) { // there is no such process
            DeleteFileW(entry->path().c_str());
        }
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

// Nothing when there is no file. Throws when there is one that cannot be read, or when
// nobody can tell.
std::optional<std::string> readBytes(const std::filesystem::path& file) {
    const auto failed = [] { return std::system_error(static_cast<int>(GetLastError()), std::system_category()); };
    const HANDLE in = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) {
            return std::nullopt;
        }
        throw failed();
    }
    const std::unique_ptr<void, decltype(&CloseHandle)> closer(in, &CloseHandle);
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(in, &size)) {
        throw failed();
    }
    // A full storage with a key for every letter takes 50 MB. The rest of anything larger
    // is not needed to see that it is no storage.
    std::string bytes(static_cast<size_t>(std::min<LONGLONG>(size.QuadPart, 64 << 20)), '\0');
    DWORD read = 0;
    if (!ReadFile(in, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr)) {
        throw failed();
    }
    bytes.resize(read);
    return bytes;
}

std::optional<StorageArea::Entries> parse(const std::string& bytes, std::string& error) {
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

} // namespace

bool writeStorageFile(const std::filesystem::path& file, const StorageArea::Entries& entries, std::string& error) {
    return writeOntoDisk(file, fileBytes(entries, entries.size(), 0), error);
}

std::optional<StorageArea::Entries> readStorageFile(const std::filesystem::path& file, std::string& error) {
    try {
        const std::optional<std::string> bytes = readBytes(file);
        return bytes ? parse(*bytes, error) : std::nullopt;
    } catch (const std::system_error& failure) {
        error = failure.what();
        return std::nullopt;
    }
}

std::filesystem::path pathFromUtf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

// --- LocalStorage ----------------------------------------------------------------

LocalStorage& LocalStorage::instance() {
    static LocalStorage* storage = new LocalStorage(); // like Runtime: it may have a thread
    return *storage;
}

void LocalStorage::setFile(const std::filesystem::path& file) {
    std::filesystem::path name = file;
    std::lock_guard one(fileMutex_);
    saveInOrder();
    if (!file.empty()) {
        removeLeftOvers(file);
    }
    std::lock_guard lock(mutex_);
    if (dirty_ && !unread_ && !file_.empty()) {
        // Changed while the disk was busy. This time the pages wait, or it might never end.
        std::string error;
        writeOntoDisk(file_, fileBytes(area_.entries(), area_.size(), area_.used()), error);
    }
    file_.swap(name);
    failed_ = false;
    lastSave_ = -std::numeric_limits<double>::infinity();
    if (file_.empty()) {
        unread_ = false;
        return;
    }
    // Before anything that may fail: the entries of the old file must never get into this one.
    area_.clear();
    dirty_ = false;
    unread_ = true;
    if (std::optional<StorageArea> area = readFile(file_)) {
        area_ = std::move(*area);
        unread_ = false;
    }
}

std::optional<StorageArea> LocalStorage::readFile(const std::filesystem::path& file) {
    std::string error;
    try {
        StorageArea area;
        const std::optional<std::string> bytes = readBytes(file);
        if (!bytes) {
            return area; // a new file
        }
        std::optional<StorageArea::Entries> entries = parse(*bytes, error);
        if (entries && area.assign(std::move(*entries))) {
            return area;
        }
        if (error.empty()) {
            error = "it holds more than the quota";
        }
        std::filesystem::path aside = file;
        aside += ".broken";
        std::error_code code;
        std::filesystem::rename(file, aside, code);
        if (!code) {
            XGU_LOG_WARNING("localStorage: %s cannot be read (%s), so the pages start without it; it is kept as %s",
                            reinterpret_cast<const char*>(file.u8string().c_str()), error.c_str(),
                            reinterpret_cast<const char*>(aside.u8string().c_str()));
            return area;
        }
        error += ", and it cannot be renamed: " + code.message();
    } catch (const std::exception& failure) {
        error = failure.what();
    }
    if (!std::exchange(failed_, true)) {
        XGU_LOG_ERROR("localStorage: %s cannot be read now (%s). Until it can be, the pages have an empty storage "
                      "that is not saved",
                      reinterpret_cast<const char*>(file.u8string().c_str()), error.c_str());
    }
    return std::nullopt;
}

bool LocalStorage::readLate() {
    {
        std::lock_guard lock(mutex_);
        if (!unread_) {
            return true;
        }
    }
    std::optional<StorageArea> late = readFile(file_); // the pages need not wait for it
    std::lock_guard lock(mutex_);
    if (!unread_) {
        return true; // cleared in the meantime
    }
    if (!late) {
        return false;
    }
    for (const auto& [key, value] : late->entries()) {
        const std::u16string* current = area_.find(key);
        if (!current || *current != value) {
            changedLocked(0, StorageChange{key, current ? std::optional(*current) : std::nullopt, value, {}});
        }
    }
    bool more = false;
    for (const auto& [key, value] : area_.entries()) {
        std::optional<std::u16string> previous;
        more |= !late->find(key) && late->set(key, value, previous) == StorageArea::SetResult::Changed;
    }
    area_ = std::move(*late);
    dirty_ = more;
    unread_ = false;
    failed_ = false;
    XGU_LOG_INFO("localStorage: the file can be read now");
    return true;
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
    if (std::exchange(unread_, false)) {
        dirty_ = true; // what is in the file goes as well
    }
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

void LocalStorage::saveIfDue(double now, Where where) {
    {
        std::lock_guard lock(mutex_);
        if ((!dirty_ && !unread_) || file_.empty() || writing_) {
            return;
        }
        if (now < lastSave_) {
            lastSave_ = now; // the host's clock started again
        }
        if (now - lastSave_ < kSaveInterval) {
            return;
        }
        lastSave_ = now;
    }
    if (where == Where::Here) {
        save();
        return;
    }
    std::lock_guard lock(writerMutex_);
    if (writer_.joinable()) {
        writer_.join(); // it has finished, or this would have returned above
    }
    writing_ = true;
    try {
        writer_ = std::thread([this] {
            try {
                save();
            } catch (...) { // it takes a copy of everything, for which there may be no memory
                logException("writing localStorage");
            }
            writing_ = false;
        });
    } catch (...) {
        writing_ = false; // or nothing would be written any more
        throw;
    }
}

void LocalStorage::flush() {
    save();
    std::lock_guard lock(writerMutex_);
    if (writer_.joinable()) {
        writer_.join();
    }
}

void LocalStorage::save() {
    std::lock_guard one(fileMutex_);
    saveInOrder();
}

void LocalStorage::saveInOrder() {
    if (!readLate()) {
        return;
    }
    std::filesystem::path file;
    std::string bytes;
    {
        std::lock_guard lock(mutex_);
        if (!dirty_ || file_.empty()) {
            return;
        }
        file = file_;
        bytes = fileBytes(area_.entries(), area_.size(), area_.used());
        dirty_ = false;
    }
    std::string error;
    bool ok = false;
    try {
        ok = writeOntoDisk(file, bytes, error);
    } catch (const std::exception& exception) {
        error = exception.what();
    }
    if (!ok) {
        std::lock_guard lock(mutex_);
        dirty_ = true; // for the next second
    }
    if (!std::exchange(failed_, !ok) && !ok) {
        XGU_LOG_WARNING("localStorage: cannot write %s: %s", reinterpret_cast<const char*>(file.u8string().c_str()),
                        error.c_str());
    }
}

} // namespace xgu
