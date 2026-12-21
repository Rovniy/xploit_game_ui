using System;
using System.Collections.Generic;
using System.Threading.Tasks;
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
    public sealed class HtmlView : MonoBehaviour
    {
        /// <summary>Prints native/provider diagnostics to the Unity Console.</summary>
        public static bool EnableDebug { get; set; }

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

        ulong m_handle = Native.InvalidView;
        WebTexture m_webTexture;
        Material m_material;
        Material m_worldMaterial;
        MaterialPropertyBlock m_propertyBlock;
        MaterialPropertyBlock m_originalPropertyBlock;
        Texture m_rendererTexture;
        Material m_originalMaterial;
        bool m_replacedMaterial;
        Vector2 m_lastWorldPoint;
        Vector2Int m_currentSize;
        float m_currentRatio = 1f;
        Texture m_placeholder;
        Material m_originalImageMaterial;
        double m_nextRecovery;
        HtmlViewManager m_manager;

        /// <summary>Texture with the rendered UI (premultiplied alpha, sRGB). Null until the first frame.</summary>
        public Texture Texture => m_webTexture?.Texture;

        public WebTexture WebTexture => m_webTexture;

        /// <summary>Native view handle; 0 when the view is not created.</summary>
        public ulong Handle => m_handle;

        public bool IsCreated => m_handle != Native.InvalidView;

        public RenderProvider Provider { get; private set; } = RenderProvider.None;

        public Vector2Int Size
        {
            get => m_size;
            set
            {
                m_size = value;
                if (!m_sizeFromRectTransform)
                {
                    UpdateSurface();
                }
            }
        }

        public bool SizeFromRectTransform
        {
            get => m_sizeFromRectTransform;
            set => m_sizeFromRectTransform = value;
        }

        /// <summary>CSS px to device px scale. A change takes effect with the next frame.</summary>
        public float DevicePixelRatio
        {
            get => m_devicePixelRatio;
            set => m_devicePixelRatio = Mathf.Max(0.1f, value);
        }

        /// <summary>
        /// Multiplies <see cref="DevicePixelRatio"/> by the Canvas scale factor, so
        /// that one CSS px is one canvas unit and the page follows the
        /// CanvasScaler. Off, the page is laid out in screen pixels.
        /// </summary>
        public bool ScaleWithCanvas
        {
            get => m_scaleWithCanvas;
            set => m_scaleWithCanvas = value;
        }

        public RawImage TargetImage
        {
            get => m_targetImage;
            set
            {
                if (m_targetImage == value)
                {
                    return;
                }
                ClearImage();
                m_targetImage = value;
                if (IsCreated)
                {
                    PrepareImage();
                }
            }
        }

        /// <summary>
        /// Renderer that shows the view on a mesh. Pointer input reaches it through
        /// a <see cref="WebInput"/> on this GameObject, a Collider and a
        /// PhysicsRaycaster on the camera.
        /// </summary>
        public Renderer TargetRenderer
        {
            get => m_targetRenderer;
            set
            {
                if (m_targetRenderer == value)
                {
                    return;
                }
                ClearRenderer();
                m_targetRenderer = value;
            }
        }

        /// <summary>Keep the Renderer's material and only set <see cref="RendererTextureProperty"/> on it.</summary>
        public bool KeepRendererMaterial
        {
            get => m_keepRendererMaterial;
            set
            {
                ClearRenderer();
                m_keepRendererMaterial = value;
            }
        }

        public string RendererTextureProperty
        {
            get => m_rendererTextureProperty;
            set
            {
                ClearRenderer();
                m_rendererTextureProperty = value;
            }
        }

        /// <summary>Paints the built-in test frame while the view has no document. Off by default.</summary>
        public bool DrawTestFrameOnEnable
        {
            get => m_drawTestFrameOnEnable;
            set => m_drawTestFrameOnEnable = value;
        }

        /// <summary>Document loaded automatically when the component is enabled (may be empty).</summary>
        public string DocumentPath
        {
            get => m_documentPath;
            set => m_documentPath = value;
        }

        // ---- lifecycle -----------------------------------------------------

        void OnEnable()
        {
            m_manager = HtmlViewManager.Instance;
            if (m_manager == null || !m_manager.IsNativeReady)
            {
                Debug.LogError("[xploit_game_ui] native runtime is not available; HtmlView disabled");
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
            m_webTexture?.Dispose();
            m_webTexture = null;
            if (m_handle != Native.InvalidView)
            {
                Native.xgu_view_destroy(m_handle);
                m_handle = Native.InvalidView;
            }
            DetachTextures();
        }

        // ---- per frame -----------------------------------------------------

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
            if (m_targetImage != null && m_targetImage.texture != texture)
            {
                m_targetImage.texture = texture;
                m_targetImage.material = m_material;
            }
            if (m_targetRenderer != null && m_rendererTexture != texture)
            {
                ApplyRenderer(texture);
            }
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
        }

        // ---- the RawImage --------------------------------------------------

        static Texture2D s_blank;

        // A RawImage without a texture draws a white rectangle, so one that is
        // waiting for its first frame, or whose view is gone, gets a transparent one.
        static Texture2D Blank
        {
            get
            {
                if (s_blank == null)
                {
                    s_blank = new Texture2D(1, 1, TextureFormat.RGBA32, false)
                    {
                        name = "xploit_game_ui blank",
                        hideFlags = HideFlags.HideAndDontSave,
                    };
                    s_blank.SetPixel(0, 0, Color.clear);
                    s_blank.Apply(false, false);
                }
                return s_blank;
            }
        }

        void PrepareImage()
        {
            if (m_targetImage == null)
            {
                return;
            }
            // A texture of the author's own is a loading picture: it stays until the
            // first frame and comes back when the view goes.
            m_placeholder = m_targetImage.texture;
            var own = m_targetImage.material;
            m_originalImageMaterial = own == m_targetImage.defaultMaterial ? null : own; // null means the default
            if (m_placeholder == null)
            {
                m_targetImage.texture = Blank;
            }
        }

        void ClearImage()
        {
            var texture = m_webTexture?.Texture;
            if (m_targetImage != null && texture != null && m_targetImage.texture == texture)
            {
                m_targetImage.texture = m_placeholder != null ? m_placeholder : Blank;
            }
            if (m_targetImage != null && m_material != null && m_targetImage.material == m_material)
            {
                m_targetImage.material = m_originalImageMaterial;
            }
            m_originalImageMaterial = null;
        }

        // The texture goes in through a property block, so a shared material is
        // never modified and several views can use the same one.
        void ApplyRenderer(Texture texture)
        {
            var property = m_keepRendererMaterial && !string.IsNullOrEmpty(m_rendererTextureProperty)
                ? m_rendererTextureProperty
                : "_MainTex";
            if (!m_keepRendererMaterial)
            {
                EnsureWorldMaterial();
                if (texture != null && m_worldMaterial != null && m_targetRenderer.sharedMaterial != m_worldMaterial)
                {
                    m_originalMaterial = m_targetRenderer.sharedMaterial;
                    m_replacedMaterial = true;
                    m_targetRenderer.sharedMaterial = m_worldMaterial;
                }
            }
            if (texture != null)
            {
                if (m_rendererTexture == null && m_targetRenderer.HasPropertyBlock())
                {
                    m_originalPropertyBlock = new MaterialPropertyBlock();
                    m_targetRenderer.GetPropertyBlock(m_originalPropertyBlock);
                }
                m_propertyBlock ??= new MaterialPropertyBlock();
                m_targetRenderer.GetPropertyBlock(m_propertyBlock);
                m_propertyBlock.SetTexture(property, texture);
                m_targetRenderer.SetPropertyBlock(m_propertyBlock);
            }
            else
            {
                // One property cannot be taken out of a block, so the whole goes back.
                m_targetRenderer.SetPropertyBlock(m_originalPropertyBlock);
                m_originalPropertyBlock = null;
            }
            m_rendererTexture = texture;
        }

        // Gives the Renderer back as it was: no texture, its own material.
        void ClearRenderer()
        {
            if (m_targetRenderer != null && m_rendererTexture != null)
            {
                ApplyRenderer(null);
            }
            if (m_targetRenderer != null && m_replacedMaterial && m_targetRenderer.sharedMaterial == m_worldMaterial)
            {
                m_targetRenderer.sharedMaterial = m_originalMaterial;
            }
            m_replacedMaterial = false;
            m_originalMaterial = null;
            m_rendererTexture = null;
        }

        // Texture size and pixel ratio the view should have now.
        void ResolveSurface(out Vector2Int size, out float ratio)
        {
            size = m_size;
            ratio = Mathf.Max(0.1f, m_devicePixelRatio);
            var rt = m_targetImage != null ? m_targetImage.rectTransform : transform as RectTransform;
            if (rt == null || (!m_sizeFromRectTransform && !m_scaleWithCanvas))
            {
                return;
            }
            var canvas = rt.GetComponentInParent<Canvas>();
            float pixelScale = canvas != null ? canvas.scaleFactor : 1f;
            if (m_scaleWithCanvas && pixelScale > 0f)
            {
                ratio *= pixelScale;
            }
            if (!m_sizeFromRectTransform)
            {
                return;
            }
            var rect = rt.rect;
            var canvasScale = canvas != null ? canvas.transform.lossyScale : Vector3.one;
            var own = rt.lossyScale;
            var scale = SettledScale(new Vector2(
                Mathf.Abs(own.x) / Mathf.Max(0.0001f, canvasScale.x),
                Mathf.Abs(own.y) / Mathf.Max(0.0001f, canvasScale.y)));
            int w = Mathf.RoundToInt(rect.width * scale.x * pixelScale);
            int h = Mathf.RoundToInt(rect.height * scale.y * pixelScale);
            if (w > 0 && h > 0)
            {
                size = new Vector2Int(w, h);
            }
            else if (IsCreated)
            {
                size = m_currentSize; // collapsed for now: keep what there is
            }
        }

        const double ScaleSettleSeconds = 0.2;
        Vector2 m_scale;
        Vector2 m_lastScale;
        double m_scaleChangedAt;

        // A window that pops in by animating its scale would otherwise get a new
        // texture and a new page layout on every frame of the animation. The old
        // texture is stretched instead, and the size follows once the scale rests.
        Vector2 SettledScale(Vector2 scale)
        {
            if (m_scale == Vector2.zero)
            {
                // A new view. A very small scale is the first frame of such an
                // animation far more often than the size that is wanted.
                m_scale = scale.x < 0.5f || scale.y < 0.5f ? Vector2.one : scale;
                m_lastScale = scale;
                m_scaleChangedAt = Time.unscaledTimeAsDouble;
                return m_scale;
            }
            if (scale != m_lastScale)
            {
                m_lastScale = scale;
                m_scaleChangedAt = Time.unscaledTimeAsDouble;
            }
            else if (scale != m_scale && scale.x > 0f && scale.y > 0f &&
                     Time.unscaledTimeAsDouble - m_scaleChangedAt >= ScaleSettleSeconds)
            {
                m_scale = scale;
            }
            return m_scale;
        }

        void UpdateSurface()
        {
            if (!IsCreated)
            {
                return;
            }
            ResolveSurface(out var size, out var ratio);
            if (size.x <= 0 || size.y <= 0 || (size == m_currentSize && ratio == m_currentRatio))
            {
                return;
            }
            m_currentSize = size;
            m_currentRatio = ratio;
            Native.xgu_view_resize(m_handle, (uint)size.x, (uint)size.y, ratio);
            if (m_drawTestFrameOnEnable && m_source.IsEmpty)
            {
                DrawTestFrame();
            }
        }

        void EnsureMaterial()
        {
            if (m_material != null)
            {
                return;
            }
            var shader = Shader.Find("XploitGameUI/RawImagePremultiplied");
            if (shader == null)
            {
                Debug.LogWarning("[xploit_game_ui] shader XploitGameUI/RawImagePremultiplied not found; alpha will look wrong");
                return;
            }
            m_material = new Material(shader) { name = "xploit_game_ui premultiplied", hideFlags = HideFlags.HideAndDontSave };
        }

        void EnsureWorldMaterial()
        {
            if (m_worldMaterial != null)
            {
                return;
            }
            var shader = Shader.Find("XploitGameUI/WorldPremultiplied");
            if (shader == null)
            {
                Debug.LogWarning("[xploit_game_ui] shader XploitGameUI/WorldPremultiplied not found; the mesh keeps its material");
                return;
            }
            m_worldMaterial = new Material(shader) { name = "xploit_game_ui world", hideFlags = HideFlags.HideAndDontSave };
        }

        void OnDestroy()
        {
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

        // ---- textures of the game in the page ------------------------------

        // A name of the page and what it stands for. The copy belongs to the native
        // view, so a view that is disabled has only the source.
        sealed class NamedTexture
        {
            public PageTextureSource Source;
            public PageTexture Copy;
        }

        readonly Dictionary<string, NamedTexture> m_textures = new Dictionary<string, NamedTexture>();
        // What the page has asked for and nobody has given it. Only the Inspector reads it.
        readonly HashSet<string> m_missingTextures = new HashSet<string>();
        static bool s_warnedAboutTextures;

        // The list of the Inspector as it was applied last.
        Dictionary<string, PageTextureSource> m_listedTextures = new Dictionary<string, PageTextureSource>();
        [NonSerialized] bool m_listIsNew = true;

        internal List<PageTextureEntry> PageTextureList
        {
            get => m_pageTextures;
            set
            {
                m_pageTextures = value;
                m_listIsNew = true;
            }
        }

        // The editor calls this for every change in the Inspector, Undo included.
        void OnValidate()
        {
            m_listIsNew = true;
        }

        // The list comes before whatever the game does, so a name that both use is the
        // game's. When the list is edited while playing, only the lines that are
        // different count: the rest may have been replaced by the game since.
        void ApplyPageTextures()
        {
            if (!m_listIsNew)
            {
                return;
            }
            m_listIsNew = false;
            if (m_pageTextures.Count == 0 && m_listedTextures.Count == 0)
            {
                return;
            }
            var before = m_listedTextures;
            m_listedTextures = new Dictionary<string, PageTextureSource>();
            foreach (var entry in m_pageTextures)
            {
                if (!string.IsNullOrEmpty(entry.Name) && entry.HasPicture)
                {
                    m_listedTextures[entry.Name] = entry.Source;
                }
            }
            foreach (var pair in before)
            {
                if (!m_listedTextures.ContainsKey(pair.Key) && m_textures.TryGetValue(pair.Key, out var current) &&
                    current.Source.Equals(pair.Value))
                {
                    RemoveTexture(pair.Key);
                }
            }
            foreach (var pair in m_listedTextures)
            {
                if (!before.TryGetValue(pair.Key, out var old) || !old.Equals(pair.Value))
                {
                    SetTexture(pair.Key, pair.Value);
                }
            }
        }

        /// <summary>For the Inspector: what has a name in this view, and what the page misses.</summary>
        internal void GetPageTextures(List<(string Name, string State)> result)
        {
            result.Clear();
            foreach (var pair in m_textures)
            {
                result.Add((pair.Key, pair.Value.Copy != null ? pair.Value.Copy.Describe(this) : "not created"));
            }
            foreach (var missing in m_missingTextures)
            {
                result.Add((missing, "missing"));
            }
            result.Sort((a, b) => string.CompareOrdinal(a.Name, b.Name));
        }

        /// <summary>
        /// Raised when the page wants to show `unity:name` and nothing has that name.
        /// Call <see cref="SetTexture(string, Sprite)"/> with it here or later, when the
        /// texture is loaded. Every name comes once per document.
        /// </summary>
        public event Action<HtmlView, string> TextureRequested;

        /// <summary>
        /// Shows a texture of the game in the page: <c>&lt;img src="unity:name"&gt;</c> or
        /// <c>background-image: url(unity:name)</c>. A RenderTexture is live: the page
        /// shows what is in it now, and spends no style, layout or script on that.
        ///
        /// The texture stays the game's. The view keeps the name while it is disabled
        /// and for every document it loads, until <see cref="RemoveTexture"/> or another
        /// texture takes it. Textures without the page showing them cost nothing.
        /// </summary>
        /// <param name="name">Any text. What has a meaning in a URL, such as a space or %, is written escaped in the page.</param>
        /// <param name="texture">A Texture2D, a RenderTexture or any other 2D texture. Null takes the name away.</param>
        /// <param name="alpha">Use <see cref="PageTextureAlpha.Opaque"/> for what a camera renders.</param>
        /// <param name="update"><see cref="PageTextureUpdate.Manual"/> saves the copy of a RenderTexture that seldom changes.</param>
        public void SetTexture(string name, Texture texture, PageTextureAlpha alpha = PageTextureAlpha.Straight,
            PageTextureUpdate update = PageTextureUpdate.Automatic)
        {
            if (texture == null)
            {
                RemoveTexture(name);
                return;
            }
            SetTexture(name, new PageTextureSource(texture, null, alpha, update));
        }

        /// <summary>
        /// Shows a sprite in the page, also one that is packed in an atlas; see
        /// <see cref="SetTexture(string, Texture, PageTextureAlpha, PageTextureUpdate)"/>.
        /// Its size in CSS pixels is its size in the source image.
        /// </summary>
        public void SetTexture(string name, Sprite sprite)
        {
            if (sprite == null)
            {
                RemoveTexture(name);
                return;
            }
            SetTexture(name, new PageTextureSource(null, sprite, PageTextureAlpha.Straight, PageTextureUpdate.Automatic));
        }

        void SetTexture(string name, in PageTextureSource source)
        {
            if (string.IsNullOrEmpty(name))
            {
                Debug.LogError("[xploit_game_ui] SetTexture: the name is empty", this);
                return;
            }
            if (source.Texture != null && source.Texture.dimension != UnityEngine.Rendering.TextureDimension.Tex2D)
            {
                Debug.LogError($"[xploit_game_ui] view \"{this.name}\": \"{source.Texture.name}\" is not a 2D texture, " +
                               $"so the page cannot show it as \"unity:{name}\"", this);
                return;
            }
            ApplyPageTextures();
            m_missingTextures.Remove(name);
            if (!m_textures.TryGetValue(name, out var entry))
            {
                entry = new NamedTexture();
                m_textures.Add(name, entry);
            }
            else if (entry.Source.Equals(source))
            {
                return;
            }
            var old = entry.Copy;
            entry.Source = source;
            entry.Copy = null;
            Attach(name, entry);
            old?.RemoveName(this, name, entry.Copy == null);
        }

        /// <summary>Takes a name away again; the page shows nothing there.</summary>
        public void RemoveTexture(string name)
        {
            ApplyPageTextures();
            if (name != null && m_textures.Remove(name, out var entry))
            {
                entry.Copy?.RemoveName(this, name, true);
            }
        }

        /// <summary>
        /// Says that a texture has new contents. Needed after drawing into one that is
        /// set to <see cref="PageTextureUpdate.Manual"/>, and after changing a Texture2D on
        /// the GPU (Graphics.CopyTexture, a native plugin), which Unity does not notice.
        /// </summary>
        public void RefreshTexture(string name)
        {
            if (name != null && m_textures.TryGetValue(name, out var entry))
            {
                entry.Copy?.Refresh();
            }
        }

        void Attach(string name, NamedTexture entry)
        {
            if (!IsCreated || entry.Copy != null || m_manager == null || m_manager.Textures == null)
            {
                return;
            }
            if (!Native.HasTextures)
            {
                if (!s_warnedAboutTextures)
                {
                    s_warnedAboutTextures = true;
                    Debug.LogWarning("[xploit_game_ui] the loaded xploit_game_ui.dll is older than the package and cannot " +
                                     "show textures in a page; restart the editor", this);
                }
                return;
            }
            entry.Copy = m_manager.Textures.Get(entry.Source);
            entry.Copy.AddName(this, name);
        }

        void AttachTextures()
        {
            foreach (var pair in m_textures)
            {
                Attach(pair.Key, pair.Value);
            }
        }

        void DetachTextures()
        {
            foreach (var pair in m_textures)
            {
                pair.Value.Copy?.RemoveName(this, pair.Key, false);
                pair.Value.Copy = null;
            }
        }

        // Brings what the page shows up to date. True when it has to be painted for that.
        bool UpdateTextures()
        {
            var changed = false;
            foreach (var pair in m_textures)
            {
                changed |= pair.Value.Copy != null && pair.Value.Copy.Update(this);
            }
            return changed;
        }

        void ReportTextureRequests()
        {
            if (!IsCreated || !Native.HasTextures)
            {
                return;
            }
            const int maxPerFrame = 1024;
            for (int i = 0; i < maxPerFrame && IsCreated && Native.xgu_view_poll_texture_request(m_handle, out var text); i++)
            {
                var requested = System.Runtime.InteropServices.Marshal.PtrToStringUTF8(text);
                m_missingTextures.Add(requested);
                if (TextureRequested == null)
                {
                    Debug.LogWarning($"[xploit_game_ui] view \"{name}\": the page shows \"unity:{requested}\", and no texture " +
                                     "has that name yet. Add it to Page Textures in the Inspector, call " +
                                     $"SetTexture(\"{requested}\", ...), or answer TextureRequested.", this);
                    continue;
                }
                try
                {
                    TextureRequested(this, requested);
                }
                catch (Exception error)
                {
                    Debug.LogException(error, this);
                }
            }
        }

        // ---- test frame ----------------------------------------------------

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

        // ---- input ---------------------------------------------------------

        /// <summary>
        /// Sends one input event to the native view. Positions are CSS pixels
        /// from the view's top-left. <see cref="WebInput"/> is the usual caller;
        /// call this directly to feed input from your own source.
        /// </summary>
        public void SendInput(WebInputEvent input)
        {
            if (!IsCreated)
            {
                return;
            }
            // The native side copies the strings, so the allocations only need to
            // survive this call.
            var keyPtr = Native.Utf8(input.Key);
            var codePtr = Native.Utf8(input.Code);
            var textPtr = Native.Utf8(input.Text);
            try
            {
                var evt = new Native.InputEvent
                {
                    StructSize = (uint)System.Runtime.InteropServices.Marshal.SizeOf<Native.InputEvent>(),
                    Type = (Native.InputType)input.Type,
                    X = input.Position.x,
                    Y = input.Position.y,
                    DeltaX = input.Delta.x,
                    DeltaY = input.Delta.y,
                    Button = (int)input.Button,
                    Buttons = (uint)input.Buttons,
                    Modifiers = (uint)input.Modifiers,
                    Key = keyPtr,
                    Code = codePtr,
                    Text = textPtr,
                    TouchId = input.TouchId,
                    Time = input.Time > 0.0 ? input.Time : Time.realtimeSinceStartupAsDouble,
                    Repeat = input.Repeat,
                };
                var status = Native.xgu_view_send_input(m_handle, ref evt);
                if (status != Native.Status.Ok)
                {
                    Debug.LogError($"[xploit_game_ui] SendInput({input.Type}) failed: {status}");
                }
            }
            finally
            {
                if (keyPtr != IntPtr.Zero) System.Runtime.InteropServices.Marshal.FreeCoTaskMem(keyPtr);
                if (codePtr != IntPtr.Zero) System.Runtime.InteropServices.Marshal.FreeCoTaskMem(codePtr);
                if (textPtr != IntPtr.Zero) System.Runtime.InteropServices.Marshal.FreeCoTaskMem(textPtr);
            }
        }

        /// <summary>
        /// Moves keyboard focus to the element with this id; an empty id clears it.
        /// Focusing an element also gives this view the keyboard (see
        /// <see cref="WebInput.Focus"/>), as a click on it would. The element then
        /// matches <c>:focus-visible</c>, as after a key, so a page styles the focus
        /// of a gamepad the way it styles that of Tab.
        /// </summary>
        public void SetFocus(string elementId)
        {
            if (!IsCreated)
            {
                return;
            }
            if (!string.IsNullOrEmpty(elementId) && TryGetComponent<WebInput>(out var input))
            {
                input.Focus();
            }
            Native.xgu_view_set_focus(m_handle, elementId ?? string.Empty);
        }

        /// <summary>
        /// True while a text field of the page has the caret. Skip the game's own
        /// keys then, so that typing "wasd" into a chat does not walk the player:
        /// <see cref="HtmlViewManager.AnyTextInputFocused"/> asks every view at once.
        /// </summary>
        public bool IsTextInputFocused => Native.IsTextInputFocused(m_handle);

        /// <summary>
        /// Raised when <see cref="IsTextInputFocused"/> changes: true when a text field
        /// of the page gets the caret, false when it loses it, also because the page
        /// was closed or another one loaded. It comes at most once a frame, after the
        /// pages have had their frame. <see cref="HtmlViewManager.AnyTextInputFocusedChanged"/>
        /// does the same for all the views together.
        /// </summary>
        public event Action<HtmlView, bool> TextInputFocusChanged;

        bool m_textInputFocused; // as last reported

        // Called by the manager once a frame. Returns whether a text field has the caret.
        internal bool UpdateTextInputFocus() => ReportTextInputFocus(isActiveAndEnabled && IsTextInputFocused);

        bool ReportTextInputFocus(bool focused)
        {
            if (focused == m_textInputFocused)
            {
                return focused;
            }
            m_textInputFocused = focused;
            try
            {
                TextInputFocusChanged?.Invoke(this, focused);
            }
            catch (Exception error)
            {
                Debug.LogException(error, this);
            }
            return focused;
        }

        /// <summary>
        /// Whether the page has something at this point (CSS pixels from the
        /// top-left): an element that takes the pointer, or a background on body or
        /// html. False over the empty part of a HUD and where pointer-events is none.
        /// </summary>
        public bool HitTest(Vector2 viewPoint)
        {
            return viewPoint.x >= 0f && viewPoint.y >= 0f &&
                   viewPoint.x * m_currentRatio <= m_currentSize.x && viewPoint.y * m_currentRatio <= m_currentSize.y &&
                   Native.HitTest(m_handle, viewPoint.x, viewPoint.y);
        }

        /// <summary>
        /// Whether the pointer is over something the page shows; see
        /// <see cref="HitTest"/>. It asks this page alone, and does not know what
        /// else is drawn on top of it. Always false while the cursor is locked.
        /// </summary>
        public bool IsPointerOverContent =>
            IsCreated && Cursor.lockState != CursorLockMode.Locked &&
            WebInput.Source.TryGetPointer(out var screenPoint) &&
            ScreenToView(screenPoint, EventCamera(), out var viewPoint) && HitTest(viewPoint);

        // The camera that turns a screen point into one on this view's canvas, as
        // GraphicRaycaster picks it.
        Camera EventCamera()
        {
            var canvas = m_targetImage != null
                ? m_targetImage.GetComponentInParent<Canvas>()
                : GetComponentInParent<Canvas>();
            if (canvas == null)
            {
                return null; // a mesh: ScreenToView takes the main camera
            }
            canvas = canvas.rootCanvas;
            if (canvas.renderMode == RenderMode.ScreenSpaceOverlay ||
                (canvas.renderMode == RenderMode.ScreenSpaceCamera && canvas.worldCamera == null))
            {
                return null;
            }
            return canvas.worldCamera != null ? canvas.worldCamera : Camera.main;
        }

        /// <summary>
        /// Converts a screen point to view coordinates in CSS pixels. Returns
        /// false when the point is outside the view's rectangle.
        /// </summary>
        public bool ScreenToView(Vector2 screenPoint, Camera camera, out Vector2 viewPoint)
        {
            viewPoint = Vector2.zero;
            var rect = m_targetImage != null ? m_targetImage.rectTransform : transform as RectTransform;
            if (rect == null)
            {
                // A view on a mesh: cast the ray through the point at its collider.
                if (camera == null)
                {
                    camera = Camera.main;
                }
                return camera != null && RayToView(camera.ScreenPointToRay(screenPoint), out viewPoint);
            }
            if (!RectTransformUtility.ScreenPointToLocalPointInRectangle(rect, screenPoint, camera, out var local))
            {
                return false;
            }
            var size = rect.rect.size;
            if (size.x <= 0f || size.y <= 0f)
            {
                return false;
            }
            // Local point is centred with y up; the view is top-left with y down.
            var normalized = new Vector2((local.x - rect.rect.x) / size.x, 1f - (local.y - rect.rect.y) / size.y);
            viewPoint = new Vector2(normalized.x * m_currentSize.x, normalized.y * m_currentSize.y) / m_currentRatio;
            return normalized.x >= 0f && normalized.x <= 1f && normalized.y >= 0f && normalized.y <= 1f;
        }

        /// <summary>
        /// Maps a world ray to view coordinates (CSS pixels from the top-left)
        /// through the Collider on this GameObject. Only this collider is tested:
        /// what is in front of it is the EventSystem's business. When the ray
        /// misses, <paramref name="viewPoint"/> is the last point that hit, so a
        /// drag that leaves the mesh keeps a sensible position.
        /// </summary>
        public bool RayToView(Ray ray, out Vector2 viewPoint)
        {
            viewPoint = m_lastWorldPoint;
            var collider = GetComponent<Collider>();
            if (collider == null || !collider.Raycast(ray, out var hit, float.PositiveInfinity))
            {
                return false;
            }
            return HitToView(hit, out viewPoint);
        }

        /// <summary>
        /// Maps a raycast hit on this GameObject's collider to view coordinates.
        /// A non-convex MeshCollider gives the texture coordinate of the hit, which
        /// works for any mesh with UVs. Any other collider is treated as a quad in the local
        /// XY plane from -0.5 to 0.5, which is what Unity's Quad primitive is.
        /// </summary>
        public bool HitToView(RaycastHit hit, out Vector2 viewPoint)
        {
            Vector2 uv;
            if (hit.collider is MeshCollider meshCollider && meshCollider.sharedMesh != null && !meshCollider.convex)
            {
                uv = hit.textureCoord;
            }
            else
            {
                var local = transform.InverseTransformPoint(hit.point);
                uv = new Vector2(local.x + 0.5f, local.y + 0.5f);
            }
            // UV has v up; the view is top-left with y down.
            viewPoint = new Vector2(uv.x * m_currentSize.x, (1f - uv.y) * m_currentSize.y) / m_currentRatio;
            m_lastWorldPoint = viewPoint;
            return uv.x >= 0f && uv.x <= 1f && uv.y >= 0f && uv.y <= 1f;
        }

        // ---- documents -----------------------------------------------------

        // Where a document came from. Kept for as long as the component lives, so
        // that a view the game disabled, or whose graphics device was lost, comes
        // back with the same one.
        readonly struct DocumentSource
        {
            public readonly string Path;
            public readonly string Html;
            public readonly string BasePath;

            public DocumentSource(string path, string html, string basePath)
            {
                Path = path;
                Html = html;
                BasePath = basePath;
            }

            public bool IsEmpty => Path == null && Html == null;
        }

        DocumentSource m_source;
        DocumentSource m_previousSource;
        string m_documentPathSeen;
        bool m_awaitingLoad;
        int m_loadFrame;
        int m_loadCount;
        int m_stageBeforeLoad;
        string m_loadFailure;

        /// <summary>
        /// Loads an HTML document. The path is relative to StreamingAssets, for
        /// example "UI/MainMenu/index.html". Parsing and script execution happen
        /// on the native runtime thread; <see cref="JsReady"/> or
        /// <see cref="LoadFailed"/> tells how it went. A document that cannot be
        /// loaded leaves the current one in place.
        /// References that would leave StreamingAssets are refused.
        ///
        /// The view remembers the document: while the component is disabled this
        /// only notes it, and enabling the component loads it.
        /// </summary>
        public void Load(string path)
        {
            if (string.IsNullOrEmpty(path))
            {
                Debug.LogError("[xploit_game_ui] Load: the path is empty");
                return;
            }
            Open(new DocumentSource(path, null, null), false);
        }

        /// <summary>
        /// Loads HTML held in memory. <paramref name="basePath"/> anchors relative
        /// references. Remembered like the path given to <see cref="Load"/>.
        /// </summary>
        public void LoadHtml(string html, string basePath = null)
        {
            if (html == null)
            {
                return;
            }
            Open(new DocumentSource(null, html, basePath ?? string.Empty), false);
        }

        /// <summary>
        /// Loads the current document again, with a fresh JavaScript isolate. A
        /// document given to <see cref="Load"/> is read from disk again.
        /// </summary>
        public void Reload()
        {
            if (!IsCreated)
            {
                return;
            }
            if (!m_source.IsEmpty)
            {
                Open(m_source, true);
            }
            else if (!string.IsNullOrEmpty(m_documentPath))
            {
                Load(m_documentPath);
            }
        }

        /// <summary>Path of the current document, or null when it came from memory or there is none.</summary>
        public string LoadedPath => m_source.Path;

        // When the current document was asked for: a file written after it may not
        // be in the page. The editor reloads a page whose files are newer.
        internal DateTime LoadStartedUtc { get; private set; }

        void OpenRememberedDocument()
        {
            if (!IsCreated)
            {
                return;
            }
            var source = m_source;
            // DocumentPath was changed after the last load, so it is the newer wish.
            if (source.IsEmpty || (m_documentPathSeen ?? string.Empty) != (m_documentPath ?? string.Empty))
            {
                source = new DocumentSource(string.IsNullOrEmpty(m_documentPath) ? null : m_documentPath, null, null);
            }
            m_source = default;
            m_reportedStage = 0;
            m_awaitingLoad = false;
            if (!source.IsEmpty)
            {
                Open(source, false);
            }
            else if (m_drawTestFrameOnEnable)
            {
                DrawTestFrame();
            }
        }

        void Open(DocumentSource source, bool reload)
        {
            m_documentPathSeen = m_documentPath;
            if (!IsCreated)
            {
                m_source = source;
                return;
            }
            m_loadFailure = null;
            if (source.Path != null && IsMissing(source.Path))
            {
                // The runtime would find out too, but only on its own thread. Nothing
                // has been touched yet, so the current document simply stays.
                m_loadFailure = $"cannot read \"{source.Path}\" in StreamingAssets";
                Debug.LogError($"[xploit_game_ui] view \"{name}\": {m_loadFailure}", this);
                return;
            }
            Native.Status status;
            LoadStartedUtc = DateTime.UtcNow;
            if (source.Html != null)
            {
                status = Native.xgu_view_load_html(m_handle, source.Html, source.BasePath);
            }
            else
            {
                status = reload
                    ? Native.xgu_view_reload(m_handle)
                    : Native.xgu_view_load(m_handle, source.Path);
            }
            if (status != Native.Status.Ok)
            {
                m_loadFailure = $"the runtime refused the document ({status})";
                Debug.LogError($"[xploit_game_ui] view \"{name}\": {m_loadFailure}", this);
                return;
            }
            m_missingTextures.Clear();
            m_previousSource = m_source;
            m_stageBeforeLoad = m_reportedStage;
            m_source = source;
            m_reportedStage = 0;
            m_awaitingLoad = true;
            m_loadFrame = Time.frameCount;
            m_loadCount++;
        }

        // Only what is certainly not there. The runtime drops a query and a fragment
        // and decodes %-escapes, so both readings of the path count.
        static bool IsMissing(string path)
        {
            try
            {
                var root = Application.streamingAssetsPath;
                if (System.IO.File.Exists(System.IO.Path.Combine(root, path)))
                {
                    return false;
                }
                var end = path.IndexOfAny(new[] { '?', '#' });
                var plain = Uri.UnescapeDataString(end >= 0 ? path.Substring(0, end) : path);
                return !System.IO.File.Exists(System.IO.Path.Combine(root, plain));
            }
            catch (ArgumentException)
            {
                return false; // not a path at all: the runtime says what is wrong with it
            }
        }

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

        bool m_paused;

        /// <summary>
        /// Pauses JavaScript timers and frame processing for this view. It stays
        /// paused when it is disabled and enabled again, and can be paused before
        /// it is enabled: the page is loaded then, but not drawn until it goes on.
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

        /// <summary>Lifecycle state of the native view.</summary>
        public ViewState State => IsCreated ? Native.xgu_view_get_state(m_handle) : ViewState.Destroyed;

        /// <summary>
        /// Raised once the document is parsed and the DOM can be queried. This and
        /// the two events below come for every load: the first one, another
        /// document, a reload, and the view being enabled again.
        /// </summary>
        public event Action<HtmlView> DomReady;

        /// <summary>
        /// Raised once the document's scripts have run, which is the moment to send
        /// the page its state. When JavaScript could not be started neither this nor
        /// <see cref="Interactive"/> is raised; the Console says why.
        /// </summary>
        public event Action<HtmlView> JsReady;

        /// <summary>Raised once a frame has been painted and the view accepts input.</summary>
        public event Action<HtmlView> Interactive;

        /// <summary>
        /// Raised when a document could not be loaded, with the reason. The document
        /// that was there before is still there, and none of the events above are
        /// raised for the failed one.
        /// </summary>
        public event Action<HtmlView, string> LoadFailed;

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

        // How far the lifecycle has been reported: 0 nothing, 1 DomReady,
        // 2 JsReady, 3 Interactive. Counted rather than compared against the
        // state value, because Paused and Destroyed are not later stages.
        int m_reportedStage;

        // Turns the native state into the events above. Called once a frame.
        void ReportStateChanges()
        {
            if (m_loadFailure != null)
            {
                // Here rather than inside Load, so that a game may subscribe after it.
                var reason = m_loadFailure;
                m_loadFailure = null;
                RaiseLoadFailed(reason);
            }
            if (m_awaitingLoad && !LoadHasStarted())
            {
                return;
            }
            var reached = State switch
            {
                ViewState.DomReady => 1,
                ViewState.JsReady => 2,
                ViewState.Interactive => 3,
                _ => m_reportedStage,
            };
            // A load can pass several stages between two frames, so each one it
            // went through is reported, in order.
            var handle = m_handle;
            var load = m_loadCount;
            while (m_reportedStage < reached)
            {
                m_reportedStage++;
                switch (m_reportedStage)
                {
                    case 1: RaiseLifecycle(DomReady); break;
                    case 2: RaiseJsReady(); break;
                    case 3: RaiseLifecycle(Interactive); break;
                }
                if (m_handle != handle || m_loadCount != load)
                {
                    return; // the handler closed the view or loaded another document
                }
            }
            if (m_reportedStage == 3)
            {
                m_awaitingLoad = false;
            }
        }

        // Whether the native state already speaks for the document asked for last.
        // Until the runtime thread gets to it, the state is the previous one's.
        bool LoadHasStarted()
        {
            switch (Native.GetLoadStatus(m_handle))
            {
                case Native.LoadStatus.Queued:
                    return false;
                case Native.LoadStatus.Failed:
                    m_awaitingLoad = false;
                    m_source = m_previousSource;
                    m_reportedStage = m_stageBeforeLoad;
                    RaiseLoadFailed("the runtime could not load the document; the Console says why");
                    return false;
                case Native.LoadStatus.Unknown:
                    // An older DLL: give the runtime thread a frame to start.
                    return Time.frameCount != m_loadFrame;
                default:
                    return true;
            }
        }

        void RaiseJsReady()
        {
            if (Native.IsJavaScriptAvailable(m_handle))
            {
                RaiseLifecycle(JsReady);
            }
        }

        void RaiseLoadFailed(string reason)
        {
            try
            {
                LoadFailed?.Invoke(this, reason);
            }
            catch (Exception error)
            {
                Debug.LogException(error, this);
            }
        }

        void RaiseLifecycle(Action<HtmlView> handler)
        {
            try
            {
                handler?.Invoke(this);
            }
            catch (Exception error)
            {
                Debug.LogException(error, this);
            }
        }

        /// <summary>
        /// Resizes the view's texture. Normally the RectTransform drives this;
        /// call it when <see cref="SizeFromRectTransform"/> is off.
        /// </summary>
        public void Resize(int width, int height, float devicePixelRatio = 0f)
        {
            if (devicePixelRatio > 0f)
            {
                DevicePixelRatio = devicePixelRatio;
            }
            SizeFromRectTransform = false;
            Size = new Vector2Int(Mathf.Max(1, width), Mathf.Max(1, height));
        }

        // ---- bridge --------------------------------------------------------

        // Largest payload the runtime takes in one message (QueueBridge::kMaxPayloadBytes).
        const int MaxPayloadBytes = 4 * 1024 * 1024;

        // The arrays are replaced, never changed, so that a handler may call On or
        // Off while its event is being delivered, without a copy for every event.
        readonly Dictionary<string, Action<WebEvent>[]> m_eventHandlers = new Dictionary<string, Action<WebEvent>[]>();
        readonly Dictionary<string, Func<WebArguments, object>> m_functions =
            new Dictionary<string, Func<WebArguments, object>>();
        readonly Dictionary<string, Func<WebArguments, Task<object>>> m_asyncFunctions =
            new Dictionary<string, Func<WebArguments, Task<object>>>();

        /// <summary>
        /// Sends an event to the page: every handler registered with
        /// Unity.on(eventName, ...) runs with these arguments. Values are
        /// serialised as JSON, so primitives, strings, arrays, dictionaries and
        /// [Serializable] types all cross. One call carries up to 4 MB of JSON.
        /// An array is one argument, except for an object[], which is the whole
        /// list of arguments.
        /// </summary>
        public void Send(string eventName, params object[] args)
        {
            if (!IsCreated)
            {
                Debug.LogWarning($"[xploit_game_ui] Send on a view that is not created (\"{name}\")");
                return;
            }
            if (string.IsNullOrEmpty(eventName))
            {
                Debug.LogError("[xploit_game_ui] Send: the event name is empty");
                return;
            }
            if (args != null && args.GetType() != typeof(object[]))
            {
                args = new object[] { args }; // a string[] is a value, not the argument list
            }
            var json = WebJson.SerializeArguments(args);
            if (IsTooLarge(json))
            {
                Debug.LogError($"[xploit_game_ui] Send(\"{eventName}\"): {DescribeTooLarge(json)}; nothing was sent", this);
                return;
            }
            var status = Native.xgu_view_send_event(m_handle, eventName, json);
            if (status != Native.Status.Ok)
            {
                Debug.LogError($"[xploit_game_ui] Send(\"{eventName}\") failed: {status}");
            }
        }

        // ---- state ---------------------------------------------------------

        // What this view was given with SetState, as JSON. It wins over the state of
        // HtmlViewManager.SetState under the same key.
        readonly Dictionary<string, string> m_state = new Dictionary<string, string>(StringComparer.Ordinal);

        /// <summary>
        /// Gives the page a value, which it reads as <c>Unity.state[key]</c> and hears of
        /// with <c>Unity.watch(key, ...)</c>. The value travels as JSON, as with Send.
        /// Unlike a message it stays: a page loaded later reads it from its first script
        /// on, and a view that is not created yet keeps it for when it is. Setting what is
        /// there already does nothing, so it is fine to call every frame; the watchers of
        /// the page run once a frame at most.
        /// </summary>
        public void SetState(string key, object value)
        {
            if (!ReadStateValue("SetState", key, value, this, out var json))
            {
                return;
            }
            if (m_state.TryGetValue(key, out var old) && old == json)
            {
                return;
            }
            m_state[key] = json;
            PushState(key, json);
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
                PushState(key, HtmlViewManager.SharedStateOf(key));
            }
        }

        // A key of the manager's state changed; null when it was removed.
        internal void OnSharedStateChanged(string key, string json)
        {
            if (!m_state.ContainsKey(key))
            {
                PushState(key, json);
            }
        }

        // Turns a value into the JSON of the state; false, with an error logged, when
        // it cannot be.
        internal static bool ReadStateValue(string method, string key, object value, UnityEngine.Object context,
            out string json)
        {
            json = null;
            if (string.IsNullOrEmpty(key))
            {
                Debug.LogError($"[xploit_game_ui] {method}: the key is empty", context);
                return false;
            }
            json = WebJson.Serialize(value);
            if (IsTooLarge(json))
            {
                Debug.LogError($"[xploit_game_ui] {method}(\"{key}\"): {DescribeTooLarge(json)}; nothing was set", context);
                return false;
            }
            return true;
        }

        void PushState(string key, string json)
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
            foreach (var shared in HtmlViewManager.SharedState)
            {
                if (!m_state.ContainsKey(shared.Key))
                {
                    PushState(shared.Key, shared.Value);
                }
            }
            foreach (var own in m_state)
            {
                PushState(own.Key, own.Value);
            }
        }

        /// <summary>Subscribes to Unity.emit(eventName, ...) from page script.</summary>
        public void On(string eventName, Action<WebEvent> callback)
        {
            if (string.IsNullOrEmpty(eventName) || callback == null)
            {
                return;
            }
            if (!m_eventHandlers.TryGetValue(eventName, out var handlers))
            {
                handlers = Array.Empty<Action<WebEvent>>();
            }
            var longer = new Action<WebEvent>[handlers.Length + 1];
            handlers.CopyTo(longer, 0);
            longer[handlers.Length] = callback;
            m_eventHandlers[eventName] = longer;
        }

        /// <summary>
        /// Removes one handler, or every handler for the event when
        /// <paramref name="callback"/> is null.
        /// </summary>
        public void Off(string eventName, Action<WebEvent> callback = null)
        {
            if (string.IsNullOrEmpty(eventName) || !m_eventHandlers.TryGetValue(eventName, out var handlers))
            {
                return;
            }
            if (callback == null)
            {
                m_eventHandlers.Remove(eventName);
                return;
            }
            var index = Array.IndexOf(handlers, callback);
            if (index < 0)
            {
                return;
            }
            if (handlers.Length == 1)
            {
                m_eventHandlers.Remove(eventName);
                return;
            }
            var shorter = new Action<WebEvent>[handlers.Length - 1];
            Array.Copy(handlers, 0, shorter, 0, index);
            Array.Copy(handlers, index + 1, shorter, index, shorter.Length - index);
            m_eventHandlers[eventName] = shorter;
        }

        /// <summary>
        /// Registers a function the page can await through Unity.call(name, ...).
        /// The handler runs on Unity's main thread; whatever it returns becomes
        /// the resolved value, and an exception rejects the page's promise.
        /// </summary>
        public void RegisterFunction(string name, Func<WebArguments, object> callback)
        {
            if (string.IsNullOrEmpty(name) || callback == null)
            {
                return;
            }
            m_asyncFunctions.Remove(name);
            m_functions[name] = callback;
        }

        /// <summary>
        /// Same as <see cref="RegisterFunction"/> for work that takes more than a
        /// frame. The page's promise settles when the task does.
        /// </summary>
        public void RegisterFunctionAsync(string name, Func<WebArguments, Task<object>> callback)
        {
            if (string.IsNullOrEmpty(name) || callback == null)
            {
                return;
            }
            m_functions.Remove(name);
            m_asyncFunctions[name] = callback;
        }

        public void UnregisterFunction(string name)
        {
            if (string.IsNullOrEmpty(name))
            {
                return;
            }
            m_functions.Remove(name);
            m_asyncFunctions.Remove(name);
        }

        /// <summary>
        /// What the view's last frame cost, and how many frames it has produced.
        /// An idle document produces none at all. <paramref name="damage"/> is the
        /// rectangle around everything that frame redrew. Changes that are far apart
        /// are redrawn on their own, without what lies between them.
        /// </summary>
        public bool TryGetFrameStats(out double styleMs, out double layoutMs, out double paintMs, out double rasterMs,
            out ulong published, out ulong skipped, out RectInt damage)
        {
            styleMs = layoutMs = paintMs = rasterMs = 0;
            published = skipped = 0;
            damage = default;
            if (!TryGetFrameStats(out var stats))
            {
                return false;
            }
            styleMs = stats.StyleMs;
            layoutMs = stats.LayoutMs;
            paintMs = stats.PaintMs;
            rasterMs = stats.RasterMs;
            published = stats.FramesPublished;
            skipped = stats.FramesSkipped;
            damage = new RectInt(stats.DamageX, stats.DamageY, stats.DamageWidth, stats.DamageHeight);
            return true;
        }

        internal bool TryGetFrameStats(out Native.FrameStats stats)
        {
            stats = new Native.FrameStats
            {
                StructSize = (uint)System.Runtime.InteropServices.Marshal.SizeOf<Native.FrameStats>(),
            };
            return IsCreated && Native.xgu_view_get_stats(m_handle, ref stats);
        }

        /// <summary>Messages dropped because a bridge queue filled up.</summary>
        public ulong BridgeDroppedCount => IsCreated ? Native.xgu_view_bridge_dropped(m_handle) : 0;

        /// <summary>
        /// Delivers what the page queued. Called once a frame by
        /// <see cref="HtmlViewManager"/>, on the main thread.
        /// </summary>
        internal void PumpMessages()
        {
            if (!IsCreated)
            {
                return;
            }
            var message = new Native.Message
            {
                StructSize = (uint)System.Runtime.InteropServices.Marshal.SizeOf<Native.Message>(),
            };
            // A handler may call Send or even Load, so the loop re-reads the
            // handle state every time. Bounded, because the page answers on a thread
            // of its own and may do so faster than the handlers run.
            const int maxPerFrame = 1024;
            for (int i = 0; i < maxPerFrame && IsCreated && Native.xgu_view_poll_message(m_handle, ref message); i++)
            {
                var eventName = message.Name == IntPtr.Zero
                    ? string.Empty
                    : System.Runtime.InteropServices.Marshal.PtrToStringUTF8(message.Name);
                var json = message.Json == IntPtr.Zero
                    ? null
                    : System.Runtime.InteropServices.Marshal.PtrToStringUTF8(message.Json);

                if (message.Kind == Native.MessageKind.Emit)
                {
                    DispatchEmit(eventName, json);
                }
                else
                {
                    DispatchCall(message.Id, eventName, json);
                }
            }
        }

        void DispatchEmit(string eventName, string json)
        {
            if (!m_eventHandlers.TryGetValue(eventName, out var handlers))
            {
                if (EnableDebug)
                {
                    Debug.Log($"[xploit_game_ui] no handler for Unity.emit(\"{eventName}\")");
                }
                return;
            }
            var webEvent = new WebEvent(eventName, WebArguments.FromJson(json), this);
            foreach (var handler in handlers)
            {
                try
                {
                    handler(webEvent);
                }
                catch (Exception error)
                {
                    // One bad handler must not stop the others or the frame.
                    Debug.LogException(error, this);
                }
            }
        }

        void DispatchCall(ulong id, string functionName, string json)
        {
            var args = WebArguments.FromJson(json);
            var handle = m_handle;
            if (m_functions.TryGetValue(functionName, out var sync))
            {
                try
                {
                    Reply(handle, id, functionName, true, WebJson.Serialize(sync(args)));
                }
                catch (Exception error)
                {
                    Reply(handle, id, functionName, false, DescribeError(error));
                    Debug.LogException(error, this);
                }
                return;
            }
            if (m_asyncFunctions.TryGetValue(functionName, out var async))
            {
                RunAsyncCall(handle, id, functionName, async, args);
                return;
            }
            Reply(handle, id, functionName, false,
                DescribeError("ReferenceError", $"no C# function is registered as \"{functionName}\""));
        }

        async void RunAsyncCall(ulong handle, ulong id, string functionName, Func<WebArguments, Task<object>> handler,
            WebArguments args)
        {
            try
            {
                var result = await handler(args);
                Reply(handle, id, functionName, true, WebJson.Serialize(result));
            }
            catch (Exception error)
            {
                Reply(handle, id, functionName, false, DescribeError(error));
                Debug.LogError($"[xploit_game_ui] Unity.call(\"{functionName}\") failed: {error}", this);
            }
        }

        void Reply(ulong handle, ulong id, string functionName, bool ok, string json)
        {
            if (!IsCreated || m_handle != handle)
            {
                return; // the view that asked went away while the call was running
            }
            if (IsTooLarge(json))
            {
                // The page is waiting, so it has to hear about it as well.
                var reason = DescribeTooLarge(json);
                Debug.LogError($"[xploit_game_ui] Unity.call(\"{functionName}\"): {reason}; the call is rejected", this);
                ok = false;
                json = DescribeError("RangeError", reason);
            }
            var status = Native.xgu_view_reply(m_handle, id, ok, json);
            if (status != Native.Status.Ok && EnableDebug)
            {
                Debug.LogWarning($"[xploit_game_ui] the answer to Unity.call(\"{functionName}\") was not delivered: {status}",
                    this);
            }
        }

        internal static bool IsTooLarge(string json)
        {
            // A UTF-16 unit is at most three bytes of UTF-8, so a message of ordinary
            // size is never counted.
            return json != null && json.Length > MaxPayloadBytes / 3 &&
                   System.Text.Encoding.UTF8.GetByteCount(json) > MaxPayloadBytes;
        }

        internal static string DescribeTooLarge(string json)
        {
            return $"{System.Text.Encoding.UTF8.GetByteCount(json) / (1024f * 1024f):0.0} MB of JSON is more than the " +
                   $"{MaxPayloadBytes / (1024 * 1024)} MB one message can carry";
        }

        static string DescribeError(Exception error)
        {
            return WebJson.Serialize(new Dictionary<string, object>
            {
                { "name", error.GetType().Name },
                { "message", error.Message },
                { "stack", error.StackTrace ?? string.Empty },
            });
        }

        static string DescribeError(string errorName, string message)
        {
            return WebJson.Serialize(new Dictionary<string, object>
            {
                { "name", errorName },
                { "message", message },
            });
        }
    }
}
