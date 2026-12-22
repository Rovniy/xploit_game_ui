using System;
using UnityEngine;

namespace Xploit.GameUI
{
    // The focus of the page moved up, down, left and right, as a gamepad does it.
    public sealed partial class HtmlView
    {
        /// <summary>
        /// Moves the focus of the page one step: to the next button or field in that
        /// direction, or what is around it scrolls. While nothing has the focus, the
        /// first step only shows where it is. The same as <c>navigate('down')</c> in the
        /// page, which can answer with <c>navbeforefocus</c>. Also gives this view the
        /// keyboard, as <see cref="SetFocus"/> does.
        ///
        /// <see cref="WebSelectable"/> calls it for a gamepad; call it yourself for a
        /// device that the EventSystem does not know.
        /// </summary>
        public void Navigate(WebDirection direction)
        {
            if (!IsCreated)
            {
                return;
            }
            if (TryGetComponent<WebInput>(out var input))
            {
                input.Focus();
            }
            var status = Native.Navigate(m_handle, direction);
            if (status != Native.Status.Ok && status != Native.Status.Unsupported)
            {
                Debug.LogError($"[xploit_game_ui] Navigate({direction}) failed: {status}", this);
            }
        }

        /// <summary>
        /// Raised when a step found nothing in its direction and nothing scrolled, so that
        /// the game can go on to something else. It does not matter whether
        /// <see cref="Navigate"/> or the page itself asked for the step.
        /// <see cref="WebSelectable"/> goes on to the next Selectable by itself.
        /// </summary>
        public event Action<HtmlView, WebDirection> NavigatedOut;

        void DispatchNavigatedOut(string direction)
        {
            WebDirection parsed;
            switch (direction)
            {
                case "up": parsed = WebDirection.Up; break;
                case "down": parsed = WebDirection.Down; break;
                case "left": parsed = WebDirection.Left; break;
                case "right": parsed = WebDirection.Right; break;
                default: return;
            }
            try
            {
                NavigatedOut?.Invoke(this, parsed);
            }
            catch (Exception error)
            {
                Debug.LogException(error, this);
            }
        }
    }
}
