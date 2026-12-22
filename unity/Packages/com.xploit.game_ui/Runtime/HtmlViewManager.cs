using System;
using System.Collections.Generic;
using UnityEngine;
using UnityEngine.Rendering;

namespace Xploit.GameUI
{
    /// <summary>
    /// Process-wide owner of the native runtime: initialises it on first use,
    /// ticks every <see cref="HtmlView"/> once per frame, issues the render
    /// events and tears everything down on quit / domain reload.
    /// </summary>
    [DefaultExecutionOrder(-1000)]
    [AddComponentMenu("")]
    public sealed partial class HtmlViewManager : MonoBehaviour
    {
        static HtmlViewManager s_instance;
        static bool s_quitting;
        internal const string RuntimeDataDirectoryName = "XploitGameUI";

        // Runtime state only. [NonSerialized] because the editor serialises a
        // MonoBehaviour's private fields across a domain reload, and a manager
        // brought back with m_nativeReady but without its CommandBuffer is what
        // used to throw from IssueGc.
        [NonSerialized] readonly List<HtmlView> m_views = new List<HtmlView>();
        [NonSerialized] CommandBuffer m_commandBuffer;
        [NonSerialized] PageTextures m_textures;
        [NonSerialized] IntPtr m_renderEventFunc;
        [NonSerialized] int m_eventBase;
        [NonSerialized] bool m_nativeReady;

#if UNITY_EDITOR
        // See StaticState. Without this s_quitting stayed true, and the second session
        // never got a manager.
        internal static void ResetStatics()
        {
            s_instance = null;
            s_quitting = false;
            SharedState.Clear(); // the state of the game that played last
            s_localStorageFile = null;
            s_localStorageFileSet = false;
            Log = null;
            AnyTextInputFocusedChanged = null;
            SuppressConsoleOutput = false;
            WarmUpWithFirstView = false;
            s_useJit = true;
            s_recentLogs.Clear();
            s_focusScratch.Clear();
        }

        /// <summary>
        /// The same as <see cref="Log"/> for the windows of the editor, which stay open from
        /// one Play Mode session to the next.
        /// </summary>
        internal static event Action<WebLogMessage> EditorLog;
#endif

        // Only the current manager does anything. Any other one is a leftover and
        // removes itself.
        bool IsCurrent => s_instance == this;

        /// <summary>Gets (and lazily creates) the manager. Returns null while the application is quitting.</summary>
        public static HtmlViewManager Instance
        {
            get
            {
                if (s_instance == null && !s_quitting)
                {
                    // Not DontSave while playing: the editor keeps DontSave objects
                    // after Play Mode ends, and every session used to leave one
                    // manager behind. DontDestroyOnLoad (in Awake) goes with Play Mode.
                    var go = new GameObject("[xploit_game_ui]")
                    {
                        hideFlags = Application.isPlaying
                            ? HideFlags.HideInHierarchy | HideFlags.NotEditable
                            : HideFlags.HideAndDontSave,
                    };
                    s_instance = go.AddComponent<HtmlViewManager>();
                }
                return s_instance;
            }
        }

        /// <summary>The manager if one exists, without creating it (safe outside Play Mode).</summary>
        public static HtmlViewManager Current => s_instance;

        /// <summary>Texture provider chosen by the native runtime for this process.</summary>
        public static RenderProvider Provider =>
            NativeLibrary.IsAvailable ? Native.xgu_render_provider() : RenderProvider.None;

        /// <summary>Native runtime version string; empty when the runtime could not be loaded.</summary>
        public static string NativeVersion => NativeLibrary.IsAvailable ? Native.Version() : string.Empty;

        /// <summary>The textures pages show; null without the native runtime.</summary>
        internal PageTextures Textures => m_textures;

        public bool IsNativeReady => m_nativeReady;
        public int ViewCount => m_views.Count;

