using System.Text.RegularExpressions;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;

namespace Xploit.GameUI.Tests
{
    public class JitTests
    {
        [Test]
        public void TheJitIsDecidedBeforeTheFirstView()
        {
            Assert.IsNotNull(HtmlViewManager.Instance);
            Assert.IsTrue(HtmlViewManager.UseJit);
            LogAssert.Expect(LogType.Warning, new Regex("UseJit has no effect any more"));
            HtmlViewManager.UseJit = false;
            LogAssert.Expect(LogType.Warning, new Regex("UseJit has no effect any more"));
            HtmlViewManager.UseJit = true;
        }
    }
}
