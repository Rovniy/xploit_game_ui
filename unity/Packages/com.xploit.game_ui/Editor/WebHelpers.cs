using System.IO;
using UnityEditor;
using UnityEngine;

namespace Xploit.GameUI.Editor
{
    /// <summary>
    /// Window ▸ Xploit ▸ Copy Page Types and Browser Mock: puts the TypeScript types of
    /// the bridge and the stand-in for it that runs in a browser into a web project.
    /// They live in the package's Web~ folder, which Unity does not show.
    /// </summary>
    static class WebHelpers
    {
        internal static readonly string[] Files = { "xploit-game-ui.d.ts", "unity-mock.d.ts", "unity-mock.js" };

        [MenuItem("Window/Xploit/Copy Page Types and Browser Mock...")]
        static void CopyFromMenu()
        {
            var folder = EditorUtility.SaveFolderPanel("Copy the types of the bridge and the browser mock to", "", "");
            if (string.IsNullOrEmpty(folder))
            {
                return;
            }
            CopyTo(folder);
            Debug.Log($"[xploit_game_ui] {string.Join(", ", Files)} copied to {folder}");
            EditorUtility.RevealInFinder(Path.Combine(folder, Files[0]));
        }

        /// <summary>The Web~ folder of the installed package.</summary>
        internal static string SourceFolder
        {
            get
            {
                var package = UnityEditor.PackageManager.PackageInfo.FindForAssembly(typeof(HtmlView).Assembly);
                return Path.Combine(package != null ? package.resolvedPath : "Packages/com.xploit.game_ui", "Web~");
            }
        }

        /// <summary>Copies the files into the folder, over what is there.</summary>
        internal static void CopyTo(string folder)
        {
            Directory.CreateDirectory(folder);
            foreach (var name in Files)
            {
                File.Copy(Path.Combine(SourceFolder, name), Path.Combine(folder, name), true);
            }
        }
    }
}
