using System.Collections;
using System.Collections.Generic;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// A &lt;canvas&gt; is drawn by the CPU and shown by whatever draws the page: on Direct3D 12 the GPU,
    /// which has to take every new picture of the canvas and not one it has seen before.
    /// </summary>
    public class CanvasTests
    {
        const int Size = 64;
        static readonly Color32 White = new Color32(255, 255, 255, 255);
        static readonly Color32 Red = new Color32(255, 0, 0, 255);
        static readonly Color32 Green = new Color32(0, 255, 0, 255);
        static readonly Color32 Blue = new Color32(0, 0, 255, 255);

        readonly List<Object> m_garbage = new List<Object>();
        Color32[] m_pixels;

        [UnityTearDown]
        public IEnumerator TearDown()
        {
            foreach (var thing in m_garbage)
            {
                Object.Destroy(thing);
            }
            m_garbage.Clear();
            yield return null;
            yield return null;
        }

        HtmlView CreateView(string script)
        {
            var go = new GameObject("Canvas");
            m_garbage.Add(go);
            go.SetActive(false);
            var view = go.AddComponent<HtmlView>();
            view.SizeFromRectTransform = false;
            view.Size = new Vector2Int(Size, Size);
            view.LoadHtml("<style>html,body{margin:0;background:#fff} canvas{display:block}</style>" +
                          "<canvas id=c width=64 height=64></canvas>" +
                          "<script>const ctx = document.getElementById('c').getContext('2d');" + script + "</script>");
            go.SetActive(true);
            Assert.IsTrue(view.IsCreated);
            return view;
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
        public IEnumerator WhatAPageDrawsShowsAndEveryChangeReachesTheTexture()
        {
            var view = CreateView("ctx.fillStyle = '#ff0000'; ctx.fillRect(0, 0, 32, 32);" +
                                  "ctx.beginPath(); ctx.arc(48, 48, 12, 0, Math.PI * 2); ctx.fillStyle = '#00ff00'; ctx.fill();");
            yield return Read(view);
            AssertPixel(16, 16, Red);
            AssertPixel(48, 48, Green);
            AssertPixel(48, 16, White, "the page behind the canvas");

            view.ExecuteJS("ctx.fillStyle = '#0000ff'; ctx.fillRect(0, 0, 32, 32);");
            yield return Read(view);
            AssertPixel(16, 16, Blue, "a later drawing");
            AssertPixel(48, 48, Green);

            view.ExecuteJS("ctx.canvas.width = 64;");
            yield return Read(view);
            AssertPixel(16, 16, White, "setting the width cleared the canvas");
            AssertPixel(48, 48, White);
        }
    }
}
