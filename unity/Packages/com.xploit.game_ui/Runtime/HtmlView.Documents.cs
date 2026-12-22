using System;
using UnityEngine;

namespace Xploit.GameUI
{
    // Which document the view shows, and how far its load has come.
    public sealed partial class HtmlView
    {
        // Where a document came from. Kept for as long as the component lives, so
        // that a view the game disabled, or whose graphics device was lost, comes
        // back with the same one.
        readonly struct DocumentSource
        {
            public readonly string Path;
            public readonly string Html;
            public readonly string BasePath;

            public DocumentSource(string path, string html, string basePath)
            {
                Path = path;
                Html = html;
                BasePath = basePath;
            }

            public bool IsEmpty => Path == null && Html == null;
        }

        DocumentSource m_source;
        DocumentSource m_previousSource;
        string m_documentPathSeen;
        bool m_awaitingLoad;
        int m_loadFrame;
        int m_loadCount;
        int m_stageBeforeLoad;
        string m_loadFailure;

        /// <summary>Document loaded automatically when the component is enabled (may be empty).</summary>
        public string DocumentPath
        {
            get => m_documentPath;
            set => m_documentPath = value;
        }

        /// <summary>
        /// Loads an HTML document. The path is relative to StreamingAssets, for
        /// example "UI/MainMenu/index.html". Parsing and script execution happen
        /// on the native runtime thread; <see cref="JsReady"/> or
        /// <see cref="LoadFailed"/> tells how it went. A document that cannot be
        /// loaded leaves the current one in place.
        /// References that would leave StreamingAssets are refused.
        ///
        /// The view remembers the document: while the component is disabled this
        /// only notes it, and enabling the component loads it.
        /// </summary>
        public void Load(string path)
        {
            if (string.IsNullOrEmpty(path))
            {
                Debug.LogError("[xploit_game_ui] Load: the path is empty");
                return;
            }
            Open(new DocumentSource(path, null, null), false);
        }

        /// <summary>
        /// Loads HTML held in memory. <paramref name="basePath"/> anchors relative
        /// references. Remembered like the path given to <see cref="Load"/>.
        /// </summary>
        public void LoadHtml(string html, string basePath = null)
        {
            if (html == null)
            {
                return;
            }
            Open(new DocumentSource(null, html, basePath ?? string.Empty), false);
        }

        /// <summary>
        /// Loads the current document again, with a fresh JavaScript isolate. A
        /// document given to <see cref="Load"/> is read from disk again.
        /// </summary>
        public void Reload()
        {
            if (!IsCreated)
            {
                return;
            }
            if (!m_source.IsEmpty)
            {
                Open(m_source, true);
            }
            else if (!string.IsNullOrEmpty(m_documentPath))
            {
                Load(m_documentPath);
            }
        }

        /// <summary>Path of the current document, or null when it came from memory or there is none.</summary>
        public string LoadedPath => m_source.Path;

        // When the current document was asked for: a file written after it may not
        // be in the page. The editor reloads a page whose files are newer.
        internal DateTime LoadStartedUtc { get; private set; }

        void OpenRememberedDocument()
        {
            if (!IsCreated)
            {
                return;
            }
            var source = m_source;
            // DocumentPath was changed after the last load, so it is the newer wish.
            if (source.IsEmpty || (m_documentPathSeen ?? string.Empty) != (m_documentPath ?? string.Empty))
            {
                source = new DocumentSource(string.IsNullOrEmpty(m_documentPath) ? null : m_documentPath, null, null);
            }
            m_source = default;
            m_reportedStage = 0;
            m_awaitingLoad = false;
            if (!source.IsEmpty)
            {
                Open(source, false);
            }
            else if (m_drawTestFrameOnEnable)
            {
                DrawTestFrame();
            }
        }

        void Open(DocumentSource source, bool reload)
        {
            m_documentPathSeen = m_documentPath;
            if (!IsCreated)
            {
                m_source = source;
                return;
            }
            m_loadFailure = null;
            if (source.Path != null && IsMissing(source.Path))
            {
                // The runtime would find out too, but only on its own thread. Nothing
                // has been touched yet, so the current document simply stays.
                m_loadFailure = $"cannot read \"{source.Path}\" in StreamingAssets";
                Debug.LogError($"[xploit_game_ui] view \"{name}\": {m_loadFailure}", this);
                return;
            }
            Native.Status status;
            LoadStartedUtc = DateTime.UtcNow;
            if (source.Html != null)
            {
                status = Native.xgu_view_load_html(m_handle, source.Html, source.BasePath);
            }
            else
            {
                status = reload
                    ? Native.xgu_view_reload(m_handle)
                    : Native.xgu_view_load(m_handle, source.Path);
            }
            if (status != Native.Status.Ok)
            {
                m_loadFailure = $"the runtime refused the document ({status})";
                Debug.LogError($"[xploit_game_ui] view \"{name}\": {m_loadFailure}", this);
                return;
            }
            m_missingTextures.Clear();
            m_previousSource = m_source;
            m_stageBeforeLoad = m_reportedStage;
            m_source = source;
            m_reportedStage = 0;
            m_awaitingLoad = true;
            m_loadFrame = Time.frameCount;
            m_loadCount++;
        }

