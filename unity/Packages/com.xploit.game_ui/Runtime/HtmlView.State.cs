using UnityEngine;

namespace Xploit.GameUI
{
    // SetState: what the page shows all the time.
    public sealed partial class HtmlView
    {
        // What this view was given with SetState. It wins over the state of
        // HtmlViewManager.SetState under the same key.
        readonly WebState m_state = new WebState();

        /// <summary>
        /// Gives the page a value, which it reads as <c>Unity.state[key]</c> and hears of
        /// with <c>Unity.watch(key, ...)</c>. The value travels as JSON, as with Send.
        /// Unlike a message it stays: a page loaded later reads it from its first script
        /// on, and a view that is not created yet keeps it for when it is. Setting what is
        /// there already does nothing, so it is fine to call every frame; the watchers of
        /// the page run once a frame at most.
        /// </summary>
        public void SetState(string key, object value) => SetState<object>(key, value);

        /// <summary>
        /// The same for a value whose type is known where it is called, which the compiler
        /// picks by itself. Numbers, bools, strings and enums then cost no garbage.
        /// </summary>
        public void SetState<T>(string key, T value)
        {
            using var json = WebJsonWriter.Rent();
            if (WriteStateValue("SetState", key, value, this, json) && m_state.Set(key, json))
            {
                PushState(key, m_state[key]);
            }
        }

        /// <summary>
        /// Takes back what SetState gave the page under <paramref name="key"/>. The page
        /// then reads the value of HtmlViewManager.SetState, or undefined when there is
        /// none.
        /// </summary>
        public void RemoveState(string key)
        {
            if (key != null && m_state.Remove(key))
            {
                PushState(key, HtmlViewManager.SharedState[key]);
            }
        }

        // A key of the manager's state changed; null when it was removed.
        internal void OnSharedStateChanged(string key, byte[] json)
        {
            if (!m_state.Contains(key))
            {
                PushState(key, json);
            }
        }

        // Turns a value into the JSON of the state; false, with an error logged, when
        // it cannot be.
        internal static bool WriteStateValue<T>(string method, string key, T value, Object context, WebJsonWriter json)
        {
            if (string.IsNullOrEmpty(key))
            {
                Debug.LogError($"[xploit_game_ui] {method}: the key is empty", context);
                return false;
            }
            json.WriteValue(value);
            json.ToUtf8(out var length);
            if (length > MaxPayloadBytes)
            {
                Debug.LogError($"[xploit_game_ui] {method}(\"{key}\"): {DescribeTooLarge(length)}; nothing was set", context);
                return false;
            }
            return true;
        }

        void PushState(string key, byte[] json)
        {
            if (!IsCreated)
            {
                return; // CreateNativeView gives the view all of it
            }
            var status = Native.xgu_view_set_state(m_handle, key, json);
            if (status != Native.Status.Ok)
            {
                Debug.LogError($"[xploit_game_ui] SetState(\"{key}\") failed: {status}", this);
            }
        }

        void PushAllState()
        {
            foreach (var key in HtmlViewManager.SharedState.Keys)
            {
                if (!m_state.Contains(key))
                {
                    PushState(key, HtmlViewManager.SharedState[key]);
                }
            }
            foreach (var key in m_state.Keys)
            {
                PushState(key, m_state[key]);
            }
        }
    }
}
