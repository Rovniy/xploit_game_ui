// localStorage and sessionStorage: what lasts across reloads, what views share,
// the file that keeps localStorage, and the storage event.

#include "core/Storage.h"

#include "TestDirectory.h"
#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using xgu::LocalStorage;
using xgu::StorageArea;

std::mutex g_logMutex;
std::vector<std::string> g_logs;

void captureLog(void*, int, const char* message) {
    std::lock_guard lock(g_logMutex);
    g_logs.emplace_back(message ? message : "");
}

std::string pathText(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

TEST(StorageArea, KeepsTheOrderAndTheQuota) {
    StorageArea area;
    std::optional<std::u16string> previous;
    EXPECT_EQ(area.set(u"b", u"1", previous), StorageArea::SetResult::Changed);
    EXPECT_EQ(area.set(u"a", u"2", previous), StorageArea::SetResult::Changed);
    EXPECT_EQ(area.set(u"b", u"1", previous), StorageArea::SetResult::Unchanged);
    EXPECT_EQ(previous, u"1");
    EXPECT_EQ(area.set(u"c", u"3", previous), StorageArea::SetResult::Changed);
    EXPECT_FALSE(previous);
    ASSERT_TRUE(area.remove(u"b", previous));
    EXPECT_EQ(previous, u"1");
    EXPECT_EQ(*area.keyAt(0), u"a") << "the order the keys came in";
    EXPECT_EQ(*area.keyAt(1), u"c");
    EXPECT_EQ(*area.find(u"c"), u"3") << "found after a key before it went";
    EXPECT_EQ(area.used(), 4u);

    const std::u16string big(StorageArea::kQuota - 2, u'x');
    EXPECT_EQ(area.set(u"a", big, previous), StorageArea::SetResult::OverQuota) << "a, c and 3 count too";
    EXPECT_EQ(*area.find(u"a"), u"2") << "the old value stays";
    EXPECT_EQ(area.set(u"a", big.substr(1), previous), StorageArea::SetResult::Changed);
    EXPECT_EQ(area.used(), StorageArea::kQuota);
    EXPECT_TRUE(area.clear());
    EXPECT_FALSE(area.clear());
}

TEST(StorageArea, KeysTakenOutLeaveTheOthersInOrder) {
    StorageArea area;
    std::optional<std::u16string> previous;
    for (const char16_t* key : {u"a", u"b", u"c", u"d", u"e"}) {
        area.set(key, u"1", previous);
    }
    EXPECT_TRUE(area.remove(u"c", previous));
    EXPECT_EQ(previous, u"1");
    EXPECT_TRUE(area.remove(u"a", previous));
    EXPECT_FALSE(area.remove(u"a", previous));
    area.set(u"a", u"2", previous); // now the last one
    std::u16string keys;
    for (size_t i = 0; i < area.size(); ++i) {
        keys += *area.keyAt(i);
    }
    EXPECT_EQ(keys, u"bdea");
    EXPECT_EQ(*area.find(u"a"), u"2");
    EXPECT_EQ(*area.find(u"d"), u"1");
    EXPECT_EQ(area.find(u"c"), nullptr);
    EXPECT_EQ(area.used(), 8u);
}

TEST(StorageArea, ManyKeysAreTakenOutOneByOne) {
    StorageArea area;
    std::optional<std::u16string> previous;
    const auto key = [](int i) {
        const std::string text = "entry " + std::to_string(i);
        return std::u16string(text.begin(), text.end());
    };
    constexpr int kKeys = 20000;
    for (int i = 0; i < kKeys; ++i) {
        area.set(key(i), u"1", previous);
    }
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kKeys; ++i) {
        ASSERT_TRUE(area.remove(key(i), previous));
    }
    EXPECT_EQ(area.size(), 0u);
    // 10 ms or so; it was 10 s when each one had all the others counted again.
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
}

TEST(StorageFile, AnotherProcessWritingTheSameFileIsNotInTheWay) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const std::filesystem::path file = directory / "local.bin";
    // The temporary file of a game that is writing at this moment.
    std::filesystem::path theirs = file;
    theirs += ".tmp";
    const HANDLE open = CreateFileW(theirs.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    ASSERT_NE(open, INVALID_HANDLE_VALUE);
    std::string error;
    EXPECT_TRUE(xgu::writeStorageFile(file, {{u"k", u"v"}}, error)) << error;
    CloseHandle(open);
    EXPECT_TRUE(xgu::readStorageFile(file, error)) << error;
    xgu::test::removeTestDirectory(directory);
}

