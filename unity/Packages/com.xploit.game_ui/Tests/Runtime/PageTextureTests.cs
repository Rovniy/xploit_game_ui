using System.Collections;
using System.Collections.Generic;
using System.Text.RegularExpressions;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.Rendering;
using UnityEngine.TestTools;

namespace Xploit.GameUI.Tests
{
    /// <summary>Textures of the game in a page: unity:name in an img and in a background.</summary>
    public class PageTextureTests
    {
        const int Size = 64;
        const string Style = "<style>html,body{margin:0} img{display:block}</style>";
        static readonly Color32 Nothing = new Color32(0, 0, 0, 0);
        static readonly Color32 Red = new Color32(255, 0, 0, 255);
        static readonly Color32 Green = new Color32(0, 255, 0, 255);
        static readonly Color32 Blue = new Color32(0, 0, 255, 255);

        readonly List<Object> m_garbage = new List<Object>();
        HtmlView m_view;
        Color32[] m_pixels;

        [UnityTearDown]
        public IEnumerator TearDown()
        {
            foreach (var thing in m_garbage)
            {
                if (thing is RenderTexture texture)
                {
                    texture.Release();
                }
                Object.Destroy(thing);
            }
            m_garbage.Clear();
            yield return null;
            yield return null;
        }

        T Keep<T>(T thing) where T : Object
        {
            m_garbage.Add(thing);
            return thing;
        }

        HtmlView CreateView(string body, System.Action<HtmlView> prepare = null)
        {
            var go = Keep(new GameObject("PageTextures"));
            go.SetActive(false);
            var view = go.AddComponent<HtmlView>();
            view.SizeFromRectTransform = false;
            view.Size = new Vector2Int(Size, Size);
            view.LoadHtml(Style + body);
            prepare?.Invoke(view);
            go.SetActive(true);
            Assert.IsTrue(view.IsCreated);
            return view;
        }

        // From the top row down, as a person would describe the picture.
        Texture2D CreateTexture(int width, params Color32[] rows)
        {
            var texture = Keep(new Texture2D(width, rows.Length, TextureFormat.RGBA32, false));
            Fill(texture, rows);
            return texture;
        }

        static void Fill(Texture2D texture, params Color32[] rows)
        {
            var pixels = new Color32[texture.width * texture.height];
            for (int i = 0; i < pixels.Length; i++)
            {
                pixels[i] = rows[rows.Length - 1 - i / texture.width * rows.Length / texture.height];
            }
            texture.SetPixels32(pixels);
            texture.Apply();
        }

        static void Clear(RenderTexture target, Color colour)
        {
            var active = RenderTexture.active;
            RenderTexture.active = target;
            GL.Clear(true, true, colour);
            RenderTexture.active = active;
        }

        IEnumerator Read(HtmlView view, int frames = 10)
        {
            yield return TestFrames.Settle(frames);
            var source = view.Texture;
            Assert.IsNotNull(source, "the view has no texture");
            var target = RenderTexture.GetTemporary(source.width, source.height, 0, RenderTextureFormat.ARGB32,
                RenderTextureReadWrite.Default);
            Graphics.Blit(source, target);
            var active = RenderTexture.active;
            RenderTexture.active = target;
            var copy = new Texture2D(source.width, source.height, TextureFormat.RGBA32, false);
            copy.ReadPixels(new Rect(0, 0, source.width, source.height), 0, 0);
            RenderTexture.active = active;
            m_pixels = copy.GetPixels32();
            Object.Destroy(copy);
            RenderTexture.ReleaseTemporary(target);
        }

        // From the top left corner.
        void AssertPixel(int x, int y, Color32 expected, string message = "")
        {
            var actual = m_pixels[(Size - 1 - y) * Size + x];
            var distance = Mathf.Max(Mathf.Abs(actual.r - expected.r), Mathf.Abs(actual.g - expected.g),
                Mathf.Abs(actual.b - expected.b), Mathf.Abs(actual.a - expected.a));
            Assert.LessOrEqual(distance, 2, $"({x}, {y}): {actual} and not {expected}. {message}");
        }

