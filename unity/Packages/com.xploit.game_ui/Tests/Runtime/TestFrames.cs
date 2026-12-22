using System.Collections;
using System.Text.RegularExpressions;
using UnityEngine;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// Waiting for the runtime thread. A number of frames alone is not enough:
    /// in batch mode frames come without vsync, a fraction of a millisecond
    /// apart, and a document load or a bridge round trip can take longer than
    /// a dozen of them. So both a frame count and some real time have to pass.
    /// </summary>
    static class TestFrames
    {
        const float MinimumSeconds = 0.2f;
        const float LoadSeconds = 10f;

        public static IEnumerator Settle(int frames)
        {
            var until = Time.realtimeSinceStartup + MinimumSeconds;
            var limit = Time.realtimeSinceStartup + LoadSeconds;
            for (int i = 0; i < frames || Time.realtimeSinceStartup < until; i++)
            {
                yield return null;
                if (Time.realtimeSinceStartup < limit && IsAnyViewLoading())
                {
                    // On a busy machine the load alone takes longer than that, and what
                    // the test waits for comes after it.
                    i = 0;
                    until = Time.realtimeSinceStartup + MinimumSeconds;
                }
            }
        }

        static bool IsAnyViewLoading()
        {
            foreach (var view in HtmlViewManager.Views)
            {
                if (view == null || !view.IsCreated || view.Paused)
                {
                    continue;
                }
                var status = Native.GetLoadStatus(view.Handle);
                if (status == Native.LoadStatus.Queued ||
                    (status == Native.LoadStatus.Current && view.State < ViewState.Interactive &&
                     Native.IsJavaScriptAvailable(view.Handle)))
                {
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// Waits until <paramref name="done"/> holds, or the time is up. The caller
        /// asserts what it waited for, so a timeout fails with its own message.
        /// </summary>
        public static IEnumerator Until(System.Func<bool> done, float seconds = 10f)
        {
            var until = Time.realtimeSinceStartup + seconds;
            while (!done() && Time.realtimeSinceStartup < until)
            {
                yield return null;
            }
        }

        /// <summary>
        /// Waits until every pattern has matched a line of the log, or the time is
        /// up. A view starts its isolate on the runtime thread, and how many frames
        /// that takes depends on the machine: waiting for what the test expects
        /// keeps it from failing on a busy one. Start it before the first frame
        /// after the call that logs.
        /// </summary>
        public static IEnumerator UntilLogged(float seconds, params Regex[] patterns)
        {
            var seen = new bool[patterns.Length];
            Application.LogCallback note = (text, _, _) =>
            {
                for (int i = 0; i < patterns.Length; i++)
                {
                    seen[i] |= patterns[i].IsMatch(text);
                }
            };
            Application.logMessageReceived += note;
            try
            {
                var until = Time.realtimeSinceStartup + seconds;
                while (System.Array.IndexOf(seen, false) >= 0 && Time.realtimeSinceStartup < until)
                {
                    yield return null;
                }
            }
            finally
            {
                Application.logMessageReceived -= note;
            }
        }
    }
}
