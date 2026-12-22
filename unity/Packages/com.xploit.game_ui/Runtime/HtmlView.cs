using System.Collections.Generic;
using UnityEngine;
using UnityEngine.UI;

namespace Xploit.GameUI
{
    /// <summary>
    /// One HTML document rendered to a texture, shown by a RawImage or on a mesh.
    ///
    /// Disabling the component destroys the native view, and enabling it again
    /// loads the same document from the start: the page's own state is gone, the
    /// handlers registered here stay. Push the game's state from
    /// <see cref="JsReady"/>, which is raised for every load, and the page is
    /// right after each of them.
    /// </summary>
    [AddComponentMenu("Xploit/Game UI/Html View")]
    [DisallowMultipleComponent]
    public sealed partial class HtmlView : MonoBehaviour
    {
        /// <summary>Prints native/provider diagnostics to the Unity Console.</summary>
        public static bool EnableDebug { get; set; }

#if UNITY_EDITOR
        internal static void ResetStatics() // see StaticState
        {
            EnableDebug = false;
            s_warnedAboutTextures = false;
        }
#endif

        [Tooltip("Texture size in device pixels when no RectTransform drives it.")]
        [SerializeField] Vector2Int m_size = new Vector2Int(1280, 720);

        [Tooltip("Follow the size of the RectTransform (RawImage) this view is attached to.")]
        [SerializeField] bool m_sizeFromRectTransform = true;

        [Tooltip("CSS px → device px scale.")]
        [SerializeField] float m_devicePixelRatio = 1f;

        [Tooltip("Multiply the ratio by the Canvas scale factor: one CSS px is then one canvas unit, and the page " +
                 "follows the CanvasScaler like the rest of the UI.")]
        [SerializeField] bool m_scaleWithCanvas;

        [Tooltip("RawImage that displays the view texture (optional; defaults to a RawImage on this GameObject).")]
        [SerializeField] RawImage m_targetImage;

        [Tooltip("Mesh that shows the view texture in the world (optional; defaults to a Renderer on this GameObject " +
                 "when there is no RawImage). Its size in pixels comes from Size.")]
        [SerializeField] Renderer m_targetRenderer;

        [Tooltip("Keep the Renderer's own material and only set its texture. Off: the view draws with the built-in " +
                 "unlit premultiplied shader.")]
        [SerializeField] bool m_keepRendererMaterial;

        [Tooltip("Texture property the view texture goes into when the Renderer keeps its own material " +
                 "(_MainTex for most shaders, _BaseMap for URP).")]
        [SerializeField] string m_rendererTextureProperty = "_MainTex";

        [Tooltip("Paint the built-in test frame while the view has no document, to check that rendering works.")]
        [SerializeField] bool m_drawTestFrameOnEnable;

        [Tooltip("Document to load on enable, relative to StreamingAssets (for example UI/MainMenu/index.html).")]
        [SerializeField] string m_documentPath = "";

        [Tooltip("Textures and sprites of the game that the page shows as unity:name, for example " +
                 "<img src=\"unity:minimap\">. Drop them here. SetTexture does the same from code.")]
        [SerializeField] List<PageTextureEntry> m_pageTextures = new List<PageTextureEntry>();

        // Everything above is in this file and in this order because scenes and prefabs are
        // written so. The other topics have files of their own, HtmlView.*.cs.

        ulong m_handle = Native.InvalidView;
        double m_nextRecovery;
        HtmlViewManager m_manager;

        /// <summary>Native view handle; 0 when the view is not created.</summary>
        public ulong Handle => m_handle;

        public bool IsCreated => m_handle != Native.InvalidView;

        public RenderProvider Provider { get; private set; } = RenderProvider.None;

        bool m_paused;

        /// <summary>
        /// Pauses JavaScript timers and frame processing for this view. It stays
        /// paused when it is disabled and enabled again, and can be paused before
        /// it is enabled: the page is loaded then, but not drawn until it goes on.
        /// A paused view takes no input, gives up the keyboard, and is no neighbour for
        /// a gamepad.
        /// </summary>
        public bool Paused
        {
            get => m_paused;
            set
            {
                m_paused = value;
                if (IsCreated)
                {
                    Native.xgu_view_set_paused(m_handle, value);
                }
            }
        }

        // ---- lifecycle -----------------------------------------------------

        void OnEnable()
        {
            m_manager = HtmlViewManager.Instance;
            if (m_manager == null || !m_manager.IsNativeReady)
            {
                if (NativeLibrary.IsAvailable) // otherwise the Console says it already, once for all views
                {
                    Debug.LogError("[xploit_game_ui] native runtime is not available; HtmlView disabled", this);
                }
                enabled = false;
                return;
            }
            if (m_targetImage == null)
            {
                m_targetImage = GetComponent<RawImage>();
            }
            if (m_targetImage == null && m_targetRenderer == null)
            {
                m_targetRenderer = GetComponent<Renderer>();
            }
            ApplyPageTextures();
            CreateNativeView();
            m_manager.Register(this);
            OpenRememberedDocument();
        }

