# 0095: What QML does, inside the signal that caused it

| | |
|---|---|
| **Status** | Implemented (released in 1.15.0) |
| **Implemented in** | "Trace what QML does for a signal inside it (0095) (#56)" (2026-12-10) |
| **Created** | 2026-12-10 |
| **Updated** | 2026-12-13 |
| **Updates** | [0086](0086-traces-in-the-order-signals-began.md) (traces in the order signals began) |
| **Related** | [0021](0021-signal-traces.md) (signal traces), [0079](0079-activating-a-window-inside-qt.md) (a private Qt function looked up at runtime), [0059](0059-objects-on-worker-threads.md) (worker threads) |

## Summary

Since 0086 a signal trace lists emissions in the order they began, and nests each one
inside the emission it happened in. That works for slots connected in C++, but not for
QML: Qt runs a signal's QML handlers (`onClicked:`) and the bindings that depend on it
before it tells Sonde that the signal began. So what QML does is listed first, and not
inside its cause. A binding's change can even come before the change it follows.

QtCore reaches QML through one function pointer,
`QAbstractDeclarativeData::signalEmitted`, which QtQml sets when it starts. This document
has Sonde wrap that pointer while it uses the signal-spy callbacks: the wrapper begins the
emission, then calls QML's function. The emission then begins before QML runs, as it
already does before C++ slots. The pointer is found at runtime by its exported name, as
0086 finds the callbacks, so Sonde still doesn't link Qt's private API.

## Motivation

- **QML applications are most of the GUIs an agent traces,** and there the order is
  backwards. Clicking a QML button whose handler sets a status lists the status before
  the click, and nothing inside the click. 0086's nesting, which tells cause from effect,
  is missing exactly where handlers do the work.
- **Bindings are worse than handlers.** With `onFired: value = 2` and a binding
  `twice: value * 2`, a trace today lists:

  ```text
  #1 item twiceChanged()
  #2 item valueChanged()
  #3 item fired()
  ```

  `twiceChanged` comes before the `valueChanged` that caused it. With the wrapper, in a
  prototype against Qt 6.12:

  ```text
  #1 item fired()
    #2 item valueChanged()
      #3 item twiceChanged()
  ```

- **The guide has to warn about it** (tools.md, "A QML handler runs before its signal
  begins"), and `docs/rough-edges.md` lists it. A warning an agent must remember is one it
  will forget.

Non-goals:

- **Naming the handler.** The trace says which signal an emission happened inside, not
  which handler or binding ran. QML's own profiler can say that; Sonde doesn't need to.
- **Traces that use connections** (another tool holds the signal-spy callbacks, 0086
  section 3). They are in the order heard, as now.
- **`signal_watch`,** whose events aren't nested.

## The MCP specification

Not relevant: this changes how Sonde observes the application, not what it sends. The
result has the same fields as under 0086; only their order and `in` change. Nothing in
MCP covers either.

## Design

### 1. Where Qt calls QML

In `QMetaObject::activate()`, for each emission, QtCore does this, on the emitting thread:

1. If the signal has a QML connection (a handler, a binding, a `Connections`), it calls
   `QAbstractDeclarativeData::signalEmitted(data, sender, signalIndex, argv)`. QtQml set
   that pointer to its own function, which runs the handlers and updates the bindings.
2. It calls the signal-spy begin callback, where Sonde records the emission (0086).
3. It calls the C++ slots, then the end callback.

Step 1 is read only for a signal with a QML connection, so only threads that emit such
signals read the pointer: in practice, the thread QML runs on.

The pointer is a public static member of `QAbstractDeclarativeData`, in QtCore's private
`qobject_p.h`, exported from QtCore (`_ZN24QAbstractDeclarativeData13signalEmittedE` on
Linux and macOS, checked with `nm` on Qt 6.12). It has been there since Qt 5.

### 2. The wrapper

Sonde's function takes the same arguments. It:

1. calls Sonde's begin callback (0086's `signalBegin()`), if Sonde's set of signal-spy
   callbacks is the one installed;
2. calls the function it replaced, which runs QML;
3. if step 1 recorded the emission, marks this thread as expecting the begin callback for
   the same sender and signal next.

