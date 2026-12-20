using UnityEngine;
using Xploit.GameUI;

/// <summary>
/// The minimap of the HUD: a camera that looks down on the player and draws into a
/// texture, which the page shows with &lt;img src="unity:minimap"&gt;. The round shape, the
/// border and the arrow of the player are the page's.
///
/// Setup: add it next to Hud. The player is the main camera unless you set another one.
/// </summary>
[RequireComponent(typeof(HtmlView))]
public sealed class Minimap : MonoBehaviour
{
    [Tooltip("Who is in the middle of the map. The main camera when it is empty.")]
    [SerializeField] Transform m_player;
    [Tooltip("How far one can see on the map, from its middle to its edge.")]
    [SerializeField] float m_range = 25f;
    [Tooltip("How far above the player the camera is. Nothing higher than that is on the map, such as a ceiling.")]
    [SerializeField] float m_height = 50f;
    [Tooltip("How many times a second the map is drawn. The scene is rendered once more for each.")]
    [SerializeField] float m_updatesPerSecond = 15f;
    [SerializeField] LayerMask m_layers = ~0;
    [SerializeField] Color m_background = new Color(0.09f, 0.13f, 0.2f);

    const int Resolution = 256;

    HtmlView m_view;
    Camera m_camera;
    RenderTexture m_texture;
    float m_nextDraw;
    float m_sentHeading;

    void Awake()
    {
        m_view = GetComponent<HtmlView>();
    }

    void OnEnable()
    {
        m_texture = new RenderTexture(Resolution, Resolution, 24) { name = "Minimap" };
        m_camera = new GameObject("Minimap Camera").AddComponent<Camera>();
        m_camera.orthographic = true;
        m_camera.clearFlags = CameraClearFlags.SolidColor;
        m_camera.targetTexture = m_texture;
        m_camera.enabled = false;

        // Opaque: what a camera leaves in the alpha means nothing here. Manual: the map
        // is drawn a few times a second, and the page needs no copy of it in between.
        m_view.SetTexture("minimap", m_texture, PageTextureAlpha.Opaque, PageTextureUpdate.Manual);
        m_view.JsReady += SendHeading;
    }

    void OnDisable()
    {
        m_view.JsReady -= SendHeading;
        m_view.RemoveTexture("minimap");
        if (m_camera != null)
        {
            Destroy(m_camera.gameObject);
        }
        m_texture.Release();
        Destroy(m_texture);
    }

    void Update()
    {
        if (m_camera.enabled)
        {
            // It has drawn at the end of the last frame.
            m_camera.enabled = false;
            m_view.RefreshTexture("minimap");
        }
        var player = Player;
        if (player == null)
        {
            return;
        }
        if (Time.unscaledTime >= m_nextDraw)
        {
            m_nextDraw = Time.unscaledTime + 1f / Mathf.Max(1f, m_updatesPerSecond);
            m_camera.transform.SetPositionAndRotation(
                player.position + Vector3.up * m_height, Quaternion.Euler(90f, 0f, 0f)); // north is up
            m_camera.orthographicSize = m_range;
            m_camera.farClipPlane = m_height * 2f;
            m_camera.cullingMask = m_layers;
            m_camera.backgroundColor = m_background;
            m_camera.enabled = true;
        }
        // The arrow is an element of the page, so it turns with every frame.
        if (Mathf.Abs(Mathf.DeltaAngle(m_sentHeading, player.eulerAngles.y)) > 0.5f)
        {
            SendHeading(m_view);
        }
    }

    Transform Player
    {
        get
        {
            if (m_player == null && Camera.main != null)
            {
                m_player = Camera.main.transform;
            }
            return m_player;
        }
    }

    // Also from JsReady: the page starts anew with every load and shows the map once it
    // knows where the player looks.
    void SendHeading(HtmlView view)
    {
        m_sentHeading = Player != null ? Player.eulerAngles.y : 0f;
        view.Send("playerTurned", m_sentHeading);
    }
}
