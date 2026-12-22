using System;
using System.Collections.Generic;
using UnityEngine;

namespace Xploit.GameUI
{
    // Textures of the game in the page, as unity:name.
    public sealed partial class HtmlView
    {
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
    }
}
