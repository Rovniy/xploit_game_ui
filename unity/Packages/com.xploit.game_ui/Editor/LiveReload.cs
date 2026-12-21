using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using UnityEditor;
using UnityEngine;

namespace Xploit.GameUI.Editor
{
    /// <summary>
    /// In Play Mode, loads a page again when a file in its folder under
    /// StreamingAssets changes. A build that writes into that folder, such as
    /// <c>vite build --watch</c>, then shows in the game without leaving Play Mode.
    /// The state given to <see cref="HtmlView.SetState"/> survives the reload.
    /// <para>
    /// Only the folder of the page and the folders inside it count: a page that
    /// takes a file from elsewhere is not loaded again when that file changes.
    /// A page loaded from a string with <see cref="HtmlView.LoadHtml"/> is not
    /// either. <i>Window ▸ Xploit ▸ Reload Pages On Change</i> turns it off.
    /// </para>
    /// </summary>
    [InitializeOnLoad]
    public static class LiveReload
    {
        const string MenuPath = "Window/Xploit/Reload Pages On Change";
        const string PrefKey = "Xploit.GameUI.ReloadPagesOnChange";
        // A build writes one file after another: the page is loaded again once
        // nothing has changed for this long.
        const double QuietSeconds = 0.3;
        // Stands for "anything may have changed", when the watcher lost events.
        internal const string Everything = "*";

        static FileSystemWatcher s_watcher;
        static string s_root;
        // A changed path and when the file was written, or now when it is gone.
        static readonly ConcurrentQueue<(string path, DateTime written)> s_changes =
            new ConcurrentQueue<(string, DateTime)>();
        static readonly Dictionary<string, DateTime> s_pending = new Dictionary<string, DateTime>(StringComparer.OrdinalIgnoreCase);
        static double s_lastChange;

        static LiveReload()
        {
            EditorApplication.playModeStateChanged += OnPlayModeChanged;
            EditorApplication.update += Update;
            // A domain reload in Play Mode, after a script changed, comes here again.
            EditorApplication.delayCall += () => Watch(EditorApplication.isPlaying && Enabled);
        }

        /// <summary>Whether pages are loaded again when their files change. Kept per user.</summary>
        public static bool Enabled
        {
            get => EditorPrefs.GetBool(PrefKey, true);
            set
            {
                EditorPrefs.SetBool(PrefKey, value);
                Watch(EditorApplication.isPlaying && value);
            }
        }

        internal static bool Watching => s_watcher != null;

        [MenuItem(MenuPath, false, 30)]
        static void Toggle() => Enabled = !Enabled;

        [MenuItem(MenuPath, true)]
        static bool ToggleValidate()
        {
            Menu.SetChecked(MenuPath, Enabled);
            return true;
        }

        static void OnPlayModeChanged(PlayModeStateChange change)
        {
            if (change == PlayModeStateChange.EnteredPlayMode)
            {
                Watch(Enabled);
            }
            else if (change == PlayModeStateChange.ExitingPlayMode)
            {
                Watch(false);
            }
        }

        static void Watch(bool on)
        {
            on &= !Application.isBatchMode; // nobody is looking, and tests write pages there
            if (on == Watching)
            {
                return;
            }
            if (!on)
            {
                s_watcher.Dispose();
                s_watcher = null;
                s_pending.Clear();
                while (s_changes.TryDequeue(out _))
                {
                }
                return;
            }
            s_root = Path.GetFullPath(Application.streamingAssetsPath);
            if (!Directory.Exists(s_root))
            {
                return;
            }
            try
            {
                var watcher = new FileSystemWatcher(s_root)
                {
                    IncludeSubdirectories = true,
                    NotifyFilter = NotifyFilters.FileName | NotifyFilters.DirectoryName | NotifyFilters.LastWrite |
                                   NotifyFilters.Size,
                    InternalBufferSize = 64 * 1024,
                };
                // These come on a thread of the pool; Update hands them on.
                watcher.Changed += (_, e) => Note(e.FullPath);
                watcher.Created += (_, e) => Note(e.FullPath);
                watcher.Deleted += (_, e) => Note(e.FullPath);
                watcher.Renamed += (_, e) =>
                {
                    Note(e.OldFullPath);
                    Note(e.FullPath);
                };
                watcher.Error += (_, _) => s_changes.Enqueue((Everything, DateTime.UtcNow));
                watcher.EnableRaisingEvents = true;
                s_watcher = watcher;
            }
            catch (Exception e) when (e is IOException || e is ArgumentException || e is PlatformNotSupportedException)
            {
                Debug.LogWarning($"[xploit_game_ui] pages are not loaded again on change: {e.Message}");
            }
        }

