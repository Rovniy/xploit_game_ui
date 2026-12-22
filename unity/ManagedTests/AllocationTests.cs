using System;
using System.Collections.Generic;
using NUnit.Framework;

namespace Xploit.GameUI.ManagedTests
{
    /// <summary>
    /// What a game sets in every frame costs no garbage. The PlayMode tests check the
    /// same in the runtime of Unity, for the whole way to the native side.
    /// </summary>
    public class AllocationTests
    {
        enum Difficulty
        {
            Easy,
            Hard,
        }

        static long Measure(Action action)
        {
            for (int i = 0; i < 50; i++)
            {
                action(); // the buffers grow, the code is compiled
            }
            var before = GC.GetAllocatedBytesForCurrentThread();
            for (int i = 0; i < 1000; i++)
            {
                action();
            }
            return (GC.GetAllocatedBytesForCurrentThread() - before) / 1000;
        }

        static readonly WebState s_state = new WebState();

        static void Set<T>(string key, T value)
        {
            using var writer = WebJsonWriter.Rent();
            writer.WriteValue(value);
            s_state.Set(key, writer);
        }

        static void CostsNothing(string what, Action action) => Assert.AreEqual(0L, Measure(action), what);

        [Test]
        public void SettingTheSameValueAgain()
        {
            CostsNothing("int", () => Set("a", 120));
            CostsNothing("float", () => Set("b", 120.37f));
            CostsNothing("double", () => Set("c", 1.0 / 3));
            CostsNothing("decimal", () => Set("d", 12.5m));
            CostsNothing("bool", () => Set("e", true));
            CostsNothing("string", () => Set("f", "a name with \"quotes\" and \u0416"));
            CostsNothing("enum", () => Set("g", Difficulty.Hard));
            CostsNothing("char", () => Set("h", 'x'));
            var bag = new List<object>();
            for (int i = 0; i < 50; i++)
            {
                bag.Add(new Dictionary<string, object> { { "id", i }, { "name", "Item " + i }, { "worn", i * 0.1f } });
            }
            CostsNothing("50 dictionaries", () => Set("bag", bag));
            var slots = new[] { 1, 2, 3 };
            CostsNothing("int[]", () => Set("slots", slots));
            var names = new[] { "one", "two" };
            CostsNothing("string[]", () => Set("names", names));
        }

        [Test]
        public void ACounterThatChanges()
        {
            var ticks = 1000;
            CostsNothing("int", () => Set("ticks", ticks++));
        }

        [Test]
        public void AMessageOfThePageCostsWhatItCarries()
        {
            // The list, the object with its members, their names and the values.
            var bytes = Measure(() => WebArguments.FromJson("[{\"x\":12.5,\"y\":7}]".AsSpan()));
            Console.WriteLine($"       emit('move', {{x, y}}): {bytes} bytes");
            Assert.IsTrue(bytes < 600, $"{bytes} bytes");
        }
    }
}
