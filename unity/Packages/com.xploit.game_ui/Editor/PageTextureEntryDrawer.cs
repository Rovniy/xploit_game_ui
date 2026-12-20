using UnityEditor;
using UnityEngine;

namespace Xploit.GameUI.Editor
{
    /// <summary>
    /// A line of Page Textures: the name, and the texture or the sprite. What only a
    /// texture has, the meaning of its alpha and when it is copied, is below them.
    /// </summary>
    [CustomPropertyDrawer(typeof(PageTextureEntry))]
    sealed class PageTextureEntryDrawer : PropertyDrawer
    {
        const float Gap = 4f;
        const float KindWidth = 72f;

        static readonly GUIContent s_alpha = new GUIContent("Alpha",
            "What the alpha of the texture means. Straight: sprites and imported textures. Premultiplied: a " +
            "RenderTexture that was blended into from a clear one. Opaque: it means nothing, as in the picture " +
            "of a camera.");
        static readonly GUIContent s_update = new GUIContent("Update",
            "Automatic: a RenderTexture is copied in every frame that shows it, a Texture2D when it has changed. " +
            "Manual: only when a script calls RefreshTexture, for what is drawn once or now and then.");

        static bool IsSprite(SerializedProperty entry) =>
            entry.FindPropertyRelative(nameof(PageTextureEntry.Kind)).intValue == (int)PageTextureKind.Sprite;

        public override float GetPropertyHeight(SerializedProperty property, GUIContent label)
        {
            var line = EditorGUIUtility.singleLineHeight;
            return IsSprite(property) ? line : line * 2 + EditorGUIUtility.standardVerticalSpacing;
        }

        public override void OnGUI(Rect position, SerializedProperty property, GUIContent label)
        {
            EditorGUI.BeginProperty(position, label, property);
            var indent = EditorGUI.indentLevel;
            EditorGUI.indentLevel = 0;

            var line = new Rect(position.x, position.y, position.width, EditorGUIUtility.singleLineHeight);
            var nameWidth = Mathf.Floor((line.width - KindWidth - 2 * Gap) * 0.45f);
            DrawName(new Rect(line.x, line.y, nameWidth, line.height), property);
            var kind = new Rect(line.x + nameWidth + Gap, line.y, KindWidth, line.height);
            DrawKind(kind, property);
            DrawPicture(Rect.MinMaxRect(kind.xMax + Gap, line.y, line.xMax, line.yMax), property);

            if (!IsSprite(property))
            {
                line.y += line.height + EditorGUIUtility.standardVerticalSpacing;
                var half = (line.width - Gap) / 2;
                DrawOption(new Rect(line.x, line.y, half, line.height), s_alpha,
                    property.FindPropertyRelative(nameof(PageTextureEntry.Alpha)));
                DrawOption(new Rect(line.x + half + Gap, line.y, half, line.height), s_update,
                    property.FindPropertyRelative(nameof(PageTextureEntry.Update)));
            }

            EditorGUI.indentLevel = indent;
            EditorGUI.EndProperty();
        }

        static void DrawName(Rect rect, SerializedProperty property)
        {
            var name = property.FindPropertyRelative(nameof(PageTextureEntry.Name));
            EditorGUI.PropertyField(rect, name, GUIContent.none);
            if (string.IsNullOrEmpty(name.stringValue) && !name.hasMultipleDifferentValues)
            {
                rect.xMin += 2;
                EditorGUI.LabelField(rect, "name in the page", EditorStyles.centeredGreyMiniLabel);
            }
        }

        static void DrawKind(Rect rect, SerializedProperty property)
        {
            EditorGUI.BeginChangeCheck();
            EditorGUI.PropertyField(rect, property.FindPropertyRelative(nameof(PageTextureEntry.Kind)),
                GUIContent.none);
            if (!EditorGUI.EndChangeCheck())
            {
                return;
            }
            // The other one goes, or a build would carry along what nobody sees here. A
            // picture that is imported as both stays.
            var texture = property.FindPropertyRelative(nameof(PageTextureEntry.Texture));
            var sprite = property.FindPropertyRelative(nameof(PageTextureEntry.Sprite));
            var (from, to) = IsSprite(property) ? (texture, sprite) : (sprite, texture);
            var path = AssetDatabase.GetAssetPath(from.objectReferenceValue);
            to.objectReferenceValue = IsSprite(property)
                ? AssetDatabase.LoadAssetAtPath<Sprite>(path)
                : (Object)AssetDatabase.LoadAssetAtPath<Texture>(path);
            from.objectReferenceValue = null;
        }

        static void DrawPicture(Rect rect, SerializedProperty property)
        {
            if (IsSprite(property))
            {
                EditorGUI.PropertyField(rect, property.FindPropertyRelative(nameof(PageTextureEntry.Sprite)),
                    GUIContent.none);
                return;
            }
            var texture = property.FindPropertyRelative(nameof(PageTextureEntry.Texture));
            var wasLive = texture.objectReferenceValue is RenderTexture;
            EditorGUI.BeginChangeCheck();
            EditorGUI.PropertyField(rect, texture, GUIContent.none);
            if (EditorGUI.EndChangeCheck() && !wasLive && texture.objectReferenceValue is RenderTexture)
            {
                property.FindPropertyRelative(nameof(PageTextureEntry.Alpha)).intValue = (int)PageTextureAlpha.Opaque;
            }
        }

        static void DrawOption(Rect rect, GUIContent label, SerializedProperty option)
        {
            var width = EditorGUIUtility.labelWidth;
            EditorGUIUtility.labelWidth = 50f;
            EditorGUI.PropertyField(rect, option, label);
            EditorGUIUtility.labelWidth = width;
        }
    }
}
