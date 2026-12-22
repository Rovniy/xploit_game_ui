using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace Xploit.GameUI
{
    /// <summary>
    /// JSON for the bridge payloads. Small on purpose: the engine never looks
    /// inside a payload, so both sides only need to agree on JSON itself, and
    /// pulling in a JSON package would be a dependency for a few hundred lines.
    /// </summary>
    public static class WebJson
    {
        /// <summary>
        /// Serialises one value: numbers, strings, enums (by name), dates (ISO 8601),
        /// dictionaries, sequences, and through JsonUtility everything Unity itself
        /// can serialise. What it cannot, properties among them, is left out; when
        /// nothing of a type crosses, the Console says so once.
        /// </summary>
        public static string Serialize(object value)
        {
            using var writer = WebJsonWriter.Rent();
            writer.WriteValue(value);
            return writer.ToString();
        }

        /// <summary>
        /// Serialises an argument list as a JSON array, which is what
        /// Unity.on handlers receive as their arguments.
        /// </summary>
        public static string SerializeArguments(object[] values)
        {
            if (values == null || values.Length == 0)
            {
                return null; // no payload at all
            }
            using var writer = WebJsonWriter.Rent();
            WriteArguments(writer, values);
            return writer.ToString();
        }

        internal static void WriteArguments(WebJsonWriter writer, object[] values)
        {
            writer.Append('[');
            for (int i = 0; i < values.Length; i++)
            {
                writer.Separate(i);
                writer.WriteValue(values[i]);
            }
            writer.Append(']');
        }

        /// <summary>
        /// Parses JSON. Returns null when the text is not valid JSON, which the
        /// caller should treat as a payload it cannot use.
        /// </summary>
        public static WebValue Parse(string json) => Parse(json.AsSpan());

        internal static WebValue Parse(ReadOnlySpan<char> json)
        {
            if (json.IsEmpty)
            {
                return null;
            }
            var reader = new Reader(json);
            try
            {
                var value = reader.ReadValue();
                reader.SkipWhitespace();
                return reader.AtEnd ? value : null;
            }
            catch (FormatException)
            {
                return null;
            }
        }

        ref struct Reader
        {
            readonly ReadOnlySpan<char> m_text;
            int m_index;
            int m_depth;

            // A stack overflow cannot be caught, so the reader stops long before.
            const int MaxReadDepth = 512;

            public Reader(ReadOnlySpan<char> text)
            {
                m_text = text;
                m_index = 0;
                m_depth = 0;
            }

            public bool AtEnd => m_index >= m_text.Length;

            public void SkipWhitespace()
            {
                while (m_index < m_text.Length)
                {
                    var c = m_text[m_index];
                    if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
                    {
                        return;
                    }
                    m_index++;
                }
            }

            public WebValue ReadValue()
            {
                SkipWhitespace();
                if (AtEnd)
                {
                    throw new FormatException("unexpected end of JSON");
                }
                switch (m_text[m_index])
                {
                    case '{':
                    case '[':
                    {
                        if (++m_depth > MaxReadDepth)
                        {
                            throw new FormatException("nested too deeply");
                        }
                        var value = m_text[m_index] == '{' ? ReadObject() : ReadArray();
                        m_depth--;
                        return value;
                    }
                    case '"': return WebValue.FromString(ReadString());
                    case 't': Expect("true"); return WebValue.FromBool(true);
                    case 'f': Expect("false"); return WebValue.FromBool(false);
                    case 'n': Expect("null"); return WebValue.Null;
                    default: return WebValue.FromNumber(ReadNumber());
                }
            }

            WebValue ReadObject()
            {
                m_index++; // '{'
                var members = new List<KeyValuePair<string, WebValue>>();
                SkipWhitespace();
                if (!AtEnd && m_text[m_index] == '}')
                {
                    m_index++;
                    return WebValue.FromObject(members);
                }
                while (true)
                {
                    SkipWhitespace();
                    var key = ReadString();
                    SkipWhitespace();
                    Consume(':');
                    members.Add(new KeyValuePair<string, WebValue>(key, ReadValue()));
                    SkipWhitespace();
                    if (AtEnd)
                    {
                        throw new FormatException("unterminated object");
                    }
                    if (m_text[m_index] == ',')
                    {
                        m_index++;
                        continue;
                    }
                    Consume('}');
                    return WebValue.FromObject(members);
                }
            }

            WebValue ReadArray()
            {
                m_index++; // '['
                var items = new List<WebValue>();
                SkipWhitespace();
                if (!AtEnd && m_text[m_index] == ']')
                {
                    m_index++;
                    return WebValue.FromArray(items);
                }
                while (true)
                {
                    items.Add(ReadValue());
                    SkipWhitespace();
                    if (AtEnd)
                    {
                        throw new FormatException("unterminated array");
                    }
                    if (m_text[m_index] == ',')
                    {
                        m_index++;
                        continue;
                    }
                    Consume(']');
                    return WebValue.FromArray(items);
                }
            }

            string ReadString()
            {
                Consume('"');
                var start = m_index;
                while (!AtEnd && m_text[m_index] != '"' && m_text[m_index] != '\\')
                {
                    m_index++;
                }
                var plain = m_text.Slice(start, m_index - start);
                if (!AtEnd && m_text[m_index] == '"')
                {
                    m_index++;
                    return plain.ToString(); // no escape in it, as in most
                }
                var builder = new StringBuilder(plain.Length + 16).Append(plain);
                while (true)
                {
                    if (AtEnd)
                    {
                        throw new FormatException("unterminated string");
                    }
                    var c = m_text[m_index++];
                    if (c == '"')
                    {
                        return builder.ToString();
                    }
                    if (c != '\\')
                    {
                        builder.Append(c);
                        continue;
                    }
                    if (AtEnd)
                    {
                        throw new FormatException("unterminated escape");
                    }
                    var escape = m_text[m_index++];
                    switch (escape)
                    {
                        case '"': builder.Append('"'); break;
                        case '\\': builder.Append('\\'); break;
                        case '/': builder.Append('/'); break;
                        case 'b': builder.Append('\b'); break;
                        case 'f': builder.Append('\f'); break;
                        case 'n': builder.Append('\n'); break;
                        case 'r': builder.Append('\r'); break;
                        case 't': builder.Append('\t'); break;
                        case 'u':
                            // Surrogate pairs come through as two escapes and are
                            // appended as they are, which is what UTF-16 needs.
                            builder.Append(ReadHexEscape());
                            break;
                        default:
                            throw new FormatException("unknown escape \\" + escape);
                    }
                }
            }

            char ReadHexEscape()
            {
                if (m_index + 4 > m_text.Length)
                {
                    throw new FormatException("truncated \\u escape");
                }
                var code = 0;
                for (int end = m_index + 4; m_index < end; m_index++)
                {
                    var c = m_text[m_index];
                    var digit = c >= '0' && c <= '9' ? c - '0'
                        : c >= 'a' && c <= 'f' ? c - 'a' + 10
                        : c >= 'A' && c <= 'F' ? c - 'A' + 10
                        : throw new FormatException("not a \\u escape");
                    code = code * 16 + digit;
                }
                return (char)code;
            }

            double ReadNumber()
            {
                var start = m_index;
                if (!AtEnd && (m_text[m_index] == '-' || m_text[m_index] == '+'))
                {
                    m_index++;
                }
                while (!AtEnd)
                {
                    var c = m_text[m_index];
                    if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-')
                    {
                        m_index++;
                        continue;
                    }
                    break;
                }
                var text = m_text.Slice(start, m_index - start);
                if (!double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var number))
                {
                    throw new FormatException("not a number: " + text.ToString());
                }
                return number;
            }

            void Consume(char expected)
            {
                if (AtEnd || m_text[m_index] != expected)
                {
                    throw new FormatException("expected '" + expected + "'");
                }
                m_index++;
            }

            void Expect(string literal)
            {
                if (!m_text.Slice(m_index).StartsWith(literal.AsSpan()))
                {
                    throw new FormatException("expected " + literal);
                }
                m_index += literal.Length;
            }
        }
    }
}