        [UnityTest]
        public IEnumerator ATextureIsShownUprightAndInItsColours()
        {
            var grey = new Color32(200, 100, 50, 255);
            var view = CreateView("<img src='unity:icon'>" +
                                  "<div style='width:20px;height:20px;background:url(unity:icon);background-size:100% 100%'></div>");
            view.SetTexture("icon", CreateTexture(20, Red, Red, Red, Red, Red, Red, Red, Red, Red, Red,
                grey, grey, grey, grey, grey, grey, grey, grey, grey, grey));
            yield return Read(view);
            AssertPixel(10, 4, Red);
            AssertPixel(10, 16, grey);
            AssertPixel(30, 4, Nothing);
            AssertPixel(10, 24, Red);
            AssertPixel(10, 36, grey);
        }

        [UnityTest]
        public IEnumerator AlphaIsTakenAsItIsMeant()
        {
            var half = new Color32(255, 0, 0, 128);
            var view = CreateView("<img src='unity:straight'><img src='unity:opaque'><img src='unity:multiplied'>");
            var texture = CreateTexture(10, half, half, half, half, half, half, half, half, half, half);
            view.SetTexture("straight", texture);
            view.SetTexture("opaque", texture, PageTextureAlpha.Opaque);
            var multiplied = new Color32(128, 0, 0, 128);
            if (QualitySettings.activeColorSpace == ColorSpace.Linear)
            {
                multiplied.r = 188; // half of the light
            }
            view.SetTexture("multiplied", CreateTexture(10, multiplied, multiplied, multiplied, multiplied, multiplied,
                multiplied, multiplied, multiplied, multiplied, multiplied), PageTextureAlpha.Premultiplied);
            yield return Read(view);
            AssertPixel(5, 5, new Color32(128, 0, 0, 128));
            AssertPixel(5, 15, Red);
            AssertPixel(5, 25, new Color32(128, 0, 0, 128));
        }

        [UnityTest]
        public IEnumerator ATextureIsAMaskAndFiltersRunOnTheGpu()
        {
            const string At = "<div style='position:absolute;width:20px;height:20px;";
            var view = CreateView(
                At + "left:0;top:0;background:#f00;mask-image:url(unity:shape);mask-size:100% 100%'></div>" +
                At + "left:22px;top:0;background:#f00;filter:invert(1) blur(1px)'></div>" +
                At + "left:44px;top:0;background:#0f0;clip-path:circle(50%)'></div>" +
                At + "left:0;top:30px;width:60px;background:#f00'></div>" +
                At + "left:20px;top:30px;backdrop-filter:blur(2px) invert(1)'></div>");
            view.SetTexture("shape", CreateTexture(20, Nothing, Nothing, Nothing, Nothing, Nothing, Nothing, Nothing,
                Nothing, Nothing, Nothing, Blue, Blue, Blue, Blue, Blue, Blue, Blue, Blue, Blue, Blue));
            yield return Read(view);
            var cyan = new Color32(0, 255, 255, 255);
            AssertPixel(10, 4, Nothing, "masked out");
            AssertPixel(10, 16, Red, "only the alpha of the mask counts");
            AssertPixel(32, 10, cyan, "filter");
            AssertPixel(45, 1, Nothing, "outside of the circle");
            AssertPixel(54, 10, Green, "clip-path");
            AssertPixel(10, 40, Red);
            AssertPixel(30, 40, cyan, "backdrop-filter");
        }

        [UnityTest]
        public IEnumerator ARenderTextureIsLive()
        {
            var map = Keep(new RenderTexture(32, 32, 0, RenderTextureFormat.ARGB32));
            Clear(map, Color.red);
            var view = CreateView("<img src='unity:map'><p id='p'>page</p>");
            view.SetTexture("map", map);
            yield return Read(view);
            AssertPixel(16, 16, Red);

            view.TryGetFrameStats(out _, out _, out _, out _, out var before, out _, out _);
            foreach (var colour in new[] { Color.green, Color.blue, Color.red })
            {
                Clear(map, colour);
                yield return Read(view, 3);
                AssertPixel(16, 16, colour);
            }
            view.TryGetFrameStats(out _, out _, out _, out _, out var after, out _, out _);
            Assert.AreEqual(before, after, "new contents are no work for the page");
        }