TEST(StorageFile, KeepsTheTextAsItIs) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const std::filesystem::path file = directory / "deep" / "local.bin";
    StorageArea::Entries entries = {
        {u"emoji", u"\U0001F600 \u00e9"}, {u"lone", std::u16string(1, u'\xD800')}, {u"", u""}};
    std::string error;
    ASSERT_TRUE(xgu::writeStorageFile(file, entries, error)) << error;
    const std::filesystem::directory_iterator files(directory / "deep");
    EXPECT_EQ(std::distance(begin(files), end(files)), 1) << "nothing is left of the temporary file";
    const std::optional<StorageArea::Entries> read = xgu::readStorageFile(file, error);
    ASSERT_TRUE(read) << error;
    EXPECT_EQ(*read, entries);

    EXPECT_FALSE(xgu::readStorageFile(directory / "none.bin", error)) << "no file";
    EXPECT_TRUE(error.empty()) << "and that is no error";

    std::ofstream(file, std::ios::binary | std::ios::trunc) << "XGUSTOR1\x05";
    EXPECT_FALSE(xgu::readStorageFile(file, error));
    EXPECT_EQ(error, "it ends too early");
    xgu::test::removeTestDirectory(directory);
}

class StorageTest : public ::testing::Test {
protected:
    void SetUp() override {
        {
            std::lock_guard lock(g_logMutex);
            g_logs.clear();
        }
        xgu_init_desc init{};
        init.struct_size = sizeof(init);
        init.log_fn = &captureLog;
        init.flags = XGU_INIT_SINGLE_THREADED;
        ASSERT_EQ(xgu_initialize(&init), XGU_OK);
        xgu_set_log_callback(&captureLog, nullptr);
        xgu::Runtime::instance().render().setNoDevice();
        ASSERT_EQ(xgu_set_local_storage_file(nullptr), XGU_OK);
        xgu_clear_local_storage();
        a_ = makeView("a");
        b_ = makeView("b");
    }

    void TearDown() override {
        xgu_views_destroy_all();
        xgu_set_local_storage_file(nullptr);
        xgu_clear_local_storage();
        xgu_set_log_callback(nullptr, nullptr);
    }

    static xgu_view_id makeView(const char* name) {
        xgu_view_desc desc{};
        desc.struct_size = sizeof(desc);
        desc.width = 100;
        desc.height = 100;
        desc.device_pixel_ratio = 1.0f;
        desc.format = XGU_FORMAT_RGBA8;
        desc.provider = XGU_PROVIDER_CPU;
        desc.name = name;
        return xgu_view_create(&desc);
    }

    void load(xgu_view_id view, const std::string& script) {
        ASSERT_EQ(xgu_view_load_html(view, ("<script>" + script + "</script>").c_str(), nullptr), XGU_OK);
        frames(4);
    }
    void frames(int count, double step = 1.0 / 60.0) {
        for (int i = 0; i < count; ++i) {
            clock_ += step;
            xgu_tick(clock_);
        }
    }
    void run(xgu_view_id view, const std::string& script) {
        ASSERT_EQ(xgu_view_execute_js(view, script.c_str(), nullptr), XGU_OK);
        frames(2);
    }

    // The value of an expression in the page, as a string.
    std::string eval(xgu_view_id view, const std::string& expression) {
        const std::string prefix = "EVAL" + std::to_string(++evals_) + " ";
        const std::string script = "console.log('" + prefix + "' + String(" + expression + "))";
        if (xgu_view_execute_js(view, script.c_str(), nullptr) != XGU_OK) {
            return "(execute_js failed)";
        }
        frames(2);
        std::lock_guard lock(g_logMutex);
        for (const std::string& line : g_logs) {
            if (const size_t at = line.find(prefix); at != std::string::npos) {
                return line.substr(at + prefix.size());
            }
        }
        std::string all;
        for (const std::string& line : g_logs) {
            all += line + "\n";
        }
        return "(nothing; the log was:\n" + all + ")";
    }

    static size_t count(const std::string& text) {
        std::lock_guard lock(g_logMutex);
        size_t found = 0;
        for (const std::string& line : g_logs) {
            found += line.find(text) != std::string::npos ? 1 : 0;
        }
        return found;
    }