        void OnDisable()
        {
            if (m_manager != null)
            {
                m_manager.Unregister(this);
            }
            ReleaseNativeView();
            ReportTexture(null);
            ReportTextInputFocus(false); // the page has closed, and its field with it
            if (m_manager != null)
            {
                m_manager.IssueGc();
            }
        }

        void CreateNativeView()
        {
            m_scale = Vector2.zero; // no scale to compare with yet
            ResolveSurface(out var size, out var ratio);
            var provider = HtmlViewManager.Provider;
            if (provider == RenderProvider.D3D12External && QualitySettings.activeColorSpace == ColorSpace.Linear)
            {
                provider = RenderProvider.D3D12Copy;
            }
            var format = provider == RenderProvider.Cpu ? Native.TextureFormat.RGBA8 : Native.TextureFormat.BGRA8;
            var desc = new Native.ViewDesc
            {
                struct_size = (uint)System.Runtime.InteropServices.Marshal.SizeOf<Native.ViewDesc>(),
                width = (uint)Mathf.Max(1, size.x),
                height = (uint)Mathf.Max(1, size.y),
                device_pixel_ratio = ratio,
                format = format,
                provider = provider == RenderProvider.D3D12Copy ? provider : RenderProvider.Auto,
                ui_root = Native.Utf8(Application.streamingAssetsPath),
                name = Native.Utf8(name),
            };
            try
            {
                m_handle = Native.xgu_view_create(ref desc);
            }
            finally
            {
                System.Runtime.InteropServices.Marshal.FreeCoTaskMem(desc.ui_root);
                System.Runtime.InteropServices.Marshal.FreeCoTaskMem(desc.name);
            }
            if (m_handle == Native.InvalidView)
            {
                Debug.LogError($"[xploit_game_ui] failed to create view \"{name}\"");
                return;
            }
            Provider = provider == RenderProvider.None ? RenderProvider.Cpu : provider;
            if (m_paused)
            {
                Native.xgu_view_set_paused(m_handle, true);
            }
            PushAllState(); // before a document, which reads it from its first script on
            m_currentSize = size;
            m_currentRatio = ratio;
            m_webTexture = new WebTexture(m_handle, Provider, format);
            AttachTextures();
            EnsureMaterial();
            PrepareImage();
            if (EnableDebug)
            {
                Debug.Log($"[xploit_game_ui] view \"{name}\" created: {size.x}x{size.y}, provider {Provider}");
            }
        }

        internal void ReleaseNativeView()
        {
            ClearImage();
            ClearRenderer();
            WebDevTools.CancelFor(m_handle);
            m_webTexture?.Release();
            m_webTexture = null;
            if (m_handle != Native.InvalidView)
            {
                Native.xgu_view_destroy(m_handle);
                m_handle = Native.InvalidView;
            }
            DetachTextures();
        }

        // ---- per frame -----------------------------------------------------

        /// <summary>The frame of the manager this view was last part of.</summary>
        internal int LastFrame { get; set; }

        internal void Tick()
        {
            if (!IsCreated)
            {
                return;
            }
            UpdateSurface();
            ApplyPageTextures();
            // In this order: the textures a new frame shows for the first time have to
            // be there before it is painted.
            var hasFrame = Native.xgu_view_has_pending_frame(m_handle);
            if (UpdateTextures() || hasFrame)
            {
                m_manager.IssuePaint(m_handle);
            }
            ReportStateChanges();
            ReportTextureRequests();
            if (!IsCreated)
            {
                return; // a handler disabled or destroyed this view
            }
            var status = Native.xgu_view_status(m_handle);
            if ((status & Native.ViewStatus.DeviceLost) != 0)
            {
                RecoverFromDeviceLoss();
                return;
            }
            m_webTexture.Update();
            var texture = m_webTexture.Texture;
            if (texture == null)
            {
                return; // no frame yet: whatever is shown now stays
            }
            ShowTexture(texture);
            ReportTexture(texture);
        }

        void RecoverFromDeviceLoss()
        {
            // The device may stay lost for a while, and a new view with its whole
            // document every frame would not bring it back sooner.
            if (Time.unscaledTimeAsDouble < m_nextRecovery)
            {
                return;
            }
            m_nextRecovery = Time.unscaledTimeAsDouble + 1.0;
            Debug.LogWarning($"[xploit_game_ui] view \"{name}\": graphics device lost, recreating");
            ReleaseNativeView();
            CreateNativeView();
            OpenRememberedDocument();
            m_manager.WarmUpAgain();
        }

        void OnDestroy()
        {
            HtmlViewManager.ForgetInRecentLogs(this);
            if (m_material != null)
            {
                if (Application.isPlaying) Destroy(m_material); else DestroyImmediate(m_material);
                m_material = null;
            }
            ClearRenderer();
            if (m_worldMaterial != null)
            {
                if (Application.isPlaying) Destroy(m_worldMaterial); else DestroyImmediate(m_worldMaterial);
                m_worldMaterial = null;
            }
        }
    }
}
