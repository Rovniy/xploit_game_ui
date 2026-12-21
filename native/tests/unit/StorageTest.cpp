// localStorage and sessionStorage: what lasts across reloads, what views share,
// the file that keeps localStorage, and the storage event.

#include "core/Storage.h"

#include "TestDirectory.h"
#include "core/Runtime.h"
#include "render/RenderSystem.h"

#include <xploit_game_ui/xgu.h>

#include <gtest/gtest.h>

#include <fstream>
#include <mutex>
#include <string>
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

TEST(StorageFile, KeepsTheTextAsItIs) {
    const std::filesystem::path directory = xgu::test::testDirectory("storage");
    const std::filesystem::path file = directory / "deep" / "local.bin";
    StorageArea::Entries entries = {
        {u"emoji", u"\U0001F600 \u00e9"}, {u"lone", std::u16string(1, u'\xD800')}, {u"", u""}};
    std::string error;
    ASSERT_TRUE(xgu::writeStorageFile(file, entries, error)) << error;
    EXPECT_FALSE(std::filesystem::exists(directory / "deep" / "local.bin.tmp"));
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
