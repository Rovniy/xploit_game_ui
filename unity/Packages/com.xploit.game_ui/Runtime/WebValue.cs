using System;
using System.Collections.Generic;
using System.Globalization;
using UnityEngine;

namespace Xploit.GameUI
{
    /// <summary>
    /// One value that came from page script. A tree rather than a C# object, so
    /// nothing is lost when the page sends a shape the game did not declare;
    /// <see cref="GetObject{T}"/> maps it onto a type when you have one.
    /// </summary>
    public sealed class WebValue
    {
        public enum Kind
        {
            Null,
            Bool,
            Number,
            String,
            Array,
            Object,
        }

        static readonly List<WebValue> EmptyItems = new List<WebValue>();
        static readonly List<KeyValuePair<string, WebValue>> EmptyMembers =
            new List<KeyValuePair<string, WebValue>>();

        readonly bool m_bool;
        readonly double m_number;
        readonly string m_string;
        readonly List<WebValue> m_items;
        readonly List<KeyValuePair<string, WebValue>> m_members;

        public static readonly WebValue Null = new WebValue(Kind.Null, false, 0, null, null, null);

        WebValue(Kind type, bool flag, double number, string text, List<WebValue> items,
            List<KeyValuePair<string, WebValue>> members)
        {
            Type = type;
            m_bool = flag;
            m_number = number;
            m_string = text;
            m_items = items;
            m_members = members;
        }

        static readonly WebValue True = new WebValue(Kind.Bool, true, 0, null, null, null);
        static readonly WebValue False = new WebValue(Kind.Bool, false, 0, null, null, null);

        internal static WebValue FromBool(bool value) => value ? True : False;
        internal static WebValue FromNumber(double value) => new WebValue(Kind.Number, false, value, null, null, null);
        internal static WebValue FromString(string value) => new WebValue(Kind.String, false, 0, value, null, null);
        internal static WebValue FromArray(List<WebValue> items) =>
            new WebValue(Kind.Array, false, 0, null, items, null);
        internal static WebValue FromObject(List<KeyValuePair<string, WebValue>> members) =>
            new WebValue(Kind.Object, false, 0, null, null, members);

        public Kind Type { get; }

        public bool IsNull => Type == Kind.Null;
        public bool IsArray => Type == Kind.Array;
        public bool IsObject => Type == Kind.Object;

        public bool AsBool => Type switch
        {
            Kind.Bool => m_bool,
            Kind.Number => m_number != 0,
            Kind.String => !string.IsNullOrEmpty(m_string),
            Kind.Null => false,
            _ => true,
        };

        public double AsNumber => Type switch
        {
            Kind.Number => m_number,
            Kind.Bool => m_bool ? 1 : 0,
            Kind.String => double.TryParse(m_string, NumberStyles.Float, CultureInfo.InvariantCulture, out var parsed)
                ? parsed
                : 0,
            _ => 0,
        };

        /// <summary>The string form: the text itself for strings, JSON otherwise.</summary>
        public string AsString => Type switch
        {
            Kind.String => m_string,
            Kind.Null => null,
            Kind.Bool => m_bool ? "true" : "false",
            Kind.Number => FormatNumber(m_number),
            _ => ToJson(),
        };

        /// <summary>Element count for an array, member count for an object, else 0.</summary>
        public int Count => Type == Kind.Array ? m_items.Count : Type == Kind.Object ? m_members.Count : 0;

        /// <summary>Array element; <see cref="Null"/> when the index is out of range.</summary>
        public WebValue this[int index]
        {
            get
            {
                var items = m_items ?? EmptyItems;
                return index >= 0 && index < items.Count ? items[index] : Null;
            }
        }

        /// <summary>Object member; <see cref="Null"/> when it is missing.</summary>
        public WebValue this[string key]
        {
            get
            {
                foreach (var member in m_members ?? EmptyMembers)
                {
                    if (member.Key == key)
                    {
                        return member.Value;
                    }
                }
                return Null;
            }
        }

        /// <summary>Whether an object has this member, also when the member is null.</summary>
        public bool Has(string key)
        {
            foreach (var member in m_members ?? EmptyMembers)
            {
                if (member.Key == key)
                {
                    return true;
                }
            }
            return false;
        }

        public IEnumerable<string> Keys
        {
            get
            {
                foreach (var member in m_members ?? EmptyMembers)
                {
                    yield return member.Key;
                }
            }
        }

        public IEnumerable<WebValue> Items => m_items ?? EmptyItems;

        internal List<WebValue> ItemList => m_items;

        /// <summary>
        /// Converts to a number, a string, a bool, an enum (by name, in any case, or
        /// by number), a nullable of those, an array, a List or a Dictionary with string
        /// keys of any of them, or a [Serializable] type. Returns the default value when the value does not
        /// fit; <see cref="TryGet{T}"/> tells the two apart.
        ///
        /// A fraction is cut off for an integer type, as a cast does, and a number
        /// out of its range becomes the nearest one in it.
        /// </summary>
        public T Get<T>() => TryGet<T>(out var value) ? value : default;

