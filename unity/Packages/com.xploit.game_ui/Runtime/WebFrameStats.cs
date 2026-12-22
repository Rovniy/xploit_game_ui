using UnityEngine;

namespace Xploit.GameUI
{
    /// <summary>
    /// What the last frame of a view cost, and how many it has produced; see
    /// <see cref="HtmlView.TryGetFrameStats(out WebFrameStats)"/>. Times are milliseconds, and of
    /// the last frame only.
    /// </summary>
    public readonly struct WebFrameStats
    {
        internal WebFrameStats(in Native.FrameStats stats)
        {
            StyleMs = stats.StyleMs;
            LayoutMs = stats.LayoutMs;
            PaintMs = stats.PaintMs;
            RasterMs = stats.RasterMs;
            FramesPublished = stats.FramesPublished;
            FramesSkipped = stats.FramesSkipped;
            Damage = new RectInt(stats.DamageX, stats.DamageY, stats.DamageWidth, stats.DamageHeight);
            DamagePixels = stats.DamagePixels;
        }

        /// <summary>Matching the rules of the style sheets to the elements that changed.</summary>
        public double StyleMs { get; }

        public double LayoutMs { get; }

        /// <summary>Recording what is to be drawn.</summary>
        public double PaintMs { get; }

        /// <summary>Drawing it with the CPU. 0 on Direct3D 12, where the GPU draws.</summary>
        public double RasterMs { get; }

        /// <summary>Frames the view has produced. An idle page produces none.</summary>
        public ulong FramesPublished { get; }

        /// <summary>Frames in which there was nothing to redraw.</summary>
        public ulong FramesSkipped { get; }

        /// <summary>The rectangle around everything the frame redrew, in pixels of the texture.</summary>
        public RectInt Damage { get; }

        /// <summary>
        /// The pixels it redrew. Fewer than <see cref="Damage"/> has when the changes were far
        /// apart: each is redrawn on its own, without what lies between.
        /// </summary>
        public ulong DamagePixels { get; }
    }
}
