# HUD sample

A complete game HUD: a health bar, an ammo counter, a minimap, two buttons, and a
request that waits on the game. The page decides how it looks; `Hud.cs` and
`Minimap.cs` decide what it means.

## Setting it up

1. Move the `StreamingAssets/UI/HUD` folder into your project at
   `Assets/StreamingAssets/UI/HUD`. The runtime only reads documents from
   `StreamingAssets`, so the page cannot reach the rest of the disk.
2. Create a `Canvas` (Screen Space — Overlay) and, inside it, an object with a
   `RawImage`, an `HtmlView` and a `WebInput`, stretched over the whole canvas.
3. On the `HtmlView`, set **Path (in StreamingAssets)** to `UI/HUD/index.html`.
4. Add `Hud.cs` to the same object, and `Minimap.cs` if you want the minimap.
5. Make sure the scene has an `EventSystem` — Unity adds one along with the
   Canvas. The inspector warns you if something is missing.

## What crosses the bridge

| Direction | Name | Meaning |
|---|---|---|
| game → page | `health` (state) | the health, a number from 0 to 100 |
| game → page | `ammo` (state) | the rounds in the magazine |
| game → page | `heading` (state) | where the player looks, in degrees clockwise from north; the minimap is visible while it is set |
| game → page | `hit` | the player was hit, with the damage |
| page → game | `inventory` | the INVENTORY button was pressed |
| page → game | `reload` (a call) | reload the weapon; resolves with the number of rounds chambered, or rejects with a reason |

What the page shows all the time is state: `Hud.cs` sets it in `Update`, which sends
nothing while the values stay the same, and the page reads it with `Unity.watch`. The
view keeps it, so the page has it again after a reload. What happens once, as a hit, is a
message.

The RELOAD button is the point of `Unity.call`: the page waits for the game to
finish and then shows either the result or why it was refused.

## The minimap

`Minimap.cs` puts a camera above the player (the main camera, or whatever you assign
to **Player**) and has it draw into a texture. The texture has the name `minimap` in the
view, and the page shows it like any image:

```html
<img src="unity:minimap">
```

The texture has no border, no round shape and no arrow: those are CSS, so you can
change them without touching the game. The map is drawn 15 times a second (**Updates Per
Second**), because each time the scene is rendered once more. The arrow is an element
of the page and turns with every frame.

Indoors, lower **Height** so that the camera is under the ceiling. With **Layers** you
choose what is on the map.

## From your own code

```csharp
var hud = GetComponent<Hud>();
hud.ApplyDamage(15);
hud.SpendRound();
```
