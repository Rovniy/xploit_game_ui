# xploit_game_ui architecture

## Layers

```
Unity C# (com.xploit.game_ui)
  HtmlView · HtmlViewManager · WebInput · WebSelectable · WebTexture · PageTexture · WebDevTools ·
  WebEvent · WebArguments · WebValue · WebJson
        │  P/Invoke (C ABI xgu_*, UTF-8, uint64 handles with a generation counter)
        ▼
xploit_game_ui.dll  (C ABI wrapper + Unity Native Plugin API entry points)
        │
        ▼
xgu_runtime (static library; knows nothing about Unity)
  ├── core     Runtime, RuntimeThread, View, ViewRegistry, HitMap, HostTexture, WarmUp, interfaces, Log,
  │            AssetLoader, Storage
  ├── html     LexborHtmlParser → DOM
  ├── dom      Node/Element/Text/Document, Serializer, EventTarget/Event, TextControl, Canvas
  ├── css      PropertyTable (one row for each longhand);
  │            Tokenizer, ValueParser, PropertyValues, Shorthands, Parser → StyleSheet; userAgent.css;
  │            RuleIndex, SelectorMatcher, MediaQuery, StyleEngine, ComputeStyle → ComputedStyle; Animator;
  │            ValueText (computed values as text)
  ├── layout   LayoutBox, LayoutEngine (boxes and Yoga nodes from the styles), GridLayout, Scrollbars
  ├── text     FontManager, InlineContent (the text of a box, shaped and in lines), ShapedTexts (what is
  │            shaped once and shown again), PlainUnicode (line breaks of plain text without ICU)
  ├── paint    Painter, BoxGeometry, ImageCache, Canvas2D
  ├── js       V8Platform, V8Runtime, DomBindings, UnityBindings, Timers, Inspector, ErrorReports
  ├── bridge   BridgeMessage, QueueBridge, StateStore
  ├── input    InputEvent, InputRouter, HitTester, SpatialNavigation
  ├── devtools DevToolsServer, WebSocket, DevToolsHub
  └── render   RenderSystem, DisplayList (SkPicture), DamageRegion, FrameMailbox, D3D12GrContext,
               D3D12TextureProvider (shared texture, or with one copy), CpuTextureProvider, ScaledImages
```

Hosts on top of `xgu_runtime`: `xploit_game_ui.dll` (Unity), `xgu_host` (a Win32 window for debugging without Unity), `xgu_cli` (headless: HTML → PNG, layout dump, JS run, benchmarks, a page for DevTools), and `xgu_tests`.

## Frame pipeline

```
HTML ──lexbor──▶ DOM ──StyleEngine──▶ ComputedStyle ──LayoutEngine──▶ LayoutBox + Yoga
   ──YGNodeCalculateLayout──▶ box frames ──Painter──▶ SkPicture (DisplayList)
   ──FrameMailbox──▶ submission thread ──SkSurface(D3D12)──▶ ID3D12Resource ──CreateExternalTexture──▶ RawImage / MeshRenderer
```

A texture of the host, `unity:name` in a page, is a placeholder of the same size in the `SkPicture`. `HostImageCanvas` puts the present contents in its place when the picture is replayed, so new contents never reach style, layout or paint: `FrameMailbox::refresh` hands out the last frame again with the texture's rectangle as the damage. `HostTextureNames` (one per view) maps names to `HostTexture` objects, which views may share.

`CpuTextureProvider` rasterises on the runtime thread, in RGBA and the right way up, and copies what changed into the buffer of the host with the bottom row first. Skia built with MSVC has no vector code for scaling a picture with mipmaps, some 60 ns for a pixel, so `ScaledImages` (one per surface) keeps the pictures of files in the size they are drawn in, in tiles of 256×64 pixels, of which only those are made that a frame needs. It holds twice the size of the surface, 16 MB at least, and more only while the last frames show more. An area of 100,000 pixels or more is divided into bands from the top down, which several threads draw at once (`FrameDrawing::bands`); none of them ends inside an element with a `backdrop-filter`, so such an element as large as the screen is drawn by one thread. The host asks for the pixels, and `xgu_view_pixels_damage` tells it where they differ from those it had before. Unity can only send a whole texture to the GPU, so `PartialUpload` in the package puts the changed places into a small texture and has the GPU copy them from there; when they do not fit into 1024×512 pixels, the whole texture goes.

Invalidation runs on per-node dirty bits: `StyleSelf`, `StyleSubtree`, `StyleClock`, `StyleChildren`, `LayoutTree`, `Layout`, `PaintSelf`, `PaintChildren`. `StyleClock` marks an element of which only a transition or an animation moved on: the result of its cascade and the keyframes resolved on top of it are kept, so such a frame matches no selector. A frame is only produced when something is dirty, an animation is running, the view has another size, a texture of the host was given or taken away, or a `ResizeObserver` has something to report; a timer that changes nothing makes none. The painter records where every box landed in device pixels and publishes the places of the boxes that moved or asked for a repaint as a `DamageRegion`, so the provider rasterises those instead of the whole surface. The region is at most eight rectangles: the picture is replayed for each, so two of them become one where that paints little more. An R-tree in the picture lets a replay skip what is outside of its rectangle. Where a box is inside a `filter`, its bounds are what the filter makes of them, so a blur or a shadow belongs to the damage. A `backdrop-filter` reads the surface around what it paints, so `DisplayList::withBackdrops` grows the damage until no such element is cut through; `FrameMailbox` applies it after joining frames.

