using System;
using System.Runtime.InteropServices;

namespace Xploit.GameUI
{
    /// <summary>
    /// P/Invoke bindings for the native runtime (xploit_game_ui.dll).
    /// Mirrors native/include/xploit_game_ui/xgu.h. All strings are UTF-8.
    /// </summary>
    internal static class Native
    {
        public const string Lib = "xploit_game_ui";

        public enum Status
        {
            Ok = 0,
            InvalidArgument = 1,
            InvalidView = 2,
            NotInitialized = 3,
            Unsupported = 4,
            Internal = 5,
        }

        public enum LogLevel
        {
            Debug = 0,
            Info = 1,
            Warning = 2,
            Error = 3,
        }

        public enum TextureFormat
        {
            BGRA8 = 0,
            RGBA8 = 1,
        }


        public const int EventPaint = 0;
        public const int EventTexture = 1;
        public const int EventGc = 2;
        public const int EventWarmUp = 3; // only while xgu_warm_up_remaining says so: an older DLL has not reserved it
        public const int EventCount = 4;

        [Flags]
        public enum ViewStatus : uint
        {
            None = 0,
            TextureReady = 1 << 0,
            TextureRecreated = 1 << 1,
            DeviceLost = 1 << 2,
            PixelsReady = 1 << 3,
        }

