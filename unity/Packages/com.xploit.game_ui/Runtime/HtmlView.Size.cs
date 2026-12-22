using UnityEngine;

namespace Xploit.GameUI
{
    // How large the page is: the texture in pixels, and how many of them make a CSS pixel.
    public sealed partial class HtmlView
    {
        Vector2Int m_currentSize;
        float m_currentRatio = 1f;

        public Vector2Int Size
        {
            get => m_size;
            set
            {
                m_size = value;
                if (!m_sizeFromRectTransform)
                {
                    UpdateSurface();
                }
            }
        }

        public bool SizeFromRectTransform
        {
            get => m_sizeFromRectTransform;
            set => m_sizeFromRectTransform = value;
        }

        /// <summary>CSS px to device px scale. A change takes effect with the next frame.</summary>
        public float DevicePixelRatio
        {
            get => m_devicePixelRatio;
            set => m_devicePixelRatio = Mathf.Max(0.1f, value);
        }

        /// <summary>
        /// Multiplies <see cref="DevicePixelRatio"/> by the Canvas scale factor, so
        /// that one CSS px is one canvas unit and the page follows the
        /// CanvasScaler. Off, the page is laid out in screen pixels.
        /// </summary>
        public bool ScaleWithCanvas
        {
            get => m_scaleWithCanvas;
            set => m_scaleWithCanvas = value;
        }

        /// <summary>
        /// Resizes the view's texture. Normally the RectTransform drives this;
        /// call it when <see cref="SizeFromRectTransform"/> is off.
        /// </summary>
        public void Resize(int width, int height, float devicePixelRatio = 0f)
        {
            if (devicePixelRatio > 0f)
            {
                DevicePixelRatio = devicePixelRatio;
            }
            SizeFromRectTransform = false;
            Size = new Vector2Int(Mathf.Max(1, width), Mathf.Max(1, height));
        }

        // Texture size and pixel ratio the view should have now.
        void ResolveSurface(out Vector2Int size, out float ratio)
        {
            size = m_size;
            ratio = Mathf.Max(0.1f, m_devicePixelRatio);
            var rt = m_targetImage != null ? m_targetImage.rectTransform : transform as RectTransform;
            if (rt == null || (!m_sizeFromRectTransform && !m_scaleWithCanvas))
            {
                return;
            }
            var canvas = rt.GetComponentInParent<Canvas>();
            float pixelScale = canvas != null ? canvas.scaleFactor : 1f;
            if (m_scaleWithCanvas && pixelScale > 0f)
            {
                ratio *= pixelScale;
            }
            if (!m_sizeFromRectTransform)
            {
                return;
            }
            var rect = rt.rect;
            var canvasScale = canvas != null ? canvas.transform.lossyScale : Vector3.one;
            var own = rt.lossyScale;
            var scale = SettledScale(new Vector2(
                Mathf.Abs(own.x) / Mathf.Max(0.0001f, canvasScale.x),
                Mathf.Abs(own.y) / Mathf.Max(0.0001f, canvasScale.y)));
            int w = Mathf.RoundToInt(rect.width * scale.x * pixelScale);
            int h = Mathf.RoundToInt(rect.height * scale.y * pixelScale);
            if (w > 0 && h > 0)
            {
                size = new Vector2Int(w, h);
            }
            else if (IsCreated)
            {
                size = m_currentSize; // collapsed for now: keep what there is
            }
        }

        const double ScaleSettleSeconds = 0.2;
        Vector2 m_scale;
        Vector2 m_lastScale;
        double m_scaleChangedAt;

        // A window that pops in by animating its scale would otherwise get a new
        // texture and a new page layout on every frame of the animation. The old
        // texture is stretched instead, and the size follows once the scale rests.
        Vector2 SettledScale(Vector2 scale)
        {
            if (m_scale == Vector2.zero)
            {
                // A new view. A very small scale is the first frame of such an
                // animation far more often than the size that is wanted.
                m_scale = scale.x < 0.5f || scale.y < 0.5f ? Vector2.one : scale;
                m_lastScale = scale;
                m_scaleChangedAt = Time.unscaledTimeAsDouble;
                return m_scale;
            }
            if (scale != m_lastScale)
            {
                m_lastScale = scale;
                m_scaleChangedAt = Time.unscaledTimeAsDouble;
            }
            else if (scale != m_scale && scale.x > 0f && scale.y > 0f &&
                     Time.unscaledTimeAsDouble - m_scaleChangedAt >= ScaleSettleSeconds)
            {
                m_scale = scale;
            }
            return m_scale;
        }

        void UpdateSurface()
        {
            if (!IsCreated)
            {
                return;
            }
            ResolveSurface(out var size, out var ratio);
            if (size.x <= 0 || size.y <= 0 || (size == m_currentSize && ratio == m_currentRatio))
            {
                return;
            }
            m_currentSize = size;
            m_currentRatio = ratio;
            Native.xgu_view_resize(m_handle, (uint)size.x, (uint)size.y, ratio);
            if (m_drawTestFrameOnEnable && m_source.IsEmpty)
            {
                DrawTestFrame();
            }
        }
    }
}