The begin callback, when it is called next for that sender and signal, sees the mark,
clears it and returns: the emission has begun already. Any other begin clears a stale mark
and goes on as now. The end callback is unchanged: it ends the emission after the C++
slots, as now. So QML's emissions, and the C++ slots', are nested inside it.

A QML handler that emits the same signal again is nested too: the mark is set only after
QML returns.

### 3. When it is installed

When a trace starts and installs Sonde's set of callbacks (0086 section 3), Sonde
installs the wrapper on the main thread, if:

- the pointer is found by name (not found: a static Qt or a renamed symbol, and QML runs
  first, as now);
- it isn't null (QtQml hasn't started: no QML yet, nothing to order);
- it isn't Sonde's wrapper already.

It keeps the function it replaced and calls it. It never takes the wrapper out: with no
trace running, the wrapper sees that Sonde's set isn't installed, skips step 1 and calls
QML's function. The cost is one atomic load per emission that has a QML connection.

Every trace start checks again, so a QML engine created after the first trace is wrapped
at the next trace. (Another tool's function there is left alone: see the implementation
notes.)

### 4. The write, and threads

The pointer is a plain function pointer, which Qt reads and QtQml writes without
synchronisation; QtQml writes it once, when it starts. Sonde's write is the same: one
aligned pointer store, on the main thread, the thread that reads it in practice
(section 1). A worker thread that emits a signal with a QML connection while the first
trace starts could read it at that moment. On the platforms Sonde supports such a store
is single-copy atomic, so the worker calls either QML's function or the wrapper, both of
which run QML; but it is a data race in C++'s terms, which ThreadSanitizer would report.

The chaos test ([0060](0060-every-tool-on-worker-threads.md)) creates QML objects and starts traces, and runs under
ThreadSanitizer in CI. If it reports this race, the race has a real reader on a worker,
and the design comes back here rather than gaining a suppression.

### 5. What it changes in the result

Nothing in the shape. Under `"order": "began"`, emissions caused by QML are numbered after
their cause and have its `in`. The text indents them. tools.md drops its warning about QML
handlers and says that QML handlers and bindings are nested as slots are.

### Tests

- `tests/gui/test_signaltrace.cpp`: the test that records the order today
  (`AQmlHandlerRunsBeforeItsSignalBegins`) becomes the opposite. A handler's emission is
  inside its signal; a binding's `Changed` is inside the change it follows; a handler that
  emits its own signal again is nested twice; a C++ slot on the same signal is nested
  beside the handler's emissions.
- A QML engine created after a trace started is wrapped at the next trace.
- Traces that use connections are unchanged.
- The layout test (`tests/core/test_signalspylayout.cpp`, built against
  `Qt6::CorePrivate`) also checks that the lookup finds
  `&QAbstractDeclarativeData::signalEmitted`, and that its type is the one Sonde declares.
  That also checks the Windows name in CI.
- The chaos test under ThreadSanitizer (section 4).
- The tour's trace chapter, if it shows a QML handler, from a new run.

## Alternatives considered

- **Keep the warning in the guide only:** no risk, but the order is backwards where it is
  read most, and bindings make it misleading, not only flat.
- **Reorder afterwards:** nothing marks where QML's work for an emission began, so the
  trace can't tell an emission QML caused from one before it.
- **Hook QML's handlers themselves** (`QQmlBoundSignal`, `QQmlNotifierEndpoint`): far more
  private API, in QtQml, whose classes change between releases, and bindings take other
  paths.
- **QML's profiler** (`QQmlProfiler`, through QML debugging): it records handler and
  binding times, but needs QML debugging enabled when the application starts, and is a
  much larger interface.
- **Install the wrapper per trace and restore the original afterwards:** more writes, so
  more chances of the race in section 4, and restoring could undo another tool's wrapper
  installed in between.
- **Install it when Sonde starts:** QtQml may not have started yet, and then sets the
  pointer itself, replacing the wrapper. Section 3 checks at every trace start instead.

## Implementation notes

Implemented on 2026-12-10, in `src/core/signalspy.cpp` (the lookup) and
`src/core/signaltrace.cpp` (`qmlSignalEmitted()`, `wrapQmlCall()`, `takePending()`).

