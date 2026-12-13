# 0021: Signal traces

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-30 |
| **Updated** | 2026-12-13 |
| **Implemented in** | "Add signal traces and QML binding inspection" (2026-11-30) |
| **Updates** | [0009](0009-signal-watches.md) (adds a trace beside the watches) |
| **Updated by** | [0086](0086-traces-in-the-order-signals-began.md) (the signal-spy callbacks), [0103](0103-slots-in-signal-traces.md) (the slots each signal ran) |
| **Related** | [0022](0022-qml-binding-inspection.md) (the QML debug services), [0005](0005-events.md) (traces report through events), [0008](0008-input-delivery-reports.md) (where input went), [0013](0013-models-state-and-layout.md) (`state_diff`) |

## Summary

`signal_trace_start` records every signal that the objects in a subtree emit
during a short period, without the agent having to name any signal in
advance. When the trace ends, the agent gets the emissions in order and a
summary that counts them by object and signal. It answers "what fired when
I clicked this?", where `signal_watch` answers "did this signal fire?".

Accepted on 2026-11-30 and implemented the same day, as designed; see
"Implementation notes" for what the implementation settled.

## Motivation

`signal_watch` ([0009](0009-signal-watches.md)) needs an object and a signal
name, so the agent has to guess which signal matters before it acts. That
works when it is checking a hypothesis ("does `saved()` fire?"). It fails
when it is still looking for one: a click does nothing visible, and the
agent wants to know what *did* happen. Did the button emit `clicked`? Did
the controller's `requestStarted` follow? Did the model reset? Or did it all
stop at the button? Today the agent watches signals one by one and retries
the action each time, or it reads the source and guesses.

Developers use GammaRay's signal plotter for this, along with its object
browser. They don't pick signals in advance: they look at everything that
fired, then narrow it down.

The other tools answer nearby questions, but not this one:
- the input delivery reports ([0008](0008-input-delivery-reports.md)) say
  which objects *received* the input, but not what they did with it;
- `state_diff` ([0013](0013-models-state-and-layout.md)) shows property
  values before and after. It misses signals that aren't property
  notifications (`clicked`, `accepted`, `rowsInserted`), signals whose
  property ended where it started, and the order in which things happened.

Goals:
- trace a subtree, or the whole application, for a few seconds, around one
  action;
- the emissions, in order, with arguments, plus a summary small enough to
  read in one go;
- a cost to the application that stays bounded when a subtree is large or
  very busy, such as an animation that emits `xChanged` every frame;
- public Qt API only, like the rest of Sonde.

Non-goals:
- a continuous profiler, or a permanent record of the application's
  signals;
- objects in threads other than the server's (the same rule as
  `signal_watch`);
- tracing `QEvent`s (see "Open questions").

## Design

### Tools

- **`signal_trace_start`** starts a trace.
  - `object`: the root of the subtree, as an object spec, or `all` for every
    top-level object and window.
  - `depth`: how far down the subtree to go (default: all the way).
  - `signals` (optional): a regular expression on the signal name, to
    include only matching signals (`"clicked|accepted|.*Changed"`).
  - `exclude` (optional): a regular expression on the name, for signals to
    leave out.
  - `durationMs`: when the trace ends by itself (default 5000, at most
    60000). The trace can't outlive this, so a forgotten trace can't keep
    slowing the application down.
  - The reply gives the trace id, the number of objects and signals
    connected, what was left out because of the limits, and the
    `lastSequence` to wait from, the same way `signal_watch` does.
- **`signal_trace_stop`** ends a trace early and returns its summary. Called
  on a trace that already ended by itself, it returns that trace's summary.
- **The summary**, which is also an event when a trace ends by itself:
  - one row for each (object, signal), with the count and the sequence
    numbers of its first and last emission, sorted by first emission;
  - the objects that were destroyed during the trace;
  - the number of emissions that were counted but not recorded as events
    (see "Limits").

  Most of the time the summary alone answers the question. The events are
  there for the arguments and the order between objects.

### Events

- Every emission becomes an event from the `signals` source, with category
  `trace`, carrying the trace id, the object, the signature and the
  arguments converted to JSON. The conversion is the one `signal_watch`
  uses.
- With `event_wait` and `event_read`, the agent's workflow is the one it
  already knows: start the trace, note `lastSequence`, act, then read.

### Connecting

- When the trace starts, it connects to every signal of every object in the
  subtree. It skips moc's clones (see [0009](0009-signal-watches.md)) and
  `destroyed`, which is reported separately.
- **It follows new objects.** A trace installs an event filter on each
  traced object, and on `ChildAdded` connects the new child if it is within
  `depth`. Qt Quick creates delegates and loaded items lazily, often in
  response to the very action being traced, so a trace that missed them
  would miss the most interesting part. A child that QML adds as a visual
  child, without a QObject parent, is found through the integrations' child
  lists, which `object_tree` already uses.
