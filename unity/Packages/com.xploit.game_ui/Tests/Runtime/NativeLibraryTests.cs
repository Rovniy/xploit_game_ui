using System;
using System.IO;
using NUnit.Framework;
using UnityEngine;

namespace Xploit.GameUI.Tests
{
    /// <summary>What a developer or a player reads when the native runtime does not load.</summary>
    public class NativeLibraryTests
    {
        static readonly string[] s_none = Array.Empty<string>();

        [Test]
        public void AMissingRuntimeOfVisualCIsNamed()
        {
            var text = NativeLibrary.Explain(new DllNotFoundException("xploit_game_ui"), RuntimePlatform.WindowsPlayer, true,
                new[] { "msvcp140.dll", "vcruntime140_1.dll" });
            StringAssert.Contains("msvcp140.dll, vcruntime140_1.dll", text);
            StringAssert.Contains("Visual C++ runtime (x64), 14.38", text);
            StringAssert.Contains("vc_redist.x64.exe", text);
        }

        [Test]
        public void AMissingFileIsSoughtWhereItBelongs()
        {
            var error = new DllNotFoundException("xploit_game_ui");
            StringAssert.Contains("data folder of the game",
                NativeLibrary.Explain(error, RuntimePlatform.WindowsPlayer, true, s_none));
            StringAssert.Contains("install the package from a release",
                NativeLibrary.Explain(error, RuntimePlatform.WindowsEditor, true, s_none));
        }

        [Test]
        public void TheWrongMachineIsNamed()
        {
            StringAssert.Contains("Intel 64-bit",
                NativeLibrary.Explain(new BadImageFormatException(), RuntimePlatform.WindowsPlayer, true, s_none));
            StringAssert.Contains("this is OSXEditor",
                NativeLibrary.Explain(new DllNotFoundException(), RuntimePlatform.OSXEditor, true, s_none));
        }

        [Test]
        public void AnOlderLibraryThanThePackageAsksForARestart()
        {
            Assert.IsNull(NativeLibrary.DescribeMismatch("0.18.0", "0.18.0"));
            StringAssert.Contains("version 0.17.0, and the package is 0.18.0", NativeLibrary.DescribeMismatch("0.17.0", "0.18.0"));
            StringAssert.Contains("restart the editor", NativeLibrary.DescribeMismatch("0.17.0", "0.18.0"));
        }

#if UNITY_EDITOR_WIN
        [System.Runtime.InteropServices.DllImport("kernel32", CharSet = System.Runtime.InteropServices.CharSet.Unicode,
            ExactSpelling = true)]
        static extern IntPtr LoadLibraryW(string path);

        [System.Runtime.InteropServices.DllImport("kernel32", ExactSpelling = true)]
        static extern bool FreeLibrary(IntPtr module);

        [Test]
        public void ASecondLibraryAfterAnUpdateIsFound()
        {
            Assert.IsTrue(NativeLibrary.IsAvailable);
            var loaded = NativeLibrary.LoadedCopies();
            Assert.AreEqual(1, loaded.Count, string.Join(", ", loaded));
            Assert.IsNull(NativeLibrary.DescribeCopies(loaded));

            // Any library will do, because it is the name that counts.
            var directory = Path.Combine(Path.GetTempPath(), "xploit_game_ui " + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(directory);
            var path = Path.Combine(directory, "xploit_game_ui.dll");
            File.Copy(Path.Combine(Path.GetDirectoryName(loaded[0]), "third_party_zlib.dll"), path);
            var module = LoadLibraryW(path);
            try
            {
                Assert.AreNotEqual(IntPtr.Zero, module);
                var both = NativeLibrary.LoadedCopies();
                Assert.AreEqual(2, both.Count);
                var text = NativeLibrary.DescribeCopies(both);
                StringAssert.Contains("until the editor is restarted", text);
                StringAssert.Contains(loaded[0], text);
                StringAssert.Contains(path, text);
            }
            finally
            {
                FreeLibrary(module);
                Directory.Delete(directory, true);
            }
        }
#endif

        [Test]
        public void ThisLibraryIsTheOneOfThePackage()
        {
            Assert.IsTrue(NativeLibrary.IsAvailable);
            StringAssert.IsMatch(@"^\d+\.\d+\.\d+", HtmlViewManager.NativeVersion);
        }
    }
}
