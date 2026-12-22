#include "core/CppRuntime.h"

#include <windows.h>

#include <cstring>
#include <filesystem>
#include <iterator>
#include <string_view>

namespace xgu {
namespace {

std::string pathOfModule(HMODULE module) {
    wchar_t path[MAX_PATH * 2];
    const DWORD length = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    const std::u8string utf8 = std::filesystem::path(std::wstring_view(path, length)).u8string();
    return {utf8.begin(), utf8.end()};
}

// From the version resource of the loaded module, which is what runs, whatever lies on
// the disk by now. All zero when there is none.
FileVersion versionOfModule(HMODULE module) {
    // VS_VERSIONINFO: three words and the key "VS_VERSION_INFO", aligned to 32 bits.
    constexpr size_t kFixedInfoOffset = 40;
    const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(VS_VERSION_INFO), RT_VERSION);
    const HGLOBAL loaded = resource ? LoadResource(module, resource) : nullptr;
    const auto* bytes = loaded ? static_cast<const char*>(LockResource(loaded)) : nullptr;
    VS_FIXEDFILEINFO info{};
    if (!bytes || SizeofResource(module, resource) < kFixedInfoOffset + sizeof(info)) {
        return {};
    }
    std::memcpy(&info, bytes + kFixedInfoOffset, sizeof(info));
    if (info.dwSignature != VS_FFI_SIGNATURE) {
        return {};
    }
    return {HIWORD(info.dwFileVersionMS), LOWORD(info.dwFileVersionMS), HIWORD(info.dwFileVersionLS)};
}

} // namespace

std::string cppRuntimeProblem(const FileVersion& found, const std::string& path) {
    constexpr unsigned kMajor = 14;
    constexpr unsigned kMinor = 38;
    const bool known = found.major != 0 || found.minor != 0;
    if (!known || found.major > kMajor || (found.major == kMajor && found.minor >= kMinor)) {
        return {};
    }
    const std::string needed = std::to_string(kMajor) + "." + std::to_string(kMinor);
    return "the Visual C++ runtime of this process is " + std::to_string(found.major) + "." +
           std::to_string(found.minor) + "." + std::to_string(found.build) + " (" + path + "). It has to be " + needed +
           " or newer, an older one crashes at the first page, so no page is shown. Install vc_redist.x64.exe " +
           needed + " or newer, or put msvcp140.dll, msvcp140_atomic_wait.dll, vcruntime140.dll and "
           "vcruntime140_1.dll of such a version next to the .exe";
}

std::string cppRuntimeProblem() {
    const HMODULE module = GetModuleHandleW(L"msvcp140.dll");
    return module ? cppRuntimeProblem(versionOfModule(module), pathOfModule(module)) : std::string();
}

} // namespace xgu
