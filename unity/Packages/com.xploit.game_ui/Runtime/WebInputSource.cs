using System;
using System.Text;
using UnityEngine;
#if XGU_INPUT_SYSTEM && ENABLE_INPUT_SYSTEM
using UnityEngine.InputSystem;
#endif

namespace Xploit.GameUI
{
    /// <summary>
    /// What <see cref="WebInput"/> reads from the devices, apart from the pointer
    /// events the EventSystem delivers. There is one for the Input Manager and one
    /// for the Input System, whichever the project uses; the tests bring their own.
    /// Keys are indices into <see cref="WebKey.All"/>.
    /// </summary>
    internal interface IWebInputSource
    {
        /// <summary>False when no key can have gone down this frame, which keeps an idle frame free.</summary>
        bool AnyKey { get; }
        bool WasKeyPressed(int key);
        bool IsKeyHeld(int key);
        /// <summary>The character the player's layout has on this key, or null when that is not known.</summary>
        string LayoutCharacter(int key, bool shift);
        /// <summary>Text typed since the last call, or null. Includes the system's own key repeat.</summary>
        string ReadText();
        WebModifiers Modifiers { get; }
        /// <summary>AltGr, which Windows reports as Ctrl+Alt: it picks a character and is no shortcut.</summary>
        bool AltGraph { get; }
        WebMouseButtons Buttons { get; }
        /// <summary>A button or a touch went down this frame, on a view or anywhere else.</summary>
        bool WasPointerPressed { get; }
        bool TryGetPointer(out Vector2 position);
    }

    internal static class WebInputSource
    {
        /// <summary>Why there is no keyboard and mouse state in this project, or null when there is.</summary>
        public static string Problem
        {
            get
            {
#if ENABLE_LEGACY_INPUT_MANAGER || (XGU_INPUT_SYSTEM && ENABLE_INPUT_SYSTEM)
                return null;
#else
                return "Web Input cannot read the keyboard and the mouse buttons: Active Input Handling (Project " +
                       "Settings > Player) is set to the Input System, but the com.unity.inputsystem package is not " +
                       "installed. Install it, or switch the setting to Both.";
#endif
            }
        }

        public static IWebInputSource Create()
        {
            // With both active the Input Manager is the one these projects have been using.
#if ENABLE_LEGACY_INPUT_MANAGER
            return new InputManagerSource();
#elif XGU_INPUT_SYSTEM && ENABLE_INPUT_SYSTEM
            return new InputSystemSource();
#else
            Debug.LogError("[xploit_game_ui] " + Problem);
            return new NoInputSource();
#endif
        }
    }

#if ENABLE_LEGACY_INPUT_MANAGER
    sealed class InputManagerSource : IWebInputSource
    {
        // anyKeyDown alone is not enough: it is documented to stay false for a key
        // pressed while another one is held.
        public bool AnyKey => Input.anyKey || Input.anyKeyDown;

        public bool WasKeyPressed(int key) => Input.GetKeyDown(WebKey.All[key].Legacy);

        public bool IsKeyHeld(int key) => Input.GetKey(WebKey.All[key].Legacy);

        public string LayoutCharacter(int key, bool shift) => null;

        public string ReadText()
        {
            var text = Input.inputString;
            return string.IsNullOrEmpty(text) ? null : text;
        }

        public WebModifiers Modifiers
        {
            get
            {
                var modifiers = WebModifiers.None;
                if (Input.GetKey(KeyCode.LeftAlt) || Input.GetKey(KeyCode.RightAlt)) modifiers |= WebModifiers.Alt;
                if (Input.GetKey(KeyCode.LeftControl) || Input.GetKey(KeyCode.RightControl)) modifiers |= WebModifiers.Ctrl;
                if (Input.GetKey(KeyCode.LeftShift) || Input.GetKey(KeyCode.RightShift)) modifiers |= WebModifiers.Shift;
                if (Input.GetKey(KeyCode.LeftCommand) || Input.GetKey(KeyCode.RightCommand)) modifiers |= WebModifiers.Meta;
                return modifiers;
            }
        }

        public bool AltGraph =>
            Input.GetKey(KeyCode.AltGr) || (Input.GetKey(KeyCode.RightAlt) && Input.GetKey(KeyCode.LeftControl));

