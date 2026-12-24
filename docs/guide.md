# Building a game UI

This guide is about making the interface of a game with xploit_game_ui: how to
divide the screen into views, build the pages, connect them to the game, and keep
them fast. It names the traps that real projects fell into and what to do
instead.

Three other documents hold the details this guide leaves out:

- the [package README](../unity/Packages/com.xploit.game_ui/README.md) is the
  reference for every component and call;
- the [support matrix](css-support.md) lists what HTML, CSS and DOM the engine
  has, and every way it differs from a browser;
- [Debugging a page](devtools.md) covers the JS Console window and Chrome DevTools.

**Contents:**
[1. Plan the screens](#1-plan-the-screens) ·
[2. Set up the project](#2-set-up-the-project) ·
[3. Build the pages](#3-build-the-pages) ·
[4. Talk to the game](#4-talk-to-the-game) ·
[5. Input](#5-input) ·
[6. Layout](#6-layout) ·
[7. Pictures, fonts and textures of the game](#7-pictures-fonts-and-textures-of-the-game) ·
[8. Speed](#8-speed) ·
[9. Debugging](#9-debugging) ·
[10. Shipping](#10-shipping) ·
[11. Pages made for an older version](#11-pages-made-for-an-older-version)

## 1. Plan the screens

A view, the `HtmlView` component, is one document with a JavaScript engine,
a texture and a frame of its own. Views share no scripts and no variables. What they
can share is a state of the game and `localStorage`, see [section 4](#4-talk-to-the-game).

**One full-screen view for each layer of the interface is the usual shape.**
Put the HUD, the windows and the dialogs of a layer into one page:

- the windows share state and code;
- which window is in front is a matter of `z-index`;
- a dialog is centred by CSS, without a script ([section 6](#6-layout));
- there is one JavaScript engine to start and to keep in memory instead of many.

**Make another view** for a part that

- is shown somewhere else, on a mesh in the world, say;
- has a size or a scale of its own;
- is loaded and thrown away on its own, such as a large screen that is rarely open.

**A full-screen page does not block the world.** The empty parts of a page let
the pointer through, see [section 5](#5-input).

**To hide a view and keep what is in it**, hide its picture and pause it:

```csharp
static void SetShown(HtmlView view, bool shown)
{
    view.TargetImage.enabled = shown; // the RawImage the view draws into
    view.Paused = !shown;             // timers, animations and frames stand still
}
```

A paused view takes no input. It gives up the keyboard, a text field in it no longer
counts for `AnyTextInputFocused`, and a gamepad goes past it. When you show it again,
`view.SetFocus(id)` gives it the keyboard and the gamepad.

Disabling the component or its GameObject closes the page instead. Enabling it
again loads the document from the start.

## 2. Set up the project

1. Install the package as the [README](../README.md#quick-start) says, and put
   **Direct3D 12 first** in *Project Settings ▸ Player ▸ Other Settings ▸ Graphics
   APIs for Windows*. On every other one, Direct3D 11 for example, the CPU draws the
   pages, which is slow for anything large that moves.
2. **`StreamingAssets` is the root of the UI.** A page reads files below it and
   nothing else. A link or a junction in it that leads somewhere else is not
   followed, so let the build of the pages write into `StreamingAssets`, as in
   [With Vite](#with-vite), and do not link its output folder there. One way to
   lay it out:

   ```
   Assets/StreamingAssets/
     UI/hud/index.html, app.js, style.css
     UI/inventory/index.html, ...
     UI/img/           pictures that several pages use
     fonts/            fonts that every page finds by their family name
   ```

3. On a `Canvas`, make an object with a `RawImage`, an `HtmlView` and a
   `WebInput`, and stretch it over the whole canvas: the page is as large as the
   `RawImage`. Set the path of the document on the `HtmlView`, such as
   `UI/hud/index.html`. The scene needs an `EventSystem`. The inspector of the
   `HtmlView` warns about what is missing.
4. Input works with the Input Manager and with the Input System package, whichever
   the project uses. There is nothing to set up.

### Size and scale

At first one CSS pixel is one pixel of the screen, so a page laid out on a 1080p
screen is small on a 4K one. Lay the page out for one height and scale it with
`DevicePixelRatio`:

```csharp
const float DesignHeight = 1080f;
view.DevicePixelRatio = Screen.height / DesignHeight * uiScale; // uiScale: the player's setting, 1 by default
```

The page then sees a height of 1080 CSS pixels at every resolution, and the width
that the shape of the screen gives. The texture keeps the size of the screen, so
text stays sharp. Set the ratio again when the resolution changes. In a canvas
with a `CanvasScaler`, **Scale With Canvas** does the same by following the canvas.

With the height fixed, the width is what changes from one screen to the next, so
`@media` on the shape of the screen adapts the layout:

```css
@media (max-aspect-ratio: 4/3) { .side-panel { display: none } }  /* 4:3 and narrower */
@media (min-aspect-ratio: 21/9) { .map { width: 900px } }        /* 21:9 and wider */
```

A script asks the same with `matchMedia('(max-aspect-ratio: 4/3)')`, whose `change`
event says when the answer changes. The view knows its size and nothing about the
player: `(hover: hover)` and `(pointer: fine)` always match, and
`prefers-reduced-motion` is always `no-preference`. A game played with a gamepad or
on a touch screen sets a class on `<html>` for it.

## 3. Build the pages

The engine runs classic scripts: inline `<script>` and `<script src>`. There are
no ES modules (`type="module"`, `import`), no `fetch` and no network:
everything a page needs lies under `StreamingAssets`.

### Without a build tool

Plain HTML, CSS and JavaScript work as they are. A library goes in as the build
made for a `<script>` tag (`.global.js`, `.iife.js` or `.umd.js`); the
[support matrix](css-support.md#libraries) lists what was tried.

### With Vite

Vite works with a few settings that make one classic script and one style sheet
for each page. This was tried with Vite 8 and Vue 3.5:

```js
// build.mjs: builds one page; run it for each page
import { build } from 'vite'
import vue from '@vitejs/plugin-vue'

await build({
  configFile: false,
  base: './',                    // every URL relative to the page
  plugins: [vue()],
  build: {
    outDir: '../Unity/Assets/StreamingAssets/UI/hud',
    emptyOutDir: false,          // emptying it would delete the .meta files of Unity
    modulePreload: false,        // its helper needs ES modules
    cssCodeSplit: false,         // one style.css
    sourcemap: 'inline',         // DevTools reads only inline source maps; leave it out of a release
    rollupOptions: {
      input: 'src/hud/main.ts',  // the script, not an index.html
      output: { format: 'iife', entryFileNames: 'app.js', assetFileNames: '[name][extname]' },
    },
  },
})
```

**Seeing a change at once.** Add `watch: {}` to `build` and leave the script
running: Vite builds the page again each time a file of it is saved. In Play Mode
the view loads its page again when a file in the folder of the page, or in a folder
inside it, changes, 0.3 s after the last one, so the game shows the new build
without leaving Play Mode. What the game gave with `SetState` is there again at
once, and so are `localStorage` and `sessionStorage`; the variables of the page are
gone, as after `Reload`. A file outside that
folder, a sheet shared by several pages say, does not load the page again: press
**Reload** in the inspector. *Window ▸ Xploit ▸ Reload Pages On Change* turns it
off.

The input is the script and not an `index.html`, because Vite would put a
`<script type="module">` into the page. Write the page yourself and keep it in
`public/`, which Vite copies as it is:

```html
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<link rel="stylesheet" href="style.css">
</head>
<body>
<div id="app"></div>
<script src="app.js"></script>
</body>
</html>
```

What to know about files:

- **In CSS**, `url(./img/frame.png)` works: Vite copies the picture and writes the
  URL relative to `style.css`, or puts a picture under 4 KiB into it as a
  `data:` URL. The engine reads both.
- **In templates and scripts**, a picture that Vite imports
  (`<img src="./img/a.png">` in a template, `import a from './a.png'`) works:
  Vite copies it and writes its URL relative to the script, which the engine
  finds through `document.currentScript`.
- **`new URL('./a.png', import.meta.url)`** written by hand does not work in an
  `iife` build, in Chrome either: `import.meta` is empty there and Vite warns
  about it. Import the picture instead.
- **A path from the root**, `/img/a.png`, starts at the UI root, which is
  `StreamingAssets`, and not at the folder of the page. In Chrome it starts at
  the root of the dev server. Write paths relative to the file that names them:
  they mean the same in both.

Vue needs nothing else. Its default compiler settings work: there is no need to
turn off `hoistStatic`.

**Types and a browser mock.** The package carries three files for the web
project: *Window ▸ Xploit ▸ Copy Page Types and Browser Mock* copies them.

- `xploit-game-ui.d.ts` types the `Unity` object for TypeScript, with
  `Unity.call<T>()` for the type of an answer. Name it in the `include` of
  `tsconfig.json`.
- `unity-mock.js` stands in for `Unity` in a browser, where there is no game,
  and `unity-mock.d.ts` types it. Load it before the page's own script. In the
  game it does nothing, so it can stay in the page.

`vite` with its dev server then shows the page in Chrome, and the console plays
the game:

```js
UnityMock.send('health', 75);                      // as view.Send("health", 75)
UnityMock.on('inventory', () => console.log('!'));  // as view.On("inventory", ...)
UnityMock.handle('getAmmo', () => 30);              // as view.RegisterFunction("getAmmo", ...)
UnityMock.setState('gold', 120);                    // as view.SetState("gold", 120)
```

To have `Unity.state` and `Unity.watch` typed, declare the keys of the state:
`interface XploitUnityState { gold: number }`, inside `declare global { }` in a
module.

The mock lets the values travel as JSON and the messages arrive later, as the
bridge does, so messages that work with it work in the game.

Chrome is a browser and the engine is not. Look a CSS feature up in the
[support matrix](css-support.md) before you rely on it, and look at the page in the
game now and then.

## 4. Talk to the game

| Direction | In the page | In C# |
|---|---|---|
| the game tells the page | `Unity.on(name, (...args) => ...)` | `view.Send(name, ...args)` |
| the page tells the game | `Unity.emit(name, ...args)` | `view.On(name, e => ...)` |
| the page asks, the game answers | `await Unity.call(name, ...args)` | `view.RegisterFunction(name, args => value)`, or `RegisterFunctionAsync` for a handler that returns a `Task` or an `Awaitable` |
| the game keeps a value the page shows | `Unity.state[key]`, `Unity.watch(key, value => ...)` | `view.SetState(key, value)`, or `HtmlViewManager.SetState` for every view |

Register the handlers once, in `Awake`. A view keeps them when it loads a
document again. `On` returns an `IDisposable` that ends the subscription, for an object
that is gone before the view is.

**Keep what the page shows in the state.** A message is for what happens: a hit,
a finished quest. What the page shows all the time, the health, the gold, the
contents of the bag, is state. A view loads its document again after `Reload`,
after it was disabled and enabled, and after the graphics device was lost, and a
message sent before that is gone. A value of the state stays in the view: the
page reads it from its first script on, and nobody has to send it again.

```csharp
public sealed class HudPresenter : MonoBehaviour
{
    [SerializeField] HtmlView view;

    void Awake()
    {
        view.On("inventory", _ => OpenInventory());
        view.RegisterFunction("getAmmo", _ => ammo);
    }

    void Update()
    {
        view.SetState("health", player.Health);
    }
}
```

```js
Unity.watch('health', (health) => {
  bar.style.width = (health ?? 0) + '%';
});
```

- `Unity.watch` runs the function with the value now, and then in the next frame
  of the page after each change: once, however often the value changed in
  between, and before the animation frames of that frame. The value is
  `undefined` while the key is not set. It returns the function that stops it.
- `Unity.state.health` reads the value at once, also in the handler of a `Send`
  that came after the `SetState`.
- Setting the value that is there already costs its serialisation to JSON and
  nothing else, so `SetState` in `Update` is fine. Numbers, bools, strings and enums make
  no garbage for the collector either, also when they change, nor do lists and arrays of
  `int` or `float`, lists of strings, and dictionaries from strings to these. Other lists
  and dictionaries make an object of every item, and a `[Serializable]` type makes a new
  string, because it goes through `JsonUtility`: set such a value when it changes.
- `SetState` works before the view is created, and the view gets the value
  when it is.
- `HtmlViewManager.SetState(key, value)` gives a value to every view, the ones
  there now and the ones created later. A view's own `SetState` of the same key
  wins. `RemoveState(key)` takes a value back.
- A value is frozen, and every reader gets the same object until the game sets
  the key again. Copy it to change it. Vue takes a frozen value as it is:
  `Unity.watch('bag', (bag) => { items.value = bag; })` works with a `ref`.

**What only the page cares about goes in `localStorage`.** The tab the
player had open, the sort order of the bag, the tips already seen: `localStorage`
keeps them across reloads and runs of the game, in `localStorage.bin` in an
`XploitGameUI` folder of `Application.persistentDataPath`. All views share one
`localStorage`, as the pages of one site do, and the others hear of a change with
a `storage` event on `window`.

- What the game needs too, the volume, the key bindings, anything in a save,
  belongs to the game. Keep it in C# and give it to the page with `SetState`:
  then it is in the save and not in a file of the UI, and the page and the game
  never disagree about it.
- With save slots or several players on one machine, set
  `HtmlViewManager.LocalStorageFile` to a file in the folder of the slot before
  the pages start. `null` keeps it in memory.
- The file is written at most once a second, and when the game quits; a crash
  loses the last second. It is read and written whole, so keep it small.
- `sessionStorage` is the view's own and lasts across its reloads, until the view is
  disabled or destroyed. Nothing of it goes to disk.

**An answer that takes time** comes from `RegisterFunctionAsync`, with any `Task`
or Unity's `Awaitable`:

```csharp
view.RegisterFunctionAsync("loadSave", async args =>
{
    var save = await File.ReadAllTextAsync(PathOfSlot(args.GetInt(0)));
    return save.Length;
});
```

The promise of the page settles when the handler ends, and is rejected when it
throws. `RegisterFunction` answers at once, so it cannot take such a handler: an `async`
lambda does not compile there, and a method that returns a `Task` logs an error that
names `RegisterFunctionAsync`, and the page's promise is rejected.

`Send` to a view that is not created drops the message, with a warning in the
Console. A frame delivers up to 1024 messages of a page to C#, and the rest in
the frames after it.

**Values** travel as JSON:

- From C#: numbers, strings, booleans, enums (as their names), lists,
  dictionaries, and `[Serializable]` types through `JsonUtility`, which means
  their fields and not their properties. An anonymous type, `new { gold }`, arrives
  as `{}`, with a warning in the Console; send a dictionary.
- An array is one argument. Only an `object[]` is the list of arguments itself.
- Send 64-bit ids as strings: a JavaScript number is exact up to 2⁵³ only.
- From the page, the rules of `JSON.stringify` apply: `undefined` and functions
  in an array become `null`, and so do `NaN` and `Infinity`.
- One message carries up to 4 MB.
- Each handler of `Unity.on` gets lists and objects of its own, so it may sort them
  or keep them as its state. The values of `Unity.state` are shared, and frozen.
- Read what came with `e.Args.Get<T>(index)`, or walk it as a `WebValue`.

**Errors.** An exception in a C# function rejects the promise of `Unity.call`
with an `Error` whose `name` is the type of the exception and whose `message`
is its message; the exception itself, with its stack, goes to the Unity Console.
A call to a name that nothing is registered as rejects with a `ReferenceError`.
An error in the page appears in the Unity Console with its stack.

## 5. Input

**The player is typing.** While a text field of any page has the caret, the
game's own keys should do nothing. Ask the package, and nothing in the page needs
to keep track:

```csharp
void Update()
{
    if (HtmlViewManager.AnyTextInputFocused)
    {
        return; // the keys belong to a text field
    }
    Move();
}
```

A game that reads the Input System through actions can switch them instead.
`AnyTextInputFocusedChanged` comes at most once a frame, also when a page closes
with the caret in it:

```csharp
HtmlViewManager.AnyTextInputFocusedChanged += typing =>
{
    if (typing) gameplayActions.Disable(); else gameplayActions.Enable();
};
```

**The pointer is over the interface.** The empty parts of a page let the pointer
through to the world and to uGUI behind the view (**Pass Through Empty Areas** on
`WebInput`, on by default). `EventSystem.current.IsPointerOverGameObject()` is
then true only over what the page shows, and `view.IsPointerOverContent` asks a
single view. The page does not have to send the game where it is solid.

What counts as content is every visible element that is not
`pointer-events: none`, a transparent one too. `body` and `html` count only
when they have a background. So a full-screen layer that only holds windows has to
let the pointer through itself:

```css
.layer { position: fixed; inset: 0; pointer-events: none; }
.layer > * { pointer-events: auto; }
```

**The keyboard** goes to one view at a time: the one clicked last, the one whose page
focused a text field, or the one given it with `view.SetFocus(id)` or `WebInput.Focus()`.
While no view has it, all of them hear the keys, so hotkeys of a page work without a
click. Tab walks through the buttons and fields of the view that has the keyboard.

**Copy and paste** work in the text fields with Ctrl+C, Ctrl+X and Ctrl+V, and there is
nothing to set up. A password field gives nothing away. A button that copies a code is one
line:

```js
copyButton.onclick = () => navigator.clipboard.writeText(room.code);
```

A page that wants to look at what the player pastes, to split a key into its fields for
example, listens for `paste`. It works without a text field too:

```js
document.addEventListener('paste', (event) => {
  event.preventDefault(); // the field stays as it is
  fillKey(event.clipboardData.getData('text/plain'));
});
```

`navigator.clipboard.readText()`, for a Paste button, is rejected with a
`NotAllowedError` until the game sets `view.AllowClipboardRead = true`. The player may
have a password in the clipboard, and no browser is there to ask them. Allow it only for
pages of your own.

**Input of your own**, a VR controller for example, goes in through
`view.SendInput(...)`, `view.SetFocus(id)`, `RayToView` and `HitToView`. A gamepad
needs none of it, see below. If you read the keyboard yourself, send Ctrl+C, Ctrl+X and
Ctrl+V as keys, and the page copies and pastes with the clipboard of the system:

```csharp
var paste = WebInputEvent.Keyboard(WebInputType.KeyDown, "v", "KeyV");
paste.Modifiers = WebModifiers.Ctrl;
view.SendInput(paste);
```

### Gamepad and keyboard

**In the game, add `Web Selectable`** (`WebSelectable`) beside `WebInput` on every view
that is a menu. For uGUI the view is then a Selectable, like a Button. While it is the
selected one, the gamepad works in the page, through the EventSystem: with the Input
Manager and the Input System, and with the bindings of your project.

| The player | The page |
|---|---|
| D-pad or stick | the focus goes to the next button or field in that direction, or the list around it scrolls |
| submit (A) | the focused element is pressed: a `keydown` of `Enter` whose `code` is empty, which clicks buttons and links, and checkboxes and radio buttons too |
| cancel (B) | a `keydown` of `Escape`; the page closes its window on it |

Leave it off a HUD. A view that nobody has to press anything in would otherwise be a
neighbour of the buttons of the game, and take the gamepad from them.

**When a menu opens, give it the focus**, or the gamepad stays where it was:

```csharp
menu.SetActive(true);
view.SetFocus("play");                  // the id of the first button
view.GetComponent<WebInput>().Focus();  // or: the page focuses its button itself
```

Both select the view and give it the keyboard. The key that opened the menu does not
reach the page, so an Enter on a uGUI button does not press `play` as well. A view that is
closed gives the selection up, and one that is paused does nothing on submit or cancel;
select something of the game in both cases.

**From the page to uGUI and back.** When the page has nothing in a direction, the
selection goes on to the Selectable beside the view, a uGUI button or another view. A
step back into the view shows the element that had the focus last. The **Navigation** field
of `Web Selectable` works as on a Button. *Automatic* looks beyond the edge of the view, so
it does not find a button that lies on top of the page: name that one with *Explicit*, on
both sides. With *None* the view keeps the gamepad, which is right for a menu that covers
the screen. `view.NavigatedOut` tells the game the direction.

**The arrow keys take the same steps** as the D-pad. The page gets no `keydown` for them
then, so that one press is one step. The exception is a text field: there they are keys and
move the caret, and Tab leaves the field. Every other key goes to the page as a key, also W, A, S
and D, which the EventSystem takes for moves as well.

**Where the focus is.** Style `:focus-visible`, not `:focus`. It matches after
Tab, the arrow keys, `navigate` or `view.SetFocus`, and not after a click, so a
player with a mouse sees no ring on the button they have just clicked; a text field
matches after a click too. The engine draws no ring of its own. It only makes the default
border of a focused button or field blue, which a `border` of yours replaces.

```css
button:focus-visible { outline: 2px solid #ffd24a; outline-offset: 2px; }
```

An outline takes no room and is drawn over what comes after the element, so the
ring of an item in a list is not cut off by the next item.

**Up, down, left and right.** `navigate('down')` moves the focus to the next
button or field below the one that has it; `'up'`, `'left'` and `'right'` do the
same. The page does not have to say which button is next to which: the engine looks
at where they are on the screen, transforms included. `Web Selectable` takes this step,
and so does `view.Navigate(WebDirection.Down)` in C#. Without them nothing does. A page
that wants the arrow keys in a view without `Web Selectable` calls it itself:

```js
const directions = { ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right' };
document.addEventListener('keydown', event => {
  const direction = directions[event.key];
  if (direction && !event.target.matches(':read-write')) { // a text field needs them for the caret
    event.preventDefault();
    navigate(direction);
  }
});
```

No browser has `navigate`: a page that runs in Chrome too, with the mock, writes
`window.navigate?.(direction)`.

What to know when you lay out a screen for it:

- It finds what Tab finds: buttons, links, fields and whatever has `tabindex="0"`,
  unless it is disabled or hidden. `tabindex="-1"` leaves an element out. A `<div>`
  that only listens to `click` is not found; make it a `<button>`, which Enter clicks
  too.
- A button straight ahead comes before a nearer one that is off to the side.
- What another element covers is not found. So a window with a backdrop over the
  whole page keeps the focus to itself, and the page behind it needs no `disabled`.
  A window without a backdrop does not: the buttons beside it are in reach.
- In a list that scrolls, the next item is scrolled into view, and after the last
  one the focus leaves the list. A long text scrolls by half of its box before the
  focus goes on to the button below. A box of text with no button in it needs
  `tabindex="0"` to be reached at all.
- While nothing has the focus, the first step only shows the first button in sight.
  Call `focus()` on the one you want when a screen opens. When the focused button is
  removed, hidden or disabled, the next step starts from where it was.

**Changing where it goes.** Before each step the focused element gets a
`navbeforefocus` event, which bubbles. `event.dir` is the direction and
`event.relatedTarget` the element found, or `null`. With `preventDefault()` the page
does something else instead. A slider keeps left and right for its value (there is
no `<input type="range">`):

```js
slider.addEventListener('navbeforefocus', event => {
  const step = { left: -1, right: 1 }[event.dir];
  if (step) {
    event.preventDefault();
    setVolume(volume + step);
  }
});
```

A row of tabs is entered at the selected one, not at the nearest:

```js
document.addEventListener('navbeforefocus', event => {
  const tabs = event.relatedTarget?.closest('.tabs');
  if (tabs && !tabs.contains(event.target)) {
    event.preventDefault();
    tabs.querySelector('.selected').focus();
  }
});
```

## 6. Layout

**The root.** Give the page the whole view:

```css
html, body { margin: 0; height: 100%; overflow: hidden; }
```

**Centre a dialog with CSS.** It is then in its place in its first frame, with no
script and no measuring:

```css
.layer  { position: fixed; inset: 0; display: flex; align-items: center; justify-content: center; pointer-events: none; }
.dialog { pointer-events: auto; }
```

**A box as wide as what is in it**, a toast for example, has `width: fit-content`. Auto
margins put it in the middle, and it needs no box around it:

```css
.toast { position: fixed; left: 0; right: 0; bottom: 20px; margin: 0 auto; width: fit-content; }
```

**When a script has to know a size, use `ResizeObserver`.** Its callbacks run
after layout and before painting, and what they change is painted in the same
frame:

```js
new ResizeObserver(([entry]) => {
  const tall = entry.borderBoxSize[0].blockSize;
  dialog.style.top = (innerHeight - tall) / 2 + 'px';
}).observe(dialog);
```

Do not poll sizes with `setInterval` or `requestAnimationFrame`. Timers and
animation frames run at the start of a frame. An element that a script puts into
the page is laid out and painted at the end of that frame, before any timer can
measure it, so its first frame shows it where it stood unmeasured. A window drawn
at the top edge in its first frame and then jumping to the middle is this mistake.

**Reading a size lays the page out**, if something has changed since: `offsetHeight`,
`getBoundingClientRect()`, `clientWidth` and the rest do it, as in a browser. In a
loop, read everything first and then write; a read after each write lays the page
out each time.

**Flexbox works as in a browser.** Two things surprise people who come from
older layout engines:

- a flex item does not shrink below its content; give it `min-width: 0` or
  `min-height: 0`, or an `overflow`, to let it;
- the white space between inline elements is kept, so buttons on separate lines of
  the HTML stand about 4px apart; use a flex container with `gap`.

**A `height` in per cent needs a parent with a height of its own**, as in a browser.
Without one it is `auto`, and an empty box with `height: 100%` is not to be seen. So a
page that fills the view starts with `html, body { height: 100% }`, and the box around
the fill of a health bar has a height. A parent that is stretched by a flex row, or that
grows in a flex column, has one when the row or the column has.

**A menu that drops down below its button** needs `position: absolute` and no `top`: a
positioned box without insets stands where it would be in the flow, as in a browser. The
badge in the corner of a slot needs both, `top: 0; right: 0`.

**Scrolling.** `overflow: auto` and `scroll` scroll with the wheel, which goes on
to the box around when one reaches its end. `scrollTop`, `scrollTo` and
`scrollIntoView` work, and `scroll` is fired. The scrollbar is a thumb 4px wide
over the content, 8px under the pointer, and the player drags it with the mouse or
a finger. The standard properties style it:

```css
.inventory { overflow-y: auto; scrollbar-color: #c8a85a #00000040; scrollbar-width: thin; }
```

`scrollbar-width` is `auto`, `thin` (2px, 6px under the pointer) or `none`, and
`scrollbar-color` gives the thumb and the track. `::-webkit-scrollbar` is not read;
Chrome ignores it too where these two are set.

The pointer takes the thumb anywhere in a strip 12px wide along the edge, as long
as the thumb is. A press there scrolls and goes no further: the page gets no
`mousedown`, `mousemove`, `mouseup` or `click` until the button is up. So a
button at the very edge of a list is not clicked where the thumb is beside it; give
the list a `padding-right` of 12px when that matters. A press on the track away
from the thumb goes to the page, and does not page the list.

**Grid for inventories and screens of areas.** A grid of slots that fills
its width is one rule, with no script that counts columns:

```css
.bag  { display: grid; grid-template-columns: repeat(auto-fill, minmax(64px, 1fr)); gap: 4px; }
.bag .big { grid-column: span 2; grid-row: span 2; }
```

A screen of fixed parts gets names for its areas, and each part says where it
goes, whatever its place in the HTML:

```css
.hud  { display: grid; height: 100%; grid-template: "map . quests" 1fr "bar bar bar" 64px / 240px 1fr 300px; }
.map  { grid-area: map; }
.bar  { grid-area: bar; }
```

`repeat(auto-fill, …)` counts its columns from the width of the grid, which
is there for a grid in a block. A grid that takes its width from its content, as
`inline-grid` or in a flex row, has one repetition unless it has a `width`,
`max-width` or `min-width`; rows are counted from `height`, `max-height`
or `min-height` in the same way. Give the grid one, as in a browser.

When its size changes, a grid measures its items again: with 400 slots whose
grid changed its width every frame, layout took about 2.6 ms a frame on a
desktop CPU. So do not animate the width of a large grid. A change inside one
slot took 0.2 ms, because the grid remembers the sizes of the others.

**Decorations.** `::before` and `::after` draw a frame, a badge or an icon
without an element of their own:

```css
.slot { position: relative; }
.slot::after { content: attr(data-count); position: absolute; right: 2px; bottom: 0; }
.icon::before { content: "\f101"; font-family: "Game Icons"; }
```

They take part in layout and `:hover` as the first and the last child of their
element, and they animate, but no script finds them: a click on one goes to the
element. `content` takes strings and `attr()`; `counter()` and `url()` do not
work, so number a list from the script and put a picture in an `<img>`.

**What is not there yet**, and what to use instead:

| Missing | Instead |
|---|---|
| a percentage in `min()`, `max()` or `clamp()` | `width: 100%; max-width: 600px` for `min(100%, 600px)` |
| `float` | flexbox or grid |
| `order` | the order of the HTML, or `grid-area` in a grid |
| `subgrid`, and the `grid` shorthand | a grid inside a grid item, and `grid-template` |
| rules inside rules, `.menu { & .item { } }` | the whole selector, `.menu .item { }` |
| `@import` | a `<link>` for each sheet |
| `:has()` | a class that the script sets on the parent |
| `position: sticky` | the header outside of the box that scrolls |
| `<table>`, `<select>`, `<input type="range">` | a grid, and elements of your own with a script |
| the look of a checkbox or a radio button | a size, a border and a background of your own, and others for `:checked` |
| the default style of `<form>`, `<pre>`, `<hr>`, `<dialog>`, `<u>` and [other elements](css-support.md#html-elements) | a rule of your own; `form { display: block }` for one |
| a second animation on one element | both in one `@keyframes`, or a second element inside |
| a transition of `box-shadow` or `background-position` | the shadow on an `::after` that fades with `opacity`; `transform` |

## 7. Pictures, fonts and textures of the game

**Pictures** are PNG, JPEG or WebP, in a file or in a `data:` URL. Their paths are
relative to the document, or to the style sheet file that names them, as in a
browser. There is no SVG. An `<img>` fires `load` or `error` after the script
that set its `src`, and `new Image()` makes one that is not shown, as in a
browser.
A picture that is drawn smaller than it is uses mipmaps. Decoded pictures are kept
up to 256 MB, and those on the screen always. When these alone take more, the log
says so once for each page. The size of the file does not matter here: a picture of
1024 by 1024 pixels takes 5.6 MB, so make the files about as large as they are shown.

A page appears when its pictures are decoded, which takes about 90 ms for a
background of 1920 by 1080. Other views go on in the meantime. A page that is
already on the screen stands still until a picture that is new to it is decoded. If
a tab or a dialog of a page has large pictures, have them decoded before the player
opens it: `new Image().src = "img/map.png"` is enough, with an `onload` or an
`await img.decode()` if the page wants to know. An `<img>` with an `onload` in the HTML
of the page is different: the `load` of the window comes after it, so the page waits for
the picture, and every other view with it. Reading the `naturalWidth` of a picture that is
not on the page, as one from `new Image()`, has them wait as well when it is not decoded yet.

**Fonts.**

- The system fonts of Windows work by their names.
- `.ttf` and `.otf` files in `StreamingAssets/fonts` are found by their family
  name, by every page.
- `@font-face` with a `url()` relative to the style sheet works as well. Such a font
  is for the page that has the rule, as in a browser: another page needs the rule
  too, or the file in `StreamingAssets/fonts`.

Turn web formats such as WOFF2 into `.ttf`.

**Textures of the game**, a minimap, the icon of an item or a portrait, are shown
with `view.SetTexture("minimap", texture)` and `<img src="unity:minimap">` or
`url(unity:minimap)`. A RenderTexture stays live. See
[Textures of the game in a page](../unity/Packages/com.xploit.game_ui/README.md#textures-of-the-game-in-a-page).

**Drawing with `<canvas>`.** A chart, a radar of the stats of a hero, a route over
a minimap: what is easier to draw than to build from boxes goes on a `<canvas>`
with the `2d` context, as in a browser. The CPU draws it into a bitmap of `width`
by `height` pixels, and the frame shows that bitmap in the box of the canvas.

- Draw when the data changes, not in every `requestAnimationFrame`. A canvas
  nobody draws into costs nothing. The frame redraws only the part of the canvas
  that was drawn on, so clear and draw again just what moved: a `clearRect` of the
  whole bitmap redraws the whole canvas. On Direct3D 12 the bitmap is uploaded to
  the GPU again after any change, so keep a canvas that changes often small.
- A shadow costs as much as the shape and its blur are large. One path with a
  hundred bars casts its shadow once, a hundred `fillRect` a hundred times.
- Make the bitmap as large as the box is on the screen, or it is stretched and
  blurred, as in a browser:

  ```js
  const dpr = window.devicePixelRatio;
  canvas.width = 200 * dpr;   // the box is 200 by 120 CSS pixels
  canvas.height = 120 * dpr;
  ctx.scale(dpr, dpr);        // and the drawing is in CSS pixels
  ```

  Setting `width` or `height` clears the bitmap and the state of the context, so
  do it before drawing, and again when the ratio changes.
- Keep CSS for what CSS draws: a ring of a cooldown is a `conic-gradient`, a bar
  is a `width`. On Direct3D 12 those are drawn by the GPU.
- A shape drawn again and again, an icon or a marker, is a `Path2D`, made once,
  from SVG path data as well: `new Path2D('M 0 -8 L 6 6 L -6 6 Z')`, then
  `ctx.fill(marker)` after a `translate` to where it goes.
- Draw a picture once it has loaded, as in a browser:

  ```js
  const icons = new Image();
  icons.onload = () => drawMinimap();   // drawImage(icons, sx, sy, 16, 16, x, y, 16, 16)
  icons.src = 'img/icons.png';
  ```

  A part of a sprite sheet takes nothing from its neighbours. Set
  `imageSmoothingEnabled = false` for pixel art. A `unity:` texture cannot be
  drawn into a canvas, because the canvas is on the CPU; put an
  `<img src="unity:...">` over it instead.
- A canvas is a picture too: draw a marker once into a small canvas, then
  `drawImage` it wherever it goes, or make it a pattern with `createPattern`.
- Text is `fillText` and `strokeText`, one line each, in the `font` of the
  context, which is written as the CSS `font` shorthand. Name the family:
  `sans-serif` and the other generic families are the default font, Segoe UI.

  ```js
  ctx.font = '600 14px "Segoe UI"';
  ctx.textAlign = 'center';      // centred on x
  ctx.textBaseline = 'middle';   // and on y
  ctx.fillText(name, x, y, 80);  // squeezed to 80 if it is wider
  ```

  `measureText` gives the width and the box of the ink, to place a label or a
  frame around it. A line is shaped once and kept, so a label drawn again costs
  only its pixels.
- `getImageData` and `putImageData` read and write the pixels themselves, RGBA
  without premultiplied alpha. The bitmap is in memory, so reading it costs a
  copy, without the wait for a GPU that it can cost in a browser.
  `canvas.toDataURL()` makes a PNG of the canvas, to keep or to show in an
  `<img>`.

## 8. Speed

**A page that does not change costs nothing.** No frame is made for it. A change
costs what it touches: style, layout and painting only redo what it affects, and
only the rectangles that look different are drawn again.

**Cheap:**

- `transform` and `opacity` of an element;
- the width of a bar, the text of a counter;
- another `color`, also for the text of a whole page: nothing is laid out again.
  Text with `text-decoration`, or with a `text-shadow` that names no colour, is the
  exception;
- hover moving through a list;
- one cell of a large inventory: the others are drawn from pictures that are kept of
  them;
- many `Send` calls in one frame of the game: the page is painted at most twice for
  all of them.

**Expensive** when it runs all the time, though fine for the moment a window opens:

- anything that redraws a large area in every frame: a big panel that slides, a
  full-screen fade;
- `filter: blur()` on a large element, and `backdrop-filter`, which redraws the
  whole element;
- a large `<canvas>` cleared and drawn again in every frame, which the CPU draws;
- measuring between changes. A script that sets a style, reads `offsetHeight`,
  `getBoundingClientRect()` or `getComputedStyle()`, and goes on to the next
  element has the page laid out again for each of them. Read everything first,
  then write. A canvas `font` in `em`, `rem`, `%` or `vw` reads the layout too;
  one in `px` does not;
- many small things moving at once all over the screen. Changes that lie far apart
  are drawn on their own, in eight rectangles at most. With more of them the nearest are
  joined, so a few dozen redraw about as much as one big change.

**The first use of an effect.** On Direct3D 12 the shader for a gradient, a shadow or a
blur is compiled when a page first draws one, and that frame of the game takes 10 to
100 ms longer. Get it over with behind the loading screen:

```csharp
HtmlViewManager.WarmUp();
while (!HtmlViewManager.IsWarmedUp)
{
    bar.value = HtmlViewManager.WarmUpProgress;
    yield return null;
}
```

It takes one step in a frame and some 80 of them, a second or two in all. A step
draws a small page that needs new shaders, and a shader cannot be compiled in parts, so
some of these frames are long: one in twenty took 40 ms or more, the longest 56 to 98 ms
(24 starts on an RTX 4070 SUPER). A progress bar does not mind, an animation stutters.

A game without a loading screen sets `HtmlViewManager.WarmUpWithFirstView = true` before
its first view; the steps then run while the main menu is up, and what moves in the menu
stutters for that time. Where the CPU draws there is nothing to prepare, and
`IsWarmedUp` is true at once.

**Hidden views** should be paused, as in [section 1](#1-plan-the-screens).

**On Direct3D 11**, and on every other API but Direct3D 12, the CPU draws, and a large
animation can take longer than a whole frame of the game. What costs most there is a
large picture in a new size, and a `blur()` over a large area. A picture is scaled once
for the size it is shown in, and from then on only copied. So let a background slide, which is cheap, and not grow: with
`transform: scale()` it is scaled anew in every frame, which costs more than a hundred
times as much.

**Measure** before you change anything:

- the inspector of the `HtmlView` shows, while the game runs, what the last frame
  cost in style, layout and recording, and which area it redrew;
- `view.TryGetFrameStats(out var stats)` gives the same numbers in code, and `RasterMs`,
  the time the CPU took to draw, which is 0 on Direct3D 12;
- `xgu_cli bench page.html` measures a page without Unity (the tool is built with the
  engine, see [CONTRIBUTING.md](../CONTRIBUTING.md)), drawn by the CPU as on
  Direct3D 11; there a game draws with a quarter of the logical cores, four at most,
  which `--threads 4` stands for;
- the Profiler of Chrome DevTools shows what the scripts do.

## 9. Debugging

- **JS Console**, *Window ▸ Xploit ▸ JS Console*, shows the output of each page
  and runs JavaScript in it.
- In Play Mode a page is loaded again when a file in its folder changes; see
  *Seeing a change at once* under [With Vite](#with-vite).
- **Chrome DevTools** at `chrome://inspect` give Console, Sources with breakpoints,
  Profiler and Memory. Build with `sourcemap: 'inline'` to see your own sources.
- `console.*` and the errors of a page go to the Unity Console. A click on a line there
  shows the view it came from in the Hierarchy.
- `xgu_cli serve page.html` runs a page without Unity, for DevTools.
- In a build nobody reads the console. The window hears of every error nobody
  caught, as in a browser, so a page can hand them to the game, which writes them
  where you find them:

  ```js
  const report = error => Unity.emit('page-error', String(error?.stack ?? error));
  window.addEventListener('error', e => report(e.error));
  window.addEventListener('unhandledrejection', e => report(e.reason));
  ```

  They still go to the Unity Console. `e.preventDefault()` keeps one out of it.
- *Window ▸ Xploit ▸ Clear Local Storage* starts the pages from an empty
  `localStorage`; the editor and a build on the same machine share it.

The whole story is in [Debugging a page](devtools.md).

## 10. Shipping

- The pages go along with `StreamingAssets`, and the package adds its shaders and the
  data file of V8.
- **With Unity before 6.7, install the Visual C++ runtime with the game.** The native
  runtime and V8 need `msvcp140.dll`, `msvcp140_atomic_wait.dll`, `vcruntime140.dll` and
  `vcruntime140_1.dll`, version 14.38 or newer. Your machine has them, a player's may not:
  without them the native runtime does not load, and with older ones it does not start. No
  page is shown then, and `Player.log` has an error that names the files that are missing,
  or the version that is too old and where it lies. Let the installer run Microsoft's
  [vc_redist.x64.exe](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist)
  (on Steam, tick the Visual C++ 2022 redistributable in the settings of the app), or put
  the four files next to the `.exe` of the game. A player built by Unity 6.7 has them there
  already.
- DevTools open in a player only in a Development Build, and only when asked for
  (`WebDevTools.Start()`).
- After you update the package, restart the editor. It keeps the native runtime it has
  loaded, and shows no page until then, or warns that the versions differ.
- With *Managed Stripping Level* Medium or High a page may miss a field in the player that
  it has in the editor: Unity removes the fields of a `[Serializable]` type that no C# code
  uses. Put `[Preserve]` on such a field.
- Unity 6.7 takes the signed package only after *Accept all signed packages* in
  *Project Settings ▸ Package Manager*.
- A game that runs pages of other people, as one with mods does, can start V8 without
  its compilers: `HtmlViewManager.UseJit = false`, or `XGU_INIT_NO_JIT` in the C API. Set
  it before anything else of the package: the first view, `WarmUp` and
  `WebDevTools.Start` all start V8, for every view at once. Scripts are then interpreted
  and never become machine code, which closes the part of V8 where many of its security
  holes are found. A script that updates a list of 200 rows takes 0.27 ms instead of 0.17, and
  parsing JSON or calling the DOM hardly differs, but a long loop over numbers takes
  five times as long. `xgu_cli bench page.html --no-jit` shows what it does to a page
  of yours. [SECURITY.md](../SECURITY.md) says what else such a game has to look after.

## 11. Pages made for an older version

Code written against an older version often works round things that are fixed
since. What to drop is in this table. What a version changed, so that a page may look or
behave differently, is below it, for [0.19.0](#what-0190-changed) and
[0.18.0](#what-0180-changed).

| What the page or the game does | Not needed since | Instead |
|---|---|---|
| keeps the wrappers of every node alive, against a crash after a garbage collection | 0.11.0 | nothing |
| turns off `hoistStatic` in Vue, or avoids `<template>` and `cloneNode` | 0.11.0 | the default settings of Vue |
| measures the clickable parts of the page and sends rectangles to C# | 0.11.0 | **Pass Through Empty Areas**, `IsPointerOverGameObject()`, `view.IsPointerOverContent` |
| tells the game from the page that a text field has the focus | 0.11.0 | `HtmlViewManager.AnyTextInputFocused` |
| reads the Input System itself and repeats held keys | 0.11.0 | `WebInput`, with key repeat |
| polls `offsetHeight` or `getBoundingClientRect()` on a timer | 0.15.0 | `ResizeObserver` |
| declares the type of `Unity` itself, or writes its own stand-in for Chrome | 0.16.0 | `xploit-game-ui.d.ts` and `unity-mock.js` of the package |
| binds the path of a picture in a Vue template (`:src="'img/a.png'"`) so that Vite leaves it alone, or keeps imported pictures in `public/` | 0.16.0 | `src="./img/a.png"` and `import` |
| brings its own `URL` or `URLSearchParams` | 0.16.0 | the engine's |
| sets `assetsInlineLimit: 0` in Vite | 0.16.0 | nothing: `data:` URLs work |
| draws the focus ring with `box-shadow`, or sets a class of its own to tell the keyboard focus from a click | 0.16.0 | `outline` and `:focus-visible` |
| builds a scrollbar of its own to give it other colours or to let the player drag it | 0.16.0 | `scrollbar-color`, `scrollbar-width` and the thumb, which drags |
| adds an element only for a frame, a badge or an icon | 0.16.0 | `::before` and `::after` |
| uses padding, flexbox or a nested element where `calc(100% - 20px)` would do, or sets a size from a script for `clamp()` | 0.16.0 | `calc()` with percentages, `min()`, `max()`, `clamp()` |
| sets a class from a script, or from the game, for the size or the shape of the screen | 0.16.0 | `@media` and `matchMedia` |
| nests an element to put a picture over a gradient or over another picture | 0.16.0 | several backgrounds: `background: url(icon.png) no-repeat center, linear-gradient(...)` |
| writes a character itself in a CSS string, where `"\2022"` came out as `2022` | 0.16.0 | escapes in strings |
| keeps every style sheet in the folder of its page, or writes the `url()` in a sheet relative to the page | 0.16.0 | a sheet anywhere, with paths relative to it |
| sends its state again from `JsReady` after every load, or asks for it with `Unity.call` when the page starts | 0.16.0 | `SetState` and `Unity.watch` |
| leaves Play Mode, or presses **Reload**, after every build of the page | 0.16.0 | nothing: in Play Mode a page loads again when its files change |
| builds a grid of slots from `flex-wrap` and widths that a script computes, or nests rows of flex containers for a screen of areas | 0.16.0 | `display: grid` |
| keeps what the page remembers for itself in the game, through `Unity.call` or a message, because `localStorage` was empty after a reload | 0.17.0 | `localStorage` |
| waits for a picture with a timer, or reads `naturalWidth` again and again, because an `<img>` fired no `load` | 0.17.0 | `onload`, or `await img.decode()` |
| puts the labels of a chart over the canvas as positioned elements, because a canvas drew no text | 0.17.0 | `fillText` and `measureText` |
| writes `#ee82ee` for `violet`, or the hex of another colour name, because a declaration with the name was left out | 0.17.0 | the name |
| finds the next button for a gamepad itself and moves the focus with `SetFocus` | 0.18.0 | **Web Selectable** beside `WebInput` |
| sets a hover class from a script, or avoids `innerHTML`, because a panel blinked or fired `mouseenter` again when its content was rebuilt under the pointer | 0.18.0 | `:hover` and `mouseenter` |
| keeps rules out of `@supports` or `@layer`, because their blocks were always left out | 0.18.0 | `@supports` and `@layer` |
| makes selectors longer, or adds `!important`, so that the rules of the page win over those of a library | 0.18.0 | the library in a layer: `@layer library { }` |
| sets a class from a script while a text field is empty, for a floating label or a button that clears it | 0.18.0 | `:placeholder-shown`, with `placeholder=" "` where there is no text to show |
| gives an animation a duration of `0.001s`, because one of `0s` never applied and never ended | 0.18.0 | `animation: hide 0s 2s forwards` |
| gives the list in a window a height from a script, because `flex: 1` made nothing of it in a window with a `max-height` only | 0.18.0 | `flex: 1; overflow: auto` |
| gives a menu `top: 100%`, or measures its button, only so that it stands below the button | 0.18.0 | `position: absolute` without `top` |
| takes a `top` or a `left` back with a number or `unset`, because `auto` was `0` | 0.18.0 | `top: auto` |
| computes in a script what `min()`, `max()` or `clamp()` would give inside `transform` | 0.18.0 | the function: `transform: translateX(min(40px, 10vw))` |
| hides an `<img>` in the page to have a large picture decoded in time | 0.18.0 | `new Image().src = "img/map.png"` |
| wraps every listener in `try` and `catch` to hear of its errors | 0.18.0 | the `error` and `unhandledrejection` events of the window, see [section 9](#9-debugging) |
| copies the arguments in every handler of `Unity.on`, because another handler got the same objects | 0.18.0 | nothing |
| turns an async method into a `Task<object>` for `RegisterFunctionAsync` | 0.18.0 | the method as it is: any `Task` or `Awaitable` |
| compares a number with the last one before `SetState`, or gathers messages to send them once a frame | 0.18.0 | nothing: neither makes garbage, and the page is painted at most twice in a frame of the game |
| keeps a handler in a field only to pass it to `Off` | 0.18.0 | the `IDisposable` that `On` returns |
| compares `view.Texture` with the one of the last frame | 0.18.0 | `view.TextureChanged` |
| shows a page with all its effects behind the loading screen, so that the first blur does not stop the game | 0.18.0 | `HtmlViewManager.WarmUp()`, see [section 8](#8-speed) |
| puts a box into a flex container of its own, or makes it an `inline-block`, only so that it is as wide as its content | 0.18.0 | `width: fit-content` |
| disables `WebInput` when it pauses a view, so that the view gives up the keyboard | 0.18.0 | `view.Paused = true` |
| makes a `span` a `div` or an `inline-block` only because it has `position`, `opacity`, `filter`, `mask` or `clip-path` | 0.19.0 | the `span`; `transform`, `box-shadow` and `outline` still need `inline-block` |
| types the text of the clipboard into the page when the player presses Ctrl+V | 0.19.0 | nothing with `WebInput`; the key Ctrl+V with input of your own, see [section 5](#5-input) |
| sends a text to the game to have it copied | 0.19.0 | `navigator.clipboard.writeText(text)` |
| sets a state again a frame later, or reads `Unity.state` in a timer, because `Unity.watch` now and then kept the value before the last | 0.19.0 | nothing: `Unity.watch` always comes to the last value |

### What 0.19.0 changed

| What is different | What to do |
|---|---|
| `position`, `z-index`, `opacity`, `filter`, `backdrop-filter`, `mask` and `clip-path` count on a `span` and other inline elements; they did nothing there, or drew the element under its neighbours | look at inline elements that have them, and take the rule away where it was not wanted |
| `visibility` counts for each inline element; the one of the block around it counted for all of its text | nothing, unless a `span` has a `visibility` that did nothing |
| the line of `text-decoration: underline` stops at a button, a picture or another inline-block in the text | nothing: a browser does the same |
| Ctrl+C, Ctrl+X and Ctrl+V copy, cut and paste in the text fields | drop code of your own that pastes, or the text comes twice; `preventDefault()` on the `keydown` where a page has these keys for something else |

### What 0.18.0 changed

| What is different | What to do |
|---|---|
| a font of an `@font-face` rule is only for the page that has the rule | repeat the rule in each page, or put the file in `StreamingAssets/fonts` |
| a link or a junction in `StreamingAssets` that leads out of it is not followed; with one in `fonts/` none of the fonts there are read | build the pages into `StreamingAssets`; the log names what was not read |
| the rules inside `@supports` and `@layer` count | look at a page with a library that has them: they were always left out before |
| `top: auto` and the like are `auto` and not `0` | write `top: 0` where the box should stay at the edge |
| `:disabled` and `:enabled` match form controls only | `[disabled]` for other elements: `div[disabled]` |
| `<input type="hidden">` is not shown | take the `hidden` attribute beside it away, or leave it |
| an animation of `0s` runs, and `forwards` keeps its last keyframe | take the animation away where it was not wanted |
| `z-index: 2.5` is left out | a whole number |
| `onload` of a picture that a script makes, and the end of `decode()`, come in the frame that has the picture; `decode()` is rejected when `src` has changed since | draw or measure in the handler, not in the next timer |
| `transitionend` of properties that started together comes in the order of their names | look at `event.propertyName`, not at the count |
| the length of a colour stop counts, `linear-gradient(red 10px, blue)`, and so does a position below 0% or above 100%; a number without a unit (`red 10`) leaves the declaration out | look at gradients that have such stops: they were ignored before, or moved to the nearest end |
| content that is replaced under a resting pointer brings no second `mouseenter` | do not wait for one |
| a `height`, `min-height` or `max-height` in per cent is `auto` in a parent whose height follows from its content | give the parent a height: `html, body { height: 100% }` for a page that fills the view, where `#app { height: 100% }` alone was enough before |
| a `min-width` or `max-width` in per cent on an item of a flex row, and a `min-height` or `max-height` in per cent in a block or a column, is a share of the parent; it was one of the box around the parent | look at rows and columns with such limits: `min-width: 50%` in a row of 600px in a panel of 800px was 400px and is 300px |
| a `min-width` in per cent does not make a box wider that takes its width from its content, a tooltip for example | give the box a `width` or a `min-width` in px |
| `flex: 1`, or a `flex-basis` in per cent, in a flex column without a height, or in a row that is as wide as its content, leaves room for the content of the item; it was 0px high or wide there. `getComputedStyle` gives `0%` for the `flex-basis` of `flex: 1`, and no longer `0px` | give the column a `height`, or a `min-height`, where its items should share one; `flex: 1 1 0px; overflow: hidden` in a column for an item that should start from nothing |
| a row of a grid is as high as an item needs that has a `calc()` with per cent in it, or in a box inside it; it kept the height of the first try, which was made for the width of the view | take a height away that was given to the row for it |
| `align-self` says nothing for the child of a box that is not a flex container or a grid, nor for a box with `position: fixed`; it moved the child across, and made it as wide as its content | `display: flex; flex-direction: column` on the box around it |
| `margin: auto` in a block centres a box from left to right only, and only one with a `width` or a `max-width`; without them the box is as wide as the block. It was as wide as its content, and in the middle of the height too | `width: fit-content` for a box as wide as its content, `display: flex` on the box around it for the middle of the height |
| a `<button>` with `display: block` or `display: flex` in a block is as wide as its content; it was as wide as the block | `width: 100%` |
| `margin: auto` on an item of a grid centres it from top to bottom too; it was as high as its area | `margin: 0 auto` |
| a flex item with a `calc()` that has per cent in it does not get narrower or lower than its content, like any other item | `min-width: 0` or `min-height: 0` where it should |
| a box with `position: absolute` or `fixed` and without `top` and `bottom`, or without `left` and `right`, stands where it would be in the flow | `top: 0; left: 0` for a box that belongs in the corner |
| a box with `position: absolute` that stands in a line, after a button for example, is painted over the boxes with `position: relative` before it in that line, and takes the pointer there | nothing for a menu; a `z-index` where such a box was meant to be behind |
| `event.currentTarget` of a listener on `window` is `window`, and no longer `document` | compare it with `window` |
| `window.onerror` is called, and `true` from it keeps the error out of the Unity Console | return nothing from a handler that only reports |
| each handler of `Unity.on` gets objects of its own | share a variable, not a changed argument |
| `RegisterFunction` with a handler that returns a `Task` is an error | `RegisterFunctionAsync` |
| a paused view gives up the keyboard and the gamepad | `view.SetFocus(id)` when you show it again |
| handlers of `HtmlViewManager.Log` and `AnyTextInputFocusedChanged` do not live on to the next Play Mode session without domain reload | subscribe when the game starts |
| `HtmlViewManager.ClearLocalStorage()` does not throw when another program has the file open: the pages start empty at once, the file is emptied later | drop the `try` |
| `WebTexture.Dispose` does nothing, the texture belongs to the view | drop the call |
