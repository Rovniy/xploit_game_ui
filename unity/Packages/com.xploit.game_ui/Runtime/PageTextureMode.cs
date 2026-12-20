namespace Xploit.GameUI
{
    /// <summary>What the alpha of a texture that an <see cref="HtmlView"/> shows in its page means.</summary>
    public enum PageTextureAlpha
    {
        /// <summary>The colour does not depend on it: sprites and nearly every imported texture.</summary>
        Straight = 0,
        /// <summary>
        /// The colour is already multiplied by it, as in a RenderTexture that was blended
        /// into from a clear one.
        /// </summary>
        Premultiplied = 1,
        /// <summary>It means nothing. What a camera leaves in the alpha of its target is often not coverage.</summary>
        Opaque = 2,
    }

    /// <summary>When the page gets the contents of a texture again.</summary>
    public enum PageTextureUpdate
    {
        /// <summary>
        /// A Texture2D or a sprite when Unity knows that it has changed (Apply and the
        /// like), anything else, such as a RenderTexture, in every frame that shows it.
        /// </summary>
        Automatic = 0,
        /// <summary>
        /// Only on <see cref="HtmlView.RefreshTexture"/>: for a RenderTexture that is drawn
        /// once or now and then.
        /// </summary>
        Manual = 1,
    }
}
