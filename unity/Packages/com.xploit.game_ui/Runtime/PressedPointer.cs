using System.Collections.Generic;
using UnityEngine.EventSystems;

namespace Xploit.GameUI
{
    /// <summary>
    /// Which pointer the page follows while several are down. The page has one mouse, so the
    /// pointer that pressed first has it until it lets go: a second finger neither moves it
    /// nor releases what the first one holds. All buttons of the mouse are one pointer.
    /// </summary>
    internal sealed class PressedPointer
    {
        const int None = int.MinValue;
        const int Mouse = -1;

        int m_pressed = None;
        EventSystem m_pressedIn;
        // Came down while another one had the page, and is not up yet. They stay without
        // effect when that one is gone, as in a browser.
        readonly List<int> m_ignored = new List<int>();

        // The StandaloneInputModule gives each button of the mouse an id: -1, -2, -3.
        static int IdOf(PointerEventData pointer) => pointer.pointerId < 0 ? Mouse : pointer.pointerId;

        /// <summary>A pointer came down; false when the page follows another one.</summary>
        public bool Press(PointerEventData pointer)
        {
            var id = IdOf(pointer);
            m_ignored.Remove(id); // ids are used again, and its release may never have come
            if (m_pressed != None && m_pressed != id)
            {
                m_ignored.Add(id);
                return false;
            }
            m_pressed = id;
            m_pressedIn = EventSystem.current;
            return true;
        }

        /// <summary>Whether the page follows this pointer: the one that is down, or any that hovers.</summary>
        public bool Follows(PointerEventData pointer)
        {
            var id = IdOf(pointer);
            return m_pressed == None ? !m_ignored.Contains(id) : m_pressed == id;
        }

        /// <summary>A pointer went up, or one button of the mouse; false when the page does not follow it.</summary>
        public bool Release(PointerEventData pointer, bool last)
        {
            var follows = Follows(pointer);
            m_ignored.Remove(IdOf(pointer));
            if (follows && last)
            {
                m_pressed = None;
            }
            return follows;
        }

        /// <summary>
        /// True while a pointer is down whose release cannot come any more, because the
        /// EventSystem that would report it was switched off.
        /// </summary>
        public bool IsLost => m_pressed != None && EventSystem.current != m_pressedIn;

        public void Clear()
        {
            m_pressed = None;
            m_pressedIn = null;
            m_ignored.Clear();
        }
    }
}
