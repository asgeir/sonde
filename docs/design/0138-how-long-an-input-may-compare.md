# 0138: How long an input may compare

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Give an input's comparison a time budget, and compare values as read (0138)" (2026-12-21) |
| **Created** | 2026-12-21 |
| **Updated** | 2026-12-22 |
| **Updates** | [0130](0130-what-an-input-changed.md) (what an input changed): D3 |
| **Related** | [0137](0137-what-an-input-compares-in-a-large-window.md) (what an input compares), [0016](0016-main-thread-stack-samples.md) (stalls) |

## Summary

An input's reply compares the window before and after the input (0130). Both walks run on
the application's GUI thread, and only the number of objects bounds them, not their time.
On a slow machine the walks freeze the application, and Sonde's own stall detector reports
the freeze. This design makes each value cheaper to compare, and gives up the comparison
when the walk before the input takes longer than 100 ms.

## Motivation

In PR 159's Windows MSVC job (a Debug build), on 2026-12-21, `stress.js repeat 30` failed
"the UI never froze": acme-orders' main thread was blocked for about 277 ms. The stack
sample put the block in Sonde, in `InputChanges::report` reading property values for the
walk after the input, inside `input_keys` (which ran 197 ms) and `input_text` (174 ms).
The rough edge of 2026-12-21 records it.

0130's D3 bounded the cost by objects, at most 500, because a time limit would make whether
a reply has its changes depend on the machine's load. It estimated 3 µs a value on a Mac
and 40 µs on an overloaded CI runner. Measured on 2026-12-21 in acme-orders (32 objects,
1,139 values), with `sonde run` timing 40 calls each:

| | Mac, Debug | Windows CI, Debug |
|---|---|---|
| One walk (`state_snapshot`) | 3.2 ms (2.8 µs a value) | — |
| `input_keys` with its two walks | 7.9 ms | 197 ms (the stall's call) |

Windows CI ran the same input about 25 times slower than the Mac, about 70 µs a value. At
that rate a window of 500 objects with 45 values each would take about 1.5 s a walk. The
object limit keeps the reply short. It doesn't keep the application responsive.

A spike on the Mac (reverted) timed the input calls with the walk reading each value
without turning it into JSON text: 4.5 ms an input instead of 7.9. Turning a value into
JSON text (`variantToJson`, then `jsonText`) is about half the cost of the walks.

## Prior art

### The MCP specification

Checked on 2026-12-21:

- [2026-07-28/basic/utilities/progress](https://modelcontextprotocol.io/specification/2026-07-28/basic/utilities/progress):
  a server may send progress notifications. Nothing bounds a server's own work.
- [2026-07-28/basic/utilities/cancellation](https://modelcontextprotocol.io/specification/2026-07-28/basic/utilities/cancellation):
  "Implementations SHOULD establish timeouts for all sent requests". That is the sender's
  timeout, after which it cancels. It doesn't say how long a server may block its host.
- The Tasks extension and the other SEPs in `docs/research/mcp-seps-2026-12.md`: nothing
  about a server's cost to the application it runs in.

*Nothing to use.* The question is how much of the application's GUI thread Sonde may take,
which is inside the server.

### Other prior art

- **The Long Tasks API** ([wicg.github.io/longtasks](https://wicg.github.io/longtasks/)):
  a browser reports a task on the main thread "whose duration exceeds 50ms" as long, from
  the RAIL model's aim of answering input within 100 ms. *Used* for the order of the
  budget: one walk stays well inside the 100 ms an input should take to answer.
- **0130's D3 option B:** a time limit of 50 ms for the first walk, rejected then because
  whether a reply has its changes would depend on load. The measurement above is the new
  evidence: the object limit doesn't bound the freeze, and only a time limit can.

## Decisions

### D1. What a walk keeps of each value

- **A (recommended): the value as read (a `QVariant`), turned into text only for a change.**
  The comparison uses `QVariant`'s equality. A type that has no equality operator in Qt's
  type system is compared by its text, as now. In the spike, about half of each walk's time
  is saved. `state_snapshot`'s own snapshots keep their text, since they are read later and
  their reply counts values.
- B: text, as now. Simpler, and it costs twice as much.

*Decided (2026-12-21):* A, as recommended.

### D2. What bounds a walk's time

- **A (recommended): a budget of 100 ms for the walk before the input.** It is timed as it
  goes. Past 100 ms it stops, the input goes ahead, and there is no walk after it. The reply
  ends "Not compared: reading the window took more than 100 ms; to see what changed, use
  state_snapshot and state_diff", like the reply for a window of more than 500 objects. The
  walk after the input reads the same objects, so it costs about the same: two walks stay
  under about 200 ms, below the stall detector's 250 ms. Whether a reply is compared then
  depends on the machine. On Windows CI, acme-orders would take about 40 ms a walk with D1,
  a margin of 2.5 times.
- B: the same budget, but compare the objects walked so far. The walk is breadth-first, so
  it would keep the containers and lose the fields inside them, where most changes are.
  The reply would also have to say which part was compared.
- C: only the object limit, as now (0130's D3). The freeze grows with the machine's
  slowness, and on Windows CI it already passes the stall threshold.
- D: walk in slices across turns of the event loop. Nothing is lost and nothing freezes,
  but the application runs between slices, so the "before" mixes moments. It is also much
  more code: `record()` happens before the input is sent, and would have to wait.

The 500-object limit stays: it is checked first, without reading any values.

*Decided (2026-12-21):* A, as recommended.

## Design

`takeSnapshot()` gains, for an input's walk (`shownOnly`), a deadline and a mode that keeps
each value as a `QVariant`. `ObjectState` holds either the text or the variant.
`diffEntries()` compares variants when both sides have them, and turns into text only what
it lists. `InputChanges::record()` takes the walk with a deadline 100 ms ahead. If the
deadline passes, it keeps no snapshot and records why, as it does for a window of more than
500 objects (`m_tooMany`), and `report()` says "Not compared". `state_diff {"from":
"input"}` answers as it does when there is no input snapshot, with the reason.

A unit test sets a shorter budget through `inputchanges_p.h` and checks the reply. A test
that checks the default budget would be a timing test, so there is none. The smoke test's
`stress.js` check stays as it is: it found this.

## Alternatives considered

- **Leaving Sonde's own calls out of the stall detector, or out of `stress.js`'s check.**
  The application did freeze, and its user would see it. The stall's message already names
  Sonde's calls; hiding them would hide what this design fixes.
- **Raising the stall threshold in CI.** The same, and only for CI.

## Open questions

- The stall of 2026-12-21 spanned two calls, one input's walk after it and the next one's
  walk before it, because the stall detector's heartbeat can't run between two queued
  calls. With D2, two walks of 100 ms each still fit under 250 ms. A script that sends
  inputs back to back with `settleMs: 0` can still get close.

## Implementation notes

In "Give an input's comparison a time budget, and compare values as read (0138)" (2026-12-21):

- **Which values are kept as read (D1).** A value kept as read is turned into text after
  the input, when what it points to may be gone. So only values that hold no pointer
  are kept: Qt's own types that can be compared, and enumerations, but not pointers,
  `QVariantList`, `QVariantMap`, `QVariantHash`, `QVariantPair`, a nested `QVariant`
  or a model index. Those, and the application's own types, are turned into text as
  they are read, as before (`keepsAsRead()`). When two values kept as read differ,
  their texts are compared too, so a NaN that reads the same both times isn't a
  change.
- **Measured** with `sonde run` in acme-orders on a Mac (Debug): an input call took
  4.8–5.9 ms, down from 7.9 ms, close to the spike's 4.5 ms.
- **`state_diff {"from": "input"}` after an input that wasn't compared** still compares
  with the last input that was, as after a window of more than 500 objects. The design
  said it would answer as when there is no input snapshot. That is unchanged here, for
  both cases alike.
- **The test** sets a budget of 0, which has passed before the walk starts, so it
  doesn't depend on the machine's speed (`InputChanges::setBudgetForTests()`).
- "Fix what the review of 1.21.0 found" (2026-12-22): the walk after the input has a limit too. D2 held that it
  reads the same objects, but an input may make many more. It has twice the budget, so
  that a window near the limit isn't given up only because the second walk ran slower,
  and the reply then points to `state_diff {"from": "input"}`.

## References

- The rough edge "Sonde's own comparison after an input counts as the application freezing"
  (2026-12-21), in [rough-edges.md](../rough-edges.md).
- [0130](0130-what-an-input-changed.md), D3.