        void Awake()
        {
            if (s_instance != null && s_instance != this)
            {
                Destroy(gameObject);
                return;
            }
            s_instance = this;
            if (Application.isPlaying)
            {
                DontDestroyOnLoad(gameObject);
            }
            InitializeNative();
#if UNITY_EDITOR
            UnityEditor.AssemblyReloadEvents.beforeAssemblyReload += OnBeforeAssemblyReload;
#endif
        }

        void InitializeNative()
        {
            if (m_nativeReady || !NativeLibrary.IsAvailable)
            {
                return;
            }
            var desc = new Native.InitDesc
            {
                struct_size = (uint)System.Runtime.InteropServices.Marshal.SizeOf<Native.InitDesc>(),
                // StreamingAssets data ships with the player; persistentDataPath is empty on first launch.
                // Native V8 loading also falls back to the plugin and executable directories.
                data_dir = Native.Utf8(System.IO.Path.Combine(Application.streamingAssetsPath, RuntimeDataDirectoryName)),
                flags = JitFlags(),
            };
            try
            {
                var status = Native.xgu_initialize(ref desc);
                if (status != Native.Status.Ok)
                {
                    Debug.LogError($"[xploit_game_ui] xgu_initialize failed: {status}");
                    return;
                }
            }
            finally
            {
                if (desc.data_dir != IntPtr.Zero)
                {
                    System.Runtime.InteropServices.Marshal.FreeCoTaskMem(desc.data_dir);
                }
            }
            m_renderEventFunc = Native.xgu_get_render_event_func();
            m_eventBase = Native.xgu_render_event_base();
            m_commandBuffer = new CommandBuffer { name = "xploit_game_ui" };
            m_textures = new PageTextures(m_renderEventFunc, m_eventBase);
            // From here on native log messages (including console.* from the runtime
            // thread) are queued and reported from DrainLogs on the main thread.
            Native.xgu_log_queue_enable(true);
            m_nativeReady = true;
            m_warmingUp |= WarmUpWithFirstView;
            ApplyLocalStorageFile();
            // Once per run of the game, and not for every reload of the scripts.
            if (Application.isPlaying && SlowRendererWarning(SystemInfo.graphicsDeviceType) is string warning)
            {
                Debug.LogWarning(warning);
            }
            // Not in batch mode: a build machine or a test run has no one to use it.
            if (WebDevTools.AutoStart && !Application.isBatchMode && !WebDevTools.IsRunning)
            {
                WebDevTools.Start(WebDevTools.AutoStartPort);
            }
            if (HtmlView.EnableDebug)
            {
                Debug.Log($"[xploit_game_ui] native {NativeVersion}, provider {Provider}, device {SystemInfo.graphicsDeviceType}");
            }
        }

        static string s_localStorageFile;
        static bool s_localStorageFileSet;

        /// <summary>
        /// The file that keeps the localStorage of the pages between runs of the game.
        /// All pages share one localStorage, as the pages of one site do in a browser.
        /// By default it is <c>localStorage.bin</c> in an <c>XploitGameUI</c> folder of
        /// <see cref="Application.persistentDataPath"/>, so the editor and a build on
        /// the same machine share it. Null keeps localStorage in memory until the
        /// process ends.
        /// <para>
        /// Set it before the pages use localStorage, for example to a folder per save
        /// slot or per player: the entries of the new file replace those in memory,
        /// and what the pages set before goes to the old file. The runtime writes the
        /// file at most once a second after a change, and when the views are destroyed
        /// on quit. A damaged file is renamed to <c>.broken</c>, with a warning, and
        /// the pages start without it. One that another program has open is left alone
        /// and read later; until then the pages have an empty localStorage that is not
        /// saved.
        /// </para>
        /// </summary>
        public static string LocalStorageFile
        {
            get => s_localStorageFileSet ? s_localStorageFile : DefaultLocalStorageFile;
            set
            {
                s_localStorageFile = string.IsNullOrEmpty(value) ? null : value;
                s_localStorageFileSet = true;
                ApplyLocalStorageFile();
            }
        }

