using System;
using System.Collections.Generic;
using Unity.Collections;
using Unity.Collections.LowLevel.Unsafe;
using UnityEngine;
using UnityEngine.Experimental.Rendering;
using UnityEngine.Rendering;

namespace Xploit.GameUI
{
    /// <summary>What a page shows under a name. Two names with the same source share one copy of it.</summary>
    internal readonly struct PageTextureSource : IEquatable<PageTextureSource>
    {
        public readonly Texture Texture;
        public readonly Sprite Sprite;
        public readonly PageTextureAlpha Alpha;
        public readonly PageTextureUpdate Update;

        public PageTextureSource(Texture texture, Sprite sprite, PageTextureAlpha alpha, PageTextureUpdate update)
        {
            Texture = texture;
            Sprite = sprite;
            Alpha = alpha;
            Update = update;
        }

        // By reference: a destroyed object is equal to null for Unity, and two of
        // them would be one source.
        public bool Equals(PageTextureSource other)
        {
            return ReferenceEquals(Texture, other.Texture) && ReferenceEquals(Sprite, other.Sprite) &&
                   Alpha == other.Alpha && Update == other.Update;
        }

        public override bool Equals(object other) => other is PageTextureSource source && Equals(source);

        public override int GetHashCode()
        {
            var source = (object)Texture ?? Sprite;
            return ((source?.GetHashCode() ?? 0) * 31 + (int)Alpha) * 31 + (int)Update;
        }
    }

    /// <summary>The textures the pages of this process show, and what is needed to draw them.</summary>
    internal sealed class PageTextures
    {
        static readonly int s_stagingId = Shader.PropertyToID("_XguPageTexture");
        static readonly int s_mainTexId = Shader.PropertyToID("_MainTex");
        static readonly int s_alphaId = Shader.PropertyToID("_Alpha");

        readonly Dictionary<PageTextureSource, PageTexture> m_textures =
            new Dictionary<PageTextureSource, PageTexture>();
        readonly IntPtr m_renderEventFunc;
        readonly int m_textureEvent;
        CommandBuffer m_commandBuffer = new CommandBuffer { name = "xploit_game_ui textures" };
        MaterialPropertyBlock m_properties = new MaterialPropertyBlock();
        Material m_material;
        Mesh m_quad;
        bool m_noShader;

        public PageTextures(IntPtr renderEventFunc, int eventBase)
        {
            m_renderEventFunc = renderEventFunc;
            m_textureEvent = eventBase + Native.EventTexture;
        }

        public int Count => m_textures.Count;

        public PageTexture Get(in PageTextureSource source)
        {
            if (!m_textures.TryGetValue(source, out var texture))
            {
                texture = new PageTexture(this, source);
                m_textures.Add(source, texture);
            }
            return texture;
        }

        public void Forget(PageTexture texture) => m_textures.Remove(texture.Source);

        public void Dispose()
        {
            foreach (var texture in new List<PageTexture>(m_textures.Values))
            {
                texture.Dispose();
            }
            m_textures.Clear();
            m_commandBuffer?.Release();
            m_commandBuffer = null;
            Destroy(m_material);
            Destroy(m_quad);
            m_material = null;
            m_quad = null;
        }

        public static void Destroy(UnityEngine.Object thing)
        {
            if (thing == null)
            {
                return;
            }
            if (Application.isPlaying)
            {
                UnityEngine.Object.Destroy(thing);
            }
            else
            {
                UnityEngine.Object.DestroyImmediate(thing);
            }
        }

        // The whole texture, from the lower left corner.
        public Mesh Quad
        {
            get
            {
                if (m_quad == null)
                {
                    m_quad = CreateMesh(
                        new[] { new Vector3(0, 0), new Vector3(0, 1), new Vector3(1, 1), new Vector3(1, 0) },
                        new[] { new Vector2(0, 0), new Vector2(0, 1), new Vector2(1, 1), new Vector2(1, 0) },
                        new ushort[] { 0, 1, 2, 0, 2, 3 });
                }
                return m_quad;
            }
        }

