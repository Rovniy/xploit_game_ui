# Contributing to xploit_game_ui

Thanks for looking. This is a UI runtime for games, so the bar for a change is
usually "does it make a real game screen easier or cheaper", not "does a browser
do it this way". Both matter, but the first one decides.

## Before you start

- **Small fixes** — typos, a broken link, a wrong error message, a missing test:
  just open a pull request.
- **A new CSS property, selector or DOM API** — open an issue first with the
  markup you want to write. Some gaps are deliberate; the
  [support matrix](docs/css-support.md) says which, and why.
- **Anything touching threading, the D3D12 path or the V8 wrapper lifetime** —
  open an issue first. These are the three places where a plausible-looking
  change goes wrong in ways that only show up under a domain reload or a device
  reset. [threading.md](docs/threading.md) explains the invariants.

## Setting up a build

You need Windows 11 x64 and Visual Studio 2022 or 2026 with the **Desktop
development with C++** workload, which brings the CMake, Ninja and vcpkg the
build uses. Unity 6000.2+ is needed only for the plugin DLL and the PlayMode
tests.

```powershell
.\tools\build.ps1                 # configure, build, test, copy the DLL into the package
.\tools\build.ps1 -Config Debug
.\tools\build.ps1 -SkipTests -SkipCopy
.\tools\build.ps1 -Ltcg           # as released: a frame is a few percent cheaper, linking slower
```

The first run builds Skia from source through vcpkg and takes 30–60 minutes.
It is cached in `build/vcpkg-cache`, so the second run takes minutes. If a vcpkg
port fails, run `.\tools\build.ps1 -Reconfigure`, which starts from an empty build
directory, before assuming the failure is yours.

The Unity Native Plugin API headers are not in this repository — they belong to
Unity under the Unity Companion License. CMake finds them in any Unity Hub
install; `tools/fetch-unity-headers.ps1` copies them locally if you want to pin
one editor version. **Without them everything except `xploit_game_ui.dll`
still builds**, which is exactly what CI does, so a contribution to the engine
does not require Unity at all.

## The fast loop

Most engine work never opens Unity. `xgu_cli` runs the whole pipeline headless:

```powershell
$bin = ".\native\out\x64-windows-release\bin"
& $bin\xgu_cli.exe render page.html out.png --width 800 --height 500
& $bin\xgu_cli.exe layout page.html --width 800 --height 600
& $bin\xgu_cli.exe js  script.js
& $bin\xgu_cli.exe bench page.html --frames 300
& $bin\xgu_cli.exe serve page.html      # for Chrome DevTools
```

`xgu_cli` draws with the processor. `xgu_host` opens a page in a window and draws
it as the game does: on a D3D12 device, with the page on the runtime thread and
the drawing on a submission thread. It is the right place to debug a rendering
problem, and to see what a page costs Unity's render thread:

```powershell
& $bin\xgu_host.exe page.html                    # a window; the mouse works in it, the keyboard does not
& $bin\xgu_host.exe page.html --debug            # with the D3D12 debug layer
& $bin\xgu_host.exe page.html --screenshot out.png --frames 30
& $bin\xgu_host.exe page.html --bench 300        # what the PAINT events cost, then exits
& $bin\xgu_host.exe page.html --bench 300 --warm-up
```

`--bench` prints the time of the first `XGU_EVT_PAINT`, the median and the longest.
The first is the one that compiles shaders: for a page with one moving box it took
24 to 40 ms, and 0.2 to 0.3 ms after `--warm-up`, with a median of 0.1 to 0.2 ms
either way.
The page has to change something in every frame, with an animation for example. One
that stands still is painted once, and the bench ends 2 s later. The page's clock
goes on by 1/60 s a frame, so two builds paint the same frames. Run them in turns a
few times and compare the ratio: what else the machine does changes the times.

## Tests

```powershell
cd native   # where the presets are
ctest --preset x64-windows-release --output-on-failure -j
cd ..
```

ctest starts every test in a process of its own, and `-j` runs as many at a
time as there are processors: about 5 seconds instead of 50. A test that writes
files puts them in `xgu::test::testDirectory("name")` (`TestDirectory.h`), a
folder named after the test, and not in a fixed folder under `%TEMP%`, which
another test running at the same time would empty.

