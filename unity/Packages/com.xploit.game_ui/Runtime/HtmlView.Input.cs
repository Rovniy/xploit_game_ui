using System;
using UnityEngine;

namespace Xploit.GameUI
{
    // The pointer, the keys and the focus, and where on the page a point of the screen is.
    public sealed partial class HtmlView
    {
        Vector2 m_lastWorldPoint;

        /// <summary>
        /// Sends one input event to the native view. Positions are CSS pixels
        /// from the view's top-left. <see cref="WebInput"/> is the usual caller;
        /// call this directly to feed input from your own source.
        ///
        /// The keys of the clipboard are ordinary ones: send the keydown of "c", "x" or "v"
        /// with <see cref="WebModifiers.Ctrl"/>, and the page copies, cuts or pastes.
        /// </summary>
        public void SendInput(WebInputEvent input)
        {
            if (!IsCreated)
            {
                return;
            }
            // The native side copies the strings, so the allocations only need to
            // survive this call.
            var keyPtr = Native.Utf8(input.Key);
            var codePtr = Native.Utf8(input.Code);
            var textPtr = Native.Utf8(input.Text ?? (IsPaste(input) ? GUIUtility.systemCopyBuffer : null));
            try
            {
                var evt = new Native.InputEvent
                {
                    StructSize = (uint)System.Runtime.InteropServices.Marshal.SizeOf<Native.InputEvent>(),
                    Type = (Native.InputType)input.Type,
                    X = input.Position.x,
                    Y = input.Position.y,
                    DeltaX = input.Delta.x,
                    DeltaY = input.Delta.y,
                    Button = (int)input.Button,
                    Buttons = (uint)input.Buttons,
                    Modifiers = (uint)input.Modifiers,
                    Key = keyPtr,
                    Code = codePtr,
                    Text = textPtr,
                    TouchId = input.TouchId,
                    Time = input.Time > 0.0 ? input.Time : Time.realtimeSinceStartupAsDouble,
                    Repeat = input.Repeat,
                };
                var status = Native.xgu_view_send_input(m_handle, ref evt);
                if (status != Native.Status.Ok)
                {
                    Debug.LogError($"[xploit_game_ui] SendInput({input.Type}) failed: {status}");
                }
            }
            finally
            {
                if (keyPtr != IntPtr.Zero) System.Runtime.InteropServices.Marshal.FreeCoTaskMem(keyPtr);
                if (codePtr != IntPtr.Zero) System.Runtime.InteropServices.Marshal.FreeCoTaskMem(codePtr);
                if (textPtr != IntPtr.Zero) System.Runtime.InteropServices.Marshal.FreeCoTaskMem(textPtr);
            }
        }

        // With Alt it is AltGr, which types a character. The page has the last word on whether
        // it pastes.
        static bool IsPaste(in WebInputEvent input)
        {
            const WebModifiers shortcut = WebModifiers.Ctrl | WebModifiers.Alt | WebModifiers.Meta;
            return input.Type == WebInputType.KeyDown && (input.Modifiers & shortcut) == WebModifiers.Ctrl &&
                   (input.Code == "KeyV" || string.Equals(input.Key, "v", StringComparison.OrdinalIgnoreCase));
        }

        /// <summary>
        /// Moves keyboard focus to the element with this id; an empty id clears it.
        /// Focusing an element also gives this view the keyboard (see
        /// <see cref="WebInput.Focus"/>), as a click on it would. The element then
        /// matches <c>:focus-visible</c>, as after a key, so a page styles the focus
        /// of a gamepad the way it styles that of Tab.
        /// </summary>
        public void SetFocus(string elementId)
        {
            if (!IsCreated)
            {
                return;
            }
            if (!string.IsNullOrEmpty(elementId) && TryGetComponent<WebInput>(out var input))
            {
                input.Focus();
            }
            Native.xgu_view_set_focus(m_handle, elementId ?? string.Empty);
        }

        /// <summary>
        /// True while a text field of the page has the caret. Skip the game's own
        /// keys then, so that typing "wasd" into a chat does not walk the player:
        /// <see cref="HtmlViewManager.AnyTextInputFocused"/> asks every view at once.
        /// False while the view is paused, because nothing that is typed reaches it.
        /// </summary>
        public bool IsTextInputFocused => !m_paused && Native.IsTextInputFocused(m_handle);

        /// <summary>
        /// Raised when <see cref="IsTextInputFocused"/> changes: true when a text field
        /// of the page gets the caret, false when it loses it, also because the page
        /// was closed or paused, or another one loaded. It comes at most once a frame, after the
        /// pages have had their frame. <see cref="HtmlViewManager.AnyTextInputFocusedChanged"/>
        /// does the same for all the views together.
        /// </summary>
        public event Action<HtmlView, bool> TextInputFocusChanged;

        bool m_textInputFocused; // as last reported

        // Called by the manager once a frame. Returns whether a text field has the caret.
        internal bool UpdateTextInputFocus() => ReportTextInputFocus(isActiveAndEnabled && IsTextInputFocused);

        bool ReportTextInputFocus(bool focused)
        {
            if (focused == m_textInputFocused)
            {
                return focused;
            }
            m_textInputFocused = focused;
            try
            {
                TextInputFocusChanged?.Invoke(this, focused);
            }
            catch (Exception error)
            {
                Debug.LogException(error, this);
            }
            return focused;
        }