        /// <summary>
        /// Same as <see cref="Get{T}"/>, and false when the page sent something
        /// that cannot be read as a <typeparamref name="T"/>: a word where a number
        /// is expected, a name the enum does not have, or null for a value type.
        /// </summary>
        public bool TryGet<T>(out T value)
        {
            if (TryConvert(typeof(T), out var converted))
            {
                value = (T)converted;
                return true;
            }
            value = default;
            return false;
        }

        /// <summary>
        /// Maps an object value onto a [Serializable] type through JsonUtility, and
        /// an array onto an array or a List.
        /// Returns the default value when the shape does not fit.
        /// </summary>
        public T GetObject<T>()
        {
            return (Type == Kind.Object || Type == Kind.Array) && TryGet<T>(out var value) ? value : default;
        }

        bool TryConvert(Type target, out object result)
        {
            result = null;
            var nullable = Nullable.GetUnderlyingType(target);
            if (Type == Kind.Null)
            {
                if (target == typeof(WebValue))
                {
                    result = this;
                }
                return !target.IsValueType || nullable != null;
            }
            target = nullable ?? target;
            if (target == typeof(string))
            {
                result = AsString;
                return true;
            }
            if (target == typeof(bool))
            {
                result = AsBool;
                return true;
            }
            if (target == typeof(WebValue))
            {
                result = this;
                return true;
            }
            if (target == typeof(object))
            {
                result = ToObject();
                return true;
            }
            if (target.IsEnum)
            {
                return TryConvertToEnum(target, out result);
            }
            if (target == typeof(char))
            {
                if (Type == Kind.String && m_string.Length > 0)
                {
                    result = m_string[0];
                    return true;
                }
                return false;
            }
            if (Type == Kind.String && TryReadDigits(m_string, target, out result))
            {
                return true;
            }
            if (target.IsPrimitive || target == typeof(decimal))
            {
                return TryReadNumber(out var number) && TryConvertNumber(number, target, out result);
            }
            if (Type == Kind.Array)
            {
                return TryConvertToList(target, out result);
            }
            if (Type != Kind.Object)
            {
                return false;
            }
            if (target.IsAssignableFrom(typeof(Dictionary<string, object>)))
            {
                result = ToObject();
                return true;
            }
            if (typeof(System.Collections.IEnumerable).IsAssignableFrom(target))
            {
                return TryConvertToDictionary(target, out result); // JsonUtility would leave it empty
            }
            try
            {
                result = JsonUtility.FromJson(ToJson(), target);
                return result != null;
            }
            catch (Exception)
            {
                return false; // JsonUtility throws for a type it cannot create
            }
        }

        // Types with more digits than a double. Ids are sent as strings for exactly
        // this reason.
        static bool TryReadDigits(string text, Type target, out object result)
        {
            result = null;
            var culture = CultureInfo.InvariantCulture;
            if (target == typeof(long) && long.TryParse(text, NumberStyles.Integer, culture, out var signed))
            {
                result = signed;
            }
            else if (target == typeof(ulong) && ulong.TryParse(text, NumberStyles.Integer, culture, out var unsigned))
            {
                result = unsigned;
            }
            else if (target == typeof(decimal) && decimal.TryParse(text, NumberStyles.Float, culture, out var precise))
            {
                result = precise;
            }
            return result != null;
        }

        // A whole number the way JavaScript writes it: "R" turns 1e15 into "1E+15".
        static string FormatNumber(double number)
        {
            return Math.Abs(number) < 1e18 && Math.Floor(number) == number
                ? ((long)number).ToString(CultureInfo.InvariantCulture)
                : number.ToString("R", CultureInfo.InvariantCulture);
        }

        bool TryReadNumber(out double number)
        {
            number = AsNumber;
            return Type == Kind.Number || Type == Kind.Bool ||
                   (Type == Kind.String &&
                    double.TryParse(m_string, NumberStyles.Float, CultureInfo.InvariantCulture, out number));
        }

        // The serialiser writes enums by name, so they are read back by name. Page
        // code tends to write them in lower case, which costs nothing to accept.
        bool TryConvertToEnum(Type target, out object result)
        {
            result = null;
            if (Type == Kind.String)
            {
                try
                {
                    result = Enum.Parse(target, m_string, true);
                    return true;
                }
                catch (Exception)
                {
                    return false; // the enum has no such name
                }
            }
            if (!TryReadNumber(out var number) ||
                !TryConvertNumber(number, Enum.GetUnderlyingType(target), out var underlying))
            {
                return false;
            }
            result = Enum.ToObject(target, underlying);
            return true;
        }

        bool TryConvertToDictionary(Type target, out object result)
        {
            result = null;
            if (!target.IsGenericType || target.GetGenericTypeDefinition() != typeof(Dictionary<,>) ||
                target.GetGenericArguments()[0] != typeof(string))
            {
                return false;
            }
            var itemType = target.GetGenericArguments()[1];
            var map = (System.Collections.IDictionary)Activator.CreateInstance(target);
            foreach (var member in m_members)
            {
                if (!member.Value.TryConvert(itemType, out var item))
                {
                    return false;
                }
                map[member.Key] = item;
            }
            result = map;
            return true;
        }

