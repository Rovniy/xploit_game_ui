using System.Collections;
using System.Collections.Generic;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;
using UnityEngine.UI;

namespace Xploit.GameUI.Tests
{
    /// <summary>Copy, cut and paste between a page and the clipboard of the system.</summary>
    public class ClipboardTests
    {
        const float WaitSeconds = 10f;

        const string Page =
            "<input id='f' value='one two'>" +
            "<script>" +
            "const f = document.getElementById('f'); f.focus();" +
            "f.addEventListener('input', () => Unity.emit('said', f.value));" +
            "Unity.on('run', (script) => new Function(script)());" +
            "Unity.emit('said', 'ready');" +
            "</script>";

        readonly List<string> m_said = new List<string>();
        GameObject m_object;
        HtmlView m_view;
        string m_before;

        [SetUp]
        public void SetUp()
        {
            m_before = GUIUtility.systemCopyBuffer;
            GUIUtility.systemCopyBuffer = "untouched";
            m_said.Clear();
        }

        [TearDown]
        public void TearDown()
        {
            GUIUtility.systemCopyBuffer = m_before;
            if (m_object != null)
            {
                Object.Destroy(m_object);
            }
        }

        IEnumerator Open()
        {
            m_object = new GameObject("HtmlView", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            m_object.SetActive(false);
            m_view = m_object.AddComponent<HtmlView>();
            m_view.SizeFromRectTransform = false;
            m_view.Size = new Vector2Int(200, 100);
            m_view.On("said", e => m_said.Add(e.Args.GetString(0)));
            m_object.SetActive(true);
            m_view.LoadHtml(Page);
            return Until("ready");
        }

        IEnumerator Until(string said) => TestFrames.Until(() => m_said.Contains(said), WaitSeconds);

        void Ctrl(string key, string text = null)
        {
            var input = WebInputEvent.Keyboard(WebInputType.KeyDown, key);
            input.Modifiers = WebModifiers.Ctrl;
            input.Text = text;
            m_view.SendInput(input);
        }

        [UnityTest]
        public IEnumerator CtrlVPastesTheClipboard()
        {
            yield return Open();
            GUIUtility.systemCopyBuffer = "три \"3\"";
            m_view.Send("run", "f.select()");
            Ctrl("v");
            yield return Until("три \"3\"");
            CollectionAssert.Contains(m_said, "три \"3\"");
        }

        [UnityTest]
        public IEnumerator TheGameCanPasteATextOfItsOwn()
        {
            yield return Open();
            m_view.Send("run", "f.select()");
            Ctrl("v", "from the game");
            yield return Until("from the game");
            CollectionAssert.Contains(m_said, "from the game");
        }

        [UnityTest]
        public IEnumerator CtrlCAndCtrlXFillTheClipboard()
        {
            yield return Open();
            m_view.Send("run", "f.setSelectionRange(0, 3)");
            Ctrl("c");
            yield return TestFrames.Until(() => GUIUtility.systemCopyBuffer == "one", WaitSeconds);
            Assert.AreEqual("one", GUIUtility.systemCopyBuffer);

            m_view.Send("run", "f.setSelectionRange(3, 7)");
            Ctrl("x");
            yield return TestFrames.Until(() => GUIUtility.systemCopyBuffer == " two", WaitSeconds);
            Assert.AreEqual(" two", GUIUtility.systemCopyBuffer);
            yield return Until("one");
            CollectionAssert.Contains(m_said, "one");
        }

        [UnityTest]
        public IEnumerator AScriptCopies()
        {
            yield return Open();
            m_view.Send("run", "navigator.clipboard.writeText('a\\nкод').then(() => Unity.emit('said', 'copied'))");
            yield return TestFrames.Until(() => GUIUtility.systemCopyBuffer == "a\nкод", WaitSeconds);
            Assert.AreEqual("a\nкод", GUIUtility.systemCopyBuffer);
            yield return Until("copied");
            CollectionAssert.Contains(m_said, "copied");
        }

        [UnityTest]
        public IEnumerator AScriptReadsOnlyWhenTheGameAllowsIt()
        {
            const string read = "navigator.clipboard.readText()" +
                                ".then((text) => Unity.emit('said', 'read ' + text), (e) => Unity.emit('said', e.name))";
            yield return Open();
            m_view.Send("run", read);
            yield return Until("NotAllowedError");
            CollectionAssert.Contains(m_said, "NotAllowedError");

            m_view.AllowClipboardRead = true;
            m_view.Send("run", read);
            yield return Until("read untouched");
            CollectionAssert.Contains(m_said, "read untouched");
        }
    }
}
