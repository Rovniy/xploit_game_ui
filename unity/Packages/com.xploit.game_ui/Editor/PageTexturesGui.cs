using System.Collections.Generic;
using System.Linq;
using UnityEditor;
using UnityEngine;
using UnityEngine.Rendering;

namespace Xploit.GameUI.Editor
{
    /// <summary>The list Page Textures in the Inspector of an HtmlView, which takes what is dropped on it.</summary>
    static class PageTexturesGui
    {
        static readonly List<(string Name, string State)> s_states = new List<(string, string)>();
        static bool s_statesOpen;

        public static void Draw(SerializedProperty list)
        {
            var current = Event.current;
            var type = current.type;
            var area = EditorGUILayout.BeginVertical();
            EditorGUILayout.PropertyField(list);
            EditorGUILayout.EndVertical();

            // The fields of the list have had their turn: what is dropped on one of
            // them goes there, and the rest becomes new lines. The header takes every
            // drag, to unfold, and does nothing else with it.
            var header = new Rect(area.x, area.y, area.width, EditorGUIUtility.singleLineHeight);
            if (type != EventType.DragUpdated && type != EventType.DragPerform ||
                current.type == EventType.Used && !header.Contains(current.mousePosition) ||
                !GUI.enabled || !area.Contains(current.mousePosition) ||
                list.serializedObject.isEditingMultipleObjects)
            {
                return;
            }
            var pictures = Pictures(DragAndDrop.objectReferences);
            if (pictures.Count == 0)
            {
                return;
            }
            DragAndDrop.visualMode = DragAndDropVisualMode.Copy;
            if (type == EventType.DragPerform)
            {
                DragAndDrop.AcceptDrag();
                Add(list, pictures);
                list.isExpanded = true;
            }
            current.Use();
        }

        // Textures and sprites, and for an image that is imported as sprites all of those.
        internal static List<Object> Pictures(IEnumerable<Object> dropped)
        {
            var pictures = new List<Object>();
            foreach (var thing in dropped)
            {
                if (thing is Sprite)
                {
                    pictures.Add(thing);
                }
                else if (thing is Texture texture && texture.dimension == TextureDimension.Tex2D)
                {
                    var path = AssetDatabase.GetAssetPath(texture);
                    var sprites = AssetDatabase.IsMainAsset(texture)
                        ? AssetDatabase.LoadAllAssetRepresentationsAtPath(path).Where(part => part is Sprite).ToArray()
                        : new Object[0];
                    pictures.AddRange(sprites.Length > 0 ? sprites : new[] { thing });
                }
            }
            return pictures;
        }

        internal static void Add(SerializedProperty list, List<Object> pictures)
        {
            var names = new List<string>();
            for (int i = 0; i < list.arraySize; i++)
            {
                var line = list.GetArrayElementAtIndex(i);
                names.Add(line.FindPropertyRelative(nameof(PageTextureEntry.Name)).stringValue);
            }
            foreach (var picture in pictures)
            {
                var name = ObjectNames.GetUniqueName(names.ToArray(), picture.name);
                names.Add(name);
                list.arraySize++;
                // A new element is a copy of the last one, so every field gets a value.
                var entry = list.GetArrayElementAtIndex(list.arraySize - 1);
                var isSprite = picture is Sprite;
                entry.FindPropertyRelative(nameof(PageTextureEntry.Name)).stringValue = name;
                entry.FindPropertyRelative(nameof(PageTextureEntry.Kind)).intValue =
                    (int)(isSprite ? PageTextureKind.Sprite : PageTextureKind.Texture);
                entry.FindPropertyRelative(nameof(PageTextureEntry.Texture)).objectReferenceValue =
                    isSprite ? null : picture;
                entry.FindPropertyRelative(nameof(PageTextureEntry.Sprite)).objectReferenceValue =
                    isSprite ? picture : null;
                entry.FindPropertyRelative(nameof(PageTextureEntry.Alpha)).intValue =
                    (int)(picture is RenderTexture ? PageTextureAlpha.Opaque : PageTextureAlpha.Straight);
                entry.FindPropertyRelative(nameof(PageTextureEntry.Update)).intValue = (int)PageTextureUpdate.Automatic;
            }
        }

        /// <summary>What is wrong with the list, or null.</summary>
        internal static string FindProblem(IEnumerable<PageTextureEntry> entries)
        {
            var names = new HashSet<string>();
            foreach (var entry in entries)
            {
                if (string.IsNullOrEmpty(entry.Name))
                {
                    if (entry.HasPicture)
                    {
                        var picture = entry.Kind == PageTextureKind.Sprite ? (Object)entry.Sprite : entry.Texture;
                        return $"Page Textures: \"{picture.name}\" has no name, so the page cannot show it.";
                    }
                    continue;
                }
                if (!names.Add(entry.Name))
                {
                    return $"Page Textures: there are several \"{entry.Name}\". The page shows the last one.";
                }
                if (!entry.HasPicture)
                {
                    return $"Page Textures: \"{entry.Name}\" has no picture.";
                }
                if (entry.Kind == PageTextureKind.Texture && entry.Texture.dimension != TextureDimension.Tex2D)
                {
                    return $"Page Textures: \"{entry.Name}\" is not a 2D texture.";
                }
            }
            return null;
        }

        /// <summary>While playing: every name the view has or lacks, also those a script has set.</summary>
        public static void DrawStates(HtmlView view)
        {
            view.GetPageTextures(s_states);
            if (s_states.Count == 0)
            {
                return;
            }
            var missing = s_states.Count(state => state.State == "missing");
            var title = $"Page Textures: {s_states.Count - missing}" + (missing > 0 ? $", {missing} missing" : "");
            s_statesOpen = EditorGUILayout.Foldout(s_statesOpen, title, true);
            if (!s_statesOpen)
            {
                return;
            }
            using (new EditorGUI.IndentLevelScope())
            {
                foreach (var (name, state) in s_states)
                {
                    EditorGUILayout.LabelField(name, state);
                }
            }
        }
    }
}
