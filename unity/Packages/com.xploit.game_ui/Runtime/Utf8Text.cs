using System;
using System.Text;

namespace Xploit.GameUI
{
    /// <summary>
    /// Reads the texts of the runtime, which end with a zero, into a buffer that is used
    /// again, for those that need not become a string. Main thread only.
    /// </summary>
    internal static class Utf8Text
    {
        // The memory of one huge message is not kept for the rest of the game.
        const int LargestKept = 1024 * 1024;

        static char[] s_buffer = new char[1024];

        /// <summary>The characters of the text, valid until the next call.</summary>
        public static unsafe ReadOnlySpan<char> Decode(IntPtr text)
        {
            if (text == IntPtr.Zero)
            {
                return default;
            }
            var bytes = (byte*)text;
            var length = 0;
            while (bytes[length] != 0)
            {
                length++;
            }
            if (length == 0)
            {
                return default;
            }
            // There are never more characters than bytes.
            var buffer = s_buffer;
            if (buffer.Length < length)
            {
                buffer = new char[Math.Max(length, buffer.Length * 2)];
                if (buffer.Length <= LargestKept)
                {
                    s_buffer = buffer;
                }
            }
            fixed (char* characters = buffer)
            {
                return new ReadOnlySpan<char>(buffer, 0, Encoding.UTF8.GetChars(bytes, length, characters, buffer.Length));
            }
        }

        // The names of events and functions are few, and the same ones come again.
        static readonly string[] s_names = new string[64];

        /// <summary>The text as a string: the one from last time, if it came before.</summary>
        public static string Name(IntPtr text)
        {
            var name = Decode(text);
            var hash = 17u;
            foreach (var character in name)
            {
                hash = hash * 31 + character;
            }
            ref var known = ref s_names[hash % (uint)s_names.Length];
            if (known == null || !name.SequenceEqual(known.AsSpan()))
            {
                known = name.ToString();
            }
            return known;
        }
    }
}
