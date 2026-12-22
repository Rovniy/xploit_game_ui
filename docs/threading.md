# xploit_game_ui threading model

## Threads

| Thread | Owner | What it does | What it must not do |
|---|---|---|---|
| Unity main thread | Unity | The C# `HtmlView` API; feeding input (`WebInput`); `HtmlViewManager.LateUpdate()` sends the keyboard, ticks the runtime (`xgu_tick`), drains the native→C# queue (`xgu_view_poll_message`) and calls user handlers; creates external textures | Anything heavy — no layout and no JavaScript here |
| Runtime thread | `xploit_game_ui.dll`, one per process, with a 16 MB stack because style, layout, paint and script recurse with the depth of the page | Takes everything that is queued: incoming messages, input → DOM events, then the tick: timers and `requestAnimationFrame`, V8 microtask checkpoint. After that, once per view that was touched: style → layout → `ResizeObserver` callbacks, with layout again after each round → paint → publish a `DisplayList`. Decodes an image only for a script that waits for it | Calling the Unity API; touching `GrDirectContext` |
| Unity submission thread | Unity (plugin events `XGU_EVT_PAINT`, `XGU_EVT_TEXTURE`, `XGU_EVT_WARM_UP` and `XGU_EVT_GC`, mode `kUnityD3D12GraphicsQueueAccess_Allow`) | Creates `GrDirectContext` lazily, replays the `SkPicture` into the surface, `flush(kPresent)`, `submit`, and releases deferred GPU resources once the frame fence passes | Anything other than Skia GPU work and D3D12 |
| Picture threads | `ImageCache`, one for every four logical cores, four at most, started by the first picture | Read and decode the images of the pages (`SkCodec` → raster `SkImage` with mipmaps), then have the runtime thread look which views waited for them | Touching a page |
| Watchdog | `RuntimeThread` | Logs a warning when one task has kept the runtime thread busy for five seconds (not at a breakpoint) | Anything else |
| V8 workers | V8, one for every two logical cores, four at most, for all views together | Compile hot functions and mark, sweep and evacuate the heaps beside the page | Running script or calling into the engine |
| DevTools server | `DevToolsServer`, only while started | Accepts on 127.0.0.1, parses HTTP and WebSocket frames, queues protocol messages in `DevToolsHub`, and writes what the inspectors queue for the clients; a client that stops reading is dropped | Entering an isolate; everything it receives is handled on the runtime thread |

The "JavaScript thread" is the runtime thread: the DOM API has to be synchronous from script, so the V8 isolate — one per view — is only ever entered there.

## What crosses a thread boundary

- **Main → runtime:** `BridgeMessage` (Send/Reply/ExecuteJS/Load/Resize), `XguInputEvent`, `tick`. Mutex-guarded `std::deque` queues. A `MouseMove` replaces the one queued right before it, and never moves past another event. Messages wait in the bridge of their view, with one task at most to deliver all of them.
- **Runtime → main:** `BridgeMessage` (Emit/Call/Log/Lifecycle). The queue is capped at 10k messages, as is the one in the other direction; on overflow the oldest events and logs are dropped, with a warning, never `Call` or `Reply`. C# takes up to 1024 messages of a view per frame, so a page that answers every event cannot hold the main thread.
- **Runtime → submission:** `DisplayList{ sk_sp<SkPicture>, dirtyRect, frameId }`, an immutable object in a last-one-wins slot, one slot per view. `SkPicture` is reference counted, so a frame that is superseded before it is shown costs nothing to drop.
- **Runtime → main, without waiting:** atomics and one small snapshot that the main thread may ask about every frame: the view state, `xgu_view_load_status`, `xgu_view_js_available`, `xgu_view_is_text_input_focused`, and the rectangles behind `xgu_view_hit_test` (`HitMap`), rebuilt by every frame that moves a box or changes who takes the pointer.
- **Submission → main:** status flags only (`xgu_view_status`: `TEXTURE_READY`, `TEXTURE_RECREATED`, `DEVICE_LOST`, `PIXELS_READY`) plus the native texture pointer, which C# polls in `LateUpdate()`. The pointer has a lock of its own, held only to copy it, so asking for it does not wait for a frame that is being painted.
- **Main → submission, textures of the host:** C# copies its picture into the plugin's `ID3D12Resource` with ordinary Unity commands and issues `XGU_EVT_TEXTURE` right behind them, then `XGU_EVT_PAINT` for each view that shows the texture. The event, not a call from the main thread, makes the mailboxes repaint: a frame painted after it is submitted after the copy. The CPU provider gets pixels instead (`xgu_texture_set_pixels`), which the runtime thread takes over and paints.

