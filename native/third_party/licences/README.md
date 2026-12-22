# Licence texts of the prebuilt binaries

The V8 DLLs come from a NuGet package that carries no licence text, so the texts are
kept here. `tools/package.ps1` puts them into `Third Party Licences.md`, next to those
of the libraries that vcpkg builds, which bring their own.

| File | Covers |
|---|---|
| `v8.txt` | `v8.dll`, `v8_libbase.dll`, `v8_libplatform.dll`: V8's `LICENSE` and the small libraries compiled into it |
| `v8-abseil.txt` | `third_party_abseil-cpp_absl.dll` |
| `v8-icu.txt` | `icuuc.dll`, `third_party_icu_icui18n.dll`, `icudtl.dat` |
| `v8-zlib.txt` | `third_party_zlib.dll`, Chromium's copy of zlib |

The texts are those that Chromium and Node.js publish for the same components. FP16 and
fast_float are header-only and leave no trace in a DLL; they are listed because V8 uses
them, not because this build was seen to.

A new V8 version, or a new DLL, means a look at this folder. `package.ps1` stops when a
file in `Plugins/x86_64` has no licence assigned to it.
