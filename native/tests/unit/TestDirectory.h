#pragma once

// A folder of files for one test. ctest runs every test in a process of its
// own, many at a time with -j, so a folder with a fixed name would be filled
// by one test while another removes it. The name of the test keeps them apart.

#include <gtest/gtest.h>

#include <cctype>
#include <filesystem>
#include <string>
#include <system_error>

namespace xgu::test {

// <temp>/xgu_tests/<suite>.<test>/<name>, made empty. The folder above it is
// the test's own as well, so a file "outside the root" does not meet another
// test's either.
inline std::filesystem::path testDirectory(const char* name) {
    std::string test = "no_test";
    if (const ::testing::TestInfo* info = ::testing::UnitTest::GetInstance()->current_test_info()) {
        test = std::string(info->test_suite_name()) + "." + info->name();
    }
    for (char& c : test) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' && c != '-') {
            c = '_'; // a parameterised test has a slash in its name
        }
    }
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / "xgu_tests" / test / name;
    std::error_code ignored;
    std::filesystem::remove_all(directory.parent_path(), ignored);
    std::filesystem::create_directories(directory);
    return directory;
}

// Removes what testDirectory made, the test's own folder included.
inline void removeTestDirectory(const std::filesystem::path& directory) {
    std::error_code ignored;
    std::filesystem::remove_all(directory.parent_path(), ignored);
}

} // namespace xgu::test
