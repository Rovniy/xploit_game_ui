using System;
using System.Collections;
using System.Collections.Generic;
using System.Threading.Tasks;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;
using UnityEngine.UI;

namespace Xploit.GameUI.Tests
{
    /// <summary>
    /// RegisterFunctionAsync with everything C# calls an async method. That each of the
    /// calls below compiles, and finds its overload, is half of the test.
    /// </summary>
    public class AsyncFunctionTests
    {
        GameObject m_object;

        [TearDown]
        public void TearDown()
        {
            if (m_object != null)
            {
                UnityEngine.Object.Destroy(m_object);
            }
        }

        static async Task<int> TaskOfInt(WebArguments args)
        {
            await Task.Yield();
            return args.GetInt(0) + 1;
        }

        static async Task<object> TaskOfObject(WebArguments args)
        {
            await Task.Yield();
            return "object";
        }

        static async Task PlainTask(WebArguments args)
        {
            await Task.Yield();
        }

        static async Awaitable<string> AwaitableOfString(WebArguments args)
        {
            await Awaitable.NextFrameAsync();
            return "next frame";
        }

        static async Awaitable PlainAwaitable(WebArguments args)
        {
            await Awaitable.NextFrameAsync();
        }

        static async Awaitable<int> EndsInTheBackground(WebArguments args)
        {
            await Awaitable.BackgroundThreadAsync();
            return 9;
        }

        static async Awaitable<int> Fails(WebArguments args)
        {
            await Awaitable.NextFrameAsync();
            throw new InvalidOperationException("no save");
        }

        [UnityTest]
        public IEnumerator EveryKindOfAsyncHandlerAnswers()
        {
            m_object = new GameObject("HtmlView", typeof(RectTransform), typeof(CanvasRenderer), typeof(RawImage));
            var view = m_object.AddComponent<HtmlView>();
            Assert.IsTrue(view.IsCreated, "native view was not created");
            var answers = new List<string>();
            view.On("answer", e => answers.Add(e.Args.GetString(0)));

            view.RegisterFunctionAsync("method", TaskOfInt);
            view.RegisterFunctionAsync("object", TaskOfObject);
            view.RegisterFunctionAsync("plain", PlainTask);
            view.RegisterFunctionAsync("forwards", args => TaskOfInt(args));
            view.RegisterFunctionAsync("asyncLambda", async args =>
            {
                await Task.Yield();
                return args.GetInt(0) * 2;
            });
            view.RegisterFunctionAsync("asyncExpression", async args => await TaskOfInt(args));
            view.RegisterFunctionAsync("asyncWithoutResult", async _ => { await Task.Yield(); });
            view.RegisterFunctionAsync("awaitable", AwaitableOfString);
            view.RegisterFunctionAsync("awaitableForwards", args => AwaitableOfString(args));
            view.RegisterFunctionAsync("awaitablePlain", PlainAwaitable);
            view.RegisterFunctionAsync("background", EndsInTheBackground);
            view.RegisterFunctionAsync("fails", Fails);
            LogAssert.Expect(LogType.Error, new System.Text.RegularExpressions.Regex("\"fails\".*no save"));

            view.LoadHtml(
                "<script>(async () => { for (const name of ['method', 'object', 'plain', 'forwards', 'asyncLambda'," +
                "  'asyncExpression', 'asyncWithoutResult', 'awaitable', 'awaitableForwards', 'awaitablePlain'," +
                "  'background', 'fails']) {" +
                "  try { Unity.emit('answer', name + ':' + JSON.stringify(await Unity.call(name, 20))); }" +
                "  catch (e) { Unity.emit('answer', name + '!' + e.name + ' ' + e.message); } } })();</script>");
            yield return TestFrames.Until(() => answers.Count == 12);

            CollectionAssert.AreEqual(new[]
            {
                "method:21", "object:\"object\"", "plain:null", "forwards:21", "asyncLambda:40", "asyncExpression:21",
                "asyncWithoutResult:null", "awaitable:\"next frame\"", "awaitableForwards:\"next frame\"",
                "awaitablePlain:null", "background:9", "fails!InvalidOperationException no save",
            }, answers);
        }
    }
}
