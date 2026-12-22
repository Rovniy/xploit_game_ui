using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Text;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;
using UnityEngine.UI;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// localStorage: kept in the file of HtmlViewManager.LocalStorageFile, read again
    /// in the next run of the game, emptied by ClearLocalStorage.
    /// </summary>
    public class LocalStorageTests
    {
        const int SettleFrames = 12;

        string m_file;
        GameObject m_object;
        readonly List<string> m_seen = new List<string>();

        [SetUp]
        public void SetUp()
        {
            m_seen.Clear();
            m_file = Path.Combine(Application.temporaryCachePath, "xgu-local-storage-test", "localStorage.bin");
            if (File.Exists(m_file))
            {
                File.Delete(m_file);
            }
            HtmlViewManager.LocalStorageFile = m_file;
        }

        [TearDown]
        public void TearDown()
        {
            if (m_object != null)
            {
                Object.Destroy(m_object);
            }
            HtmlViewManager.ClearLocalStorage();
            HtmlViewManager.LocalStorageFile = HtmlViewManager.DefaultLocalStorageFile;
            var directory = Path.GetDirectoryName(m_file);
            if (Directory.Exists(directory))
            {
                Directory.Delete(directory, true);
            }
        }

        HtmlView OpenView(string script)
        {
            m_object = new GameObject("HtmlView", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            var view = m_object.AddComponent<HtmlView>();
            view.SizeFromRectTransform = false;
            view.Size = new Vector2Int(64, 64);
            view.DrawTestFrameOnEnable = false;
            view.On("seen", e => m_seen.Add(e.Args.GetString(0)));
            Assert.IsTrue(view.IsCreated, "native view was not created");
            view.LoadHtml("<script>" + script + "</script>");
            return view;
        }

        [UnityTest]
        public IEnumerator WhatAPageSetsIsThereInTheNextRunOfTheGame()
        {
            OpenView("localStorage.setItem('volume', '7'); Unity.emit('seen', 'set');");
            yield return TestFrames.Settle(SettleFrames);
            Object.Destroy(m_object);
            yield return null;

            // Another file writes what waits to this one; then an empty memory, as
            // when the game starts again.
            HtmlViewManager.LocalStorageFile = null;
            Assert.IsTrue(File.Exists(m_file), "the file was not written");
            Assert.AreEqual("XGUSTOR1", Encoding.ASCII.GetString(File.ReadAllBytes(m_file), 0, 8));
            HtmlViewManager.ClearLocalStorage();
            HtmlViewManager.LocalStorageFile = m_file;

            OpenView("Unity.emit('seen', String(localStorage.getItem('volume')));");
            yield return TestFrames.Settle(SettleFrames);
            CollectionAssert.AreEqual(new[] { "set", "7" }, m_seen);
        }

        [UnityTest]
        public IEnumerator ClearingTellsThePagesAndDeletesTheFile()
        {
            OpenView("addEventListener('storage', e => Unity.emit('seen', String(e.key) + ' ' + localStorage.length));" +
                     "localStorage.a = '1';");
            yield return TestFrames.Settle(SettleFrames);
            HtmlViewManager.LocalStorageFile = m_file; // writes it now
            Assert.IsTrue(File.Exists(m_file), "the file was not written");

            HtmlViewManager.ClearLocalStorage();
            yield return TestFrames.Settle(SettleFrames);
            Assert.IsFalse(File.Exists(m_file), "the file is still there");
            CollectionAssert.AreEqual(new[] { "null 0" }, m_seen, "the page that set a value is not told of it");
        }

        [UnityTest]
        public IEnumerator AFileThatIsInUseIsEmptiedLater()
        {
            OpenView("localStorage.volume = '7';");
            yield return TestFrames.Settle(SettleFrames);
            HtmlViewManager.LocalStorageFile = m_file; // writes it now
            var full = new FileInfo(m_file).Length;

            using (new FileStream(m_file, FileMode.Open, FileAccess.Read, FileShare.None)) // a virus scanner
            {
                HtmlViewManager.ClearLocalStorage();
            }
            yield return TestFrames.Until(() => new FileInfo(m_file).Length < full);

            HtmlViewManager.LocalStorageFile = null;
            HtmlViewManager.LocalStorageFile = m_file; // reads it, as the next run of the game does
            Object.Destroy(m_object);
            OpenView("Unity.emit('seen', String(localStorage.length));");
            yield return TestFrames.Settle(SettleFrames);
            CollectionAssert.AreEqual(new[] { "0" }, m_seen);
        }
    }
}