        internal static string DefaultLocalStorageFile =>
            System.IO.Path.Combine(Application.persistentDataPath, RuntimeDataDirectoryName, "localStorage.bin");

        static void ApplyLocalStorageFile()
        {
            if (s_instance == null || !s_instance.m_nativeReady)
            {
                return; // InitializeNative sets it
            }
            var status = Native.xgu_set_local_storage_file(LocalStorageFile);
            if (status != Native.Status.Ok)
            {
                Debug.LogError($"[xploit_game_ui] xgu_set_local_storage_file failed: {status}");
            }
        }

        /// <summary>
        /// Empties the localStorage of the pages and deletes its file. Pages that
        /// listen get a <c>storage</c> event with a null key. For a "reset settings"
        /// button of the game, or to start a test from nothing. While another program has
        /// the file open the pages start from nothing all the same, and the file is
        /// emptied when it can be written. Before the first view nobody would do that: a
        /// warning says then that the file stays.
        /// </summary>
        public static void ClearLocalStorage() => TryClearLocalStorage();

        /// <summary>Whether the pages find an empty localStorage from now on.</summary>
        internal static bool TryClearLocalStorage()
        {
            var isReady = s_instance != null && s_instance.m_nativeReady;
            if (isReady)
            {
                Native.xgu_clear_local_storage();
                Native.xgu_flush_local_storage();
            }
            var file = LocalStorageFile;
            if (file == null || !System.IO.File.Exists(file))
            {
                return true;
            }
            try
            {
                System.IO.File.Delete(file);
                return true;
            }
            catch (Exception error) when (error is System.IO.IOException || error is UnauthorizedAccessException)
            {
                // The runtime writes the empty storage over it, now or as soon as that works.
                if (!isReady)
                {
                    Debug.LogWarning($"[xploit_game_ui] localStorage is not cleared, because {file} cannot be deleted: " +
                                     $"{error.Message} The file stays as it is.");
                }
                return isReady;
            }
        }

        /// <summary>
        /// What to tell a developer whose game does not run on Direct3D 12; null when
        /// there is nothing to say. Without a device nobody looks at the pages.
        /// </summary>
        internal static string SlowRendererWarning(GraphicsDeviceType device) =>
            device == GraphicsDeviceType.Direct3D12 || device == GraphicsDeviceType.Null
                ? null
                : $"[xploit_game_ui] Unity runs on {device}, so the CPU draws the pages and uploads them. This is a " +
                  "compatibility mode: everything works, but large animations are slow. To draw on the GPU, put " +
                  "Direct3D12 first in Project Settings > Player > Other Settings > Graphics APIs for Windows.";

        /// <summary>
        /// Every message from the runtime, including the ones a view also raises
        /// through <see cref="HtmlView.Log"/>. Useful for an in-game console. In the editor
        /// the handlers are gone when the next Play Mode session starts, also with domain
        /// reload off, and so are those of <see cref="AnyTextInputFocusedChanged"/>.
        /// </summary>
        public static event Action<WebLogMessage> Log;

        /// <summary>
        /// Stops the runtime's messages from reaching the Unity Console. The
        /// <see cref="Log"/> events still fire, so set this when routing output
        /// somewhere of your own.
        /// </summary>
        public static bool SuppressConsoleOutput { get; set; }

        const int RecentLogCapacity = 2000;
        static readonly List<WebLogMessage> s_recentLogs = new List<WebLogMessage>();

        /// <summary>
        /// The last messages from the runtime, oldest first, so a console opened
        /// late still shows what happened before it.
        /// </summary>
        public static IReadOnlyList<WebLogMessage> RecentLogs => s_recentLogs;

        /// <summary>Forgets <see cref="RecentLogs"/>.</summary>
        public static void ClearRecentLogs() => s_recentLogs.Clear();