What has not changed is not recorded again either. A box that is painted for the second time as it was is recorded into a picture of its own (`paint::KeptPicture`), and the next frames draw that with everything in it. The picture is in the coordinates of the box, so an element that moves, scrolls or fades is still drawn from it; the painter then goes through the boxes in it only to see where they are now, for the damage needs the place of each. When something inside changes, the pictures of the boxes around it are dropped, and those of its neighbours are drawn again. What is stacked in a stacking context, such as every cell of a grid with `position: relative`, is kept in runs of 32 boxes. A box is not kept when a part of it was left out because it is off the surface, when a `backdrop-filter` in it reads the page behind, or when nothing but the box itself is drawn. The pictures go when their boxes leave the surface. Those of all views take 64 MB at most, and what finds no room is recorded in every frame; 1000 boxes take some 0.2 MB. A picture inside a picture is played by `HostImageCanvas` itself, or the images in it would reach the canvas without having been replaced or scaled.

## Interfaces, and where the libraries are

Four parts are behind a virtual interface:

| Interface | Implementations |
|---|---|
| `ITextureProvider` | `render::D3D12TextureProvider`, `render::CpuTextureProvider` |
| `IAssetLoader` | `FileAssetLoader`, `NoFiles` in `ImageCache.cpp` for a page without a UI root, and one in memory in the tests of the style engine |
| `IJavaScriptRuntime` | `js::V8Runtime`. A view works without one, as a page without scripts |
| `IBridge` | `bridge::QueueBridge` |

They are in `core/interfaces`, except for `IAssetLoader`, which is in `core/AssetLoader.h`. `IJavaScriptRuntime` is not enough to put another engine in: `View` hands the document over through `js::V8Runtime::installDom`.

The HTML parser, the CSS engine, the layout engine and the painter are ordinary classes that know each other. Each library is included by few files, which is what a change of one would have to touch:

| Library | Included by |
|---|---|
| lexbor | `html/LexborHtmlParser.cpp`, which turns its tree into our own DOM |
| Yoga | `layout/LayoutBox` and `layout/LayoutEngine` |
| V8 | `js/v8` |
| Skia | `paint`, `text` and `render`; its geometry and pictures also in `core`, `input` and `dom/Canvas.h`, its encoders in the canvas bindings |

DOM listeners do not depend on the JavaScript engine: `dom::EventListener` is virtual, and `js::JsEventListener` is the one implementation that knows a JavaScript function.

## Key structures

- **DOM:** intrusive reference counting (`RefPtr<Node>`); a node holds its children in a list of strong references and its parent with a raw pointer, and knows its place in that list, which is how `nextSibling` is found. The slot for the JavaScript wrapper is in every `Node`. `Element` holds its `ComputedStyle`, its inline style, its `TextControl` or canvas context and its state bits (hover, active, focus). Its `LayoutBox` belongs to the layout tree; the element only points to it.
- **CSS:** `StyleSheet` → `RuleIndex`, bucketed by the rightmost compound selector (id > class > tag > universal). The cascade key is `(origin, @layer, specificity, order)`, with `!important` in a second pass that takes origins and layers the other way round; animations sit above the author's rules and below `!important`. `ComputedStyle` is immutable and reference counted, and a diff against the previous one decides what to invalidate. What the engine knows about a longhand is one row of `PropertyTable`: how it is parsed, applied, compared, blended and printed, and what a change of it invalidates. The table is checked at compile time; [CONTRIBUTING.md](../CONTRIBUTING.md#adding-a-css-property) says how to add a property.
- **Layout:** `LayoutBox` ↔ `YGNodeRef`. A block is a column flex container; inline content becomes an anonymous inline formatting context box with measure and baseline callbacks over `skia::textlayout::Paragraph`; atomic inlines are placeholders positioned from `getRectsForPlaceholders()`. Skia shapes the text and breaks the lines; `InlineContent::placeLines()` decides how high each line is and where its baseline sits, because skparagraph does not follow CSS there. The paragraph names its letters by the element they belong to, and `InlineContent::paint()` looks the colour of that up: another `color` is painted without a layout. Text with a `text-decoration` or a shadow in the colour of the text is shaped again. Fonts are measured in whole device pixels, like in a browser. A grid container has one Yoga leaf whose measure callback runs the grid algorithm (`layout/GridLayout.cpp`: placement, track sizing, alignment); each of its items is a Yoga root of its own, which `layoutGridItems` lays out at the size of its area. The grid asks the items for their sizes through `GridItemSizer`, and each item keeps what it answered until something inside it changes.
- **Paint:** stacking contexts (the root, positioned boxes with a z-index, `opacity < 1`, `transform`, `filter`, `backdrop-filter`, `mask`, `clip-path`). An element with effects is painted into a layer: the filter applies first, then the mask and the opacity, and the clip path cuts the result. Its backdrop goes under it beforehand. A positioned box is painted by the context it belongs to, however deep it is (`paint::stackedBoxes`). Each `LayoutBox` remembers around what area it was painted with everything in it (`paintReach`); a box that is outside the clip and has no paint bits in it or below it is left out whole, so a list of 2000 rows costs as much as the rows that show. The order is a simplified CSS 2.1 Appendix E, and hit testing walks the same geometry in reverse.
- **JavaScript:** one isolate per view; one `FunctionTemplate` per interface, chained with `Inherit`. Wrapper lifetime: the wrapper holds a **strong** reference to the node, and the node's slot holds a **weak** handle back to the wrapper. The wrappers also refer to each other the way the nodes do, up to the document, whose wrapper is held strongly: properties that a script puts on an element stay for as long as the element is in the document. Event listeners hang off the wrapper of their node and are weak on the native side, so a detached subtree goes as a whole once nothing in script refers to it, listeners that close over it included.
- **Bridge:** `BridgeMessage{kind, id, ok, name, json}`. The payload is a JSON string that the core never parses.

