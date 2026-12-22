using System.Collections;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;

namespace Xploit.GameUI.Tests
{
    /// <summary>Handlers that disable, destroy and create views while the manager goes through them.</summary>
    public class ViewListTests
    {
        const string Page = "<script>Unity.on('go', () => Unity.emit('went'));</script>";

        readonly List<HtmlView> m_views = new List<HtmlView>();
        readonly List<string> m_went = new List<string>();

        [TearDown]
        public void TearDown()
        {
            foreach (var view in m_views)
            {
                if (view != null)
                {
                    Object.DestroyImmediate(view.gameObject);
                }
            }
            m_views.Clear();
            m_went.Clear();
        }

        HtmlView Create(string name)
        {
            var go = new GameObject(name);
            go.SetActive(false);
            var view = go.AddComponent<HtmlView>();
            view.SizeFromRectTransform = false;
            view.Size = new Vector2Int(32, 32);
            view.On("went", e => m_went.Add(e.View.name));
            go.SetActive(true);
            view.LoadHtml(Page);
            m_views.Add(view);
            return view;
        }

        // One frame of the manager in which every view has a message waiting.
        static void OneFrame(params HtmlView[] views)
        {
            foreach (var view in views)
            {
                view.Send("go");
            }
            Thread.Sleep(300); // the pages answer on their own thread
            HtmlViewManager.Current.SendMessage("LateUpdate");
        }

        [UnityTest]
        public IEnumerator AViewThatDisablesItselfTakesNothingFromTheNextOne()
        {
            var first = Create("first");
            var second = Create("second");
            var third = Create("third");
            first.On("went", _ => first.enabled = false);
            yield return TestFrames.Settle(12);
            OneFrame(first, second, third);
            CollectionAssert.AreEqual(new[] { "first", "second", "third" }, m_went);
        }

        [UnityTest]
        public IEnumerator ADestroyedViewIsNotKeptByTheRecentLogs()
        {
            var view = Create("short-lived");
            view.SetTexture("icon", Texture2D.whiteTexture);
            yield return TestFrames.Settle(12);
            var lines = HtmlViewManager.RecentLogs.Count(m => ReferenceEquals(m.View, view));
            Assert.Greater(lines, 0, "a page that opens says so");
            var all = HtmlViewManager.RecentLogs.Count;

            Object.Destroy(view.gameObject);
            yield return TestFrames.Settle(12);
            Assert.AreEqual(0, HtmlViewManager.RecentLogs.Count(m => ReferenceEquals(m.View, view)),
                "its handlers and its page textures would stay in memory");
            Assert.GreaterOrEqual(HtmlViewManager.RecentLogs.Count, all, "the lines stay");
        }

        [UnityTest]
        public IEnumerator AViewThatDestroysAnotherTakesNothingFromTheRest()
        {
            var views = new[] { Create("a"), Create("b"), Create("c"), Create("d"), Create("e") };
            // One that had its frame and one that is still to come.
            views[2].On("went", _ =>
            {
                Object.DestroyImmediate(views[0].gameObject);
                Object.DestroyImmediate(views[3].gameObject);
            });
            yield return TestFrames.Settle(12);
            OneFrame(views);
            CollectionAssert.AreEqual(new[] { "a", "b", "c", "e" }, m_went);
        }

        [UnityTest]
        public IEnumerator AViewThatStartsAnewHasOneFrameAndNotTwo()
        {
            var first = Create("first");
            var second = Create("second");
            var starts = 0;
            // In the event of every load: were it called again at once, this would not end.
            first.DomReady += view =>
            {
                starts++;
                view.enabled = false;
                view.enabled = starts < 1000;
            };
            yield return TestFrames.Until(() => starts > 2);
            Assert.Greater(starts, 2);
            Assert.Less(starts, 1000);
            var before = starts;
            Thread.Sleep(300);
            OneFrame(second);
            Assert.LessOrEqual(starts - before, 1, "one frame, one load");
            CollectionAssert.AreEqual(new[] { "second" }, m_went);
        }

        [UnityTest]
        public IEnumerator AHandlerMayCreateAView()
        {
            var first = Create("first");
            var second = Create("second");
            first.On("went", _ => Create("new"));
            yield return TestFrames.Settle(12);
            OneFrame(first, second);
            CollectionAssert.AreEqual(new[] { "first", "second" }, m_went);
            Assert.AreEqual("new", HtmlViewManager.Views.Last().name);
            Assert.AreEqual(second.LastFrame, HtmlViewManager.Views.Last().LastFrame, "it is part of the same frame");
        }
    }
}
