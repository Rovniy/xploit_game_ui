using System.Collections;
using System.Collections.Generic;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.EventSystems;
using UnityEngine.TestTools;
using UnityEngine.UI;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// The way from the devices to the page: which view has the keyboard, what a
    /// key is called, and what the pointer does at the edges of a view. The
    /// devices are replaced by <see cref="FakeSource"/>.
    /// </summary>
    public class WebInputTests
    {
        const int SettleFrames = 14;

        // Reports every event as "type:key:code", and the state of the page when asked.
        const string Page =
            "<html><body style=\"margin:0\">" +
            "<input id=\"field\" style=\"position:absolute;left:0;top:0;width:100px;height:30px\">" +
            "<div id=\"button\" style=\"position:absolute;left:0;top:40px;width:100px;height:30px;background:#ff0000\"></div>" +
            "<div id=\"scroll\" style=\"position:absolute;left:0;top:80px;width:100px;height:100px;overflow:auto\">" +
            "<div style=\"height:5000px\"></div></div>" +
            "<script>" +
            "for (const type of ['mousemove', 'mousedown', 'mouseup', 'click', 'keydown', 'keyup'])" +
            "  document.addEventListener(type, e => Unity.emit('event'," +
            "    type + (e.key ? ':' + e.key + ':' + e.code + (e.ctrlKey ? ':ctrl' : '') : ''), e.buttons || 0));" +
            "Unity.on('ask', () => Unity.emit('answer', document.getElementById('field').value," +
            "  document.getElementById('scroll').scrollTop));" +
            "</script></body></html>";

        internal sealed class FakeSource : IWebInputSource
        {
            readonly HashSet<string> m_held = new HashSet<string>();
            readonly HashSet<string> m_pressed = new HashSet<string>();
            string m_text;
            int m_frame;

            public WebModifiers Modifiers { get; set; }
            public bool AltGraph { get; set; }
            public WebMouseButtons Buttons { get; set; }
            public bool WasPointerPressed { get; set; }
            public bool AnyKey => m_held.Count > 0 || Pressed.Count > 0;

            // A key counts as pressed in the frame it went down and no longer.
            HashSet<string> Pressed
            {
                get
                {
                    if (m_frame != Time.frameCount)
                    {
                        m_frame = Time.frameCount;
                        m_pressed.Clear();
                    }
                    return m_pressed;
                }
            }

            public void Press(string code, string text = null)
            {
                Assert.GreaterOrEqual(WebKey.IndexOf(code), 0, code + " is a key");
                Pressed.Add(code);
                m_held.Add(code);
                m_text += text;
            }

            public void Release(string code) => m_held.Remove(code);

            public void Type(string text) => m_text += text;

            // Asked once a frame, when it is settled which view has the keyboard.
            public System.Func<string> Typing;

            public bool WasKeyPressed(int key) => Pressed.Contains(WebKey.All[key].Code);

            public bool IsKeyHeld(int key) => m_held.Contains(WebKey.All[key].Code);

            public string LayoutCharacter(int key, bool shift) => null;

            public string ReadText()
            {
                var text = m_text ?? Typing?.Invoke();
                m_text = null;
                return text;
            }

            public bool TryGetPointer(out Vector2 position)
            {
                position = Vector2.zero;
                return false;
            }
        }

        // Reports a wheel notch as 6, which is what InputSystemUIInputModule does.
        sealed class SixPerNotchModule : BaseInputModule
        {
            public override void Process()
            {
            }

            public override Vector2 ConvertPointerEventScrollDeltaToTicks(Vector2 scrollDelta) => scrollDelta / 6f;
        }

        sealed class Client
        {
            public HtmlView View;
            public WebInput Input;
            public readonly List<string> Events = new List<string>();
            public int Buttons; // of the last event
            public string Value;
            public double ScrollTop;

            public int Count(string name) => Events.FindAll(e => e == name).Count;
        }

        readonly List<GameObject> m_objects = new List<GameObject>();
        FakeSource m_source;

        [SetUp]
        public void SetUp()
        {
            m_source = new FakeSource();
            WebInput.Source = m_source;
        }

        [TearDown]
        public void TearDown()
        {
            foreach (var created in m_objects)
            {
                Object.DestroyImmediate(created);
            }
            m_objects.Clear();
            WebInput.Source = null; // the real one is made again when it is needed
        }

        Client Create(string name)
        {
            var go = new GameObject(name, typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            m_objects.Add(go);
            go.SetActive(false);
            go.GetComponent<RectTransform>().sizeDelta = new Vector2(200f, 200f);
            var client = new Client { View = go.AddComponent<HtmlView>(), Input = go.AddComponent<WebInput>() };
            client.View.SizeFromRectTransform = false;
            client.View.Size = new Vector2Int(200, 200);
            client.View.On("event", e =>
            {
                client.Events.Add(e.Args.GetString(0));
                client.Buttons = e.Args.GetInt(1);
            });
            client.View.On("answer", e =>
            {
                client.Value = e.Args.GetString(0);
                client.ScrollTop = e.Args.GetNumber(1);
            });
            go.SetActive(true);
            client.View.LoadHtml(Page);
            return client;
        }

        static IEnumerator Settle()
        {
            return TestFrames.Settle(SettleFrames);
        }

        static IEnumerator Ask(params Client[] clients)
        {
            foreach (var client in clients)
            {
                client.View.Send("ask");
            }
            return TestFrames.Settle(SettleFrames);
        }

        static PointerEventData At(Client client, float x, float y)
        {
            var corners = new Vector3[4];
            ((RectTransform)client.View.transform).GetWorldCorners(corners);
            return new PointerEventData(EventSystem.current)
            {
                position = new Vector2(corners[1].x + x, corners[1].y - y),
                button = PointerEventData.InputButton.Left,
            };
        }

        static void Click(Client client, float x, float y)
        {
            client.Input.OnPointerDown(At(client, x, y));
            client.Input.OnPointerUp(At(client, x, y));
        }

        // ---- which view has the keyboard -----------------------------------

        [UnityTest]
        public IEnumerator OnlyTheViewThatWasClickedLastHearsTheKeys()
        {
            var first = Create("first");
            var second = Create("second");
            yield return Settle();

            Click(first, 10f, 10f);
            yield return Settle();
            Assert.AreSame(first.Input, WebInput.Focused);
            Click(second, 10f, 10f);
            yield return Settle();
            Assert.IsTrue(second.Input.HasFocus);
            Assert.IsFalse(first.Input.HasFocus);

            m_source.Press("KeyX", "x");
            yield return null;
            m_source.Release("KeyX");
            yield return Settle();
            yield return Ask(first, second);
            Assert.AreEqual("", first.Value, "its field was clicked earlier and must not get the text");
            Assert.AreEqual("x", second.Value);
        }

        [UnityTest]
        public IEnumerator WithoutAFocusedViewAllOfThemHearHotkeys()
        {
            var first = Create("first");
            var second = Create("second");
            yield return Settle();

            m_source.Press("KeyI", "i");
            yield return null;
            m_source.Release("KeyI");
            yield return Settle();
            CollectionAssert.AreEqual(new[] { "keydown:i:KeyI", "keyup:i:KeyI" }, first.Events);
            CollectionAssert.AreEqual(new[] { "keydown:i:KeyI", "keyup:i:KeyI" }, second.Events);
        }

        [UnityTest]
        public IEnumerator TabNeedsAViewThatHasTheKeyboard()
        {
            var client = Create("view");
            yield return Settle();
            m_source.Press("Tab", "\t");
            yield return null;
            m_source.Release("Tab");
            yield return Settle();
            CollectionAssert.IsEmpty(client.Events, "it would focus a button, and the game's Space would click it");

            client.Input.Focus();
            m_source.Press("Tab", "\t");
            yield return null;
            m_source.Release("Tab");
            yield return Settle();
            CollectionAssert.AreEqual(new[] { "keydown:Tab:Tab", "keyup:Tab:Tab" }, client.Events);
        }

        [UnityTest]
        public IEnumerator AClickElsewhereTakesTheKeyboardAway()
        {
            var client = Create("view");
            yield return Settle();
            Click(client, 10f, 10f);
            yield return Settle();
            Assert.IsTrue(client.View.IsTextInputFocused, "the field has the caret");
            Assert.IsTrue(HtmlViewManager.AnyTextInputFocused);

            m_source.WasPointerPressed = true;
            yield return null;
            m_source.WasPointerPressed = false;
            yield return Settle();
            Assert.IsNull(WebInput.Focused);
            Assert.IsFalse(client.View.IsTextInputFocused, "the document has lost its focus");
            Assert.IsFalse(HtmlViewManager.AnyTextInputFocused);
        }

        [UnityTest]
        public IEnumerator EachChangeOfTheTextFocusIsReportedOnce()
        {
            var client = Create("view");
            var seen = new List<bool>();
            var any = new List<bool>();
            client.View.TextInputFocusChanged += (view, focused) =>
            {
                Assert.AreSame(client.View, view);
                seen.Add(focused);
            };
            System.Action<bool> onAny = focused => any.Add(focused);
            HtmlViewManager.AnyTextInputFocusedChanged += onAny;
            try
            {
                yield return Settle();
                CollectionAssert.IsEmpty(seen, "nothing has the caret yet");

                Click(client, 10f, 10f);
                yield return Settle();
                CollectionAssert.AreEqual(new[] { true }, seen, "the field got the caret");
                CollectionAssert.AreEqual(new[] { true }, any);

                client.View.ExecuteJS("document.activeElement.blur()");
                yield return Settle();
                CollectionAssert.AreEqual(new[] { true, false }, seen, "the page took it away");
                CollectionAssert.AreEqual(new[] { true, false }, any);

                Click(client, 10f, 10f);
                yield return Settle();
                client.View.gameObject.SetActive(false);
                yield return Settle();
                CollectionAssert.AreEqual(new[] { true, false, true, false }, seen, "the page closed with the caret in it");
                CollectionAssert.AreEqual(new[] { true, false, true, false }, any);
            }
            finally
            {
                HtmlViewManager.AnyTextInputFocusedChanged -= onAny;
            }
        }

        [UnityTest]
        public IEnumerator SetFocusGivesTheViewTheKeyboard()
        {
            var first = Create("first");
            var second = Create("second");
            yield return Settle();
            Click(first, 10f, 10f);
            yield return Settle();

            second.View.SetFocus("field");
            yield return Settle();
            Assert.AreSame(second.Input, WebInput.Focused);
            m_source.Press("KeyX", "x");
            yield return null;
            m_source.Release("KeyX");
            yield return Settle();
            yield return Ask(first, second);
            Assert.AreEqual("", first.Value);
            Assert.AreEqual("x", second.Value);
        }

        // ---- keys ----------------------------------------------------------

        [UnityTest]
        public IEnumerator AHeldKeyRepeatsUntilItIsReleased()
        {
            var client = Create("view");
            client.Input.KeyRepeatDelay = 0.05f;
            client.Input.KeyRepeatInterval = 0.02f;
            yield return Settle();
            Click(client, 10f, 10f);
            m_source.Type("abcdef");
            yield return Settle();

            m_source.Press("Backspace", "\b");
            yield return Settle();
            Assert.Greater(client.Count("keydown:Backspace:Backspace"), 1);
            Assert.AreEqual(0, client.Count("keyup:Backspace:Backspace"));

            m_source.Release("Backspace");
            yield return Settle();
            yield return Ask(client);
            Assert.Less(client.Value.Length, 5, "more than one character is gone");
            Assert.AreEqual("keyup:Backspace:Backspace", client.Events[client.Events.Count - 1]);
        }

        [UnityTest]
        public IEnumerator AViewThatIsPausedDoesNotKeepTheKeyboard()
        {
            var menu = Create("menu");
            var hud = Create("hud");
            yield return Settle();
            Click(menu, 10f, 10f);
            yield return Settle();
            Assert.IsTrue(HtmlViewManager.AnyTextInputFocused);

            menu.View.Paused = true; // hidden, as the guide says
            yield return Settle();
            Assert.IsFalse(HtmlViewManager.AnyTextInputFocused, "the player may walk again");
            m_source.Press("KeyI", "i");
            yield return Settle();
            m_source.Release("KeyI");
            Assert.AreEqual(1, hud.Count("keydown:i:KeyI"), "a hotkey of the other page");

            menu.View.Paused = false;
            yield return Settle();
            Assert.IsTrue(HtmlViewManager.AnyTextInputFocused, "the caret is where it was");
            Assert.AreEqual(0, menu.Count("keydown:i:KeyI"));
        }

        [UnityTest]
        public IEnumerator AHeldKeyIsReleasedWhenTheKeyboardGoesElsewhere()
        {
            var first = Create("first");
            var second = Create("second");
            yield return Settle();
            Click(first, 10f, 50f);
            m_source.Press("ArrowUp");
            yield return Settle();
            Assert.AreEqual(0, first.Count("keyup:ArrowUp:ArrowUp"));

            second.Input.Focus();
            yield return Settle();
            Assert.AreEqual(1, first.Count("keyup:ArrowUp:ArrowUp"), "the page would see it held for ever");
        }

        [UnityTest]
        public IEnumerator AltGrTypesACharacterAndIsNoShortcut()
        {
            var client = Create("view");
            yield return Settle();
            Click(client, 10f, 10f);
            m_source.Type("hello");
            yield return Settle();

            // AltGr+A on a Polish keyboard, the way Windows reports it.
            var letter = ((char)0x105).ToString();
            m_source.Modifiers = WebModifiers.Ctrl | WebModifiers.Alt;
            m_source.AltGraph = true;
            m_source.Press("ControlLeft");
            m_source.Press("AltRight");
            m_source.Press("KeyA", letter);
            yield return null;
            m_source.Modifiers = WebModifiers.None;
            m_source.AltGraph = false;
            m_source.Release("ControlLeft");
            m_source.Release("AltRight");
            m_source.Release("KeyA");
            yield return Settle();
            yield return Ask(client);

            Assert.AreEqual("hello" + letter, client.Value, "as Ctrl+A it would replace what is there");
            Assert.AreEqual(1, client.Count("keydown:" + letter + ":KeyA"));
            Assert.AreEqual(1, client.Count("keydown:AltGraph:AltRight"));
            Assert.IsFalse(client.Events.Exists(e => e.Contains("ControlLeft")), "Windows makes that one up");
        }

        [UnityTest]
        public IEnumerator AShortcutCarriesItsLetter()
        {
            var client = Create("view");
            yield return Settle();
            Click(client, 10f, 10f);
            m_source.Type("hello");
            yield return Settle();

            m_source.Modifiers = WebModifiers.Ctrl;
            m_source.Press("ControlLeft");
            m_source.Press("KeyA", ((char)1).ToString()); // Windows types a control character for it
            yield return null;
            m_source.Modifiers = WebModifiers.None;
            m_source.Release("ControlLeft");
            m_source.Release("KeyA");
            m_source.Type("bye");
            yield return Settle();
            yield return Ask(client);
            Assert.AreEqual(1, client.Count("keydown:a:KeyA:ctrl"));
            Assert.AreEqual("bye", client.Value, "select all, then typed over");
        }

        [UnityTest]
        public IEnumerator CtrlVPastesOnce()
        {
            var before = GUIUtility.systemCopyBuffer;
            GUIUtility.systemCopyBuffer = "KEY-1";
            var client = Create("view");
            yield return Settle();
            Click(client, 10f, 10f);
            m_source.Modifiers = WebModifiers.Ctrl;
            m_source.Press("KeyV", ((char)22).ToString()); // Windows types a control character for it
            yield return null;
            GUIUtility.systemCopyBuffer = before;
            m_source.Modifiers = WebModifiers.None;
            m_source.Release("KeyV");
            yield return Settle();
            yield return Ask(client);
            Assert.AreEqual("KEY-1", client.Value);
        }

        // ---- the pointer ---------------------------------------------------

        [UnityTest]
        public IEnumerator AReleaseOutsideTheViewReachesThePage()
        {
            var client = Create("view");
            yield return Settle();
            client.Input.OnPointerDown(At(client, 10f, 50f));
            yield return null;
            client.Input.OnPointerExit(At(client, -30f, 50f));
            client.Input.OnPointerUp(At(client, -30f, 50f));
            yield return Settle();
            Assert.AreEqual(1, client.Count("mouseup"), "a drag has to end");
            Assert.AreEqual(0, client.Count("click"));
        }

        [UnityTest]
        public IEnumerator ADragMovesOnceAFrame()
        {
            var client = Create("view");
            yield return Settle();
            for (int i = 0; i < 5; i++)
            {
                // uGUI calls both for one movement.
                var pointer = At(client, 20f + i * 5f, 50f);
                client.Input.OnPointerMove(pointer);
                client.Input.OnDrag(pointer);
                yield return TestFrames.Settle(2);
            }
            Assert.AreEqual(5, client.Count("mousemove"));
        }

        [UnityTest]
        public IEnumerator ATouchHoldsTheButtonDownWhileItDrags()
        {
            var client = Create("view");
            yield return Settle();
            m_source.Buttons = WebMouseButtons.None; // a finger presses no mouse button
            client.Input.OnPointerDown(At(client, 10f, 50f));
            yield return Settle();
            client.Input.OnDrag(At(client, 30f, 50f));
            yield return Settle();
            Assert.AreEqual(1, client.Count("mousemove"));
            Assert.AreEqual(1, client.Buttons);

            client.Input.OnPointerUp(At(client, 30f, 50f));
            yield return Settle();
            Assert.AreEqual(1, client.Count("mouseup"));
            Assert.AreEqual(0, client.Buttons);
        }

        static PointerEventData Finger(Client client, int id, float x, float y)
        {
            var pointer = At(client, x, y);
            pointer.pointerId = id;
            return pointer;
        }

        [UnityTest]
        public IEnumerator ASecondFingerNeitherMovesNorReleasesTheFirst()
        {
            var client = Create("view");
            yield return Settle();
            client.Input.OnPointerDown(Finger(client, 0, 10f, 50f));
            client.Input.OnPointerDown(Finger(client, 1, 20f, 90f));
            client.Input.OnDrag(Finger(client, 1, 30f, 90f));
            client.Input.OnPointerExit(Finger(client, 1, 30f, 90f));
            client.Input.OnPointerUp(Finger(client, 1, 30f, 90f));
            yield return Settle();
            CollectionAssert.AreEqual(new[] { "mousedown" }, client.Events);

            client.Input.OnDrag(Finger(client, 0, 15f, 50f));
            yield return Settle();
            Assert.AreEqual(1, client.Count("mousemove"));
            Assert.AreEqual(1, client.Buttons, "the first finger still holds the button");
            client.Input.OnPointerUp(Finger(client, 0, 15f, 50f));
            yield return Settle();
            Assert.AreEqual(1, client.Count("mouseup"));
            Assert.AreEqual(1, client.Count("click"));
        }

        [UnityTest]
        public IEnumerator AFingerThatCameSecondStaysWithoutEffectUntilItIsUp()
        {
            var client = Create("view");
            yield return Settle();
            client.Input.OnPointerDown(Finger(client, 0, 10f, 50f));
            client.Input.OnPointerDown(Finger(client, 1, 20f, 50f));
            client.Input.OnPointerUp(Finger(client, 0, 10f, 50f));
            client.Input.OnDrag(Finger(client, 1, 30f, 50f));
            client.Input.OnPointerUp(Finger(client, 1, 30f, 50f));
            yield return Settle();
            CollectionAssert.AreEqual(new[] { "mousedown", "mouseup", "click" }, client.Events);

            client.Input.OnPointerDown(Finger(client, 1, 30f, 50f));
            client.Input.OnPointerUp(Finger(client, 1, 30f, 50f));
            yield return Settle();
            Assert.AreEqual(2, client.Count("click"), "its next touch is a new one");
        }

        [UnityTest]
        public IEnumerator TheButtonsOfAMouseAreOnePointer()
        {
            var client = Create("view");
            yield return Settle();
            var left = Finger(client, PointerInputModule.kMouseLeftId, 10f, 50f);
            var right = Finger(client, PointerInputModule.kMouseRightId, 10f, 50f);
            right.button = PointerEventData.InputButton.Right;
            client.Input.OnPointerDown(left);
            client.Input.OnPointerDown(right);
            client.Input.OnPointerUp(left);
            client.Input.OnPointerUp(right);
            yield return Settle();
            Assert.AreEqual(2, client.Count("mousedown"));
            Assert.AreEqual(2, client.Count("mouseup"));
            Assert.AreEqual(0, client.Buttons);
        }

        [UnityTest]
        public IEnumerator AFingerIsForgottenWhenItsEventSystemIsSwitchedOff()
        {
            var events = new GameObject("EventSystem", typeof(EventSystem));
            m_objects.Add(events);
            var client = Create("view");
            yield return Settle();
            client.Input.OnPointerDown(Finger(client, 7, 10f, 50f));
            events.SetActive(false); // nobody reports the release now
            yield return Settle();
            events.SetActive(true);
            client.Input.OnPointerDown(Finger(client, 8, 10f, 50f));
            client.Input.OnPointerUp(Finger(client, 8, 10f, 50f));
            yield return Settle();
            Assert.AreEqual(2, client.Count("mousedown"), "the page would be dead to every later touch");
            Assert.AreEqual(1, client.Count("mouseup"));
        }

        [UnityTest]
        public IEnumerator OneNotchScrollsTheSameWithEveryInputModule()
        {
            var events = new GameObject("EventSystem", typeof(EventSystem), typeof(SixPerNotchModule));
            m_objects.Add(events);
            var client = Create("view");
            yield return Settle();
            Assert.IsNotNull(EventSystem.current.currentInputModule, "the module is active");

            var pointer = At(client, 10f, 100f);
            pointer.scrollDelta = new Vector2(0f, -6f);
            client.Input.OnScroll(pointer);
            yield return Settle();
            yield return Ask(client);
            Assert.AreEqual(100.0, client.ScrollTop, 0.5);
        }

        [UnityTest]
        public IEnumerator EmptyPartsOfThePageLetThePointerThrough()
        {
            var client = Create("view");
            yield return Settle();
            var button = At(client, 10f, 50f).position;
            var empty = At(client, 150f, 50f).position;
            var outside = At(client, -10f, 50f).position;

            Assert.IsTrue(client.View.HitTest(new Vector2(10f, 50f)));
            Assert.IsFalse(client.View.HitTest(new Vector2(150f, 50f)));
            Assert.IsTrue(client.Input.IsRaycastLocationValid(button, null));
            Assert.IsFalse(client.Input.IsRaycastLocationValid(empty, null), "that click belongs to the game");
            Assert.IsFalse(client.Input.IsRaycastLocationValid(outside, null));

            client.Input.PassThroughEmptyAreas = false;
            Assert.IsTrue(client.Input.IsRaycastLocationValid(empty, null));
        }

        [UnityTest]
        public IEnumerator AGraphicOverAnEmptyPartStillGetsThePointer()
        {
            var client = Create("view");
            var child = new GameObject("child", typeof(RectTransform), typeof(CanvasRenderer), typeof(Image));
            child.transform.SetParent(client.View.transform, false);
            child.GetComponent<RectTransform>().sizeDelta = new Vector2(40f, 40f); // 80 to 120 in the page
            yield return Settle();

            // uGUI asks the filters of every parent about a hit on the child.
            Assert.IsTrue(client.Input.IsRaycastLocationValid(At(client, 110f, 90f).position, null));
            Assert.IsFalse(client.Input.IsRaycastLocationValid(At(client, 150f, 90f).position, null));
        }
    }
}
