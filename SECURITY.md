# Security Policy

## Supported versions

The project is pre-1.0. Fixes go into the latest release; older releases are not
patched.

| Version | Supported |
|---|---|
| Latest release | yes |
| Anything older | no |

## Reporting a vulnerability

**Please do not open a public issue for a security problem.**

Report it through GitHub's private channel —
[Security → Report a vulnerability](https://github.com/Rovniy/xploit_game_ui/security/advisories/new) —
or by email to **contact@ravy.pro**.

Include enough to reproduce it: the HTML, CSS or JavaScript involved, the version
of the package, the Unity version, and what you expected to be prevented. A
proof of concept helps; a working exploit chain aimed at a third party does not.

You should get an acknowledgement within a week. If a report is confirmed, the
fix and an advisory go out together, and you are credited unless you ask
otherwise.

## What counts as a vulnerability here

The runtime's threat model is that **the page is not fully trusted, and the
machine is**. A game may ship UI built by a designer, patched over the air, or
modded. A page must therefore never be able to reach outside what it was given.

These are vulnerabilities and are taken seriously:

- **Escaping the UI root.** Any way for a page to read, write or probe a file
  outside its root directory — through `<img src>`, `<script src>`,
  `<link href>`, `url()` in CSS, `@font-face`, a symlink, a path-traversal
  sequence, a UNC path, a drive letter or a URL scheme.
- **Reaching native code that was not registered.** The page's only native
  surface is the `Unity` object, and a C# function is callable only after
  `RegisterFunction` or `RegisterFunctionAsync`; a message reaches only handlers added
  with `On`. Any other route into native code is a vulnerability.
- **Getting the network.** The runtime has no `fetch`, `XMLHttpRequest`,
  `WebSocket` or dynamic `import()`, and WebAssembly is off. A way to make an
  outbound connection is a vulnerability.
- **Memory corruption** reachable from page content: a crafted document,
  stylesheet, font, image or script that causes a use-after-free, a buffer
  overflow or a type confusion in the parser, the layout engine, the painter or
  the DOM bindings.
- **Corrupting a wrapper's lifetime** so that script can reach a freed DOM node
  or event.

These are **not** vulnerabilities in this project:

- Anything a game's own C# code chooses to expose through `RegisterFunction`,
  `RegisterFunctionAsync` or `On`.
  That surface is yours to design; the runtime only guarantees that nothing
  crosses without it.
- `view.ExecuteJS(...)` running the string you gave it.
- A vulnerability in V8, Skia or another upstream dependency — report those
  upstream. Do tell us if this project pins a version with a known advisory, so
  the pin can move.
- A crash from a page that is simply enormous or pathological, unless it is
  reachable memory corruption rather than an out-of-memory condition.

## Hardening notes for games shipping this

- Every page can load whatever is under the UI root. In Unity that is all of
  `StreamingAssets`, so keep nothing there that a page must not have. A host of its own
  gives `xgu_view_create` a folder with the UI only.
- All pages share one `localStorage`, and `HtmlViewManager.SetState` reaches every view:
  keep nothing there that the page of somebody else must not see.
- Treat the handlers of `RegisterFunction`, `RegisterFunctionAsync` and `On` as an
  untrusted boundary. Validate arguments
  there; the bridge guarantees their JSON shape, never their meaning.
- If the pages may come from other people, as mods do, start V8 without its compilers:
  `HtmlViewManager.UseJit = false` before the first view, `WarmUp` and
  `WebDevTools.Start` (`XGU_INIT_NO_JIT` in `xgu_initialize`). Many of the holes found in
  V8 are in them, the V8 of a release stays as it is until the next one, and it runs
  inside the process of the game. Scripts are interpreted then: V8 asks for no memory that it
  writes and that may be executed. Long computations get several times slower; what
  a user interface usually does, hardly. The flag counts for the whole process and
  only before V8 has started, so in the Unity editor it takes a restart.
- A page gets the text in the clipboard when the player presses Ctrl+V while the page has the
  keyboard, or while no view has it, as all of them hear the keys then. It can put text into the
  clipboard at any time. It can ask for the clipboard without a key only where the game sets
  `HtmlView.AllowClipboardRead`, which is off by default: leave it off for pages that come from
  other people.
- `ExecuteJS` executes whatever you hand it. Do not build a string out of player
  input and run it.
