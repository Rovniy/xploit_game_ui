# Frame timers and short-lived UI

Reviewed on 19 December 2026 against [0.11.0, `9ddba0701e806308f2fed57db2fec6d91bdac4c9`](https://github.com/Rovniy/xploit_game_ui/commit/9ddba0701e806308f2fed57db2fec6d91bdac4c9).

## What the player sees

A reward message created by a dynamically loaded script could disappear
before the player saw it. In the [baseline Windows build](https://github.com/Rovniy/xploit_game_ui/actions/runs/50443359994),
the script saw 0 ms on a frame whose timestamp was already 17 ms. Its
12 ms timeout ran before the first paint of the message. A longer delay
can fail the same way after a slow frame.

Save this as `reward.html` and run
`xgu_cli render reward.html first.png --width 410 --height 152 --frames 1`.
Repeat with `--frames 2` and a different output name. At 60 Hz the first
image should show the reward and the second should show the expired state.

```html
<body style="background:#101925;color:white;font-size:24px">
  <div id="reward">Waiting</div>
  <script>
    requestAnimationFrame(() => {
      const script = document.createElement('script');
      script.text = `
        const label = document.getElementById('reward');
        label.textContent = 'Reward received';
        setTimeout(() => label.textContent = 'Reward hidden', 12);
      `;
      document.head.appendChild(script);
    });
  </script>
</body>
```

## Findings and changes

| Priority | Reproduction and impact | Fix |
| --- | --- | --- |
| High | Insert a script between ticks as above. The view clock had moved but the script used the previous JavaScript time. | [Start the frame](../native/src/js/v8/V8Runtime.cpp#L282) before evaluating inserted scripts. [Capture eligible timers](../native/src/js/v8/Timers.cpp#L157) before script runs so even zero-delay timers wait for the next tick. |
| High | Pass a delay whose numeric conversion throws, such as a Symbol. The caller caught an exception but an interval kept running without a returned ID. | [Stop registration](../native/src/js/v8/Timers.cpp#L73) before allocating an ID or holding the callback. |
| Medium | Tick a 100 ms interval at 0, 350, 351, 399 and 400 ms. It fired at 350 and 351, then missed 400. A countdown could advance twice in quick succession. | [Skip missed deadlines](../native/src/js/v8/Timers.cpp#L200) in one step and retain the original cadence. The callback now runs at 350 and 400. |
| Medium | Clearing a frame ID with `clearTimeout` lost a pending highlight. Passing a timeout ID to `cancelAnimationFrame` dropped a data update. | Restrict cancellation to [timers](../native/src/js/v8/Timers.cpp#L124) or [frame callbacks](../native/src/js/v8/Timers.cpp#L142). Timeouts and intervals can still cancel one another. |
| Medium at high load | Each due callback searched the pending list from the beginning. Cancelling a batch repeated the scan for every ID. Both costs grew quadratically. | [Dispatch by index](../native/src/js/v8/Timers.cpp#L170) and [cancel by binary search](../native/src/js/v8/Timers.cpp#L23). Only sort out-of-order deadlines, preserving registration order on ties. |

Callbacks can append entries, trigger microtasks and cancel later callbacks.
The queue stays in ID order. Only indices survive across calls into script,
and compaction happens after the batch. The work per tick is linear in the
pending count for ordered deadlines, plus a stable sort for an unordered
batch. Cancellation takes logarithmic time per ID.

## Scheduling cost

Windows x64, MSVC 19.44, C++20, `/O2`, V8 13.0.245.25. A small local host
compiled each revision's `Timers.cpp` against the same V8 DLL. It supplied
the context, callback invocation and microtask checkpoint. The figures
exclude layout, paint, GPU work and Unity.

Each run simulated 120 ticks at 60 Hz. One warmup run preceded five measured
runs per revision, alternating which revision ran first. Values are the
median of the per-run medians in milliseconds per tick.

| Work per tick | Entries | 0.11.0 | Patched |
| --- | ---: | ---: | ---: |
| Fire 10 ms intervals | 32 | 0.0049 | 0.0035 |
| Fire 10 ms intervals | 1,000 | 0.2538 | 0.0620 |
| Fire 10 ms intervals | 5,000 | 5.2524 | 0.3031 |
| Register and cancel in reverse order | 1,000 | 0.2196 | 0.0544 |
| Register and cancel in reverse order | 5,000 | 4.9881 | 0.2914 |
| Leave 5,000 timeouts pending | 5,000 | 0.0062 | 0.0066 |

The active case increments a counter once per callback. Both versions
produced 595,000 calls at 5,000 intervals. The cancellation case uses
10-second timeouts inside each animation frame. The pending case schedules
60-second timeouts once. Both checks produced zero timeout calls.
The largest gain is in busy batches. Pending timers still require a scan.

## Verification and follow-up

- [Five regression tests](../native/tests/unit/TimerTest.cpp#L376) drive the
  public API clock, including a callback that adds 256 timers and cancels a
  due callback. The local V8 host reproduced the four failures and passed
  all five scenarios after the fix, simulating the script insertion step.
- A separate ordered-dispatch check scheduled 8,000 timeouts and made 3,000
  cancellation attempts. Both revisions delivered the expected 5,499
  callbacks in order. Eleven interval periods from 4 to 1,000 ms matched
  the expected deadlines across repeated timestamps and a long stall.
- The changed C++ lines passed clang-format 19.1.5. The isolated timer build
  passed MSVC `/W4 /WX`. The full Windows test suite runs in the PR workflow.
- The review covered the path from [Unity's tick](../unity/Packages/com.xploit.game_ui/Runtime/HtmlViewManager.cs#L241)
  through the [view clock](../native/src/core/Runtime.cpp#L342) to CPU paint.
  Unity PlayMode and D3D12 were unavailable locally. Check an overlay during
  pause, resume and scene loading on a real device before drawing FPS conclusions.
  Scripts using the wrong cancellation function need to switch to the
  matching API.
