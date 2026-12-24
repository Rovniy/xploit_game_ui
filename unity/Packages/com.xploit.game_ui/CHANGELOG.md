# Changelog

All notable changes to this package are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/). While the project is below 1.0 a
minor release may contain a breaking change; those are called out explicitly.

## [Unreleased]

## [0.19.0] — 2026-12-24

Copy and paste, and inline elements that may be positioned and faded. Read
[What 0.19.0 changed](https://github.com/Rovniy/xploit_game_ui/blob/main/docs/guide.md#what-0190-changed)
in the guide if a game pastes into its pages itself, or has `opacity` or `position` on a `span`.

### Added

- Ctrl+C, Ctrl+X and Ctrl+V in the text fields of a page, with the clipboard of the system. The
  page hears of them with `copy`, `cut` and `paste`, reads and sets the text with
  `event.clipboardData`, and may call `preventDefault()`. Nothing is copied from a password
  field. A game with input of its own sends the keys with `SendInput`.
- `navigator.clipboard.writeText()`, and `readText()` for a page that the game allows it with
  `HtmlView.AllowClipboardRead`. It is off by default.
- `inputType` of `beforeinput`, which only `input` had.
- For a host of its own: `text` of an `XGU_INPUT_KEY_DOWN` is what Ctrl+V pastes, and the messages
  `XGU_MSG_CLIPBOARD_WRITE` and `XGU_MSG_CLIPBOARD_READ`.

### Fixed

- `position`, `z-index`, `opacity`, `filter`, `backdrop-filter`, `mask` and `clip-path` work on a
  `span` and other inline elements. One with `position` or `opacity` was painted under its
  neighbours, without a word in the log. It is now also what an absolutely positioned element in
  it is positioned in.
- `Unity.watch` missed a value that the game set while the page was being told the one before
  it. The page then showed the old value until the next change, although `Unity.state` had the
  new one.
- `visibility` on an inline element counts for that element. The one of the block around it counted
  for all of its text.
- Ctrl+A selects the text of a field in a keyboard layout without Latin letters too.
- The line of `text-decoration: underline` no longer runs through a button, a picture or another
  inline-block in the text.

## [0.18.0] — 2026-12-22

Less work for a frame, a gamepad that moves the focus through a page, `@layer` and `@supports`, and
layout that follows browsers in many places where it did not. On the pages of `native/tests/bench`
a frame that changes something takes between 4 and 75 % of the time it took in 0.17.0.

**Some pages look or behave differently.** Read
[What 0.18.0 changed](https://github.com/Rovniy/xploit_game_ui/blob/main/docs/guide.md#what-0180-changed)
in the guide before you update: it says what is different and what to do about it.

### Added

- `RegisterFunctionAsync` takes handlers that return `Task<T>`, `Task`, `Awaitable<T>` and
  `Awaitable`, not only `Task<object>`.
- The window hears of the errors nobody caught: `error` with an `ErrorEvent`,
  `window.onerror(message, source, line, column, error)`, `unhandledrejection` and
  `rejectionhandled` with a `PromiseRejectionEvent`, and `reportError()`. They come for scripts,
  listeners, timers, observers and the handlers of `Unity.on` alike. The Unity Console shows the
  error as before, unless the page calls `preventDefault()` or returns `true` from
  `window.onerror`.
- `HtmlView.On` returns an `IDisposable` that ends the subscription.
- `HtmlView.TextureChanged` is raised when the view has another texture, and with null when
  it closes.
- `HtmlView.TryGetFrameStats(out WebFrameStats)`, with the number of redrawn pixels.
- `xgu_warm_up_remaining()` and the render event `XGU_EVT_WARM_UP`: a host can have the shaders
  of the usual effects compiled while it shows a loading screen. The first gradient, shadow,
  blur, mask or rounded border of the game then no longer costs its frame 10 to 100 ms.
- One error that names the cause when the native runtime cannot be loaded: missing files of
  the Visual C++ runtime, a missing DLL, or a build that is not 64-bit.
- In the editor a warning when the loaded DLL is not of the version of the package, which
  is so after an update until the editor is restarted.
- `animationstart`, with `onanimationstart`, when the delay of an animation is over.
- `XGU_INIT_NO_JIT` in `xgu_initialize`, and `--no-jit` in `xgu_cli`: V8 interprets scripts and
  never compiles them to machine code, for games that run pages of other people. See
  `SECURITY.md` for when to use it, and the guide for what it costs.
- `xgu_cli bench --mouse X` moves the pointer down the page while it measures.
- The selectors `:placeholder-shown`, `:read-only`, `:read-write`, `:required`,
  `:optional`, `:only-of-type` and `:nth-last-of-type()`.
- The debug symbols of the DLL are attached to a release, `xploit_game_ui-symbols-win-x64.zip`.
- `HtmlViewManager.WarmUp()`, `IsWarmedUp`, `WarmUpProgress` and `WarmUpWithFirstView`: the
  shaders of the usual effects are compiled behind a loading screen, a step in each frame,
  and the first gradient or blur of the game no longer stops it for a moment.
- `@supports`, with `not`, `and`, `or`, declarations and `selector()`. Its block was
  always left out before.
- `@layer`: the order of layers, blocks with and without a name, layers in layers,
  and `!important` that turns their order round. The rules in a layer were always
  left out before.
- `HtmlViewManager.UseJit`: set it to `false` before the first view, and V8 interprets the
  scripts instead of compiling them, for games that show pages of other people.
- `navigate('up' | 'down' | 'left' | 'right')` in the page moves the focus to the next button or
  field in that direction, or scrolls what is around it, after the CSS Spatial Navigation draft.
  `navbeforefocus` tells the page before each step, and lets it send the focus elsewhere. See *Gamepad
  and keyboard* in the guide.
- `xgu_view_navigate` in the C ABI moves the focus of a view up, down, left or right, for a
  gamepad. When there is nothing in that direction the host gets a message of the new kind
  `XGU_MSG_NAVIGATE_OUT`. The first step after the view was given the keyboard again goes back to
  the element that had the focus.
- `xgu_host page.html` opens a page in a window, drawn with D3D12 on threads like those of the
  game, and `--bench N` prints what painting it costs the render thread. No Unity is needed
  (CONTRIBUTING.md).
- An Enter sent without a `code` is the button of a gamepad: it clicks checkboxes and radio
  buttons too, not only buttons and links.
- `WebSelectable`, a component beside `WebInput`, makes a view a Selectable of the EventSystem, so
  that a gamepad works in the page: a move takes the focus one step, submit presses the focused
  element and cancel is Escape. When the page has nothing in a direction the selection goes on to
  the uGUI element or the view beside it. The arrow keys take the same steps.
- `HtmlView.Navigate(WebDirection)` moves the focus of a page one step, and
  `HtmlView.NavigatedOut` is raised when there is nothing in that direction.
- `CSS.supports(property, value)` and `CSS.supports(condition)`, with the answers of `@supports`.
- `xgu_cli bench --threads` measures a page as several threads draw it.
- Lengths in the colour stops of `linear-gradient` and `radial-gradient`: `red 10px`, `blue 2em`,
  `calc(100% - 8px)`. They were taken and ignored.
- `width: fit-content` and `height: fit-content`: a box as large as its content where `auto` would
  stretch it, in a block, a flex container or a grid, or between two insets.

### Changed

- The guide and the README say that a game built with Unity before 6.7 has to install the
  Visual C++ runtime, 14.38 or newer, with the game.
- Recording a frame takes about half as long: in a page with a thousand rows, a frame
  in which one row changes went from 1.7 to 0.9 ms.
- A selector with several descendant steps (`.menu div div span`) that does not
  match no longer costs the depth of the tree to the power of the number of steps:
  1000 elements at a depth of 20 are restyled in 1 ms instead of 216 with four
  steps.
- Setting `font`, `letterSpacing` or `wordSpacing` of a canvas context lays the page out only
  for a value in `em`, `rem`, `%`, `vw` and the like. With a value in `px` it did so too, which
  was slow between changes of the page.
- `SetState` and `Send` make no garbage for numbers, bools, strings and enums, and
  `SetState` none for lists and dictionaries of them that have not changed. New generic
  overloads take such values without boxing; the compiler picks them by itself. Messages of
  the page cost less garbage too.
- Messages and input between two frames of the game are painted at most twice, once at once and
  once with the frame, however many there are. Before, 30 `Send` calls spread over a frame could
  make 30 frames of the page. They are still delivered as soon as they are sent.
- Rules about an ancestor that an element does not have (`.shop .item .name` while
  the inventory is open) are skipped without a walk up the tree. A full restyle of
  2000 elements with 150 such rules takes 1.6 ms instead of 8.
- `:nth-child()` and the other selectors about the place among siblings no longer
  cost the square of the number of siblings: with `.row:nth-child(even)` a restyle
  of 8000 rows takes 17 ms instead of 236, and `querySelectorAll()` 1.3 ms instead
  of 223.
- A change of `color` no longer lays the text out again, whether it comes from `:hover`, a
  class, a transition or an animation. Text with `text-decoration` or with a `text-shadow`
  that takes the colour of the text is the exception. A theme class on a page with a thousand
  rows went from 39 to 4 ms a frame.
- The released DLL is built with link-time code generation: a frame that changes something
  takes 3 to 6 % less time on the runtime thread.
- `WebTexture.Dispose` is obsolete and does nothing: the texture belongs to the view.
- The warning about a value that reaches the page as `{}` tells anonymous types and
  `[Serializable]` types without a field to write from other types.
- A rule with `+` or `~` no longer restyles all later siblings when an element
  comes, goes or changes: `+` reaches as many as there are `+` in the selector, and
  `~` counts only when the element could match the part before it. Inserting a row
  before 4000 others with `.selected ~ .row` on the page takes 19 ms instead of 160.
- V8 uses one background thread for every two logical cores, and four at most. It started one for
  each core, up to 16, which competed with the game for them.
- A frame in which an animation or a transition only moves on no longer matches
  selectors or resolves keyframes: 1000 elements with animated `opacity` take
  0.6 ms of style instead of 3 to 3.5, with a transition 0.5 to 0.6 instead of 1.3 to 1.7.
- A shadow on a `<canvas>` costs as much as its shape and blur are large, not as the whole
  bitmap: ten small shadows on 1024 by 1024 pixels took 2 s and take 13 ms on top of the clear.
- A frame redraws only the part of a `<canvas>` that a script drew on.
- The video memory of a UI that stands still is freed: what blurs and layers were drawn into 2 s
  after the last frame, the pictures after 10 s. `xgu_has_pending_garbage()` returns 1 then, and
  `HtmlViewManager` sends the event for it as before.
- A page with many large pictures on the screen no longer uploads them for every frame: Skia may
  keep up to 512 MB of them on the GPU, where the adapter has the memory, instead of 256 MB.
- `:enabled` and `:disabled` match form controls only, as in a browser. A rule like
  `div:disabled` no longer matches `<div disabled>`: write `div[disabled]`.
- Elements removed far apart in the same frame redraw only where they were, not everything
  between them.
- A page with a background on `<body>` that grows or shrinks, a chat or a log for example, redraws
  only what changed on the screen. It redrew the whole view each time.
- Adding or removing one `inline-block` or button in a line keeps the boxes of the others: with
  500 of them the layout takes a tenth of the time, and only what changed is redrawn.
- Setting a canvas `fillStyle` or `strokeStyle` to a colour used shortly before takes an eighth
  of the time or less, and so does `getBoundingClientRect()` when the layout is up to date.
- `grid-auto-flow: dense` costs as much as the sparse flow. A grid of 2000 items took ten times
  as long to lay out.
- A frame that moves nothing, a hover or a colour for example, no longer collects anew where the
  page takes the pointer: a third less time for such a frame of a page with 1000 rows.
- Setting `innerHTML`, inserting a `DocumentFragment`, removing the first child again
  and again and inserting in front of it take a time that grows with the number of
  children, not with its square: 1.4 s became 0.03 s for 40,000 of them.
- A page with `:nth-child()`, `:nth-last-child()` or `~` in its rules restyles a list
  once when a script fills or empties it, instead of once for every row.
- The HUD sample gives the page its health, ammunition and heading with `SetState`, and
  sends a message only for a hit.
- The game no longer waits for a frame of the UI that is being painted when it creates, resizes or
  closes a view or asks for a texture, and the other pages do not either. A first blur or gradient
  used to stop them for as long as its shader compiled.
- Saving `localStorage` no longer holds up the pages: the file is written by a thread of its own.
- `localStorage.removeItem` is as fast with thousands of keys as with a few.
- A page with a large theme of custom properties on `:root` restyles faster when
  something other than the theme changes: about 1.6 times with 500 variables.
- New text costs less: the line breaks of plain text in Latin, Greek and Cyrillic letters
  are found without ICU. A list of 1000 rows that is written anew takes 15 % less time.
- What is scrolled out of a list or lies outside the view costs next to nothing in a frame: a list
  of 2000 rows scrolls in half the time.
- Pictures are read and decoded on threads of their own. Opening a page with large pictures no
  longer holds up the other views: with a background of 1920x1080 and 60 icons the longest gap
  between two frames of another view went from about 160 to 25 ms. A page still appears with all of
  its pictures, and its animations start then.
- `onload` of an image that a script makes comes when the picture is decoded, and the page goes on
  until then. `new Image().src = "map.png"` has a picture decoded before it is shown.
- A list that is written anew with `innerHTML` takes the shaped texts of the old one: about
  half the time for 1000 rows.
- A text that fits on its lines is not broken into lines again when its box gets another width.
- On Direct3D 11 and Vulkan, where the CPU draws the pages, a page with a large background picture
  is drawn about three times as fast.
- `matches()` and `closest()` with `:nth-child()` and the like, asked for each row of a long
  list, count the rows once and not once for every row: 0.1 ms instead of 3 for 1000 rows.
- On Direct3D 11 and Vulkan, where the CPU draws the pages, a picture is scaled once for the size
  it is shown in and copied from then on. A scrolling list with icons is drawn about six times as
  fast, and a background that slides costs next to nothing. Each view keeps up to twice its own
  size in memory for it, 16 MB at least.
- On Direct3D 11 and Vulkan, where the CPU draws the pages, a quarter of the logical cores, four
  at most, draws a large area together. With four threads a large panel that fades takes about a
  third of the time.
- On Direct3D 11, where the CPU draws the pages, only the changed places of a page are sent to
  the GPU instead of all of its texture. For a HUD of 1920×1080 that saves about 0.45 ms of the
  main thread in a frame in which something changes, for 3840×2160 more than 2 ms.
- `img.decode()` no longer has the page, and every other view with it, wait for the picture. Its
  promise is settled at the start of the first frame that has it, and refused when `src` has
  changed since.
- `setTimeout` and `setInterval` with a string of code log a warning. The code is not run, as
  before.
- A colour stop at a number without a unit, `red 10`, leaves the declaration out, as in a browser.
- A frame records again only what has changed in it, and what is around that. What stays as it is
  is drawn from pictures that are kept of it, 64 MB at most for all views. Selecting one of 800
  cells of an inventory took 1.6 ms on the runtime thread to record and takes 0.14 ms.
- `#app { height: 100% }` needs a height on `body` now, as in a browser: `html, body { height:
  100% }`.
- `flex: 1` stands for `flex: 1 1 0%`, as in browsers, and `getComputedStyle` says so. It was `0px`.

### Fixed

- An element moved into an element that is not displayed, deeper than its direct
  children, kept the style of the place it came from, and `getComputedStyle()`
  answered with it.
- A `fillStyle` or `strokeStyle` whose `toString()` calls `save()` or `restore()` no longer
  writes to freed memory, which could end the game; the colour goes to the state the call leaves.
  A path is made with the transformation after its arguments were read, `href` and `src` no
  longer read an attribute that is gone, and `classList.add()` and `remove()` keep a change
  that reading their arguments made to the class.
- `Third Party Licences.md` has the licences of V8 and of the Abseil, ICU and zlib that come
  with it, which were missing, and the native zip carries the licence files as well.
- A link or a junction in `StreamingAssets` that leads out of it is no longer followed, and a
  path that names a stream of a file (`a.txt:b`) is refused. A project that links the output
  folder of its web build into `StreamingAssets` has to build into it instead; the log names the
  file that was not read.
- Files whose path is longer than 260 characters are read.
- The memory of a `<canvas>` that a page has dropped comes back soon, not with the next garbage
  collection that something else causes. A page that made ten of 1024 by 1024 in every frame
  went over 2 GB in a second. The same goes for a `CanvasPattern`.
- Messages to a page that is busy no longer pile up as tasks beside the 10,000 that are kept.
- `xgu_cli` draws a page with more than about 500 nested elements, up to the 1024 that the
  engine shows, instead of ending without a message.
- `RegisterFunction` with a handler that returns a `Task` gave the page a meaningless object.
  It is an error now that names `RegisterFunctionAsync`, and the page's promise is rejected.
- A page whose frame could not be painted, for want of memory for example, is painted again by
  itself, and no longer only when something on it changes.
- With domain reload off, handlers of `HtmlViewManager.Log` and
  `HtmlViewManager.AnyTextInputFocusedChanged` stayed subscribed from one Play Mode session
  to the next, and so did `SuppressConsoleOutput`, `HtmlView.EnableDebug` and `RecentLogs`.
- An error thrown by a `handleEvent` getter of a listener object is reported; it was swallowed.
  One in a `queueMicrotask` callback is an uncaught error, no longer a promise rejection.
- Keys that the game has removed with `RemoveState` cost nothing any more. Every key ever set
  stayed in the view and was looked at in every frame.
- Content that is replaced under a resting pointer no longer ends the `:hover` of the elements
  around it: a panel gets no second `mouseenter`, and its transition does not start over. A
  button that changes its label on `mousedown` keeps `:active` until the release.
- A second finger on a view moved and released what the first one was dragging. The page now
  follows the finger that came down first until it lifts.
- The messages that wait between the game and a page take at most 64 MB in each direction. Only
  their number was bounded, so large ones could take gigabytes when one side did not read. The
  oldest events are dropped beyond that, with a warning, as before.
- When a handler disabled or destroyed a view, the view after it missed that frame.
- A page that shows more than 256 MB of decoded pictures, some 46 of 1024 by 1024 pixels, no
  longer decodes all of them in every frame, which took seconds. The pictures on the screen
  are always kept, and a warning in the log says once when they take more than that.
- DevTools answers when other programs hold silent connections to its port. 62 of them kept every
  new client waiting; now each is closed after ten seconds, or when its place is needed.
- `HtmlViewManager.Provider` and `HtmlViewManager.NativeVersion` threw when the DLL could not
  be loaded.
- An animation with a duration of `0s` was ignored. It waits for its delay, applies
  `forwards` and `backwards`, and fires `animationstart` and `animationend`.
- `xgu_cli bench` ends with an exit code of 1 when the page could not be read or logged an
  error, instead of reporting a frame of 0.000 ms.
- Looking for an id, a class or an attribute that no element has no longer leaves the name in
  memory until the process ends.
- Each handler of `Unity.on` gets lists and objects of its own. They were shared, so a handler that
  changed one changed it for the next. `unity-mock.js` does the same.
- A style sheet with thousands of `@media` blocks in one another ended the process.
  Blocks more than 32 deep are left out, with a warning.
- A comment inside a selector, `.menu/* x */.open`, no longer acts as a space.
- Escapes in the string of an attribute selector: `[data-x="a\"b"]`.
- `min()`, `max()` and `clamp()` in the functions of `transform`.
- `z-index: 2.5` is dropped, as in a browser, and `z-index: calc(5 / 2)` is 3.
- A game that finds a Visual C++ runtime older than 14.38 no longer crashes at the first
  page. No view is shown, and one error in the log names the version, the file and what
  to install.
- A script that nested elements without end overflowed the stack and ended the game. A
  tree is at most 10,000 levels deep; what would be deeper throws a
  `HierarchyRequestError`.
- A power cut while `localStorage` is saved leaves the old file or the new one, never an empty
  one, and the editor and a build of the game that run at the same time do not keep each other
  from saving.
- An error inside the library, such as running out of memory or a `LocalStorageFile` with an invalid
  name, is logged and returned as an error instead of ending the game.
- A view that is resized while a frame of it is painted no longer stays with its old texture now
  and then.
- The editor no longer crashes when a page is shown after the package was updated while it
  ran. An error asks for a restart, and no page is shown until then.
- `classList.replace()` puts the new class in the place of the old one, and no longer at the end.
- A script that asks for ids, classes or attributes that no element has, in `querySelector`,
  `matches` or `closest`, no longer uses a little more memory with every new name.
- Two pages may give the same `@font-face` family to different fonts. The page loaded last used to
  decide for both.
- A font of an `@font-face` rule is only for the page that has the rule, as in a browser. A page
  that used the font of another one needs the rule too, or the file in `StreamingAssets/fonts`.
- Text around a box with `vertical-align: middle`, an icon for example, was shaped and
  drawn anew every time its block was measured.
- The scrollbar of a box that is narrower than the bar no longer sticks out of the box, where it
  could stay on the screen after the box was gone.
- `top: auto`, `right: auto`, `bottom: auto` and `left: auto` were `0`. A class that takes an
  offset back with `auto` works.
- `transitionend` of several properties that started together comes in the order
  of their names, as in a browser.
- A page that runs out of memory in its scripts, its layout or its painting no longer
  stops the frames of the views created after it.
- `getComputedStyle()` gives `normal`, not `auto`, for `align-items: normal` and
  `align-content: normal`.
- A picture, script or page too large for the memory is reported as one that cannot be
  read. The page that named it was not painted at all, and `xgu_view_load_status` stayed at
  1 (queued) for ever.
- What a page writes to `localStorage` while the game calls
  `xgu_set_local_storage_file` is no longer lost: it is in the old file or in the new one.
- Running out of memory while `localStorage` is written in the background no longer ends the
  process. It is written again a second later.
- A graphics device that is lost (the driver hangs, or is updated) is reported by the views
  as `DEVICE_LOST`. The next frame used to end the process with an access violation.
- After a frame that could not be painted for want of memory, a view of the software provider
  shows the page again. It stayed wrong until its size changed.
- A warm-up of the shaders ends also when one of its frames cannot be drawn.
- A view that is created while the graphics device is reset gets a texture of the new device.
- A task of the runtime thread that fails for want of memory does not end the process when
  there is no memory for the message about it either.
- When the font size of `<html>` changes, a `border-radius`, a `box-shadow` or a
  `background-size` in `rem` is redrawn in a box that is neither moved nor resized by it.
- `getComputedStyle()` gives the colour of a fully transparent background that is inherited,
  `rgba(9, 8, 7, 0)`, and not `rgba(0, 0, 0, 0)`.
- A `localStorage` file that another program has open when the game starts is no longer
  replaced by an empty one. The pages start with an empty `localStorage`, and the entries come
  back as soon as the file can be read.
- A background picture that fills its box, and does not say `no-repeat`, no longer mixes the
  colours of its opposite edges.
- A view that is created while the graphics device is reset is drawn by the GPU afterwards, and
  a shader warm-up goes on after the reset.
- After a reset of the graphics device a view or a page texture could stay on the old, freed
  texture, because the new one had the same address.
- **A view that is paused no longer holds the keyboard and the gamepad.** A menu hidden with
  `Paused` kept the keys from the other pages, a text field in it kept
  `AnyTextInputFocused` true, and a gamepad could step into it from a uGUI button. It now
  gives all of that up until it goes on.
- A page load that runs out of memory is reported as failed. Before, the view counted as loading
  for ever.
- A call from a script that runs out of memory inside the engine is an `Error` in the script and
  a line in the log. Before, it could end the game.
- `HtmlViewManager.ClearLocalStorage()` no longer throws when another program has the file
  open or the file is write-protected. The pages start from nothing at once, and the file is
  emptied when it can be written. Before the first view, where nothing could do that later,
  a warning says that the file stays.
- A link or a junction in `StreamingAssets/fonts` that leads out of `StreamingAssets` was followed.
  Now none of the fonts in `fonts` are read while there is one, and an error in the log names it.
- A game that crashed while it saved its `localStorage` left a `.tmp` file beside it for ever. The
  next start deletes it.
- The thumb of a scrollbar gets wide and narrow when the list moves under a pointer that rests,
  and is not left wide when the list is put somewhere else in the page.
- `$_` is the last answer in the JS Console, as in the console of Chrome DevTools.
- A destroyed `HtmlView` is no longer kept in memory by its lines in
  `HtmlViewManager.RecentLogs`. The lines stay, and their `View` is null.
- `<input type="hidden">` is not shown. It was an empty text field.
- `event.currentTarget` is `window` in a listener that was added on `window`. It was `document`.
- A colour stop below 0% or above 100% is where it says, and no longer at the end of the gradient.
- The thumb of a scrollbar under the pointer gets wide when a press that began elsewhere ends over
  it, and not only with the next move.
- A `calc()` of a percentage and pixels in a size, as `width: calc(100% - 20px)`, in a box that is
  as large as its content (a popup, an inline-block) no longer makes that box narrower with every
  layout.
- More than three such `calc()` in one another are right in the first frame.
- The items of a grid inside another grid could lose their stretched size when something was added
  to the outer grid.
- A `flex-basis` in per cent (`flex: 0 0 50%`) follows the width of its container, for example
  when the window changes. It stayed at the share of the first layout.
- Items with `flex: 1` in a column that stands in a row of a grid get equal heights. They kept the
  difference of their contents.
- A `unity:` texture in the background or the mask of `::before` or `::after` shows when the game
  sets it after the page was drawn.
- An `<input>` or a `<textarea>` with `display: contents` inside a grid crashed the layout. These,
  `<img>` and `<canvas>` are not shown with `contents`, as in a browser.
- A `height` in per cent, also in a `calc()`, in a parent whose height follows from its content is
  `auto`, as in a browser, and such a `min-height` or `max-height` counts for nothing. The parent
  got a height that depended on the rest of the page.
- A box with `position: absolute` or `fixed` and without `top` and `bottom`, or without `left` and
  `right`, stands where it would be in the flow, as in a browser: a menu drops down below its button
  without `top: 100%`. It stood at the start of the box it is positioned in.
- In a flex container such a box follows `justify-content` and `align-items` also when it is
  positioned in a box further out.
- A grid item that becomes `position: fixed` does not keep its alignment in the grid.
- A box with `position: absolute` in a line, a menu after its button for example, was painted
  under the boxes with `position: relative` that come before it in that line, and the pointer
  found those. The order is that of the document now, as in a browser.
- A flex item with a `calc()` that has per cent in it, in its height or a margin for example, does
  not shrink below its content.
- What is in a box with a `mask`, a `clip-path`, or round corners and `overflow: hidden` is
  redrawn when only the size of the box changes. The old corner or the old shade could stay on the
  screen.
- The background of a `<span>` that goes over several lines ends with the last letter of each
  line, as in a browser. It had the blank at which the line was broken, which could stick out of
  the box and stay on the screen after the text had changed. `getClientRects()` gives the same.
- `min-width` and `max-width` in per cent on an item of a flex row, and `min-height` and
  `max-height` in per cent in a block or a flex column, are shares of the parent, as in a browser.
  They were shares of the box around the parent: `min-width: 50%` in a row of 600px was 400px wide
  in a page of 800px.
- A `min-width` in per cent does not make a box wider that takes its width from its content.
- `flex: 1` and a `flex-basis` in per cent in a flex column without a height, or in a row that is as
  wide as its content, make an item as large as its content, as in a browser. It was 0px high or
  wide. `flex: 1; overflow: auto` works for the list in a window that has a `max-height` only.
- `align-self` has no effect on the child of a block or on a box with `position: fixed`, as in a
  browser. It moved such a box across and made it as wide as its content.
- A row of a grid is as high as an item needs that has a `calc()` with per cent in it, or in a box
  inside it. It kept a height that was measured before the width of the column was known, or for an
  earlier width.
- `margin: 0 auto` in a block centres a box with a `max-width` that is as wide as the maximum
  allows, as in a browser. The box was as wide as its content. One without `width` and `max-width`
  is as wide as the block, and `margin: auto` no longer moves a box down in a block.
- `margin: auto` on an item of a grid centres it from top to bottom too.
- A `<button>` with `display: block` or `display: flex` in a block is as wide as its content, as in
  a browser. It was as wide as the block: write `width: 100%` for that.

## [0.17.0] — 2026-12-21

`localStorage` that lasts across runs, `<canvas>` with the `2d` context, `load` and `error` of
`<img>`, and every named colour of CSS. Nothing breaks.

### Added

- `localStorage` lasts: one for every page of the game, kept in
  `HtmlViewManager.LocalStorageFile` (by default `localStorage.bin` in an `XploitGameUI`
  folder of `Application.persistentDataPath`; null keeps it in memory), written at most once a
  second and when the views are destroyed. Pages of the other views get a `storage` event, and
  a `setItem` over the quota of 5,000,000 characters throws `QuotaExceededError`.
  `sessionStorage` belongs to the view and lasts across its reloads.
  `HtmlViewManager.ClearLocalStorage()` and *Window ▸ Xploit ▸ Clear Local Storage* empty it.
  In C: `xgu_set_local_storage_file`, `xgu_clear_local_storage`, `xgu_flush_local_storage`.
- `<canvas>` with the `2d` context, drawn by the CPU: rectangles, paths with lines, curves,
  arcs and ellipses, transformations, `save` and `restore`, clipping, `fill` with `nonzero`
  or `evenodd`, line widths, caps, joins and dashes, `globalAlpha`, every composite operation
  and blend mode, shadows, `isPointInPath` and `isPointInStroke`, `roundRect`. Styles are colours
  and linear, radial and conic gradients, and patterns. `Path2D`, also from SVG path data, is
  drawn, clipped and hit-tested like the current path. `drawImage` draws an `<img>` or another
  canvas, whole or a part, as `imageSmoothingEnabled` and `imageSmoothingQuality` say.
  `fillText`, `strokeText` and `measureText` draw and measure a line of text in the `font` of
  the context, placed by `textAlign` and `textBaseline`, with `direction`, `letterSpacing`,
  `wordSpacing` and `maxWidth`; the metrics are those of Chromium on Windows.
  `getImageData`, `putImageData`, `createImageData` and `ImageData` read and write the pixels,
  and `toDataURL` gives the bitmap as a PNG, JPEG or WebP `data:` URL.
- `<img>` fires `load` and `error`: after the script that set `src`, and for the pictures of the
  page before the `load` of the window. `complete`, `decode()` and `new Image()` are there,
  and `naturalWidth` and `width` of a picture that is not shown give its size.
- The other 115 named colours of CSS, `violet`, `slategray` and `rebeccapurple` among them.
  A declaration that named one was left out before.

### Changed

- `localStorage` and `sessionStorage` no longer start empty after a reload, and the warning
  that they did is gone.

## [0.16.0] — 2026-12-21

CSS grid, `@media`, `::before` and `::after`, `calc()` with percentages, state that the game
keeps for a page, TypeScript types of the bridge, and a guide to building a game UI. One breaking
change: the URLs of a page start at the UI root.

### Added

- A guide, [Building a game UI](https://github.com/Rovniy/xploit_game_ui/blob/main/docs/guide.md):
  how to divide the screen into views, build the pages with Vite, talk to the game, handle input,
  lay pages out and keep them fast, and which workarounds of older versions can go.
- `HtmlViewManager.AnyTextInputFocusedChanged` and `HtmlView.TextInputFocusChanged`, raised
  when a text field gets or loses the caret, at most once a frame and also when a page closes
  with the caret in it. A game can switch its own controls off while the player types.
- TypeScript types of the `Unity` object (`Web~/xploit-game-ui.d.ts`, with `Unity.call<T>()`) and
  a stand-in for it in a browser (`Web~/unity-mock.js`), whose `UnityMock` plays the game from
  the console. The values travel as JSON and the errors are those of the bridge. *Window ▸ Xploit ▸
  Copy Page Types and Browser Mock* copies them into a web project.
- State that the game keeps for a page: `HtmlView.SetState(key, value)`, `RemoveState`, and
  `HtmlViewManager.SetState` for every view. The page reads it as `Unity.state` from its first
  script on, after every reload too, and `Unity.watch(key, fn)` runs `fn` with the value now and
  once a frame at most after it changed. The values are frozen. `xgu_view_set_state` in the C ABI.
  The types declare it, with `XploitUnityState` for typed keys, and the mock has
  `UnityMock.setState`.
- `URL` and `URLSearchParams`, as the URL standard has them, and `document.currentScript`,
  `document.baseURI`, `document.documentURI` and `Node.baseURI`. A picture that Vite imports, in a
  template (`<img src="./img/a.png">`) or in a script, now loads in an `iife` build.
- `data:` URLs in `<img src>`, in `url()` of CSS, in `@font-face`, in `<link href>` and in
  `<script src>`. A Vite build no longer needs `assetsInlineLimit: 0`.
- `outline`, `outline-width`, `outline-style`, `outline-color` and `outline-offset`, drawn as in a
  browser: around the border box, following its round corners, and over what comes after the
  element. They animate.
- `:focus-visible`: after a key, before any input, in a text field and when the game moves the
  focus with `HtmlView.SetFocus`, but not after a click. The engine draws no focus ring of its own.
- `scrollbar-width` (`auto`, `thin`, `none`) and `scrollbar-color`, the colours of the thumb and
  the track.
- The scrollbar thumb drags, with the mouse or a finger, and is wider under the pointer. The page
  gets no mouse events for a press on the thumb.
- `::before` and `::after` (also `:before` and `:after`) with `content`: strings and `attr()`. They
  lay out, paint, take `:hover` and animate as the first and last child of their element; no script
  sees them, and their events go to the element. `getComputedStyle(element, '::before')` reads their
  style, and `pseudoElement` of `transitionend` and `animationend` says which one ran it.
- `@media`, nested too, and `media` on `<style>` and `<link>`: `width`, `height`,
  `aspect-ratio`, `orientation` and `resolution`, with `min-`/`max-` and ranges such as
  `(400px <= width < 800px)`. A resize, or a new `DevicePixelRatio`, restyles the page when an
  answer changes. `window.matchMedia` with `MediaQueryList` and its `change` event. Such a sheet
  was left out before, and the rules of `@media` were skipped.
- Several backgrounds on one element: `background: url(icon.png) no-repeat center, linear-gradient(...)`,
  and lists in `background-image`, `-size`, `-position` and `-repeat`; the first layer is on top.
  Only the first was painted before, with a warning.
- `calc()` that adds a percentage to a length, `calc(100% - 20px)`, in sizes, margins, paddings,
  insets, `transform`, `background-size` and the rest, and `min()`, `max()` and `clamp()` without
  percentages: `font-size: clamp(12px, 2vw, 20px)`. A transition between px and a percentage goes
  through `calc()`, where it jumped halfway.
- In Play Mode a view loads its page again when a file in the folder of the page changes under
  `StreamingAssets`, so `vite build` with `watch: {}` shows in the game as soon as it has built.
  *Window ▸ Xploit ▸ Reload Pages On Change* turns it off.
- CSS grid: `display: grid` and `inline-grid`; `grid-template-columns` and `-rows` with `fr`,
  `minmax()`, `fit-content()`, `min-content`, `max-content`, `repeat()` with a number,
  `auto-fill` or `auto-fit`, and line names; `grid-template-areas`, `grid-template`,
  `grid-auto-columns`, `-rows` and `-flow` (`dense` too); `grid-row`, `grid-column` and
  `grid-area` by number, name, area or `span`; `justify-items`, `justify-self` and the
  `place-*` shorthands; `grid-gap`, `grid-row-gap` and `grid-column-gap` as the old names of the
  gaps. `getComputedStyle` gives the tracks of a grid in pixels. No `subgrid`, no `grid`
  shorthand, and `span` takes a number only.

### Changed

- `getComputedStyle` gives `normal` for the initial `justify-content`, as a browser does, where it
  gave `flex-start`. A flex container lays out as before.

- **Breaking:** the URLs of a page start at the UI root. `document.URL` is
  `file:///UI/Menu/index.html`, where it was `UI/Menu/index.html`, and `img.src`, `script.src`,
  `a.href` and `link.href` read as absolute URLs, as in a browser; `getAttribute` gives what the
  page wrote. A path from the root (`/img/a.png`) and a `file:///` URL of the root load a file of
  the UI root, where they were refused. Nothing outside the root is read, as before.

### Fixed

- A `url()` in a style sheet from a file is relative to that sheet, as in a browser, and no longer
  to the page: a sheet in another folder than its page found none of its pictures and fonts.
  `getComputedStyle` gives such a URL as the `file:///` URL it points to.
- An escape in a CSS string gives its character: `"\2022"` is a bullet, where it was the text
  `2022`, and a backslash at the end of a line carries the string on.
- `getComputedStyle` gives a length written as a unitless zero as `0px`, as a browser does, where
  `background-position: 0 0` came out as `0 0`.

## [0.15.0] — 2026-12-21

`ResizeObserver`, timed as in a browser: what a callback changes shows in the same frame.

### Added

- `ResizeObserver` with the `box` option (`content-box`, `border-box`,
  `device-pixel-content-box`), `unobserve` and `disconnect`, and `ResizeObserverEntry`. The
  sizes are compared once a frame after layout and before paint, and what a callback changes is
  laid out again before the frame is painted. A dialog that centres itself by its own height is
  in its place from the first frame, and a page no longer has to poll `offsetHeight` on a timer.

## [0.14.2] — 2026-12-20

Two fixes to the package itself. The runtime is the one of 0.14.1.

### Fixed

- The package compiles in a project that has the built-in modules Physics or JSONSerialize
  turned off. It did not name them as dependencies.
- Unity no longer warns that `LICENSE.md`, `Third Party Licences.md` and
  `Third Party Notices.md` have no meta file.

## [0.14.1] — 2026-12-20

The same package as 0.14.0, now signed.

### Changed

- The tarball carries a signature, which Unity checks since 6.3. Unity 6.7 refuses to install
  an unsigned package under its default settings.

## [0.14.0] — 2026-12-20

Filters, masks and clip paths, and less to redraw when several places change at once.

### Added

- `filter` with all the functions of CSS: `blur`, `brightness`, `contrast`, `drop-shadow`,
  `grayscale`, `hue-rotate`, `invert`, `opacity`, `saturate` and `sepia`.
- `mask-image` with `mask-size`, `mask-position`, `mask-repeat` and `mask`: a gradient, an
  image or a texture of the game (`mask-image: url(unity:name)`) as the shape of an element.
- `clip-path` with `circle`, `ellipse`, `inset` and `polygon`. The pointer goes through where
  the element is cut off.
- `conic-gradient`, for cooldowns and round progress bars, and `at <position>` in
  `radial-gradient`. A colour stop may have two positions.
- `backdrop-filter` for what the page has painted behind an element. The game behind the page
  is not filtered.
- `filter`, `backdrop-filter` and `clip-path` can be animated.

### Changed

- A transition between zero and a length in another unit (`0` to `50%`) moves. It switched
  half way.
- Places that change in the same frame and are far apart are redrawn on their own. It was the
  rectangle around them all, so a cooldown in one corner and a counter in the other redrew
  the whole screen.
- The rectangle that `TryGetFrameStats` and `xgu_view_get_stats` report is the one around
  everything that was redrawn. How many pixels that were is in the inspector and in the new
  `damage_pixels` of `xgu_frame_stats`.
- The package is made for Direct3D 12. Direct3D 11 stays as a compatibility mode in which the
  CPU draws the pages, and the Console says so once when a game starts in it.

### Fixed

- An image with `background-repeat: repeat-x` or `repeat-y` that is drawn larger than it is
  has sharp edges where it does not repeat.
- A script that is inserted while the page runs reads the time of the present frame. It
  saw the one before, so a short timeout could hide a message before it was ever drawn.
- An interval skips what it missed in a slow frame and keeps its beat. It ran once more
  right after the slow frame and was late from then on.
- A delay that cannot be converted to a number, such as a Symbol, leaves no timer behind
  that nobody can clear.
- `clearTimeout` and `clearInterval` do not cancel animation frames any more, nor does
  `cancelAnimationFrame` a timer.
- Running or clearing thousands of timers at once no longer takes the square of their number.

## [0.13.0] — 2026-12-20

Textures of the game in a page without code, and a minimap in the HUD sample.

### Added

- **Page Textures** in the Inspector of an `HtmlView`: textures and sprites that the page
  shows as `unity:name`, without code. Drop them on the list. In Play Mode it can be edited,
  and *Runtime ▸ Page Textures* shows which names the page has, shows and misses.
- The HUD sample has a minimap: a camera from above in an `<img>`, with a round border and
  the arrow of the player in CSS.

### Fixed

- A triangle made of borders is whole. With borders of different widths, as in an arrow
  that is higher than it is wide, its upper half was missing.

## [0.12.0] — 2026-12-20

Textures of the game in a page, and text and images where a browser puts them.

### Upgrade notes

- **Text moves.** It is now where a browser puts it, usually 1–5 px from where it was,
  and more with large fonts or a large `line-height`. Margins and paddings that made up
  for the old position can go.
- A line is at least as high as the `line-height` of its block, as in a browser: small
  text in a block with a large font takes a full line, and an `<img>` in a block has a few
  pixels below it. `display: block` on the image, or a smaller `font-size` or
  `line-height` on the block, removes them.
- An `<img>` with `display: block` has the size of its picture and no longer fills its
  block. Give it `width: 100%` where it should.

### Added

- Textures of the game in a page. `HtmlView.SetTexture(name, texture)` takes a Texture2D, a
  RenderTexture or a sprite, and the page shows it with `<img src="unity:name">` or
  `background-image: url(unity:name)`. A RenderTexture is live, at the price of one copy on
  the GPU and a redraw of its place. `TextureRequested` asks for names that nobody has set,
  which loads icons on demand.
- In the C API: `xgu_texture_*`, `xgu_view_set_texture`, `xgu_view_shows_texture`,
  `xgu_view_poll_texture_request`, and the render event `XGU_EVT_TEXTURE` in place of
  `XGU_EVT_BLIT`, which did nothing.

### Fixed

- The room that `line-height` leaves is split evenly above and below the text. Most of it
  used to go above, so text sat too low in its line.
- Fractions of a pixel add up from line to line: ten lines of 22.5px are 225px high and
  not 230px. Widths of text are no longer rounded up to whole pixels either, which made a
  row of words a few pixels too long.
- `vertical-align: top` and `bottom` are the edges of the line, not of its text.
- `align-items: baseline` lines up the text of nested boxes, and the result no longer
  depends on what the page looked like before: a row kept its old height when something in
  it got smaller.
- An inline-block with several lines stands on its last line, and one with `overflow` other
  than `visible` on its bottom edge.
- The text of a `button` and an `input` with a `height` is in the middle, not at the top.
- `letter-spacing` is behind each letter; half of it used to be in front of the line.
- With a device pixel ratio other than 1, text is on the same pixels as in a browser.
- An `<img>` is as large as in a browser. It was stretched by the block around it and by
  `left` and `right` together, squeezed by a low container, and lost its proportions at
  `max-width`, `max-height` and their `min-` counterparts.
- The `width` and `height` attributes of an `<img>` work like the weakest rule of the style
  sheet: a flex container does not stretch such an image any more, and a percentage is one.

## [0.11.1] — 2026-12-19

### Fixed

- `setSelectionRange(0, -1)` selects to the end of the text, as in a browser, and a call
  that throws leaves the selection as it was. The same goes for `selectionStart` and
  `selectionEnd`.

## [0.11.0] — 2026-12-19

A review of the whole project. The engine now updates and draws only what has
changed, the CSS and DOM a page author expects is there, and Windows builds work
as the editor does.

### Upgrade notes

- **Windows builds made with earlier versions lacked the package's shaders and V8's
  data file**: pages ran without JavaScript and views on a mesh were pink. Build
  again, nothing else is needed. Copies of the shaders or of `icudtl.dat` that you
  added to the project by hand can go.
- Text goes to the page only while an editable field has the focus, and keys only
  to the view that has the keyboard (the one clicked last, or `WebInput.Focus()`).
- Empty areas of a page let the pointer through to what is behind the view. Turn
  off `WebInput.PassThroughEmptyAreas` to have the old behaviour.
- `HtmlView.DrawTestFrameOnEnable` is off by default.
- A border without a width or a colour is 3px wide and has the colour of the text,
  as in a browser. A `line-height` without a unit is inherited as a factor.
- Timers and animations count from the load of the page and stand still while the
  view is paused.
- A number with a fraction that a handler asks for as an `int` is cut off, and one
  that does not fit becomes the nearest `int`. `WebValue.Has` is true for a
  member that is `null`.
- **Breaking:** `Send("items", names)` with a `string[]`, or another array of a reference type,
  passes the array as one argument, as it always did with an `int[]` or a `List`.
  Only an `object[]` still is the list of arguments.
- A flex item no longer shrinks below its content, as in a browser: a column with a
  height scrolls instead of squeezing its rows. Give the item `min-width: 0`,
  `min-height: 0` or an `overflow` to let it shrink.
- White space between two inline elements is kept, so buttons on separate lines of
  the HTML are about 4px apart. Use a flex container with `gap`, or no space.
- `z-index` counts in the whole stacking context and not only among siblings.
- A view that was paused is still paused after it was disabled and enabled again.

### Performance

- Style, layout and painting are incremental: a change costs what it touches, not
  what the page holds, and only the rectangle that looks different is drawn again.
  Time per frame on a 1280×720 view with the software rasteriser, 0.10.1 → 0.11.0:
  - animating a width: 28.9 → 0.45 ms
  - changing a text: 29.1 → 0.47 ms; setting the same text: 28.6 → 0.001 ms
  - `transform`: 2.28 → 0.40 ms; `opacity`: 2.38 → 0.42 ms; `@keyframes`: 2.36 → 0.42 ms
  - hover: 2.85 → 0.73 ms
- A page that looks the same publishes no frame, a hidden or off-screen spinner
  included. Several messages and mouse moves within a frame cause one repaint.
- A style sheet is parsed once, also when scripts add more of them, and so is a value
  with `var()` that many elements share.
- The game's main thread does not wait for a page that is being painted.
- Images are drawn from mipmaps when they are scaled down, and the image cache is
  limited to 256 MB.

### Added

CSS:

- Custom properties and `var()`, `calc()`.
- `:nth-child()`, `:nth-last-child()`, `:nth-of-type()`, `:first-of-type`,
  `:last-of-type`, `:is()`, `:where()`.
- `aspect-ratio`, `object-fit`, `vertical-align`, the `font` shorthand, the
  `transition-*` and `animation-*` longhands, several shadows and `inset` ones in
  `box-shadow`, gradients in `background`, percentages in `translate()`.
- `@font-face`, and a `fonts/` directory in every UI root.
- `<style>` and `<link>` elements that are added, changed or removed at run time.
- `visibility` can be animated and stays visible until a fade is over.
- `disabled` on `<style>` and `<link>`, and `media="print"` and the like.
- An `animation-timing-function` for every keyframe.
- Escapes in selectors (`.w-1\/2`, `.md\:flex`). In a list of selectors inside
  `:is()` and `:where()` those that are not supported are left out alone.
- `margin: auto` centres a positioned box between its insets.

DOM and JavaScript:

- `closest`, `dataset`, `append`, `prepend`, `before`, `after`, `replaceWith`,
  `replaceChildren`, `insertAdjacentHTML`/`Element`/`Text`, `cloneNode`, document
  fragments, `attributes`, `elementFromPoint`, `getClientRects`, `offsetLeft`,
  `offsetTop`, `offsetParent`, `getComputedStyle`, and the properties that mirror
  an attribute (`disabled`, `src`, `hidden`, `tabIndex` and others).
- `<template>` with `content`.
- Scripts that a script puts into the document run, with `load` and `error` events.
- `onclick` and the other `on*` handlers, listener objects with `handleEvent`,
  `CustomEvent` and the other event constructors, `document.createEvent`.
- `DOMContentLoaded`, `load`, `document.readyState`, `resize`, `contextmenu`,
  `transitionend`, `animationend`.
- Checkboxes, radio buttons and labels, with `checked` and `:checked`; Tab order;
  Enter and Space on buttons; arrow keys in a group of radio buttons.
- Text fields scroll along with the caret, move and delete by word with Ctrl,
  select a word with a double click, and honour `maxlength`. An emoji or a letter
  with its accents counts as one character.
- `innerWidth`, `innerHeight`, `devicePixelRatio`, `queueMicrotask`,
  `structuredClone`, and `localStorage` in memory.
- Vue 2 and 3, petite-vue and Preact run. Alpine does not: it needs
  `MutationObserver`.

Unity:

- The Input System package, next to the Input Manager.
- `HtmlView.LoadFailed`, `HtmlView.IsTextInputFocused`,
  `HtmlViewManager.AnyTextInputFocused` (so the game can ignore its hotkeys while
  the player types), `HtmlView.HitTest` and `IsPointerOverContent`,
  `WebInput.Focus()`, `Blur()` and `Focused`, and `TryGet<T>` on arguments and values.
- `Get<Dictionary<string, T>>()`; it used to give an empty one.
- *Scale With Canvas*, and `DevicePixelRatio` can be changed at run time.
- In the C ABI: `xgu_view_is_text_input_focused`, `xgu_view_hit_test`,
  `xgu_view_load_status`, `xgu_view_js_available`, `xgu_has_pending_garbage`.
- `xgu_cli render --frames N`.

### Changed

- CSS warnings name the file and the line. A value that does not parse, an API that
  does not exist and an event that is never fired are reported once, with what to
  use instead.
- The `RawImage` of a view is transparent until the first frame is there.
- Every key arrives as `keydown` and `keyup`, with `key` from the player's layout
  and `repeat` while it is held.
- A message of more than 4 MB over the bridge is refused with an error.

### Fixed

Unity:

- Nothing but white was shown on Direct3D 12 in projects with the **Linear** colour
  space. They now use the `D3D12Copy` provider, which adds one GPU copy of the
  rectangle that has changed.
- Windows builds contain the shaders and `icudtl.dat` (see the upgrade notes).
- Translucent colours in Linear projects.
- `DomReady`, `JsReady` and `Interactive` come after every load, `Reload` and
  `LoadHtml` included, and not after one that failed. A view that is disabled and
  enabled again, or whose device was lost, gets its document back.
- AltGr, key repeat, the speed of the wheel, and a drag that ends outside the view.
- A handler that throws no longer keeps other handlers and views from running.
- Conversion of `float`, nullable, enum and date values. A reply that comes late no
  longer settles a call of the next page.
- 64-bit ids that the page sends as strings lost their last digits in `Get<long>()`.
- The game hung when it sent an object that contains itself or when a page answered
  every event with another one, and ended when a page sent an array nested thousands
  of levels deep.
- The pointer on a view whose *Target Image* is on another GameObject.
- `RawImage` and `Renderer` get their own material and properties back.
- `Paused` on a view that is not enabled yet, and *Verbose Logging* across the start
  of Play Mode.
- The texture from before a resize could be freed while Unity still drew it.
- Messages that a full queue drops are reported.

Pages:

- `innerHTML` corrupted Cyrillic and accented letters, and `selectionStart` counted
  bytes in them.
- Crashes and lost properties of elements after a garbage collection, detached
  elements with listeners that were never freed, and the document that stayed in
  memory after every load.
- Clicks and geometry used the layout of the last frame, and inline elements got no
  events and no `:hover`.
- An argument whose conversion runs script, such as an object with `toString()`,
  could crash the game by removing the nodes a call was working on.
- The focus could go to elements that are hidden or cannot have it, and stayed with
  one that got hidden. A `blur` listener saw the new element as focused already and
  could not keep the focus.
- `preventDefault()` on `keydown` did not keep the character out of the field.
- Timers that were due in the same frame ran in the order they were made and not by
  time, and `setInterval` fell behind.
- Keyframes without `0%` or `100%`, the end of `alternate`, rotations by full turns,
  transitions declared by the class that changes the value. An animation with an
  unknown name kept the view drawing.
- A change of a class, an attribute or a child did not restyle everything that a
  selector with `+`, `~`, `:empty`, `:nth-child()` or `:not()` made depend on it.
- Fades to `transparent` went through grey.
- Bits of old text, shadows and scroll bars that stayed on the screen, and a page
  that stayed when all of it was hidden.
- Words were broken in labels next to something small, an image behind an ellipsis
  came to lie on the text, and a text field did not scroll to the end of its text.
- `line-height: 0`, `getComputedStyle` inside an element that is not displayed, and
  angles and gradients read back from a style.
- `event.timeStamp` was not on the clock of `performance.now()`.
- Comments, braces and semicolons inside of strings, `!important` in `style=""`,
  `inherit`, `initial` and `unset` for every property, `var()` written through
  `style.setProperty`, and the largest `z-index`, which turned negative.

Engine:

- A script that never ends, or one stopped at a breakpoint, no longer keeps a view
  from closing or the game from quitting. A page that runs out of JavaScript memory
  has its scripts stopped with an error; the process goes on.
- A page nested thousands of elements deep overflowed the stack. Elements are nested
  512 levels deep at most now, as in browsers.
- Scripts from a folder with a non-ASCII name.
- Pixels could be freed by a resize while the host was reading them.
- Images with the same path under two UI roots were taken for one.
- Pages with a byte order mark, and paths with escapes or a query.

### Security

- The DevTools endpoint refuses connections from the pages of other sites by their
  `Origin`. Before, a web page open in a browser on the same machine could connect to
  it while it was on.

## [0.10.1] — 2026-10-18

### Fixed

- A part of a view could stay undrawn — typically a window that had just opened
  while the rest of the page kept changing. The texture is repainted only inside
  each frame's damage rectangle, and a frame that was replaced by a newer one
  before it reached the GPU took its damage with it. A replaced frame now hands
  its damage on to the next one, and a resize between them repaints the whole
  view.
- After a paint that failed (or the first paint of a new texture), the next
  frame now repaints the whole view instead of only its damage rectangle, so
  the texture never keeps stale or empty regions.

## [0.10.0] — 2026-10-12

### Added

- `text-shadow`: several shadows separated by commas, offsets, blur and colour
  (`currentColor` when omitted), inherited.
- Chrome DevTools for the page's JavaScript: `WebDevTools.Start()` (automatic in
  Play Mode, off in release players) opens an endpoint on `127.0.0.1:9222`, and
  every view is a target in `chrome://inspect` with Console, Sources (breakpoints,
  stepping), Profiler and Memory. Sessions survive a reload, breakpoints
  included. The endpoint refuses requests whose `Host` is not the loopback address.
- *Window ▸ Xploit ▸ JS Console*: console output per view and a prompt that
  evaluates JavaScript in it; `HtmlView.EvaluateAsync` does the same from code,
  and `HtmlView.DevToolsUrl` gives the URL that opens DevTools on the view. The
  guide is `docs/devtools.md`.
- The whole built-in `console` in pages: `table`, `group`, `time`, `count`,
  `assert`, `dir` and the rest now work (they used to be missing).
- `xgu_cli serve page.html` runs a page with DevTools outside Unity.
- Views on a mesh: `HtmlView.TargetRenderer` shows the view on any `Renderer`
  with the new `XploitGameUI/WorldPremultiplied` shader (or only sets the texture
  on your own material with `KeepRendererMaterial`), and gives the Renderer its
  material back when the view goes. `WebInput` works on such a mesh through a
  `PhysicsRaycaster`, mapping the hit through the mesh UVs (`MeshCollider`) or as
  a quad (any other collider). `HtmlView.RayToView` and `HitToView` expose the
  same mapping.

### Fixed

- Stopping Play Mode could log a burst of `NullReferenceException` from
  `HtmlViewManager.IssueGc`. The manager was created `DontSave`, which the editor
  keeps after Play Mode ends, so every session left one behind; the leftovers
  also ran `LateUpdate` in later sessions. It now goes with Play Mode, leftovers
  from earlier versions are removed, and a manager that is not the current one
  does nothing.
- With domain reload off (*Enter Play Mode Options*), the second Play Mode
  session got no manager at all and every `HtmlView` disabled itself.
- "Unhandled promise rejection" is reported once the microtasks have run, as in
  a browser, not the moment a promise rejects: a handler attached later in the
  same turn (an awaiting caller, the DevTools console) no longer produces a
  false error.
- The `HtmlView` inspector refreshed its live state every frame in Play Mode,
  which cost the editor several milliseconds a frame while the object was
  selected. It now refreshes four times a second.

## [0.9.0] — 2026-09-23

The first public release.

### Added

- Scrolling: `overflow: scroll` and `auto`, wheel scrolling that chains to the
  ancestor, a drawn scrollbar thumb, and `scrollTop`/`scrollLeft`/`scrollWidth`/
  `scrollHeight`/`clientWidth`/`clientHeight`/`offsetWidth`/`offsetHeight`,
  `scrollTo`, `scrollBy`, `scrollIntoView` and `getBoundingClientRect` in script.
- `linear-gradient` and `radial-gradient` in `background-image`.
- `transition`, `@keyframes` and `animation`, with the standard easing functions
  and `cubic-bezier()`, driven on the host frame clock.
- Apache-2.0 licence, third-party notices and contribution guidelines.

### Changed

- **A frame is produced only when something changed**, and only the region that
  changed is redrawn. An idle menu now costs 0.000 ms per frame and publishes 24
  frames out of 301 instead of 301 out of 301; a HUD with one animated element
  rasterises 0.115 ms instead of 15.9 ms, redrawing 22×22 pixels rather than
  800×600.
- The Unity Native Plugin API headers are no longer redistributed with the
  sources. They are read from a local Unity install at build time, which only
  affects building from source — the released package is unchanged.

### Fixed

- A comment inside a declaration block no longer swallows the property that
  follows it.
- A flex container whose children are all inline elements now lays them out as a
  row instead of collapsing them into one inline formatting context.

## [0.8.0]

- An `HtmlView` inspector: picking a document from `StreamingAssets`, live state
  in Play Mode, Reload and Pause buttons, and warnings for a missing `RawImage`,
  a missing `EventSystem` and a disabled Raycast Target.
- The `DomReady`, `JsReady` and `Interactive` lifecycle events, and a `Log` event
  on the view; `HtmlViewManager.Log` and `SuppressConsoleOutput` for routing
  output into your own console.
- Runtime messages now carry the view that produced them.
- `HtmlView.Resize`.
- The **HUD** sample.

## [0.7.0]

- The bridge: `Unity.emit`, `Unity.on`, `Unity.off` and `Unity.call` from the
  page; `Send`, `On`, `Off`, `RegisterFunction` and `RegisterFunctionAsync` from
  the game.
- `WebJson`, `WebValue` and `WebArguments` for payloads.

## [0.6.0]

- Input: `WebInput`, `WebInputEvent`, and
  `HtmlView.SendInput`/`SetFocus`/`ScreenToView`.
- DOM events with capture and bubble phases, `:hover`, `:active`, `:focus`, and
  text editing in `input` and `textarea`.

## [0.5.0]

- Document painting: backgrounds, borders, shadows, images, text, `opacity`,
  `transform` and `overflow` clipping.

## [0.3.0]

- Document loading: `Load`, `LoadHtml`, `Reload`, and the DOM in JavaScript.

## [0.2.0]

- JavaScript: `ExecuteJS`, `console.*` in the Unity Console, and view state.

## [0.1.0]

- The first slice: creating a view, a Skia texture on D3D12 plus the software
  provider, and `HtmlViewManager`.

[Unreleased]: https://github.com/Rovniy/xploit_game_ui/compare/v0.19.0...HEAD
[0.19.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.19.0
[0.18.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.18.0
[0.17.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.17.0
[0.16.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.16.0
[0.15.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.15.0
[0.14.2]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.14.2
[0.14.1]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.14.1
[0.14.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.14.0
[0.13.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.13.0
[0.12.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.12.0
[0.11.1]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.11.1
[0.11.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.11.0
[0.10.1]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.10.1
[0.10.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.10.0
[0.9.0]: https://github.com/Rovniy/xploit_game_ui/releases/tag/v0.9.0
