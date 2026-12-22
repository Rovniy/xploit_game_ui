using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using System.Text;
using UnityEngine;

namespace Xploit.GameUI
{
    /// <summary>
    /// Writes JSON into a buffer that is used again for the next value, so that what a
    /// game sets in every frame costs no garbage: numbers, bools, strings, enums, and
    /// lists and dictionaries of them. What goes through JsonUtility allocates there.
    /// </summary>
    internal sealed class WebJsonWriter : IDisposable
    {
        // One for each thread, because WebJson may be used on any.
        [ThreadStatic] static WebJsonWriter t_free;

        // The memory of one huge message is not kept for the rest of the game.
        const int LargestKept = 1024 * 1024;

        char[] m_text = new char[256];
        int m_length;
        byte[] m_utf8 = new byte[256];

        // The collections around the value that is being written.
        readonly List<object> m_path = new List<object>();

        /// <summary>An empty writer. Dispose of it when its text is not needed any more.</summary>
        public static WebJsonWriter Rent()
        {
            // Not there while it is in use: writing runs code of the game (an iterator,
            // OnBeforeSerialize), and that may send something itself.
            var writer = t_free ?? new WebJsonWriter();
            t_free = null;
            writer.m_length = 0;
            return writer;
        }

        public void Dispose()
        {
            m_path.Clear();
            if (m_text.Length <= LargestKept)
            {
                t_free = this;
            }
        }

        public override string ToString() => new string(m_text, 0, m_length);

        /// <summary>
        /// The text in UTF-8, with the zero at the end that C expects. It is valid until
        /// the writer is written to or disposed of. The array is longer than the text.
        /// </summary>
        public byte[] ToUtf8(out int length)
        {
            // A UTF-16 unit is at most three bytes.
            var most = m_length <= LargestKept / 16 ? m_length * 3 : Encoding.UTF8.GetByteCount(m_text, 0, m_length);
            if (m_utf8.Length <= most)
            {
                m_utf8 = new byte[Math.Max(most + 1, m_utf8.Length * 2)];
            }
            length = Encoding.UTF8.GetBytes(m_text, 0, m_length, m_utf8, 0);
            m_utf8[length] = 0;
            return m_utf8;
        }

        // ---- text ----------------------------------------------------------

        Span<char> Reserve(int count)
        {
            if (m_text.Length - m_length < count)
            {
                Array.Resize(ref m_text, Math.Max(m_length + count, m_text.Length * 2));
            }
            return new Span<char>(m_text, m_length, m_text.Length - m_length);
        }

        public void Append(char character)
        {
            if (m_length == m_text.Length)
            {
                Reserve(1);
            }
            m_text[m_length++] = character;
        }

        public void Append(ReadOnlySpan<char> text)
        {
            text.CopyTo(Reserve(text.Length));
            m_length += text.Length;
        }

        // ---- values --------------------------------------------------------

        /// <summary>
        /// Writes a value whose type is known where it is called, which saves putting a
        /// number into an object.
        /// </summary>
        public void WriteValue<T>(T value)
        {
            var write = Direct<T>.Write;
            if (write != null)
            {
                write(this, value);
            }
            else
            {
                WriteObject(value);
            }
        }

        /// <summary>How to write a T without making an object of it; null when there is no such way.</summary>
        static class Direct<T>
        {
            public static readonly Action<WebJsonWriter, T> Write = Find();

            static Action<WebJsonWriter, T> Find()
            {
                var known = FindDirect(typeof(T));
                if (known != null)
                {
                    return (Action<WebJsonWriter, T>)known;
                }
                return typeof(T).IsEnum ? (writer, value) => writer.WriteString(EnumNames<T>.Of(value)) : null;
            }
        }

