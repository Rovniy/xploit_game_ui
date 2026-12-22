using System;
using System.Collections;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using NUnit.Framework;
using UnityEditor;
using UnityEngine;
using UnityEngine.TestTools;

namespace Xploit.GameUI.EditorTests
{
    /// <summary>
    /// What is left of one Play Mode session in the next one when domain reload is off.
    /// </summary>
    public class StaticStateTests
    {
        // The static fields that stay, and why they may.
        static readonly Dictionary<string, string> s_kept = new Dictionary<string, string>
        {
            { "HtmlView.s_awaitable", "a cache: what a type is does not change" },
            { "HtmlView.s_blank", "a texture that is not saved and does not go with a scene" },
            { "HtmlViewManager.EditorLog", "for windows of the editor, which stay open" },
            { "NativeLibrary.s_systemLibraries", "never changes" },
            { "Native.s_hasTextures", "the DLL stays loaded" },
            { "Native.s_noWarmUp", "the DLL stays loaded" },
            { "Native.s_noPendingGarbage", "the DLL stays loaded" },
            { "Native.s_noLoadStatus", "the DLL stays loaded" },
            { "Native.s_noJsAvailable", "the DLL stays loaded" },
            { "Native.s_noTextInputFocused", "the DLL stays loaded" },
            { "Native.s_noHitTest", "the DLL stays loaded" },
            { "Native.s_noNavigate", "the DLL stays loaded" },
            { "Native.s_noPixelsDamage", "the DLL stays loaded" },
            { "PartialUpload.s_sizes", "never changes" },
            { "PageTextures.s_stagingId", "the id of a shader property" },
            { "PageTextures.s_mainTexId", "the id of a shader property" },
            { "PageTextures.s_alphaId", "the id of a shader property" },
            { "Utf8Text.s_buffer", "a buffer, written before it is read" },
            { "Utf8Text.s_names", "a cache of strings" },
            { "WebArguments.Empty", "never changes" },
            { "WebArguments.None", "never changes" },
            { "WebDevTools.s_pending", "emptied when the views are destroyed" },
            { "WebDevTools.s_nextRequestId", "an answer from an earlier session must not match a new request" },
            { "WebDevTools.AutoStart", "a setting of the editor" },
            { "WebDevTools.AutoStartPort", "a setting of the editor" },
            { "WebInput.s_source", "reads the devices and knows no game" },
            { "InputSystemSource.s_keys", "never changes" },
            { "WebJsonWriter.t_free", "a buffer, written before it is read" },
            { "WebKey.All", "never changes" },
            { "WebValue.EmptyItems", "never changes" },
            { "WebValue.EmptyMembers", "never changes" },
            { "WebValue.Null", "never changes" },
            { "WebValue.True", "never changes" },
            { "WebValue.False", "never changes" },
        };

        static string NameOf(FieldInfo field)
        {
            var name = field.Name;
            if (name.StartsWith("<")) // <EnableDebug>k__BackingField
            {
                name = name.Substring(1, name.IndexOf('>') - 1);
            }
            return field.DeclaringType.Name + "." + name;
        }

        static List<FieldInfo> StaticFields()
        {
            const BindingFlags flags = BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly;
            return typeof(HtmlView).Assembly.GetTypes()
                .Where(type => !type.IsEnum && !type.ContainsGenericParameters && !type.Name.StartsWith("<") &&
                               !type.IsDefined(typeof(CompilerGeneratedAttribute)))
                .SelectMany(type => type.GetFields(flags))
                .Where(field => !field.IsLiteral && !field.Name.StartsWith("<>"))
                .ToList();
        }

        static void Nothing()
        {
        }