        [UnityTest]
        public IEnumerator AManualTextureWaitsForRefresh()
        {
            var portrait = Keep(new RenderTexture(32, 32, 0, RenderTextureFormat.ARGB32));
            Clear(portrait, Color.red);
            var view = CreateView("<img src='unity:portrait'>");
            view.SetTexture("portrait", portrait, PageTextureAlpha.Opaque, PageTextureUpdate.Manual);
            yield return Read(view);
            AssertPixel(16, 16, Red);
            Clear(portrait, Color.green);
            yield return Read(view);
            AssertPixel(16, 16, Red);
            view.RefreshTexture("portrait");
            yield return Read(view);
            AssertPixel(16, 16, Green);
        }

        [UnityTest]
        public IEnumerator AChangedTextureIsNoticed()
        {
            var texture = CreateTexture(8, Red);
            var view = CreateView("<img src='unity:icon' width='40' height='40'>");
            view.SetTexture("icon", texture);
            yield return Read(view);
            AssertPixel(20, 20, Red);
            Fill(texture, Blue);
            yield return Read(view);
            AssertPixel(20, 20, Blue);

            Object.Destroy(texture);
            yield return Read(view);
            AssertPixel(20, 20, Blue, "the page keeps what it has");
        }

        [UnityTest]
        public IEnumerator AnotherSizeMovesThePage()
        {
            var texture = CreateTexture(10, Red, Red, Red, Red, Red, Red, Red, Red, Red, Red);
            var view = CreateView("<img src='unity:icon'><div style='width:10px;height:10px;background:#0000ff'></div>");
            view.SetTexture("icon", texture);
            yield return Read(view);
            AssertPixel(5, 5, Red);
            AssertPixel(5, 15, Blue);

            texture.Reinitialize(30, 20);
            Fill(texture, Green);
            yield return Read(view);
            AssertPixel(25, 15, Green);
            AssertPixel(5, 25, Blue);

            view.RemoveTexture("icon");
            yield return Read(view);
            AssertPixel(5, 5, Blue);
            AssertPixel(5, 25, Nothing);
        }

        [UnityTest]
        public IEnumerator ASpriteIsCutOutOfItsTexture()
        {
            // Four cells of 10x10: red and green above, blue and nothing below.
            var atlas = Keep(new Texture2D(20, 20, TextureFormat.RGBA32, false));
            var pixels = new Color32[400];
            for (int i = 0; i < pixels.Length; i++)
            {
                var right = i % 20 >= 10;
                pixels[i] = i >= 200 ? right ? Green : Red : right ? Nothing : Blue;
            }
            atlas.SetPixels32(pixels);
            atlas.Apply();
            var view = CreateView("<img src='unity:items/sword'><img src='unity:items/shield'><img src='unity:all'>");
            view.SetTexture("items/sword", Keep(Sprite.Create(atlas, new Rect(10, 10, 10, 10), new Vector2(0.2f, 0.9f), 50f)));
            view.SetTexture("items/shield", Keep(Sprite.Create(atlas, new Rect(0, 0, 10, 10), Vector2.zero)));
            view.SetTexture("all", Keep(Sprite.Create(atlas, new Rect(0, 0, 20, 20), new Vector2(0.5f, 0.5f))));
            yield return Read(view);
            for (int x = 0; x < 10; x += 9)
            {
                AssertPixel(x, 0, Green);
                AssertPixel(x, 9, Green);
                AssertPixel(x, 10, Blue);
                AssertPixel(x, 19, Blue);
            }
            AssertPixel(10, 5, Nothing);
            AssertPixel(5, 25, Red);
            AssertPixel(15, 25, Green);
            AssertPixel(5, 35, Blue);
            AssertPixel(15, 35, Nothing);
        }

