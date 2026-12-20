using System.Collections.Generic;
using System.Linq;
using NUnit.Framework;
using UnityEditor;
using UnityEngine;
using Xploit.GameUI.Editor;

namespace Xploit.GameUI.EditorTests
{
    /// <summary>The list Page Textures in the Inspector of an HtmlView.</summary>
    public class PageTextureListTests
    {
        readonly List<Object> m_garbage = new List<Object>();
        HtmlView m_view;

        [SetUp]
        public void SetUp()
        {
            m_view = Keep(new GameObject("view")).AddComponent<HtmlView>();
        }

        [TearDown]
        public void TearDown()
        {
            foreach (var thing in m_garbage)
            {
                Object.DestroyImmediate(thing);
            }
            m_garbage.Clear();
        }

        T Keep<T>(T thing, string name = null) where T : Object
        {
            thing.name = name ?? thing.name;
            m_garbage.Add(thing);
            return thing;
        }

        void Drop(params Object[] things)
        {
            var view = new SerializedObject(m_view);
            PageTexturesGui.Add(view.FindProperty("m_pageTextures"), PageTexturesGui.Pictures(things));
            view.ApplyModifiedPropertiesWithoutUndo();
        }

        [Test]
        public void WhatIsDroppedGetsALineOfItsOwn()
        {
            var icon = Keep(new Texture2D(4, 4), "icon");
            var map = Keep(new RenderTexture(4, 4, 0), "map");
            var sword = Keep(Sprite.Create(icon, new Rect(0, 0, 2, 2), Vector2.zero), "icon");
            Drop(map, icon, sword, Keep(new Cubemap(4, TextureFormat.RGBA32, false)), m_view.gameObject, null);
            var list = m_view.PageTextureList;
            Assert.AreEqual(3, list.Count);
            Assert.AreEqual(3, list.Select(entry => entry.Name).Distinct().Count(), "names are unique");
            Assert.AreEqual("map", list[0].Name);
            Assert.AreEqual("icon", list[1].Name);
            Assert.AreSame(map, list[0].Source.Texture);
            Assert.AreEqual(PageTextureAlpha.Opaque, list[0].Alpha, "nearly always the picture of a camera");
            Assert.AreSame(icon, list[1].Source.Texture);
            Assert.AreEqual(PageTextureAlpha.Straight, list[1].Alpha);
            Assert.AreSame(sword, list[2].Source.Sprite);
            Assert.IsTrue(list[2].Texture == null);
            Assert.IsNull(PageTexturesGui.FindProblem(list));
        }

        [Test]
        public void MistakesInTheListAreNamed()
        {
            var icon = Keep(new Texture2D(4, 4), "icon");
            var cube = Keep(new Cubemap(4, TextureFormat.RGBA32, false));
            string Problem(params PageTextureEntry[] entries) => PageTexturesGui.FindProblem(entries);
            PageTextureEntry Entry(string name, Texture texture) =>
                new PageTextureEntry { Name = name, Texture = texture };

            Assert.IsNull(Problem());
            Assert.IsNull(Problem(Entry("a", icon), Entry("b", icon), new PageTextureEntry()));
            StringAssert.Contains("\"icon\" has no name", Problem(Entry("", icon)));
            StringAssert.Contains("several \"a\"", Problem(Entry("a", icon), Entry("a", icon)));
            StringAssert.Contains("\"a\" has no picture", Problem(Entry("a", null)));
            StringAssert.Contains("\"a\" is not a 2D texture", Problem(Entry("a", cube)));
        }
    }
}
