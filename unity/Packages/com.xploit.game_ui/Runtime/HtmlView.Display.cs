using System;
using UnityEngine;
using UnityEngine.UI;

namespace Xploit.GameUI
{
    // Where the page is seen: its texture, and the RawImage or the mesh that shows it.
    public sealed partial class HtmlView
    {
        WebTexture m_webTexture;
        Material m_material;
        Material m_worldMaterial;
        MaterialPropertyBlock m_propertyBlock;
        MaterialPropertyBlock m_originalPropertyBlock;
        Texture m_rendererTexture;
        Material m_originalMaterial;
        bool m_replacedMaterial;
        Texture m_placeholder;
        Material m_originalImageMaterial;

        /// <summary>Texture with the rendered UI (premultiplied alpha, sRGB). Null until the first frame.</summary>
        public Texture Texture => m_webTexture?.Texture;

        /// <summary>
        /// Raised when <see cref="Texture"/> is another one: with the first frame, after a
        /// change of size, and with null when the view closes. For showing the page
        /// somewhere of your own, such as a material or a UI Toolkit element: the texture
        /// before is destroyed, so do not keep it.
        /// </summary>
        public event Action<HtmlView, Texture> TextureChanged;

        Texture m_reportedTexture;

        void ReportTexture(Texture texture)
        {
            if (ReferenceEquals(texture, m_reportedTexture))
            {
                return;
            }
            m_reportedTexture = texture;
            try
            {
                TextureChanged?.Invoke(this, texture);
            }
            catch (Exception error)
            {
                Debug.LogException(error, this);
            }
        }

        public WebTexture WebTexture => m_webTexture;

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

        void ShowTexture(Texture texture)
        {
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
    }
}
