using System;
using System.Collections.Generic;
using System.Text.RegularExpressions;
using NUnit.Framework;
using UnityEngine;
using UnityEngine.TestTools;

namespace Xploit.GameUI.Tests
{
    /// <summary>What C# values look like to the page, and what the page's values become in C#.</summary>
    public class ValueConversionTests
    {
        enum Difficulty
        {
            Easy,
            Normal,
            Hard,
        }

        [Serializable]
        struct Item
        {
            public int id;
            public string title;
        }

        // Unity serialises fields, not properties.
        class OnlyProperties
        {
            public int Lost { get; set; } = 1;
        }

        static WebValue Parse(string json) => WebJson.Parse(json);

        // ---- to the page ---------------------------------------------------

        [Test]
        public void AFloatKeepsItsDigits()
        {
            Assert.AreEqual("0.1", WebJson.Serialize(0.1f));
            Assert.AreEqual("3.3", WebJson.Serialize(3.3f));
            Assert.AreEqual("0.1", WebJson.Serialize(0.1));
            Assert.AreEqual("null", WebJson.Serialize(float.PositiveInfinity));
        }

        [Test]
        public void DatesAndGuidsCrossAsStrings()
        {
            var date = new DateTime(2026, 12, 19, 10, 30, 0, DateTimeKind.Utc);
            Assert.AreEqual("\"2026-12-19T10:30:00.0000000Z\"", WebJson.Serialize(date));
            var id = Guid.NewGuid();
            Assert.AreEqual("\"" + id + "\"", WebJson.Serialize(id));
        }

        [Test]
        public void ATypeThatLosesItsDataIsReported()
        {
            LogAssert.Expect(LogType.Warning, new Regex("OnlyProperties.*\\[Serializable\\]"));
            Assert.AreEqual("{}", WebJson.Serialize(new OnlyProperties()));
            Assert.AreEqual("{\"id\":1,\"title\":\"a\"}", WebJson.Serialize(new Item { id = 1, title = "a" }));
        }

        [Serializable]
        class OnlyPrivateFields
        {
            readonly int m_gold = 5;

            public int Twice() => m_gold * 2;
        }

        [Serializable]
        class NoData
        {
        }

        [Test]
        public void TheWarningSaysWhatIsWrongWithTheType()
        {
            LogAssert.Expect(LogType.Warning, new Regex("anonymous type new { gold, title } reaches the page as {}.*dictionary"));
            Assert.AreEqual("{}", WebJson.Serialize(new { gold = 5, title = "a" }));
            LogAssert.Expect(LogType.Warning, new Regex("OnlyPrivateFields is \\[Serializable\\] and still.*SerializeField"));
            Assert.AreEqual("{}", WebJson.Serialize(new OnlyPrivateFields()));
            // Once for a type, however often it is sent.
            Assert.AreEqual("{}", WebJson.Serialize(new { gold = 6, title = "b" }));
            Assert.AreEqual("{}", WebJson.Serialize(new NoData()));
            LogAssert.NoUnexpectedReceived();
        }

        // ---- from the page -------------------------------------------------

        [Test]
        public void ANumberBecomesTheNearestOneThatFits()
        {
            Assert.AreEqual(2, Parse("2.7").Get<int>(), "cut off, as a cast does");
            Assert.AreEqual(2, new List<WebValue>(WebArguments.FromJson("[2.7]"))[0].Get<int>());
            Assert.AreEqual(2, WebArguments.FromJson("[2.7]").GetInt(0));
            Assert.AreEqual(int.MaxValue, Parse("99999999999").Get<int>());
            Assert.AreEqual(0, Parse("-1").Get<byte>());
            Assert.AreEqual(2.5f, Parse("2.5").Get<float>());
            Assert.AreEqual(42, Parse("\"42\"").Get<int>());
        }

        [Test]
        public void NullablesKnowNull()
        {
            Assert.AreEqual(5, Parse("5").Get<int?>());
            Assert.IsNull(Parse("null").Get<int?>());
            Assert.IsTrue(Parse("null").TryGet<int?>(out _));
            Assert.IsFalse(Parse("null").TryGet<int>(out _));
        }

