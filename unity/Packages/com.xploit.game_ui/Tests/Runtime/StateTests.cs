using System.Collections;
using System.Collections.Generic;
using System.IO;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;
using UnityEngine.UI;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// SetState: values the page reads as Unity.state and hears of with Unity.watch.
    /// </summary>
    public class StateTests
    {
        const int SettleFrames = 12;
        const string TestDirectory = "UI/__state__";

        string m_directory;
        GameObject m_object;
        readonly List<string> m_seen = new List<string>();

        [SetUp]
        public void SetUp()
        {
            m_directory = Path.Combine(Application.streamingAssetsPath, TestDirectory);
            Directory.CreateDirectory(m_directory);
            m_seen.Clear();
            // The page tells what it sees, as text, so that undefined is told too.
            File.WriteAllText(Path.Combine(m_directory, "index.html"), "<script src=\"./app.js\"></script>");
            File.WriteAllText(Path.Combine(m_directory, "app.js"),
                "const show = v => v === undefined ? 'none' : JSON.stringify(v);" +
                "Unity.emit('first', show(Unity.state.gold));" +
                "Unity.watch('gold', v => Unity.emit('seen', show(v)));");
        }

        [TearDown]
        public void TearDown()
        {
            HtmlViewManager.RemoveState("gold");
            if (m_object != null)
            {
                Object.Destroy(m_object);
            }
            if (Directory.Exists(m_directory))
            {
                Directory.Delete(m_directory, true);
            }
            var meta = m_directory + ".meta";
            if (File.Exists(meta))
            {
                File.Delete(meta);
            }
        }

        // An inactive view, not created yet.
        HtmlView MakeView()
        {
            m_object = new GameObject("HtmlView", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            m_object.SetActive(false);
            var view = m_object.AddComponent<HtmlView>();
            view.SizeFromRectTransform = false;
            view.Size = new Vector2Int(64, 64);
            view.DrawTestFrameOnEnable = false;
            view.On("seen", e => m_seen.Add(e.Args.GetString(0)));
            view.On("first", e => m_seen.Add("first " + e.Args.GetString(0)));
            return view;
        }

        HtmlView OpenView()
        {
            var view = MakeView();
            m_object.SetActive(true);
            Assert.IsTrue(view.IsCreated, "native view was not created");
            view.Load(TestDirectory + "/index.html");
            return view;
        }

        [UnityTest]
        public IEnumerator AValueSetBeforeTheViewIsCreatedIsThereForItsFirstScript()
        {
            var view = MakeView();
            view.SetState("gold", new Dictionary<string, object> { { "coins", 12 } });
            m_object.SetActive(true);
            view.Load(TestDirectory + "/index.html");
            yield return TestFrames.Settle(SettleFrames);

            CollectionAssert.AreEqual(new[] { "first {\"coins\":12}", "{\"coins\":12}" }, m_seen);
        }

        [UnityTest]
        public IEnumerator TheWatchersHearOfWhatChanged()
        {
            var view = OpenView();
            yield return TestFrames.Settle(SettleFrames);
            view.SetState("gold", 1);
            yield return TestFrames.Settle(SettleFrames);
            view.SetState("gold", 1); // the same: no news
            view.SetState("gold", 2);
            view.SetState("gold", 3);
            yield return TestFrames.Settle(SettleFrames);
            view.RemoveState("gold");
            yield return TestFrames.Settle(SettleFrames);

            // 2 is told only when the page had a frame between the two calls, which
            // the native tests rule out; it never is here, but the frames of the page
            // run on a thread of their own.
            m_seen.Remove("2");
            CollectionAssert.AreEqual(new[] { "first none", "none", "1", "3", "none" }, m_seen);
        }

        [UnityTest]
        public IEnumerator TheManagersStateGoesToEveryViewAndAViewsOwnWins()
        {
            HtmlViewManager.SetState("gold", 5);
            var view = OpenView();
            yield return TestFrames.Settle(SettleFrames);
            view.SetState("gold", 7);
            yield return TestFrames.Settle(SettleFrames);
            HtmlViewManager.SetState("gold", 6); // hidden by the view's own
            yield return TestFrames.Settle(SettleFrames);
            view.RemoveState("gold");
            yield return TestFrames.Settle(SettleFrames);
            HtmlViewManager.RemoveState("gold");
            yield return TestFrames.Settle(SettleFrames);

            CollectionAssert.AreEqual(new[] { "first 5", "5", "7", "6", "none" }, m_seen);
        }

        [UnityTest]
        public IEnumerator TheStateOutlivesTheDocumentAndTheNativeView()
        {
            var view = MakeView();
            view.SetState("gold", "a");
            m_object.SetActive(true);
            view.Load(TestDirectory + "/index.html");
            yield return TestFrames.Settle(SettleFrames);
            m_seen.Clear();
            view.Load(TestDirectory + "/index.html");
            yield return TestFrames.Settle(SettleFrames);
            m_object.SetActive(false); // destroys the native view
            m_object.SetActive(true); // and loads the document again in a new one
            yield return TestFrames.Settle(SettleFrames);

            CollectionAssert.AreEqual(new[] { "first \"a\"", "\"a\"", "first \"a\"", "\"a\"" }, m_seen);
        }

        [Test]
        public void AnEmptyKeyIsAnError()
        {
            var view = MakeView();
            LogAssert.Expect(LogType.Error, "[xploit_game_ui] SetState: the key is empty");
            view.SetState("", 1);
            LogAssert.Expect(LogType.Error, "[xploit_game_ui] HtmlViewManager.SetState: the key is empty");
            HtmlViewManager.SetState(null, 1);
        }
    }
}