        public static Mesh CreateMesh(Vector3[] vertices, Vector2[] uv, ushort[] triangles)
        {
            var mesh = new Mesh { name = "xploit_game_ui page texture", hideFlags = HideFlags.HideAndDontSave };
            mesh.SetVertices(vertices);
            mesh.SetUVs(0, uv);
            mesh.SetTriangles(triangles, 0);
            return mesh;
        }

        static RenderTextureDescriptor Staging(int width, int height, int levels)
        {
            // Not an sRGB format: the shader encodes the colour, and the smaller levels
            // are averages of encoded values, as in a browser.
            return new RenderTextureDescriptor(width, height, GraphicsFormat.R8G8B8A8_UNorm, GraphicsFormat.None, levels)
            {
                useMipMap = levels > 1,
                autoGenerateMips = false,
            };
        }

        bool Begin(Texture source, PageTextureAlpha alpha)
        {
            if (m_commandBuffer == null)
            {
                return false;
            }
            if (m_material == null)
            {
                var shader = m_noShader ? null : Shader.Find("Hidden/XploitGameUI/PageTexture");
                if (shader == null)
                {
                    if (!m_noShader)
                    {
                        Debug.LogError("[xploit_game_ui] shader Hidden/XploitGameUI/PageTexture not found; " +
                                       "pages cannot show textures");
                    }
                    m_noShader = true;
                    return false;
                }
                m_material = new Material(shader) { name = "xploit_game_ui page texture", hideFlags = HideFlags.HideAndDontSave };
            }
            m_properties.SetTexture(s_mainTexId, source);
            m_properties.SetFloat(s_alphaId, (float)alpha);
            m_commandBuffer.Clear();
            return true;
        }

        void Draw(RenderTargetIdentifier target, Mesh mesh)
        {
            m_commandBuffer.SetRenderTarget(target);
            m_commandBuffer.ClearRenderTarget(false, true, Color.clear);
            m_commandBuffer.DrawMesh(mesh, Matrix4x4.identity, m_material, 0, 0, m_properties);
        }

        void Execute()
        {
            var active = RenderTexture.active;
            Graphics.ExecuteCommandBuffer(m_commandBuffer);
            RenderTexture.active = active;
        }

        /// <summary>Copies the source into the plugin's texture, on the GPU, and tells the plugin.</summary>
        public bool DrawTo(Texture2D target, ulong id, Texture source, Mesh mesh, PageTextureAlpha alpha)
        {
            if (!Begin(source, alpha))
            {
                return false;
            }
            var levels = target.mipmapCount;
            m_commandBuffer.GetTemporaryRT(s_stagingId, Staging(target.width, target.height, levels), FilterMode.Bilinear);
            Draw(s_stagingId, mesh);
            if (levels > 1)
            {
                m_commandBuffer.GenerateMips(s_stagingId);
            }
            m_commandBuffer.CopyTexture(s_stagingId, target);
            m_commandBuffer.ReleaseTemporaryRT(s_stagingId);
            m_commandBuffer.IssuePluginEventAndData(m_renderEventFunc, m_textureEvent, (IntPtr)id);
            Execute();
            return true;
        }

        /// <summary>The source as the plugin wants its pixels. Give it back with ReleaseTemporary.</summary>
        public RenderTexture DrawToTemporary(int width, int height, Texture source, Mesh mesh, PageTextureAlpha alpha)
        {
            if (!Begin(source, alpha))
            {
                return null;
            }
            var target = RenderTexture.GetTemporary(Staging(width, height, 1));
            Draw(target, mesh);
            Execute();
            return target;
        }
    }

    /// <summary>
    /// One texture or sprite of the game that pages show, and the plugin's copy of
    /// it. The copy is made when a page shows the texture and something about it is new.
    /// </summary>
    internal sealed class PageTexture
    {
        public readonly PageTextureSource Source;

        readonly PageTextures m_owner;
        readonly List<(HtmlView View, string Name)> m_names = new List<(HtmlView, string)>();
        ulong m_id = Native.InvalidTexture;
        int m_width;
        int m_height;
        // GPU: the plugin's texture as Unity sees it.
        Texture2D m_copy;
        IntPtr m_native;
        // Of a sprite: its outline, and the atlas it was in when that was made.
        Mesh m_mesh;
        Texture m_atlas;
        uint m_seenUpdate;
        bool m_stale = true;
        bool m_reading;
        int m_drawnFrame = -1;

