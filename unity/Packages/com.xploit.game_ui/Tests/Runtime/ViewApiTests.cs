using System;
using System.Collections;
using System.Collections.Generic;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;
using UnityEngine.UI;

namespace Xploit.GameUI.Tests
{
    /// <summary>Small promises of the C# API that no other test covers.</summary>
    public class ViewApiTests
    {
        const string EmitsPing = "<body style='background:#204060'><script>Unity.on('go', () => Unity.emit('ping'));</script>";

        HtmlView m_view;

        [SetUp]
        public void SetUp()
        {
            var go = new GameObject("HtmlView", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            go.SetActive(false);
            m_view = go.AddComponent<HtmlView>();
            m_view.SizeFromRectTransform = false;
            m_view.Size = new Vector2Int(64, 48);
        }

        [TearDown]
        public void TearDown() => UnityEngine.Object.Destroy(m_view.gameObject);

        void Open()
        {
            m_view.gameObject.SetActive(true);
            Assert.IsTrue(m_view.IsCreated, "native view was not created");
            m_view.LoadHtml(EmitsPing);
        }

        // ---- On ------------------------------------------------------------

        [UnityTest]
        public IEnumerator DisposingWhatOnReturnsEndsThatHandlerOnly()
        {
            int first = 0, second = 0;
            Action<WebEvent> count = _ => first++;
            var one = m_view.On("ping", count);
            var two = m_view.On("ping", count); // the same method twice: two subscriptions
            m_view.On("ping", _ => second++);
            Open();
            yield return TestFrames.Settle(12);
            m_view.Send("go");
            yield return TestFrames.Until(() => second == 1);
            Assert.AreEqual(2, first);

            two.Dispose();
            two.Dispose(); // harmless
            m_view.Send("go");
            yield return TestFrames.Until(() => second == 2);
            Assert.AreEqual(3, first);

            m_view.Off("ping", count);
            one.Dispose(); // Off was faster
            m_view.Send("go");
            yield return TestFrames.Until(() => second == 3);
            Assert.AreEqual(3, first);
            Assert.AreEqual(3, second);
        }

        [UnityTest]
        public IEnumerator AHandlerThatHasEndedIsNotCalledForTheEventThatEndedIt()
        {
            var calls = new List<string>();
            IDisposable later = null;
            m_view.On("ping", _ =>
            {
                calls.Add("first");
                later.Dispose();
            });
            later = m_view.On("ping", _ => calls.Add("later"));
            m_view.On("ping", _ => calls.Add("last"));
            Open();
            yield return TestFrames.Settle(12);
            m_view.Send("go");
            yield return TestFrames.Until(() => calls.Contains("last"));
            CollectionAssert.AreEqual(new[] { "first", "last" }, calls);
        }

        [Test]
        public void OnWithoutAHandlerStillReturnsSomethingToDispose()
        {
            m_view.On("ping", null).Dispose();
            m_view.On(null, _ => { }).Dispose();
        }

        // ---- the texture ---------------------------------------------------

        [UnityTest]
        public IEnumerator TextureChangedComesForEveryNewTextureAndForNone()
        {
            var seen = new List<Texture>();
            var sizes = new List<Vector2Int>();
            m_view.TextureChanged += (view, texture) =>
            {
                Assert.AreSame(m_view, view);
                Assert.IsTrue(ReferenceEquals(texture, view.Texture), "Texture is this one already");
                seen.Add(texture);
                sizes.Add(texture != null ? new Vector2Int(texture.width, texture.height) : Vector2Int.zero);
            };
            Open();
            yield return TestFrames.Until(() => seen.Count == 1);
            yield return TestFrames.Settle(6);
            m_view.Resize(80, 60);
            yield return TestFrames.Until(() => seen.Count == 2);
            m_view.enabled = false;
            CollectionAssert.AreEqual(new[] { new Vector2Int(64, 48), new Vector2Int(80, 60), Vector2Int.zero }, sizes);
            Assert.IsNull(m_view.Texture);
        }

        [UnityTest]
        public IEnumerator DisposingTheTextureOfAViewDoesNothing()
        {
            Open();
            yield return TestFrames.Until(() => m_view.Texture != null);
            var texture = m_view.Texture;
#pragma warning disable CS0618 // that is the point
            m_view.WebTexture.Dispose();
#pragma warning restore CS0618
            yield return TestFrames.Settle(6);
            Assert.IsTrue(texture != null, "it was destroyed under the view");
            Assert.AreSame(texture, m_view.Texture);
            Assert.AreSame(texture, m_view.GetComponent<RawImage>().texture);
        }

        // ---- the numbers ---------------------------------------------------

        [UnityTest]
        public IEnumerator FrameStatsAreTheSameInBothForms()
        {
            Assert.IsFalse(m_view.TryGetFrameStats(out var none));
            Assert.AreEqual(0, none.FramesPublished);
            Open();
            yield return TestFrames.Until(() => m_view.TryGetFrameStats(out var now) && now.FramesPublished > 0);
            m_view.Paused = true;
            yield return TestFrames.Settle(6);

            Assert.IsTrue(m_view.TryGetFrameStats(out var stats));
            Assert.Greater(stats.FramesPublished, 0);
            Assert.AreEqual(new RectInt(0, 0, 64, 48), stats.Damage, "the first frame draws everything");
            Assert.AreEqual(64 * 48, stats.DamagePixels);
            Assert.IsTrue(m_view.TryGetFrameStats(out var style, out _, out _, out _, out var published, out _, out var damage));
            Assert.AreEqual(stats.StyleMs, style);
            Assert.AreEqual(stats.FramesPublished, published);
            Assert.AreEqual(stats.Damage, damage);
        }
    }
}