- **The handler is the `SignalWatcher` technique** from
  [0009](0009-signal-watches.md): a QObject without `Q_OBJECT`, whose
  `qt_metacall` override receives the arguments. The arguments are copied
  on the emitting thread, and converted and recorded on the main thread, as
  0009's fix for cross-thread emissions requires.
- **One handler for each traced object, not for each signal.** A watcher
  for each signal would be one QObject for each signal of each object:
  tens of thousands for a big subtree.
- **The handler has a meta-object built at runtime, with one slot for each
  signal it traces.** This is how one handler tells its signals apart:
  - Each signal is connected to its own slot, at a method index that really
    exists. The index `qt_metacall` receives identifies the signal, on any
    thread, without `QObject::sender()` or `senderSignalIndex()`.
  - The slots take no arguments. Qt accepts a slot with fewer arguments than
    its signal, and with a direct connection `qt_metacall` still receives
    the signal's own `argv`, as `SignalWatcher` does now. So the slots need
    no parameter types (open question 1 covers what Qt 6's metatype array
    needs for them).
  - The meta-object's data and string tables are written by hand in the
    layout moc generates, for one fixed revision, not with
    `QMetaObjectBuilder` (private API). Qt must keep reading what an older
    moc generated, because an application built against Qt 6.x still runs
    on a later 6.y. So tables in a fixed revision are as stable as any
    compiled moc output.
  - The technique is the one in Volker Krause's "DIY moc: Dynamic Meta
    Objects" (Qt Developer Days 2014).
  - The tables are built once for each traced object, when it is connected.
    A handler for an object with *n* signals has *n* slots, named after the
    signals, which also helps when debugging.

### Limits

- **Connections:** at most 2000 objects and 20000 signal connections in a
  trace. Objects past the limit are counted and named in the reply ("2000
  of 3412 objects; narrow the subtree or set depth"), not silently
  dropped.
- **Recorded emissions:** at most 500 events for each trace. After that,
  emissions are counted in the summary but not recorded as events, so a
  busy animation can't push the rest of the event buffer out.
- **Active traces:** at most 4 at a time. Traces are separate from the 64
  watches.
- **Recursion:** traced signals can be emitted by the event machinery
  itself. The `thread_local` flag from 0009 stops it.

### Ending

- A trace ends when `durationMs` passes, on `signal_trace_stop`, or when
  its root object is destroyed. All three disconnect everything, remove the
  event filters and emit the summary.
- Ending is safe while an emission is being handled, so the handler and its
  connections are deleted later (`deleteLater`), never in place.

## Alternatives considered

- **Qt's signal-spy callbacks** (`qt_register_signal_spy_callbacks`,
  `QSignalSpyCallbackSet`). This is what GammaRay-style tools use. It sees
  every emission in the process, objects created later included, at very
  little cost for each one, with no connections to manage. Rejected:
  - it is private API (`qobject_p.h`), which Sonde doesn't use anywhere
    else;
  - there is only one callback set for each process, so it would conflict
    with GammaRay, with Qt's own `QSignalSpy`-based test helpers and with
    anything else that registers it;
  - it sees *every* emission, so even with a filter the cost falls on the
    whole application, not only on the subtree.

  If tracing whole applications turns out to matter more than expected, it
  could come back as an optional back end.
- **Other ways for one handler to tell its signals apart:**
  - `QMetaObjectBuilder` builds the same meta-object more easily, but it is
    private API in QtCore.
  - Connecting each signal to a method index past the end of a fixed
    meta-object, and looking the index up in `qt_metacall`.
    `QMetaObject::connect()` doesn't seem to check the receiver's index, but
    nothing documents that this is allowed, and introspection of the
    connection (`QObject::receivers()`, debuggers) would see invalid
    methods.
  - One slot index and `QObject::senderSignalIndex()`, which isn't valid
    for a direct connection from another thread. That is the case 0009 had
    to fix.
  - One `SignalWatcher` for each signal: correct, but one QObject for each
    signal of each object.
- **One `signal_watch` for each signal:** the agent could do this today. It
  needs one call for each signal, the 64-watch limit allows only a small
  subtree, and new objects aren't followed.
- **Recording in the tool's reply** (a tool that blocks while the agent
  acts): an agent can't act while one of its tool calls is waiting. An
  explicit start and stop, with events in between, fits the way MCP clients
  work.
- **Tracing every object in the application by default:** the cost would be
  paid by the whole application, and the summary would be mostly noise. The
  root is required, and `all` is an explicit choice.

## Implementation notes

"Add signal traces and QML binding inspection" (2026-11-30):

