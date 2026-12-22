using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using NUnit.Framework;
using UnityEngine.TestTools;

namespace Xploit.GameUI.ManagedTests
{
    /// <summary>Runs every [Test] of this assembly; the exit code is the number of failures.</summary>
    static class Program
    {
        static int Main(string[] args)
        {
            var filter = args.Length > 0 ? args[0] : string.Empty;
            var passed = 0;
            var failed = 0;
            foreach (var type in typeof(Program).Assembly.GetTypes())
            {
                foreach (var test in type.GetMethods(BindingFlags.Public | BindingFlags.Instance))
                {
                    var name = type.Name + "." + test.Name;
                    if (test.GetCustomAttribute<TestAttribute>() == null ||
                        name.IndexOf(filter, StringComparison.OrdinalIgnoreCase) < 0)
                    {
                        continue;
                    }
                    var error = Run(type, test, out var milliseconds);
                    passed += error == null ? 1 : 0;
                    failed += error == null ? 0 : 1;
                    Console.WriteLine(error == null ? $"ok     {name} ({milliseconds} ms)" : $"FAILED {name}\n{error}");
                }
            }
            Console.WriteLine($"{passed} passed, {failed} failed");
            return passed == 0 ? 1 : failed; // nothing found is no success
        }

        static Exception Run(Type type, MethodInfo test, out long milliseconds)
        {
            var clock = Stopwatch.StartNew();
            LogAssert.Reset();
            try
            {
                var fixture = Activator.CreateInstance(type);
                Call<SetUpAttribute>(fixture);
                try
                {
                    test.Invoke(fixture, null);
                    LogAssert.NoneMissing();
                }
                finally
                {
                    Call<TearDownAttribute>(fixture);
                }
                return null;
            }
            catch (TargetInvocationException error)
            {
                return error.InnerException;
            }
            catch (Exception error)
            {
                return error;
            }
            finally
            {
                milliseconds = clock.ElapsedMilliseconds;
            }
        }

        static void Call<T>(object fixture) where T : Attribute
        {
            foreach (var method in fixture.GetType().GetMethods())
            {
                if (method.GetCustomAttribute<T>() != null)
                {
                    method.Invoke(fixture, null);
                }
            }
        }
    }
}
