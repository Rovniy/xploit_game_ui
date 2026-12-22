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
    /// A gamepad in a page, by way of the EventSystem: one press is one step, the arrow
    /// keys included, and the selection goes from uGUI into the page and out of it.
    /// InputSystemTests has the same with a gamepad of the Input System.
    /// </summary>
    public class WebSelectableTests
    {
        // Three buttons in a column, and what the page hears.
        const string Page =
            "<style>body { margin: 0 } button { display: block; width: 100px; height: 30px; margin: 0 0 10px }</style>" +
            "<button id=a></button><button id=b></button><button id=c></button>" +
            "<script>" + Report + "</script>";

        const string Report =
            "const say = text => Unity.emit('event', text);" +
            "document.addEventListener('focusin', e => say('focus ' + e.target.id));" +
            "document.addEventListener('focusout', e => { if (!e.relatedTarget) say('left ' + e.target.id); });" +
            "document.addEventListener('click', e => say('click ' + e.target.id));" +
            "document.addEventListener('keydown', e => say('key ' + e.key + ' ' + e.code));";

#if ENABLE_LEGACY_INPUT_MANAGER
        // The Input Manager as StandaloneInputModule sees it.
        sealed class FakeInput : BaseInput
        {
            public Vector2 Axes;
            public string Pressed;

            public override bool mousePresent => false;
            public override int touchCount => 0;
            public override float GetAxisRaw(string axisName) => axisName == "Horizontal" ? Axes.x : Axes.y;
            public override bool GetButtonDown(string buttonName) => buttonName == Pressed;
        }
#endif

        readonly List<GameObject> m_objects = new List<GameObject>();
        readonly List<string> m_events = new List<string>();
        WebInputTests.FakeSource m_source;
        EventSystem m_system;
        Transform m_canvas;

        [SetUp]
        public void SetUp()
        {
            m_source = new WebInputTests.FakeSource();
            WebInput.Source = m_source;
            m_system = Own(new GameObject("EventSystem")).AddComponent<EventSystem>();
            var canvas = Own(new GameObject("Canvas", typeof(Canvas)));
            canvas.GetComponent<Canvas>().renderMode = RenderMode.ScreenSpaceOverlay;
            m_canvas = canvas.transform;
        }

        [TearDown]
        public void TearDown()
        {
            foreach (var created in m_objects)
            {
                Object.DestroyImmediate(created);
            }
            m_objects.Clear();
            m_events.Clear();
            WebInput.Source = null;
        }

        GameObject Own(GameObject created)
        {
            m_objects.Add(created);
            return created;
        }

        HtmlView CreateView(string html = Page, float x = 0f, bool selectable = true)
        {
            var go = new GameObject("view", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            go.SetActive(false);
            go.transform.SetParent(m_canvas, false);
            go.GetComponent<RectTransform>().sizeDelta = new Vector2(200f, 200f);
            go.GetComponent<RectTransform>().anchoredPosition = new Vector2(x, 0f);
            var view = go.AddComponent<HtmlView>();
            go.AddComponent<WebInput>();
            if (selectable)
            {
                go.AddComponent<WebSelectable>();
            }
            view.SizeFromRectTransform = false;
            view.Size = new Vector2Int(200, 200);
            view.On("event", e => m_events.Add(e.Args.GetString(0)));
            go.SetActive(true);
            view.LoadHtml(html);
            return view;
        }

        Button CreateButton(string name, float x, float y)
        {
            var go = new GameObject(name, typeof(RectTransform), typeof(CanvasRenderer), typeof(Image), typeof(Button));
            go.transform.SetParent(m_canvas, false);
            go.GetComponent<RectTransform>().sizeDelta = new Vector2(100f, 30f);
            go.GetComponent<RectTransform>().anchoredPosition = new Vector2(x, y);
            return go.GetComponent<Button>();
        }

        // What an input module does with a move, a submit or a cancel.
        void Move(MoveDirection direction)
        {
            var data = new AxisEventData(m_system) { moveDir = direction };
            ExecuteEvents.Execute(m_system.currentSelectedGameObject, data, ExecuteEvents.moveHandler);
        }

        void Submit() =>
            ExecuteEvents.Execute(m_system.currentSelectedGameObject, new BaseEventData(m_system), ExecuteEvents.submitHandler);

        void Cancel() =>
            ExecuteEvents.Execute(m_system.currentSelectedGameObject, new BaseEventData(m_system), ExecuteEvents.cancelHandler);

        static IEnumerator Settle() => TestFrames.Settle(14);

        // What the page has said since the last time.
        string Heard()
        {
            var heard = string.Join(", ", m_events);
            m_events.Clear();
            return heard;
        }

        // ---- in the page ---------------------------------------------------

        [UnityTest]
        public IEnumerator AMoveIsOneStepOfTheFocus()
        {
            var view = CreateView();
            yield return Settle();
            view.GetComponent<WebInput>().Focus();
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject, "Focus() selects the view as well");
            Move(MoveDirection.Down);
            yield return Settle();
            Assert.AreEqual("focus a", Heard(), "the first step shows where the focus is");
            Move(MoveDirection.Down);
            yield return Settle();
            Assert.AreEqual("focus b", Heard());
            Move(MoveDirection.Up);
            yield return Settle();
            Assert.AreEqual("focus a", Heard());
        }

        [UnityTest]
        public IEnumerator SubmitPressesAndCancelIsEscape()
        {
            var view = CreateView(Page + "<input type=checkbox id=box>" +
                "<script>document.getElementById('box').addEventListener('change', e => say('checked ' + e.target.checked));</script>");
            yield return Settle();
            view.SetFocus("b");
            yield return Settle();
            Heard();
            Submit();
            yield return Settle();
            Assert.AreEqual("key Enter , click b", Heard(), "no key of the keyboard, so no code");
            Cancel();
            yield return Settle();
            Assert.AreEqual("key Escape ", Heard());
            view.SetFocus("box");
            yield return Settle();
            Heard();
            Submit();
            yield return Settle();
            Assert.AreEqual("key Enter , click box, checked true", Heard());
        }

        [Test]
        public void AViewIsNotTintedLikeAButton()
        {
            var view = CreateView();
            Assert.AreEqual(Selectable.Transition.None, view.GetComponent<WebSelectable>().transition);
        }

        // ---- out of the page and back --------------------------------------

        [UnityTest]
        public IEnumerator TheSelectionGoesOnBesideTheViewAndComesBack()
        {
            var view = CreateView();
            var below = CreateButton("below", 0f, -200f);
            CreateButton("above", 0f, 200f);
            yield return Settle();
            view.SetFocus("c");
            yield return Settle();
            Heard();
            Move(MoveDirection.Down);
            yield return Settle();
            Assert.AreSame(below.gameObject, m_system.currentSelectedGameObject);
            Assert.AreEqual("left c", Heard());
            Assert.IsNull(WebInput.Focused, "the keyboard has left with it");

            Move(MoveDirection.Up); // uGUI finds the view by itself
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject);
            yield return Settle();
            Assert.AreEqual("focus c", Heard(), "where the player was, and not one further");
            Move(MoveDirection.Left);
            yield return Settle();
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject, "there is nothing to go to");
            Assert.AreEqual("", Heard());
        }

        [UnityTest]
        public IEnumerator AStepIntoThePageShowsTheElementThePageHasChosen()
        {
            var view = CreateView(Page + "<script>document.getElementById('b').focus();</script>");
            var above = CreateButton("above", 0f, 200f);
            yield return Settle();
            above.Select();
            Heard();
            Move(MoveDirection.Down);
            yield return Settle();
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject);
            StringAssert.EndsWith("focus b", Heard());
        }

        [UnityTest]
        public IEnumerator AStepLeadsFromOneViewToAnother()
        {
            var left = CreateView(x: -150f);
            var right = CreateView(x: 150f);
            yield return Settle();
            left.SetFocus("a");
            yield return Settle();
            Heard();
            Move(MoveDirection.Right);
            yield return Settle();
            Assert.AreSame(right.gameObject, m_system.currentSelectedGameObject);
            Assert.AreSame(right.GetComponent<WebInput>(), WebInput.Focused);
            CollectionAssert.AreEquivalent(new[] { "left a", "focus a" }, m_events);
        }

        [UnityTest]
        public IEnumerator WithNavigationNoneTheViewKeepsTheSelection()
        {
            var view = CreateView();
            CreateButton("below", 0f, -200f);
            view.GetComponent<WebSelectable>().navigation = new Navigation { mode = Navigation.Mode.None };
            yield return Settle();
            view.SetFocus("c");
            yield return Settle();
            Move(MoveDirection.Down);
            yield return Settle();
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject);
        }

        // Automatic looks beyond the edge of the view, and there is nothing beyond the screen.
        [UnityTest]
        public IEnumerator AButtonOnTopOfTheViewIsANeighbourWhenItIsNamed()
        {
            var view = CreateView();
            var onTop = CreateButton("on top", 0f, -50f);
            var selectable = view.GetComponent<WebSelectable>();
            yield return Settle();
            view.SetFocus("c");
            yield return Settle();
            Move(MoveDirection.Down);
            yield return Settle();
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject);
            selectable.navigation = new Navigation { mode = Navigation.Mode.Explicit, selectOnDown = onTop };
            Move(MoveDirection.Down);
            yield return Settle();
            Assert.AreSame(onTop.gameObject, m_system.currentSelectedGameObject);
        }

        [UnityTest]
        public IEnumerator APausedViewDoesNotHoldThePlayer()
        {
            var view = CreateView();
            var below = CreateButton("below", 0f, -200f);
            yield return Settle();
            view.SetFocus("a");
            view.Paused = true;
            Move(MoveDirection.Down);
            Assert.AreSame(below.gameObject, m_system.currentSelectedGameObject);
        }

        [UnityTest]
        public IEnumerator APausedViewIsNoNeighbour()
        {
            var view = CreateView();
            var above = CreateButton("above", 0f, 200f);
            var below = CreateButton("below", 0f, -200f);
            yield return Settle();
            view.Paused = true; // a menu that is hidden, as the guide says
            above.Select();
            Move(MoveDirection.Down);
            Assert.AreSame(below.gameObject, m_system.currentSelectedGameObject);
            view.Paused = false;
            Move(MoveDirection.Up);
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject);
        }

        [UnityTest]
        public IEnumerator TheKeyboardAndTheSelectionGoTogether()
        {
            var view = CreateView();
            var input = view.GetComponent<WebInput>();
            var button = CreateButton("button", 0f, -200f);
            yield return Settle();
            view.SetFocus("a");
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject);
            button.Select();
            Assert.IsNull(WebInput.Focused);
            m_system.SetSelectedGameObject(view.gameObject);
            Assert.AreSame(input, WebInput.Focused);
            input.Blur();
            Assert.IsNull(m_system.currentSelectedGameObject);
            input.Focus();
            view.gameObject.SetActive(false);
            Assert.IsNull(m_system.currentSelectedGameObject, "a closed menu does not keep the gamepad");
        }

        [UnityTest]
        public IEnumerator AMenuThatIsSwitchedOnGetsItsFocusAtOnce()
        {
            var view = CreateView();
            yield return Settle();
            view.gameObject.SetActive(false);
            yield return Settle();
            Heard();
            view.gameObject.SetActive(true); // loads the page again
            view.SetFocus("b");
            yield return Settle();
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject);
            Assert.AreEqual("focus b", Heard());
        }

        // ---- the keyboard --------------------------------------------------

