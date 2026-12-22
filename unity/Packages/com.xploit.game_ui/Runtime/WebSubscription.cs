using System;

namespace Xploit.GameUI
{
    /// <summary>One handler of <see cref="HtmlView.On"/>, and what a caller ends it with.</summary>
    internal sealed class WebSubscription : IDisposable
    {
        HtmlView m_view;

        public WebSubscription(HtmlView view, string eventName, Action<WebEvent> callback)
        {
            m_view = view;
            EventName = eventName;
            Callback = callback;
        }

        public string EventName { get; }

        /// <summary>Null when it has ended.</summary>
        public Action<WebEvent> Callback { get; private set; }

        /// <summary>Called by the view when it takes the handler out of its list.</summary>
        public void End()
        {
            m_view = null;
            Callback = null;
        }

        public void Dispose() => m_view?.Remove(this);
    }
}
