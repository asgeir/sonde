# 0009: Signal watches

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-29 (after the fact) |
| **Updated** | 2026-12-23 |
| **Implemented in** | "Add input-delivery reports, signal_watch, qtmcp-run and bridge --reconnect" (2026-11-29); fixes in "Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29) |
| **Updates** | [0005](0005-events.md) |
| **Updated by** | [0021](0021-signal-traces.md) (traces, without naming the signals), [0103](0103-slots-in-signal-traces.md) (the slots each signal ran), [0150](0150-the-code-behind-an-event.md) (the code behind an emission), [0151](0151-who-closed-that-window.md) (what shows and hides a widget) |
| **Related** | [0011](0011-qml-windows.md) |

## Summary

`signal_watch` records every emission of a signal of any object as an event
from the `signals` source, with its arguments converted to JSON.
`signal_unwatch` ends a watch. An agent can then check that an action did
what it should at the Qt level ("did `clicked()` fire? with what?"), not just
on screen.

## Motivation

Many bugs are "the signal never fired", or "it fired twice", or "it fired
with the wrong value". Before this, finding out meant adding `qDebug()`
lines and rebuilding.

## Design

- **The QSignalSpy technique, without QtTest:** `SignalWatcher` is a QObject
  subclass without `Q_OBJECT`. It connects the signal to the first method
  index after `QObject`'s own, with `QMetaObject::connect()`, and handles
  calls to that index in its `qt_metacall()` override.
- **The connection is direct,** so the arguments are read while they are
  still valid.
- **Name or signature:** `clicked` watches every overload; `valueChanged(int)`
  watches one.
- **Lifetime:**
  - Watchers are children of the `signals` source, which the server owns.
  - The registry is shared by the two tools through a `shared_ptr`; the
    `destroyed` handler holds a `weak_ptr`.
  - A watch ends with its object, and that is reported as an event too.
  - At most 64 watches; they are not tied to sessions.
- **Only objects in the server's thread** can be watched.

## Alternatives considered

- **QSignalSpy:** QtTest can't be a dependency of Core.
- **Recording into the tool's reply:** an emission that comes after the tool
  returns would be lost. Events can be waited for, and read later.

## Implementation notes

- **The smoke test, on a real `QPushButton`, recorded every click twice.**
  For a signal with a default argument, `clicked(bool checked = false)`,
  moc adds a *clone*, `clicked()`, and emits both. Watching by name now
  skips clones (`QMetaMethod::Cloned`). The unit tests' own signal had no
  default arguments, so they hadn't noticed.
- **Recursion:** watching a signal the event machinery itself emits would
  recurse. A flag stops it.
- **"Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29):** a review found that "the object lives in the main thread"
  doesn't mean "its signals are emitted there". A worker can emit a
  main-thread object's signal, and the direct connection then runs on the
  worker. Since then:
  - the arguments are copied there, with QObjects held as `QPointer`s;
  - the conversion and the event happen on the main thread;
  - the recursion flag is `thread_local`.
- **Slots (0103, 2026-12-13):** `signal_watch` takes `slots`, which also records each
  delivery of the watched signal, category `delivery`, and follows what its slots emit
  across up to 3 queued hops. A watched emission's event then has `emission` and `in`, and
  `signal_unwatch` gives the watch's counts. The watch's own connection is left out of the
  counts. See [0103](0103-slots-in-signal-traces.md).

## References

- `src/core/signaltools.cpp`
- [using.md, "Did the signal fire?"](../guide/tools.md#did-the-signal-fire)
- `tests/core/test_signals.cpp`