    xgu_view_id a_ = XGU_INVALID_VIEW;
    xgu_view_id b_ = XGU_INVALID_VIEW;
    double clock_ = 0.0;
    int evals_ = 0;
};

TEST_F(StorageTest, LocalStorageOutlivesThePageAndViewsShareIt) {
    load(a_, "localStorage.setItem('volume', 7); localStorage.lang = 'de'; sessionStorage.tab = 'gear';");
    load(a_, ""); // another page in the same view
    EXPECT_EQ(eval(a_, "localStorage.volume + ' ' + localStorage.getItem('lang') + ' ' + localStorage.length"),
              "7 de 2");
    EXPECT_EQ(eval(a_, "sessionStorage.tab"), "gear") << "sessionStorage lasts across reloads of its view";
    ASSERT_EQ(xgu_view_reload(a_), XGU_OK);
    frames(4);
    EXPECT_EQ(eval(a_, "sessionStorage.getItem('tab') + ' ' + localStorage.volume"), "gear 7");

    load(b_, "");
    EXPECT_EQ(eval(b_, "localStorage.volume + ' ' + Object.keys(localStorage).join()"), "7 volume,lang")
        << "one localStorage for every view";
    EXPECT_EQ(eval(b_, "sessionStorage.getItem('tab') + ' ' + sessionStorage.length"), "null 0")
        << "sessionStorage is the view's own";
    EXPECT_EQ(count("kept in memory"), 0u);
}

TEST_F(StorageTest, ItIsWrittenToItsFileAndReadAgain) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const std::filesystem::path file = directory / "game" / "localStorage.bin";
    ASSERT_EQ(xgu_set_local_storage_file(pathText(file).c_str()), XGU_OK);
    load(a_, "localStorage.name = 'Ann \\u{1F600}'; sessionStorage.notOnDisk = '1';");
    ASSERT_TRUE(std::filesystem::exists(file)) << "the first change is written in the frame it was made";
    std::string error;
    std::optional<StorageArea::Entries> entries = xgu::readStorageFile(file, error);
    ASSERT_TRUE(entries) << error;
    ASSERT_EQ(entries->size(), 1u);
    EXPECT_EQ((*entries)[0].second, u"Ann \U0001F600");

    run(a_, "localStorage.name = 'Bo'");
    frames(20); // a third of a second
    entries = xgu::readStorageFile(file, error);
    EXPECT_EQ((*entries)[0].second, u"Ann \U0001F600") << "at most one write a second";
    frames(45);
    entries = xgu::readStorageFile(file, error);
    EXPECT_EQ((*entries)[0].second, u"Bo");

    // The next run of the game: another file in the meantime, then this one again.
    run(a_, "localStorage.level = '3'");
    ASSERT_EQ(xgu_set_local_storage_file(nullptr), XGU_OK);
    xgu_clear_local_storage();
    ASSERT_EQ(xgu_set_local_storage_file(pathText(file).c_str()), XGU_OK);
    load(b_, "");
    EXPECT_EQ(eval(b_, "localStorage.name + ' ' + localStorage.level"), "Bo 3")
        << "what was set last went to the file when the file changed";
    xgu::test::removeTestDirectory(directory);
}

TEST_F(StorageTest, WhatACrashLeftOfAWriteGoesWithTheNextStart) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const auto make = [&directory](const std::string& name) {
        std::ofstream(directory / name) << "half";
        return directory / name;
    };
    const std::filesystem::path left = make("local.bin.999999997.tmp"); // no process has such a number
    const std::vector<std::filesystem::path> kept = {
        make("local.bin." + std::to_string(GetCurrentProcessId()) + ".tmp"), // it may be writing
        make("local.bin.4.tmp"),                                             // the system, which nobody may open
        make("local.bin.tmp"), make("local.bin..tmp"), make("local.bin.999999997.tmp.txt"),
        make("local.bin.999999997a.tmp"), make("other.bin.999999997.tmp"), make("local.bin.broken")};
    LocalStorage storage;
    storage.setFile(directory / "local.bin");
    EXPECT_FALSE(std::filesystem::exists(left));
    for (const std::filesystem::path& file : kept) {
        EXPECT_TRUE(std::filesystem::exists(file)) << file;
    }
    xgu::test::removeTestDirectory(directory);
}

