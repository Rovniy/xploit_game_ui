using System.Collections;
using System.Runtime.InteropServices;
using System.Text;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.Rendering;
using UnityEngine.TestTools;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// The pixels of the software renderer reach the texture although only the changed
    /// places are sent. The view asks for that renderer itself, so this runs on every device.
    /// </summary>
    public class PartialUploadTests
    {
        const int Columns = 32;
        const int Rows = 18;
        const int Cell = 40;
        const int Width = Columns * Cell;
        const int Height = Rows * Cell;

        static readonly string[] s_names = { "#f00", "#0f0", "#00f", "#fff" };
        static readonly Color32[] s_colors =
        {
            new Color32(255, 0, 0, 255), new Color32(0, 255, 0, 255),
            new Color32(0, 0, 255, 255), new Color32(255, 255, 255, 255),
        };

        readonly int[] m_cells = new int[Columns * Rows];
        ulong m_view;
        WebTexture m_texture;
        RenderTexture m_copy;

        [SetUp]
        public void SetUp()
        {
            Assert.IsTrue(HtmlViewManager.Instance.IsNativeReady);
            if (SystemInfo.graphicsDeviceType == GraphicsDeviceType.Null)
            {
                Assert.Ignore("there is no GPU to send pixels to");
            }
            System.Array.Clear(m_cells, 0, m_cells.Length);
            var desc = new Native.ViewDesc
            {
                struct_size = (uint)Marshal.SizeOf<Native.ViewDesc>(),
                width = Width,
                height = Height,
                device_pixel_ratio = 1,
                format = Native.TextureFormat.RGBA8,
                provider = RenderProvider.Cpu,
            };
            m_view = Native.xgu_view_create(ref desc);
            Assert.AreNotEqual(Native.InvalidView, m_view);
            m_texture = new WebTexture(m_view, RenderProvider.Cpu, Native.TextureFormat.RGBA8);
            m_copy = new RenderTexture(Width, Height, 0, RenderTextureFormat.ARGB32);
        }

        [TearDown]
        public void TearDown()
        {
            m_texture?.Release();
            Native.xgu_view_destroy(m_view);
            if (m_copy != null)
            {
                m_copy.Release();
                Object.Destroy(m_copy);
            }
        }

        [UnityTest]
        public IEnumerator ChangedPlaces_ReachTheTexture()
        {
            var html = new StringBuilder("<style>body{margin:0;width:" + Width + "px;height:" + Height + "px}" +
                                         "i{position:absolute;width:40px;height:40px;background:#f00}</style>");
            for (int i = 0; i < m_cells.Length; i++)
            {
                html.Append($"<i id=c{i} style='left:{i % Columns * Cell}px;top:{i / Columns * Cell}px'></i>");
            }
            Assert.AreEqual(Native.Status.Ok, Native.xgu_view_load_html(m_view, html.ToString(), ""));
            yield return UntilShown("the first frame");
            Assert.AreEqual(0, m_texture.PartialUploads, "nothing was there to be changed");

            var random = new System.Random(18);
            // The number of cells: one place, more places than are kept apart, a row that is
            // wider than the small texture, and so much that all is sent.
            foreach (var count in new[] { 1, 2, 7, 1, 20, -1, 3, 300, 1, 5, -1, 2 })
            {
                var script = new StringBuilder();
                var row = random.Next(Rows);
                for (int n = 0; n < (count < 0 ? Columns : count); n++)
                {
                    var cell = count < 0 ? row * Columns + n : random.Next(m_cells.Length);
                    m_cells[cell] = (m_cells[cell] + 1 + random.Next(3)) % 4;
                    script.Append($"document.getElementById('c{cell}').style.background='{s_names[m_cells[cell]]}';");
                }
                var before = m_texture.PartialUploads;
                Native.xgu_view_execute_js(m_view, script.ToString(), "test");
                yield return UntilShown($"{count} cells");
                if (count == 1 || count == -1)
                {
                    Assert.Greater(m_texture.PartialUploads, before, "one place goes on its own");
                }
            }
        }

        // Asks for the pixels until they are right; what is wrong in the end is the message.
        IEnumerator UntilShown(string what)
        {
            var until = Time.realtimeSinceStartup + 10f;
            string wrong;
            do
            {
                yield return null; // the manager ticks the runtime
                m_texture.Update();
                wrong = "no texture";
                if (m_texture.Texture == null)
                {
                    continue;
                }
                wrong = Wrong(((Texture2D)m_texture.Texture).GetPixels32(), "in main memory");
                if (wrong != null)
                {
                    continue;
                }
                Graphics.Blit(m_texture.Texture, m_copy);
                var request = AsyncGPUReadback.Request(m_copy, 0, TextureFormat.RGBA32);
                request.WaitForCompletion();
                Assert.IsFalse(request.hasError, "AsyncGPUReadback failed");
                wrong = Wrong(request.GetData<Color32>().ToArray(), "on the GPU");
            } while (wrong != null && Time.realtimeSinceStartup < until);
            Assert.IsNull(wrong, what);
        }

        // The corners of every cell and its middle.
        string Wrong(Color32[] pixels, string where)
        {
            for (int i = 0; i < m_cells.Length; i++)
            {
                var left = i % Columns * Cell;
                var top = i / Columns * Cell;
                foreach (var (x, y) in new[] { (0, 0), (Cell - 1, 0), (0, Cell - 1), (Cell - 1, Cell - 1), (20, 20) })
                {
                    var color = pixels[(Height - 1 - top - y) * Width + left + x];
                    if (!color.Equals(s_colors[m_cells[i]]))
                    {
                        return $"{where}: cell {i} has {color} instead of {s_colors[m_cells[i]]} at {x}, {y}";
                    }
                }
            }
            return null;
        }
    }
}
