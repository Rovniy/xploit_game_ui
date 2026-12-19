using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;
using UnityEngine.UI;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// What a game sees of a view over its life: the events of every load, the
    /// document that survives disabling, handlers that throw or close the view,
    /// and the size of the texture.
    /// </summary>
    public class LifecycleTests
    {
        const int SettleFrames = 14;
        const string TestDirectory = "UI/__lifecycle__";
        const string Page = "<html><body style=\"margin:0\"><div style=\"width:50px;height:50px;background:#ff0000\"></div>" +
                            "<script>Unity.on('ask', () => Unity.emit('size', document.documentElement.clientWidth));" +
                            "</script></body></html>";

        readonly List<GameObject> m_objects = new List<GameObject>();
        string m_directory;

        [SetUp]
        public void SetUp()
        {
            m_directory = Path.Combine(Application.streamingAssetsPath, TestDirectory);
            Directory.CreateDirectory(m_directory);
            File.WriteAllText(Path.Combine(m_directory, "index.html"), Page);
        }

        [TearDown]
        public void TearDown()
        {
            foreach (var created in m_objects)
            {
                UnityEngine.Object.Destroy(created);
            }
            m_objects.Clear();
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

        HtmlView CreateView(string name = "HtmlView", bool sizeFromRect = false, Transform parent = null)
        {
            var go = new GameObject(name, typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            m_objects.Add(go);
            go.SetActive(false);
            if (parent != null)
            {
                go.transform.SetParent(parent, false);
            }
            go.GetComponent<RectTransform>().sizeDelta = new Vector2(128f, 128f);
            var view = go.AddComponent<HtmlView>();
            view.SizeFromRectTransform = sizeFromRect;
            view.Size = new Vector2Int(128, 128);
            go.SetActive(true);
            Assert.IsTrue(view.IsCreated, "native view was not created");
            return view;
        }

        Canvas CreateCanvas()
        {
            var go = new GameObject("Canvas", typeof(Canvas));
            m_objects.Add(go);
            var canvas = go.GetComponent<Canvas>();
            canvas.renderMode = RenderMode.ScreenSpaceOverlay;
            return canvas;
        }

        static IEnumerator Settle()
        {
            return TestFrames.Settle(SettleFrames);
        }

        static List<string> Record(HtmlView view)
        {
            var events = new List<string>();
            view.DomReady += _ => events.Add("dom");
            view.JsReady += _ => events.Add("js");
            view.Interactive += _ => events.Add("interactive");
            view.LoadFailed += (_, reason) => events.Add("failed");
            return events;
        }

        static readonly string[] OneLoad = { "dom", "js", "interactive" };

        // ---- documents -----------------------------------------------------

        [UnityTest]
        public IEnumerator TheEventsComeForEveryLoad()
        {
            var view = CreateView();
            var events = Record(view);
            view.Load(TestDirectory + "/index.html");
            yield return Settle();
            CollectionAssert.AreEqual(OneLoad, events);

            events.Clear();
            view.Reload();
            yield return Settle();
            CollectionAssert.AreEqual(OneLoad, events, "a reload is a load");

            events.Clear();
            view.LoadHtml(Page);
            yield return Settle();
            CollectionAssert.AreEqual(OneLoad, events, "a document from memory is a load");

            events.Clear();
            view.Reload();
            yield return Settle();
            CollectionAssert.AreEqual(OneLoad, events, "and can be reloaded");
        }

        [UnityTest]
        public IEnumerator ALoadThatFailsKeepsTheDocumentAndSaysWhy()
        {
            var view = CreateView();
            view.Load(TestDirectory + "/index.html");
            yield return Settle();

            var events = Record(view);
            string reason = null;
            view.LoadFailed += (_, text) => reason = text;
            LogAssert.Expect(LogType.Error, new Regex("cannot read \"" + TestDirectory + "/typo.html\""));
            view.Load(TestDirectory + "/typo.html");
            yield return Settle();

            CollectionAssert.AreEqual(new[] { "failed" }, events, "no event of a load that did not happen");
            StringAssert.Contains("typo.html", reason);
            Assert.AreEqual(TestDirectory + "/index.html", view.LoadedPath);
            Assert.AreEqual(ViewState.Interactive, view.State);
        }

        [UnityTest]
        public IEnumerator ADocumentLoadedFromCodeComesBackWithTheView()
        {
            var view = CreateView();
            var ready = 0;
            view.JsReady += _ => ready++;
            view.Load(TestDirectory + "/index.html");
            yield return Settle();

            view.gameObject.SetActive(false);
            yield return null;
            view.gameObject.SetActive(true);
            yield return Settle();
            Assert.AreEqual(2, ready, "a path is loaded again");
            Assert.AreEqual(TestDirectory + "/index.html", view.LoadedPath);

            view.LoadHtml(Page);
            yield return Settle();
            view.enabled = false;
            yield return null;
            view.enabled = true;
            yield return Settle();
            Assert.AreEqual(4, ready, "HTML from memory as well");
        }

        [UnityTest]
        public IEnumerator ALoadOnADisabledViewWaitsForIt()
        {
            var view = CreateView();
            var ready = 0;
            view.JsReady += _ => ready++;
            view.enabled = false;
            view.Load(TestDirectory + "/index.html");
            yield return Settle();
            Assert.AreEqual(0, ready);

            view.enabled = true;
            yield return Settle();
            Assert.AreEqual(1, ready);
        }

        // ---- handlers ------------------------------------------------------

        [UnityTest]
        public IEnumerator AHandlerMayCloseItsView()
        {
            var closing = CreateView("closing");
            var other = CreateView("other");
            var ready = 0;
            closing.JsReady += view => view.gameObject.SetActive(false);
            other.JsReady += _ => ready++;
            closing.LoadHtml(Page);
            other.LoadHtml(Page);
            yield return Settle();

            Assert.IsFalse(closing.IsCreated);
            Assert.AreEqual(1, ready, "the other view is not affected");
            // An exception from the manager would fail the test.
        }

        [UnityTest]
        public IEnumerator AHandlerThatThrowsCostsNothingElse()
        {
            var view = CreateView();
            var ready = 0;
            view.JsReady += _ => ready++;
            Action<WebLogMessage> broken = _ => throw new InvalidOperationException("broken log handler");
            LogAssert.ignoreFailingMessages = true; // one exception for every line
            HtmlViewManager.Log += broken;
            try
            {
                view.LoadHtml("<script>for (let i = 0; i < 100; i++) console.log('line ' + i);</script>");
                yield return Settle();
            }
            finally
            {
                HtmlViewManager.Log -= broken;
                LogAssert.ignoreFailingMessages = false;
            }
            // It used to end the frame of every view, one message at a time.
            Assert.AreEqual(1, ready);
        }

        [UnityTest]
        public IEnumerator AnAnswerThatIsTooLargeRejectsTheCall()
        {
            var view = CreateView();
            string answer = null;
            view.On("answer", e => answer = e.Args.GetString(0));
            view.RegisterFunction("big", _ => new string('x', 5 * 1024 * 1024));
            LogAssert.Expect(LogType.Error, new Regex("\"big\".*more than the 4 MB"));
            view.LoadHtml("<script>Unity.call('big').then(() => Unity.emit('answer', 'resolved')," +
                          " e => Unity.emit('answer', e.name));</script>");
            yield return Settle();

            Assert.AreEqual("RangeError", answer, "the page is told instead of waiting for ever");
        }

        [UnityTest]
        public IEnumerator AnAnswerForAClosedViewIsNotGivenToTheNextOne()
        {
            var view = CreateView();
            var calls = new List<TaskCompletionSource<object>>();
            var answers = new List<string>();
            view.On("answer", e => answers.Add(e.Args.GetString(0)));
            view.RegisterFunctionAsync("slow", _ =>
            {
                calls.Add(new TaskCompletionSource<object>());
                return calls[calls.Count - 1].Task;
            });
            view.LoadHtml("<script>Unity.call('slow').then(v => Unity.emit('answer', v));</script>");
            yield return Settle();
            view.enabled = false;
            view.enabled = true; // runs the page again, which calls again
            yield return Settle();
            Assert.AreEqual(2, calls.Count);

            calls[0].SetResult("old");
            yield return Settle();
            calls[1].SetResult("new");
            yield return Settle();
            CollectionAssert.AreEqual(new[] { "new" }, answers);
        }

        // ---- the picture ---------------------------------------------------

        [UnityTest]
        public IEnumerator NothingIsShownUntilTheDocumentIsPainted()
        {
            var view = CreateView();
            var image = view.GetComponent<RawImage>();
            Assert.IsFalse(view.DrawTestFrameOnEnable, "the test frame is for those who ask for it");
            Assert.IsNotNull(image.texture, "a RawImage without a texture is a white rectangle");
            Assert.AreEqual(0f, ((Texture2D)image.texture).GetPixel(0, 0).a, "transparent meanwhile");

            view.LoadHtml(Page);
            yield return Settle();
            Assert.IsNotNull(view.Texture);
            Assert.AreSame(view.Texture, image.texture);
        }

        [UnityTest]
        public IEnumerator ALoadingPictureStaysUntilTheFirstFrame()
        {
            var picture = new Texture2D(2, 2);
            var view = CreateView();
            var image = view.GetComponent<RawImage>();
            view.enabled = false;
            image.texture = picture;
            var own = new Material(Shader.Find("UI/Default"));
            image.material = own;
            view.enabled = true;
            Assert.AreSame(picture, image.texture);
            Assert.AreSame(own, image.material);

            view.LoadHtml(Page);
            yield return Settle();
            Assert.AreSame(view.Texture, image.texture);
            Assert.AreEqual("XploitGameUI/RawImagePremultiplied", image.material.shader.name);

            view.enabled = false;
            Assert.AreSame(picture, image.texture, "and it comes back");
            Assert.AreSame(own, image.material, "with its material");
            UnityEngine.Object.Destroy(picture);
            UnityEngine.Object.Destroy(own);
        }

        [UnityTest]
        public IEnumerator TheRatioCanChangeAtRunTime()
        {
            var view = CreateView();
            var width = 0;
            view.On("size", e => width = e.Args.GetInt(0));
            view.LoadHtml(Page);
            yield return Settle();

            view.DevicePixelRatio = 2f;
            yield return Settle();
            view.Send("ask");
            yield return Settle();
            Assert.AreEqual(64, width, "the same texture holds half as many CSS pixels");
            Assert.AreEqual(128, view.Texture.width);

            var corners = new Vector3[4];
            ((RectTransform)view.transform).GetWorldCorners(corners);
            view.ScreenToView((corners[0] + corners[2]) * 0.5f, null, out var centre);
            Assert.AreEqual(32f, centre.x, 0.5f, "the pointer is mapped with the same ratio");
        }

        [UnityTest]
        public IEnumerator ThePageCanFollowTheCanvasScale()
        {
            var canvas = CreateCanvas();
            canvas.scaleFactor = 2f;
            var view = CreateView("scaled", true, canvas.transform);
            var width = 0;
            view.On("size", e => width = e.Args.GetInt(0));
            view.LoadHtml(Page);
            yield return Settle();
            Assert.AreEqual(256, view.Texture.width, "sharp: one texel for one screen pixel");
            view.Send("ask");
            yield return Settle();
            Assert.AreEqual(256, width, "by default the page is laid out in screen pixels");

            view.ScaleWithCanvas = true;
            yield return Settle();
            view.Send("ask");
            yield return Settle();
            Assert.AreEqual(128, width, "one CSS px is one canvas unit");
            Assert.AreEqual(256, view.Texture.width);
        }

        [UnityTest]
        public IEnumerator AnAnimatedScaleDoesNotRecreateTheTexture()
        {
            var canvas = CreateCanvas();
            var view = CreateView("popup", true, canvas.transform);
            view.LoadHtml(Page);
            yield return Settle();
            var texture = view.Texture;
            Assert.AreEqual(128, texture.width);

            for (int i = 0; i <= 20; i++)
            {
                view.transform.localScale = Vector3.one * (1f - i * 0.02f);
                yield return null;
            }
            Assert.AreSame(texture, view.Texture, "the picture is stretched while the scale moves");

            var until = Time.realtimeSinceStartup + 0.5f;
            while (Time.realtimeSinceStartup < until)
            {
                yield return null;
            }
            Assert.AreEqual(77, view.Texture.width, 1, "and sharp again when it rests");
        }

        [UnityTest]
        public IEnumerator ThePointerIsMappedThroughTheTargetImage()
        {
            var canvas = CreateCanvas();
            var view = CreateView(parent: canvas.transform);
            var other = new GameObject("image", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            other.transform.SetParent(canvas.transform, false);
            var rect = (RectTransform)other.transform;
            rect.sizeDelta = new Vector2(64f, 64f);
            rect.anchoredPosition = new Vector2(200f, 0f);
            view.TargetImage = other.GetComponent<RawImage>();
            yield return null;

            var corners = new Vector3[4];
            rect.GetWorldCorners(corners);
            Assert.IsTrue(view.ScreenToView((corners[0] + corners[2]) * 0.5f, null, out var centre));
            Assert.AreEqual(64f, centre.x, 1f, "the middle of a 128 px page");
            Assert.AreEqual(64f, centre.y, 1f);
            ((RectTransform)view.transform).GetWorldCorners(corners);
            Assert.IsFalse(view.ScreenToView((corners[0] + corners[2]) * 0.5f, null, out _));
        }

        [UnityTest]
        public IEnumerator APageThatNeverStopsSendingDoesNotStopTheGame()
        {
            var view = CreateView();
            var received = 0;
            view.On("pong", _ =>
            {
                received++;
                view.Send("ping");
                view.Send("ping");
            });
            view.LoadHtml("<script>Unity.on('ping', () => Unity.emit('pong'));" +
                          "for (let i = 0; i < 3000; i++) Unity.emit('pong');</script>");
            yield return Settle(); // used to never come back
            Assert.Greater(received, 2000, "the rest of the messages came in later frames");
        }

        [UnityTest]
        public IEnumerator PausedIsRemembered()
        {
            var view = CreateView();
            view.enabled = false;
            view.Paused = true;
            Assert.IsTrue(view.Paused);
            view.enabled = true;
            Assert.AreEqual(ViewState.Paused, view.State);
            view.enabled = false;
            view.enabled = true;
            Assert.AreEqual(ViewState.Paused, view.State, "also when it is disabled once more");

            view.LoadHtml(Page);
            view.Paused = false;
            yield return Settle();
            Assert.AreEqual(ViewState.Interactive, view.State);
        }
    }
}