        // A line would keep the destroyed view, and with it its handlers and the textures
        // it showed, until 2000 more lines have come.
        internal static void ForgetInRecentLogs(HtmlView view)
        {
            for (int i = 0; i < s_recentLogs.Count; i++)
            {
                if (ReferenceEquals(s_recentLogs[i].View, view))
                {
                    s_recentLogs[i] = new WebLogMessage(s_recentLogs[i].Level, s_recentLogs[i].Text, null);
                }
            }
        }

        /// <summary>The views currently alive, in registration order.</summary>
        public static IReadOnlyList<HtmlView> Views =>
            s_instance != null ? s_instance.m_views : System.Array.Empty<HtmlView>();

        // ---- state for every view ---------------------------------------------

        internal static readonly WebState SharedState = new WebState();

        /// <summary>
        /// Gives every view the value under <paramref name="key"/>, the views there now
        /// and the ones created later: what the HUD, the menus and the dialogs all show,
        /// such as the gold of the player. A page reads it as <c>Unity.state[key]</c>.
        /// A view's own <see cref="HtmlView.SetState"/> of the same key wins over it.
        /// </summary>
        public static void SetState(string key, object value) => SetState<object>(key, value);

        /// <summary>
        /// The same for a value whose type is known where it is called, which the compiler
        /// picks by itself. Numbers, bools, strings and enums then cost no garbage.
        /// </summary>
        public static void SetState<T>(string key, T value)
        {
            using var json = WebJsonWriter.Rent();
            if (HtmlView.WriteStateValue("HtmlViewManager.SetState", key, value, null, json) && SharedState.Set(key, json))
            {
                TellViews(key, SharedState[key]);
            }
        }

        /// <summary>Takes back a value of <see cref="SetState"/> from every view.</summary>
        public static void RemoveState(string key)
        {
            if (key != null && SharedState.Remove(key))
            {
                TellViews(key, null);
            }
        }

        static void TellViews(string key, byte[] json)
        {
            if (s_instance == null)
            {
                return; // a view made later reads it when it is created
            }
            var views = s_instance.m_views;
            for (int i = 0; i < views.Count; i++)
            {
                if (views[i] != null)
                {
                    views[i].OnSharedStateChanged(key, json);
                }
            }
        }

        /// <summary>
        /// True while a text field in any view has the caret: the moment to leave
        /// the game's own keyboard controls alone.
        /// </summary>
        public static bool AnyTextInputFocused
        {
            get
            {
                if (s_instance == null)
                {
                    return false;
                }
                var views = s_instance.m_views;
                for (int i = 0; i < views.Count; i++)
                {
                    if (views[i] != null && views[i].IsTextInputFocused)
                    {
                        return true;
                    }
                }
                return false;
            }
        }

        /// <summary>
        /// Raised when <see cref="AnyTextInputFocused"/> changes, at most once a frame,
        /// after the pages have had their frame: a place to switch the game's own
        /// controls off while the player types, and on again after.
        /// </summary>
        public static event Action<bool> AnyTextInputFocusedChanged;

        [NonSerialized] bool m_anyTextInputFocused; // as last reported
        static readonly List<HtmlView> s_focusScratch = new List<HtmlView>();

        // A handler may disable a view, which takes it out of m_views.
        void ReportTextInputFocus()
        {
            s_focusScratch.Clear();
            s_focusScratch.AddRange(m_views);
            var any = false;
            foreach (var view in s_focusScratch)
            {
                if (view != null && view.UpdateTextInputFocus())
                {
                    any = true;
                }
            }
            s_focusScratch.Clear();
            if (any == m_anyTextInputFocused)
            {
                return;
            }
            m_anyTextInputFocused = any;
            try
            {
                AnyTextInputFocusedChanged?.Invoke(any);
            }
            catch (Exception error)
            {
                Debug.LogException(error);
            }
        }

        HtmlView FindView(ulong handle)
        {
            if (handle == Native.InvalidView)
            {
                return null;
            }
            for (int i = 0; i < m_views.Count; i++)
            {
                if (m_views[i] != null && m_views[i].Handle == handle)
                {
                    return m_views[i];
                }
            }
            return null;
        }