#if ENABLE_LEGACY_INPUT_MANAGER
        [UnityTest]
        public IEnumerator OnePressOfTheKeyboardIsOneStep()
        {
            // The module of the Input Manager reads axes and buttons, and the page keys.
            var input = m_system.gameObject.AddComponent<FakeInput>();
            m_system.gameObject.AddComponent<StandaloneInputModule>().inputOverride = input;
            var view = CreateView();
            yield return Settle();
            view.SetFocus("a");
            yield return Settle();
            Heard();

            m_source.Press("ArrowDown");
            input.Axes = Vector2.down;
            yield return null;
            m_source.Release("ArrowDown");
            input.Axes = Vector2.zero;
            yield return Settle();
            Assert.AreEqual("focus b", Heard(), "an arrow key is a step and no keydown");

            m_source.Press("KeyS", "s");
            input.Axes = Vector2.down;
            yield return null;
            m_source.Release("KeyS");
            input.Axes = Vector2.zero;
            yield return Settle();
            Assert.AreEqual("key s KeyS", Heard(), "a letter is a key and no step");

            m_source.Press("Enter");
            input.Pressed = "Submit";
            yield return null;
            m_source.Release("Enter");
            input.Pressed = null;
            yield return Settle();
            Assert.AreEqual("key Enter Enter, click b", Heard(), "one click");

            m_source.Press("Escape");
            input.Pressed = "Cancel";
            yield return null;
            m_source.Release("Escape");
            input.Pressed = null;
            yield return Settle();
            Assert.AreEqual("key Escape Escape", Heard());

            input.Pressed = "Submit";
            yield return null;
            input.Pressed = null;
            yield return Settle();
            Assert.AreEqual("key Enter , click b", Heard(), "and the button of a gamepad");
        }