        // Something that is not what the field starts with.
        static void Disturb(FieldInfo field)
        {
            var value = field.GetValue(null);
            switch (value)
            {
                case bool flag:
                    field.SetValue(null, !flag);
                    return;
                case int number:
                    field.SetValue(null, number + 100);
                    return;
                case WebState state:
                    using (var json = WebJsonWriter.Rent())
                    {
                        json.WriteValue(1);
                        state.Set("left over", json);
                    }
                    return;
                case HashSet<Type> types:
                    types.Add(typeof(StaticStateTests));
                    return;
                case IList list when !(value is Array):
                    var element = list.GetType().GetGenericArguments()[0];
                    list.Add(element.IsValueType ? Activator.CreateInstance(element) : null);
                    return;
            }
            if (field.FieldType == typeof(string))
            {
                field.SetValue(null, "left over");
            }
            else if (typeof(Delegate).IsAssignableFrom(field.FieldType))
            {
                var parameters = field.FieldType.GetMethod("Invoke").GetParameters()
                    .Select(parameter => System.Linq.Expressions.Expression.Parameter(parameter.ParameterType)).ToArray();
                Action nothing = Nothing;
                field.SetValue(null, System.Linq.Expressions.Expression.Lambda(field.FieldType,
                    System.Linq.Expressions.Expression.Invoke(System.Linq.Expressions.Expression.Constant(nothing)),
                    parameters).Compile());
            }
            else if (field.FieldType == typeof(bool?))
            {
                field.SetValue(null, true);
            }
            else if (!typeof(UnityEngine.Object).IsAssignableFrom(field.FieldType)) // destroyed with the session
            {
                Assert.Fail($"{NameOf(field)}: the test does not know how to change a {field.FieldType}");
            }
        }

        static string Describe(FieldInfo field)
        {
            switch (field.GetValue(null))
            {
                case null: return "null";
                case WebState state: return state.Keys.Count() + " values";
                case HashSet<Type> types: return types.Count + " types";
                case IList list: return list.Count + " items";
                case Delegate _: return "a handler";
                case var value: return value.ToString();
            }
        }

        [Test]
        public void EveryStaticFieldIsResetOrKnownToStay()
        {
            var fields = StaticFields().Where(field => !s_kept.ContainsKey(NameOf(field))).ToList();
            Assert.Greater(fields.Count, 10, "the fields were found");
            StaticState.Reset();
            var expected = fields.Select(Describe).ToList();
            foreach (var field in fields)
            {
                Disturb(field);
            }
            StaticState.Reset();
            for (int i = 0; i < fields.Count; i++)
            {
                Assert.AreEqual(expected[i], Describe(fields[i]),
                    $"{NameOf(fields[i])} stays when Play Mode starts again without a domain reload. Reset it in " +
                    "StaticState, or add it to s_kept with the reason");
            }
        }

        // ---- two sessions in one domain ------------------------------------

        static EnterPlayModeOptions s_options;
        static bool s_optionsEnabled;
        static int s_calls;

        static void StartWithoutDomainReload()
        {
            s_optionsEnabled = EditorSettings.enterPlayModeOptionsEnabled;
            s_options = EditorSettings.enterPlayModeOptions;
            EditorSettings.enterPlayModeOptionsEnabled = true;
            EditorSettings.enterPlayModeOptions = EnterPlayModeOptions.DisableDomainReload;
        }

        static void RestoreOptions()
        {
            EditorSettings.enterPlayModeOptions = s_options;
            EditorSettings.enterPlayModeOptionsEnabled = s_optionsEnabled;
        }

        static void SubscribeAndPrint()
        {
            HtmlViewManager.Log += message => s_calls += message.Text.Contains("hello") ? 1 : 0;
            var view = new GameObject("statics").AddComponent<HtmlView>();
            view.SizeFromRectTransform = false;
            view.LoadHtml("<script>console.log('hello')</script>");
        }

        [UnityTest]
        public IEnumerator AHandlerOfOneSessionHearsNothingOfTheNext()
        {
            StartWithoutDomainReload();
            for (int session = 1; session <= 2; session++)
            {
                s_calls = 0;
                yield return new EnterPlayMode(expectDomainReload: false);
                HtmlViewManager.SuppressConsoleOutput = true;
                SubscribeAndPrint();
                var until = Time.realtimeSinceStartup + 10f;
                while (s_calls == 0 && Time.realtimeSinceStartup < until)
                {
                    yield return null;
                }
                yield return new ExitPlayMode();
                if (s_calls != 1)
                {
                    RestoreOptions();
                }
                Assert.AreEqual(1, s_calls, $"handlers called in session {session}");
            }
            RestoreOptions();
        }
    }
}