        public PageTexture(PageTextures owner, in PageTextureSource source)
        {
            m_owner = owner;
            Source = source;
        }

        public void Refresh() => m_stale = true;

        public void AddName(HtmlView view, string name)
        {
            m_names.Add((view, name));
            if (!UpdateSize())
            {
                Native.xgu_view_set_texture(view.Handle, name, m_id);
            }
        }

        /// <param name="take">Whether the name is to mean nothing now; false when another texture has it already.</param>
        public void RemoveName(HtmlView view, string name, bool take)
        {
            m_names.Remove((view, name));
            if (take && view.IsCreated)
            {
                Native.xgu_view_set_texture(view.Handle, name, Native.InvalidTexture);
            }
            if (m_names.Count == 0)
            {
                m_owner.Forget(this);
                Dispose();
            }
        }

        public void Dispose()
        {
            if (m_id != Native.InvalidTexture)
            {
                Native.xgu_texture_destroy(m_id);
                m_id = Native.InvalidTexture;
            }
            PageTextures.Destroy(m_copy); // the resource in it is the plugin's
            PageTextures.Destroy(m_mesh);
            m_copy = null;
            m_mesh = null;
            m_native = IntPtr.Zero;
        }

        /// <summary>The size, and whether the view shows it, for the Inspector.</summary>
        public string Describe(HtmlView view)
        {
            var shown = m_id != Native.InvalidTexture && Native.xgu_view_shows_texture(view.Handle, m_id) != 0;
            return $"{m_width} x {m_height}, {(shown ? "shown" : "not shown")}";
        }

        // The texture to sample; null once the game has destroyed it.
        Texture Picture
        {
            get
            {
                if (ReferenceEquals(Source.Sprite, null))
                {
                    return Source.Texture;
                }
                return Source.Sprite != null ? Source.Sprite.texture : null;
            }
        }

        // The size is a part of the layout of a page, so a source of another size is
        // another texture for the plugin. True when the names have just been given to it.
        bool UpdateSize()
        {
            var width = m_width;
            var height = m_height;
            if (!ReferenceEquals(Source.Sprite, null))
            {
                if (Source.Sprite != null)
                {
                    var size = Source.Sprite.rect.size;
                    width = Mathf.Max(1, Mathf.RoundToInt(size.x));
                    height = Mathf.Max(1, Mathf.RoundToInt(size.y));
                }
            }
            else if (Source.Texture != null)
            {
                width = Source.Texture.width;
                height = Source.Texture.height;
            }
            if (width == m_width && height == m_height)
            {
                return false;
            }
            var old = m_id;
            m_width = width;
            m_height = height;
            m_id = Native.xgu_texture_create((uint)width, (uint)height);
            foreach (var (view, name) in m_names)
            {
                if (view.IsCreated)
                {
                    Native.xgu_view_set_texture(view.Handle, name, m_id);
                }
            }
            if (old != Native.InvalidTexture)
            {
                Native.xgu_texture_destroy(old);
            }
            PageTextures.Destroy(m_copy);
            m_copy = null;
            m_native = IntPtr.Zero;
            m_stale = true;
            return true;
        }

        /// <summary>
        /// Called once a frame for every view that has the texture. True when the view
        /// has to be painted, because the texture it shows has new contents.
        /// </summary>
        public bool Update(HtmlView view)
        {
            UpdateSize();
            if (m_id == Native.InvalidTexture || Native.xgu_view_shows_texture(view.Handle, m_id) == 0)
            {
                return false;
            }
            var gpu = view.Provider != RenderProvider.Cpu;
            if (m_drawnFrame == Time.frameCount)
            {
                return gpu; // drawn for another view
            }
            var picture = Picture;
            if (picture == null || m_reading)
            {
                return false; // the page keeps what it has
            }
            var native = IntPtr.Zero;
            if (gpu)
            {
                native = Native.xgu_texture_get_native(m_id);
                if (native == IntPtr.Zero)
                {
                    return false;
                }
            }
            if (native == m_native && !HasChanged(picture, view.Paused))
            {
                return false;
            }
            var mesh = MeshFor(picture);
            if (!(gpu ? Draw(native, picture, mesh) : Read(picture, mesh)))
            {
                return false;
            }
            m_seenUpdate = picture.updateCount;
            m_stale = false;
            m_drawnFrame = Time.frameCount;
            return gpu;
        }

