using System;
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

        [Test]
        public void ThisLibraryIsTheOneOfThePackage()
        {
            Assert.IsTrue(NativeLibrary.IsAvailable);
            StringAssert.IsMatch(@"^\d+\.\d+\.\d+", HtmlViewManager.NativeVersion);
        }
    }
}
