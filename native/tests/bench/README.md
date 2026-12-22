# Bench pages

What a frame costs when one thing changes in it. `tools/bench.ps1` runs every page with
`xgu_cli bench` and compares it with `budgets.json`; CI does the same after the tests.
A page can also be run on its own:

```powershell
.\native\out\x64-windows-release\bin\xgu_cli.exe bench native\tests\bench\hud-text.html --width 1280 --height 720
```

| Page | Every frame |
|---|---|
| `hud-idle` | a script writes the text that is there already |
| `hud-transform` | the arrow of the map turns |
| `hud-width` | the health bar gets another width |
| `hud-text` | the gold counter gets another number |
| `inventory` | one of 800 cells, all in the view, is selected or not any more |
| `list-hover-*` | the mouse goes on to another row |
| `list-transform-*` | the icon of one row moves |
| `list-class-*` | one row gets or loses a class |
| `list-text-*` | the number of one row changes |
| `list-theme-*` | a class on `<body>` changes the colour of every row |
| `list-rebuild-*` | `innerHTML` makes the list again |
| `calibrate` | a script walks through a table and changes nothing: the speed of the machine |

The HUD has about 90 elements. The lists have 50 or 1000 rows of four elements, of which
29 are in the view.

## Budgets

They have to hold on a slow machine that others use too, so none of them is in
milliseconds.

- `cost`: the median frame of the page divided by that of `calibrate.html`, which takes
  about 1 ms on a desktop processor.
- `growth`: the cost with 1000 rows divided by the cost with 50. It finds what became
  slower with the size of the page only.
- `damage` and `published`: the pixels that the last frame redrew, and the frames that
  were drawn at all. These do not depend on the machine.

`mouse` is the column in which the mouse goes down, and `frames` replaces the number at
the top for a page that takes long.

When a page gets cheaper, lower its budget in the same commit, or the next change can
take the gain back without a word. Leave a factor of about 2.5 to the measured `cost`
and 1.5 to the `growth`, and round it.
