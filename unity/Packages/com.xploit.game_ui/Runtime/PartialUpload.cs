using System;
using System.Collections.Generic;
using Unity.Collections.LowLevel.Unsafe;
using UnityEngine;
using UnityEngine.Rendering;

namespace Xploit.GameUI
{
    /// <summary>
    /// Brings what has changed of a page into its texture where the CPU draws the pages.
    /// Unity can only send all of a texture to the GPU, 8 MB for 1920×1080. So the changed
    /// places go into a small texture, and the GPU copies them from there.
    /// </summary>
    sealed class PartialUpload
    {
        // As many as xgu_view_pixels_damage has at most.
        const int MaxRects = 8;

        // The first one that has room for all places is used.
        static readonly Vector2Int[] s_sizes = { new Vector2Int(512, 128), new Vector2Int(1024, 512) };

        struct Piece
        {
            public RectInt From; // in the pixels of the page
            public Vector2Int At; // in the small texture
        }

        /// <summary>How often only the changes were sent, for the tests.</summary>
        public int Uploads { get; private set; }

        readonly int[] m_rects = new int[MaxRects * 4];
        readonly List<Piece> m_pieces = new List<Piece>();
        readonly Texture2D[] m_textures = new Texture2D[s_sizes.Length];

        /// <summary>
        /// Between acquire and release of the pixels. False when all of the texture has to be
        /// sent: it is small, much has changed, or the device cannot copy.
        /// </summary>
        public bool TryUpload(ulong view, IntPtr pixels, Texture2D target)
        {
            if ((SystemInfo.copyTextureSupport & CopyTextureSupport.Basic) == 0)
            {
                return false;
            }
            var count = Native.PixelsDamage(view, m_rects);
            if (count == 0 || count > MaxRects)
            {
                return false;
            }
            for (int i = 0; i < s_sizes.Length; i++)
            {
                if (s_sizes[i].x * s_sizes[i].y * 2 > target.width * target.height)
                {
                    return false;
                }
                if (Place(count, s_sizes[i]))
                {
                    Upload(pixels, target, i);
                    Uploads++;
                    return true;
                }
            }
            return false;
        }

        // Cuts the changed places to the width of the small texture and puts them next to
        // each other, in rows.
        bool Place(int count, Vector2Int size)
        {
            m_pieces.Clear();
            var next = Vector2Int.zero;
            var rowHeight = 0;
            for (int i = 0; i < count; i++)
            {
                var rect = new RectInt(m_rects[i * 4], m_rects[i * 4 + 1], m_rects[i * 4 + 2], m_rects[i * 4 + 3]);
                for (int x = rect.x; x < rect.xMax; x += size.x)
                {
                    var width = Math.Min(size.x, rect.xMax - x);
                    if (next.x + width > size.x)
                    {
                        next = new Vector2Int(0, next.y + rowHeight);
                        rowHeight = 0;
                    }
                    if (next.y + rect.height > size.y)
                    {
                        return false;
                    }
                    m_pieces.Add(new Piece { From = new RectInt(x, rect.y, width, rect.height), At = next });
                    next.x += width;
                    rowHeight = Math.Max(rowHeight, rect.height);
                }
            }
            return true;
        }

        unsafe void Upload(IntPtr pixels, Texture2D target, int index)
        {
            var size = s_sizes[index];
            var small = m_textures[index];
            if (small == null || small.format != target.format)
            {
                Destroy(small);
                small = new Texture2D(size.x, size.y, target.format, false, false)
                {
                    name = "xploit_game_ui changes",
                    hideFlags = HideFlags.HideAndDontSave,
                };
                m_textures[index] = small;
            }
            var to = (byte*)small.GetRawTextureData<byte>().GetUnsafePtr();
            foreach (var piece in m_pieces)
            {
                UnsafeUtility.MemCpyStride(to + (piece.At.y * size.x + piece.At.x) * 4, size.x * 4,
                    (byte*)pixels + ((long)piece.From.y * target.width + piece.From.x) * 4, target.width * 4,
                    piece.From.width * 4, piece.From.height);
            }
            small.Apply(false, false);
            foreach (var piece in m_pieces)
            {
                // Both can be read by scripts, so this copies in main memory as well.
                Graphics.CopyTexture(small, 0, 0, piece.At.x, piece.At.y, piece.From.width, piece.From.height,
                    target, 0, 0, piece.From.x, piece.From.y);
            }
        }

        public void Release()
        {
            for (int i = 0; i < m_textures.Length; i++)
            {
                Destroy(m_textures[i]);
                m_textures[i] = null;
            }
        }

        static void Destroy(Texture2D texture)
        {
            if (texture == null)
            {
                return;
            }
            if (Application.isPlaying)
            {
                UnityEngine.Object.Destroy(texture);
            }
            else
            {
                UnityEngine.Object.DestroyImmediate(texture);
            }
        }
    }
}
