using UnityEngine;
using UnityEngine.EventSystems;
using UnityEngine.UI;

namespace Xploit.GameUI
{
    /// <summary>
    /// Makes a view one of the Selectables of the game's UI, so that a gamepad works in
    /// its page. Add it beside <see cref="WebInput"/>. It listens to the EventSystem, and
    /// so follows the bindings of the project with either input system.
    ///
    /// While the view is selected, a move takes the focus of the page one step
    /// (<see cref="HtmlView.Navigate"/>), submit presses the focused element and cancel is
    /// Escape. When the page has nothing in a direction, the selection goes on to the
    /// Selectable beside the view, which Navigation says as for a Button. With None the
    /// view keeps it. A step from there back into the view shows the element that had the
    /// focus last.
    ///
    /// The arrow keys take the same steps, so the page gets no keydown for them, except in
    /// a text field, where they move the caret. Every other key goes to the page as a key.
    ///
    /// The view has to be selected first: by a click, by a step from its neighbour, or by
    /// <see cref="WebInput.Focus"/>, <see cref="HtmlView.SetFocus"/> or Select() when the
    /// game opens a menu.
    /// </summary>
    [AddComponentMenu("Xploit/Game UI/Web Selectable")]
    [RequireComponent(typeof(WebInput))]
    public sealed class WebSelectable : Selectable, ISubmitHandler, ICancelHandler
    {
        HtmlView m_view;
        WebInput m_input;

        protected override void Awake()
        {
            // Added from code. The tint of a Button would colour the whole page.
            if (targetGraphic == null)
            {
                transition = Transition.None;
            }
            base.Awake();
        }

#if UNITY_EDITOR
        protected override void Reset()
        {
            base.Reset();
            transition = Transition.None;
        }
#endif

        protected override void OnEnable()
        {
            m_view = GetComponent<HtmlView>();
            m_input = GetComponent<WebInput>();
            base.OnEnable();
            m_view.NavigatedOut -= OnNavigatedOut; // uGUI expects that OnEnable may come twice
            m_view.NavigatedOut += OnNavigatedOut;
        }

        protected override void OnDisable()
        {
            m_view.NavigatedOut -= OnNavigatedOut;
            base.OnDisable();
        }

        /// <summary>
        /// Not while the view is paused: a menu that is hidden and not closed is no
        /// neighbour of the other Selectables.
        /// </summary>
        public override bool IsInteractable() => base.IsInteractable() && (m_view == null || !m_view.Paused);

        // Without a page that answers, the player must not get stuck here.
        bool HasPage =>
            m_input.isActiveAndEnabled && IsInteractable() && m_view.IsCreated && m_view.State != ViewState.Created;

        public override void OnMove(AxisEventData eventData)
        {
            if (!HasPage)
            {
                base.OnMove(eventData);
                return;
            }
            if (!m_input.HearsPressedKey)
            {
                Navigate(eventData.moveDir);
            }
        }

        public void OnSubmit(BaseEventData eventData) => Press("Enter");

        public void OnCancel(BaseEventData eventData) => Press("Escape");

        void Press(string key)
        {
            if (HasPage && !m_input.HearsPressedKey)
            {
                m_input.Press(key);
            }
        }

        public override void OnSelect(BaseEventData eventData)
        {
            base.OnSelect(eventData);
            m_input.OnSelected();
            if (eventData is AxisEventData step && HasPage)
            {
                // The page may have given an element the focus by itself. The step from the
                // neighbour then has to show it, and not to go on from it.
                m_input.LeaveFocus();
                Navigate(step.moveDir);
            }
        }

        public override void OnDeselect(BaseEventData eventData)
        {
            base.OnDeselect(eventData);
            m_input.Blur();
        }

        bool IsSelected
        {
            get
            {
                var events = EventSystem.current;
                return events != null && events.currentSelectedGameObject == gameObject;
            }
        }

        // For WebInput: the view that has the keyboard is the selected one, and the other
        // way round.
        internal void FollowFocus(bool focused)
        {
            var events = EventSystem.current;
            if (!isActiveAndEnabled || events == null || events.alreadySelecting || IsSelected == focused)
            {
                return;
            }
            events.SetSelectedGameObject(focused ? gameObject : null);
        }

        void Navigate(MoveDirection direction)
        {
            switch (direction)
            {
                case MoveDirection.Up: m_view.Navigate(WebDirection.Up); break;
                case MoveDirection.Down: m_view.Navigate(WebDirection.Down); break;
                case MoveDirection.Left: m_view.Navigate(WebDirection.Left); break;
                case MoveDirection.Right: m_view.Navigate(WebDirection.Right); break;
            }
        }

        void OnNavigatedOut(HtmlView view, WebDirection direction)
        {
            // The answer takes a frame or two, and the player may be somewhere else by now.
            if (!IsSelected)
            {
                return;
            }
            var step = new AxisEventData(EventSystem.current);
            switch (direction)
            {
                case WebDirection.Up: step.moveDir = MoveDirection.Up; break;
                case WebDirection.Down: step.moveDir = MoveDirection.Down; break;
                case WebDirection.Left: step.moveDir = MoveDirection.Left; break;
                default: step.moveDir = MoveDirection.Right; break;
            }
            base.OnMove(step);
        }
    }
}
