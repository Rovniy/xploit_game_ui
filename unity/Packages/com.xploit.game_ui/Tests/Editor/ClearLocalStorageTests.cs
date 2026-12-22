using System.IO;
using System.Text.RegularExpressions;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;

namespace Xploit.GameUI.EditorTests
{
    /// <summary>ClearLocalStorage outside Play Mode, where no runtime would empty the file later.</summary>
    public class ClearLocalStorageTests
    {
        string m_file;

        [SetUp]
        public void SetUp()
        {
            m_file = Path.Combine(Application.temporaryCachePath, "xgu-clear-local-storage.bin");
            File.WriteAllText(m_file, "what the player chose");
            HtmlViewManager.LocalStorageFile = m_file;
        }

        [TearDown]
        public void TearDown()
        {
            HtmlViewManager.LocalStorageFile = HtmlViewManager.DefaultLocalStorageFile;
            File.Delete(m_file);
        }

        [Test]
        public void AFileThatIsInUseStaysAndAWarningSaysSo()
        {
            using (new FileStream(m_file, FileMode.Open, FileAccess.Read, FileShare.None)) // a virus scanner
            {
                LogAssert.Expect(LogType.Warning, new Regex("localStorage is not cleared.*xgu-clear-local-storage"));
                HtmlViewManager.ClearLocalStorage();
            }
            Assert.IsTrue(File.Exists(m_file));

            HtmlViewManager.ClearLocalStorage();
            Assert.IsFalse(File.Exists(m_file));
            LogAssert.NoUnexpectedReceived();
        }

        [Test]
        public void AFileThatIsWriteProtectedIsNoExceptionEither()
        {
            File.SetAttributes(m_file, FileAttributes.ReadOnly);
            try
            {
                LogAssert.Expect(LogType.Warning, new Regex("localStorage is not cleared"));
                HtmlViewManager.ClearLocalStorage();
                Assert.IsTrue(File.Exists(m_file));
            }
            finally
            {
                File.SetAttributes(m_file, FileAttributes.Normal);
            }
        }
    }
}