        static Delegate FindDirect(Type type)
        {
            switch (Type.GetTypeCode(type))
            {
                case TypeCode.Boolean when type == typeof(bool):
                    return new Action<WebJsonWriter, bool>((writer, value) => writer.WriteBool(value));
                case TypeCode.Char when type == typeof(char):
                    return new Action<WebJsonWriter, char>((writer, value) => writer.WriteCharacter(value));
                case TypeCode.SByte when type == typeof(sbyte):
                    return new Action<WebJsonWriter, sbyte>((writer, value) => writer.WriteInteger(value));
                case TypeCode.Byte when type == typeof(byte):
                    return new Action<WebJsonWriter, byte>((writer, value) => writer.WriteInteger(value));
                case TypeCode.Int16 when type == typeof(short):
                    return new Action<WebJsonWriter, short>((writer, value) => writer.WriteInteger(value));
                case TypeCode.UInt16 when type == typeof(ushort):
                    return new Action<WebJsonWriter, ushort>((writer, value) => writer.WriteInteger(value));
                case TypeCode.Int32 when type == typeof(int):
                    return new Action<WebJsonWriter, int>((writer, value) => writer.WriteInteger(value));
                case TypeCode.UInt32 when type == typeof(uint):
                    return new Action<WebJsonWriter, uint>((writer, value) => writer.WriteInteger(value));
                case TypeCode.Int64 when type == typeof(long):
                    return new Action<WebJsonWriter, long>((writer, value) => writer.WriteInteger(value));
                case TypeCode.UInt64 when type == typeof(ulong):
                    return new Action<WebJsonWriter, ulong>((writer, value) => writer.WriteInteger(value));
                case TypeCode.Single when type == typeof(float):
                    return new Action<WebJsonWriter, float>((writer, value) => writer.WriteFloat(value));
                case TypeCode.Double when type == typeof(double):
                    return new Action<WebJsonWriter, double>((writer, value) => writer.WriteDouble(value));
                case TypeCode.Decimal when type == typeof(decimal):
                    return new Action<WebJsonWriter, decimal>((writer, value) => writer.WriteDecimal(value));
                default:
                    return null;
            }
        }

        /// <summary>The names of the values of an enum, which ToString makes anew every time.</summary>
        static class EnumNames<T>
        {
            const int Most = 256; // [Flags] may have any number of combinations

            [ThreadStatic] static Dictionary<T, string> t_names;

            public static string Of(T value)
            {
                t_names ??= new Dictionary<T, string>();
                if (!t_names.TryGetValue(value, out var name))
                {
                    name = value.ToString();
                    if (t_names.Count < Most)
                    {
                        t_names.Add(value, name);
                    }
                }
                return name;
            }
        }

        void WriteObject(object value)
        {
            switch (value)
            {
                case null: WriteNull(); return;
                case bool flag: WriteBool(flag); return;
                case string text: WriteString(text); return;
                case char character: WriteCharacter(character); return;
                // The name is what page code wants to compare against.
                case Enum enumeration: WriteString(enumeration.ToString()); return;
                case float number: WriteFloat(number); return;
                case double number: WriteDouble(number); return;
                case decimal number: WriteDecimal(number); return;
                case int number: WriteInteger(number); return;
                case sbyte number: WriteInteger(number); return;
                case byte number: WriteInteger(number); return;
                case short number: WriteInteger(number); return;
                case ushort number: WriteInteger(number); return;
                case uint number: WriteInteger(number); return;
                case long number: WriteInteger(number); return;
                case ulong number: WriteInteger(number); return;
                case DateTime date: WriteString(date.ToString("o", CultureInfo.InvariantCulture)); return;
                case DateTimeOffset date: WriteString(date.ToString("o", CultureInfo.InvariantCulture)); return;
                case Guid id: WriteString(id.ToString()); return;
                case WebValue web: web.WriteTo(this); return;
                case WebArguments arguments: arguments.WriteTo(this); return;
                case IDictionary dictionary: WriteDictionary(dictionary); return;
                case IEnumerable sequence: WriteSequence(sequence); return;
                default: WriteWithUnity(value); return;
            }
        }

        public void WriteNull() => Append("null");

        public void WriteBool(bool value) => Append(value ? "true" : "false");

        void WriteInteger(long number)
        {
            if ((number > MaxSafeInteger || number < -MaxSafeInteger) && !s_lostDigitsReported)
            {
                WarnAboutLostDigits(number);
            }
            if (number >= 0)
            {
                WriteDigits((ulong)number);
                return;
            }
            Append('-');
            WriteDigits((ulong)-(number + 1) + 1); // -long.MinValue does not fit into a long
        }

        void WriteInteger(ulong number)
        {
            if (number > MaxSafeInteger && !s_lostDigitsReported)
            {
                WarnAboutLostDigits(number);
            }
            WriteDigits(number);
        }

        void WriteDigits(ulong number)
        {
            var count = 1;
            for (var rest = number / 10; rest != 0; rest /= 10)
            {
                count++;
            }
            var digits = Reserve(count);
            for (int i = count - 1; i >= 0; i--)
            {
                digits[i] = (char)('0' + number % 10);
                number /= 10;
            }
            m_length += count;
        }

        // Formatted as a float: widened to double first, 0.1f would reach the page as
        // 0.10000000149011612.
        void WriteFloat(float number)
        {
            if (float.IsNaN(number) || float.IsInfinity(number))
            {
                WriteNull(); // JSON has neither
                return;
            }
            if (Math.Abs(number) < 1e7f && Math.Floor(number) == number)
            {
                WriteWhole((long)number);
                return;
            }
            number.TryFormat(Reserve(LongestNumber), out var written, "R", CultureInfo.InvariantCulture);
            m_length += written;
        }