        [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
        public delegate void LogFn(IntPtr user, int level, IntPtr message);

        [Flags]
        public enum InitFlags : uint
        {
            None = 0,
            SingleThreaded = 1 << 0,
            NoJit = 1 << 1,
        }


        [StructLayout(LayoutKind.Sequential)]
        public struct InitDesc
        {
            public uint struct_size;
            public IntPtr log_fn;
            public IntPtr log_user;
            public IntPtr data_dir;
            public InitFlags flags;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct ViewDesc
        {
            public uint struct_size;
            public uint width;
            public uint height;
            public float device_pixel_ratio;
            public TextureFormat format;
            public RenderProvider provider;
            public IntPtr ui_root;
            public IntPtr name;
        }

        public const ulong InvalidView = 0;

        // ---- process -------------------------------------------------------

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern IntPtr xgu_version();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern int xgu_ping();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_log_test([MarshalAs(UnmanagedType.LPUTF8Str)] string message);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_initialize(ref InitDesc desc);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_shutdown();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool xgu_is_initialized();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_set_log_callback(IntPtr fn, IntPtr user);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_tick(double timeSeconds);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_log_queue_enable([MarshalAs(UnmanagedType.I1)] bool enabled);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool xgu_log_poll(out int level, out IntPtr message, out ulong view);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern uint xgu_log_dropped_count();

        // ---- DevTools ------------------------------------------------------

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_devtools_start(ushort port);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_devtools_stop();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern ushort xgu_devtools_port();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern uint xgu_view_devtools_url(ulong view, byte[] buffer, uint capacity);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_devtools_send(ulong view, [MarshalAs(UnmanagedType.LPUTF8Str)] string message);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool xgu_devtools_poll(out ulong view, out IntPtr message);

        // ---- rendering -----------------------------------------------------

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern RenderProvider xgu_render_provider();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern int xgu_render_event_base();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern IntPtr xgu_get_render_event_func();

        // ---- views ---------------------------------------------------------

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern ulong xgu_view_create(ref ViewDesc desc);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_destroy(ulong view);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_resize(ulong view, uint width, uint height, float devicePixelRatio);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern IntPtr xgu_view_get_native_texture(ulong view, out uint width, out uint height);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool xgu_view_has_pending_frame(ulong view);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern ViewStatus xgu_view_status(ulong view);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool xgu_view_acquire_pixels(ulong view, out IntPtr data, out uint size, out uint width,
            out uint height, out ulong frameId);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_view_release_pixels(ulong view);

        // ---- documents ------------------------------------------------------

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_load(ulong view, [MarshalAs(UnmanagedType.LPUTF8Str)] string path);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_load_html(ulong view,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string html,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string basePath);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_reload(ulong view);

        // ---- JavaScript -----------------------------------------------------

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_execute_js(ulong view,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string source,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string origin);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_set_paused(ulong view, [MarshalAs(UnmanagedType.I1)] bool paused);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern ViewState xgu_view_get_state(ulong view);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_views_destroy_all();

        // ---- localStorage --------------------------------------------------

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_set_local_storage_file([MarshalAs(UnmanagedType.LPUTF8Str)] string path);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_clear_local_storage();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern void xgu_flush_local_storage();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_draw_test_frame(ulong view);

        // ---- input ---------------------------------------------------------

        public enum InputType
        {
            MouseMove = 0,
            MouseDown = 1,
            MouseUp = 2,
            Wheel = 3,
            PointerLeave = 4,
            KeyDown = 5,
            KeyUp = 6,
            Text = 7,
            TouchBegin = 8,
            TouchMove = 9,
            TouchEnd = 10,
            WindowBlur = 11,
        }

        public enum MouseButton
        {
            None = -1,
            Left = 0,
            Middle = 1,
            Right = 2,
        }

        [Flags]
        public enum MouseButtons : uint
        {
            None = 0,
            Left = 1 << 0,
            Right = 1 << 1,
            Middle = 1 << 2,
        }

        [Flags]
        public enum Modifiers : uint
        {
            None = 0,
            Alt = 1 << 0,
            Ctrl = 1 << 1,
            Shift = 1 << 2,
            Meta = 1 << 3,
        }

        /// <summary>
        /// Mirrors xgu_input_event. The string fields are UTF-8 pointers the
        /// caller owns for the duration of the call, so
        /// <see cref="HtmlView"/> pins them around xgu_view_send_input.
        /// </summary>
        [StructLayout(LayoutKind.Sequential)]
        public struct InputEvent
        {
            public uint StructSize;
            public InputType Type;
            public float X;
            public float Y;
            public float DeltaX;
            public float DeltaY;
            public int Button;
            public uint Buttons;
            public uint Modifiers;
            public IntPtr Key;
            public IntPtr Code;
            public IntPtr Text;
            public int TouchId;
            public double Time;
            [MarshalAs(UnmanagedType.I1)] public bool Repeat;

            public static InputEvent Create(InputType type)
            {
                return new InputEvent
                {
                    StructSize = (uint)Marshal.SizeOf<InputEvent>(),
                    Type = type,
                    Button = (int)MouseButton.None,
                };
            }
        }

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_send_input(ulong view, ref InputEvent evt);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_set_focus(ulong view,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string elementId);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        static extern Status xgu_view_navigate(ulong view, int direction);

        static bool s_noNavigate;

        /// <summary>Unsupported with an older DLL.</summary>
        public static Status Navigate(ulong view, WebDirection direction)
        {
            if (s_noNavigate)
            {
                return Status.Unsupported;
            }
            try
            {
                return xgu_view_navigate(view, (int)direction);
            }
            catch (EntryPointNotFoundException)
            {
                s_noNavigate = true;
                UnityEngine.Debug.LogWarning("[xploit_game_ui] the loaded xploit_game_ui.dll is older than the package and cannot " +
                                 "move the focus of a page; restart the editor");
                return Status.Unsupported;
            }
        }

        // ---- bridge --------------------------------------------------------

        public enum MessageKind
        {
            Emit = 0,
            Call = 1,
            /// <summary>A step of the focus found nothing; Name is the direction.</summary>
            NavigateOut = 2,
            /// <summary>The page copied something; Json is an array with the text.</summary>
            ClipboardWrite = 3,
            /// <summary>navigator.clipboard.readText(), which waits for a reply.</summary>
            ClipboardRead = 4,
        }

        /// <summary>
        /// Mirrors xgu_message. The two string pointers belong to the runtime and
        /// stay valid only until the next poll on the same view, so the managed
        /// side copies them straight away.
        /// </summary>
        [StructLayout(LayoutKind.Sequential)]
        public struct Message
        {
            public uint StructSize;
            public MessageKind Kind;
            public ulong Id;
            public IntPtr Name;
            public IntPtr Json;
        }

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool xgu_view_poll_message(ulong view, ref Message message);

        // The JSON is UTF-8 with a zero at the end, see WebJsonWriter.ToUtf8. Unity hands
        // over the array itself, without a copy; null is NULL.

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_send_event(ulong view,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string name, byte[] json);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_reply(ulong view, ulong id, [MarshalAs(UnmanagedType.I1)] bool ok,
            byte[] json);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_set_state(ulong view,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string key, byte[] json);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern ulong xgu_view_bridge_dropped(ulong view);

        // ---- diagnostics ---------------------------------------------------

        [StructLayout(LayoutKind.Sequential)]
        public struct FrameStats
        {
            public uint StructSize;
            public ulong FramesPublished;
            public ulong FramesSkipped;
            public double StyleMs;
            public double LayoutMs;
            public double PaintMs;
            public double RasterMs;
            public int DamageX;
            public int DamageY;
            public int DamageWidth;
            public int DamageHeight;
            public ulong DamagePixels; // stays 0 with an older DLL
        }

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool xgu_view_get_stats(ulong view, ref FrameStats stats);

        // ---- functions an older DLL does not have ---------------------------

        // The scripts of an updated package meet the old DLL until the editor is
        // restarted. A missing function throws on every call, so the first
        // exception is remembered and the caller gets the answer that keeps the
        // earlier behaviour.

        public enum LoadStatus
        {
            /// <summary>The DLL cannot tell.</summary>
            Unknown = -1,
            /// <summary>Nothing has been asked for yet.</summary>
            None = 0,
            /// <summary>The newest request waits for the runtime thread; the state is still the previous document's.</summary>
            Queued = 1,
            /// <summary>The newest request is being loaded or is the current document.</summary>
            Current = 2,
            /// <summary>The newest request failed; the previous document is still there.</summary>
            Failed = 3,
        }

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        static extern int xgu_view_load_status(ulong view);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        static extern int xgu_view_js_available(ulong view);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        static extern int xgu_view_is_text_input_focused(ulong view);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        static extern int xgu_view_hit_test(ulong view, float x, float y);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        static extern int xgu_has_pending_garbage();

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        static extern uint xgu_view_pixels_damage(ulong view, [Out] int[] rects, uint capacity);

        // ---- textures in a page: all or none of these are there ----

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern ulong xgu_texture_create(uint width, uint height);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_texture_destroy(ulong texture);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern IntPtr xgu_texture_get_native(ulong texture);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_texture_set_pixels(ulong texture, IntPtr pixels, uint size);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern Status xgu_view_set_texture(ulong view,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string name, ulong texture);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        public static extern int xgu_view_shows_texture(ulong view, ulong texture);

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        [return: MarshalAs(UnmanagedType.I1)]
        public static extern bool xgu_view_poll_texture_request(ulong view, out IntPtr name);

        public const ulong InvalidTexture = 0;

        static bool? s_hasTextures;

        /// <summary>Whether the DLL has the functions above; ask before calling them.</summary>
        public static bool HasTextures
        {
            get
            {
                if (s_hasTextures == null)
                {
                    try
                    {
                        xgu_view_shows_texture(InvalidView, InvalidTexture);
                        s_hasTextures = true;
                    }
                    catch (EntryPointNotFoundException)
                    {
                        s_hasTextures = false;
                    }
                }
                return s_hasTextures.Value;
            }
        }

        [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
        static extern int xgu_warm_up_remaining();

        static bool s_noWarmUp;

        /// <summary>How many steps of the warm-up are left: 0 when it is done and when there is nothing to do.</summary>
        public static int WarmUpRemaining()
        {
            if (s_noWarmUp)
            {
                return 0;
            }
            try
            {
                return xgu_warm_up_remaining();
            }
            catch (EntryPointNotFoundException)
            {
                s_noWarmUp = true;
                return 0;
            }
        }

        static bool s_noPendingGarbage;
        static bool s_noLoadStatus;
        static bool s_noJsAvailable;
        static bool s_noTextInputFocused;
        static bool s_noHitTest;
        static bool s_noPixelsDamage;

        /// <summary>Whether textures of closed or resized views wait for a GC event to be freed.</summary>
        public static bool HasPendingGarbage()
        {
            if (s_noPendingGarbage)
            {
                return false;
            }
            try
            {
                return xgu_has_pending_garbage() != 0;
            }
            catch (EntryPointNotFoundException)
            {
                s_noPendingGarbage = true;
                return false;
            }
        }

        public static LoadStatus GetLoadStatus(ulong view)
        {
            if (s_noLoadStatus)
            {
                return LoadStatus.Unknown;
            }
            try
            {
                return (LoadStatus)xgu_view_load_status(view);
            }
            catch (EntryPointNotFoundException)
            {
                s_noLoadStatus = true;
                return LoadStatus.Unknown;
            }
        }

        /// <summary>False once the view's JavaScript runtime failed to start.</summary>
        public static bool IsJavaScriptAvailable(ulong view)
        {
            if (s_noJsAvailable)
            {
                return true;
            }
            try
            {
                return xgu_view_js_available(view) != 0;
            }
            catch (EntryPointNotFoundException)
            {
                s_noJsAvailable = true;
                return true;
            }
        }

        public static bool IsTextInputFocused(ulong view)
        {
            if (s_noTextInputFocused || view == InvalidView)
            {
                return false;
            }
            try
            {
                return xgu_view_is_text_input_focused(view) != 0;
            }
            catch (EntryPointNotFoundException)
            {
                s_noTextInputFocused = true;
                return false;
            }
        }

        /// <summary>Whether the page has something at this point, in CSS pixels. An older DLL: everywhere.</summary>
        public static bool HitTest(ulong view, float x, float y)
        {
            if (view == InvalidView)
            {
                return false;
            }
            if (s_noHitTest)
            {
                return true;
            }
            try
            {
                return xgu_view_hit_test(view, x, y) != 0;
            }
            catch (EntryPointNotFoundException)
            {
                s_noHitTest = true;
                return true;
            }
        }

        /// <summary>
        /// Where the borrowed pixels differ from the ones before: x, y, width and height of each
        /// place, and how many there are. 0 when the DLL cannot tell.
        /// </summary>
        public static int PixelsDamage(ulong view, int[] rects)
        {
            if (s_noPixelsDamage)
            {
                return 0;
            }
            try
            {
                return (int)xgu_view_pixels_damage(view, rects, (uint)(rects.Length / 4));
            }
            catch (EntryPointNotFoundException)
            {
                s_noPixelsDamage = true;
                return 0;
            }
        }

        // ---- helpers -------------------------------------------------------

        public static string Version()
        {
            var ptr = xgu_version();
            return ptr == IntPtr.Zero ? string.Empty : Marshal.PtrToStringUTF8(ptr);
        }

        /// <summary>Allocates a UTF-8 copy of <paramref name="value"/>; free with <see cref="Marshal.FreeCoTaskMem"/>.</summary>
        public static IntPtr Utf8(string value)
        {
            return string.IsNullOrEmpty(value) ? IntPtr.Zero : Marshal.StringToCoTaskMemUTF8(value);
        }
    }
}