Every change needs a test, and the project has four kinds:

- **Unit tests** (`native/tests/unit`) for parsing, the cascade, layout,
  hit testing, events and the bridge. Prefer these.
- **Golden image tests** (`native/tests/testdata/golden`) for anything that
  changes pixels. Set `XGU_UPDATE_GOLDEN=1` to regenerate the references, then
  **look at the new PNG before committing it** — a golden test that was updated
  without being looked at is worse than no test. A page has to come out exactly
  as its reference: a shadow that is one pixel off changes no channel by more
  than 5. On a mismatch the test says how far off the page is and writes
  `<name>.actual.png` and `<name>.diff.png` into the build directory. If the
  tests fail on your machine without your change, its processor or its fonts
  draw a little differently: `XGU_GOLDEN_LOOSE=1` allows for that, as CI does.
- **C# tests without Unity** (`unity/ManagedTests`) for the parts of the package that
  do not need it, such as the JSON of the bridge. The project compiles those sources
  and their tests from the package, with stand-ins for the few things they take from
  UnityEngine and NUnit. It needs a .NET SDK, downloads nothing and takes seconds:

  ```powershell
  dotnet run -c Release --project .\unity\ManagedTests
  ```

  Unity runs the same tests, except for those in `unity/ManagedTests` itself.