        [UnityTest]
        public IEnumerator ThePageAsksForWhatItLacks()
        {
            var asked = new List<string>();
            var view = CreateView("<img src='unity:items/sword' width='20' height='20'><img src='unity:Health%20Bar'>");
            view.TextureRequested += (from, name) =>
            {
                Assert.AreSame(view, from);
                asked.Add(name);
                from.SetTexture(name, CreateTexture(20, Green));
            };
            yield return Read(view, 20);
            CollectionAssert.AreEquivalent(new[] { "items/sword", "Health Bar" }, asked);
            AssertPixel(10, 10, Green);
        }

        [UnityTest]
        public IEnumerator AMissingNameIsReportedOnce()
        {
            var reports = 0;
            Application.LogCallback count = (text, _, type) =>
                reports += type == LogType.Warning && text.Contains("the page shows \"unity:minimap\"") ? 1 : 0;
            Application.logMessageReceived += count;
            CreateView("<img src='unity:minimap'><img src='unity:minimap'>");
            yield return TestFrames.Settle(20);
            Application.logMessageReceived -= count;
            Assert.AreEqual(1, reports);
        }

        [UnityTest]
        public IEnumerator TheNamesOutliveTheNativeView()
        {
            var view = CreateView("<img src='unity:icon' width='20' height='20'>");
            view.SetTexture("icon", CreateTexture(8, Red));
            yield return Read(view);
            AssertPixel(10, 10, Red);
            view.gameObject.SetActive(false);
            Assert.AreEqual(0, HtmlViewManager.Instance.Textures.Count, "a view that is off holds no copies");
            view.SetTexture("icon", CreateTexture(8, Blue));
            yield return null;
            view.gameObject.SetActive(true);
            yield return Read(view);
            AssertPixel(10, 10, Blue);
            view.LoadHtml(Style + "<img src='unity:icon' width='50' height='50'>");
            yield return Read(view);
            AssertPixel(40, 40, Blue);
        }

        static PageTextureEntry Entry(string name, Texture texture, Sprite sprite = null,
            PageTextureAlpha alpha = PageTextureAlpha.Straight)
        {
            return new PageTextureEntry
            {
                Name = name,
                Kind = sprite != null ? PageTextureKind.Sprite : PageTextureKind.Texture,
                Texture = texture,
                Sprite = sprite,
                Alpha = alpha,
            };
        }

        [UnityTest]
        public IEnumerator TheListOfTheInspectorIsThereFromTheStart()
        {
            var atlas = CreateTexture(20, Blue, Green);
            var view = CreateView("<img src='unity:a' width='20' height='20'><img src='unity:b' width='20' height='20'>" +
                                  "<img src='unity:c' width='20' height='20'>", off =>
            {
                off.PageTextureList = new List<PageTextureEntry>
                {
                    Entry("a", CreateTexture(8, new Color32(255, 0, 0, 100)), alpha: PageTextureAlpha.Opaque),
                    Entry("b", null, Keep(Sprite.Create(atlas, new Rect(0, 1, 20, 1), Vector2.zero))),
                    Entry("c", CreateTexture(8, Red)),
                    Entry("", CreateTexture(8, Red)),
                    Entry("empty", null),
                };
                off.SetTexture("c", CreateTexture(8, Green)); // the game has the last word
            });
            yield return Read(view);
            AssertPixel(10, 10, Red);
            AssertPixel(10, 30, Blue);
            AssertPixel(10, 50, Green);
        }

