# xploit_game_ui — HTML/CSS/JS as Unity game UI

This package paints an HTML/CSS/JavaScript document into a texture and hands it
to an ordinary `RawImage`. The engine is our own: lexbor parses the HTML, the CSS
cascade and the Yoga layout are ours, Skia does text and rasterising, and V8 runs
the scripts. No Gameface, no Ultralight, no embedded browser.

Full documentation: <https://github.com/Rovniy/xploit_game_ui>. Start with the guide,
[Building a game UI](https://github.com/Rovniy/xploit_game_ui/blob/main/docs/guide.md).

## Requirements

- Unity 6000.2 or newer, Windows x64.
- **Direct3D 12**, first in *Project Settings ▸ Player ▸ Other Settings ▸ Graphics
  APIs for Windows*. There the GPU draws the pages. On any other graphics API,
  Direct3D 11 for example, the package runs in a compatibility mode: everything works,
  but the CPU draws the pages and uploads them, so large animations are slow. The Console
  says so once when a game starts in this mode. Keep Direct3D 11 second if the game should also start on old and on many
  integrated GPUs, where Unity does not use Direct3D 12.
- A game built with Unity before 6.7 has to bring the **Microsoft Visual C++ runtime**,
  14.38 or newer, for players who do not have it: let the installer run
  `vc_redist.x64.exe`, or put its DLLs next to the `.exe`, see
  [Shipping](https://github.com/Rovniy/xploit_game_ui/blob/main/docs/guide.md#10-shipping).
  Unity 6.7 puts them into the build itself.
- Input works with the Input Manager and with the Input System package
  (*Project Settings ▸ Player ▸ Active Input Handling*), and with either UI input
  module on the `EventSystem`.
- Mono and IL2CPP, with any *Managed Stripping Level*. The package needs no
  `link.xml`; a type of your own may, see [Values](#values).
- Gamma and Linear colour space. In a Linear project use the package's own
  shaders: a material of your own has to undo the premultiplication before the
  texture is blended, as they do.

## Five minutes

1. Put your page at `Assets/StreamingAssets/UI/MainMenu/index.html`. Everything
   it loads has to live inside `StreamingAssets`; the runtime rejects any path
   that leaves it, through a link or a junction as well.
2. On a `Canvas`, create an object with a `RawImage`, stretch it over the whole canvas,
   and add `HtmlView` and `WebInput` to it. The page is as large as the `RawImage`.
3. In the `HtmlView` inspector set the path to `UI/MainMenu/index.html`.
4. Press Play.

A Windows x64 build needs nothing more: the pages go along with `StreamingAssets`,
and the package adds its shaders and V8's data file (`icudtl.dat`) itself.

The game and the page talk through the view:

```csharp
public sealed class Menu : MonoBehaviour
{
    [SerializeField] HtmlView view;

    void Awake() // once: the view keeps its handlers while it is disabled
    {
        view.On("play", _ => StartGame());              // page: Unity.emit("play")
        view.RegisterFunction("getBestScore", _ => 42); // page: await Unity.call("getBestScore")
    }

    void Update() => view.SetState("gold", wallet.Gold); // page: Unity.watch("gold", value => ...)
}
```

Give the page what it shows with `SetState`, and keep `Send` for what happens. A view
loads its document anew when you call `Reload`, when its GameObject is disabled and
enabled again, and after the graphics device was lost. The state is there again then; a
message sent before is not.

A complete worked example ships as **Samples → HUD** in the Package Manager.

## On a mesh

A view can also be a screen in the world: a monitor on a desk, a panel on a
wall, a curved display.

1. Create a Quad (or any mesh with UVs) and add `HtmlView` to it. The view finds
   the `MeshRenderer` on its own (or set **Target Renderer**) and draws with the
   built-in `XploitGameUI/WorldPremultiplied` shader, an unlit transparent shader
   with *Cull* and *ZWrite* switches. Turn on **Keep Material** to use a material
   of your own instead; the view then only sets **Texture Property** on it, and
   the shader has to expect premultiplied alpha.
2. Turn off **Size From Rect Transform** and set **Size** in pixels, with the
   aspect of the mesh: 1280 × 720 on a quad scaled 16 × 9.
3. For input, add `WebInput` to the same object, keep a Collider on it and put a
   `PhysicsRaycaster` on the camera; the scene needs an `EventSystem` as usual.
   A non-convex `MeshCollider` maps the hit through the mesh UVs, so the pointer
   follows the texture on any shape. Any other collider is mapped as a quad in
   the local XY plane from -0.5 to 0.5, which is what Unity's Quad is.

`HtmlView.RayToView(ray, out point)` and `HitToView(hit, out point)` do the same
mapping for input of your own, such as a VR controller ray.

## Textures of the game in a page

A minimap, an item icon or the portrait of a character is already a texture in
Unity. Give it a name and the page shows it.

**In the Inspector.** Drop textures and sprites on **Page Textures** of the `HtmlView`;
each gets a line with its name. A RenderTexture asset that is the target of a camera and
is in the list too is a live picture in the page without any code. In Play Mode, *Runtime ▸
Page Textures* shows which names the page has, shows and misses, and the list can be
edited while the game runs.

**In code**, which has the last word about a name that is also in the list:

```csharp
view.SetTexture("minimap", minimapCamera.targetTexture, PageTextureAlpha.Opaque);
view.SetTexture("items/sword", swordSprite);   // also from an atlas
view.SetTexture("portrait", portraitTexture);
```

```html
<img src="unity:minimap" width="200" height="200" style="border-radius: 50%">
<div style="background: url(unity:items/sword) center / contain no-repeat"></div>
```

It is an image like any other: `object-fit`, `border-radius`, `opacity` and
`transform` apply, its size is the size of the texture, and a script may set
`img.src = 'unity:items/' + id`. In a name, what has a meaning in a URL is escaped:
`unity:Health%20Bar`.

**A RenderTexture is live.** The page shows what is in it now, at the price of one copy
on the GPU and a redraw of that place; style, layout and scripts do not run for it.
Nothing is copied by itself while no page shows the texture or the view is paused. For one that
is drawn once or now and then, pass `PageTextureUpdate.Manual` and call
`RefreshTexture(name)` after drawing. A Texture2D is copied again after `Apply`; after
a change on the GPU alone (`Graphics.CopyTexture`, a native plugin) call
`RefreshTexture`.

**Alpha.** Sprites and imported textures have straight alpha, the default. What a camera
leaves in the alpha of its target is often not coverage, and makes holes in the picture:
use `PageTextureAlpha.Opaque`, which the list in the Inspector sets for a RenderTexture by
itself. A RenderTexture that was blended into from a clear one is
`PageTextureAlpha.Premultiplied`.

**Icons on demand.** A page with a thousand items need not have a thousand textures set.
`TextureRequested` is raised for a name that the page wants to show and nobody has set,
once per document:

```csharp
view.TextureRequested += async (v, name) => v.SetTexture(name, await LoadIcon(name));
```

The HUD sample has a minimap made this way: a camera from above draws it a few times a
second, and the page adds the round shape, the border and the arrow of the player.

The names belong to the view and stay when it loads another document or is disabled.
`RemoveTexture(name)` takes one away. The texture itself stays yours: destroy it when you
like, and the page keeps the last picture. Two views with the same texture share one
copy. Without Direct3D 12 the pixels take the way through main memory, and a live
texture is a few frames behind.

## Input

`WebInput` hands the pointer, the wheel and the keyboard to the page. On a touch screen
the finger that came down first is the mouse of the page until it lifts; a second one
does nothing, so a page has no gestures with two fingers.

**One view has the keyboard at a time**: the one clicked last, the one whose page
focused a text field, or the one given it with `view.SetFocus(id)` or `Focus()` of its
`WebInput`. A click anywhere else takes it away, and the field loses its caret. While no view has it, all of them hear the keys, so a page can
have hotkeys that work without a click. Only Tab, which walks through the page's
buttons and fields, needs a view that has the keyboard: call `Focus()` on its
`WebInput` when you open a menu that is to work without a mouse, and `Blur()` when
you are done.

**A gamepad** works in a page that has `WebSelectable` (*Xploit > Game UI > Web
Selectable*) beside `WebInput`. The view is then a Selectable of the EventSystem, with the
bindings of the project and either input system: a move takes the focus to the next button
in that direction, submit presses it, and cancel is Escape for the page. When the page has
nothing in a direction the selection goes on to the uGUI element or the view beside it, as
its **Navigation** says, and a step back returns to where the focus was. The arrow keys
take the same steps, so the page gets them as `keydown` only in a text field. Select the
view when a menu opens, with `view.SetFocus("play")` or `Focus()` on its `WebInput`. Views
without the component behave as before; leave it off a HUD.

**Typing must not walk the player.** Skip the game's own keys while a text field
has the caret:

```csharp
if (!HtmlViewManager.AnyTextInputFocused)
{
    Move();
}
```

Or switch the game's controls when it changes. `AnyTextInputFocusedChanged` comes at
most once a frame, also when a page closes with the caret in it; `view.TextInputFocusChanged`
is the same for one view:

```csharp
HtmlViewManager.AnyTextInputFocusedChanged += typing =>
{
    if (typing) gameplayActions.Disable(); else gameplayActions.Enable();
};
```

**Copy and paste** go through the clipboard of the system. Ctrl+C, Ctrl+X and Ctrl+V work in
the text fields of a page, which hears of them with `copy`, `cut` and `paste`, and
`navigator.clipboard.writeText()` copies from a script. `readText()` is rejected unless the
game sets `view.AllowClipboardRead = true`, because the player may have copied a password
elsewhere.

**The empty part of a page lets the pointer through**, to UI behind it and, by
way of `EventSystem.current.IsPointerOverGameObject()`, to the game. What counts is
an element that is visible and not `pointer-events: none`; `body` and `html` count
only with a background. Turn off **Pass Through Empty Areas** for a page that
listens for clicks there. A view on a mesh always takes the pointer.
`view.IsPointerOverContent` answers the same question from code.

## Size and scale

A view on a `RawImage` gets a texture with one texel for one screen pixel, and one
CSS pixel is one screen pixel. With a `CanvasScaler` the rest of the UI grows with
the screen and the page does not; turn on **Scale With Canvas** to make one CSS
pixel one canvas unit. **Device Pixel Ratio** is multiplied on top, and both can
change at run time.

While the scale of the object is animated, a window popping in say, the picture is
stretched; the texture gets its new size when the scale has rested for 0.2 s.

## Debugging the page

**Reload on change.** In Play Mode a view loads its page again when a file in the
folder of the page, or in a folder inside it, changes under `StreamingAssets`:
`vite build` with `watch: {}` writing there shows in the game as soon as it has
built. It waits until nothing has changed for 0.3 s, since a build writes several
files. The state given to `SetState` is there again at once. A page given to
`LoadHtml`, a file outside the folder of the page, and a file written before the
view was asked for the page, which it has already, do not load it again; nor does
anything in batch mode. *Window ▸
Xploit ▸ Reload Pages On Change* turns it off; from editor code it is
`Xploit.GameUI.Editor.LiveReload.Enabled`, kept per user.

**JS Console** (*Window ▸ Xploit ▸ JS Console*) shows the page's console output
per view and evaluates JavaScript in it the way the DevTools console does: the
value comes back formatted, a promise is awaited, and `let` can be declared again.
Up and Down walk the history; Shift+Enter starts a new line. From code, the same
thing is `await view.EvaluateAsync("document.title")`.

**Chrome DevTools.** With the *DevTools* toggle in that window on (the default), the
first view in Play Mode starts an endpoint on `127.0.0.1:9222`. Open `chrome://inspect` and the
views are listed under *Remote Target*, or press **DevTools** in the `HtmlView`
inspector. You get Console, Sources with breakpoints and stepping, Profiler and
Memory. A few things worth knowing:

- While a script is stopped at a breakpoint no view updates, because all pages share one
  JavaScript thread. The game keeps running.
- Breakpoints survive `Reload`, so to stop in code that runs while the page
  loads, set the breakpoint and press **Reload** in the inspector.
- DevTools can only fetch source maps that are inline
  (`build.sourcemap: 'inline'` in Vite); the page's files are not served.
- The Elements and Styles panels are not there: the DevTools protocol is
  answered by V8, which knows JavaScript, not our DOM.
- The endpoint listens on the loopback address only and refuses a request whose
  `Host` is anything else. In a player it starts only in a Development Build,
  and only when asked: `WebDevTools.Start()`, or `WebDevTools.AutoStart = true`
  before the first view.

`xgu_cli serve page.html` runs a page outside Unity, with the same endpoint, for
working on the page alone. It is built from the source in the repository. The whole guide, with the prompt's keys and what each
DevTools panel can do, is [docs/devtools.md](https://github.com/Rovniy/xploit_game_ui/blob/main/docs/devtools.md).

## The API

| Type | What it is for |
|---|---|
| `HtmlView` | one view: loading, state, the texture, the bridge, input |
| `HtmlViewManager` | one per process: runtime start-up, the frame, draining logs, state for every view, `localStorage` |
| `WebInput` | Unity input → the document, through uGUI events and the keyboard |
| `WebSelectable` | the view as a Selectable of the EventSystem, for a gamepad |
| `WebEvent`, `WebArguments`, `WebValue` | what arrived from the page |
| `WebJson` | serialising and parsing bridge payloads |
| `WebLogMessage` | a line from the runtime, with its level and the view that produced it |
| `WebTexture` | the view's texture and its recreation on resize; the view owns it |
| `WebFrameStats` | what the last frame of a view cost: `view.TryGetFrameStats(out var stats)` |
| `WebDevTools` | Chrome DevTools: `Start`, `Stop`, `AutoStart` |

### HtmlView

```csharp
view.Load("UI/MainMenu/index.html");   // relative to StreamingAssets
view.LoadHtml("<b>hello</b>");         // markup from memory
view.Reload();                          // also after LoadHtml
view.ExecuteJS("console.log(document.title)");

view.Send("healthChanged", 75);                       // → Unity.on
view.On("play", e => Play(e.Args.GetString(0)));      // ← Unity.emit
IDisposable s = view.On("play", OnPlay);               // s.Dispose() ends it, and so does view.Off("play", OnPlay)
view.RegisterFunction("getAmmo", _ => ammo);          // ← await Unity.call
view.RegisterFunctionAsync("loadSave", async _ => await LoadAsync());
view.UnregisterFunction("getAmmo");
view.SetState("gold", 120);                            // → Unity.state.gold, Unity.watch("gold", ...)
view.RemoveState("gold");
HtmlViewManager.SetState("gold", 120);                 // for every view, also the ones made later

view.SetTexture("minimap", renderTexture);             // <img src="unity:minimap">
view.RefreshTexture("minimap");         // after drawing into one that is set to Manual
view.RemoveTexture("minimap");

view.SendInput(WebInputEvent.Mouse(WebInputType.MouseDown, point));
view.SetFocus("search");                // also gives the view the keyboard; matches :focus-visible
view.AllowClipboardRead = true;         // navigator.clipboard.readText() works; off by default
view.Navigate(WebDirection.Down);       // the focus goes to the next element below, as `navigate('down')` in the page
view.NavigatedOut += (v, direction) => { };   // ...and there was nothing in that direction
view.Resize(1280, 720);                 // turns Size From Rect Transform off
view.Paused = true;                     // no frames, timers and input; gives up the keyboard
view.IsTextInputFocused                 // a text field has the caret
view.TextInputFocusChanged += (v, focused) => { };   // ...and when that changes
view.IsPointerOverContent               // the pointer is over something the page shows

view.DomReady    += v => { };   // the DOM is built; its scripts have mostly run by the time this comes
view.JsReady     += v => { };   // scripts have run
view.Interactive += v => { };   // the first frame has been painted
view.LoadFailed  += (v, why) => { };   // not loaded; the document before is still there
view.TextureRequested += (v, name) => { };   // the page shows unity:name, which nobody has set
view.TextureChanged   += (v, texture) => { };   // view.Texture is another one, after a resize for example; null: closed
view.Log         += m => { };   // console.* and errors from this page
```

A value of the state stays in the view: every document it loads reads it from its
first script on, and a view that is not created yet keeps it for when it is. The
watchers of the page run once a frame at most, however often the value changes, so
`SetState` in `Update` is fine: a number, a bool, a string or an enum costs no garbage, nor
do lists and arrays of `int` or `float`, lists of strings, and dictionaries from strings to
these. Any other list or dictionary makes an object of every item. A view's own value wins
over the manager's.

`RegisterFunctionAsync` takes a handler that returns a `Task`, a `Task<T>` or Unity's
`Awaitable` or `Awaitable<T>`; without a result the page gets `null`. `RegisterFunction`
refuses one: an `async` lambda does not compile there, and for a method that returns a
`Task` the Console names the function, and the page's promise is rejected.

A frame delivers up to 1024 messages of a page, and the rest in the next ones. Up to
10,000 wait in each direction, and up to 64 MB of names and values; beyond that the
oldest events are dropped, with a warning, but never a call or its answer. When these alone
fill it, the next `Unity.call` is rejected.

The events come for every load. A view remembers its document, also one loaded
from code: disabling the component closes the page, and enabling it loads the
document again from the start.

### Values

`Send` and the results of registered functions take numbers, strings, booleans,
enums (the page gets the name), `DateTime` and `Guid` (strings), lists,
dictionaries, and `[Serializable]` types through `JsonUtility`, which means their
fields and not their properties. An anonymous type, `new { gold }`, has no fields that
`JsonUtility` writes: the page gets `{}`, and the Console says so. Send a dictionary
instead. One message carries up to 4 MB.

An array is one argument: `Send("items", names)` calls the handler with one array.
Only an `object[]` stands for the list of arguments itself. Send 64-bit ids as
strings, because a JavaScript number is exact up to 2⁵³ only, and read them back
with `Get<long>` or `Get<ulong>`.

```csharp
e.Args.Get<int>(0);                 // 2.7 becomes 2
e.Args.Get<Difficulty>(1);          // "hard" or 2
e.Args.Get<List<Item>>(2);          // Item is [Serializable]
e.Args.Get<Dictionary<string, int>>(3);
e.Args.TryGet<int>(0, out var n);   // false when it is no number; "12" is one
```

With the *Managed Stripping Level* **Medium** or **High**, Unity removes from the player the
fields that no C# code reads or writes, also those of a `[Serializable]` type. The page
does not get such a field. Put `[Preserve]` of `UnityEngine.Scripting` on the field, not
on the type, which does not keep it:

```csharp
[Serializable]
public class Item
{
    public string name;             // some code reads it
    [Preserve] public int rarity;   // set in JSON, read by the page only
}
```

### localStorage

```csharp
HtmlViewManager.LocalStorageFile = Path.Combine(slotFolder, "ui.bin");   // null: in memory
HtmlViewManager.ClearLocalStorage();   // empties it, deletes the file, tells the pages
```

Every page of the game shares one `localStorage`, kept by default in
`localStorage.bin` in an `XploitGameUI` folder of `Application.persistentDataPath`.
Set `LocalStorageFile` before the pages use it: the entries of the new file replace
those in memory, and what the pages set before goes to the old file. The file is
written at most once a second after a change, and when the game quits. A
damaged file is renamed to `.broken`, with a warning. A file that another program has
open is never written over: until it can be read the pages have an empty
`localStorage` that is not saved, with an error in the console. It is tried again
every second, and then its entries come back, also in place of what the pages have set
under the same keys, with a `storage` event for each. `ClearLocalStorage` gives up what
is in such a file and never throws because of it: the pages start from nothing at once,
and the file is emptied when it can be written. Before the first view it can only leave
the file as it is, with a warning. *Window ▸ Xploit ▸ Clear Local Storage* does the same
from the editor. A page may keep 5,000,000 characters, keys included; a `setItem` beyond
that throws a `QuotaExceededError`. `sessionStorage` is each view's own, lasts across its
reloads and never goes to disk.

### Before the first page

```csharp
HtmlViewManager.UseJit = false;               // V8 interprets the scripts, for a game that shows pages of others
HtmlViewManager.WarmUp();                     // compiles the shaders of the usual effects, a step in each frame
HtmlViewManager.IsWarmedUp                    // nothing is left to do
HtmlViewManager.WarmUpProgress                // 0 to 1, for a loading bar
HtmlViewManager.WarmUpWithFirstView = true;   // or: together with the first view
```

Without the warm-up the first gradient, shadow or blur of the game costs its frame 10 to
100 ms on Direct3D 12. `UseJit` has to be set before everything that starts V8: the first
view, `WarmUp` and `WebDevTools.Start`. In the editor a change counts after a restart of
the editor.

### Pages in TypeScript and in a browser

The package's `Web~` folder, which Unity does not show, has the types of the
`Unity` object (`xploit-game-ui.d.ts`) and a stand-in for it that runs in a
browser (`unity-mock.js`, typed by `unity-mock.d.ts`). *Window ▸ Xploit ▸ Copy Page
Types and Browser Mock* copies them into a web project. With the mock, the page works
in Chrome and `UnityMock.send`, `UnityMock.on`, `UnityMock.handle` and
`UnityMock.setState` play the game; in the game it does nothing.

### Logs

Everything the page prints goes to the Unity Console by default. To route it into
your own console instead, subscribe to `HtmlViewManager.Log` and set
`HtmlViewManager.SuppressConsoleOutput`. In the editor both start anew with every Play
Mode session, also with domain reload off, so set them when the game starts.

### When the native runtime does not load

The Console, or `Player.log` of a build, has one error that begins with *No HTML view can
be shown* and names the cause: missing files of the Visual C++ runtime, missing native
libraries, or a build that is not 64-bit. `HtmlViewManager.Provider` is then
`RenderProvider.None`, and the views disable themselves. A Visual C++ runtime that is
older than 14.38 has an error of its own, with its version and its path, and no view is
shown either.

An editor that was open while the package was updated still has the old library. An error
says that no page is shown until you restart the editor, or, when the files were replaced
in place, a warning names both versions.

## Limits

HTML, CSS and DOM support is deliberately scoped to what game UI needs. The full
matrix, and every documented difference from a browser, is in
[docs/css-support.md](https://github.com/Rovniy/xploit_game_ui/blob/main/docs/css-support.md).
The short version:

- flexbox, grid, block and inline are there, and so are custom properties, `calc()`,
  `@media` and `@layer`; **`float` is not**;
- `transition`, `@keyframes` and `animation` work, as do gradients, shadows,
  transforms, `filter`, `mask` and `clip-path`;
- `backdrop-filter` blurs what the page has painted, **not the game behind it**;
- there is no network — `fetch`, `XMLHttpRequest` and ES modules do not exist;
- JavaScript cannot read files, and cannot reach native code except through the
  bridge functions you register explicitly.
