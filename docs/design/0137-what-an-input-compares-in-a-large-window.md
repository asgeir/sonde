# 0137: What an input compares in a large window

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Compare what can be seen of a large window after an input (0137)" (2026-12-20) |
| **Created** | 2026-12-20 |
| **Updated** | 2026-12-22 |
| **Updates** | [0130](0130-what-an-input-changed.md) (what an input changed): D2 |
| **Related** | [0013](0013-models-state-and-layout.md) (state snapshots) |

## Summary

An input's reply says what the input changed in its window (0130), but not in a window
with more than 500 objects, and the windows of real applications have more: every input
reply in Kate and Dolphin ended "Not compared". Most of those objects can't be seen. This
design leaves out what is under a hidden widget, and the QActions, so that such a window
is compared, and compared faster.

## Motivation

In the second KDE field test (2026-12-19), each input reply in Kate and Dolphin ended
"Not compared: 501 objects in the window, more than 500; to see what changed, use
state_snapshot and state_diff." Two runs called it noise; none called `state_diff`
instead (the rough edge of 2026-12-20).

0130's D2 compares the window the input went to, hidden objects included, and D3 stops at
500 objects, for the cost: two walks of the window per input, about 3 µs a property value
on a Mac (Debug) and up to 40 µs on an overloaded CI runner. The rough edge suggested
comparing only the window that got the events, which 0130 already does: the window
itself is the problem.

Measured on 2026-12-20 in the field test's images, with Sonde 1.20.1 injected and the
whole tree read with `object_tree {"visibleOnly": false}`:

| Window | Objects | Shown | Hidden subtrees (their objects) | QActions |
|---|---|---|---|---|
| Kate, one document open | 626 | 107 | 57 (302) | 217 |
| Dolphin, fresh, home folder | 246 | 96 | 29 (87) | 63 |

Kate's window is large because of what nobody sees: closed menus, the completion popup,
hidden tool views (302 objects under 57 hidden widgets), and actions (217; most of
them under the hidden menus, the rest children of the window). The part of the window
the user sees is 107 objects. Dolphin grows the same way as menus are opened, since a
menu is created on first use, as a child of the window, and stays.

## Prior art

### The MCP specification

Checked on 2026-12-20 against
[2025-11-25/server/tools](https://modelcontextprotocol.io/specification/2025-11-25/server/tools)
and [2026-07-28/server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools),
and the SEPs in `docs/research/mcp-seps-2026-12.md`: nothing about what a tool result
says of its side effects, or how much of it, as 0130 found two days earlier. *Nothing to
use.*

### Other prior art

- **Playwright MCP's snapshot** (read for 0130): an action's reply diffs the page's
  accessibility tree, which leaves out what isn't rendered (`display: none`,
  `visibility: hidden`, `aria-hidden`). *Used:* the idea that what can't be seen isn't
  compared, here as Qt's `visible`.
- **`object_tree`'s `visibleOnly`** (Sonde): skips hidden objects and what is below them,
  and folds QActions into a count, for the same reason: they are most of a large
  application's tree and seldom what an agent looks for. *Used* as the model, with one
  difference: a hidden widget itself is kept, so that one shown by the input is seen.
- **The rough edge on `signal_trace` (2026-12-19):** in Kate, most of a trace's
  emissions were QActions' `changed` and `enabledChanged`. The same actions would be
  most of an input's changes.

## Decisions

### D1. What is left out of the comparison

- **A (recommended): what is under a hidden widget or item.** A hidden one is compared by
  its own values, so "visible: false → true" shows one the input showed; what is under it
  isn't walked, before or after the input, so both walks cover the same objects. For
  every window, not only large ones: what is under a hidden widget can't have changed
  anything the user sees. Kate's window goes from 626 to 164 objects with D2, well
  under 500; each input costs about a quarter of what it did.
- B: the part of the window around the target: the largest ancestor of the input's target
  with at most 500 objects. In Kate, the central widget (263 objects), which has the
  editor and the status bar; a change elsewhere in the window, such as its title, isn't
  seen.
- C: keep the window, and say "Not compared" once in a session, not after each input.
  Quieter, but such an application still gets no comparison.
