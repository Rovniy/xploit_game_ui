using System;
using UnityEngine;

namespace Xploit.GameUI
{
    internal enum PageTextureKind
    {
        Texture = 0,
        Sprite = 1,
    }

    /// <summary>
    /// A line of the list Page Textures in the Inspector of an <see cref="HtmlView"/>: a
    /// name, and what the page shows under it. The names of the fields are in the scenes
    /// of the users.
    /// </summary>
    [Serializable]
    internal struct PageTextureEntry
    {
        public string Name;
        public PageTextureKind Kind;
        public Texture Texture;
        public Sprite Sprite;
        public PageTextureAlpha Alpha;
        public PageTextureUpdate Update;

        public bool HasPicture => Kind == PageTextureKind.Sprite ? Sprite != null : Texture != null;

        public PageTextureSource Source => Kind == PageTextureKind.Sprite
            ? new PageTextureSource(null, Sprite, PageTextureAlpha.Straight, PageTextureUpdate.Automatic)
            : new PageTextureSource(Texture, null, Alpha, Update);
    }
}