- **Unity PlayMode tests** (`unity/Packages/com.xploit.game_ui/Tests`) for the
  C# API and the real GPU path. These need Unity and a D3D12 device, so CI does
  not run them; run them locally when you touch C# or the plugin:

  ```powershell
  & "<Unity>\Editor\Unity.exe" -batchmode -force-d3d12 -projectPath .\unity\Sandbox `
      -runTests -testPlatform PlayMode -testResults .\build\test-results.xml -logFile .\build\editor.log
  ```

  Close the editor first — it holds `xploit_game_ui.dll` open and the build
  cannot replace it.

  The page runs on a thread of its own, and in batch mode frames come a fraction
  of a millisecond apart, so a test that waits a number of frames for it fails on
  a busy machine. Wait for what the test expects: `TestFrames.Until(() => ...)`,
  `TestFrames.UntilLogged(seconds, regex)`, or `TestFrames.Settle(frames)`, which
  lets some real time pass as well, when the test checks that nothing happens.

  The Sandbox uses the Input Manager. `InputSystemTests` covers the Input System with
  devices that exist only for the test, and is compiled when a project uses nothing
  else. After a change to `WebInputSource`, run all the tests in a copy of the Sandbox
  with `com.unity.inputsystem` in its manifest and *Active Input Handling* set to
  *Input System Package*.

  `Tests/Editor` has the tests of the editor code: the same command with
  `-testPlatform EditMode`.

**What a frame costs** is checked too. `tools\bench.ps1` runs the pages of
`native/tests/bench` and fails when one is over its budget, and CI runs it after
the tests. The budgets are relative, so they hold on a slow machine; the
[README there](native/tests/bench/README.md) says how. When a change is about speed,
compare it with a build without it and put the numbers into the commit message:

```powershell
.\tools\bench.ps1 -Baseline C:\before\bin\xgu_cli.exe
```

The two builds take turns, so other programs slow both down alike: trust the ratio,
not the milliseconds. When a page got cheaper, lower its budget in
`native/tests/bench/budgets.json`.

When you find yourself fixing a bug, write the failing test first. Several of
the trickiest bugs in this engine's history were cases where the *test* was
wrong and the engine was right; a test that fails for the stated reason is the
only way to tell those apart.

## Adding a CSS property

A longhand is one row of the table in `native/src/css/PropertyTable.cpp`: its name, where
the style keeps the value, what a change of it means for the frame, whether it is
inherited, and the functions that parse, apply, compare, blend and print it. The parser,
the cascade, transitions, invalidation and `getComputedStyle()` all read it there. Files to
touch:

1. `css/Properties.h`: the id in `PropertyId`. Longhands are in front of `Custom`.
2. `css/ComputedStyle.h`: the member of `StyleValues` that holds the value, set to the
   initial value of the property.
3. `css/PropertyTable.cpp`: the row, at the same place as the id. Most properties are of a
   kind that `css/PropertyRows.h` has already:

   ```cpp
   length<In<&S::rowGap>>(Id::RowGap, "row-gap", kLayout),
   keywords<In<&S::textAlign>, kTextAligns>(Id::TextAlign, "text-align", kTextLayout).inherits(),
   ```

   An unusual one starts with `row<Place>(...)` and names functions of its own: `parsedBy`,
   `appliedBy`, `writtenBy`, and `blendedBy` when it can be animated.
4. `css/Shorthands.cpp`, if a shorthand sets it, and `js/v8/ComputedStyleText.cpp` for the
   text of that shorthand.
5. The layout or the painter, which use the value.
6. A test, and the row in [docs/css-support.md](docs/css-support.md).

A property without a row does not compile, and neither does a row at the wrong place, or one
without a name or a function to parse, apply, compare, copy or print the value.
`PropertyTableTest` finds a row that writes into the member of another property. It takes
its values from `kSamples`; add one there when none of them is a value of the new property.

## Style

- **C++20**, built `/W4 /permissive- /utf-8`. A pull request should not add a
  warning. Run
  `clang-format` over the code you touch; `.clang-format` is in the repository
  root. The tree is not uniformly formatted yet, so please do not reformat files
  your change does not touch — a formatting diff buried in a fix is unreviewable.
- **English** for identifiers, comments, commit messages and documentation.
- **Comments explain why, not what.** A comment that restates the line below it
  will be removed in review. A comment that records a Skia quirk, a Yoga
  limitation or a decision that looks wrong until you know the context is worth
  a paragraph.
- **Naming:** namespace `xgu`, files `PascalCase.h`/`.cpp`, C ABI functions
  `xgu_snake_case`, C# namespace `Xploit.GameUI`.
- **Errors** go through `Result<T>`, not exceptions, and a V8 exception never
  crosses the C ABI boundary.
- Match the surrounding code. Consistency beats personal preference.

## Commits and pull requests

Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/):

```
feat(css): transitions and @keyframes animations
fix(layout): flex rows of inline children
perf: produce a frame only when something changed
docs: describe the damage-tracking rules
```

Scopes match the source directories: `core`, `dom`, `css`, `layout`, `text`,
`paint`, `js`, `bridge`, `input`, `render`, `devtools`, `capi`, `unity`, and also
`storage`, `tools`, `build` and `release`.

A pull request should:

1. Build clean and pass `ctest` on Windows.
2. Carry its tests in the same commit as the change.
3. Update [docs/css-support.md](docs/css-support.md) if it adds a feature or
   changes a deviation. **A new deviation from browser behaviour must be written
   down there.** That file is the project's contract with its users, and an
   undocumented deviation is a bug regardless of how reasonable it is.
4. Update [CHANGELOG.md](unity/Packages/com.xploit.game_ui/CHANGELOG.md) for a
   user-visible change.
5. Update [docs/guide.md](docs/guide.md) if it changes how a game UI is built:
   advice that is no longer the best way is replaced, a limitation that is gone
   leaves the guide, and a workaround it makes unnecessary gets a row in section 11.

Keep a pull request to one concern. A refactor bundled with a fix is two pull
requests.

## Licensing

By contributing you agree that your contribution is licensed under
[Apache-2.0](LICENSE), the project's licence, which includes its patent grant.

Do not add a dependency under a copyleft licence (GPL, LGPL, MPL) — the runtime
is deliberately free of them so that it can ship inside a commercial game. Any
new dependency goes into
[docs/THIRD-PARTY-NOTICES.md](docs/THIRD-PARTY-NOTICES.md) with its repository,
licence and redistribution terms, in the same pull request.

Do not commit Unity's headers, SDKs or any other file you did not write and are
not licensed to redistribute.

## Releases

Maintainers: [docs/RELEASING.md](docs/RELEASING.md) has the steps, and why part
of it cannot run in CI.

## Conduct

Participation is covered by the [Code of Conduct](CODE_OF_CONDUCT.md).