TEST_F(StorageTest, AFileThatCannotBeReadIsPutAside) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const std::filesystem::path file = directory / "localStorage.bin";
    std::ofstream(file, std::ios::binary) << "{\"not\": \"ours\"}";
    ASSERT_EQ(xgu_set_local_storage_file(pathText(file).c_str()), XGU_OK);
    EXPECT_EQ(count("cannot be read (it is not a localStorage file)"), 1u);
    EXPECT_TRUE(std::filesystem::exists(directory / "localStorage.bin.broken"));
    load(a_, "localStorage.fresh = 'yes'");
    xgu_flush_local_storage();
    std::string error;
    EXPECT_TRUE(xgu::readStorageFile(file, error)) << "a new file in its place: " << error;
    xgu::test::removeTestDirectory(directory);
}

// Another program that has the file open, a virus scanner or a second game.
class OpenElsewhere {
public:
    OpenElsewhere(const std::filesystem::path& file, DWORD share)
        : handle_(CreateFileW(file.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, 0, nullptr)) {
        EXPECT_NE(handle_, INVALID_HANDLE_VALUE);
    }
    ~OpenElsewhere() { close(); }
    void close() {
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(std::exchange(handle_, INVALID_HANDLE_VALUE));
        }
    }

private:
    HANDLE handle_;
};

TEST_F(StorageTest, AFileThatIsInUseIsReadLater) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const std::filesystem::path file = directory / "localStorage.bin";
    std::string error;
    ASSERT_TRUE(xgu::writeStorageFile(file, {{u"volume", u"80"}, {u"lang", u"de"}}, error)) << error;
    load(a_, "localStorage.slot = '1'; window.heard = [];"
             "addEventListener('storage', (e) => heard.push(e.key + ' ' + e.oldValue + ' ' + e.newValue));");
    OpenElsewhere scanner(file, 0);
    ASSERT_EQ(xgu_set_local_storage_file(pathText(file).c_str()), XGU_OK);
    EXPECT_EQ(eval(a_, "localStorage.length"), "0") << "neither the old file's nor this one's";
    run(b_, "localStorage.volume ??= '50'; localStorage.fresh = 'yes'");
    frames(200);
    EXPECT_EQ(count("cannot be read now"), 1u) << "said once";

    scanner.close();
    frames(65);
    EXPECT_FALSE(std::filesystem::exists(directory / "localStorage.bin.broken")) << "there is nothing wrong with it";
    EXPECT_EQ(eval(a_, "localStorage.volume + ' ' + localStorage.lang + ' ' + localStorage.fresh"), "80 de yes");
    EXPECT_EQ(eval(a_, "heard.join()"), "volume null 50,fresh null yes,volume 50 80,lang null de");
    xgu_flush_local_storage();
    const std::optional<StorageArea::Entries> entries = xgu::readStorageFile(file, error);
    ASSERT_TRUE(entries) << error;
    EXPECT_EQ(*entries, (StorageArea::Entries{{u"volume", u"80"}, {u"lang", u"de"}, {u"fresh", u"yes"}}));
    xgu::test::removeTestDirectory(directory);
}

TEST_F(StorageTest, AFileThatCannotBePutAsideIsNotWrittenOver) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const std::filesystem::path file = directory / "localStorage.bin";
    std::ofstream(file, std::ios::binary) << "of a newer version";
    OpenElsewhere reader(file, FILE_SHARE_READ);
    ASSERT_EQ(xgu_set_local_storage_file(pathText(file).c_str()), XGU_OK);
    EXPECT_EQ(count("it is not a localStorage file, and it cannot be renamed"), 1u);
    load(a_, "localStorage.fresh = 'yes'");
    reader.close();
    xgu_flush_local_storage();
    std::string kept;
    std::getline(std::ifstream(directory / "localStorage.bin.broken", std::ios::binary), kept);
    EXPECT_EQ(kept, "of a newer version");
    std::string error;
    const std::optional<StorageArea::Entries> entries = xgu::readStorageFile(file, error);
    ASSERT_TRUE(entries) << error;
    EXPECT_EQ(*entries, (StorageArea::Entries{{u"fresh", u"yes"}}));
    xgu::test::removeTestDirectory(directory);
}

