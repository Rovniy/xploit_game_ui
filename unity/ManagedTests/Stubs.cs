using System;
using System.Collections;
using System.Collections.Generic;
using System.Text.Json;
using System.Text.Json.Serialization.Metadata;
using System.Text.RegularExpressions;
using UnityEngine;

// What the sources and the tests of the package take from UnityEngine and NUnit, as
// far as they need it.

namespace UnityEngine
{
    public enum LogType
    {
        Error,
        Assert,
        Warning,
        Log,
        Exception,
    }

    public static class Debug
    {
        public static void Log(object message) => TestTools.LogAssert.Report(LogType.Log, message);
        public static void LogWarning(object message) => TestTools.LogAssert.Report(LogType.Warning, message);
        public static void LogError(object message) => TestTools.LogAssert.Report(LogType.Error, message);
    }

    /// <summary>Public fields of [Serializable] types, as in Unity; no properties, and {} for any other type.</summary>
    public static class JsonUtility
    {
        static readonly JsonSerializerOptions s_options = new JsonSerializerOptions
        {
            IncludeFields = true,
            TypeInfoResolver = new DefaultJsonTypeInfoResolver { Modifiers = { DropProperties } },
        };

        static void DropProperties(JsonTypeInfo type)
        {
            for (int i = type.Properties.Count - 1; i >= 0; i--)
            {
                if (type.Properties[i].AttributeProvider is System.Reflection.PropertyInfo)
                {
                    type.Properties.RemoveAt(i);
                }
            }
        }

        public static string ToJson(object value) =>
            value.GetType().IsSerializable ? JsonSerializer.Serialize(value, value.GetType(), s_options) : "{}";

        public static object FromJson(string json, Type type) => JsonSerializer.Deserialize(json, type, s_options);
    }
}

namespace UnityEngine.TestTools
{
    /// <summary>As in Unity: an error nobody expected fails the test, a warning does not.</summary>
    public static class LogAssert
    {
        static readonly List<(LogType Type, Regex Message)> s_expected = new List<(LogType, Regex)>();
        static readonly List<string> s_unexpected = new List<string>();
        static readonly List<string> s_unexpectedWarnings = new List<string>();

        public static void Expect(LogType type, Regex message) => s_expected.Add((type, message));

        public static void Expect(LogType type, string message) =>
            Expect(type, new Regex("^" + Regex.Escape(message) + "$"));

        internal static void Reset()
        {
            s_expected.Clear();
            s_unexpected.Clear();
            s_unexpectedWarnings.Clear();
        }

        internal static void Report(LogType type, object message)
        {
            var text = message.ToString();
            for (int i = 0; i < s_expected.Count; i++)
            {
                if (s_expected[i].Type == type && s_expected[i].Message.IsMatch(text))
                {
                    s_expected.RemoveAt(i);
                    return;
                }
            }
            if (type == LogType.Error)
            {
                s_unexpected.Add(text);
            }
            else
            {
                s_unexpectedWarnings.Add(text);
            }
        }

        public static void NoUnexpectedReceived() =>
            NUnit.Framework.Assert.IsTrue(s_unexpectedWarnings.Count == 0, string.Join("\n", s_unexpectedWarnings));

        internal static void NoneMissing()
        {
            NUnit.Framework.Assert.IsTrue(s_unexpected.Count == 0, "unexpected error: " + string.Join("\n", s_unexpected));
            NUnit.Framework.Assert.IsTrue(s_expected.Count == 0,
                "expected in the log: " + string.Join("\n", s_expected.ConvertAll(e => e.Message.ToString())));
        }
    }
}

namespace NUnit.Framework
{
    [AttributeUsage(AttributeTargets.Method)]
    public sealed class TestAttribute : Attribute
    {
    }

    [AttributeUsage(AttributeTargets.Method)]
    public sealed class SetUpAttribute : Attribute
    {
    }

    [AttributeUsage(AttributeTargets.Method)]
    public sealed class TearDownAttribute : Attribute
    {
    }

    public sealed class AssertionException : Exception
    {
        public AssertionException(string message) : base(message)
        {
        }
    }

    public static class Assert
    {
        public static void Fail(string message) => throw new AssertionException(message);

        public static void IsTrue(bool condition, string message = null)
        {
            if (!condition)
            {
                Fail(message ?? "expected true");
            }
        }

        public static void IsFalse(bool condition, string message = null) => IsTrue(!condition, message ?? "expected false");
        public static void IsNull(object value, string message = null) => IsTrue(value == null, message ?? "expected null");
        public static void IsNotNull(object value, string message = null) => IsTrue(value != null, message ?? "is null");

        public static void AreEqual(object expected, object actual, string message = null) =>
            IsTrue(Same(expected, actual), $"{message}\n  expected: {expected ?? "null"}\n  but was:  {actual ?? "null"}");

        public static void AreEqual(double expected, double actual, double delta, string message = null) =>
            IsTrue(Math.Abs(expected - actual) <= delta, $"{message}\n  expected: {expected}\n  but was:  {actual}");

        // Numbers of different types are equal when they are the same number.
        internal static bool Same(object expected, object actual)
        {
            if (Equals(expected, actual))
            {
                return true;
            }
            return expected is IConvertible && actual is IConvertible && !(expected is string) && !(actual is string) &&
                   !(expected is Enum) && !(actual is Enum) && Convert.ToDecimal(expected) == Convert.ToDecimal(actual);
        }
    }

    public static class CollectionAssert
    {
        public static void AreEqual(IEnumerable expected, IEnumerable actual, string message = null)
        {
            var left = expected.GetEnumerator();
            var right = actual.GetEnumerator();
            for (int i = 0;; i++)
            {
                var more = left.MoveNext();
                Assert.IsTrue(more == right.MoveNext(), $"{message}\n  not as many elements");
                if (!more)
                {
                    return;
                }
                Assert.IsTrue(Assert.Same(left.Current, right.Current),
                    $"{message}\n  at {i} expected: {left.Current}\n  but was: {right.Current}");
            }
        }
    }
}
