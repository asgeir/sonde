# 0107: Counting connections safely

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-13 |
| **Updated** | 2026-12-13 |
| **Implemented in** | "Count a signal's connections inside Qt's reference (0107)" (2026-12-13) |
| **Updates** | [0103](0103-slots-in-signal-traces.md) (section 8: how much wasn't seen) |
| **Related** | [0032](0032-threadsanitizer-in-ci.md) (ThreadSanitizer in CI), [0086](0086-traces-in-the-order-signals-began.md) (traces in the order signals began) |

## Summary

A trace or watch with `slots` counts each traced signal's connections as its emission
begins, with `QObject::receivers()`, called from Qt's signal begin callback. That call can
read memory another thread has just freed: ThreadSanitizer found it, and an application
can crash from it. This design counts from the slot callback of Sonde's own connection to
the signal instead, where Qt holds the reference that keeps the memory alive. The count
then arrives during the emission rather than at its start, so it moves from each
emission's event to the signal's summary; and signals Sonde only follows across threads,
which it isn't connected to, are no longer counted.

## Motivation

On [#89](https://github.com/asgeir/sonde/pull/89), CI's TSan job reported a
heap-use-after-free in `receiversOf()` (`src/core/signaltrace.cpp`), in the slots test
`CountingConnectionsFromTheBeginCallbackDoesntDeadlock`: the main thread, in Sonde's begin
callback for `poked()`, read the sender's connection list after a worker thread, ending
its own emission of `poked()`, had freed it.

In Qt's source (6.8, and the same in 6.12.1):

- A sender keeps its connections in a vector indexed by signal, with room for a multiple
  of 8. Connecting a signal past that room makes a bigger vector and puts the old one on
  an orphan list (`ConnectionData::resizeSignalVector()`).
- `doActivate()` frees the orphans at the end of every emission
  (`cleanOrphanedConnections()`), but only when no emission holds a reference to the
  connection data: it takes one (`ConnectionDataPointer`) before reading the vector.
- The signal begin callback runs before `doActivate()` takes that reference.
- `QObject::receivers()` first asks `isSignalConnected()`, which reads the vector with
  neither the sender's lock nor a reference; only then does it lock and count.

So while Sonde's begin callback is in `receivers()`, another thread can connect a signal
past the vector's room, and a third can end an emission and free the vector Sonde is
reading. Qt documents connecting and emitting from any thread as safe; it doesn't say
that of `receivers()`, so the bug is Sonde's. 0103's spike (its spike 1) looked for a
deadlock, which there isn't, and connected the same signal throughout, so the vector
never grew.

The test hit it only after "Don't call a functor another thread just connected in the
slots test" (2026-12-13) made its connecting thread use `nudged()`, a signal past the
vector's room; before that, it reached a different race, in Qt, rarely. Nothing in Sonde
is released with it: 0103 is in "Unreleased".

## Prior art

### The MCP specification

Checked against revision 2026-07-28
([specification](https://modelcontextprotocol.io/specification/2026-07-28)): nothing
targets how a server reads its own process's state. *Not applicable;* no message or
field of the protocol changes.

### Other prior art

- **Qt's `doActivate()`**
  ([qobject.cpp, 6.8](https://github.com/qt/qtbase/blob/6.8/src/corelib/kernel/qobject.cpp)):
  takes a `ConnectionDataPointer` before reading the vector, and calls the slot callbacks
  inside it. *Used:* the count moves inside it (D1).
- **`QObject::isSignalConnected(const QMetaMethod &)`** (same file): public, and reads
  the vector under the sender's lock, which no orphan cleanup can free from under.
  *Considered* for D1's option C and D3's option B: it says whether, not how many.
- **GammaRay**
  ([outboundconnectionsmodel.cpp](https://github.com/KDAB/GammaRay/blob/master/core/tools/objectinspector/outboundconnectionsmodel.cpp)):
  includes `private/qobject_p.h` and walks `QObjectPrivate::connections` itself, with
  neither lock nor reference. *Not suitable:* Sonde doesn't use Qt's private headers
  ([signalspy.cpp](../../src/core/signalspy.cpp) says why), and the walk has the same race.

## Decisions

### D1. Where Sonde counts a signal's connections

- **A (recommended): in the slot callback for Sonde's own connection to the signal.** A
  trace's handler and a watch's watcher are each connected to the signal by method index,
  `Qt::DirectConnection` ([signaltrace.cpp](../../src/core/signaltrace.cpp),
  [signaltools.cpp](../../src/core/signaltools.cpp)), so Qt calls the slot begin callback
  for that connection on the emitting thread, inside `doActivate()`'s reference. There
  `receivers()` is safe: no orphan is freed while the reference is held. Public API, and
  as exact as today. Costs: the count is known only once Sonde's connection is reached in
  the emission, not as it begins (D2); a signal Sonde has no connection to isn't counted
  (D3); an emission whose Sonde connection was just removed, as a trace stops, gets no
  count.
- B: hold Qt's reference around `receivers()` in the begin callback, with Qt's private
  `ConnectionDataPointer`. Exact, at the start, for every signal. But Sonde would build
  against `Qt6::CorePrivate`, whose headers Debian and Ubuntu ship in a package of their
  own (`qt6-base-private-dev`), and depend on `QObjectPrivate`, which may change in any
  minor release.
- C: ask `QObject::isSignalConnected()`, which locks: safe and public, but a yes or no.
  The summary could say "some connections not seen", not how many.
- D: stop counting. The summary would list what was seen, and say nothing of what wasn't.

*Decided (2026-12-13):* A, as recommended.

### D2. Where the count goes, now that it comes during the emission

- **A (recommended): the signal's summary only.** At the emission's start Sonde records
  the emission as now, without `connected`; the count, when Sonde's connection is
  reached, is added to the signal's totals ("3 connected: 1 direct, 1 queued, 1 not
  seen"). An emission without a count makes the summary say "at most", as other
  uncertain counts do. The emission's event loses its `connected` field, which is
  unreleased. Cost: an agent reading events one by one doesn't see a per-emission count.
- B: write each emission's event from Sonde's own slot, with the count. But the event
  would follow the slots connected before Sonde's, and the order lines would no longer
  be in the order signals began (0086).
- C: a second event per emission carrying the count. Twice the events, for a number the
  summary already gives.

*Decided (2026-12-13):* A, as recommended.

### D3. Signals Sonde only follows

A trace with `slots` follows queued deliveries into objects it doesn't trace (0103,
section 5), and records their emissions; Sonde isn't connected to their signals, so D1's
callback never comes.

- **A (recommended): no count for them.** Their summary lines list what was seen, without
  "connected". They are a step removed from what the agent asked to trace.
- B: `isSignalConnected()` for them, so the line can say "some not seen" when the signal
  has connections Sonde saw none of.

*Decided (2026-12-13):* A, as recommended.

## Design

- `beginEmission()` no longer calls `receiversOf()`; it records the emission with
  `connected` −1.
- `slotBegin()`, for a receiver that `isSondes()`, and when the emission on top of the
  stack has a trace that records slots, counts with `receiversOf()` minus Sonde's own
  connections, once per emission, and adds it to that signal's totals in each such
  trace's slot log (`SlotLog::noteConnected()`). The frame keeps whether it was counted,
  so a second Sonde connection to the same signal doesn't count again.
- `noteEmission()` stops taking `connected`; an emission still uncounted at its end
  callback marks the signal's line "at most".
- The emission event's `connected` field goes. Followed signals get no count.
- The tools guide's "Which slots ran?" and 0103's section 8 are read against this; 0103
  gets an "Updated by" link.
- Tests: the slots test keeps connecting `nudged()` while `poked()` is emitted, since
  that is what grows the vector; CI's TSan job is what sees the race. The count tests
  stay, and one more checks that a traced signal connected only to functors still says
  how many weren't seen.

## Open questions

None.

## Implementation notes

Implemented in "Count a signal's connections inside Qt's reference (0107)" (2026-12-13), as designed. `countConnections()` runs from
`slotBegin()` when the receiver `isSondes()`, and the emission's frame keeps Sonde's own
connections (`own`) from its start. The emission event's `connected` went from the
events' schema too. The commit also carries the slots test's change from #89, "Don't call a
functor another thread just connected in the slots test" (2026-12-13), since without it the
test reaches Qt's race in `QSlotObjectBase::call()`. New test:
`ASignalConnectedOnlyToFunctorsSaysHowManyWerentSeen`. CI's TSan job is the check of the
race itself; it can't run on Apple silicon
([rough edges](../rough-edges.md#open)).

## References

- [0103](0103-slots-in-signal-traces.md), section 8 and spike 1
- Qt's [qobject.cpp](https://github.com/qt/qtbase/blob/6.8/src/corelib/kernel/qobject.cpp):
  `doActivate()`, `QObject::receivers()`, `QObjectPrivate::isSignalConnected()`,
  `ConnectionData::cleanOrphanedConnectionsImpl()`
- [#89](https://github.com/asgeir/sonde/pull/89), the TSan job's report
