using System;

namespace Xploit.GameUI
{
    // Preparing the GPU before the first page is shown.
    public sealed partial class HtmlViewManager
    {
        [NonSerialized] bool m_warmingUp;
        [NonSerialized] int m_warmUpSteps;

        /// <summary>
        /// Compiles the shaders for the usual effects of a page, one step in each frame. A
        /// shader is otherwise compiled when a page first draws with it, in the middle of the
        /// game, and the frame with the first gradient or blur takes 10 to 100 ms longer.
        /// Call it while a loading screen is up, and go on when <see cref="IsWarmedUp"/> is
        /// true. It takes some 80 frames, and most of them are longer than usual.
        /// <para>
        /// Only Direct3D 12 has something to prepare. On Direct3D 11, where the CPU draws the
        /// pages, <see cref="IsWarmedUp"/> is true at once.
        /// </para>
        /// </summary>
        public static void WarmUp()
        {
            var manager = Instance;
            if (manager != null)
            {
                manager.m_warmingUp = true;
                manager.m_warmUpSteps = 0;
            }
        }

        /// <summary>
        /// Starts <see cref="WarmUp"/> together with the first view, for a game without a
        /// loading screen of its own. Off by default. Set it before the first view, for
        /// example in a method with
        /// [RuntimeInitializeOnLoadMethod(RuntimeInitializeLoadType.BeforeSceneLoad)].
        /// </summary>
        public static bool WarmUpWithFirstView { get; set; }

        /// <summary>
        /// True when nothing is left to prepare. Ask after <see cref="WarmUp"/>: before that
        /// it says nothing.
        /// </summary>
        public static bool IsWarmedUp => WarmUpStepsLeft == 0;

        /// <summary>From 0 to 1, for a loading bar; 1 when <see cref="IsWarmedUp"/>.</summary>
        public static float WarmUpProgress
        {
            get
            {
                var left = WarmUpStepsLeft;
                if (left == 0)
                {
                    return 1f;
                }
                var steps = s_instance != null ? s_instance.m_warmUpSteps : 0;
                return steps > left ? 1f - (float)left / steps : 0f;
            }
        }

        static int WarmUpStepsLeft => NativeLibrary.IsAvailable ? Native.WarmUpRemaining() : 0;

        // One step in a frame: a step can take some milliseconds.
        void ContinueWarmUp()
        {
            if (!m_warmingUp)
            {
                return;
            }
            var left = Native.WarmUpRemaining();
            m_warmingUp = left > 0;
            m_warmUpSteps = Math.Max(m_warmUpSteps, left);
            if (m_warmingUp)
            {
                IssueEvent(Native.EventWarmUp, IntPtr.Zero);
            }
        }

        // The new device has none of the shaders.
        internal void WarmUpAgain() => m_warmingUp |= m_warmUpSteps > 0;
    }
}
