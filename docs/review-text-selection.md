# Text selection review

19 December 2026 · [baseline 1746c8a3e24a31b24f0d1549d7dffcc7de813625](https://github.com/Rovniy/xploit_game_ui/commit/1746c8a3e24a31b24f0d1549d7dffcc7de813625)

## What went wrong

A script highlighting a character in a player name could overwrite the wrong
character on the next keystroke. For example, run this on a focused input.

```js
field.value = 'Я🎮z';
field.setSelectionRange(1, 3);
console.log(field.value.slice(field.selectionStart, field.selectionEnd));
```

Type `X`. The original callbacks and editing model produced `X🎮z`. The fix
selects the gamepad and produces `ЯXz`. The initial caret now reports 4,
matching `field.value.length`. It used to report 7, the encoded byte length.

I traced the path from [script](../native/src/js/v8/DomBindings.cpp#L1210)
through [editing](../native/src/dom/TextControl.cpp#L183),
[typed input](../native/src/input/InputRouter.cpp#L568) and
[painting](../native/src/paint/Painter.cpp#L289). The patch focuses on script
selection. It leaves the preceding frame damage fix intact.

| Priority | Finding and user impact | Resolution |
| --- | --- | --- |
| High | The [old binding](https://github.com/Rovniy/xploit_game_ui/blob/1746c8a3e24a31b24f0d1549d7dffcc7de813625/native/src/js/v8/DomBindings.cpp#L1210-L1233) used byte positions. Scripts selecting non-ASCII names or chat text could replace a different character. | Pass UTF-16 indices directly through both getters and the setter. Keep the existing rule that a position inside a surrogate pair moves to its start. |
| Medium | A reversed range selected intervening text. Even a throwing call such as `setSelectionRange(0, Symbol())` could reset the selection before the exception reached the caller. | [Convert both arguments](../native/src/js/v8/DomBindings.cpp#L1222) as unsigned 32-bit values before editing. Collapse reversed script ranges at the end. Preserve backwards mouse drags. |
| Medium | Reading the endpoints copied prefixes. Setting them encoded the whole value twice and decoded two prefixes. Even an identical selection [marked the document dirty](../native/src/dom/Node.cpp#L191), defeating the [idle check](../native/src/core/View.cpp#L226). | Remove the offset conversions. The model reports whether either clamped endpoint moved. Script calls to `select()` and `setSelectionRange` only request paint on a change. |

Scripts that previously calculated UTF-8 byte counts should remove that workaround.
For example, use `field.value.length` to move to the end. Passing `-1` as the
end now converts to 4294967295 and clamps to the string length.

## Measurement

Median milliseconds for 1,000 iterations on the same Linux host, GCC 14.2
with `-O2` and Node 24.24.0. Seven measured batches followed two warmups.
An isolated Node addon compiled the selection callbacks from each revision
against the native DOM model. It supplied a fixed element in place of the
runtime wrapper lookup. ASCII keeps both versions on identical boundaries.
The checksum matched for every size.

| String length | Baseline (ms) | Patched (ms) |
| ---: | ---: | ---: |
| 64 | 1.031 | 0.074 |
| 4,096 | 53.574 | 0.085 |
| 16,384 | 187.326 | 0.050 |

The small patched times vary with warmup and scheduling. The useful result is
that the callbacks no longer scan the string. This measures no layout, paint,
Unity frame time or GPU throughput. To repeat the workload in a page, time
each call to `batch` after assigning `field.value = 'abcd'.repeat(n / 4)`.

```js
function batch(field, n) {
    let sum = 0;
    for (let i = 0; i < 1000; ++i) {
        const inset = 28 * (i % 2);
        field.setSelectionRange(inset, n - inset);
        sum += field.selectionStart + field.selectionEnd;
    }
    return sum;
}
```

## Verification and remaining risks

- GoogleTest 1.15.2 on Linux passed 51 baseline and 52 patched tests from
  Atom, CSS parser, DOM and [TextControl](../native/tests/unit/TextControlTest.cpp#L194).
  The patched subset also passed ASan and UBSan. LeakSanitizer could not
  run under tracing. The rerun disabled leak detection.
- Both [InputTest scripts](../native/tests/unit/InputTest.cpp#L741) failed on
  the baseline and passed with the isolated callbacks. The harness forwarded
  typing to `insertText` and simulated focus and event delivery. An additional
  1,521 range combinations checked boundaries, exceptions and repeat calls.
- GCC syntax checks on the model and its unit tests passed with unused parameter
  warnings excluded for existing empty callbacks in `Document.h`.
  The Windows build, full C ABI tests, golden images, Unity PlayMode,
  D3D12 and clang-format were unavailable locally. Run `ctest --preset
  x64-windows-release --output-on-failure` from `native` after building.
  Check the visual caret on both sides of an emoji in the host.
- **Medium, separate focus review.** [Pointer focus](../native/src/input/InputRouter.cpp#L41)
  checks `disabled`. [Script focus](../native/src/input/InputRouter.h#L82)
  goes directly to [setFocus](../native/src/input/InputRouter.cpp#L198),
  which checks connectivity but omits that guard. Test calling `focus()`
  on a disabled input and disabling a focused field before typing. This is a
  code inspection finding pending a full host reproduction.
- **Low, profiling follow-up.** [Caret painting](../native/src/text/InlineContent.cpp#L377)
  still computes the UTF-16 length by scanning the paragraph. Profile long
  focused textareas in the real renderer before adding a cache. Surrogate
  protection also does not imply whole grapheme selection for joined emoji.
