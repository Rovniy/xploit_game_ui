using System.Threading;
using NUnit.Framework;

namespace Xploit.GameUI.Tests
{
    public class TestFramesTests
    {
        [Test]
        public void AHitchDoesNotEndTheWait()
        {
            var wait = TestFrames.Settle(2);
            Assert.IsTrue(wait.MoveNext());
            Thread.Sleep(300); // one frame, longer than the whole wait
            Assert.IsTrue(wait.MoveNext());
            Assert.IsTrue(wait.MoveNext(), "the runtime thread has had one frame to answer");
        }
    }
}