- **Another tool's function is left alone,** which section 3 had the other way. A tool
  that wrapped QML's call after Sonde calls Sonde's wrapper in turn; wrapping it again
  would make Sonde's wrapper call that tool's, which calls Sonde's, for ever. So Sonde
  wraps again only when it finds QtQml's own function back (the one it wrapped first), or
  when it hasn't wrapped yet. `AnotherToolsFunctionInTheCallIntoQmlIsLeftAlone` crashes
  without that check.
- **QtQml sets its function once.** In a prototype, a second `QQmlEngine` created after
  the wrapper left it in place, on Qt 6.12.
- **An abandoned begin:** if Sonde's set is installed between `QMetaObject::activate()`
  looking for it and calling QML, the emission the wrapper began gets no begin or end
  callback. The next callback on that thread, of any emission, finds the mark left for it,
  and drops the emission's frame from the stack, so it doesn't stay open under later
  emissions.
- **The lookup** takes the Itanium name (`_ZN24QAbstractDeclarativeData13signalEmittedE`)
  on Linux and macOS, and an MSVC name, worked out by hand, on Windows. The layout test
  checks both where the private headers are installed. A Qt built in a namespace has
  other names, and does without the wrapper.
- **Tests:** `tests/gui/test_signaltrace.cpp` has four. A handler's emissions, a binding
  and a C++ slot on the same signal, nested in that order; a handler that emits its own
  signal again, nested twice; a trace that uses connections, unchanged; and another
  tool's function, left in place with the order still right. The first, second and
  fourth fail with the wrapper switched off. "A QML engine created after a trace started"
  isn't tested: QtQml starts once per process, and the tests' has started already.
- **Qt 6.8 and ThreadSanitizer:** `tests/tsan/run.py` built Sonde against its Qt 6.8.5,
  Sonde's minimum, built with ThreadSanitizer. The four tests pass there, the layout test
  finds both variables by their Linux names, and the unit tests, the smoke test and the
  chaos test (seeds 1 to 3 and four random ones, in both threading modes) reported
  nothing. So section 4's race had no reader on another thread in those runs.
- **Checked by hand** on the QML demo with `build/sonde`: clicking Greet lists the label's
  `textChanged("Hello, world!")` and the window's `countChanged()` inside `clicked()`.
  The column layout's `implicitWidthChanged()` comes after, outside it: Qt Quick lays
  out later.

## Decisions

Each with a recommendation first. All recommendations were accepted on 2026-12-10.

### 1. Whether to wrap QML's function at all

- **Recommended: yes,** while Sonde's signal-spy callbacks are installed. Order and
  nesting are what a trace is for, and QML is where they are wrong today.
- *No, the warning in the guide is enough.*

### 2. When to install it

- **Recommended: at each trace start that installs Sonde's callbacks, if not already
  installed, and never taken out.** One write in the common case, and a later QML engine
  is caught.
- *Per trace, restored after:* see Alternatives.
- *When Sonde starts:* see Alternatives.

### 3. What it nests

- **Recommended: everything QML does for the emission,** handlers, bindings and
  `Connections` alike, since QtCore makes one call for all of them.
- *Handlers only:* would need QtQml's private classes (Alternatives).

### 4. The race in section 4

- **Recommended: accept it as Qt does, on the main thread, and let the chaos test under
  ThreadSanitizer decide.** A report there means a real worker reader, and a rethink, not
  a suppression.
- *Install only when no other thread has QML connections:* Sonde can't know that.

## References

- 0086's callbacks and stack: [src/core/signaltrace.cpp](../../src/core/signaltrace.cpp)
  (`signalBegin()`, `signalEnd()`, `SpyRegistry`),
  [src/core/signalspy.cpp](../../src/core/signalspy.cpp) (the lookup).
- The test that records the order today:
  [tests/gui/test_signaltrace.cpp](../../tests/gui/test_signaltrace.cpp).
- The guide's warning: [tools.md](../guide/tools.md#what-fired-signal_trace_start).
- The rough edge: [rough-edges.md](../rough-edges.md).
