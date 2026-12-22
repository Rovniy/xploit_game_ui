#pragma once

#include <string>

namespace xgu {

struct FileVersion {
    unsigned major = 0;
    unsigned minor = 0;
    unsigned build = 0;
};

// Why nothing can run with this msvcp140.dll, for the log; empty when it can, and when
// the version is not known (all zero). A game may bring an old one, or find it on the
// machine: V8, and the ICU that Skia breaks lines with, crash at their first lock then.
std::string cppRuntimeProblem(const FileVersion& found, const std::string& path);

// The same for the msvcp140.dll that this process has loaded.
std::string cppRuntimeProblem();

} // namespace xgu
