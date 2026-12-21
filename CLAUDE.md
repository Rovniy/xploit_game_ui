# Working on xploit_game_ui

An HTML/CSS/JS runtime for game UI in Unity: a C++20 engine (lexbor, our own DOM
and CSS cascade, Yoga, Skia, V8) behind a C ABI, and a UPM package with the C# API.
[CONTRIBUTING.md](CONTRIBUTING.md) has the build, the tests, the code style and the
commit format; follow it. What is below is what an agent tends to miss.

## Where things are

- `native/`: the engine, the C ABI, the Unity plugin, `xgu_cli`, `xgu_host`, the tests
  (`native/tests/unit`, golden images in `native/tests/testdata/golden`).
- `unity/Packages/com.xploit.game_ui/`: the package (`Runtime`, `Editor`, `Tests`,
  `Samples~`). `unity/Sandbox` is the project the PlayMode tests run in.
- `docs/`: `guide.md` (how to build a game UI), `css-support.md` (what works and every
  deviation from a browser), `architecture.md`, `threading.md`, `devtools.md`,
  `RELEASING.md`. `docs/PLAN.md` is a local working plan, kept out of git.

## Commands

```powershell
.\tools\build.ps1                      # configure, build, ctest, copy the DLLs into the package
.\tools\build.ps1 -SkipTests -SkipCopy # just build
ctest --preset x64-windows-release --output-on-failure -j   # about 5 s
.\native\out\x64-windows-release\bin\xgu_cli.exe render page.html out.png --frames 30
```

`xgu_cli` prints `console.log` of the page, which makes it the quickest way to check
how the engine behaves before writing about it or changing it. The Unity editor holds
`xploit_game_ui.dll` open: a copy into the package fails while it runs.

## Documentation is part of a change

Everything in the repository is in English.

A change that a user of the package can notice updates, in the same commit:

- **`docs/guide.md`** when it changes how a game UI is built: a feature that makes a
  workaround unnecessary, a limitation that is gone or new, a behaviour that changed,
  a trap found in a real project. Keep the guide true for the current version:
  - replace advice that is no longer the best way, rather than adding next to it;
  - remove a "not yet" line, or a row of the *What is not there yet* table, once
    the thing exists;
  - when a fix makes a known workaround unnecessary, add a row to section 11, *Pages
    made for an older version*, with the version that fixed it;
  - write a new section when a whole topic is missing, and add it to the contents
    at the top.
- **`docs/css-support.md`** for a new or changed feature, and for every deviation
  from a browser, which is a numbered item of its own.
- **the package `README.md`** for the C# API, and **`CHANGELOG.md`** under
  `[Unreleased]`.
- **`README.md`** when *What works* or *What it deliberately does not do* changes.

Check every sentence you write against the code, a test or a run of `xgu_cli`.
A guide that promises something the engine does not do is worse than no guide.
Write as the existing documents do: short plain sentences, concrete examples, the
reason for a rule next to the rule, no marketing.

## Before a commit

- The native tests pass (`ctest`). Run the PlayMode tests when C#, the plugin or the
  GPU path changed (the command is in CONTRIBUTING.md).
- A bug fix comes with a test that failed before it.
- Commits are signed. If signing fails, ask; do not turn it off.