        // JsonUtility cannot read an array at the top level.
        bool TryConvertToList(Type target, out object result)
        {
            result = null;
            var isList = target.IsGenericType && target.GetGenericTypeDefinition() == typeof(List<>);
            if (!isList && !(target.IsArray && target.GetArrayRank() == 1))
            {
                return false;
            }
            var itemType = isList ? target.GetGenericArguments()[0] : target.GetElementType();
            var list = isList
                ? (System.Collections.IList)Activator.CreateInstance(target)
                : Array.CreateInstance(itemType, m_items.Count);
            for (int i = 0; i < m_items.Count; i++)
            {
                if (!m_items[i].TryConvert(itemType, out var item))
                {
                    return false;
                }
                if (isList)
                {
                    list.Add(item);
                }
                else
                {
                    list[i] = item;
                }
            }
            result = list;
            return true;
        }

        static bool TryConvertNumber(double number, Type target, out object result)
        {
            result = null;
            switch (System.Type.GetTypeCode(target))
            {
                case TypeCode.Double: result = number; return true;
                case TypeCode.Single: result = (float)number; return true;
                case TypeCode.SByte: result = (sbyte)ToInteger(number, sbyte.MinValue, sbyte.MaxValue); return true;
                case TypeCode.Byte: result = (byte)ToInteger(number, byte.MinValue, byte.MaxValue); return true;
                case TypeCode.Int16: result = (short)ToInteger(number, short.MinValue, short.MaxValue); return true;
                case TypeCode.UInt16: result = (ushort)ToInteger(number, ushort.MinValue, ushort.MaxValue); return true;
                case TypeCode.Int32: result = (int)ToInteger(number, int.MinValue, int.MaxValue); return true;
                case TypeCode.UInt32: result = (uint)ToInteger(number, uint.MinValue, uint.MaxValue); return true;
                case TypeCode.Int64: result = ToInteger(number, long.MinValue, long.MaxValue); return true;
                case TypeCode.UInt64:
                    result = double.IsNaN(number) || number <= 0 ? 0UL
                        : number >= ulong.MaxValue ? ulong.MaxValue
                        : (ulong)number;
                    return true;
                case TypeCode.Decimal:
                    if (double.IsNaN(number) || Math.Abs(number) >= (double)decimal.MaxValue)
                    {
                        return false;
                    }
                    result = (decimal)number;
                    return true;
                default:
                    return false;
            }
        }

        // What a cast gives, except that a number out of range stops at the limit
        // instead of turning into an arbitrary one.
        internal static long ToInteger(double number, long min, long max)
        {
            if (double.IsNaN(number))
            {
                return 0;
            }
            return number <= min ? min : number >= max ? max : (long)number;
        }

        /// <summary>A plain C# tree: null, bool, double, string, List or Dictionary.</summary>
        public object ToObject()
        {
            switch (Type)
            {
                case Kind.Bool: return m_bool;
                case Kind.Number: return m_number;
                case Kind.String: return m_string;
                case Kind.Array:
                {
                    var list = new List<object>(m_items.Count);
                    foreach (var item in m_items)
                    {
                        list.Add(item.ToObject());
                    }
                    return list;
                }
                case Kind.Object:
                {
                    var map = new Dictionary<string, object>(m_members.Count);
                    foreach (var member in m_members)
                    {
                        map[member.Key] = member.Value.ToObject();
                    }
                    return map;
                }
                default: return null;
            }
        }

        /// <summary>The value back as JSON.</summary>
        public string ToJson()
        {
            using var writer = WebJsonWriter.Rent();
            WriteTo(writer);
            return writer.ToString();
        }

        public override string ToString() => ToJson();

        internal void WriteTo(WebJsonWriter writer)
        {
            switch (Type)
            {
                case Kind.Null:
                    writer.WriteNull();
                    break;
                case Kind.Bool:
                    writer.WriteBool(m_bool);
                    break;
                case Kind.Number:
                    writer.WriteDouble(m_number);
                    break;
                case Kind.String:
                    writer.WriteString(m_string);
                    break;
                case Kind.Array:
                    WriteItems(writer, m_items);
                    break;
                case Kind.Object:
                    writer.Append('{');
                    for (int i = 0; i < m_members.Count; i++)
                    {
                        writer.Separate(i);
                        writer.WriteString(m_members[i].Key);
                        writer.Append(':');
                        m_members[i].Value.WriteTo(writer);
                    }
                    writer.Append('}');
                    break;
            }
        }

        internal static void WriteItems(WebJsonWriter writer, List<WebValue> items)
        {
            writer.Append('[');
            for (int i = 0; i < items.Count; i++)
            {
                writer.Separate(i);
                items[i].WriteTo(writer);
            }
            writer.Append(']');
        }
    }
}
