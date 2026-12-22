using System;
using System.Threading.Tasks;
using UnityEngine;

namespace Xploit.GameUI
{
    // What helps while a page is made: scripts from outside, DevTools, the log, what a frame
    // costs, and a test picture.
    public sealed partial class HtmlView
    {
        /// <summary>
        /// Compiles and runs JavaScript in this view's isolate (on the native runtime thread).
        /// console.* output and uncaught errors appear in the Unity Console.
        /// </summary>
        public void ExecuteJS(string javascript) => ExecuteJS(javascript, null);

        /// <param name="origin">Name shown in error stack traces; defaults to "&lt;view name&gt;.ExecuteJS".</param>
        public void ExecuteJS(string javascript, string origin)
        {
            if (!IsCreated)
            {
                Debug.LogWarning($"[xploit_game_ui] ExecuteJS on a view that is not created (\"{name}\")");
                return;
            }
            if (string.IsNullOrEmpty(javascript))
            {
                return;
            }
            var status = Native.xgu_view_execute_js(m_handle, javascript, origin ?? $"{name}.ExecuteJS");
            if (status != Native.Status.Ok)
            {
                Debug.LogError($"[xploit_game_ui] ExecuteJS failed: {status}");
            }
        }

        /// <summary>
        /// Evaluates an expression in the page the way the DevTools console does:
        /// the value comes back formatted ("{a: 1}", "[1, 2]", "'text'"), a
        /// promise is awaited, `let` can be declared again, and $0-style console
        /// helpers are there. It does not echo to the Unity Console.
        /// </summary>
        public Task<WebEvalResult> EvaluateAsync(string expression)
        {
            if (!IsCreated)
            {
                return Task.FromResult(new WebEvalResult(false, "the view is not created"));
            }
            return WebDevTools.Evaluate(this, expression ?? string.Empty);
        }

        /// <summary>
        /// devtools:// URL that opens Chrome DevTools on this view, or null while
        /// <see cref="WebDevTools"/> is not running. Paste it into Chrome's
        /// address bar, or use chrome://inspect.
        /// </summary>
        public string DevToolsUrl
        {
            get
            {
                if (!IsCreated)
                {
                    return null;
                }
                var buffer = new byte[512];
                var length = Native.xgu_view_devtools_url(m_handle, buffer, (uint)buffer.Length);
                if (length == 0)
                {
                    return null;
                }
                if (length >= buffer.Length)
                {
                    buffer = new byte[length + 1];
                    Native.xgu_view_devtools_url(m_handle, buffer, (uint)buffer.Length);
                }
                return System.Text.Encoding.UTF8.GetString(buffer, 0, (int)length);
            }
        }

        /// <summary>
        /// Raised for every runtime message this view's document produced:
        /// console output, CSS and HTML warnings, uncaught script errors.
        /// </summary>
        public event Action<WebLogMessage> Log;

        internal void RaiseLog(in WebLogMessage message)
        {
            try
            {
                Log?.Invoke(message);
            }
            catch (Exception error)
            {
                Debug.LogException(error, this);
            }
        }

        /// <summary>
        /// What the view's last frame cost, and how many frames it has produced.
        /// An idle document produces none at all. False while the view is not created.
        /// </summary>
        public bool TryGetFrameStats(out WebFrameStats stats)
        {
            var native = new Native.FrameStats
            {
                StructSize = (uint)System.Runtime.InteropServices.Marshal.SizeOf<Native.FrameStats>(),
            };
            var known = IsCreated && Native.xgu_view_get_stats(m_handle, ref native);
            stats = known ? new WebFrameStats(native) : default;
            return known;
        }

        /// <summary>The same as separate values; <see cref="WebFrameStats"/> says what they are.</summary>
        public bool TryGetFrameStats(out double styleMs, out double layoutMs, out double paintMs, out double rasterMs,
            out ulong published, out ulong skipped, out RectInt damage)
        {
            var known = TryGetFrameStats(out var stats);
            styleMs = stats.StyleMs;
            layoutMs = stats.LayoutMs;
            paintMs = stats.PaintMs;
            rasterMs = stats.RasterMs;
            published = stats.FramesPublished;
            skipped = stats.FramesSkipped;
            damage = stats.Damage;
            return known;
        }

        /// <summary>Messages dropped because a bridge queue filled up.</summary>
        public ulong BridgeDroppedCount => IsCreated ? Native.xgu_view_bridge_dropped(m_handle) : 0;

        /// <summary>Paints the built-in test frame while the view has no document. Off by default.</summary>
        public bool DrawTestFrameOnEnable
        {
            get => m_drawTestFrameOnEnable;
            set => m_drawTestFrameOnEnable = value;
        }

        /// <summary>Paints the built-in Skia test frame (rounded panel, image, text).</summary>
        public void DrawTestFrame()
        {
            if (!IsCreated)
            {
                return;
            }
            var status = Native.xgu_view_draw_test_frame(m_handle);
            if (status != Native.Status.Ok)
            {
                Debug.LogError($"[xploit_game_ui] DrawTestFrame failed: {status}");
            }
        }
    }
}