        [Test]
        public void EnumsAreReadByNameInAnyCase()
        {
            Assert.AreEqual(Difficulty.Hard, Parse("\"hard\"").Get<Difficulty>());
            Assert.AreEqual(Difficulty.Hard, Parse("2").Get<Difficulty>());
            Assert.IsFalse(Parse("\"impossible\"").TryGet<Difficulty>(out _), "no such name");
        }

        [Test]
        public void ArraysAndObjectsBecomeCollectionsAndTypes()
        {
            CollectionAssert.AreEqual(new[] { 1, 2, 3 }, Parse("[1,2,3]").Get<int[]>());
            CollectionAssert.AreEqual(new[] { "a", null }, Parse("[\"a\",null]").Get<List<string>>());
            var items = Parse("[{\"id\":1,\"title\":\"a\"},{\"id\":2,\"title\":\"b\"}]").GetObject<Item[]>();
            Assert.AreEqual(2, items.Length);
            Assert.AreEqual("b", items[1].title);
            Assert.AreEqual(7, Parse("{\"id\":7}").Get<Item>().id);
            Assert.IsFalse(Parse("[1,\"two\"]").TryGet<int[]>(out _));
        }

        [Test]
        public void WhatDoesNotFitIsTold()
        {
            Assert.IsFalse(Parse("\"many\"").TryGet<int>(out var number));
            Assert.AreEqual(0, number);
            var args = WebArguments.FromJson("[\"only one\"]");
            Assert.IsTrue(args.TryGet<string>(0, out _));
            Assert.IsFalse(args.TryGet<string>(1, out _), "left out");
        }

        [Test]
        public void AMemberThatIsNullIsThere()
        {
            var value = Parse("{\"target\":null}");
            Assert.IsTrue(value.Has("target"));
            Assert.IsFalse(value.Has("other"));
        }

        [Test]
        public void AnObjectThatContainsItselfEnds()
        {
            var node = new Dictionary<string, object> { ["name"] = "root" };
            var children = new List<object> { node, node };
            node["children"] = children;
            LogAssert.Expect(LogType.Warning, new Regex("reaches the page as null: it contains itself"));
            Assert.AreEqual("{\"name\":\"root\",\"children\":[null,null]}", WebJson.Serialize(node));

            var shared = new[] { 1 };
            Assert.AreEqual("[[1],[1]]", WebJson.Serialize(new[] { shared, shared }), "twice is not inside itself");
        }

        [Test]
        public void JsonNestedTooDeeplyIsRefused()
        {
            Assert.IsNotNull(Parse(new string('[', 500) + new string(']', 500)));
            Assert.IsNull(Parse(new string('[', 100000) + new string(']', 100000)));
        }

        [Test]
        public void LongIdsKeepTheirDigits()
        {
            Assert.AreEqual(76561198000000001L, Parse("\"76561198000000001\"").Get<long>());
            Assert.AreEqual(ulong.MaxValue, Parse("\"18446744073709551615\"").Get<ulong>());
            Assert.AreEqual(0.1234567890123456789m, Parse("\"0.1234567890123456789\"").Get<decimal>());
            Assert.AreEqual(2L, Parse("\"2.7\"").Get<long>(), "a fraction is still cut off");
            Assert.AreEqual("1000000000000000", Parse("1e15").Get<string>());
            Assert.AreEqual("-1000000000000000", WebJson.Serialize(-1e15));

            Assert.AreEqual("9007199254740991", WebJson.Serialize(9007199254740991L));
            LogAssert.Expect(LogType.Warning, new Regex("76561198000000001 has more digits"));
            Assert.AreEqual("76561198000000001", WebJson.Serialize(76561198000000001L));
            WebJson.Serialize(ulong.MaxValue); // reported once
        }

        [Test]
        public void ObjectsBecomeTypedDictionaries()
        {
            Assert.IsTrue(Parse("{\"gold\":5,\"wood\":7}").TryGet<Dictionary<string, int>>(out var stock));
            Assert.AreEqual(2, stock.Count);
            Assert.AreEqual(7, stock["wood"]);
            Assert.AreEqual(3, Parse("{\"a\":{\"id\":3}}").Get<Dictionary<string, Item>>()["a"].id);
            Assert.IsFalse(Parse("{\"gold\":\"many\"}").TryGet<Dictionary<string, int>>(out _));
            Assert.IsFalse(Parse("{\"1\":5}").TryGet<Dictionary<int, int>>(out _), "only string keys");
        }
    }
}