        /// <summary>
        /// Whether the page has something at this point (CSS pixels from the
        /// top-left): an element that takes the pointer, or a background on body or
        /// html. False over the empty part of a HUD and where pointer-events is none.
        /// </summary>
        public bool HitTest(Vector2 viewPoint)
        {
            return viewPoint.x >= 0f && viewPoint.y >= 0f &&
                   viewPoint.x * m_currentRatio <= m_currentSize.x && viewPoint.y * m_currentRatio <= m_currentSize.y &&
                   Native.HitTest(m_handle, viewPoint.x, viewPoint.y);
        }

        /// <summary>
        /// Whether the pointer is over something the page shows; see
        /// <see cref="HitTest"/>. It asks this page alone, and does not know what
        /// else is drawn on top of it. Always false while the cursor is locked.
        /// </summary>
        public bool IsPointerOverContent =>
            IsCreated && Cursor.lockState != CursorLockMode.Locked &&
            WebInput.Source.TryGetPointer(out var screenPoint) &&
            ScreenToView(screenPoint, EventCamera(), out var viewPoint) && HitTest(viewPoint);

        // The camera that turns a screen point into one on this view's canvas, as
        // GraphicRaycaster picks it.
        Camera EventCamera()
        {
            var canvas = m_targetImage != null
                ? m_targetImage.GetComponentInParent<Canvas>()
                : GetComponentInParent<Canvas>();
            if (canvas == null)
            {
                return null; // a mesh: ScreenToView takes the main camera
            }
            canvas = canvas.rootCanvas;
            if (canvas.renderMode == RenderMode.ScreenSpaceOverlay ||
                (canvas.renderMode == RenderMode.ScreenSpaceCamera && canvas.worldCamera == null))
            {
                return null;
            }
            return canvas.worldCamera != null ? canvas.worldCamera : Camera.main;
        }

        /// <summary>
        /// Converts a screen point to view coordinates in CSS pixels. Returns
        /// false when the point is outside the view's rectangle.
        /// </summary>
        public bool ScreenToView(Vector2 screenPoint, Camera camera, out Vector2 viewPoint)
        {
            viewPoint = Vector2.zero;
            var rect = m_targetImage != null ? m_targetImage.rectTransform : transform as RectTransform;
            if (rect == null)
            {
                // A view on a mesh: cast the ray through the point at its collider.
                if (camera == null)
                {
                    camera = Camera.main;
                }
                return camera != null && RayToView(camera.ScreenPointToRay(screenPoint), out viewPoint);
            }
            if (!RectTransformUtility.ScreenPointToLocalPointInRectangle(rect, screenPoint, camera, out var local))
            {
                return false;
            }
            var size = rect.rect.size;
            if (size.x <= 0f || size.y <= 0f)
            {
                return false;
            }
            // Local point is centred with y up; the view is top-left with y down.
            var normalized = new Vector2((local.x - rect.rect.x) / size.x, 1f - (local.y - rect.rect.y) / size.y);
            viewPoint = new Vector2(normalized.x * m_currentSize.x, normalized.y * m_currentSize.y) / m_currentRatio;
            return normalized.x >= 0f && normalized.x <= 1f && normalized.y >= 0f && normalized.y <= 1f;
        }

        /// <summary>
        /// Maps a world ray to view coordinates (CSS pixels from the top-left)
        /// through the Collider on this GameObject. Only this collider is tested:
        /// what is in front of it is the EventSystem's business. When the ray
        /// misses, <paramref name="viewPoint"/> is the last point that hit, so a
        /// drag that leaves the mesh keeps a sensible position.
        /// </summary>
        public bool RayToView(Ray ray, out Vector2 viewPoint)
        {
            viewPoint = m_lastWorldPoint;
            var collider = GetComponent<Collider>();
            if (collider == null || !collider.Raycast(ray, out var hit, float.PositiveInfinity))
            {
                return false;
            }
            return HitToView(hit, out viewPoint);
        }

        /// <summary>
        /// Maps a raycast hit on this GameObject's collider to view coordinates.
        /// A non-convex MeshCollider gives the texture coordinate of the hit, which
        /// works for any mesh with UVs. Any other collider is treated as a quad in the local
        /// XY plane from -0.5 to 0.5, which is what Unity's Quad primitive is.
        /// </summary>
        public bool HitToView(RaycastHit hit, out Vector2 viewPoint)
        {
            Vector2 uv;
            if (hit.collider is MeshCollider meshCollider && meshCollider.sharedMesh != null && !meshCollider.convex)
            {
                uv = hit.textureCoord;
            }
            else
            {
                var local = transform.InverseTransformPoint(hit.point);
                uv = new Vector2(local.x + 0.5f, local.y + 0.5f);
            }
            // UV has v up; the view is top-left with y down.
            viewPoint = new Vector2(uv.x * m_currentSize.x, (1f - uv.y) * m_currentSize.y) / m_currentRatio;
            m_lastWorldPoint = viewPoint;
            return uv.x >= 0f && uv.x <= 1f && uv.y >= 0f && uv.y <= 1f;
        }
    }
}