        public WebMouseButtons Buttons
        {
            get
            {
                var buttons = WebMouseButtons.None;
                if (Input.GetMouseButton(0)) buttons |= WebMouseButtons.Left;
                if (Input.GetMouseButton(1)) buttons |= WebMouseButtons.Right;
                if (Input.GetMouseButton(2)) buttons |= WebMouseButtons.Middle;
                return buttons;
            }
        }

        public bool WasPointerPressed =>
            Input.GetMouseButtonDown(0) || Input.GetMouseButtonDown(1) || Input.GetMouseButtonDown(2);

        public bool TryGetPointer(out Vector2 position)
        {
            position = Input.mousePosition;
            return true;
        }
    }
#elif XGU_INPUT_SYSTEM && ENABLE_INPUT_SYSTEM
    sealed class InputSystemSource : IWebInputSource
    {
        static readonly Key[] s_keys = Array.ConvertAll(WebKey.All, key => ToKey(key.Code));

        readonly StringBuilder m_typed = new StringBuilder();
        Keyboard m_listened;

        public bool AnyKey
        {
            get
            {
                var keyboard = Keyboard.current;
                return keyboard != null && keyboard.wasUpdatedThisFrame;
            }
        }

        public bool WasKeyPressed(int key)
        {
            var keyboard = Keyboard.current;
            return keyboard != null && s_keys[key] != Key.None && keyboard[s_keys[key]].wasPressedThisFrame;
        }

        public bool IsKeyHeld(int key)
        {
            var keyboard = Keyboard.current;
            return keyboard != null && s_keys[key] != Key.None && keyboard[s_keys[key]].isPressed;
        }

        public string LayoutCharacter(int key, bool shift)
        {
            var keyboard = Keyboard.current;
            if (keyboard == null || s_keys[key] == Key.None)
            {
                return null;
            }
            var name = keyboard[s_keys[key]].displayName;
            if (string.IsNullOrEmpty(name) || name.Length != 1)
            {
                return null;
            }
            if (char.IsLetter(name[0]))
            {
                return shift ? name.ToUpperInvariant() : name.ToLowerInvariant();
            }
            return shift ? null : name;
        }

        // Text only comes as an event, so it is collected between two frames.
        public string ReadText()
        {
            var keyboard = Keyboard.current;
            if (keyboard != m_listened)
            {
                if (m_listened != null)
                {
                    m_listened.onTextInput -= OnTextInput;
                }
                if (keyboard != null)
                {
                    keyboard.onTextInput += OnTextInput;
                }
                m_listened = keyboard;
            }
            if (m_typed.Length == 0)
            {
                return null;
            }
            var text = m_typed.ToString();
            m_typed.Clear();
            return text;
        }

        void OnTextInput(char character)
        {
            if (m_typed.Length < 1024) // nobody reads it while no view is listening
            {
                m_typed.Append(character);
            }
        }

        public WebModifiers Modifiers
        {
            get
            {
                var modifiers = WebModifiers.None;
                var keyboard = Keyboard.current;
                if (keyboard == null)
                {
                    return modifiers;
                }
                if (keyboard.leftAltKey.isPressed || keyboard.rightAltKey.isPressed) modifiers |= WebModifiers.Alt;
                if (keyboard.leftCtrlKey.isPressed || keyboard.rightCtrlKey.isPressed) modifiers |= WebModifiers.Ctrl;
                if (keyboard.leftShiftKey.isPressed || keyboard.rightShiftKey.isPressed) modifiers |= WebModifiers.Shift;
                if (keyboard.leftMetaKey.isPressed || keyboard.rightMetaKey.isPressed) modifiers |= WebModifiers.Meta;
                return modifiers;
            }
        }

        public bool AltGraph
        {
            get
            {
                var keyboard = Keyboard.current;
                return keyboard != null && keyboard.rightAltKey.isPressed && keyboard.leftCtrlKey.isPressed;
            }
        }

        public WebMouseButtons Buttons
        {
            get
            {
                var buttons = WebMouseButtons.None;
                var mouse = Mouse.current;
                if (mouse == null)
                {
                    return buttons;
                }
                if (mouse.leftButton.isPressed) buttons |= WebMouseButtons.Left;
                if (mouse.rightButton.isPressed) buttons |= WebMouseButtons.Right;
                if (mouse.middleButton.isPressed) buttons |= WebMouseButtons.Middle;
                return buttons;
            }
        }

