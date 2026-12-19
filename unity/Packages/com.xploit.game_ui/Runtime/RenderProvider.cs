namespace Xploit.GameUI
{
    /// <summary>How the native runtime delivers a view's pixels to Unity. Mirrors xgu_provider.</summary>
    public enum RenderProvider
    {
        /// <summary>
        /// D3D12 when Unity runs D3D12 (external texture in the Gamma colour space, one copy
        /// in Linear), otherwise CPU.
        /// </summary>
        Auto = 0,
        /// <summary>Zero-copy: plugin-owned ID3D12Resource wrapped with Texture2D.CreateExternalTexture.</summary>
        D3D12External = 1,
        /// <summary>
        /// One GPU copy of what changed into a typeless texture. Used in the Linear colour
        /// space, where Unity reads the page through an sRGB view of its texture.
        /// </summary>
        D3D12Copy = 2,
        /// <summary>Skia raster + LoadRawTextureData (D3D11, -nographics, tests).</summary>
        Cpu = 3,
        /// <summary>No graphics device available.</summary>
        None = 4,
    }
}
