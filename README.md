<div align="center">

# xploit_game_ui

**Build your game's UI with HTML, CSS and JavaScript. Render it on the GPU, inside Unity, at zero cost when nothing moves.**

[![CI](https://github.com/Rovniy/xploit_game_ui/actions/workflows/ci.yml/badge.svg)](https://github.com/Rovniy/xploit_game_ui/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![Unity](https://img.shields.io/badge/Unity-6000.2%2B-black.svg)](https://unity.com)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64%20%C2%B7%20D3D12-lightgrey.svg)](#requirements)

[What it is](#what-it-is) · [Quick start](#quick-start) · [Guide](docs/guide.md) · [What works](#what-works) · [What it deliberately does not do](#what-it-deliberately-does-not-do) · [Building](#building-from-source) · [Docs](#documentation)

</div>

---

## What it is

Game UI is the part of a game that changes the most and is the most painful to
build. Menus, HUDs, inventories, settings screens, shops — all of it is layout,
text, state and animation, which is exactly what the web stack has spent thirty
years getting good at. Unity's own UI systems are fine, but iterating on them
means recompiling, reopening, reclicking.

`xploit_game_ui` lets you write that UI as an ordinary web page and drop it into
Unity as a texture:

```html
<div class="hud">
  <div class="health"><div id="bar" style="width: 75%"></div></div>
  <button id="inventory">Inventory</button>
</div>
```

```js
document.getElementById('inventory').addEventListener('click', () => Unity.emit('inventory'));
const bar = document.getElementById('bar');
Unity.watch('health', v => bar.style.width = (v ?? 0) + '%');
Unity.call('getAmmo').then(ammo => { document.title = ammo + ' rounds'; });
```

```csharp
view.Load("UI/HUD/index.html");
view.On("inventory", e => OpenInventory());
view.RegisterFunction("getAmmo", _ => ammo);
view.SetState("health", 75f);   // in Update as well: a value that has not changed is not sent
```

That is the whole integration. Edit the CSS and save it: in Play Mode the view loads the
page again.

### It is not a browser

This is the part that matters. Embedding Chromium into a game means a second
process tree, a hundred megabytes, a networking stack you did not ask for and a
frame budget you do not control.

`xploit_game_ui` is a **game UI runtime** assembled out of open-source parts that
each do one job well:

| | |
|---|---|
| **[lexbor](https://github.com/lexbor/lexbor)** | HTML5 parsing |
| **[V8](https://github.com/v8/v8)** | JavaScript, the same engine as Chrome |
| **[Yoga](https://github.com/facebook/yoga)** | flexbox layout |
| **[Skia](https://github.com/google/skia)** | text shaping and GPU painting, the same engine as Chrome |

The DOM, the CSS cascade, grid layout and the paint order are ours, about 50,000 lines
of C++20 with everything around them, so that every millisecond stays accountable.
It runs in-process, on Unity's own D3D12 device, with no copy between Skia and
the texture your `RawImage` samples (in a project with the Linear colour space,
one GPU copy of what changed).

No Gameface, no Ultralight, no Vuplex, no commercial WebView SDK. Apache-2.0,
and every dependency is permissively licensed — see
[THIRD-PARTY-NOTICES](docs/THIRD-PARTY-NOTICES.md).

### It costs nothing when nothing changes

A UI that is just sitting there should not burn a frame budget. The runtime
produces a frame only when something actually changed, and redraws only the
places that changed — computed from where each box landed last frame. Two small
changes in opposite corners cost two small redraws, not the whole screen.

The cost depends on what changes and on the size of the page: style and layout look
at every element, painting only at what is in the changed places. Below is the
median frame of the pages in [native/tests/bench](native/tests/bench) on a desktop
processor, at 1280×720 and with the software rasteriser: script, style, layout,
painting and rasterising together. The small page is a HUD of about 90 elements or a
list of 50 rows, the large one a list of 1000 rows, which is 4000 elements:

| What changes in every frame | Small page | 1000 rows |
|---|---|---|
| Nothing: an idle menu, or a script that sets what is already there | **0.001 ms**, and no frame is published | the same |
| `transform` of one element | **0.05 ms** | **0.3 ms** |
| The width of a health bar | **0.15 ms** | |
| The text of a counter | **0.1 ms** | **1.2 ms** |
| Hover moving through a list | **0.1 ms** | **0.5 ms** |
| A class on `<body>` that gives every row another colour | **1.1 ms** | **5 ms** |
| The whole list, made again with `innerHTML` | **1.9 ms** | **29 ms** |

`tools/bench.ps1` measures them and checks them against budgets, as CI does.

---

## Quick start

1. **Install the package.** Grab `com.xploit.game_ui-<version>.tgz` from the
   [latest release](https://github.com/Rovniy/xploit_game_ui/releases), then in Unity:
   *Window → Package Manager → + → Install package from tarball…*

   The tarball already contains the prebuilt native runtime, so there is nothing
   to compile. Unity 6.7 and newer only take packages of Unity, the Asset Store and
   your own organization by default: choose *Accept all signed packages* in *Project
   Settings ▸ Package Manager* first, and *Install Anyway* when it asks.

2. **Put your page under StreamingAssets.** Everything the page can read lives
   under one root, and nothing outside it is reachable:

   ```
   Assets/StreamingAssets/UI/HUD/
     index.html
     style.css
     app.js
   ```

3. **Add the view.** Put a `RawImage` on a Canvas, stretch it over the whole Canvas,
   add an `HtmlView` component next to it, and set *Path* to `UI/HUD/index.html`. Add `WebInput` if the page
   should respond to the mouse and the keyboard. To put the page on a screen in
   the world instead, add `HtmlView` to a mesh (a Quad, say) — see
   [On a mesh](unity/Packages/com.xploit.game_ui/README.md#on-a-mesh).

4. **Talk to it** from C#, with the four calls shown above: `Load`, `On`,
   `RegisterFunction`, `SetState`. The view keeps the state, so the page finds it
   there after every load.

A complete working HUD — page, game scripts, a live minimap and the bridge between
them — ships as a package sample: *Package Manager → xploit_game_ui → Samples → HUD → Import*.

Then read **[Building a game UI](docs/guide.md)**: how to divide the screen into
views, build the pages with Vite, talk to the game, handle input, and keep it fast.

---

## What works

A short version of the [full support matrix](docs/css-support.md), which also says what
is missing and what differs from a browser.

**Layout** — flexbox (`flex-direction`, `wrap`, `justify-*`, `align-*`, `gap`,
`flex-grow/shrink/basis`), grid (`fr`, `minmax()`, `repeat(auto-fill)`, named areas and
lines, auto-placement), block, inline, inline-block, `position` static /
relative / absolute / fixed, `z-index` with real CSS 2.1 stacking contexts,
`box-sizing`, percentages, `em`/`rem`/`vw`/`vh`.

**Painting** — backgrounds, images (PNG/JPEG/WebP, also as `data:` URLs), live Unity
textures and sprites
([`<img src="unity:minimap">`](unity/Packages/com.xploit.game_ui/README.md#textures-of-the-game-in-a-page)),
linear, radial and conic gradients, borders, `border-radius`, `box-shadow`, `outline`, `opacity`,
`transform`, `filter`, `mask`, `clip-path`, `overflow` with clipping and wheel scrolling,
`::before` and `::after`.
`backdrop-filter` works on what the page itself paints. `<canvas>` with the `2d` context: paths,
arcs and curves, `Path2D`, gradients, patterns, pictures, text, transformations, clipping,
line styles and dashes, shadows and composite operations, `getImageData` and `toDataURL`,
drawn by the CPU.

**Text** — real shaping through HarfBuzz and ICU, so scripts that need it get it.
System fonts plus your own `@font-face` files, `line-height`, `text-align`,
`letter-spacing`, `text-decoration`, `text-transform`, `white-space`, and
`text-overflow: ellipsis`.

**Interaction** — the full mouse event set with `hover`/`active`/`focus` states,
keyboard events, focus and Tab order, moving the focus up, down, left and right with a
gamepad, checkboxes, radio buttons and labels, and editable `<input>` and `<textarea>`
with selection, caret placement, copy and paste, and password masking.

**Styling** — custom properties and `var()`, `calc()`, `min()`, `max()`, `clamp()`,
`@media`, `@supports`, `@layer`, `:nth-child()`, `:not()`, `:is()`, sibling and attribute
selectors, styles added and edited at run time.

**Animation** — `transition` and `@keyframes` with the standard easings and
`cubic-bezier()`, driven on the game's frame clock.

**Script** — V8, with the DOM API you would expect (`querySelector`,
`classList`, `style`, `<template>`, `addEventListener`, `getBoundingClientRect`,
`scrollTop`, `ResizeObserver`, `URL`, `window.onerror`), `setTimeout`,
`requestAnimationFrame`, a `localStorage` that the game keeps in a file, and `console.*`
wired into the Unity Console. Vue, petite-vue and Preact
[run on it](docs/css-support.md#libraries).

**The bridge** — `Unity.emit` / `Unity.on` from the page, `view.On` / `view.Send`
from C#, and `Unity.call` ↔ `RegisterFunction` for request/response, or
`RegisterFunctionAsync` for a handler that returns a `Task` or an `Awaitable`. State that the game keeps for a page,
`view.SetState` ↔ `Unity.state` and `Unity.watch`, which the page reads again after
every reload.

## What it deliberately does not do

Being explicit about this is more useful than a longer feature list.

- **No network.** There is no `fetch`, no `XMLHttpRequest`, no `WebSocket` and
  no dynamic `import()`. UI ships with the game.
- **No filesystem access from script.** Every path resolves inside the UI root; drive
  letters, UNC paths, other URL schemes, `..` escapes and links that lead out of the root
  are rejected. The only way from the page to the game is the `Unity` object, and a C#
  function is callable only after you register it.
- **No `float`.** Flexbox and grid do what it was used for.
- **No `<table>`, `<select>`, `<video>` or `<iframe>`**, and no `<input type="range">`.
- **Chrome DevTools for JavaScript only.** Console, breakpoints, profiler and
  memory work through V8's inspector; there is no Elements or Styles panel.
- **World-space UI on a mesh** maps the pointer through the mesh UVs, so it
  follows the texture on any mesh with a non-convex `MeshCollider`; with any
  other collider the object is treated as a flat quad.
- **Made for Direct3D 12 on Windows x64.** There the GPU draws the pages. On
  any other graphics API, Direct3D 11 for example, the package runs in a compatibility
  mode: everything works, but the CPU draws the pages and uploads them. A large animation
  can take longer than a whole frame of the game there, and no speed is promised. The Unity Console says
  so once when a game starts in this mode.

## Requirements

- Unity 6000.2 or newer, with Direct3D 12 first in *Project Settings ▸ Player ▸
  Other Settings ▸ Graphics APIs for Windows*. Keep Direct3D 11 second if the
  game should also start on old and on many integrated GPUs, where Unity does not
  use Direct3D 12
- Windows 11 x64
- For players of a game built with Unity before 6.7: the Microsoft Visual C++ runtime,
  14.38 or newer, see [Shipping](docs/guide.md#10-shipping). Unity 6.7 puts it into the
  build
- The Input Manager or the Input System package, whichever the project uses

**What is tested.** CI runs the native tests for every pull request. The tests inside
Unity need a GPU and run by hand before a release, in the version of the Sandbox project,
6000.5. Other versions from 6000.2 on are meant to work, but no test runs in them: if
one does not, please [open an issue](https://github.com/Rovniy/xploit_game_ui/issues).
There is no branch for a Unity LTS version and none for an older release of the
package. Fixes go into the latest release.

To build from source you also need Visual Studio 2022 or 2026 with the
"Desktop development with C++" workload, which supplies the CMake, Ninja and
vcpkg the build uses.

---

## Building from source

```powershell
.\tools\fetch-unity-headers.ps1   # optional: pin the Unity plugin headers to one editor
.\tools\build.ps1                 # configure, build, run the tests, copy the DLL into the package
```

The first build compiles Skia through vcpkg, which takes 30–60 minutes. The
result is cached in `build/vcpkg-cache`, so later builds take minutes.

The Unity Native Plugin API headers ship with the Unity Editor under the Unity
Companion License and are **not** redistributed here. CMake finds them in any
Unity Hub installation by itself; without them the core, the tests and the
command-line tools still build, and only `xploit_game_ui.dll` is skipped.

### Working without Unity

The runtime has two hosts that need no editor at all, which is how most of the
engine gets developed:

```powershell
$bin = ".\native\out\x64-windows-release\bin"

& $bin\xgu_cli.exe render page.html out.png --width 800 --height 500  # page → PNG
& $bin\xgu_cli.exe layout page.html --width 800 --height 600          # box tree → JSON
& $bin\xgu_cli.exe js script.js                                       # run JS, console.* to stdout
& $bin\xgu_cli.exe bench page.html --frames 300                       # per-phase frame cost
& $bin\xgu_cli.exe serve page.html                                    # run it for Chrome DevTools

& $bin\xgu_host.exe page.html                      # the page in a window, drawn with D3D12
& $bin\xgu_host.exe page.html --screenshot out.png # the same, read back to PNG
& $bin\xgu_host.exe page.html --bench 300          # what painting it costs the render thread
```

### Tests

```powershell
cd native
ctest --preset x64-windows-release --output-on-failure -j
cd ..
```

More than a thousand native tests, including golden image comparisons; `-j` runs them
side by side. Set `XGU_UPDATE_GOLDEN=1` to regenerate the reference images; on a mismatch a test writes
`<name>.actual.png` and `<name>.diff.png` into the build directory.

The Unity PlayMode suite runs against a real D3D12 device:

```powershell
& "<Unity>\Editor\Unity.exe" -batchmode -force-d3d12 -projectPath .\unity\Sandbox `
    -runTests -testPlatform PlayMode -testResults .\build\test-results.xml -logFile .\build\editor.log
```

---

## Repository layout

```
native/   the C++20 runtime (CMake + vcpkg): core, Skia/D3D12 rendering, the C ABI,
          the Unity plugin, xgu_host, xgu_cli and the tests
unity/    Packages/com.xploit.game_ui — the UPM package (C# API + DLL)
          Sandbox — a Unity 6000.5 project used for the PlayMode tests
docs/     the guide, the support matrix, debugging, architecture, threading, licences
tools/    build.ps1, bench.ps1, package.ps1, fetch-unity-headers.ps1
```

## Documentation

| | |
|---|---|
| [Building a game UI](docs/guide.md) | the guide: screens and views, building pages with Vite, the bridge, input, layout, speed, shipping |
| [HTML / CSS / DOM support matrix](docs/css-support.md) | what works, and every documented deviation from a browser |
| [Architecture](docs/architecture.md) | layers, the frame pipeline, the interfaces, where each library is used |
| [Threading model](docs/threading.md) | which thread does what, and what crosses between them |
| [Debugging a page](docs/devtools.md) | the JS Console window and Chrome DevTools: how to open them and what they can do |
| [ADR-0001](docs/ADR-0001-stack.md) | why this stack, what was rejected, and the spike results |
| [Third-party notices](docs/THIRD-PARTY-NOTICES.md) | every dependency with its licence |

## Contributing

Issues and pull requests are welcome — see [CONTRIBUTING.md](CONTRIBUTING.md) for
how to set up a build, and [SECURITY.md](SECURITY.md) for reporting a
vulnerability privately. Participation is covered by the
[Code of Conduct](CODE_OF_CONDUCT.md).

## Licence

[Apache-2.0](LICENSE). See [NOTICE](NOTICE) and
[docs/THIRD-PARTY-NOTICES.md](docs/THIRD-PARTY-NOTICES.md) for the dependencies.

> The goal was never to build a second Chrome. It was to build a fast, embeddable
> and controllable game UI runtime out of open-source parts.
