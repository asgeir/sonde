# 0086: Traces in the order signals began

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Implement five fixes from the tour's trial run (0082-0086)" (2026-12-09) |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-13 |
| **Updates** | [0021](0021-signal-traces.md) (signal traces: the spy callbacks it rejected) |
| **Updated by** | [0095](0095-qml-inside-its-signal.md) (what QML does, inside its signal), [0103](0103-slots-in-signal-traces.md) (the slots each signal ran) |
| **Related** | [0059](0059-objects-on-worker-threads.md) (worker threads), [0060](0060-every-tool-on-worker-threads.md) (the tool sweep), [0076](0076-the-tour-with-an-agent-as-the-user.md) (the tour trial run), [0079](0079-activating-a-window-inside-qt.md) (a private Qt function looked up at runtime), [0082](0082-cells-in-values.md) (cells in values) |

## Summary

A signal trace hears each signal through a connection it makes when the trace starts. So
it hears a signal after the slots the application connected before it, and a signal
emitted *inside* one of those slots is recorded first. Clicking a button whose handler
sets a status message traces `messageChanged` before `clicked`. The guide now says to read
the order as "finished".

This document adds a second way to hear signals, used when it is available. It uses Qt's
signal-spy callbacks, which Qt Test and GammaRay use. They run when an emission begins and
ends, before any slot. The trace then lists signals in the order they began, and says
which emission each one happened inside: `messageChanged`, inside `clicked`. Sonde looks
the function up at runtime, as 0079 does for a private QtGui function, so it doesn't link
Qt's private API. When the callbacks are taken, or can't be found, the trace works as
today and says so.

## Motivation

- **Order is the point of a trace** (0021: "the order in which things happened"). The
  tour's trial run (0076) found the agent reading `messageChanged` before `clicked` as
  cause and effect reversed. The note in the guide is right, but it is one more thing to
  remember, and it can't say *which* emission another one was inside.
- **Nesting is the cause.** "`messageChanged` inside `clicked`" says the click caused it.
  No ordering of a flat list says that.
- **0021 rejected the callbacks** because they are private API, a single set for the
  whole process, and a cost on every emission. Each of those can be bounded (Design), and
  0079 has since looked up a private Qt function at runtime without linking it.

Non-goals:

- **`signal_watch`.** A watch reports single emissions as events. Order between them
  matters less, and its connection back end stays.
- **Objects created after the trace starts.** The trace follows the objects it found when
  it started, as today (decision 4).
- **Timing slots.** The callbacks could time each slot. That would be a profiler, and
  belongs in a design of its own. ([0103](0103-slots-in-signal-traces.md) records each
  slot a traced signal ran, with when it began and how long it took, behind `slots`;
  with it, the order lines below become a tree by cause, with each line's thread and
  time.)

## The MCP specification

Not relevant: this changes how Sonde observes the application, and adds two fields to
`signal_trace_stop`'s result. Nothing in MCP covers either.

## Design

### 1. The callbacks

Qt's `QSignalSpyCallbackSet`, from QtCore's private `qobject_p.h`, holds four function
pointers. `signal_begin_callback(sender, signalIndex, argv)` and
`signal_end_callback(sender, signalIndex)` run in `QMetaObject::activate()` on the
emitting thread, before the first slot and after the last one.
`qt_register_signal_spy_callbacks(set)` installs a set for the whole process, and `nullptr`
removes it. The struct has had the same four members since Qt 4, since Qt Test depends on it. Sonde
hasn't checked every release in between; the layout test (section 2) is what guards it.

### 2. Found at runtime, not linked

As in 0079, Sonde declares a struct of the same layout and finds
`qt_register_signal_spy_callbacks` and `qt_signal_spy_callback_set` in QtCore by their
exported names. It uses `dlsym` on Linux and macOS, and `GetProcAddress` with the MSVC
names on Windows. No link-time reference means no private-API dependency in Sonde's
package, and an application still starts if a Qt renames them. Not found, as with a
static Qt, traces use connections.

A unit test compiled against `Qt6::CorePrivate`, where the private headers are installed,
checks the layout with `static_assert`s on size and member offsets. CI runs it, so a Qt
that changes the struct fails a test, not a user's application.