        static void Note(string fullPath)
        {
            if (fullPath.EndsWith(".meta", StringComparison.OrdinalIgnoreCase))
            {
                return; // Unity's own, next to every file it imports
            }
            var relative = RelativePath(s_root, fullPath);
            if (relative != null)
            {
                s_changes.Enqueue((relative, WrittenAt(fullPath)));
            }
        }

        // A file copied in keeps the time it was written, but is created now.
        static DateTime WrittenAt(string fullPath)
        {
            try
            {
                if (File.Exists(fullPath))
                {
                    var written = File.GetLastWriteTimeUtc(fullPath);
                    var created = File.GetCreationTimeUtc(fullPath);
                    return written > created ? written : created;
                }
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
            {
            }
            return DateTime.UtcNow; // gone, or a folder
        }

        static void Update()
        {
            while (s_changes.TryDequeue(out var change))
            {
                s_pending[change.path] = s_pending.TryGetValue(change.path, out var before) && before > change.written
                                             ? before
                                             : change.written;
                s_lastChange = EditorApplication.timeSinceStartup;
            }
            if (s_pending.Count == 0 || EditorApplication.timeSinceStartup - s_lastChange < QuietSeconds)
            {
                return;
            }
            var changed = new List<KeyValuePair<string, DateTime>>(s_pending);
            s_pending.Clear();
            if (!EditorApplication.isPlaying)
            {
                return;
            }
            foreach (var view in new List<HtmlView>(HtmlViewManager.Views))
            {
                if (view == null || !view.IsCreated)
                {
                    continue;
                }
                // A file written before the page was asked for is in it already: a game
                // that writes a page and loads it does not get it twice.
                var cause = changed.Find(c => c.Value > view.LoadStartedUtc && Affects(view.LoadedPath, c.Key)).Key;
                if (cause == null)
                {
                    continue;
                }
                Debug.Log(cause == Everything
                              ? $"[xploit_game_ui] view \"{view.name}\": files changed, loading the page again"
                              : $"[xploit_game_ui] view \"{view.name}\": \"{cause}\" changed, loading the page again",
                          view);
                view.Reload();
            }
        }

        /// <summary>
        /// Whether a change of <paramref name="changed"/> loads the page at
        /// <paramref name="pagePath"/> again. Both are relative to StreamingAssets;
        /// the page path is the one given to <see cref="HtmlView.Load"/>, which may
        /// carry %-escapes, a query and a fragment.
        /// </summary>
        internal static bool Affects(string pagePath, string changed)
        {
            if (string.IsNullOrEmpty(pagePath) || string.IsNullOrEmpty(changed))
            {
                return false;
            }
            if (changed == Everything)
            {
                return true;
            }
            var end = pagePath.IndexOfAny(new[] { '?', '#' });
            var page = (end >= 0 ? pagePath.Substring(0, end) : pagePath).Replace('\\', '/');
            try
            {
                page = Uri.UnescapeDataString(page);
            }
            catch (UriFormatException)
            {
                // a % that starts no escape stays as it is, as in the runtime
            }
            var slash = page.LastIndexOf('/');
            var folder = slash >= 0 ? page.Substring(0, slash + 1) : string.Empty;
            return changed.Replace('\\', '/').StartsWith(folder, StringComparison.OrdinalIgnoreCase);
        }

        internal static string RelativePath(string root, string fullPath)
        {
            var full = fullPath.Replace('\\', '/');
            var prefix = root.Replace('\\', '/').TrimEnd('/') + "/";
            return full.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) ? full.Substring(prefix.Length) : null;
        }
    }
}
