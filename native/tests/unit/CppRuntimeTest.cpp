#include "core/CppRuntime.h"

#include <gtest/gtest.h>

namespace {

using xgu::cppRuntimeProblem;
using xgu::FileVersion;

const std::string kPath = "C:\\Game\\msvcp140.dll";

TEST(CppRuntimeTest, ANewEnoughOneIsNoProblem) {
    for (const FileVersion& good : {FileVersion{14, 38, 33135}, {14, 38, 0}, {14, 51, 36247}, {15, 0, 0}}) {
        EXPECT_EQ(cppRuntimeProblem(good, kPath), "") << good.major << "." << good.minor;
    }
    EXPECT_EQ(cppRuntimeProblem({}, kPath), "") << "a version that cannot be read stops nobody";
    EXPECT_EQ(cppRuntimeProblem(), "") << "the one these tests run with";
}

TEST(CppRuntimeTest, AnOldOneIsNamedWithTheRemedy) {
    for (const FileVersion& old : {FileVersion{14, 36, 32532}, {14, 0, 24212}, {12, 0, 40664}}) {
        const std::string problem = cppRuntimeProblem(old, kPath);
        const std::string version =
            std::to_string(old.major) + "." + std::to_string(old.minor) + "." + std::to_string(old.build);
        for (const std::string& part : {version, kPath, std::string("14.38 or newer"), std::string("vc_redist.x64.exe"),
                                        std::string("vcruntime140_1.dll")}) {
            EXPECT_NE(problem.find(part), std::string::npos) << part << " in: " << problem;
        }
    }
}

} // namespace
