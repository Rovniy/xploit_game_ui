using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Text;
using NUnit.Framework;

namespace Xploit.GameUI.Tests
{
    /// <summary>The buffer the bridge writes JSON into, and what SetState keeps of it.</summary>
    public class JsonWriterTests
    {
        enum Difficulty
        {
            Easy,
            Hard,
        }

        static string Write<T>(T value)
        {
            using var writer = WebJsonWriter.Rent();
            writer.WriteValue(value);
            return writer.ToString();
        }

        static void WritesTheSameBothWays<T>(string expected, T value)
        {
            Assert.AreEqual(expected, Write(value), typeof(T).Name);
            Assert.AreEqual(expected, WebJson.Serialize(value), typeof(T).Name + " as an object");
        }

        [Test]
        public void ANumberIsTheSameWithAndWithoutAnObjectAroundIt()
        {
            WritesTheSameBothWays("true", true);
            WritesTheSameBothWays("-128", sbyte.MinValue);
            WritesTheSameBothWays("255", byte.MaxValue);
            WritesTheSameBothWays("-32768", short.MinValue);
            WritesTheSameBothWays("65535", ushort.MaxValue);
            WritesTheSameBothWays("-2147483648", int.MinValue);
            WritesTheSameBothWays("0", 0);
            WritesTheSameBothWays("4294967295", uint.MaxValue);
            WritesTheSameBothWays("-9007199254740991", -9007199254740991L);
            WritesTheSameBothWays("9007199254740991", 9007199254740991UL);
            WritesTheSameBothWays("0.1", 0.1f);
            WritesTheSameBothWays("-1234567", -1234567f);
            WritesTheSameBothWays("1000000000000000", 1e15);
            WritesTheSameBothWays("null", double.NaN);
            WritesTheSameBothWays("1.50", 1.50m);
            WritesTheSameBothWays("\"\\n\"", '\n');
            WritesTheSameBothWays("\"Hard\"", Difficulty.Hard);
            WritesTheSameBothWays("7", (int?)7);
            WritesTheSameBothWays("null", (int?)null);
            WritesTheSameBothWays("null", (string)null);
        }

        [Test]
        public void ANumberKeepsAllOfItsDigits()
        {
            var random = new Random(3);
            var bytes = new byte[8];
            for (int i = 0; i < 20000; i++)
            {
                random.NextBytes(bytes);
                var single = BitConverter.ToSingle(bytes, 0);
                if (!float.IsNaN(single) && !float.IsInfinity(single))
                {
                    var read = float.Parse(Write(single), NumberStyles.Float, CultureInfo.InvariantCulture);
                    Assert.IsTrue(read == single, "a float became " + Write(single));
                }
                var number = BitConverter.ToDouble(bytes, 0);
                if (!double.IsNaN(number) && !double.IsInfinity(number))
                {
                    Assert.IsTrue(WebJson.Parse(Write(number)).AsNumber == number, "a double became " + Write(number));
                }
            }
        }

        [Test]
        public void EveryKindOfSequenceIsWritten()
        {
            Assert.AreEqual("[1,2]", Write(new List<int> { 1, 2 }));
            Assert.AreEqual("[0.5]", Write(new[] { 0.5f }));
            // To a cast these two are arrays of int as well.
            Assert.AreEqual("[4294967295]", Write(new[] { uint.MaxValue }));
            Assert.AreEqual("[\"Hard\"]", Write(new[] { Difficulty.Hard }));
            Assert.AreEqual("[1,2,3,4]", Write(new[,] { { 1, 2 }, { 3, 4 } }), "an array of two dimensions");
            Assert.AreEqual("[\"a\",null]", Write(new[] { "a", null }));
            Assert.AreEqual("[0,1,2]", Write(Count(3)));
            Assert.AreEqual("{\"a\":1}", Write(new Dictionary<string, int> { { "a", 1 } }));
            Assert.AreEqual("{\"a\":null}", Write(new Dictionary<string, string> { { "a", null } }));
            Assert.AreEqual("{\"1\":true}", Write(new Dictionary<int, bool> { { 1, true } }));
            Assert.AreEqual("[]", Write(new List<float>()));
        }

        static IEnumerable Count(int count)
        {
            for (int i = 0; i < count; i++)
            {
                yield return i;
            }
        }

        [Test]
        public void WhatIsWrittenMayWriteSomethingItself()
        {
            Assert.AreEqual("[\"[0]\",\"[0,1]\"]", Write(Nested()));
        }

        static IEnumerable Nested()
        {
            yield return Write(Count(1));
            yield return Write(Count(2));
        }

        [Test]
        public void AnErrorWhileWritingLeavesNothingBehind()
        {
            var failed = false;
            try
            {
                Write(new List<object> { new Dictionary<string, object> { { "a", Failing() } } });
            }
            catch (InvalidOperationException)
            {
                failed = true;
            }
            Assert.IsTrue(failed, "the error reaches the caller");
            Assert.AreEqual("[1]", Write(new[] { 1 }));
        }

        static IEnumerable Failing()
        {
            yield return 1;
            throw new InvalidOperationException();
        }

        [Test]
        public void HalfOfASurrogatePairTravelsAsAnEscape()
        {
            // It has no UTF-8, so the runtime would get something else, or nothing.
            Assert.AreEqual("\"a\\ud83cb\"", Write("a\ud83cb"));
            Assert.AreEqual("\"\\udfae\"", Write("\udfae"));
            Assert.AreEqual("\"\ud83c\udfae\"", Write("\ud83c\udfae"), "a whole pair stays");
            Assert.AreEqual("a\ud83cb", WebJson.Parse(Write("a\ud83cb")).AsString);
        }

        // ---- what SetState keeps -------------------------------------------

        static bool Set<T>(WebState state, string key, T value)
        {
            using var writer = WebJsonWriter.Rent();
            writer.WriteValue(value);
            return state.Set(key, writer);
        }

        static string TextOf(byte[] json) => Encoding.UTF8.GetString(json, 0, Array.IndexOf(json, (byte)0));

        [Test]
        public void TheStateTellsWhatIsNew()
        {
            var state = new WebState();
            Assert.IsTrue(Set(state, "gold", 120));
            Assert.IsFalse(Set(state, "gold", 120));
            Assert.IsFalse(Set(state, "gold", 120f), "the same JSON");
            Assert.IsTrue(Set(state, "gold", 12), "shorter, and the beginning of the old one");
            Assert.AreEqual("12", TextOf(state["gold"]));
            Assert.IsTrue(Set(state, "gold", 120), "longer again");
            Assert.IsTrue(Set(state, "Gold", 120), "another key");
            var name = new string('\u0416', 1000);
            Assert.IsTrue(Set(state, "gold", name));
            Assert.AreEqual("\"" + name + "\"", TextOf(state["gold"]));
            Assert.IsFalse(Set(state, "gold", name));
            Assert.IsTrue(state.Remove("gold"));
            Assert.IsNull(state["gold"]);
            Assert.IsTrue(Set(state, "gold", name), "gone, so it is new");
        }
    }
}
