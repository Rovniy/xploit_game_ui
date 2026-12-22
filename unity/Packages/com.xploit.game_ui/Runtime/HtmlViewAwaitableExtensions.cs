using System;
using UnityEngine;

namespace Xploit.GameUI
{
    /// <summary>
    /// RegisterFunctionAsync for handlers that return Unity's Awaitable. Extension methods,
    /// because next to the overloads for Task the compiler could not tell which of them an
    /// async lambda is meant for; it looks at these only when none of those fits.
    /// </summary>
    public static class HtmlViewAwaitableExtensions
    {
        /// <summary>
        /// Registers a function the page can await through Unity.call(name, ...). The
        /// handler may end on a background thread: the answer goes out from the main one.
        /// </summary>
        public static void RegisterFunctionAsync<T>(this HtmlView view, string name, Func<WebArguments, Awaitable<T>> callback)
        {
            if (callback != null)
            {
                view.RegisterFunctionAsync(name, async args => (object)await callback(args));
            }
        }

        /// <summary>The same for a handler without a result: the page's promise resolves with null.</summary>
        public static void RegisterFunctionAsync(this HtmlView view, string name, Func<WebArguments, Awaitable> callback)
        {
            if (callback != null)
            {
                view.RegisterFunctionAsync(name, async args =>
                {
                    await callback(args);
                    return (object)null;
                });
            }
        }
    }
}