        // Only what is certainly not there. The runtime drops a query and a fragment
        // and decodes %-escapes, so both readings of the path count.
        static bool IsMissing(string path)
        {
            try
            {
                var root = Application.streamingAssetsPath;
                if (System.IO.File.Exists(System.IO.Path.Combine(root, path)))
                {
                    return false;
                }
                var end = path.IndexOfAny(new[] { '?', '#' });
                var plain = Uri.UnescapeDataString(end >= 0 ? path.Substring(0, end) : path);
                return !System.IO.File.Exists(System.IO.Path.Combine(root, plain));
            }
            catch (ArgumentException)
            {
                return false; // not a path at all: the runtime says what is wrong with it
            }
        }

        /// <summary>Lifecycle state of the native view.</summary>
        public ViewState State => IsCreated ? Native.xgu_view_get_state(m_handle) : ViewState.Destroyed;

        /// <summary>
        /// Raised once the document is parsed and the DOM can be queried. This and
        /// the two events below come for every load: the first one, another
        /// document, a reload, and the view being enabled again.
        /// </summary>
        public event Action<HtmlView> DomReady;

        /// <summary>
        /// Raised once the document's scripts have run. The state of the page needs no
        /// event: what <see cref="SetState"/> was given is there before the scripts, after
        /// every load. When JavaScript could not be started neither this nor
        /// <see cref="Interactive"/> is raised; the Console says why.
        /// </summary>
        public event Action<HtmlView> JsReady;

        /// <summary>Raised once a frame has been painted and the view accepts input.</summary>
        public event Action<HtmlView> Interactive;

        /// <summary>
        /// Raised when a document could not be loaded, with the reason. The document
        /// that was there before is still there, and none of the events above are
        /// raised for the failed one.
        /// </summary>
        public event Action<HtmlView, string> LoadFailed;

        // How far the lifecycle has been reported: 0 nothing, 1 DomReady,
        // 2 JsReady, 3 Interactive. Counted rather than compared against the
        // state value, because Paused and Destroyed are not later stages.
        int m_reportedStage;

        // Turns the native state into the events above. Called once a frame.
        void ReportStateChanges()
        {
            if (m_loadFailure != null)
            {
                // Here rather than inside Load, so that a game may subscribe after it.
                var reason = m_loadFailure;
                m_loadFailure = null;
                RaiseLoadFailed(reason);
            }
            if (m_awaitingLoad && !LoadHasStarted())
            {
                return;
            }
            var reached = State switch
            {
                ViewState.DomReady => 1,
                ViewState.JsReady => 2,
                ViewState.Interactive => 3,
                _ => m_reportedStage,
            };
            // A load can pass several stages between two frames, so each one it
            // went through is reported, in order.
            var handle = m_handle;
            var load = m_loadCount;
            while (m_reportedStage < reached)
            {
                m_reportedStage++;
                switch (m_reportedStage)
                {
                    case 1: RaiseLifecycle(DomReady); break;
                    case 2: RaiseJsReady(); break;
                    case 3: RaiseLifecycle(Interactive); break;
                }
                if (m_handle != handle || m_loadCount != load)
                {
                    return; // the handler closed the view or loaded another document
                }
            }
            if (m_reportedStage == 3)
            {
                m_awaitingLoad = false;
            }
        }

        // Whether the native state already speaks for the document asked for last.
        // Until the runtime thread gets to it, the state is the previous one's.
        bool LoadHasStarted()
        {
            switch (Native.GetLoadStatus(m_handle))
            {
                case Native.LoadStatus.Queued:
                    return false;
                case Native.LoadStatus.Failed:
                    m_awaitingLoad = false;
                    m_source = m_previousSource;
                    m_reportedStage = m_stageBeforeLoad;
                    RaiseLoadFailed("the runtime could not load the document; the Console says why");
                    return false;
                case Native.LoadStatus.Unknown:
                    // An older DLL: give the runtime thread a frame to start.
                    return Time.frameCount != m_loadFrame;
                default:
                    return true;
            }
        }

        void RaiseJsReady()
        {
            if (Native.IsJavaScriptAvailable(m_handle))
            {
                RaiseLifecycle(JsReady);
            }
        }

        void RaiseLoadFailed(string reason)
        {
            try
            {
                LoadFailed?.Invoke(this, reason);
            }
            catch (Exception error)
            {
                Debug.LogException(error, this);
            }
        }

        void RaiseLifecycle(Action<HtmlView> handler)
        {
            try
            {
                handler?.Invoke(this);
            }
            catch (Exception error)
            {
                Debug.LogException(error, this);
            }
        }
    }
}
