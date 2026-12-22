#if XGU_INPUT_SYSTEM && ENABLE_INPUT_SYSTEM && !ENABLE_LEGACY_INPUT_MANAGER
using System.Collections;
using System.Collections.Generic;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.EventSystems;
using UnityEngine.InputSystem;
using UnityEngine.InputSystem.LowLevel;
using UnityEngine.InputSystem.UI;
using UnityEngine.TestTools;
using UnityEngine.UI;
using TouchPhase = UnityEngine.InputSystem.TouchPhase;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// The way from the devices of the Input System to the page, with devices that exist only
    /// for the test. Compiled when the project uses the Input System alone, which the Sandbox
    /// does not: CONTRIBUTING.md says how to run them.
    /// </summary>
    public class InputSystemTests
    {
        const string Page =
            "<body style='margin:0'>" +
            "<input id=field style='position:absolute;left:0;top:0;width:200px;height:30px'>" +
            "<div style='position:absolute;left:0;top:40px;width:200px;height:50px;background:#f00'></div>" +
            "<div id=scroll style='position:absolute;left:0;top:100px;width:200px;height:100px;overflow:auto;background:#00f'>" +
            "<div style='height:5000px'></div></div>" +
            "<script>" +
            "for (const type of ['mousemove', 'mousedown', 'mouseup', 'click', 'keydown'])" +
            "  document.addEventListener(type, e => Unity.emit('event', type + (e.code ? ':' + e.key + ':' + e.code : ''), e.buttons || 0));" +
            "Unity.on('ask', () => Unity.emit('answer', document.getElementById('field').value," +
            "  document.getElementById('scroll').scrollTop));" +
            "</script>";

        readonly List<GameObject> m_objects = new List<GameObject>();
        readonly List<InputDevice> m_devices = new List<InputDevice>();
        readonly List<string> m_events = new List<string>();
        InputSettings.BackgroundBehavior m_background;
        InputSettings.EditorInputBehaviorInPlayMode m_editor;
        bool m_runInBackground;
        HtmlView m_view;
        int m_buttons;
        string m_value;
        double m_scrollTop;

        [SetUp]
        public void SetUp()
        {
            // The window of a test run has no focus.
            m_background = InputSystem.settings.backgroundBehavior;
            m_editor = InputSystem.settings.editorInputBehaviorInPlayMode;
            m_runInBackground = Application.runInBackground;
            InputSystem.settings.backgroundBehavior = InputSettings.BackgroundBehavior.IgnoreFocus;
            InputSystem.settings.editorInputBehaviorInPlayMode =
                InputSettings.EditorInputBehaviorInPlayMode.AllDeviceInputAlwaysGoesToGameView;
            Application.runInBackground = true;
        }

        [TearDown]
        public void TearDown()
        {
            foreach (var created in m_objects)
            {
                Object.DestroyImmediate(created);
            }
            m_objects.Clear();
            foreach (var device in m_devices)
            {
                InputSystem.RemoveDevice(device);
            }
            m_devices.Clear();
            m_events.Clear();
            WebInput.Source = null;
            InputSystem.settings.backgroundBehavior = m_background;
            InputSystem.settings.editorInputBehaviorInPlayMode = m_editor;
            Application.runInBackground = m_runInBackground;
        }

        T Add<T>() where T : InputDevice
        {
            var device = InputSystem.AddDevice<T>();
            device.MakeCurrent();
            m_devices.Add(device);
            return device;
        }

        IEnumerator Open(string page = Page, bool selectable = false)
        {
            var events = new GameObject("EventSystem");
            events.SetActive(false);
            events.AddComponent<EventSystem>();
            events.AddComponent<InputSystemUIInputModule>().AssignDefaultActions();
            events.SetActive(true);
            m_objects.Add(events);
            var canvas = new GameObject("Canvas", typeof(Canvas), typeof(GraphicRaycaster));
            canvas.GetComponent<Canvas>().renderMode = RenderMode.ScreenSpaceOverlay;
            m_objects.Add(canvas);
            var go = new GameObject("view", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            go.SetActive(false);
            go.transform.SetParent(canvas.transform, false);
            go.GetComponent<RectTransform>().sizeDelta = new Vector2(200f, 200f);
            m_view = go.AddComponent<HtmlView>();
            go.AddComponent<WebInput>();
            if (selectable)
            {
                go.AddComponent<WebSelectable>();
            }
            m_view.SizeFromRectTransform = false;
            m_view.Size = new Vector2Int(200, 200);
            m_view.On("event", e =>
            {
                m_events.Add(e.Args.GetString(0));
                m_buttons = e.Args.GetInt(1);
            });
            m_view.On("answer", e =>
            {
                m_value = e.Args.GetString(0);
                m_scrollTop = e.Args.GetNumber(1);
            });
            go.SetActive(true);
            m_view.LoadHtml(page);
            yield return Settle();
        }

        static IEnumerator Settle() => TestFrames.Settle(14);

        IEnumerator Ask()
        {
            m_view.Send("ask");
            return Settle();
        }

        Vector2 At(float x, float y)
        {
            var corners = new Vector3[4];
            ((RectTransform)m_view.transform).GetWorldCorners(corners);
            return new Vector2(corners[1].x + x, corners[1].y - y);
        }

        int Count(string name) => m_events.FindAll(e => e == name).Count;

        // ---- the source ----------------------------------------------------

        [Test]
        public void EveryKeyIsFoundOnTheKeyboard()
        {
            var keyboard = Add<Keyboard>();
            var source = new InputSystemSource();
            for (int i = 0; i < WebKey.All.Length; i++)
            {
                var found = new List<string>();
                foreach (var control in keyboard.allKeys)
                {
                    InputSystem.QueueStateEvent(keyboard, new KeyboardState(control.keyCode));
                    InputSystem.Update();
                    if (source.IsKeyHeld(i))
                    {
                        found.Add(control.keyCode.ToString());
                        Assert.IsTrue(source.WasKeyPressed(i), WebKey.All[i].Code);
                        Assert.IsTrue(source.AnyKey, WebKey.All[i].Code);
                    }
                    InputSystem.QueueStateEvent(keyboard, new KeyboardState());
                    InputSystem.Update();
                }
                Assert.AreEqual(1, found.Count, $"{WebKey.All[i].Code} is {string.Join(", ", found)}");
            }
        }

        [Test]
        public void ModifiersTextAndButtonsAreRead()
        {
            var keyboard = Add<Keyboard>();
            var mouse = Add<Mouse>();
            var source = new InputSystemSource();
            Assert.IsNull(source.ReadText());
            InputSystem.QueueTextEvent(keyboard, 'h');
            InputSystem.QueueTextEvent(keyboard, 'i');
            InputSystem.QueueStateEvent(keyboard, new KeyboardState(Key.LeftShift, Key.RightCtrl));
            InputSystem.QueueStateEvent(mouse, new MouseState { position = new Vector2(3f, 4f) }.WithButton(MouseButton.Right));
            InputSystem.Update();
            Assert.AreEqual("hi", source.ReadText());
            Assert.IsNull(source.ReadText(), "it is read once");
            Assert.AreEqual(WebModifiers.Shift | WebModifiers.Ctrl, source.Modifiers);
            Assert.IsFalse(source.AltGraph);
            Assert.AreEqual(WebMouseButtons.Right, source.Buttons);
            Assert.IsTrue(source.WasPointerPressed);
            Assert.IsTrue(source.TryGetPointer(out var position));
            Assert.AreEqual(new Vector2(3f, 4f), position);
        }

        // ---- up to the page ------------------------------------------------

        [UnityTest]
        public IEnumerator TheMouseClicksAndScrolls()
        {
            var mouse = Add<Mouse>();
            yield return Open();
            InputSystem.QueueStateEvent(mouse, new MouseState { position = At(50f, 60f) });
            yield return Settle();
            Assert.Greater(Count("mousemove"), 0);
            InputSystem.QueueStateEvent(mouse, new MouseState { position = At(50f, 60f) }.WithButton(MouseButton.Left));
            yield return Settle();
            Assert.AreEqual(1, Count("mousedown"));
            Assert.AreEqual(1, m_buttons);
            InputSystem.QueueStateEvent(mouse, new MouseState { position = At(50f, 60f) });
            yield return Settle();
            Assert.AreEqual(1, Count("mouseup"));
            Assert.AreEqual(1, Count("click"));

            InputSystem.QueueStateEvent(mouse, new MouseState { position = At(50f, 150f) });
            yield return Settle();
            InputSystem.QueueStateEvent(mouse, new MouseState { position = At(50f, 150f), scroll = new Vector2(0f, -1f) });
            yield return Settle();
            yield return Ask();
            Assert.AreEqual(100.0, m_scrollTop, 0.5, "one notch");
        }

        [UnityTest]
        public IEnumerator TheKeyboardTypesIntoTheFieldThatWasClicked()
        {
            var mouse = Add<Mouse>();
            var keyboard = Add<Keyboard>();
            yield return Open();
            InputSystem.QueueStateEvent(mouse, new MouseState { position = At(50f, 10f) }.WithButton(MouseButton.Left));
            yield return Settle();
            InputSystem.QueueStateEvent(mouse, new MouseState { position = At(50f, 10f) });
            yield return Settle();
            Assert.IsTrue(m_view.IsTextInputFocused);

            InputSystem.QueueStateEvent(keyboard, new KeyboardState(Key.X));
            InputSystem.QueueTextEvent(keyboard, 'x');
            yield return Settle();
            InputSystem.QueueStateEvent(keyboard, new KeyboardState());
            yield return Settle();
            yield return Ask();
            Assert.AreEqual("x", m_value);
            Assert.AreEqual(1, Count("keydown:x:KeyX"));
        }

        [UnityTest]
        public IEnumerator AGamepadAndTheArrowKeysMoveTheFocus()
        {
            var gamepad = Add<Gamepad>();
            var keyboard = Add<Keyboard>();
            yield return Open(
                "<style>body { margin: 0 } button { display: block; width: 100px; height: 30px }</style>" +
                "<button id=a></button><button id=b></button><button id=c></button><script>" +
                "for (const type of ['focusin', 'click', 'keydown'])" +
                "  document.addEventListener(type, e => Unity.emit('event', type + ' ' + (e.key || e.target.id)));" +
                "</script>", true);
            var below = new GameObject("below", typeof(RectTransform), typeof(CanvasRenderer), typeof(Image), typeof(Button));
            below.transform.SetParent(m_view.transform.parent, false);
            below.GetComponent<RectTransform>().anchoredPosition = new Vector2(0f, -200f);
            IEnumerator Press(GamepadButton button)
            {
                InputSystem.QueueStateEvent(gamepad, new GamepadState(button));
                yield return null;
                yield return null;
                InputSystem.QueueStateEvent(gamepad, new GamepadState());
                yield return Settle();
            }
            m_view.SetFocus("a");
            yield return Settle();
            m_events.Clear();

            yield return Press(GamepadButton.DpadDown);
            CollectionAssert.AreEqual(new[] { "focusin b" }, m_events);
            yield return Press(GamepadButton.South);
            CollectionAssert.AreEqual(new[] { "focusin b", "keydown Enter", "click b" }, m_events);
            yield return Press(GamepadButton.East);
            Assert.AreEqual("keydown Escape", m_events[m_events.Count - 1]);
            m_events.Clear();

            InputSystem.QueueStateEvent(keyboard, new KeyboardState(Key.DownArrow));
            yield return null;
            yield return null;
            InputSystem.QueueStateEvent(keyboard, new KeyboardState());
            yield return Settle();
            CollectionAssert.AreEqual(new[] { "focusin c" }, m_events, "one step, and no keydown");
            InputSystem.QueueStateEvent(keyboard, new KeyboardState(Key.Enter));
            yield return null;
            yield return null;
            InputSystem.QueueStateEvent(keyboard, new KeyboardState());
            yield return Settle();
            CollectionAssert.AreEqual(new[] { "focusin c", "keydown Enter", "click c" }, m_events, "one click");

            yield return Press(GamepadButton.DpadDown);
            Assert.AreSame(below, EventSystem.current.currentSelectedGameObject);
            m_events.Clear();
            yield return Press(GamepadButton.DpadUp);
            Assert.AreSame(m_view.gameObject, EventSystem.current.currentSelectedGameObject);
            CollectionAssert.AreEqual(new[] { "focusin c" }, m_events, "back where the player was");
        }

        [UnityTest]
        public IEnumerator OnlyTheFirstFingerIsTheMouse()
        {
            var screen = Add<Touchscreen>();
            yield return Open();
            void Touch(int id, TouchPhase phase, float x, float y) => InputSystem.QueueStateEvent(screen,
                new TouchState { touchId = id, phase = phase, position = At(x, y) });

            Touch(1, TouchPhase.Began, 50f, 60f);
            yield return Settle();
            Touch(2, TouchPhase.Began, 150f, 60f);
            yield return Settle();
            Touch(2, TouchPhase.Moved, 160f, 60f);
            yield return Settle();
            Touch(2, TouchPhase.Ended, 160f, 60f);
            yield return Settle();
            Assert.AreEqual(1, Count("mousedown"));
            Assert.AreEqual(0, Count("mouseup"), "the first finger is still down");
            Touch(1, TouchPhase.Ended, 50f, 60f);
            yield return Settle();
            Assert.AreEqual(1, Count("mouseup"));
            Assert.AreEqual(1, Count("click"));

            Touch(3, TouchPhase.Began, 50f, 60f);
            yield return Settle();
            Touch(3, TouchPhase.Ended, 50f, 60f);
            yield return Settle();
            Assert.AreEqual(2, Count("click"), "the next touch has another id");
        }
    }
}
#endif