- **The hand-written meta-object works on Qt 6.8 and 6.12** (open question
  1). Tables at revision 12, moc 6.8's output for two slots taken as the
  model. The metatype array holds a null entry for the class (Qt then looks
  it up by name and finds nothing, which it allows "in case of a dynamic
  metaobject") and `QMetaType::fromType<void>().iface()` for each slot's
  return type. `TraceTest.HandlersHaveAWellFormedMetaObject` checks that Qt
  reads it like moc's own (each slot public, no parameters, named after its
  signal), and `TraceTest.EmissionsFromAnotherThreadAreCounted` that an
  emission from a worker reaches the right slot. Both pass with Qt 6.12
  (Clang) and Qt 6.8 (GCC 14).
- **Built meta-objects are never freed.** Qt 6.8's `QMetaMethod::name()`
  points into the meta-object's strings; only later versions have the
  `AllocatedMetaObject` flag that makes Qt copy them. So they are cached for
  the life of the process, keyed by the slot names, and shared by every
  handler with the same names. That keeps them few.
- **For the record:** `SignalWatcher` ([0009](0009-signal-watches.md))
  already connects to a method index one past the end of its meta-object,
  as `QSignalSpy` does. The design didn't say so when it rejected that
  technique for traces; the reasons still hold for a handler with many
  signals.
- **Visual children** are followed through the `childrenChanged` signal as
  well as `ChildAdded`: a `QQuickItem` announces visual children with the
  signal, and has no QObject event for them.
- **Names in the summary** are taken when the trace starts. A test that
  renamed an object during a trace showed it; the id stays the same, so the
  rows still line up with the events.
- **Event categories:** emissions are `trace`, the summary is `trace_end`.
- Open questions 2 to 5 are still open: nothing is excluded by default,
  there is no `trace` argument on the input tools, events aren't traced,
  and the QML profiler isn't used.
- **Evidence for open question 2:** in the Qt Quick demo, tracing the
  window around one click gave 34 emissions, 14 of them the window's
  per-frame signals (`afterAnimating`, `beforeRendering`, `frameSwapped`
  and the like). The click's own chain (`pressed`, `released`, `clicked`,
  the label's `textChanged`, the window's `countChanged`) was easy to read
  among them, but a longer action would drown in frames. Leaving
  `QQuickWindow`'s rendering signals out unless they are asked for is the
  likely answer.
- **Slots (0103, 2026-12-13):** `signal_trace_start` takes `slots`. The trace then also
  records each delivery of a traced signal (the receiver, the slot where Qt says which,
  the connection type, the thread, when and for how long), follows what queued slots
  emit across up to 3 hops, and its order lines become a tree by cause. Without `slots`,
  a trace is as before. See [0103](0103-slots-in-signal-traces.md).

## Open questions

1. *(Settled; see "Implementation notes".)*
2. **Default exclusions.** Should a few very frequent signals be left out
   unless they are asked for (`QTimer::timeout`, a `QQuickItem`'s geometry
   signals while it animates)? Or are the event limit and the summary's
   counts enough? Decide after trying it on the example applications.
3. **Starting a trace from an input tool.** A `trace` argument on
   `input_click` and the other input tools could start a trace on the
   target's window, act, wait until the view is still, and append the
   summary to the reply. That makes the most common use one call instead
   of three. Add it after the tool itself has been used for a while?
4. **Tracing events too.** An event filter on the application could record
   the `QEvent`s delivered to the subtree in the same trace. It overlaps
   with the delivery reports ([0008](0008-input-delivery-reports.md)), which
   already cover input. Leave it out unless an agent session shows a
   question only it answers (for example, "was the deferred delete or the
   timer event ever delivered?").

5. **QML's own record.** When QML debugging is enabled, the QML profiler
   service records which signal handlers and bindings ran, with their
   locations (see [0022](0022-qml-binding-inspection.md), step 2a). A trace
   could include those, showing what QML did in response to a signal, not
   just which signals were emitted. Worth trying once 0022's step 2a shows
   whether an in-process debug client is practical.

## References

- `src/core/signaltrace.cpp`: `SlotMetaObject`, `TraceHandler`, `Trace`, the tools
- `src/core/signalcapture_p.h`, `src/core/signaltools.cpp`: the argument
  capture shared with `signal_watch`, the `signals` source
- `tests/core/test_signals.cpp` (`TraceTest`)
- [using.md, "What fired?"](../guide/tools.md#what-fired-signal_trace_start),
  [architecture.md, "Signal traces"](../guide/architecture.md#signal-traces-signaltracecpp)
- [0009](0009-signal-watches.md), [0005](0005-events.md)
- [using.md, "Did the signal fire?"](../guide/tools.md#did-the-signal-fire)
