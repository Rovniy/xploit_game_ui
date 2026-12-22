using System;
using System.Collections.Generic;

namespace Xploit.GameUI
{
    /// <summary>
    /// The values given to SetState, as the runtime takes them: JSON in UTF-8 with a zero
    /// at the end. A value of about the same length goes into the memory of the one
    /// before it, so a counter that changes in every frame costs no garbage.
    /// </summary>
    internal sealed class WebState
    {
        sealed class Entry
        {
            public byte[] Json = Array.Empty<byte>();
            public int Length;
        }

        readonly Dictionary<string, Entry> m_entries = new Dictionary<string, Entry>(StringComparer.Ordinal);

        /// <summary>The value under the key, with a zero after it; null when there is none.</summary>
        public byte[] this[string key] => m_entries.TryGetValue(key, out var entry) ? entry.Json : null;

        public bool Contains(string key) => m_entries.ContainsKey(key);

        /// <summary>Keeps what the writer holds. False when that is there already.</summary>
        public bool Set(string key, WebJsonWriter value)
        {
            var json = value.ToUtf8(out var length);
            if (!m_entries.TryGetValue(key, out var entry))
            {
                entry = new Entry();
                m_entries.Add(key, entry);
            }
            else if (entry.Length == length && json.AsSpan(0, length).SequenceEqual(entry.Json.AsSpan(0, length)))
            {
                return false;
            }
            if (entry.Json.Length <= length)
            {
                entry.Json = new byte[length + length / 4 + 8]; // some room for the next one
            }
            Array.Copy(json, entry.Json, length + 1);
            entry.Length = length;
            return true;
        }

        public bool Remove(string key) => m_entries.Remove(key);

        public void Clear() => m_entries.Clear();

        /// <summary>The keys, to be read with foreach.</summary>
        public IEnumerable<string> Keys => m_entries.Keys;
    }
}