- **DevTools → runtime:** protocol messages, queued in `DevToolsHub` and handed to the runtime thread with a posted task; the single-threaded runtime takes them on `tick`. **Runtime → DevTools:** inspector responses, queued for the server thread to write, or queued for `xgu_devtools_poll` for the host's own session.

### A script stopped at a breakpoint

V8 calls `Inspector::runMessageLoopOnPause` on the runtime thread, which then waits in `DevToolsHub::waitAndDrain` for that view's DevTools messages instead of its task loop. Until the script resumes, no view is ticked and no other task runs; the Unity main thread is not affected, because it never waits for the runtime thread. Closing the last debugging session resumes the script, which is why `xgu_devtools_stop` comes before destroying views (quitting, domain reload), and `xgu_shutdown` stops DevTools first.

- **localStorage:** one `LocalStorage` for the process, under a mutex of its own, which pages take on the runtime thread and the host's `xgu_*_local_storage*` calls on any thread. A change queues a `StorageChange` for every other view, which that view turns into a `storage` event in its next frame. The file is written at most once a second. The runtime thread starts that at the end of a tick, and a thread of its own takes a copy of the entries under the mutex and writes it without, because getting it onto the disk takes longer than a frame may. `xgu_flush_local_storage`, `xgu_views_destroy_all` and `xgu_shutdown` write on the caller's thread and return when nothing is being written any more.

Nothing else crosses: DOM nodes, `ComputedStyle`, `LayoutBox` and every V8 object live on the runtime thread alone.

## Frame pacing

The runtime thread sleeps on a condition variable and wakes on `xgu_tick(time)` from Unity's `LateUpdate()`, or when a message arrives. One tick is one runtime frame for every view, and several ticks that arrive before the thread runs are coalesced. Tasks only mark the views they touched; each marked view is painted once, when the queue is empty. A message, an input event, `xgu_view_set_focus` or `xgu_view_navigate` is handled as soon as the thread is free. The first one after a tick is painted at once too, so what the game sends in `Update()` can be on the screen in the same frame; the others wait for the tick, because nobody sees more than one frame between two ticks. If no tick comes, they are painted 50 ms after the frame before them. The single-threaded runtime, which nothing would wake up for that, paints after every call. On a clean frame — no dirty bits, no running animation, or a change that does not show — no `DisplayList` is published and C# issues no plugin event, because `xgu_view_has_pending_frame` returns 0. A frame that could not be painted is made again although the page has not changed: in the next tick, and while painting goes on failing after 0.5, 1, 2 and up to 16 seconds. A page that runs out of memory in the middle of its scripts or its layout loses that frame alone: the exception is logged for its view, the other views are ticked and painted as always, and the page is tried again in the next tick.

Each view has a clock of its own that moves by the time between two ticks. Timers, animations and `performance.now` read it. The first tick after a load or a pause adds nothing, so neither the time a page took to load nor the time it was paused is taken from its first animation.

No frame waits for a picture on the runtime thread. The painter leaves out what is not decoded yet and notes it, and the view throws such a frame away. It makes no other one until all it lacked is there; then the picture threads post a task that paints it. Until the first frame of a document its clock stands still, as while it is paused. Whoever cannot go on without a picture, such as `drawImage`, `decode()` or the `load` of a window whose `<img>` has an `onload`, decodes it on the runtime thread, or waits for the thread that has begun to. The single-threaded runtime has no picture threads and decodes everything where it is needed.

The locks are taken in one order: the render mutex, the device mutex, the view registry's. Painting holds the first for as long as it takes, which is tens of milliseconds when Skia compiles a shader. No call of the host's main thread takes it, except those that set or shut down the device, and the runtime thread takes it only to paint a frame of the CPU provider. What the main thread needs of the renderer, the first texture of a new view, is made under the device mutex, which nobody holds for longer than that; the view is registered under the same lock, so that a reset does not miss it. From then on only the painting thread replaces the surface of a view, so `xgu_view_resize` just notes the size and the next paint makes the new texture. A view that is being painted is pinned in the registry, and closing it waits, on the runtime thread, for the end of that one frame. The CPU provider's pixel buffers have a lock of their own per view, held just long enough to swap them. The last reference to a host texture may go on any thread, with any lock held; its GPU objects wait in a list under the innermost lock until the next plugin event.

## GPU memory between frames

