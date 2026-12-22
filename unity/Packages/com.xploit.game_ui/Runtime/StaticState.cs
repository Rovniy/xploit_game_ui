#if UNITY_EDITOR
namespace Xploit.GameUI
{
    /// <summary>
    /// With domain reload off (Enter Play Mode Options) static fields survive from one Play
    /// Mode session to the next, and with them the handlers of a game that is over. The
    /// manager calls this on the way into Play Mode, before any code of the game runs:
    /// RuntimeInitializeOnLoadMethod has no order among methods of the same stage, and could
    /// take away what the game has just subscribed.
    ///
    /// A player needs none of it, since every run is a process of its own.
    /// StaticStateTests knows every static field of the package: one that is new has to be
    /// reset here, or be named there with the reason why it may stay.
    /// </summary>
    internal static class StaticState
    {
        public static void Reset()
        {
            NativeLibrary.ResetStatics();
            HtmlViewManager.ResetStatics();
            HtmlView.ResetStatics();
            WebInput.ResetStatics();
            WebJsonWriter.ResetStatics();
        }
    }
}
#endif
