using System.IO;
using UnityEditor;
using UnityEditor.Build;
using UnityEngine;

namespace Xploit.GameUI.Editor
{
    /// <summary>
    /// Ships V8's ICU data with a player. Unity copies only the DLLs out of
    /// Plugins, and without icudtl.dat next to them no script runs in the build.
    /// The file goes to StreamingAssets/XploitGameUI, the first place the runtime
    /// looks (see <see cref="HtmlViewManager"/>); the project's own
    /// StreamingAssets folder is not touched.
    /// </summary>
    sealed class RuntimeDataBuildProcessor : BuildPlayerProcessor
    {
        const string FileName = "icudtl.dat";
        // From Plugins/x86_64/icudtl.dat.meta, so the package may live anywhere.
        const string AssetGuid = "6f88944c082eac64583daeb94fa68e14";

        public override int callbackOrder => 0;

        public override void PrepareForBuild(BuildPlayerContext buildPlayerContext)
        {
            if (buildPlayerContext.BuildPlayerOptions.target != BuildTarget.StandaloneWindows64)
            {
                return; // the runtime exists for Windows x64 only
            }
            var destination = HtmlViewManager.RuntimeDataDirectoryName + "/" + FileName;
            if (File.Exists(Path.Combine(Application.streamingAssetsPath, destination)))
            {
                return; // the project ships the file itself
            }
            var source = FindIcuData();
            if (source == null)
            {
                Debug.LogWarning($"[xploit_game_ui] {FileName} is missing from the package's Plugins/x86_64 folder: " +
                                 "JavaScript will not run in this build");
                return;
            }
            buildPlayerContext.AddAdditionalPathToStreamingAssets(source, destination);
        }

        /// <summary>Full path of the package's icudtl.dat, or null.</summary>
        internal static string FindIcuData()
        {
            var assetPath = AssetDatabase.GUIDToAssetPath(AssetGuid);
            if (string.IsNullOrEmpty(assetPath))
            {
                return null;
            }
            var path = Path.GetFullPath(FileUtil.GetPhysicalPath(assetPath));
            return File.Exists(path) ? path : null;
        }
    }
}