        /// <summary>A double as JavaScript would write it, as far as JSON has a form for it.</summary>
        public void WriteDouble(double number)
        {
            if (double.IsNaN(number) || double.IsInfinity(number))
            {
                WriteNull();
                return;
            }
            // "R" turns 1e15 into "1E+15".
            if (Math.Abs(number) < 1e18 && Math.Floor(number) == number)
            {
                WriteWhole((long)number);
                return;
            }
            number.TryFormat(Reserve(LongestNumber), out var written, "R", CultureInfo.InvariantCulture);
            m_length += written;
        }

        void WriteWhole(long number)
        {
            if (number < 0)
            {
                Append('-');
                number = -number;
            }
            WriteDigits((ulong)number);
        }

        void WriteDecimal(decimal number)
        {
            number.TryFormat(Reserve(LongestNumber), out var written, default, CultureInfo.InvariantCulture);
            m_length += written;
        }

        // -1.7976931348623157E+308 has 24 characters, a decimal at most 31.
        const int LongestNumber = 40;

        void WriteCharacter(char character)
        {
            Span<char> text = stackalloc char[1];
            text[0] = character;
            WriteString(text);
        }

        public void WriteString(string text) => WriteString(text.AsSpan());

        void WriteString(ReadOnlySpan<char> text)
        {
            Append('"');
            var start = 0; // of what is not written yet and needs no escape
            for (int i = 0; i < text.Length; i++)
            {
                var c = text[i];
                if (c >= ' ' && c != '"' && c != '\\' && !char.IsSurrogate(c))
                {
                    continue;
                }
                if (char.IsHighSurrogate(c) && i + 1 < text.Length && char.IsLowSurrogate(text[i + 1]))
                {
                    i++;
                    continue;
                }
                Append(text.Slice(start, i - start));
                start = i + 1;
                WriteEscape(c);
            }
            Append(text.Slice(start));
            Append('"');
        }

        // Half of a surrogate pair has no UTF-8, so it travels as an escape, as
        // JSON.stringify writes it.
        void WriteEscape(char character)
        {
            Append('\\');
            switch (character)
            {
                case '"': Append('"'); return;
                case '\\': Append('\\'); return;
                case '\n': Append('n'); return;
                case '\r': Append('r'); return;
                case '\t': Append('t'); return;
                case '\b': Append('b'); return;
                case '\f': Append('f'); return;
            }
            Append('u');
            for (int shift = 12; shift >= 0; shift -= 4)
            {
                Append("0123456789abcdef"[(character >> shift) & 15]);
            }
        }

        // ---- collections ---------------------------------------------------

        const int MaxDepth = 32;

        static bool s_cutOffReported;

        // Steps into a collection unless that would never end.
        bool Enter(object collection)
        {
            var reason = m_path.Count >= MaxDepth ? $"it is nested more than {MaxDepth} levels deep" : null;
            foreach (var outer in m_path)
            {
                if (ReferenceEquals(outer, collection))
                {
                    reason = "it contains itself";
                    break;
                }
            }
            if (reason == null)
            {
                m_path.Add(collection);
                return true;
            }
            WriteNull();
            if (!s_cutOffReported)
            {
                s_cutOffReported = true;
                Debug.LogWarning($"[xploit_game_ui] {collection.GetType()} reaches the page as null: {reason}");
            }
            return false;
        }

        void Leave() => m_path.RemoveAt(m_path.Count - 1);

        void WriteSequence(IEnumerable sequence)
        {
            if (!Enter(sequence))
            {
                return;
            }
            Append('[');
            // An enumerator, and every number it gives, would be an object on the heap.
            // The arrays are asked for their type: to a cast a uint[] is an int[] too.
            if (sequence is List<int> integers)
            {
                WriteItems(integers);
            }
            else if (sequence is List<float> floats)
            {
                WriteItems(floats);
            }
            else if (sequence.GetType() == typeof(int[]))
            {
                WriteItems((int[])sequence);
            }
            else if (sequence.GetType() == typeof(float[]))
            {
                WriteItems((float[])sequence);
            }
            else if (sequence is IList list && !(sequence is Array array && (array.Rank != 1 || array.GetLowerBound(0) != 0)))
            {
                for (int i = 0; i < list.Count; i++)
                {
                    Separate(i);
                    WriteObject(list[i]);
                }
            }
            else
            {
                var index = 0;
                foreach (var item in sequence)
                {
                    Separate(index++);
                    WriteObject(item);
                }
            }
            Append(']');
            Leave();
        }