## Assets and security

- The UI root is a directory (`StreamingAssets` in Unity). References are URLs: `%20` and the like are decoded, and `?v=2` or `#id` at the end is ignored. File names and text files are UTF-8; a byte order mark is skipped. Every path — `<img src>`, `<script src>`, `<link href>`, `url()` in CSS, `@font-face` — is resolved relative to the document and canonicalised; a style sheet from a file turns its `url()` into `file:///` URLs relative to itself while it is loaded (`rewriteUrls`). A `data:` URL is decoded where it is and reads no file; a picture in one is cached by its URL, apart from every root. The root of the UI is the root of the URLs a page sees (`document.URL` is `file:///UI/Menu/index.html`), so a path from the root and a `file:///` URL start there. Anything that escapes the root is rejected, including drive letters, UNC paths, file URLs of another host, other URL schemes and the streams of a file (`a.txt:b`). A link or a junction inside the root is followed only when it ends inside the root: the loader compares where the opened file really is with where the root really is, and the root may itself be a link. Besides `file:` and `data:` there is one scheme, `unity:`, which names a texture the game has given to this view, and nothing else.
- Decoded images are cached by UI root and path, 256 MB of pixels at most in all, or as much as the last frames of all pages show, if that is more: each `Painter` holds the pictures of its last frame. A reload reads them anew. They are read and decoded on threads of the cache: a frame that lacks one is thrown away and recorded again when it is there. Layout needs only the size: when no thread has opened the file yet, the runtime thread reads it for that and leaves the decoding to the others. Their copies on the GPU are dropped 10 s after the last frame that showed them. Fonts from the `fonts` directory of every UI root are shared by all views of the process. Those of `@font-face` rules belong to the document (`text::DocumentFonts`), so two pages may give one name to different fonts; pages that load the same file share it in memory.
- A page gets 512 MB of JavaScript heap and 4 MB of stack. Running out of the first stops its scripts until it is loaded again, with an error in the log; running out of the second is the usual `RangeError`.
- There is no network. `fetch`, `XMLHttpRequest`, `WebSocket` and dynamic `import()` do not exist, and WebAssembly is off. With `XGU_INIT_NO_JIT` V8 runs with `--jitless` and makes no machine code of scripts.
- The only way from a script to the game is the `Unity` object (`emit`, `on`, `off`, `call`, `watch`, `state`). `Unity.call` reaches a C# function only after `RegisterFunction` or `RegisterFunctionAsync`, and `Unity.emit` only a handler added with `On`.

## Conventions

- C++20, `/W4 /permissive- /utf-8`. Parsing and loading report failures through `Result<T>` rather than exceptions, and V8 exceptions never cross the C ABI boundary. Neither does one of the standard library, for want of memory say: every function of the C ABI, but for the three that only return a constant, the render event and the plugin's entry points end in `XGU_CATCH`, which logs it and returns an error. And none may leave a function that V8 calls, because V8 stops the process after that: every binding is registered as `guarded<function>` (`js/v8/Guarded.h`), which logs it and throws an `Error` into the script. `Members` takes no function without it.
- Naming: namespace `xgu`, files `PascalCase.h/.cpp`, C ABI `xgu_snake_case`, C# `Xploit.GameUI`.
- Logging: `Log` with the levels Debug, Info, Warning and Error, prefixed `[xploit_game_ui]`. In Unity the lines wait in a queue of 4096, and `HtmlViewManager` reports them with `Debug.Log` in its `LateUpdate`. Before it starts and after it is gone they go to `IUnityLog`.