TEST_F(StorageTest, ClearingEmptiesAFileThatIsInUseToo) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const std::filesystem::path file = directory / "localStorage.bin";
    std::string error;
    ASSERT_TRUE(xgu::writeStorageFile(file, {{u"volume", u"80"}}, error)) << error;
    OpenElsewhere scanner(file, 0);
    ASSERT_EQ(xgu_set_local_storage_file(pathText(file).c_str()), XGU_OK);
    xgu_clear_local_storage();
    scanner.close();
    xgu_flush_local_storage();
    const std::optional<StorageArea::Entries> entries = xgu::readStorageFile(file, error);
    ASSERT_TRUE(entries) << error;
    EXPECT_TRUE(entries->empty());
    xgu::test::removeTestDirectory(directory);
}

TEST_F(StorageTest, PagesGoOnWhileTheFileIsWritten) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    std::ofstream(directory / "file") << "not a folder";
    ASSERT_EQ(xgu_set_local_storage_file(pathText(directory / "file" / "local.bin").c_str()), XGU_OK);
    LocalStorage::instance().set(0, "", u"k", u"1");

    // Writing fails, and the thread that writes waits in the log until it may go on.
    static std::promise<void>* writing = nullptr;
    static std::promise<void>* goOn = nullptr;
    std::promise<void> writingNow;
    std::promise<void> goOnNow;
    writing = &writingNow;
    goOn = &goOnNow;
    xgu_set_log_callback(
        [](void*, int, const char* message) {
            if (std::string_view(message).find("cannot write") != std::string_view::npos) {
                writing->set_value();
                goOn->get_future().wait();
            }
        },
        nullptr);
    std::thread writer([] { xgu_flush_local_storage(); });
    writingNow.get_future().wait();
    std::future<void> page =
        std::async(std::launch::async, [] { LocalStorage::instance().set(0, "", u"k", u"2"); });
    EXPECT_EQ(page.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    goOnNow.set_value();
    writer.join();
    page.get();
    xgu_set_log_callback(&captureLog, nullptr);

    // What could not be written is not forgotten.
    const std::filesystem::path file = directory / "file" / "local.bin";
    std::filesystem::remove(directory / "file");
    xgu_flush_local_storage();
    std::string error;
    const std::optional<StorageArea::Entries> entries = xgu::readStorageFile(file, error);
    ASSERT_TRUE(entries) << error;
    EXPECT_EQ((*entries)[0].second, u"2");
    ASSERT_EQ(xgu_set_local_storage_file(nullptr), XGU_OK);
    xgu::test::removeTestDirectory(directory);
}

TEST_F(StorageTest, ItIsWrittenBesideTheRuntimeThread) {
    xgu_shutdown(); // the runtime of the fixture has no thread of its own
    xgu_init_desc init{};
    init.struct_size = sizeof(init);
    ASSERT_EQ(xgu_initialize(&init), XGU_OK);
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const std::filesystem::path file = directory / "local.bin";
    ASSERT_EQ(xgu_set_local_storage_file(pathText(file).c_str()), XGU_OK);
    const auto level = [&file] {
        std::string error;
        const std::optional<StorageArea::Entries> entries = xgu::readStorageFile(file, error);
        return entries && !entries->empty() ? (*entries)[0].second : std::u16string();
    };
    const xgu_view_id view = makeView("threaded");
    ASSERT_EQ(xgu_view_load_html(view, "<script>localStorage.level = '1'</script>", nullptr), XGU_OK);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (level() != u"1" && std::chrono::steady_clock::now() < deadline) {
        xgu_tick(clock_ += 1.0 / 60.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    EXPECT_EQ(level(), u"1");
    LocalStorage::instance().set(0, "", u"level", u"2");
    xgu_shutdown();
    EXPECT_EQ(level(), u"2") << "the last change is on the disk when the game is gone";
    xgu::test::removeTestDirectory(directory);
}

TEST_F(StorageTest, WhatAPageSetsWhileTheFileChangesIsInOneOfTheTwo) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    LocalStorage storage;
    storage.setFile(directory / "first.bin");
    constexpr xgu::ViewId kListener = 1;
    storage.takeChanges(kListener);
    std::atomic<int> count{0};
    std::thread page([&] {
        for (bool same = true; same; ++count) {
            const std::string text = std::to_string(count + 1);
            storage.set(0, "", u"count", std::u16string(text.begin(), text.end()));
            // Without an old value it is the first change since the new file, which is empty.
            same = count == 0 || storage.takeChanges(kListener).back().oldValue.has_value();
        }
    });
    while (count < 10) {
        std::this_thread::yield();
    }
    storage.setFile(directory / "second.bin");
    page.join();
    storage.flush();

    const auto countIn = [&directory](const char* name) {
        std::string error;
        const std::optional<StorageArea::Entries> entries = xgu::readStorageFile(directory / name, error);
        std::string text;
        for (const char16_t digit : entries && !entries->empty() ? (*entries)[0].second : std::u16string()) {
            text.push_back(static_cast<char>(digit));
        }
        return text;
    };
    EXPECT_EQ(countIn("second.bin"), std::to_string(count));
    EXPECT_EQ(countIn("first.bin"), std::to_string(count - 1));
    xgu::test::removeTestDirectory(directory);
}

TEST_F(StorageTest, AnExceptionWhileItIsWrittenIsOneFailedWrite) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    std::ofstream(directory / "file") << "not a folder";
    // Half of a surrogate pair: the system takes it, but the warning that the file cannot
    // be written has no UTF-8 for it, which is an exception.
    const std::filesystem::path file = directory / "file" / std::wstring(1, wchar_t{0xD800});
    LocalStorage storage;
    storage.setFile(file);
    storage.set(0, "", u"k", u"1");
    double now = 1.0;
    storage.saveIfDue(now, LocalStorage::Where::OtherThread);
    const auto waitFor = [](const auto& condition) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!condition() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return condition();
    };
    EXPECT_TRUE(waitFor([] { return count("localStorage") > 0; }));

    std::filesystem::remove(directory / "file");
    std::string error;
    EXPECT_TRUE(waitFor([&] {
        storage.saveIfDue(now += 1.0, LocalStorage::Where::OtherThread);
        return xgu::readStorageFile(file, error).has_value();
    })) << "it is tried again";
    storage.flush();
    xgu::test::removeTestDirectory(directory);
}