        void WriteItems<T>(List<T> items)
        {
            for (int i = 0; i < items.Count; i++)
            {
                Separate(i);
                WriteValue(items[i]);
            }
        }

        void WriteItems<T>(T[] items)
        {
            for (int i = 0; i < items.Length; i++)
            {
                Separate(i);
                WriteValue(items[i]);
            }
        }

        void WriteDictionary(IDictionary dictionary)
        {
            if (!Enter(dictionary))
            {
                return;
            }
            Append('{');
            switch (dictionary)
            {
                case Dictionary<string, object> members: WriteMembers(members); break;
                case Dictionary<string, string> members: WriteMembers(members); break;
                case Dictionary<string, int> members: WriteMembers(members); break;
                case Dictionary<string, float> members: WriteMembers(members); break;
                default:
                {
                    var index = 0;
                    foreach (DictionaryEntry entry in dictionary)
                    {
                        Separate(index++);
                        WriteString(Convert.ToString(entry.Key, CultureInfo.InvariantCulture));
                        Append(':');
                        WriteObject(entry.Value);
                    }
                    break;
                }
            }
            Append('}');
            Leave();
        }

        void WriteMembers<T>(Dictionary<string, T> members)
        {
            var index = 0;
            foreach (var member in members)
            {
                Separate(index++);
                WriteString(member.Key);
                Append(':');
                WriteValue(member.Value);
            }
        }

        public void Separate(int index)
        {
            if (index > 0)
            {
                Append(',');
            }
        }

        // ---- the rest ------------------------------------------------------

        // Unity serialises it as a leaf object. That covers [Serializable] types and the
        // built-in structs such as Vector3.
        void WriteWithUnity(object value)
        {
            var json = "null";
            try
            {
                json = JsonUtility.ToJson(value);
            }
            catch (Exception)
            {
                // JsonUtility refuses some engine types altogether; reported below.
            }
            if (string.IsNullOrEmpty(json))
            {
                json = "null";
            }
            if (json == "null" || json == "{}")
            {
                WarnAboutLostData(value.GetType(), json);
            }
            Append(json);
        }

        // Number.MAX_SAFE_INTEGER: beyond it a JavaScript number skips some integers.
        const long MaxSafeInteger = (1L << 53) - 1;

        static bool s_lostDigitsReported;

        static void WarnAboutLostDigits(object number)
        {
            s_lostDigitsReported = true;
            Debug.LogWarning($"[xploit_game_ui] {number} has more digits than a JavaScript number can hold, so the page " +
                             "gets another one. Send ids as strings: id.ToString().");
        }

        static readonly HashSet<Type> s_emptyTypes = new HashSet<Type>();

#if UNITY_EDITOR
        internal static void ResetStatics() // see StaticState: each session warns again
        {
            s_cutOffReported = false;
            s_lostDigitsReported = false;
            s_emptyTypes.Clear();
        }
#endif

        static void WarnAboutLostData(Type type, string json)
        {
            // A [Serializable] type without any data is rightly {}.
            if (!s_emptyTypes.Add(type) || (json != "null" && type.IsSerializable && !HasData(type)))
            {
                return;
            }
            string problem;
            // Not written by reflection instead: IL2CPP strips the getters, which nothing
            // else calls, and what works in the editor would be missing in the game.
            if (type.Name.StartsWith("<>f__AnonymousType", StringComparison.Ordinal))
            {
                var members = string.Join(", ", Array.ConvertAll(type.GetProperties(), property => property.Name));
                problem = $"an object of the anonymous type new {{ {members} }} reaches the page as {json}: JsonUtility " +
                          "writes only fields of named types. Send a dictionary, or a [Serializable] type";
            }
            else if (type.IsSerializable)
            {
                problem = $"{type} is [Serializable] and still reaches the page as {json}: JsonUtility writes public " +
                          "fields and those with [SerializeField], and it has none. Properties do not count";
            }
            else
            {
                problem = $"{type} reaches the page as {json}: Unity cannot serialise it. Mark the type [Serializable] and " +
                          "keep the data in fields, or send a dictionary";
            }
            Debug.LogWarning("[xploit_game_ui] " + problem + ".");
        }

        static bool HasData(Type type)
        {
            const BindingFlags flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic |
                                       BindingFlags.DeclaredOnly;
            for (; type != null; type = type.BaseType)
            {
                if (type.GetFields(flags).Length > 0)
                {
                    return true;
                }
            }
            return false;
        }
    }
}
