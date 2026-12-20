using System.IO;
using NUnit.Framework;
using UnityEditor;
using UnityEngine;
using Xploit.GameUI.Editor;

namespace Xploit.GameUI.EditorTests
{
    /// <summary>What a player build needs from the package and would silently lose.</summary>
    public class PackageContentTests
    {
        [Test]
        public void TheShadersAreBuiltIntoAPlayer()
        {
            // Shader.Find is the only thing that refers to them, so nothing but a
            // Resources folder brings them along.
            Assert.IsNotNull(Resources.Load<Shader>("RawImagePremultiplied"));
            Assert.IsNotNull(Resources.Load<Shader>("WorldPremultiplied"));
            Assert.IsNotNull(Resources.Load<Shader>("PageTexture"));
            Assert.IsNotNull(Shader.Find("XploitGameUI/RawImagePremultiplied"));
            Assert.IsNotNull(Shader.Find("XploitGameUI/WorldPremultiplied"));
            Assert.IsNotNull(Shader.Find("Hidden/XploitGameUI/PageTexture"));
        }

        [Test]
        public void TheIcuDataIsFound()
        {
            var path = RuntimeDataBuildProcessor.FindIcuData();
            Assert.IsNotNull(path, "Plugins/x86_64/icudtl.dat: run tools/build.ps1");
            Assert.AreEqual("icudtl.dat", Path.GetFileName(path));
            Assert.Greater(new FileInfo(path).Length, 1000000);
        }
    }
}