        internal void Register(HtmlView view)
        {
            if (!m_views.Contains(view))
            {
                m_views.Add(view);
            }
        }

        internal void Unregister(HtmlView view)
        {
            var index = m_views.IndexOf(view);
            if (index < 0)
            {
                return;
            }
            m_views.RemoveAt(index);
            if (index < m_nextView)
            {
                m_nextView--; // the views behind it moved up
            }
        }

        // The view that TickViews comes to next. A handler of the page may disable,
        // destroy, enable and create views while it runs, and none may lose its frame.
        [NonSerialized] int m_nextView;
        [NonSerialized] int m_frame;

        void TickViews()
        {
            m_frame++;
            m_nextView = 0;
            while (m_nextView < m_views.Count)
            {
                var view = m_views[m_nextView++];
                // One that was disabled and enabled again is at the end of the list
                // once more. It has had its frame.
                if (view == null || !view.isActiveAndEnabled || view.LastFrame == m_frame)
                {
                    continue;
                }
                view.LastFrame = m_frame;
                try
                {
                    view.Tick();
                    // Bridge messages run here so page handlers and Unity.call
                    // implementations always see the main thread.
                    view.PumpMessages();
                }
                catch (Exception error)
                {
                    // Whatever went wrong in one view, the others still get their frame.
                    Debug.LogException(error, view);
                }
            }
            m_nextView = 0;
        }

        void LateUpdate() => Frame();

        // What happens once a frame; the tests call it to see what one costs.
        internal void Frame()
        {
            if (!IsCurrent)
            {
                Destroy(gameObject);
                return;
            }
            if (!m_nativeReady)
            {
                return;
            }
            // After every Update, so the EventSystem has sent this frame's clicks and
            // the keys typed with them go to the view that was clicked.
            WebInput.Pump();
            // One runtime frame for every view (JS message loop, timers, layout, paint).
            Native.xgu_tick(Time.unscaledTimeAsDouble);
            DrainLogs();
            WebDevTools.Pump();
            TickViews();
            ReportTextInputFocus();
            ContinueWarmUp();
            // One event right after a view closed comes too early: the GPU still uses
            // its texture. With nothing left to paint no other event would follow.
            if (Native.HasPendingGarbage())
            {
                IssueGc();
            }
        }

        /// <summary>
        /// Reports queued native log messages through Debug.Log on the main thread.
        /// Bounded per frame so a runaway script cannot stall the editor.
        /// </summary>
        void DrainLogs()
        {
            const int maxPerFrame = 256;
            for (int i = 0; i < maxPerFrame; i++)
            {
                if (!Native.xgu_log_poll(out var level, out var messagePtr, out var handle) ||
                    messagePtr == IntPtr.Zero)
                {
                    break;
                }
                var text = System.Runtime.InteropServices.Marshal.PtrToStringUTF8(messagePtr);
                var message = new WebLogMessage((WebLogLevel)level, text, FindView(handle));
                if (s_recentLogs.Count >= RecentLogCapacity)
                {
                    s_recentLogs.RemoveRange(0, RecentLogCapacity / 10);
                }
                s_recentLogs.Add(message);
                message.View?.RaiseLog(message);
                RaiseLog(message);
                if (SuppressConsoleOutput)
                {
                    continue;
                }
                switch (message.Level)
                {
                    case WebLogLevel.Error:
                        Debug.LogError(text, message.View);
                        break;
                    case WebLogLevel.Warning:
                        Debug.LogWarning(text, message.View);
                        break;
                    default:
                        Debug.Log(text, message.View);
                        break;
                }
            }
            var dropped = Native.xgu_log_dropped_count();
            if (dropped > 0)
            {
                Debug.LogWarning($"[xploit_game_ui] {dropped} log message(s) dropped (queue overflow)");
            }
        }