#endif

        [UnityTest]
        public IEnumerator InATextFieldTheArrowKeysMoveTheCaret()
        {
            var view = CreateView("<style>body { margin: 0 } input, button { display: block; width: 100px; height: 30px }</style>" +
                "<input id=field value=abc><button id=next></button><script>" + Report + "</script>");
            yield return Settle();
            view.SetFocus("field");
            yield return Settle();
            Assert.IsTrue(view.IsTextInputFocused);
            Heard();
            m_source.Press("ArrowDown");
            Move(MoveDirection.Down);
            yield return null;
            m_source.Release("ArrowDown");
            yield return Settle();
            Assert.AreEqual("key ArrowDown ArrowDown", Heard());
            Move(MoveDirection.Down);
            yield return Settle();
            Assert.AreEqual("focus next", Heard(), "a gamepad leaves the field");
        }

        [UnityTest]
        public IEnumerator WithoutKeysForThePageTheKeyboardIsAGamepad()
        {
            var view = CreateView();
            view.GetComponent<WebInput>().CaptureKeyboard = false;
            yield return Settle();
            view.SetFocus("a");
            yield return Settle();
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject);
            Heard();
            m_source.Press("KeyS", "s");
            Move(MoveDirection.Down);
            yield return null;
            m_source.Release("KeyS");
            m_source.Press("Enter");
            Submit();
            yield return null;
            m_source.Release("Enter");
            yield return Settle();
            Assert.AreEqual("focus b, key Enter , click b", Heard());
        }

        [UnityTest]
        public IEnumerator TheKeyThatOpensAMenuDoesNotPressItsButton()
        {
            var view = CreateView();
            var open = CreateButton("open", 0f, -200f);
            open.onClick.AddListener(() => view.SetFocus("a"));
            yield return Settle();
            open.Select();
            Heard();
            m_source.Press("Enter");
            Submit();
            yield return null;
            m_source.Release("Enter");
            yield return Settle();
            Assert.AreEqual("focus a", Heard());
        }

        [UnityTest]
        public IEnumerator TextIsNotLostWhenThePageFocusesItsFieldItself()
        {
            var view = CreateView("<input id=field><script>" +
                "Unity.on('open', () => document.getElementById('field').focus());" +
                "Unity.on('ask', () => Unity.emit('event', document.getElementById('field').value));</script>");
            yield return Settle();
            view.Send("open");
            // In the frame in which WebInput finds the caret and selects the view.
            var typed = false;
            m_source.Typing = () =>
            {
                if (typed || WebInput.Focused == null)
                {
                    return null;
                }
                typed = true;
                return "x";
            };
            yield return TestFrames.Until(() => typed);
            Assert.AreSame(view.gameObject, m_system.currentSelectedGameObject);
            yield return Settle();
            view.Send("ask");
            yield return Settle();
            Assert.AreEqual("x", Heard());
        }

        [UnityTest]
        public IEnumerator TheArrowKeysStayKeysWithoutIt()
        {
            var view = CreateView(selectable: false);
            yield return Settle();
            view.SetFocus("a");
            yield return Settle();
            Assert.IsNull(m_system.currentSelectedGameObject);
            Heard();
            m_source.Press("ArrowDown");
            yield return null;
            m_source.Release("ArrowDown");
            yield return Settle();
            Assert.AreEqual("key ArrowDown ArrowDown", Heard());
        }

        // ---- HtmlView ------------------------------------------------------

        [UnityTest]
        public IEnumerator TheGameHearsThatThereIsNothingThere()
        {
            var view = CreateView(selectable: false);
            var nothing = new List<WebDirection>();
            view.NavigatedOut += (v, direction) =>
            {
                Assert.AreSame(view, v);
                nothing.Add(direction);
            };
            yield return Settle();
            view.Navigate(WebDirection.Down);
            view.Navigate(WebDirection.Down);
            view.Navigate(WebDirection.Up);
            yield return Settle();
            Assert.AreEqual("focus a, focus b, focus a", Heard());
            Assert.IsEmpty(nothing);
            view.Navigate(WebDirection.Up);
            view.Navigate(WebDirection.Left);
            view.Navigate(WebDirection.Right);
            view.ExecuteJS("navigate('down'), navigate('down'), navigate('down')");
            yield return Settle();
            CollectionAssert.AreEqual(
                new[] { WebDirection.Up, WebDirection.Left, WebDirection.Right, WebDirection.Down }, nothing);
        }
    }
}
