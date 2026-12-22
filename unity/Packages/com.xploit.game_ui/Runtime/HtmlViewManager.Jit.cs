using UnityEngine;

namespace Xploit.GameUI
{
    // JavaScript without machine code.
    public sealed partial class HtmlViewManager
    {
        static bool s_useJit = true;

        /// <summary>
        /// Whether V8 may compile JavaScript to machine code. On by default. Turn it off in a
        /// game that shows pages of other people, as one with mods does: scripts are then
        /// interpreted, and the part of V8 where many of its security holes are found does
        /// not run. A page that computes a lot gets slower.
        /// <para>
        /// Set it before the first view, <see cref="WarmUp"/> and
        /// <see cref="WebDevTools.Start"/>. V8 is set up once in a process, so in the editor a
        /// change counts after a restart of the editor; until then the Console says so.
        /// </para>
        /// </summary>
        public static bool UseJit
        {
            get => s_useJit;
            set
            {
                if (s_useJit == value)
                {
                    return;
                }
                s_useJit = value;
                if (s_instance != null && s_instance.m_nativeReady)
                {
                    Debug.LogWarning("[xploit_game_ui] HtmlViewManager.UseJit has no effect any more: set it before the first " +
                                     "HtmlView is enabled.");
                }
            }
        }

        static Native.InitFlags JitFlags() => s_useJit ? Native.InitFlags.None : Native.InitFlags.NoJit;
    }
}