### 3. When to use them

When a trace starts, and no trace is already using the callbacks:

- **If another set is installed** (Qt Test's `-vs`, GammaRay, the application's own), the
  trace uses connections. Sonde never chains to another set or replaces it.
- **Otherwise** Sonde installs its set, and removes it when the last trace using it ends.
  It removes the set only if the installed set is still Sonde's.
- **Several traces** share one set. Each callback checks every active trace's objects.

The reply to `signal_trace_start` says which: "order: as signals began" or "order: as the
trace heard them (another tool holds Qt's signal-spy callbacks)".

### 4. The cost, bounded

- The set is installed only while a trace runs. Without a trace, the cost is what Qt
  always pays: one atomic load per emission.
- During a trace, every emission in the process calls the begin and end callbacks. Each
  looks up the sender in a hash of the traced objects, guarded by a read lock that only
  starting and ending traces write. An emission from an object outside the trace costs
  that lookup and nothing more.
- The traced objects are those found when the trace started (up to 2000, as today). The
  callbacks don't walk parents, so they never touch another thread's object tree.
- Arguments are captured as connections capture them now (`SignalCapture::arguments()`),
  including the conversion of indexes at capture (0082).

### 5. What the trace records

Each emission is recorded at its beginning, with a sequence number, and with `in`: the
sequence number of the traced emission it happened inside, on the same thread, if any.
Each thread keeps a stack of its traced emissions, pushed at begin and popped at end.
Untraced emissions in between are skipped, so `in` names the nearest traced one.

`signal_trace_stop`'s result gains:

- `"order": "began"` or `"heard"`, for the whole trace;
- `"in"` on each recorded emission, under `"began"` only, in the `signals` event too.

The text form indents an emission under the one it happened inside:

```text
#1 addButton clicked(false)
  #2 statusBar messageChanged("Added Kumquat")
#3 itemsModel rowsInserted(null, 4, 4)
```

### 6. Ending safely

Ending a trace while an emission is in a callback is handled as now: the trace's state is
shared (`std::shared_ptr`), and a callback that already took it finishes with its copy.
The set is removed before the trace's state is released. A callback running at that
moment holds its own reference. ThreadSanitizer runs the chaos test (0060) with traces on
worker threads, so a race there fails CI.

### Tests

- `tests/core`: with the callbacks, a slot that emits another traced signal is listed
  after its cause, with `in`. Without them (a set already installed), the order is as
  heard, and the reply says why.
- A set installed by someone else is never replaced or removed.
- Two traces at once, ended in either order, leave no set installed.
- The layout test against `Qt6::CorePrivate`.
- Worker threads emitting during a trace, and a trace ended during an emission, under
  TSan (the chaos test).
- The tour's trace chapter shows `messageChanged` inside `clicked`, from a new run.

## Alternatives considered

- **Keep the note in the guide only:** no risk, but the order is still backwards, and
  nesting can't be seen at all.
- **Link `Qt6::CorePrivate`:** the private header instead of the copied struct. But
  distributions package private headers separately (Debian's `qt6-base-private-dev`), and
  a binary linked to private symbols is tied to one Qt version by their packaging.
- **Chain to another installed set:** works with GammaRay at the same time. But removing
  a set from the middle of a chain is unsafe while another tool can install its own, and
  a trace with connections is good enough in that case.
- **Watch every object, including later ones:** the callbacks could, but deciding
  whether a new object is in the traced subtree means walking its parents from the
  emitting thread. That is the race 0059 removed.

## Decisions

Each with a recommendation first. All recommendations were accepted on 2026-12-09.

### 1. Whether to use the callbacks at all

- **Recommended: yes, for traces, when they are free.** Order and nesting are what a
  trace is for, and the risks are bounded by sections 2–4.
- *No, the note in the guide is enough* (0021's choice).

### 2. How to reach them

- **Recommended: found at runtime by name, with a copied struct, checked in CI against
  the private header.** Same as 0079.
- *Link `Qt6::CorePrivate`:* see Alternatives.

### 3. When another tool holds them

- **Recommended: use connections, and say so.** Never chain to or replace another set.
- *Take them over:* breaks the other tool silently.

### 4. Which objects

- **Recommended: the objects found when the trace started,** as today.
- *Every object, later ones too:* see Alternatives.

### 5. What the result says

- **Recommended: `order` for the trace, `in` on each emission, and indented text.**
- *Order only, no nesting:* simpler, but nesting is what tells cause from effect.

## Implementation notes

Implemented on 2026-12-09, in `src/core/signalspy.cpp` (the lookup) and
`src/core/signaltrace.cpp` (`SpyRegistry`, `signalBegin()`, `signalEnd()`).

- **A compare-and-swap on `qt_signal_spy_callback_set`,** not
  `qt_register_signal_spy_callbacks()`: checking that no set is installed and installing
  Sonde's are one step, and so are checking that Sonde's is still installed and removing
  it. Only the variable is looked up. The layout test (`tests/core/test_signalspylayout.cpp`)
  also checks that the variable is the size of a `std::atomic` pointer, and that the
  lookup finds the variable the header declares. It is built where the header is
  installed: Debian and Ubuntu install the `Qt6::CorePrivate` target with `qt6-base-dev`
  but its headers with `qt6-base-private-dev`, so the target alone doesn't say. CI's
  official Qt builds have the headers, so CI runs it on every platform, which also checks
  the Windows name, untried on a Windows machine so far.
- **The connections are still made** with the callbacks, and their slot does nothing:
  some of Qt's code emits a signal only while something is connected to it, so without
  them a trace would hear less than before. The cost of a trace is the same as before,
  plus the callbacks.
- **Numbers are taken as a signal begins,** on the emitting thread, from an atomic
  counter shared with the trace. A worker's emission is recorded on the main thread
  later, as before, so a summary row's `first` and `last` are the lowest and highest.
- **Where `in` is:** on each `trace` event, and in the summary's text, which lists the
  first 40 emissions, indented. `signal_trace_stop`'s JSON has counts by signal, not
  single emissions, so it has `order` but not `in`; the events have the emissions.
- **Found while testing: a QML handler runs first.** Qt calls QML's handlers (`onFired:`)
  before it calls the begin callback, so what such a handler emits is listed before its
  signal, and not inside it. `tests/gui/test_signaltrace.cpp` records this, and the guide
  says so. Slots connected in C++ are nested. Design
  [0095](0095-qml-inside-its-signal.md) fixed it (2026-12-10).
- **Never null again (the 1.15.0 review, 2026-12-10):** section 3's "removes it" crashed
  Qt. `QMetaObject::activate()` reads the set once to choose to call the callbacks, and
  `doActivate()` reads it again later, after QtCore's call into QML, and uses it without
  checking it for null. So a trace that ended inside a QML handler (during a dialog's
  `exec()` run from one, say) crashed Qt when the handler returned, and one that ended
  while a worker thread emitted could crash that thread: likely the chaos test's crashes
  in `doActivate()` on a worker's timer, which 0092 had put down to its event-filter fix.
  The last trace now leaves a set of Sonde's with no callbacks, which Qt skips, and a
  trace takes the callbacks when that set or none is installed. Without a trace, every
  emission then costs Qt two more null checks. Shown on Qt 6.12 with a program whose QML
  handler removed the set (a crash; none without the removal), and by
  `QmlTraceTest.ATraceThatEndsInsideAQmlHandlerLeavesQtACallbackSet`, which crashed the
  test program before.
- **Checked by hand** on the tour with `build/sonde`: a click on "Add" with an empty name
  lists `messageChanged("Type a name first")` inside `clicked(false)`.
- **Not run here:** the chaos test under ThreadSanitizer. The unit tests cover a worker's
  emissions nested on its own thread, and two traces ended in either order.

## References

- `src/core/signaltrace.cpp`, `src/core/signaltools.cpp` (`SignalCapture`)
- `src/gui/inputtools.cpp` (`lookUpFocusWindowChanged()`, 0079's runtime lookup)
- QtCore's `private/qobject_p.h` (`QSignalSpyCallbackSet`)
- [tools.md](../guide/tools.md) (signal traces, and the note on order)