- D: raise the limit. Kate's 626 objects at 45 values each would take about 85 ms a walk
  on a Mac and over a second on a slow CI runner, and the next application is larger.

*Decided (2026-12-20):* A, as recommended.

### D2. QActions

- **A (recommended): left out of the comparison.** What an action's state does, a button
  enabled, a menu entry checked, shows in the widgets that show it, which are compared;
  217 of Kate's 626 objects are actions. A reply about a menu says what the menu showed
  anyway, and `action_list` lists them.
- B: compared, as now. With D1's A, Kate's window would be 164 objects plus the actions
  that are children of the window rather than of a hidden menu.

*Decided (2026-12-20):* A, as recommended.

### D3. A window that is still larger than 500

- **A (recommended): "Not compared", as now,** with the objects counted after D1 and D2.
  Neither field-test application comes near it, and the line says what to use instead.
- B: fall back to D1's B, the part around the target. Gives such a window something, at
  the cost of a second rule an agent has to understand from the reply.

*Decided (2026-12-20):* A, as recommended.

## Design

Assuming the recommendations:

1. **The walk** that records the window before an input (`InputChanges::record()`,
   `src/core/statetools.cpp`) takes the objects as `state_snapshot` does, but doesn't go
   below an object whose `visible` is false, and leaves out QActions (and their
   subclasses). The ids of the hidden objects it stopped at are kept with the record.
2. **The walk after the input** goes the same way and also stops at those ids, so an
   object the input showed is compared by its own values, `visible` among them, and what
   is under it isn't listed as new.
3. **The count** against `kMaxInputObjects` is of the objects this walk takes; the "Not
   compared" line is unchanged.
4. **`state_diff {"from": "input"}`** compares the same objects as the reply: the record
   is the snapshot "input", and its walk's rule goes with it. `state_snapshot` and
   `state_diff` between named snapshots are unchanged: they still walk everything.
5. **The guide:** tools.md, where 0130's comparison is described, says what is left out.

## Alternatives considered

- **Comparing only shown objects, the hidden ones not at all.** One the input shows, the
  usual effect of a click on a button that opens a panel, would be a new object, not a
  change; keeping the hidden one's own values says "visible: false → true" in the same
  list as every other change.
- **Leaving out objects with no `visible` property** (models, timers, layouts). A model's
  `rowCount` is often what an input changed.

## Open questions

- Whether hiding something during an input (a menu closing after a choice) brings its
  objects' last changes into the reply: they are walked before and stopped at after.
  The walk after the input should stop where either walk found the object hidden.
- Whether a larger application than Kate needs D3's B.

## Implementation notes

"Compare what can be seen of a large window after an input (0137)" (2026-12-20):

- **The first open question is answered as it proposed.** The walk after the input
  stops where the walk before it stopped and also where an object is hidden now; what
  is below an object the input hid is dropped from the "before" side, so a menu that
  closed says `visible true -> false` and none of its entries is listed as gone.
  `state_diff {"from": "input"}` compares the same way.
- **Checked in Kate** (the field test's image, this branch's Sonde injected, a document
  open): typing five characters replied with the save button enabled, the status bar's
  cursor position `1:1 -> 1:6` and the window's `windowModified`, where 1.20.1 replied
  "Not compared: 501 objects in the window". A `state_diff {"from": "input"}` a moment
  later showed the completion popup that the typing opened, `visible false -> true`,
  with its geometry, and nothing of what is in it as new.
- **Hidden** is a `visible` property that is false, as `object_tree`'s `visibleOnly`
  reads it: a widget, a Qt Quick item or a window. An object with no such property,
  such as a model, is walked as before.
- "Fix what the review of 1.21.0 found" (2026-12-22): `state_diff` refuses `input` against a full snapshot,
  since what only one of them read showed as new, gone or changed; and a `visible` that
  the application's own C++ class declares isn't read (0133).

## References

- The rough edge "every input reply in a large application says 'Not compared'"
  (2026-12-20), in [rough-edges.md](../rough-edges.md#open).
- [0130](0130-what-an-input-changed.md) D2 and D3.
