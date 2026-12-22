using System.Collections;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;

namespace Xploit.GameUI.Tests
{
    public class WarmUpTests
    {
        [UnityTest]
        public IEnumerator TheWarmUpEndsAndItsProgressOnlyGrows()
        {
            HtmlViewManager.WarmUp();
            Assert.IsNotNull(HtmlViewManager.Current, "it needs no view");
            var progress = HtmlViewManager.WarmUpProgress;
            var frames = 0;
            var until = Time.realtimeSinceStartup + 60f;
            while (!HtmlViewManager.IsWarmedUp && Time.realtimeSinceStartup < until)
            {
                yield return null;
                frames++;
                Assert.GreaterOrEqual(HtmlViewManager.WarmUpProgress, progress);
                progress = HtmlViewManager.WarmUpProgress;
            }
            Debug.Log($"warm-up on {HtmlViewManager.Provider}: {frames} frames");
            Assert.IsTrue(HtmlViewManager.IsWarmedUp);
            Assert.AreEqual(1f, HtmlViewManager.WarmUpProgress);

            HtmlViewManager.WarmUp(); // again: nothing to do
            yield return null;
            Assert.IsTrue(HtmlViewManager.IsWarmedUp);
        }
    }
}
