using System.Collections.Generic;
using System.Text;
using UnityEngine;
using UnityEngine.EventSystems;
using UnityEngine.UI;

namespace Xploit.GameUI
{
    /// <summary>
    /// Feeds Unity input into an <see cref="HtmlView"/>.
    ///
    /// Pointer input arrives through the uGUI event interfaces, so it already
    /// respects the Canvas, the RectTransform and any scaling; that is also what
    /// makes a view on a world-space canvas clickable. Keyboard input comes from
    /// the Input Manager or the Input System, whichever the project uses.
    ///
    /// One view has the keyboard at a time: the one that was clicked last, or
    /// whose page focused a text field itself. While none has it, after a click
    /// outside every view for example, all of them hear the keys, so hotkeys work
    /// without a click. Only Tab needs a focused view: call <see cref="Focus"/>
    /// when a menu opens that is to be used with the keyboard. See also
    /// <see cref="HtmlViewManager.AnyTextInputFocused"/>.
    ///
    /// For a gamepad add a <see cref="WebSelectable"/> beside it.
    ///
    /// On a canvas the GameObject needs a Graphic with Raycast Target on (the
    /// RawImage the view draws into). On a mesh (<see cref="HtmlView.TargetRenderer"/>)
    /// it needs a Collider, and the camera a PhysicsRaycaster; a non-convex
    /// MeshCollider maps the hit through the mesh UVs, any other collider as a
    /// quad. Either way the scene needs an EventSystem.
    /// </summary>
    [AddComponentMenu("Xploit/Game UI/Web Input")]
    [RequireComponent(typeof(HtmlView))]
    [DisallowMultipleComponent]
    public sealed class WebInput : MonoBehaviour,
        IPointerMoveHandler,
        IPointerDownHandler,
        IPointerUpHandler,
        IPointerExitHandler,
        IDragHandler,
        IScrollHandler,
        ICanvasRaycastFilter
    {
        [Tooltip("Forward keyboard input to the document while this component is enabled.")]
        [SerializeField] bool m_captureKeyboard = true;

        [Tooltip("Seconds a key is held before its keydown repeats. 0 turns the repeat off.")]
        [SerializeField] float m_keyRepeatDelay = 0.5f;

        [Tooltip("Seconds between two repeats of a held key.")]
        [SerializeField] float m_keyRepeatInterval = 0.033f;

        [Tooltip("Wheel notches to CSS pixels. Browsers scroll about 100 px per notch.")]
        [SerializeField] float m_scrollScale = 100f;

        [Tooltip("Let the pointer through where the page shows nothing, so that a full-screen HUD does not keep " +
                 "clicks from the game and from UI behind it. Only on a canvas.")]
        [SerializeField] bool m_passThroughEmptyAreas = true;

        HtmlView m_view;

        struct HeldKey
        {
            public int Index;
            public string Key;
        }

        readonly List<HeldKey> m_heldKeys = new List<HeldKey>();
        int m_repeatKey = -1;
        bool m_repeatsWithText;
        double m_nextRepeat;
        bool m_wasEditing;
        WebMouseButtons m_pressedButtons;
        readonly PressedPointer m_pointer = new PressedPointer();
        Vector2 m_lastMove;
        int m_lastMoveFrame = -1;

        public bool CaptureKeyboard
        {
            get => m_captureKeyboard;
            set
            {
                if (m_captureKeyboard && !value)
                {
                    ReleaseKeys();
                }
                m_captureKeyboard = value;
            }
        }

        /// <summary>Seconds a key is held before its keydown repeats; 0 turns the repeat off.</summary>
        public float KeyRepeatDelay
        {
            get => m_keyRepeatDelay;
            set => m_keyRepeatDelay = value;
        }

        /// <summary>Seconds between two repeats of a held key.</summary>
        public float KeyRepeatInterval
        {
            get => m_keyRepeatInterval;
            set => m_keyRepeatInterval = value;
        }

        /// <summary>
        /// Lets the pointer through where the page shows nothing (see
        /// <see cref="HtmlView.HitTest"/>), so that a full-screen HUD does not keep
        /// clicks from the game. On by default. Turn it off for a page that listens
        /// for clicks on its empty parts. A mesh always takes the pointer.
        /// </summary>
        public bool PassThroughEmptyAreas
        {
            get => m_passThroughEmptyAreas;
            set => m_passThroughEmptyAreas = value;
        }

        public float ScrollScale
        {
            get => m_scrollScale;
            set => m_scrollScale = value;
        }

        void Awake()
        {
            m_view = GetComponent<HtmlView>();
        }

        void OnEnable()
        {
            if (s_inputs.Count == 0)
            {
                Source.ReadText(); // typed while no view was listening
            }
            s_inputs.Add(this);
            m_wasEditing = false;
        }

        void OnDisable()
        {
            s_inputs.Remove(this);
            ForgetPointer();
            Blur();
        }

        void OnApplicationFocus(bool focused)
        {
            if (!focused)
            {
                ReleaseKeys();
                ForgetPointer();
                SendSimple(WebInputType.WindowBlur);
            }
        }

        // The next move then has no button, which ends a drag of the page.
        void ForgetPointer()
        {
            m_pressedButtons = WebMouseButtons.None;
            m_pointer.Clear();
        }

        // ---- keyboard focus ------------------------------------------------

        static readonly List<WebInput> s_inputs = new List<WebInput>();
        static readonly List<int> s_pressed = new List<int>();
        static WebInput s_focused;
        static int s_pressFrame = -1;
        static bool s_pointerWasPressed;
        static IWebInputSource s_source;

#if UNITY_EDITOR
        internal static void ResetStatics() // see StaticState
        {
            s_inputs.Clear();
            s_pressed.Clear();
            s_childGraphics.Clear();
            s_focused = null;
            s_pressFrame = -1;
            s_pointerWasPressed = false;
        }
#endif

        /// <summary>Where key and button state comes from; the tests put their own here.</summary>
        internal static IWebInputSource Source
        {
            get => s_source ??= WebInputSource.Create();
            set => s_source = value;
        }

        /// <summary>The view that has the keyboard, or null when all of them hear the keys.</summary>
        public static WebInput Focused => s_focused;

        public bool HasFocus => s_focused == this;

        /// <summary>
        /// Gives this view the keyboard and takes it from the others, as a click on
        /// the view does. What the document focuses is up to the page, or to
        /// <see cref="HtmlView.SetFocus"/>. A view with a <see cref="WebSelectable"/> is also
        /// selected in the EventSystem, for a gamepad.
        /// </summary>
        public void Focus()
        {
            if (!isActiveAndEnabled)
            {
                return;
            }
            if (s_focused != this && m_captureKeyboard)
            {
                s_focused = this;
                // All of them: without a focused view any page may have focused a field.
                for (int i = 0; i < s_inputs.Count; i++)
                {
                    if (s_inputs[i] != this)
                    {
                        s_inputs[i].Blur();
                    }
                }
            }
            if (TryGetComponent<WebSelectable>(out var selectable))
            {
                selectable.FollowFocus(true);
            }
        }

        /// <summary>
        /// Takes the keyboard from this view: the document loses its focus, as when
        /// a browser window is left.
        /// </summary>
        public void Blur()
        {
            if (s_focused == this)
            {
                s_focused = null;
            }
            ReleaseKeys();
            LeaveFocus();
            if (TryGetComponent<WebSelectable>(out var selectable))
            {
                selectable.FollowFocus(false);
            }
        }

        /// <summary>The element of the page loses the focus, and the next step shows it again.</summary>
        internal void LeaveFocus() => SendSimple(WebInputType.WindowBlur);

        // ---- the EventSystem, by way of WebSelectable ----------------------

        int m_selectedFrame = -1;

        internal void OnSelected()
        {
            // The key that brought the player here was meant for what was selected before:
            // the Enter that opened a menu must not press its first button as well.
            m_selectedFrame = Time.frameCount;
            Focus();
        }

        /// <summary>
        /// Whether the page gets the key that is down now. The EventSystem makes a move, a
        /// submit and a cancel from the keyboard too, and one press must not count twice.
        /// </summary>
        internal bool HearsPressedKey
        {
            get
            {
                if (!CanListen || (s_focused != null && s_focused != this))
                {
                    return false;
                }
                var source = Source;
                var steps = StepsWithArrows;
                for (int i = 0; i < WebKey.All.Length; i++)
                {
                    if (!WebKey.All[i].IsModifier &&
                        (IsHeld(i) || (source.WasKeyPressed(i) && !(steps && IsArrow(WebKey.All[i].Code)))))
                    {
                        return true;
                    }
                }
                return false;
            }
        }

        /// <summary>A press of the focused element that comes from no key, so the page sees no code.</summary>
        internal void Press(string key)
        {
            var evt = WebInputEvent.Keyboard(WebInputType.KeyDown, key);
            evt.Code = null; // that is how the engine knows, and checks a checkbox too
            evt.Time = Time.realtimeSinceStartupAsDouble;
            m_view.SendInput(evt);
            evt.Type = WebInputType.KeyUp;
            m_view.SendInput(evt);
        }

        // The arrow keys then come as moves of the EventSystem. In a text field they move the caret.
        bool StepsWithArrows =>
            TryGetComponent<WebSelectable>(out var selectable) && selectable.isActiveAndEnabled && !m_view.IsTextInputFocused;

        static bool IsArrow(string code) =>
            code == "ArrowUp" || code == "ArrowDown" || code == "ArrowLeft" || code == "ArrowRight";

        // A paused page takes no input: with the keyboard it would keep the keys from the rest.
        bool CanListen => m_captureKeyboard && m_view != null && m_view.IsCreated && !m_view.Paused;

        // Called by the manager once a frame, when every Update has run.
        internal static void Pump()
        {
            if (s_inputs.Count == 0)
            {
                return;
            }
            for (int i = 0; i < s_inputs.Count; i++)
            {
                if (s_inputs[i].m_pointer.IsLost)
                {
                    s_inputs[i].ForgetPointer();
                }
            }
            var source = Source;
            UpdateFocus(source);
            // Read even when nobody can listen: it must not arrive later instead.
            var text = Printable(source.ReadText());
            if (s_focused != null)
            {
                s_focused.SendKeyboard(source, text);
                return;
            }
            for (int i = 0; i < s_inputs.Count; i++)
            {
                s_inputs[i].SendKeyboard(source, text);
            }
        }

        static void UpdateFocus(IWebInputSource source)
        {
            if (s_focused != null && !s_focused.CanListen)
            {
                s_focused = null;
            }
            // A page may focus a text field itself (autofocus, element.focus()). What
            // is typed then belongs to that page, as if the player had clicked it.
            WebInput editing = null;
            for (int i = 0; i < s_inputs.Count; i++)
            {
                var input = s_inputs[i];
                var isEditing = input.CanListen && input.m_view.IsTextInputFocused;
                if (isEditing && !input.m_wasEditing)
                {
                    editing = input;
                }
                input.m_wasEditing = isEditing;
            }
            if (editing != null)
            {
                editing.Focus();
                editing.m_selectedFrame = -1; // it was typed into this page
            }
            // With the Input System updating in FixedUpdate one press can be reported
            // for several frames; only the first of them came with an OnPointerDown.
            var pressed = source.WasPointerPressed;
            if (pressed && !s_pointerWasPressed && s_pressFrame != Time.frameCount && s_focused != null)
            {
                s_focused.Blur(); // the press was outside every view that listens
            }
            s_pointerWasPressed = pressed;
        }

        // ---- pointer -------------------------------------------------------

        public void OnPointerMove(PointerEventData eventData) => SendMove(eventData);

        public void OnDrag(PointerEventData eventData) => SendMove(eventData);

        public void OnPointerDown(PointerEventData eventData)
        {
            var follows = m_pointer.Press(eventData);
            if (m_captureKeyboard)
            {
                s_pressFrame = Time.frameCount; // also a second finger is not a press elsewhere
                if (follows)
                {
                    Focus();
                }
            }
            if (!follows)
            {
                return;
            }
            m_pressedButtons |= ToButtons(eventData.button);
            SendPointer(WebInputType.MouseDown, eventData);
        }

        public void OnPointerUp(PointerEventData eventData)
        {
            var stillPressed = m_pressedButtons & ~ToButtons(eventData.button);
            if (!m_pointer.Release(eventData, stillPressed == WebMouseButtons.None))
            {
                return;
            }
            m_pressedButtons = stillPressed;
            SendPointer(WebInputType.MouseUp, eventData);
        }

        public void OnPointerExit(PointerEventData eventData)
        {
            if (m_pointer.Follows(eventData))
            {
                SendSimple(WebInputType.PointerLeave);
            }
        }

        public void OnScroll(PointerEventData eventData)
        {
            if (m_view == null || !m_view.IsCreated)
            {
                return;
            }
            var camera = eventData.pressEventCamera != null ? eventData.pressEventCamera : eventData.enterEventCamera;
            if (!m_view.ScreenToView(eventData.position, camera, out var point))
            {
                return;
            }
            var evt = new WebInputEvent { Type = WebInputType.Wheel, Button = WebMouseButton.None };
            evt.Position = point;
            // Unity scrolls up-positive; the DOM scrolls down-positive.
            var notches = ToNotches(eventData.scrollDelta);
            evt.Delta = new Vector2(notches.x, -notches.y) * m_scrollScale;
            evt.Modifiers = CurrentModifiers(Source);
            evt.Time = Time.realtimeSinceStartupAsDouble;
            m_view.SendInput(evt);
        }

        // What one notch is worth in scrollDelta differs between input modules: 1 in
        // the StandaloneInputModule, 6 by default in the InputSystemUIInputModule.
        static Vector2 ToNotches(Vector2 scrollDelta)
        {
            var eventSystem = EventSystem.current;
            var module = eventSystem != null ? eventSystem.currentInputModule : null;
            return module != null ? module.ConvertPointerEventScrollDeltaToTicks(scrollDelta) : scrollDelta;
        }

        // A drag over the view arrives as OnPointerMove and as OnDrag.
        void SendMove(PointerEventData eventData)
        {
            if (!m_pointer.Follows(eventData))
            {
                return;
            }
            if (m_lastMoveFrame == Time.frameCount && m_lastMove == eventData.position)
            {
                return;
            }
            m_lastMoveFrame = Time.frameCount;
            m_lastMove = eventData.position;
            SendPointer(WebInputType.MouseMove, eventData);
        }

        void SendPointer(WebInputType type, PointerEventData eventData)
        {
            if (m_view == null || !m_view.IsCreated)
            {
                return;
            }
            var camera = eventData.pressEventCamera != null ? eventData.pressEventCamera : eventData.enterEventCamera;
            // A press starts inside. Its moves and its release also count outside the
            // view: the page would otherwise keep dragging, or a button stay pressed.
            if (!m_view.ScreenToView(eventData.position, camera, out var point) && type == WebInputType.MouseDown)
            {
                return;
            }
            var evt = WebInputEvent.Mouse(type, point, ToButton(eventData.button));
            evt.Buttons = Source.Buttons;
            if (type == WebInputType.MouseUp)
            {
                evt.Buttons &= ~ToButtons(eventData.button);
            }
            // A touch or a pen presses no mouse button, and a quick click may be over
            // before the state is read. A move without a button would end the drag.
            evt.Buttons |= m_pressedButtons;
            evt.Modifiers = CurrentModifiers(Source);
            evt.Time = Time.realtimeSinceStartupAsDouble;
            m_view.SendInput(evt);
        }

        void SendSimple(WebInputType type)
        {
            if (m_view == null || !m_view.IsCreated)
            {
                return;
            }
            var evt = new WebInputEvent { Type = type, Button = WebMouseButton.None };
            evt.Time = Time.realtimeSinceStartupAsDouble;
            m_view.SendInput(evt);
        }

        static WebMouseButton ToButton(PointerEventData.InputButton button)
        {
            switch (button)
            {
                case PointerEventData.InputButton.Right: return WebMouseButton.Right;
                case PointerEventData.InputButton.Middle: return WebMouseButton.Middle;
                default: return WebMouseButton.Left;
            }
        }

        static WebMouseButtons ToButtons(PointerEventData.InputButton button)
        {
            switch (button)
            {
                case PointerEventData.InputButton.Right: return WebMouseButtons.Right;
                case PointerEventData.InputButton.Middle: return WebMouseButtons.Middle;
                default: return WebMouseButtons.Left;
            }
        }

        // AltGr is Ctrl+Alt to Windows. A browser reports neither, and here AltGr+A
        // would otherwise be taken for "select all".
        static WebModifiers CurrentModifiers(IWebInputSource source)
        {
            var modifiers = source.Modifiers;
            return source.AltGraph ? modifiers & ~(WebModifiers.Ctrl | WebModifiers.Alt) : modifiers;
        }

        // ---- empty parts of the page ---------------------------------------

        static readonly List<Graphic> s_childGraphics = new List<Graphic>();

        /// <summary>Asked by uGUI whether the pointer hits the RawImage; see <see cref="PassThroughEmptyAreas"/>.</summary>
        public bool IsRaycastLocationValid(Vector2 screenPoint, Camera eventCamera)
        {
            if (!m_passThroughEmptyAreas || !isActiveAndEnabled || m_view == null || !m_view.IsCreated)
            {
                return true;
            }
            if (m_view.ScreenToView(screenPoint, eventCamera, out var point) && m_view.HitTest(point))
            {
                return true;
            }
            // uGUI asks the same question on behalf of every Graphic below this
            // object, and a uGUI button over an empty part of the page has to work.
            if (transform.childCount == 0)
            {
                return false;
            }
            GetComponentsInChildren(false, s_childGraphics);
            var hitsChild = false;
            foreach (var graphic in s_childGraphics)
            {
                hitsChild |= graphic.raycastTarget && graphic != m_view.TargetImage &&
                             RectTransformUtility.RectangleContainsScreenPoint(graphic.rectTransform, screenPoint, eventCamera);
            }
            s_childGraphics.Clear();
            return hitsChild;
        }

        // ---- keyboard ------------------------------------------------------

        void SendKeyboard(IWebInputSource source, string text)
        {
            if (!CanListen)
            {
                m_heldKeys.Clear(); // the document that saw them go down is gone
                m_repeatKey = -1;
                return;
            }
            if (m_selectedFrame == Time.frameCount)
            {
                return;
            }
            var anyKey = source.AnyKey;
            if (!anyKey && text == null && m_heldKeys.Count == 0)
            {
                return;
            }
            var modifiers = CurrentModifiers(source);
            var now = Time.realtimeSinceStartupAsDouble;
            for (int i = 0; i < m_heldKeys.Count; i++)
            {
                var held = m_heldKeys[i];
                if (source.IsKeyHeld(held.Index))
                {
                    continue;
                }
                m_heldKeys.RemoveAt(i--);
                if (m_repeatKey == held.Index)
                {
                    m_repeatKey = -1;
                }
                SendKey(WebInputType.KeyUp, held, modifiers, now, false);
            }
            if (!anyKey || !SendPressedKeys(source, text, modifiers, now))
            {
                SendRepeat(text, modifiers, now);
            }
            if (text != null)
            {
                var evt = WebInputEvent.Typed(text);
                evt.Modifiers = modifiers;
                evt.Time = now;
                m_view.SendInput(evt);
            }
        }

        // Returns whether a key that can repeat went down.
        bool SendPressedKeys(IWebInputSource source, string text, WebModifiers modifiers, double now)
        {
            s_pressed.Clear();
            var printable = 0;
            for (int i = 0; i < WebKey.All.Length; i++)
            {
                if (source.WasKeyPressed(i) && !IsHeld(i))
                {
                    s_pressed.Add(i);
                    printable += WebKey.All[i].IsPrintable ? 1 : 0;
                }
            }
            var repeats = false;
            var altGraph = source.AltGraph;
            var steps = s_pressed.Count > 0 && StepsWithArrows;
            // One character and one key that can have produced it: that is its value,
            // whatever the layout. With more there is no telling which made what.
            var typed = printable == 1 && IsOneCharacter(text) ? text : null;
            foreach (var index in s_pressed)
            {
                var key = WebKey.All[index];
                if (altGraph && key.Code == "ControlLeft")
                {
                    continue; // Windows makes it up for AltGr
                }
                // Tab focuses a button of the page, which Space then clicks. A game
                // that uses both keys itself must not do that to its HUD.
                if (s_focused == null && key.Code == "Tab")
                {
                    continue;
                }
                if (steps && IsArrow(key.Code))
                {
                    continue;
                }
                var held = new HeldKey { Index = index, Key = ValueOf(source, index, typed, modifiers, altGraph) };
                m_heldKeys.Add(held);
                if (!key.IsModifier)
                {
                    m_repeatKey = index;
                    m_repeatsWithText = key.IsPrintable && text != null;
                    m_nextRepeat = now + m_keyRepeatDelay;
                    repeats = true;
                }
                SendKey(WebInputType.KeyDown, held, modifiers, now, false);
            }
            return repeats;
        }

        static string ValueOf(IWebInputSource source, int index, string typed, WebModifiers modifiers, bool altGraph)
        {
            var key = WebKey.All[index];
            if (!key.IsPrintable)
            {
                return altGraph && key.Code == "AltRight" ? "AltGraph" : key.Key;
            }
            var shift = (modifiers & WebModifiers.Shift) != 0;
            var latin = shift ? key.Shifted : key.Key;
            var onLayout = source.LayoutCharacter(index, shift);
            // Shortcuts go by the Latin letter, Ctrl+A for one, also on a layout that
            // has none.
            if ((modifiers & (WebModifiers.Ctrl | WebModifiers.Meta)) != 0)
            {
                return onLayout != null && onLayout[0] < 128 ? onLayout : latin;
            }
            return typed ?? onLayout ?? latin;
        }

        // The key pressed last repeats, as the keyboard itself would. At most once a
        // frame: after a hitch the page gets no burst of them. A key that types
        // follows the system's clock, which the repeated characters come by; a
        // keydown that does not match its character could not cancel it.
        void SendRepeat(string text, WebModifiers modifiers, double now)
        {
            if (m_repeatKey < 0 || m_keyRepeatDelay <= 0f || (m_repeatsWithText ? text == null : now < m_nextRepeat))
            {
                return;
            }
            foreach (var held in m_heldKeys)
            {
                if (held.Index == m_repeatKey)
                {
                    m_nextRepeat = now + Mathf.Max(0.01f, m_keyRepeatInterval);
                    SendKey(WebInputType.KeyDown, held, modifiers, now, true);
                    return;
                }
            }
        }

        // The page saw these keys go down, so it has to see them come up, although
        // the player may still hold them.
        void ReleaseKeys()
        {
            if (m_heldKeys.Count > 0 && m_view != null && m_view.IsCreated)
            {
                var now = Time.realtimeSinceStartupAsDouble;
                foreach (var held in m_heldKeys)
                {
                    SendKey(WebInputType.KeyUp, held, WebModifiers.None, now, false);
                }
            }
            m_heldKeys.Clear();
            m_repeatKey = -1;
        }

        bool IsHeld(int index)
        {
            foreach (var held in m_heldKeys)
            {
                if (held.Index == index)
                {
                    return true;
                }
            }
            return false;
        }

        static bool IsOneCharacter(string text)
        {
            return text != null && (text.Length == 1 || (text.Length == 2 && char.IsSurrogatePair(text[0], text[1])));
        }

        // Backspace, Enter, Tab and the Ctrl+letter codes also arrive as characters,
        // and the page gets those as keys.
        static string Printable(string text)
        {
            if (string.IsNullOrEmpty(text))
            {
                return null;
            }
            var controls = 0;
            foreach (var character in text)
            {
                controls += char.IsControl(character) ? 1 : 0;
            }
            if (controls == 0)
            {
                return text;
            }
            if (controls == text.Length)
            {
                return null;
            }
            var builder = new StringBuilder(text.Length);
            foreach (var character in text)
            {
                if (!char.IsControl(character))
                {
                    builder.Append(character);
                }
            }
            return builder.ToString();
        }

        void SendKey(WebInputType type, HeldKey key, WebModifiers modifiers, double time, bool repeat)
        {
            var evt = WebInputEvent.Keyboard(type, key.Key, WebKey.All[key.Index].Code);
            evt.Modifiers = modifiers;
            evt.Time = time;
            evt.Repeat = repeat;
            m_view.SendInput(evt);
        }
    }
}
