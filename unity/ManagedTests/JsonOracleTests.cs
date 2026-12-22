using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;
using System.Text.Json;
using NUnit.Framework;

namespace Xploit.GameUI.ManagedTests
{
    /// <summary>
    /// WebJson against System.Text.Json, with random documents. The seed is fixed, so a
    /// failure comes again.
    /// </summary>
    public class JsonOracleTests
    {
        const int Documents = 200000;

        // ---- text → WebValue → text ----------------------------------------

        [Test]
        public void WhatIsParsedAndWrittenAgainMeansTheSame()
        {
            var random = new Random(7);
            for (int i = 0; i < Documents; i++)
            {
                var text = RandomText(random, 0);
                var value = WebJson.Parse(text);
                Assert.IsNotNull(value, "refused: " + text);
                AssertSame(text, value.ToJson());
            }
        }

        static string RandomText(Random random, int depth)
        {
            switch (random.Next(depth > 4 ? 5 : 7))
            {
                case 0: return "null";
                case 1: return random.Next(2) == 0 ? "true" : "false";
                case 2: return RandomDouble(random).ToString("R", CultureInfo.InvariantCulture);
                case 3: return random.Next(-100000, 100000).ToString(CultureInfo.InvariantCulture);
                case 4: return JsonSerializer.Serialize(RandomString(random));
                case 5: return "[" + string.Join(random.Next(2) == 0 ? "," : " , ", Many(random, depth, false)) + "]";
                default: return "{" + string.Join(random.Next(2) == 0 ? "," : "\n,", Many(random, depth, true)) + "}";
            }
        }

        static List<string> Many(Random random, int depth, bool named)
        {
            var parts = new List<string>();
            for (int i = random.Next(5); i > 0; i--)
            {
                parts.Add((named ? $"\"k{i}\": " : string.Empty) + RandomText(random, depth + 1));
            }
            return parts;
        }

        // ---- objects → text ------------------------------------------------

        [Test]
        public void WhatIsWrittenIsWhatTheOtherSerialiserWrites()
        {
            var random = new Random(11);
            for (int i = 0; i < Documents; i++)
            {
                var value = RandomObject(random, 0);
                AssertSame(JsonSerializer.Serialize(value), WebJson.Serialize(value));
            }
        }

        static object RandomObject(Random random, int depth)
        {
            switch (random.Next(depth > 4 ? 11 : 17))
            {
                case 0: return null;
                case 1: return random.Next(2) == 0;
                case 2: return RandomDouble(random);
                case 3: return (float)(random.NextDouble() * Math.Pow(10, random.Next(-30, 30)));
                case 4: return random.Next(int.MinValue, int.MaxValue);
                case 5: return RandomString(random);
                case 6: return (long)random.Next() * random.Next(-4000000, 4000000);
                case 7: return (byte)random.Next(256);
                case 8: return (decimal)random.NextDouble() * random.Next(1000);
                case 9: return (ulong)random.Next();
                case 10: return (short)random.Next(short.MinValue, short.MaxValue);
                case 11: return new[] { random.Next(), -1, 0 };
                case 12: return new List<float> { 0.1f, random.Next(), 1e-7f };
                case 13: return new[] { RandomString(random), null };
                case 14:
                {
                    var stock = new Dictionary<string, int>();
                    for (int i = random.Next(4); i > 0; i--)
                    {
                        stock[RandomString(random)] = random.Next();
                    }
                    return stock;
                }
                case 15:
                {
                    var list = new List<object>();
                    for (int i = random.Next(5); i > 0; i--)
                    {
                        list.Add(RandomObject(random, depth + 1));
                    }
                    return random.Next(2) == 0 ? (object)list : list.ToArray();
                }
                default:
                {
                    var map = new Dictionary<string, object>();
                    for (int i = random.Next(5); i > 0; i--)
                    {
                        map[RandomString(random) + i] = RandomObject(random, depth + 1);
                    }
                    return map;
                }
            }
        }

        // ---- helpers -------------------------------------------------------

        static double RandomDouble(Random random) =>
            random.NextDouble() * Math.Pow(10, random.Next(-12, 20)) * (random.Next(2) == 0 ? 1 : -1);

        static string RandomString(Random random)
        {
            var text = new StringBuilder();
            for (int i = random.Next(8); i > 0; i--)
            {
                switch (random.Next(8))
                {
                    case 0: text.Append((char)random.Next(1, 0x2fff)); break;
                    case 1: text.Append(char.ConvertFromUtf32(random.Next(0x1f300, 0x1f6ff))); break;
                    case 2: text.Append("\"\\/\b\f\n\r\t"[random.Next(8)]); break;
                    default: text.Append((char)random.Next(32, 127)); break;
                }
            }
            return text.ToString();
        }

        static void AssertSame(string expected, string actual)
        {
            try
            {
                using (var left = JsonDocument.Parse(expected))
                using (var right = JsonDocument.Parse(actual))
                {
                    if (Same(left.RootElement, right.RootElement))
                    {
                        return;
                    }
                }
            }
            catch (JsonException error)
            {
                Assert.Fail($"{actual}\n  is no JSON: {error.Message}");
            }
            Assert.Fail($"\n  expected: {expected}\n  but was:  {actual}");
        }

        static bool Same(JsonElement a, JsonElement b)
        {
            if (a.ValueKind != b.ValueKind)
            {
                return false;
            }
            switch (a.ValueKind)
            {
                case JsonValueKind.Number: return a.GetDouble().Equals(b.GetDouble()) || a.GetDouble() == b.GetDouble();
                case JsonValueKind.String: return a.GetString() == b.GetString();
                case JsonValueKind.Array:
                {
                    if (a.GetArrayLength() != b.GetArrayLength())
                    {
                        return false;
                    }
                    for (int i = 0; i < a.GetArrayLength(); i++)
                    {
                        if (!Same(a[i], b[i]))
                        {
                            return false;
                        }
                    }
                    return true;
                }
                case JsonValueKind.Object:
                {
                    var count = 0;
                    foreach (var member in a.EnumerateObject())
                    {
                        count++;
                        if (!b.TryGetProperty(member.Name, out var other) || !Same(member.Value, other))
                        {
                            return false;
                        }
                    }
                    foreach (var _ in b.EnumerateObject())
                    {
                        count--;
                    }
                    return count == 0;
                }
                default: return true;
            }
        }
    }
}