        bool HasChanged(Texture picture, bool paused)
        {
            if (m_stale)
            {
                return true;
            }
            if (Source.Update == PageTextureUpdate.Manual)
            {
                return false;
            }
            return picture is Texture2D ? picture.updateCount != m_seenUpdate || IsInAnotherAtlas(picture) : !paused;
        }

        bool IsInAnotherAtlas(Texture picture) => !ReferenceEquals(Source.Sprite, null) && picture != m_atlas;

        Mesh MeshFor(Texture picture)
        {
            if (ReferenceEquals(Source.Sprite, null))
            {
                return m_owner.Quad;
            }
            if (m_mesh != null && m_atlas == picture)
            {
                return m_mesh;
            }
            // The outline is in units around the pivot, whatever way the atlas has
            // turned or trimmed the sprite.
            var sprite = Source.Sprite;
            var size = sprite.rect.size;
            var outline = sprite.vertices;
            var vertices = new Vector3[outline.Length];
            for (int i = 0; i < outline.Length; i++)
            {
                var point = outline[i] * sprite.pixelsPerUnit + sprite.pivot;
                vertices[i] = new Vector3(point.x / size.x, point.y / size.y);
            }
            PageTextures.Destroy(m_mesh);
            m_mesh = PageTextures.CreateMesh(vertices, sprite.uv, sprite.triangles);
            m_atlas = picture;
            return m_mesh;
        }

        bool Draw(IntPtr native, Texture picture, Mesh mesh)
        {
            if (m_copy == null)
            {
                m_copy = Texture2D.CreateExternalTexture(m_width, m_height, TextureFormat.RGBA32, true, true, native);
                m_copy.name = "xploit_game_ui page texture";
                m_copy.hideFlags = HideFlags.HideAndDontSave;
            }
            else if (native != m_native)
            {
                m_copy.UpdateExternalTexture(native); // the device was reset
            }
            m_native = native;
            return m_owner.DrawTo(m_copy, m_id, picture, mesh, Source.Alpha);
        }

        // Without a D3D12 device the plugin takes the pixels from main memory.
        bool Read(Texture picture, Mesh mesh)
        {
            if (SystemInfo.graphicsDeviceType == GraphicsDeviceType.Null)
            {
                return false;
            }
            var pixels = m_owner.DrawToTemporary(m_width, m_height, picture, mesh, Source.Alpha);
            if (pixels == null)
            {
                return false;
            }
            if (!SystemInfo.supportsAsyncGPUReadback)
            {
                var active = RenderTexture.active;
                RenderTexture.active = pixels;
                var copy = new Texture2D(m_width, m_height, TextureFormat.RGBA32, false, true);
                copy.ReadPixels(new Rect(0, 0, m_width, m_height), 0, 0, false);
                RenderTexture.active = active;
                SetPixels(copy.GetRawTextureData<byte>());
                PageTextures.Destroy(copy);
                RenderTexture.ReleaseTemporary(pixels);
                return true;
            }
            var id = m_id;
            m_reading = true;
            AsyncGPUReadback.Request(pixels, 0, TextureFormat.RGBA32, request =>
            {
                m_reading = false;
                RenderTexture.ReleaseTemporary(pixels);
                if (id != m_id)
                {
                    return; // disposed, or of another size by now
                }
                if (request.hasError)
                {
                    m_stale = true;
                    return;
                }
                SetPixels(request.GetData<byte>());
            });
            return true;
        }

        unsafe void SetPixels(NativeArray<byte> pixels)
        {
            Native.xgu_texture_set_pixels(m_id, (IntPtr)pixels.GetUnsafeReadOnlyPtr(), (uint)pixels.Length);
        }
    }
}