Skia keeps the textures it drew into for a blur or a layer, and the pictures it uploaded, for the next frame. A paint event frees the first after 2 s without use and the pictures after 10 s. When there are no more frames there are no paint events either, so `xgu_has_pending_garbage` returns 1 again 2 s and 10 s after the last frame, and the host answers with `XGU_EVT_GC`. Skia holds 256 MB at most, and up to 512 MB on an adapter with the room for it, an eighth of what Windows lets the process use.

## Shader warm-up

Skia compiles the shaders of an effect when something is first drawn with it, on the submission thread, which takes 10 to 60 ms for one effect on a fast machine. `xgu_warm_up_remaining` and `XGU_EVT_WARM_UP` move that to a moment the host chooses. The first call has the runtime thread record some 80 small frames (`core/WarmUp.cpp`), which takes it about 17 ms; they go through the style engine, layout and the painter like any page, because a shader depends on how something is drawn. Every event then draws one of them into a texture that nobody is shown, on the same Skia context as the views. The frames are for `XGU_FORMAT_BGRA8`: a view in another format compiles its own.

## Lifecycle

```
Create → Initialize → Load → DOM Ready → JS Ready → Interactive ⇄ Pause/Resume → Reload → Dispose
```

- `Create`/`Initialize`: `xgu_view_create` registers the view under a generation-tagged id and allocates the V8 isolate on the first `Load`.
- `Load`: read the HTML through `IAssetLoader`, parse it (**DOM Ready**), apply the user-agent and author stylesheets, run `<script>` elements in document order, fire `DOMContentLoaded`, lay the page out, fire `load` (**JS Ready**) and deliver what the host sent meanwhile; the first painted frame makes it **Interactive**. A document that cannot be read leaves the previous one and its state in place and shows up in `xgu_view_load_status`. Without a JavaScript runtime the page is painted but stays at **DOM Ready**.
- `Pause`: input and ticks are ignored and the view's clock stands still; `Resume` continues from there. Messages from the host are still delivered, and loading still works.
- `Reload`: disposes the view's internal state, isolate included, and loads the last document again, from its file or from the HTML the host gave. Images are read anew. The view id survives.
- A page that uses up its 512 MB of JavaScript heap has its scripts stopped until the next load, with an error in the log; V8 would otherwise end the process. The scripts can be stopped only where V8 looks for it, at a function call or the end of a loop's turn: one built-in that fills gigabytes by itself still ends the process.
- `Dispose` (`xgu_view_destroy`): the main thread takes the view out of the registry and ends the script it may be running (`TerminateExecution`), or lets it go from a breakpoint, so a page stuck in a loop cannot hold up closing it or quitting; the runtime thread drops every `v8::Global`, releases the context and isolate, then the DOM, layout and paint state; at the next plugin event (`XGU_EVT_GC` when there is no view left to paint; `xgu_has_pending_garbage` tells) the submission thread parks the GPU resources in a list tagged with `GetNextFrameFenceValue()` and frees them once `GetFrameFence()->GetCompletedValue()` is two frames past it, because the main thread runs ahead and may hand an old texture to Unity once more. The id's generation is bumped, so a plugin event still carrying the old id is ignored.
- **Editor domain reload:** `HtmlViewManager` calls `xgu_views_destroy_all()` from `AssemblyReloadEvents.beforeAssemblyReload`. The DLL and the V8 platform stay loaded, and views are recreated afterwards.
- **Device loss** (`DXGI_ERROR_DEVICE_REMOVED`): looked for before every frame and after one that failed. The Skia context is abandoned, every view on the device loses its texture and reports `DEVICE_LOST`, and C# recreates them, at most once a second each, and loads their documents again. A device that goes in the middle of a frame leaves Skia in a state that it cannot clean up, so that context stays in memory, and Windows makes no new device for the adapter in this process.
- **`kUnityGfxDeviceEventBeforeReset`**: the Skia context, the textures and every reference to the device are released. The views and their documents stay, and after the reset their next frame paints the whole page into a new texture.

## Rules for contributors

1. Every C ABI function documents which thread may call it. The default is the Unity main thread. Its body is a try block that ends in `XGU_CATCH`.
2. C# callbacks (`Action<WebEvent>`, `Func<WebArguments, object>`) only ever run from `HtmlViewManager.LateUpdate()`. One that throws is logged and costs neither the other handlers nor the other views their frame.
3. The runtime thread never blocks on the GPU, and the submission thread never waits on the runtime thread.
4. All Skia GPU work — `GrDirectContext`, an `SkSurface` over a D3D12 resource — happens on the submission thread. Raster `SkImage`s and `SkPicture`s may be created on the runtime thread.
5. `xgu_tests` and `xgu_cli` run the runtime in single-threaded mode, where a tick executes synchronously on the calling thread. It is the same code, without the separate thread.