        public bool WasPointerPressed
        {
            get
            {
                var pointer = Pointer.current;
                if (pointer != null && pointer.press.wasPressedThisFrame)
                {
                    return true;
                }
                var mouse = Mouse.current;
                return mouse != null &&
                       (mouse.rightButton.wasPressedThisFrame || mouse.middleButton.wasPressedThisFrame);
            }
        }

        public bool TryGetPointer(out Vector2 position)
        {
            var pointer = Pointer.current;
            position = pointer != null ? pointer.position.ReadValue() : Vector2.zero;
            return pointer != null;
        }

        static Key ToKey(string code)
        {
            if (code.StartsWith("Key", StringComparison.Ordinal))
            {
                return Key.A + (code[3] - 'A');
            }
            if (code.StartsWith("Digit", StringComparison.Ordinal))
            {
                // The enum has 0 after 9, as the keyboard does.
                return code[5] == '0' ? Key.Digit0 : Key.Digit1 + (code[5] - '1');
            }
            if (code.StartsWith("Numpad", StringComparison.Ordinal) && char.IsDigit(code[6]))
            {
                return Key.Numpad0 + (code[6] - '0');
            }
            if (code[0] == 'F')
            {
                return Key.F1 + (int.Parse(code.Substring(1)) - 1);
            }
            switch (code)
            {
                case "ShiftLeft": return Key.LeftShift;
                case "ShiftRight": return Key.RightShift;
                case "ControlLeft": return Key.LeftCtrl;
                case "ControlRight": return Key.RightCtrl;
                case "AltLeft": return Key.LeftAlt;
                case "AltRight": return Key.RightAlt;
                case "MetaLeft": return Key.LeftMeta;
                case "MetaRight": return Key.RightMeta;
                case "Backspace": return Key.Backspace;
                case "Delete": return Key.Delete;
                case "Insert": return Key.Insert;
                case "ArrowLeft": return Key.LeftArrow;
                case "ArrowRight": return Key.RightArrow;
                case "ArrowUp": return Key.UpArrow;
                case "ArrowDown": return Key.DownArrow;
                case "Home": return Key.Home;
                case "End": return Key.End;
                case "PageUp": return Key.PageUp;
                case "PageDown": return Key.PageDown;
                case "Enter": return Key.Enter;
                case "NumpadEnter": return Key.NumpadEnter;
                case "Tab": return Key.Tab;
                case "Escape": return Key.Escape;
                case "ContextMenu": return Key.ContextMenu;
                case "Space": return Key.Space;
                case "Minus": return Key.Minus;
                case "Equal": return Key.Equals;
                case "BracketLeft": return Key.LeftBracket;
                case "BracketRight": return Key.RightBracket;
                case "Backslash": return Key.Backslash;
                case "Semicolon": return Key.Semicolon;
                case "Quote": return Key.Quote;
                case "Backquote": return Key.Backquote;
                case "Comma": return Key.Comma;
                case "Period": return Key.Period;
                case "Slash": return Key.Slash;
                case "NumpadDecimal": return Key.NumpadPeriod;
                case "NumpadDivide": return Key.NumpadDivide;
                case "NumpadMultiply": return Key.NumpadMultiply;
                case "NumpadSubtract": return Key.NumpadMinus;
                case "NumpadAdd": return Key.NumpadPlus;
                default: return Key.None;
            }
        }
    }
#else
    sealed class NoInputSource : IWebInputSource
    {
        public bool AnyKey => false;
        public bool WasKeyPressed(int key) => false;
        public bool IsKeyHeld(int key) => false;
        public string LayoutCharacter(int key, bool shift) => null;
        public string ReadText() => null;
        public WebModifiers Modifiers => WebModifiers.None;
        public bool AltGraph => false;
        public WebMouseButtons Buttons => WebMouseButtons.None;
        public bool WasPointerPressed => false;

        public bool TryGetPointer(out Vector2 position)
        {
            position = Vector2.zero;
            return false;
        }
    }
#endif
}