        // A handler that throws must not cost the rest of the messages, nor the frame.
        static void RaiseLog(in WebLogMessage message)
        {
            try
            {
#if UNITY_EDITOR
                EditorLog?.Invoke(message);
#endif
                Log?.Invoke(message);
            }
            catch (Exception error)
            {
                Debug.LogException(error);
            }
        }

        /// <summary>Asks the graphics backend to paint the view's pending frame (submission thread).</summary>
        internal void IssuePaint(ulong handle)
        {
            if (handle != Native.InvalidView)
            {
                IssueEvent(Native.EventPaint, (IntPtr)handle);
            }
        }

        /// <summary>Lets the native side release GPU resources of destroyed views once the GPU is done with them.</summary>
        internal void IssueGc() => IssueEvent(Native.EventGc, IntPtr.Zero);

        void IssueEvent(int renderEvent, IntPtr data)
        {
            if (!m_nativeReady || m_commandBuffer == null)
            {
                return;
            }
            m_commandBuffer.Clear();
            m_commandBuffer.IssuePluginEventAndData(m_renderEventFunc, m_eventBase + renderEvent, data);
            Graphics.ExecuteCommandBuffer(m_commandBuffer);
        }

        void DestroyAllViews()
        {
            if (!IsCurrent)
            {
                return; // a leftover: the views, and the runtime, are not its own
            }
            if (m_nativeReady)
            {
                // First: closing the DevTools sessions resumes a script stopped at
                // a breakpoint, which would otherwise hold the runtime thread and
                // with it the disposal of every view. The DLL also outlives Play
                // Mode in the editor, and the next session starts its own endpoint.
                Native.xgu_devtools_stop();
            }
            for (int i = m_views.Count - 1; i >= 0; i--)
            {
                var view = m_views[i];
                if (view != null)
                {
                    view.ReleaseNativeView();
                }
            }
            m_views.Clear();
            if (m_nativeReady)
            {
                Native.xgu_views_destroy_all();
                IssueGc();
            }
        }

#if UNITY_EDITOR
        void OnBeforeAssemblyReload()
        {
            DestroyAllViews();
        }
#endif

        void OnApplicationQuit()
        {
            if (!IsCurrent)
            {
                return;
            }
            s_quitting = true;
            DestroyAllViews();
        }

        void OnDestroy()
        {
#if UNITY_EDITOR
            UnityEditor.AssemblyReloadEvents.beforeAssemblyReload -= OnBeforeAssemblyReload;
#endif
            if (!IsCurrent)
            {
                return;
            }
            DestroyAllViews();
            if (m_nativeReady)
            {
                DrainLogs();
                Native.xgu_log_queue_enable(false); // back to the direct IUnityLog sink
            }
            m_textures?.Dispose();
            m_textures = null;
            m_commandBuffer?.Release();
            m_commandBuffer = null;
            m_nativeReady = false;
            s_instance = null;
        }

#if UNITY_EDITOR
        // Removes managers left over from earlier Play Mode sessions by versions
        // that created them DontSave, on the way into Play Mode and out of it.
        [UnityEditor.InitializeOnLoadMethod]
        static void WatchPlayMode()
        {
            UnityEditor.EditorApplication.playModeStateChanged -= OnPlayModeStateChanged;
            UnityEditor.EditorApplication.playModeStateChanged += OnPlayModeStateChanged;
        }

        static void OnPlayModeStateChanged(UnityEditor.PlayModeStateChange change)
        {
            if (change != UnityEditor.PlayModeStateChange.ExitingEditMode &&
                change != UnityEditor.PlayModeStateChange.EnteredEditMode)
            {
                return;
            }
            if (change == UnityEditor.PlayModeStateChange.ExitingEditMode)
            {
                StaticState.Reset();
            }
            foreach (var leftover in Resources.FindObjectsOfTypeAll<HtmlViewManager>())
            {
                if (leftover != null && leftover != s_instance && !UnityEditor.EditorUtility.IsPersistent(leftover))
                {
                    DestroyImmediate(leftover.gameObject);
                }
            }
        }
#endif
    }
}