        [UnityTest]
        public IEnumerator EditingTheListWhilePlayingChangesOnlyWhatWasEdited()
        {
            var red = CreateTexture(8, Red);
            var view = CreateView("<img src='unity:a' width='20' height='20'><img src='unity:b' width='20' height='20'>" +
                                  "<img src='unity:c' width='20' height='20'>", off =>
                off.PageTextureList = new List<PageTextureEntry> { Entry("a", red), Entry("b", red), Entry("c", red) });
            yield return Read(view);
            AssertPixel(10, 10, Red);
            view.SetTexture("a", CreateTexture(8, Green));
            view.PageTextureList = new List<PageTextureEntry> { Entry("a", red), Entry("b", CreateTexture(8, Blue)) };
            yield return Read(view);
            AssertPixel(10, 10, Green, "the line of a is as it was");
            AssertPixel(10, 30, Blue);
            AssertPixel(10, 50, Nothing, "the line of c is gone");
            view.PageTextureList = new List<PageTextureEntry>();
            yield return Read(view);
            AssertPixel(10, 10, Green, "this one is the game's");
            AssertPixel(10, 30, Nothing);
        }

        [UnityTest]
        public IEnumerator TheInspectorCanTellWhatIsShownAndWhatIsMissing()
        {
            var states = new List<(string Name, string State)>();
            var view = CreateView("<img src='unity:icon'><img src='unity:late'>");
            view.TextureRequested += (_, name) => { }; // one that does not find it
            view.SetTexture("icon", CreateTexture(8, Red, Red));
            view.SetTexture("unused", CreateTexture(4, Red));
            yield return Read(view);
            view.GetPageTextures(states);
            CollectionAssert.AreEqual(
                new[] { ("icon", "8 x 2, shown"), ("late", "missing"), ("unused", "4 x 1, not shown") }, states);
            view.SetTexture("late", CreateTexture(4, Red));
            view.LoadHtml(Style + "<img src='unity:another'>");
            yield return Read(view);
            view.GetPageTextures(states);
            CollectionAssert.AreEqual(new[]
            {
                ("another", "missing"), ("icon", "8 x 2, not shown"), ("late", "4 x 1, not shown"),
                ("unused", "4 x 1, not shown"),
            }, states);
        }

        [UnityTest]
        public IEnumerator ViewsShareACopy()
        {
            var map = Keep(new RenderTexture(32, 32, 0, RenderTextureFormat.ARGB32));
            Clear(map, Color.red);
            var first = CreateView("<img src='unity:map'>");
            var second = CreateView("<img src='unity:radar'>");
            first.SetTexture("map", map);
            second.SetTexture("radar", map);
            Assert.AreEqual(1, HtmlViewManager.Instance.Textures.Count);
            foreach (var colour in new[] { Color.red, Color.green })
            {
                Clear(map, colour);
                yield return Read(first);
                AssertPixel(16, 16, colour);
                yield return Read(second);
                AssertPixel(16, 16, colour);
            }
            first.RemoveTexture("map");
            Assert.AreEqual(1, HtmlViewManager.Instance.Textures.Count);
            second.RemoveTexture("radar");
            Assert.AreEqual(0, HtmlViewManager.Instance.Textures.Count);
        }

        [UnityTest]
        public IEnumerator DrawingLeavesTheActiveTextureAlone()
        {
            var target = Keep(new RenderTexture(8, 8, 0));
            var view = CreateView("<img src='unity:icon' width='20' height='20'>");
            view.SetTexture("icon", CreateTexture(8, Red));
            yield return TestFrames.Settle(10);
            view.RefreshTexture("icon");
            RenderTexture.active = target;
            HtmlViewManager.Instance.SendMessage("LateUpdate");
            var active = RenderTexture.active;
            RenderTexture.active = null;
            Assert.AreSame(target, active);
            yield return Read(view);
            AssertPixel(10, 10, Red);
        }

        [UnityTest]
        public IEnumerator OnlyFlatTexturesAreTaken()
        {
            var view = CreateView("<p>page</p>");
            LogAssert.Expect(LogType.Error, new Regex("is not a 2D texture"));
            view.SetTexture("cube", Keep(new Cubemap(4, TextureFormat.RGBA32, false)));
            LogAssert.Expect(LogType.Error, new Regex("the name is empty"));
            view.SetTexture("", CreateTexture(4, Red));
            Assert.DoesNotThrow(() =>
            {
                view.RemoveTexture("never set");
                view.RefreshTexture(null);
                view.SetTexture("cube", (Texture)null);
            });
            yield return null;
        }
    }
}
