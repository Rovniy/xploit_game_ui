using System;
using System.Collections;
using System.Collections.Generic;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;
using UnityEngine.TestTools.Constraints;
using UnityEngine.UI;
using Is = UnityEngine.TestTools.Constraints.Is;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// Send, On, SetState and the functions a page calls: what they cost the game, and
    /// what happens at the edges.
    /// </summary>
    public class BridgeTests
    {
        const int SettleFrames = 12;

        GameObject m_object;

        [TearDown]
        public void TearDown()
        {
            HtmlViewManager.RemoveState("gold");
            if (m_object != null)
            {
                UnityEngine.Object.Destroy(m_object);
            }
        }

        HtmlView CreateView()
        {
            m_object = new GameObject("HtmlView", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            m_object.SetActive(false);
            var view = m_object.AddComponent<HtmlView>();
            view.SizeFromRectTransform = false;
            view.Size = new Vector2Int(64, 64);
            m_object.SetActive(true);
            Assert.IsTrue(view.IsCreated, "native view was not created");
            return view;
        }

        static IEnumerator Settle() => TestFrames.Settle(SettleFrames);

        // ---- garbage -------------------------------------------------------

        static void CostsNothing(string what, Action action)
        {
            for (int i = 0; i < 3; i++)
            {
                action(); // the buffers grow, the code is compiled
            }
            Assert.That(() => action(), Is.Not.AllocatingGCMemory(), what);
        }

        [UnityTest]
        public IEnumerator SettingTheSameStateAgainCostsNoGarbage()
        {
            var view = CreateView();
            view.LoadHtml("<p>");
            yield return Settle();
            var bag = new List<object>();
            for (int i = 0; i < 20; i++)
            {
                bag.Add(new Dictionary<string, object> { { "id", i }, { "name", "Item " + i }, { "worn", i * 0.1f } });
            }
            CostsNothing("int", () => view.SetState("a", 120));
            CostsNothing("float", () => view.SetState("b", 120.37f));
            CostsNothing("double", () => view.SetState("c", 1.0 / 3));
            CostsNothing("bool", () => view.SetState("d", true));
            CostsNothing("string", () => view.SetState("e", "a name"));
            CostsNothing("enum", () => view.SetState("f", LogType.Warning));
            CostsNothing("20 dictionaries", () => view.SetState("g", bag));
            CostsNothing("every view", () => HtmlViewManager.SetState("gold", 120));
        }

        [UnityTest]
        public IEnumerator ANumberThatChangesCostsNoGarbageEither()
        {
            var view = CreateView();
            view.LoadHtml("<p>");
            yield return Settle();
            var ticks = 1000;
            CostsNothing("SetState", () => view.SetState("ticks", ticks++));
            CostsNothing("SetState, a fraction", () => view.SetState("time", ticks++ * 0.37f));
            CostsNothing("Send", () => view.Send("ticks", ticks++));
            CostsNothing("Send with three arguments", () => view.Send("moved", ticks++, 0.5f, "north"));
        }

        [UnityTest]
        public IEnumerator AFrameInWhichNothingHappensCostsNoGarbage()
        {
            var view = CreateView();
            view.LoadHtml("<p>nothing moves here</p>");
            yield return Settle();
            Assert.That(() => HtmlViewManager.Current.Frame(), Is.Not.AllocatingGCMemory());
        }

        // ---- arguments -----------------------------------------------------

        [UnityTest]
        public IEnumerator SendTakesItsArgumentsAsBefore()
        {
            var view = CreateView();
            var seen = new List<string>();
            view.On("seen", e => seen.Add(e.Args.GetString(0)));
            view.LoadHtml("<script>Unity.on('x', (...args) => Unity.emit('seen', JSON.stringify(args)));</script>");
            yield return Settle();
            view.Send("x");
            view.Send("x", null);
            view.Send("x", 1);
            view.Send("x", "a", 2.5f);
            view.Send("x", 1, null, true);
            view.Send("x", 1, 2, 3, 4);
            view.Send("x", new object[] { 1, "b" }); // the whole list
            view.Send("x", new[] { "a", "b" }); // one argument
            view.Send("x", new List<int> { 1, 2 });
            view.Send("x", LogType.Warning);
            view.Send("x", (object)7);
            yield return Settle();

            CollectionAssert.AreEqual(new[]
            {
                "[]", "[]", "[1]", "[\"a\",2.5]", "[1,null,true]", "[1,2,3,4]", "[1,\"b\"]", "[[\"a\",\"b\"]]", "[[1,2]]",
                "[\"Warning\"]", "[7]",
            }, seen);
        }

        [UnityTest]
        public IEnumerator TextOfAnyLengthCrossesBothWays()
        {
            var view = CreateView();
            var seen = new List<string>();
            view.On("seen", e => seen.Add(e.Args.GetString(0)));
            view.LoadHtml("<script>Unity.on('x', text => Unity.emit('seen', text));</script>");
            yield return Settle();
            var texts = new[]
            {
                string.Empty, "Ж 🎮 \"quoted\" \\ \n", new string('я', 5000), new string('x', 1500000), "short again",
            };
            foreach (var text in texts)
            {
                view.Send("x", text);
            }
            yield return TestFrames.Until(() => seen.Count == texts.Length);

            Assert.AreEqual(texts.Length, seen.Count);
            for (int i = 0; i < texts.Length; i++)
            {
                Assert.IsTrue(texts[i] == seen[i], $"text {i} of {texts[i].Length} characters came back with {seen[i].Length}");
            }
        }

        [UnityTest]
        public IEnumerator AnAnswerThatCannotBeWrittenRejectsTheCall()
        {
            var view = CreateView();
            string answer = null;
            view.On("answer", e => answer = e.Args.GetString(0));
            view.RegisterFunction("list", _ => Failing());
            LogAssert.Expect(LogType.Exception, new Regex("InvalidOperationException"));
            view.LoadHtml("<script>Unity.call('list').then(() => Unity.emit('answer', 'resolved')," +
                          " e => Unity.emit('answer', e.name));</script>");
            yield return TestFrames.Until(() => answer != null);

            Assert.AreEqual("InvalidOperationException", answer, "the page is told instead of waiting for ever");
        }

        static IEnumerable Failing()
        {
            yield return 1;
            throw new InvalidOperationException("the list is gone");
        }

        // ---- handlers that take their time ---------------------------------

        // Calls each function in turn; "name:value" or "name!error" for each.
        const string CallPage =
            "<script>Unity.on('call', async names => { for (const name of names) {" +
            "  try { Unity.emit('answer', name + ':' + JSON.stringify(await Unity.call(name))); }" +
            "  catch (e) { Unity.emit('answer', name + '!' + e.name + ' ' + e.message); } } });</script>";

        static async Task<int> LoadTask(WebArguments args)
        {
            await Task.Yield();
            return 5;
        }

        [UnityTest]
        public IEnumerator ATaskFromRegisterFunctionIsAnErrorAndNotAnEmptyObject()
        {
            var view = CreateView();
            var answers = new List<string>();
            view.On("answer", e => answers.Add(e.Args.GetString(0)));
            // What the compiler lets through, since a Task is an object too.
            view.RegisterFunction("lambda", args => LoadTask(args));
            view.LoadHtml(CallPage);
            yield return Settle();
            LogAssert.Expect(LogType.Error, new Regex("Unity.call\\(\"lambda\"\\): .* returns a Task, .*RegisterFunctionAsync"));
            view.Send("call", new List<string> { "lambda" });
            yield return TestFrames.Until(() => answers.Count == 1);

            Assert.AreEqual(1, answers.Count);
            StringAssert.StartsWith("lambda!TypeError the handler returns a Task", answers[0]);
        }

        static Task<object> LoadObject(WebArguments args) => Task.FromResult<object>(7);

        [Test]
        public void AMethodThatReturnsATaskIsRefusedAtOnce()
        {
            var view = CreateView();
            LogAssert.Expect(LogType.Error, new Regex("RegisterFunction\\(\"method\"\\): .* returns a Task"));
            view.RegisterFunction("method", LoadObject);
        }
    }
}