TEST_F(StorageTest, TooMuchTextIsRefused) {
    load(a_, "localStorage.small = 'kept';"
             "const big = 'x'.repeat(5000000);"
             "try { localStorage.setItem('big', big); window.thrown = 'no'; }"
             "catch (e) { window.thrown = e.name + ' ' + /exceeded the quota/.test(e.message); }"
             "try { localStorage.small = big; } catch (e) { window.thrown += ' ' + e.name; }");
    EXPECT_EQ(eval(a_, "thrown"), "QuotaExceededError true QuotaExceededError");
    EXPECT_EQ(eval(a_, "localStorage.small + ' ' + localStorage.getItem('big')"), "kept null");
    EXPECT_EQ(eval(a_, "(sessionStorage.setItem('s', 'y'.repeat(4999999)), sessionStorage.s.length)"), "4999999")
        << "sessionStorage has a quota of its own";
}

TEST_F(StorageTest, OtherViewsHearOfChanges) {
    const char* listen = "window.heard = [];"
                         "addEventListener('storage', function (e) {"
                         "  heard.push([e.key, e.oldValue, e.newValue, e.url, e.storageArea === localStorage,"
                         "              e instanceof StorageEvent, this === window].join('|'));"
                         "  window.sameUrl = e.url === document.URL;"
                         "});";
    load(a_, listen);
    load(b_, std::string(listen) + "window.handled = 0; window.onstorage = () => handled++;");
    run(a_, "localStorage.k = '1'; localStorage.k = '1'; localStorage.setItem('k', '2');"
            "localStorage.removeItem('k'); localStorage.removeItem('k');"
            "localStorage.other = 'x'; localStorage.clear(); localStorage.clear();"
            "sessionStorage.s = 'not told';");
    EXPECT_EQ(eval(b_, "heard.join(' / ')"), "k||1|file:///|true|true|true / k|1|2|file:///|true|true|true / "
                                             "k|2||file:///|true|true|true / other||x|file:///|true|true|true / "
                                             "|||file:///|true|true|true")
        << "what did not change is not told";
    EXPECT_EQ(eval(b_, "handled + ' ' + sameUrl"), "5 true") << "the URL of the page that made it";
    EXPECT_EQ(eval(a_, "heard.length"), "0") << "the page that made the change is not told";

    run(b_, "localStorage.back = 'y'");
    xgu_clear_local_storage();
    frames(2);
    EXPECT_EQ(eval(a_, "heard.join(' / ')"), "back||y|file:///|true|true|true / ||||true|true|true")
        << "the host clears it for every page";
    EXPECT_EQ(eval(a_, "new StorageEvent('storage', {key: 'k'}).key + ' ' + new StorageEvent('x').oldValue"), "k null");
}

} // namespace
