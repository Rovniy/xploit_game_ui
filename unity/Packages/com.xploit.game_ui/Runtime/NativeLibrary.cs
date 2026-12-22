using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using UnityEngine;

namespace Xploit.GameUI
{
    /// <summary>
    /// Whether xploit_game_ui.dll can be used. A library that does not load throws from
    /// every call, with a message that names neither the reason nor what to do, and the
    /// machine it happens on is most often a player's.
    /// </summary>
    internal static class NativeLibrary
    {
        static bool? s_available;

        /// <summary>Asked before the first native call. Logs one error when the answer is no.</summary>
        public static bool IsAvailable
        {
            get
            {
                s_available ??= Load();
                return s_available.Value;
            }
        }

        static bool Load()
        {
            string version;
            try
            {
                version = Native.Version();
            }
            catch (Exception error) when (error is DllNotFoundException || error is BadImageFormatException ||
                                          error is EntryPointNotFoundException)
            {
                Debug.LogError("[xploit_game_ui] " + Explain(error, Application.platform, IntPtr.Size == 8, MissingSystemLibraries()));
                return false;
            }
#if UNITY_EDITOR
            var package = UnityEditor.PackageManager.PackageInfo.FindForAssembly(typeof(NativeLibrary).Assembly);
            if (package != null && DescribeMismatch(version, package.version) is string mismatch)
            {
                Debug.LogWarning("[xploit_game_ui] " + mismatch);
            }
#endif
            return true;
        }

        internal static string Explain(Exception error, RuntimePlatform platform, bool is64Bit, IReadOnlyList<string> missing)
        {
            const string nothing = "No HTML view can be shown: ";
            var details = $" ({error.GetType().Name}: {error.Message})";
            if (platform != RuntimePlatform.WindowsEditor && platform != RuntimePlatform.WindowsPlayer)
            {
                return $"{nothing}the package runs on Windows x64, and this is {platform}.{details}";
            }
            if (!is64Bit || error is BadImageFormatException)
            {
                return nothing + "xploit_game_ui.dll is a 64-bit library, and this is not a 64-bit x64 process. Set " +
                       "Architecture to Intel 64-bit in the build settings." + details;
            }
            if (missing.Count > 0)
            {
                return $"{nothing}Windows does not find {string.Join(", ", missing)}, which the native libraries need. They " +
                       "belong to the Microsoft Visual C++ runtime (x64), 14.38 or newer. Install it with the game: run " +
                       "vc_redist.x64.exe from its installer, or put the files next to the .exe. Builds made with Unity " +
                       "6.7 or newer have them." + details;
            }
            return platform == RuntimePlatform.WindowsEditor
                ? nothing + "xploit_game_ui.dll was not loaded from Plugins/x86_64 of the package. The repository does not " +
                  "contain the native libraries: install the package from a release, or build them with " +
                  "tools/build.ps1." + details
                : nothing + "xploit_game_ui.dll was not loaded from Plugins/x86_64 in the data folder of the game. It is " +
                  "missing there, or something such as an antivirus holds it back." + details;
        }

        /// <summary>What is wrong when the DLL is not the one of the package; null when it is.</summary>
        internal static string DescribeMismatch(string library, string package) =>
            library == package
                ? null
                : $"the loaded xploit_game_ui.dll is version {library}, and the package is {package}. The editor keeps a " +
                  "library until it closes: restart the editor.";

        // The part of the Visual C++ runtime that the DLLs of the package import.
        static readonly string[] s_systemLibraries =
        {
            "msvcp140.dll", "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll",
        };

        static List<string> MissingSystemLibraries()
        {
            var missing = new List<string>();
#if UNITY_STANDALONE_WIN || UNITY_EDITOR_WIN
            foreach (var library in s_systemLibraries)
            {
                if (LoadLibraryW(library) == IntPtr.Zero)
                {
                    missing.Add(library);
                }
            }
#endif
            return missing;
        }

#if UNITY_STANDALONE_WIN || UNITY_EDITOR_WIN
        [DllImport("kernel32", CharSet = CharSet.Unicode, ExactSpelling = true)]
        static extern IntPtr LoadLibraryW(string name);
#endif

#if UNITY_EDITOR
        internal static void ResetStatics() => s_available = null; // see StaticState: each session is told again
#endif
    }
}
