using System.Collections.Generic;
using UnityEngine;

namespace Xploit.GameUI
{
    /// <summary>
    /// One key of the keyboard: the DOM names the page sees, and the KeyCode the
    /// Input Manager knows it by. Keys are passed around as indices into
    /// <see cref="All"/>.
    /// </summary>
    internal readonly struct WebKey
    {
        /// <summary>KeyboardEvent.code: the physical key, such as "KeyA".</summary>
        public readonly string Code;
        /// <summary>KeyboardEvent.key: the name, or the character on a US keyboard.</summary>
        public readonly string Key;
        /// <summary>The character with Shift on a US keyboard; null for a key that has a name.</summary>
        public readonly string Shifted;
        public readonly KeyCode Legacy;
        public readonly bool IsModifier;

        WebKey(string code, string key, string shifted, KeyCode legacy, bool isModifier = false)
        {
            Code = code;
            Key = key;
            Shifted = shifted;
            Legacy = legacy;
            IsModifier = isModifier;
        }

        public bool IsPrintable => Shifted != null;

        public static readonly WebKey[] All = Build();

        public static int IndexOf(string code)
        {
            for (int i = 0; i < All.Length; i++)
            {
                if (All[i].Code == code)
                {
                    return i;
                }
            }
            return -1;
        }

        static WebKey[] Build()
        {
            var keys = new List<WebKey>
            {
                new WebKey("ShiftLeft", "Shift", null, KeyCode.LeftShift, true),
                new WebKey("ShiftRight", "Shift", null, KeyCode.RightShift, true),
                new WebKey("ControlLeft", "Control", null, KeyCode.LeftControl, true),
                new WebKey("ControlRight", "Control", null, KeyCode.RightControl, true),
                new WebKey("AltLeft", "Alt", null, KeyCode.LeftAlt, true),
                new WebKey("AltRight", "Alt", null, KeyCode.RightAlt, true),
                new WebKey("MetaLeft", "Meta", null, KeyCode.LeftCommand, true),
                new WebKey("MetaRight", "Meta", null, KeyCode.RightCommand, true),

                new WebKey("Backspace", "Backspace", null, KeyCode.Backspace),
                new WebKey("Delete", "Delete", null, KeyCode.Delete),
                new WebKey("Insert", "Insert", null, KeyCode.Insert),
                new WebKey("ArrowLeft", "ArrowLeft", null, KeyCode.LeftArrow),
                new WebKey("ArrowRight", "ArrowRight", null, KeyCode.RightArrow),
                new WebKey("ArrowUp", "ArrowUp", null, KeyCode.UpArrow),
                new WebKey("ArrowDown", "ArrowDown", null, KeyCode.DownArrow),
                new WebKey("Home", "Home", null, KeyCode.Home),
                new WebKey("End", "End", null, KeyCode.End),
                new WebKey("PageUp", "PageUp", null, KeyCode.PageUp),
                new WebKey("PageDown", "PageDown", null, KeyCode.PageDown),
                new WebKey("Enter", "Enter", null, KeyCode.Return),
                new WebKey("NumpadEnter", "Enter", null, KeyCode.KeypadEnter),
                new WebKey("Tab", "Tab", null, KeyCode.Tab),
                new WebKey("Escape", "Escape", null, KeyCode.Escape),
                new WebKey("ContextMenu", "ContextMenu", null, KeyCode.Menu),

                new WebKey("Space", " ", " ", KeyCode.Space),
                new WebKey("Minus", "-", "_", KeyCode.Minus),
                new WebKey("Equal", "=", "+", KeyCode.Equals),
                new WebKey("BracketLeft", "[", "{", KeyCode.LeftBracket),
                new WebKey("BracketRight", "]", "}", KeyCode.RightBracket),
                new WebKey("Backslash", "\\", "|", KeyCode.Backslash),
                new WebKey("Semicolon", ";", ":", KeyCode.Semicolon),
                new WebKey("Quote", "'", "\"", KeyCode.Quote),
                new WebKey("Backquote", "`", "~", KeyCode.BackQuote),
                new WebKey("Comma", ",", "<", KeyCode.Comma),
                new WebKey("Period", ".", ">", KeyCode.Period),
                new WebKey("Slash", "/", "?", KeyCode.Slash),
                new WebKey("NumpadDecimal", ".", ".", KeyCode.KeypadPeriod),
                new WebKey("NumpadDivide", "/", "/", KeyCode.KeypadDivide),
                new WebKey("NumpadMultiply", "*", "*", KeyCode.KeypadMultiply),
                new WebKey("NumpadSubtract", "-", "-", KeyCode.KeypadMinus),
                new WebKey("NumpadAdd", "+", "+", KeyCode.KeypadPlus),
            };
            for (int i = 0; i < 26; i++)
            {
                var upper = (char)('A' + i);
                keys.Add(new WebKey("Key" + upper, ((char)('a' + i)).ToString(), upper.ToString(), KeyCode.A + i));
            }
            const string shiftedDigits = ")!@#$%^&*(";
            for (int i = 0; i < 10; i++)
            {
                var digit = i.ToString();
                keys.Add(new WebKey("Digit" + digit, digit, shiftedDigits[i].ToString(), KeyCode.Alpha0 + i));
                keys.Add(new WebKey("Numpad" + digit, digit, digit, KeyCode.Keypad0 + i));
            }
            for (int i = 0; i < 12; i++)
            {
                var name = "F" + (i + 1);
                keys.Add(new WebKey(name, name, null, KeyCode.F1 + i));
            }
            return keys.ToArray();
        }
    }
}
