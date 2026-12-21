using System.Collections;
using System.IO;
using System.Text.RegularExpressions;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;
using UnityEngine.UI;
using Xploit.GameUI.Editor;

namespace Xploit.GameUI.EditorTests
{
    /// <summary>
    /// A page is loaded again when a file in its folder changes, in Play Mode.
    /// Needs a real editor: in batch mode the test runner does not enter Play Mode.
    /// </summary>
    public class LiveReloadTests
    {
        const string Folder = "UI/__live_reload__";

        static string FolderOnDisk => Path.Combine(Application.streamingAssetsPath, Folder);

        [Test]
        public void AChangeInTheFolderOfThePageOrBelowCounts()
        {
            Assert.IsTrue(LiveReload.Affects("UI/Menu/index.html", "UI/Menu/index.html"));
            Assert.IsTrue(LiveReload.Affects("UI/Menu/index.html", "UI/Menu/assets/app.js"));
            Assert.IsTrue(LiveReload.Affects("UI/Menu/index.html", "ui/menu/style.css"), "Windows paths");
            Assert.IsTrue(LiveReload.Affects("UI/My%20Menu/index.html?v=2#top", "UI/My Menu/app.js"));
            Assert.IsTrue(LiveReload.Affects("index.html", "UI/hud/app.js"), "a page at the root sees everything");
            Assert.IsTrue(LiveReload.Affects("UI/Menu/index.html", LiveReload.Everything));
        }

        [Test]
        public void AChangeElsewhereOrToAPageFromMemoryDoesNot()
        {
            Assert.IsFalse(LiveReload.Affects("UI/Menu/index.html", "UI/Menus/app.js"));
            Assert.IsFalse(LiveReload.Affects("UI/Menu/index.html", "UI/fonts/a.ttf"));
            Assert.IsFalse(LiveReload.Affects(null, "UI/Menu/app.js"), "LoadHtml");
        }

        [Test]
        public void PathsAreTakenRelativeToTheRoot()
        {
            Assert.AreEqual("UI/Menu/app.js", LiveReload.RelativePath(@"C:\Game\Assets\StreamingAssets",
                                                                       @"C:\Game\Assets\StreamingAssets\UI\Menu\app.js"));
            Assert.IsNull(LiveReload.RelativePath(@"C:\Game\Assets\StreamingAssets", @"C:\Game\Assets\Other.cs"));
        }

        [TearDown]
        public void TearDown()
        {
            if (Directory.Exists(FolderOnDisk))
            {
                Directory.Delete(FolderOnDisk, true);
            }
            File.Delete(FolderOnDisk + ".meta");
        }

        // Entering Play Mode reloads the domain, which keeps the place in this
        // method but none of its variables, nor what its lambdas hold: what comes
        // after it is a method of its own. The setting is the user's own, so the
        // test only reads it.
        [UnityTest]
        public IEnumerator ThePageIsLoadedAgainWhenItsScriptChanges()
        {
            if (!LiveReload.Enabled)
            {
                Assert.Ignore("Reload Pages On Change is turned off in this editor");
            }
            Directory.CreateDirectory(FolderOnDisk);
            File.WriteAllText(Path.Combine(FolderOnDisk, "index.html"),
                              "<html><body><script src=\"app.js\"></script></body></html>");
            File.WriteAllText(Path.Combine(FolderOnDisk, "app.js"), "console.log('live version 1');");

            yield return new EnterPlayMode();
            yield return ChangeTheScriptInPlayMode();
            yield return new ExitPlayMode();
            Assert.IsFalse(LiveReload.Watching, "leaving Play Mode stops it");
        }

        static IEnumerator ChangeTheScriptInPlayMode()
        {
            yield return WaitFor(() => LiveReload.Watching, "Play Mode starts the watcher");
            var canvas = new GameObject("Canvas", typeof(Canvas));
            var go = new GameObject("live", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            go.transform.SetParent(canvas.transform, false);
            var reloads = 0;
            Application.LogCallback count = (text, _, _) => reloads += text.Contains("loading the page again") ? 1 : 0;
            Application.logMessageReceived += count;
            go.AddComponent<HtmlView>().Load(Folder + "/index.html");
            yield return Until(@"live version 1");
            var quiet = Time.realtimeSinceStartup + 1f;
            while (Time.realtimeSinceStartup < quiet)
            {
                yield return null;
            }
            Application.logMessageReceived -= count;
            Assert.AreEqual(0, reloads, "the files were written before the page was loaded, so it has them");

            File.WriteAllText(Path.Combine(FolderOnDisk, "app.js"), "console.log('live version 2');");
            yield return Until(@"live version 2");
        }

        static IEnumerator WaitFor(System.Func<bool> done, string what)
        {
            var until = Time.realtimeSinceStartup + 10f;
            while (!done() && Time.realtimeSinceStartup < until)
            {
                yield return null;
            }
            Assert.IsTrue(done(), what);
        }

        static IEnumerator Until(string pattern)
        {
            var regex = new Regex(pattern);
            var seen = false;
            Application.LogCallback note = (text, _, _) => seen |= regex.IsMatch(text);
            Application.logMessageReceived += note;
            var until = Time.realtimeSinceStartup + 10f;
            while (!seen && Time.realtimeSinceStartup < until)
            {
                yield return null;
            }
            Application.logMessageReceived -= note;
            Assert.IsTrue(seen, "no log matching " + pattern);
        }
    }
}
