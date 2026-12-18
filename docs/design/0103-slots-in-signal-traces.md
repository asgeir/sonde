# 0103: The slots each signal ran

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-13 |
| **Updated** | 2026-12-16 |
| **Implemented in** | "Record the slots each signal ran (0103)" (2026-12-13) |
| **Updates** | [0009](0009-signal-watches.md) (signal watches: `slots`), [0021](0021-signal-traces.md) (signal traces: `slots`), [0086](0086-traces-in-the-order-signals-began.md) (traces in the order signals began: its non-goal, timing slots, and its order lines) |
| **Updated by** | [0107](0107-counting-connections-safely.md) (section 8: counting connections safely), [0113](0113-naming-a-member-function-slot.md) (section 3: naming a member-function slot), [0120](0120-registering-the-event-callback-early.md) (decision 3: registering the event callback early), [0126](0126-naming-the-unseen-slots.md) (section 8: naming the slots a trace didn't see) |
| **Related** | [0095](0095-qml-inside-its-signal.md) (QML inside its signal), [0059](0059-objects-on-worker-threads.md) (worker threads), [0060](0060-every-tool-on-worker-threads.md) (the tool sweep), [0042](0042-a-focused-set-of-tool-changes.md) (the per-signal limit), [0016](0016-main-thread-stack-samples.md) (stack samples), [0075](0075-the-events-extension.md) (the Events extension) |

## Summary

A signal trace says which signals fired, in the order they began, each under the one it
happened inside (0086). It doesn't say which slots ran. So the path is lost at every
signal, and above all at a queued connection, where the slot runs later and often on
another thread.

This document adds an option, `slots`, to `signal_trace_start` and `signal_watch`. With
it, a trace (or a watch) also
records each *delivery* of a traced signal: the receiver, the slot where Qt says which,
the connection type, the thread, when it began and how long it took. Each delivery
names the emission that caused it. What a slot emits is listed inside it, so a trace
reads as a tree that crosses threads:

```text
#1 saveButton clicked(false)                                main     0.000
  #2 -> mainWindow onSave() direct                          main     0.004  0.21 ms
  #3 -> saver (a function) queued from #1                   io       0.180  3.10 ms
    #4 saver saved("orders.csv")                            io       3.270
      #5 -> statusBar showMessage(QString) queued from #4   main     3.420  0.05 ms
```

A spike on Qt 6.12 (below) found that Qt's slot callbacks, which the task started from,
cover much less than hoped: only direct connections made with `SIGNAL()`/`SLOT()` strings
or `QMetaMethod`s. Not connections to member-function pointers or lambdas, not queued
connections, not QML. So the design takes deliveries from two places: the slot
callbacks for direct calls, and Qt's event-notify callback for every queued delivery. A
direct connection to a function or lambda stays invisible, and the trace says so.

## Motivation

The maintainer wants to follow tangled call flow without adding `printf`. Today's trace
shows `clicked`, then `rowsInserted`, then `messageChanged`, nested, but not that
`MainWindow::onAdd()` ran in between, nor that a worker picked the job up 0.2 ms later
and emitted `saved` from its own thread. The agent has to read the code to rebuild the
path, at each signal.

Goals:
- **Which slots ran** in response to a traced signal, with the receiver and, where Qt
  can say, the slot's name.
- **The thread and the time** of each, so a hop between threads can be followed.
- **Cause:** each delivery tied to the emission that caused it, and what it did tied to
  it in turn, across threads.
- **Cheap when off,** bounded when on, as traces are today.

Non-goals:
- **Tracing arbitrary functions** (uprobes, DTrace, a debugger's `dprintf`). That needs
  privileges and is a debugger's job. This design stays within Qt's own hooks.
- **A profiler.** Durations are recorded because they come for free with the bracket
  (section 3), not to rank hot spots. Stack samples (0016) are the tool for that.
- **Objects the trace doesn't follow.** Senders are still the trace's subtree, found
  when it starts (0086, decision 4), or a watch's one object, except across a queued hop
  (section 5). Receivers can be anywhere.

## The MCP specification

Checked on 2026-12-13, starting from the survey in
[mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md) (written this month) and a search
for anything on tracing or telemetry since.

| What | Status | Verdict |
|---|---|---|
| The 2026-07-28 revision: tool results with `structuredContent` | Final | **Used,** as today: the summary is structured content with a text form |
| [SEP-414](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/414) OpenTelemetry trace context in `_meta` | Final | **Not suitable:** it carries a client's trace context into a request, to join the server's own spans to it. This design traces the application, not Sonde's handling of a request. Watched, as in the survey: a delivery and its emission are a span and its parent, so an export to OpenTelemetry later would fit |
| [SEP-2448](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2448) Server execution telemetry | Closed as a draft, 2026-09-22 | **Not available.** It would have returned spans in a tool result's `_meta.otel`: the nearest shape to a trace summary, but for the server's own work, and it was not accepted |
| [SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415) Events (`io.modelcontextprotocol/events`) | Final; Beta | **Compatible:** deliveries become events from the `signals` source, like emissions. When 0075 adopts the extension they are a second kind of the same event type, told apart by a field |
| [SEP-2663](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2663) Tasks | Final; Beta | **Watched,** as in the survey: a trace is a start-and-stop pair that a task could replace in 2.0. Not for this design |
| [SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577) Logging deprecated | Final | **Not used:** deliveries go to Sonde's events, not to log notifications |

Nothing in MCP describes an application's call flow. The output shape is Sonde's own.

## What Qt calls, and when

### The spike

A program built against Homebrew's Qt 6.12.0 (macOS, arm64, Release and Debug), linked
to `Qt6::CorePrivate`, installed a signal-spy set with all four callbacks and an
`EventNotifyCallback` (`QInternal::registerCallback()`, public in `qnamespace.h`). It
connected one signal, `Sender::ping(int)`, in each way below, and logged every
callback with its thread. Its source and output are in the session notes, not in the
repository; implementing this adds the same cases as unit tests (see Tests).

| Connection | `slot_begin`/`slot_end` | `EventNotifyCallback` with `QEvent::MetaCall` |
|---|---|---|
| Direct, `SIGNAL()`/`SLOT()` strings | **Yes**, emitting thread, inside the signal's begin and end, with the receiver and the slot's method index | — |
| Direct, `QMetaMethod`s | **Yes**, as above | — |
| Direct, member-function pointer to a slot | No | — |
| Direct, lambda | No | — |
| Queued, strings, same thread | No | **Yes**, at delivery, with the sender, the signal index and the slot's method index |
| Queued, member-function pointer, same thread | No | **Yes**, with the sender and signal; no method index (`id()` is meaningless), a slot object instead |
| Auto, across threads (strings or lambda) | No | **Yes**, on the receiver's thread, after the emission ended |
| Blocking queued (strings or member-function pointer) | No | **Yes**, on the receiver's thread, while the emitting thread is still inside the emission |
| A slot that emits, queued back to the main thread | No | **Yes**, both hops; the worker's emission falls inside its delivery when the delivery is bracketed (below) |
| QML: `onFired:` handler, `Connections`, `connect()` from JavaScript to a JavaScript function or a C++ slot | No | — |

Two more findings:
- **The delivery can be bracketed.** The callback can deliver the event itself, with
  `QCoreApplication::sendEvent()`, under a thread-local guard so the callback skips it,
  then say it handled it. The slot then runs inside the callback, so Sonde sees its end,
  and everything the slot emits on its thread falls in between. The spike's chained case
  showed the worker's `relay` emission inside the worker's delivery.
- **A functor's name, sometimes.** A slot object's function, looked up with `dladdr()`,
  gave `QCallableObject<main::$_1, ...>` for a lambda (the enclosing function, and which
  lambda in it) and `QCallableObject<void (Receiver::*)(int), ...>` for a member-function
  pointer: the type, not which member. That worked on macOS, whose executables export
  their symbols. A Linux executable built without `-rdynamic` exports none, so `dladdr()`
  finds nothing there.

### Why, in Qt's source

From reading `qobject.cpp` (not checked line by line against 6.8 here; the tests will
be): `doActivate()` calls the slot callbacks on its two branches for method connections,
the `callFunction` one and the `QMetaObject::metacall()` one, and not on the
`isSlotObject` branch, which every connection to a member-function pointer or functor
takes. Queued connections post a `QMetaCallEvent`; `QMetaCallEvent::placeMetaCall()`
calls the slot with no callbacks. QML's handlers run through
`QAbstractDeclarativeData::signalEmitted`, before the signal's begin callback (0086,
0095), and a JavaScript `connect()` makes a slot-object connection.

`QInternal::activateCallbacks()` runs from `QCoreApplication::notifyInternal2()` for
every event sent or posted, on every thread, before the application's own `notify()`
and event filters.

### What follows

Most connections in modern Qt code are to member-function pointers and lambdas. So slot
callbacks alone would show a minority of direct slots and no queued ones, which is the
case the task is mostly about. The event-notify callback sees every queued delivery, of
every kind, on its own thread. Direct deliveries to functors are seen by nothing Sonde
has: section 8 says what the trace says about them.

## Design

### 1. The option

`signal_trace_start` gains one optional argument:

```json
"slots": { "type": "boolean", "description": "true to also record which slots each signal ran, on which thread and when." }
```

Off by default. With it on, the trace records deliveries as well as emissions. It
needs Sonde's signal-spy set (0086): if another tool holds the callbacks, or this Qt
doesn't export them, the reply says "slots: not recorded" and why, and the trace runs as
today.

`signal_watch` gains the same argument (decision 5), because it is the only tool that
starts from a worker thread's object: a trace takes main-thread objects as senders only
(0059), while a watch reaches worker objects already. With `slots`:

- **The watched (sender, signal) joins the registry** the callbacks read, as a traced
  sender does, when the watch starts, on the main thread. The watch already notices its
  object's destruction; its entry goes then, and when the watch ends.
- **Deliveries, ties and following** are as in a trace (sections 2 to 6). They are
  events from the `signals` source with the watch's id where a trace's events have
  `trace`.
- **No summary:** a watch reports through events only, as today. `signal_unwatch`'s reply
  says how many deliveries were recorded and how many only counted.
- **Limits:** a watch lives until it is ended, so its deliveries have the limits of one
  trace over its whole life: 500 deliveries, 200 followed records, 100 per (receiver,
  slot). Reaching one is said once, in an event; past it, they are counted only.
- **Without the spy set,** the reply says "slots: not recorded" and why, and the watch
  works as today, through its connection.

### 2. Direct slots: the slot callbacks

Sonde's set gains `slotBegin` and `slotEnd`, used only while a trace with `slots` runs.
They run on the emitting thread, inside the emission. The callback gets the receiver and
method index, not the sender, so it ties the slot to the top of this thread's stack of
emissions (0086, section 5).

That stack holds only *traced* emissions today. Inside a traced emission, an untraced one
may call slots too, and those would be tied to the wrong emission. So while a `slots`
trace runs, every emission pushes a frame, traced or not; an untraced frame only marks
the boundary. The cost is a push and a pop on a thread-local vector per emission, during
such a trace.

A slot gets its own number, from the counter that numbers emissions. It goes on the
stack too, so what it emits is `in` it, not in its signal.

Sonde's own connections are skipped. A trace still connects every traced signal to a
slot of its runtime-built meta-object (0086's implementation notes), and a watch connects
its signal too. Those are method connections, so the slot callbacks report them: the
callback leaves out a receiver that is one of Sonde's trace handlers or watches.

What this sees, besides `SIGNAL()`/`SLOT()` code: Designer's `on_<object>_<signal>`
slots, which `QMetaObject::connectSlotsByName()` connects by method index (not tried in
the spike; a test checks it).

### 3. Queued slots: the event-notify callback

Sonde registers an `EventNotifyCallback`. For an event that is a `QEvent::MetaCall`
whose sender is traced, and whose signal is, it:
1. takes a number, ties the delivery to its emission (section 4), and pushes a frame;
2. delivers the event itself with `QCoreApplication::sendEvent()`, under a thread-local
   guard, so the receiver gets it exactly as it would have, through the application's
   `notify()` and event filters;
3. pops the frame, records the end, and tells Qt it was handled, with the result of
   step 2.

Any other event returns at once. Sonde's own posted calls (the recording of a worker's
emission on the main thread) have no sender, and are skipped by the first check.

**When it is registered.** Once, as Sonde's server starts, and never unregistered
(decision 3). `QInternal`'s callback table has no lock: in Qt 6.12's QtCore,
`registerCallback()`, `unregisterCallback()` and `activateCallbacks()` call no mutex,
only the guard that creates the table. `activateCallbacks()` reads the table on every
thread for every event, and registering resizes and appends to its lists, so a thread
delivering an event at that moment may read a list just freed. Registering once, early,
leaves one such moment, before most applications start their threads. The guide says to
start Sonde before starting threads. An application that links Sonde but never starts
its server registers nothing.

**Other tools on the same hook.** Qt calls every registered callback, and the delivery
Sonde makes in step 2 goes through `notify()` again, so during a `slots` trace another
tool's event-notify callback sees a traced sender's `MetaCall` events twice: the outer
delivery and Sonde's. Nothing else is seen twice.

The sender, signal index, method index and slot object are read from the event through
QtCore's private `QAbstractMetaCallEvent` and `QMetaCallEvent`. They are declared in
`qobject_p.h`, not exported as functions. Sonde copies their layout, as it does for the
signal-spy set (0086, section 2), with a layout test against `Qt6::CorePrivate`. Because
`QMetaCallEvent` has changed more than the spy set (`QQueuedMetaCallEvent` and `QLatch`
are recent), Sonde also checks the layout at run time: when a `slots` trace starts, it
makes a queued call between two of its own objects and checks that the callback reads
back the sender, signal and method it knows. If not, queued slots are off, and the reply
says so.

The fields Sonde reads sit at the same offsets in Qt 6.8.2, 6.11.2 and 6.12.0 (open
questions, spike 3), so one copied layout serves the supported range.

The slot's name: the method's signature for a method connection. For a slot object,
"a function", with its module and offset, and its name where that is certain (open
questions, "Linux function names"), shortened to what helps ("lambda in
`MainWindow::setup()`"). The receiver is always known: for a functor it is the context
object.

### 4. Tying a delivery to its emission

**Direct slots** are tied exactly: the slot runs inside its emission, on the same
thread (section 2).

**Blocking-queued slots** are tied exactly: the emitting thread is still inside the
emission, so it is the open emission of that sender and signal.

**Queued slots** can't be tied exactly. Qt posts the event inside the emission, but calls
no hook as it posts, and the event carries no number. Sonde ties them by order:
- For each traced (sender, signal), the trace keeps the numbers of its last 1024
  emissions.
- For each connection it sees delivering, (sender, signal, receiver, method or slot
  object), it keeps how many it has delivered.
- The *n*th delivery of a connection is tied to the *n*th emission of its signal.

Posted events of the same priority are delivered in the order they were posted, so this
is exact when:
- the connection existed for the whole trace;
- nothing from it was still waiting when the trace started;
- the signal is emitted from one thread only;
- nothing removed posted events (`removePostedEvents()`).

Sonde marks each tie it can tell is not exact:

| Condition broken | How Sonde tells | The delivery |
|---|---|---|
| Something was waiting when the trace started | The connection has delivered more than its signal was emitted | `from` is `null`; marked "emitted before the trace" |
| The connection was made or broken during the trace | `connected` (section 8) changed between two emissions of the signal | Keeps its `from`; marked "uncertain: connections changed", for that signal's ties from that emission on |
| The signal is emitted from several threads | Sonde knows each emission's thread: two threads can take numbers in one order and post in the other | Keeps its `from`; marked "uncertain: emitted from N threads" |
| Posted events were removed | Not told. The usual cause is a receiver destroyed, which takes its whole connection away, so no later tie shifts | — |

And when its emission is older than the 1024 kept, `from` is `null`, marked "too far
behind".

A tie with no mark is exact, but for one blind spot: a delivery that was waiting when
the trace started is tied wrongly, and unmarked, until the connection has delivered more
than its signal was emitted. That is likely only when the application is busy as the
trace starts; an agent usually starts one while it is idle, then acts. The guide says so.

The text form marks a queued tie as "queued from #N", not "in", and an uncertain one as
"queued from #N (uncertain: emitted from 2 threads)".

### 5. Across threads

The bracket of section 3 makes a queued slot a frame on its own thread. So what a
worker's slot emits nests inside the delivery, and the next hop is tied to that emission
in turn. That is the point of the design: the tree in the Summary crosses two threads.

A worker's objects are still not traced senders (0059 keeps the trace's subtree on the
main thread). A watch can start from one (section 1). And the trace *follows* across
queued hops (decision 4):

- **Inside a queued or blocking-queued delivery,** an emission is recorded whatever its
  object, and so are its own queued deliveries. That is how the worker's `saved`, and
  the `statusBar` delivery it causes, reach the tree.
- **Inside a direct slot,** only traced objects' emissions are recorded, as today. On the
  main thread the agent can widen the trace's root instead.
- **At most 3 hops:** a hop is a queued delivery crossed, counted from the traced
  emission and carried in each delivery's frame. Past 3, emissions are counted, not
  recorded.
- **Followed senders** are added to the registry by the thread that emits them, under the
  exclusive side of its lock, once per new (sender, signal), so that their queued
  deliveries are tied by order as in section 4. Sonde holds no connection to them, so it
  drops their entries when their `destroyed()` begins, which the spy set reports on their
  own thread for every object. A later object at the same address then starts afresh.
- **A followed object** is described on its own thread, from its class and object name.
  It gets no Sonde object id unless the tree reaches it some other way (a roots provider,
  0059), so the agent may see it without being able to inspect it.

### 6. QML

QML's handlers and bindings for a signal run in one call, which Sonde already wraps
(0095). With `slots`, that call becomes one delivery: "QML handlers", with its duration,
nested in the emission. Which handler ran isn't known; what the handlers emit is nested
inside it, as today.

### 7. What is recorded, and the limits

- **Deliveries of traced emissions only:** the sender is in the trace's subtree, and the
  signal passes `signals` and `exclude`; or it is a watch's object and signal. The
  receiver may be any object, on any thread.
- **The same limits as emissions:** deliveries count towards the 500 events of a trace,
  and each (receiver, slot) has its own 100, as each signal does (0042). Past them, they
  are counted, not recorded.
- **Followed records** (section 5) have a budget of their own, 200 per trace, so they
  can't crowd out what the agent asked for. They also have the per-signal and per-slot
  limit of 100.
- **Times** come from one steady clock (`QElapsedTimer`'s), read on the delivering
  thread, in milliseconds since the trace started.
- **Threads** are named by the `QThread`'s object name, or "main", or "thread N" in the
  order Sonde first saw them.
- **Describing a receiver** on another thread happens on its thread, during the
  delivery, from its class and object name, as arguments are captured today. Nothing is
  read from the main thread.

### 8. What the trace says about what it can't see

A direct connection to a function or lambda calls no hook. The reply to
`signal_trace_start` with `slots` says so, in one line: "Direct connections to functions
and lambdas aren't seen; what they emit is." What such a slot emits is still nested in
the signal, as today, so the agent sees effects without the slot's name.

**How much wasn't seen.** As a traced emission begins, Sonde asks Qt how many
connections the signal has, with `QObject::receivers()`. It counts every kind, functors
included, and it is public API, though protected: Sonde reaches it through a pointer to
member taken in a subclass (`struct Access : QObject { using QObject::receivers; };`
then `&Access::receivers`), which is legal C++, with no cast of the object. From the count Sonde takes away its own connections
(each trace's, each watch's). Then, per emission:

- `connected`: the count;
- seen: the deliveries tied to it, direct, queued and blocking;
- not seen: the rest.

The summary gives each signal a line such as "3 connected: 1 direct, 1 queued, 1 not
seen", so the agent knows the gap is there and how wide, instead of guessing.

Where the count is not exact, the summary says "at most":
- `receivers()` counts each QML handler, and Sonde sees them as one delivery (section 6);
- a queued delivery still waiting when the trace stops, or not tied (section 4), counts
  as not seen;
- a connection made or broken during the emission.

`receivers()` takes the sender's connection lock. A spike showed that calling it from the
begin callback doesn't deadlock, on Qt 6.8.2, 6.11.2 and 6.12.0 (open questions, spike
1). It costs a lookup of the signal by its signature, once per traced emission;
untraced emissions don't pay it.

### 9. The output

**Events.** A delivery is an event from the `signals` source, like an emission, with a
`delivery` number where an emission has `emission`:

```json
{ "trace": 1, "delivery": 3, "from": 1, "in": 0, "object": "saver",
  "slot": null, "function": "lambda in Saver::Saver()", "connection": "queued",
  "thread": "io", "at": 0.180, "ms": 3.10 }
```

- `from`: the emission that caused it; `null` when "emitted before the trace" or "too
  far behind", with a `note` saying which. A tie section 4 marks uncertain keeps its
  `from`, with `uncertain` saying why.
- `in`: what it ran inside on its own thread: its emission for a direct slot, `0` for a
  queued one at the top of its thread's loop.
- `slot`: the method's signature, or `null` for a function; `function` only then.
- `connection`: `direct`, `queued`, `blocking` or `qml`.

With `slots`, emissions gain `at`, `thread` and `connected` (section 8) too.

**The summary.** `signal_trace_stop`'s JSON gains `slots`: rows by (receiver, slot,
connection), with `count`, `first`, `last`, `thread` and `ms` (the total). The text
lists them after the signals. Each signal's row gains `connected` (at its last emission)
and `unseen` (the deliveries not seen, summed over its emissions), with `atMost` when
section 8 says the count isn't exact.

**The order lines** (the first 40 records, as 0086's) include deliveries, and form a
tree by cause (decision 7), as in the Summary:

- each record goes under its *parent*: a delivery's `from`, an emission's `in` (which may
  be a slot or a queued delivery);
- siblings are in the order of their numbers;
- each line keeps its thread and its time since the trace started;
- a tie marked uncertain sits under its parent, with its mark; a delivery with no `from`
  ("emitted before the trace", "too far behind") sits at the top, with its note;
- the heading reads "By cause, each under what caused it", where 0086's reads "In the
  order they began".

Without `slots`, every parent is an `in`, and the lines are 0086's, unchanged. What the
tree doesn't show is how threads interleaved: the numbers and times on each line say it,
and the events stay in the order of their numbers. A record numbered past 40 is left out
even when its cause is listed, as today.

**The tool list.** One property on `signal_trace_start` and one on `signal_watch`, about
210 bytes of the catalogue's 23,600 (`tests/gui/test_catalogue.cpp`). No change to the
tools' descriptions: the property's description says what it does, and the guide says
the rest.
The implementation measures the list and cuts words elsewhere if it is over.

### 10. The cost

**Without a `slots` trace:**
- The slot callbacks are null in Sonde's set, so Qt pays the null checks it already
  pays.
- Once the server has started, the event-notify callback stays registered (decision 3),
  and returns after one relaxed atomic load. Qt copies its list of callbacks per event.
  Measured on 2026-12-13, in Release builds, with the callback registered and returning
  at once, as Sonde's does with no `slots` trace (the median of 11 rounds each way, three
  runs; the benchmark is in the session notes, `0103-bench/`):

  | Per event | Qt 6.8.2, Linux arm64, GCC (sonde-dev image) | Qt 6.12.0, macOS arm64, Apple M2 Max |
  |---|---|---|
  | `sendEvent()` of a plain event | 19.9 ns, with it 22.8 to 23.0 ns: +3 ns | 15.7 ns, with it 16.0 ns: +0.3 ns |
  | `postEvent()` and its delivery | 233 to 234 ns: +1 ns at most, within the noise | 49.8 ns: +0.5 ns |
  | A queued signal and its delivery | 287 to 293 ns: +1.5 to 2 ns | 85 to 87 ns: +0.5 to 0.8 ns |

  So at most 3 ns an event, on Linux, where Qt 6.8 copies the callback list; a posted
  event or a queued call pays about 1 %. That is small enough to keep the callback
  registered (decision 3).

**During a `slots` trace,** on top of a trace's cost today:
- every emission in the process pushes and pops a frame;
- every direct method slot in the process: two callbacks, each a thread-local read; a
  record only when the top frame is traced;
- every event in the process: the type check; for a `MetaCall`, a lookup of its sender
  in the traced objects, under the shared lock emissions already take; for a traced one,
  the bracket, which adds one nested `notify()` call.

### 11. Compatibility

Everything is added: one optional argument on each of two tools, new fields in events and in the summary, a
new event kind on an existing source. Clients that ignore unknown fields see no change,
and with `slots` off nothing changes at all. `order` keeps its meaning. This keeps 1.x's
source compatibility ([Stability](../guide/reference.md#stability)).

### 12. Tests

- `tests/core`, one case per row of the spike's table: what the trace records, and that
  a direct functor isn't recorded and the reply says so.
- Designer's auto-connected slots (`connectSlotsByName()`) are recorded as direct slots.
- Sonde's own connections, a trace's and a watch's, are neither recorded as slots nor
  counted as connected.
- The count of section 8: a signal with a direct method slot, a lambda and a queued slot
  says "3 connected: 1 direct, 1 queued, 1 not seen"; with a QML handler, "at most".
- `receivers()` from the begin callback, on 6.8 and the newest Qt in CI, on the main
  thread and a worker: no deadlock (the spike of section 8, kept as a test).
- A queued chain across two threads, with the tree and the ties as in the Summary.
- The order ties of section 4, one case per row of its table: an event pending when the
  trace starts, a connection made mid-trace, a signal emitted from two threads, a
  receiver destroyed with deliveries waiting. Each is marked, or exact, as the table
  says; the blind spot is shown as documented.
- The bracket changes nothing the application sees: `deleteLater()` from a queued slot,
  with and without a nested `exec()`, deletes at the same point as without a trace
  (`notify()` nested once more raises `QThreadData`'s scope level, which deferred
  deletion reads); an event filter and a `notify()` override see the event once.
- The layout test for `QMetaCallEvent` against `Qt6::CorePrivate`, on 6.8 and the newest
  Qt in CI, and the start-up check of section 3 failing safely with a wrong layout.
- Following (section 5): a chain of three queued hops through untraced worker objects,
  and a fourth that is counted only; a followed object deleted, and another created at
  the same address during the trace, which starts afresh.
- The chaos test under ThreadSanitizer, with `slots` on and worker threads posting.
  Its application starts Sonde before its threads, as the guide says; a run that starts
  them first shows the registration race, and is how a change to that advice is judged.
- A watch with `slots` on a worker thread's object: its queued slot on the main thread
  is recorded and tied, and what that slot emits is followed; the watch's object
  destroyed while watched removes its entry; the lifetime limits are reached and said
  once.
- `tests/smoke/sweep.py` calls `signal_trace_start` and `signal_watch` with `slots`.
- The tour's trace chapter, run again with `slots`.

## Alternatives considered

- **Slot callbacks only** (where the task started). The spike shows they miss
  member-function pointers, lambdas, every queued delivery and QML: most of what an
  agent would want to follow.
- **Walk the sender's connection list at each emission** (`QObjectPrivate::ConnectionData`).
  It would name every receiver, direct functors included, and which connections are
  queued. But it is a large private layout, with bitfields, that changed in Qt 5.13 and
  again in 6; reading it from the callback means following Qt's lock-free protocol for
  connections removed during an emission. A layout mistake there crashes the
  application. Kept as a possible later step, for direct functors only.
- **`QObject::dumpObjectInfo()`,** parsed from the message handler. Public, but meant for
  people; it swaps the application's message handler and its text can change.
- **An event filter on each receiver.** Receivers aren't known in advance, a filter must
  live on its object's thread, and it gives no end of the slot.
- **Qt's tracepoints** (`Q_TRACE`, for LTTng, ETW or CTF), which do mark slot-object
  calls. Only in a Qt configured with `-trace`, which standard builds aren't, and read
  outside the process. The guide can point a developer with such a Qt to them.
- **Replacing a slot object's function pointer** to see direct functor calls. It needs
  the connection walk above, and writes into Qt's objects.
- **Record a queued delivery's start only,** without the bracket. No change to how the
  event is delivered, but no duration, and nothing the slot emits is tied to it: the
  chain breaks at the first thread hop, which is the case the design is for. The
  fallback if the `deleteLater()` test of section 12 can't be made to pass.
- **Tie queued deliveries by matching argument values.** Fails for signals without
  arguments and for repeated values, and compares copies of every argument.

## Decisions

Each with a recommendation first. Discussed one at a time on 2026-12-13, in the order
4, 1, 2, 3, 5, 6, 7; all were settled that day, and the document accepted.

### 1. Whether to record slots at all, and how

**Settled on 2026-12-13: both sources, the gap stated, and its size counted** (sections
2, 3 and 8).

- **Chosen: yes, from the slot callbacks (direct method slots) and the event-notify
  callback (every queued delivery), with the gap for direct functors stated in the
  reply, and counted per signal with `QObject::receivers()`.** On the main thread of
  modern code it adds little, since most direct slots are functors; across threads it
  adds the most. The count tells the agent how much it didn't see. A spike since showed
  that `receivers()` can't deadlock from the begin callback (open questions, spike 1),
  so the count stays.
- *Slot callbacks only:* simpler, one private struct already in use, but sees a minority
  of slots and none across threads.
- *Also walk connection lists for direct functors:* complete, at the price of the riskiest
  private layout Sonde would read (Alternatives).

### 2. How a queued delivery is tied to its emission

**Settled on 2026-12-13: by order, with every tie Sonde can tell is uncertain marked**
(section 4).

- **Chosen: by order, per connection.** "Emitted before the trace" and "too far behind"
  have no `from`. A tie after the signal's connections changed, or of a signal emitted
  from several threads, keeps its `from`, marked uncertain with the reason; decision 1's
  count is what makes the first of these visible. One blind spot remains, documented: a
  delivery waiting as the trace started.
- *Uncertain ties without `from`:* never states a cause Sonde isn't sure of, but the
  tree breaks where the flow is most tangled. A marked "uncertain" says nothing wrong
  either.
- *Not tied:* record deliveries with their sender and signal only, and let the agent
  match them. The tree breaks at every queued hop.

### 3. When to register the event-notify callback

**Settled on 2026-12-13: when Sonde's server starts, once, never unregistered** (section
3).

`QInternal`'s callback table has no lock (checked in Qt 6.12's QtCore: none of its three
functions calls a mutex). Qt reads it from every thread on every event, and registering
or unregistering while another thread reads it is a data race.

- **Chosen: when Sonde's server starts, once, never unregistered.** That is usually
  before the application starts its threads, the guide says to make it so, and the cost
  when off is section 10's. An application whose server never starts pays nothing.
- *At library load* (a constructor function in `Sonde::Core`): before `main()` and any
  thread, so a linked Sonde never races. But every application linking Sonde would pay
  for it, its server started or not, and a Sonde loaded later as a plugin needs the
  server-start registration anyway.
- *When the first `slots` trace starts, never unregistered:* nothing for applications
  that never use it, but registers while worker threads are most likely running.
- *Register and unregister with each trace:* no cost outside a trace, and the race
  every time.

### 4. What a slot's own emissions are recorded

**Settled on 2026-12-13: follow across queued deliveries only, 3 hops, a budget of 200,
entries dropped at `destroyed()`** (section 5).

- **Chosen: follow inside queued deliveries only.** An emission inside a queued or
  blocking-queued delivery is recorded whatever its object, with its own queued
  deliveries, to 3 hops, with a budget of its own. It is what makes the tree cross
  threads, where the agent can't widen the root: a worker's objects aren't traced
  senders.
- *Follow inside every delivery, to four levels* (this draft's first recommendation):
  the fullest tree, but inside direct slots on the main thread it records model
  internals, layout and property notifications, which shared the trace's 500 events
  with what the agent asked for. And it is not the gap: on the main thread the agent can
  widen the root.
- *Only traced objects' emissions,* as today: no new mechanism, but a hop to a worker
  ends the tree unless the agent traces the worker's objects too, which 0059 often
  rules out.
- *A `follow` argument, off by default:* the choice to the agent, at the price of
  another property in the tool list.

### 5. `signal_watch`

**Settled on 2026-12-13: `signal_watch` gains `slots` too** (section 1).

- **Chosen: add `slots` to `signal_watch`.** A trace takes main-thread objects as senders
  only (0059), and a watch already reaches worker objects, so a watch is the only way to
  start from a worker's signal. It costs one property in the tool list, and needs the spy
  set for slots only; without it, the watch works as today.
- *Unchanged* (this draft's first recommendation: "trace its object instead"): fails for
  a worker's object, which a trace leaves out. Its signal's slots would be seen only if a
  traced main-thread emission led to it.
- *Let a trace take a worker object as its root, for that object alone:* one tool for
  slots, but it reopens 0059's rule for traces, whose child-following and event filter
  are what that rule was about.

### 6. The option's name and default

**Settled on 2026-12-13: `slots`, a boolean, off by default, on both tools** (section 1).

- **Chosen: `slots`, a boolean, off.** Short, says what it adds, and costs no more than
  a trace or watch today when off. Next to `signal_trace_start`'s `signals`, a regular
  expression, an agent may take it for a filter and pass `"slots": "onSave"`; Sonde's
  argument check refuses that ("argument 'slots' must be of type boolean",
  `src/core/dispatch.cpp`), so the agent corrects it at once and nothing is recorded
  wrongly. The description begins "true to" to make the type plain. A filter on slots,
  if one is ever wanted, can widen the type to boolean or string without breaking a
  client that sends `true`.
- *`deliveries`:* more exact, since QML handlers and queued calls are not all slots, but
  Qt's users and agents think in slots.
- *`withSlots` or `followSlots`:* unlike `signals` at a glance, but longer for the same
  meaning.
- *On by default:* the tree whenever the callbacks are free. But deliveries roughly
  double a trace's events, so every existing use would read more, in tokens too, and
  pay for it when it only wanted to know which signals fire; and every existing watch
  would report more than it asked for.

### 7. The order lines

**Settled on 2026-12-13: a tree by cause** (section 9).

- **Chosen: a tree by cause:** a delivery under its `from`, an emission under its `in`.
  The text follows cause across threads, which is what the design is for; the numbers,
  times and events keep the order in time.
- *In the order they began, indented by `in`* (0086 as it is): each thread's nesting is
  exact, and interleaving shows, but queued deliveries sit at the top level, marked
  "queued from #N", and the agent rebuilds the tree.
- *Both lists:* complete, but about twice the text in every summary with `slots`.

## Open questions

Three were settled by spikes on 2026-12-13; none failed, so no fallback applies. The
spikes are throwaway code, kept out of the repository in the session notes
(`0103-spikes/`, with their outputs). They use public Qt headers only, as Sonde does: the
spy set's layout copied and found by name, `receivers()` through a pointer to member.
They ran on:

- Qt 6.12.0, macOS arm64, Apple clang, with AddressSanitizer (Homebrew);
- Qt 6.8.2, Linux arm64, GCC, with AddressSanitizer (Debian's Qt, in the `sonde-a11y-dbg`
  image);
- Qt 6.11.2, Linux arm64, GCC, with AddressSanitizer and QtCore's private headers (the
  `sonde-ft/kde-base:0096` image), to check the run-time findings against the header.

Not covered: x86-64 and Windows. The layout test of section 12 covers them in CI.

### Spike 1: `receivers()` in the begin callback (section 8). Settled: no deadlock

A begin callback called `receivers()` for every emission in the process, with a watchdog
that aborts after 10 to 20 seconds without progress. Eight cases, each run on all three
Qt versions:

| Case | Result, the same on all three |
|---|---|
| A direct method slot, a lambda and a queued slot on one signal | 3 |
| A QML object's signal with an `onFired:` handler and a C++ connection | 2: the QML handler is counted, as section 8 assumes |
| A worker thread emitting its own object's signal | 2, on the worker |
| Blocking queued: the worker's slot emits another signal of the sender whose emission the main thread is blocked in | 4, then 1 on the worker: the blocked emission holds no lock |
| A signal emitted from `connectNotify()` | 1: no lock held there either |
| `destroyed()` of an object being deleted | 2 |
| 4 threads connecting and disconnecting while 3 emit, for 3 s | no deadlock; 0.34 to 1.46 million calls in the whole run |
| 20,000 senders, created, emitted and destroyed (Qt's connection locks are a pool shared by address) | no deadlock |

No deadlock, and no AddressSanitizer report. The count stays in the design.

### Spike 2: delivering `MetaCall` events itself (section 3). Settled: nothing changes

The spike's event-notify callback delivered each `MetaCall` to the test's objects itself,
as section 3 describes, skipping only the event it was delivering, so queued calls
inside nested loops were delivered the same way. Six scenarios, each on the main thread
and on a worker, each run with that delivery off and on:

1. `deleteLater()`, then the slot returns;
2. `deleteLater()`, then a nested event loop;
3. a nested loop in which a timer calls `deleteLater()`;
4. `deleteLater()`, then `processEvents()` and `sendPostedEvents(DeferredDelete)`;
5. the receiver calls `deleteLater()` on itself, then runs a nested loop: the case
   Qt's scope level protects, by not deleting an object inside a loop started from its
   own event handler;
6. a queued call, run inside the nested loop, calls `deleteLater()`.

Each output logs when each object is destroyed, between numbered steps of the main
loop. On each Qt version, three runs with the delivery off and three with it on gave the
same output, line for line; 19 `MetaCall` events were delivered by the callback in each
run with it on. In scenario 5 the receiver is destroyed after its slot returns, with the
delivery on as without it. No AddressSanitizer report. The bracket stays; the start-only
fallback is not needed. Section 12's tests still cover these cases, and `exec()` of a
dialog, in Sonde's own suite.

### Spike 3: `QMetaCallEvent`'s layout on Qt 6.8 (section 3). Settled: the same

With no private headers in the 6.8 image, the spike found the fields at run time: it
posted queued calls with known values (the sender, the signal index, an argument of 42,
a slot method index, a slot object), and in the event-notify callback looked for each
value in the event's memory. Debian's 6.8 symbols are local, so the slot object and the
static metacall function were matched by their offsets in the executable, read with
`nm`. Byte offsets from the start of the event, on 64-bit:

| Field | 6.8.2 (found) | 6.11.2 (found, and header) | 6.12.0 (found, and header) |
|---|---|---|---|
| `signalId_` (int) | 16 | 16 | 16 |
| `sender_` | 24 | 24 | 24 |
| the latch: non-null for blocking queued only | 32 | 32 (`QLatch *latch`) | 32 (`QLatch *latch`) |
| `d.slotObj_` | 40 | 40 | 40 |
| `d.args_` | 48 | 48 | 48 |
| `d.callFunction_` | 56 | 56 | 56 |
| `d.nargs_` (int) | 64 | 64 | 64 |
| `d.method_offset_`, `d.method_relative_` (ushort) | 68, 70 | 68, 70 | 68, 70 |

So one copied layout serves 6.8 to 6.12; no version switch, and no need for Qt 6.10. What
6.8 calls the pointer at 32 wasn't read (no header); only its offset and when it is set
matter, and Sonde doesn't read it. Section 3's run-time check stays, for a later Qt that
moves them.

### Linux function names. Settled: a module and an offset, as stack samples give

`dladdr()` finds nothing in most Linux executables. In the spike's Linux build, even
linked with `-rdynamic`, the slot objects' functions were local symbols, which
`dladdr()` doesn't find; on macOS it found them. Reading the executable's own symbol
table would work, but would make Sonde a symboliser of its own. Settled on 2026-12-13:
it doesn't. A slot object's function is named as a stack sample names a frame (0016),
by the same code: its module and the offset into it, and its name where that is
certain. Where there is no name, the delivery says "a function" with the module and
offset (`"function": { "module": "orders", "offset": 104912 }`), which is what
`addr2line` or `atos` needs. macOS keeps its names, and Windows gets what stack samples
get there.

### Still open

Nothing.

## Implementation notes

Implemented in "Record the slots each signal ran (0103)" (2026-12-13), as designed except:

- **When the callback is registered:** when the signal tools are installed
  (`installStandardTools()` or `installIntrospectionTools()`), not when the server starts
  listening. That is the same moment in the usual `main()`, and earlier where a server is
  made and only later started. An application that installs the tools but never
  listens registers it too. The guide ([using.md](../guide/using.md), step 2) says to
  install them before starting threads.
- **A followed object's `destroyed()` is connected.** Section 5 says the spy set reports
  every object's `destroyed()`. It doesn't: `~QObject` emits it only when something is
  connected to it. Without a connection, a followed object's entry outlived it, and an
  object made later at its address had its emissions counted against the first one's
  ties. Sonde now connects to `destroyed()` when it starts following an object, and
  disconnects when the trace ends; the connection counts as Sonde's own.
  `SlotsTest.AFollowedObjectsAddressReusedStartsAfresh` reuses the address with
  placement `new`, and fails without the connection.
- **What a nested event loop runs isn't followed.** Found by section 12's tests: a queued
  slot that ran `QEventLoop::exec()` (or a dialog's) made everything that loop ran look
  caused by the slot, Sonde's own socket included, and the trace followed it. Each frame
  now keeps its thread's `QThread::loopLevel()`, and following stops at a frame of a
  lower level. `QCoreApplication::processEvents()` called in a slot runs no new loop
  level, so what it runs is still nested in the slot.
  `GuiTest.ASlotThatRunsADialogBehavesAsWithoutATraceAndIsntFollowedInto` and
  `SlotsTest.DeliveringItselfChangesNothingTheApplicationSees` fail without it.
- **A thread's last emissions.** Found by the GCC build in the sonde-dev image, where
  glibc reported a corrupt heap as a `std::thread` ended during a trace with `slots`.
  A thread's `thread_local` objects are destroyed before Qt lets go of the `QThread` it
  adopted for it, which emits signals; with `slots` every emission pushes a frame, so the
  callback pushed onto a stack already destroyed. (Before, only traced senders' emissions
  used the stack, and an adopted thread's own aren't traced.) The stack and the cached
  thread name now say when they have gone, and the thread's last emissions get a small
  stack that is never freed. macOS's allocator didn't notice; the two tests that emit
  from a `std::thread` aborted on Linux.
- **A delivery's event is made when the slot returns,** with its number taken when it
  began, so events aren't in number order. The summary and the order lines sort by
  number.
- **Blocking-queued deliveries** are tied by order, as queued ones are; the emitting
  thread is still inside the emission, which shows in the times.
- **"connections changed"** marks every later tie of that signal in the trace, not only
  the next.
- **A watch's deliveries** are events of category `delivery`, and its emissions' events
  get `emission` and `in`. `signal_unwatch` gives each watch's counts, "not seen"
  included, by id or with `all`; with `all` it first said only how many watches ended.
- **`function`** is a string where the name is certain, and `{ "module", "offset" }`
  otherwise.
- **The line about what isn't seen** says "member-function pointers and lambdas", not
  "functions and lambdas": on stream-player, whose stages connect `&Stage::input`, the
  first wording read as free functions.
- **The tool list:** the property says "Also record the slots each signal ran.", and
  words were cut in the signal tools to stay within 23,600 bytes (the changelog lists
  them).
- **The layout check** runs at the first `slots` trace or watch, as section 3 says, and
  its result is kept. Tests can make it fail (`forceLayoutProblemForTest()`); then queued
  slots are off, the reply says why, and direct ones are still recorded.
- **Only the start of `QMetaCallEvent` is the same** in Qt 6.8 and 6.12. Qt 6.8 keeps
  an argument buffer after the fields Sonde reads; Qt 6.12 has moved it to
  `QQueuedMetaCallEvent`. The layout test first required the two sizes to be equal,
  which held on the Qt 6.12 it was written on and failed to compile in CI on Qt 6.8.3;
  it now requires Sonde's copy to fit, and the run-time tests still read each field
  back from real events.
- **Checked with Sonde:** on stream-player, a watch and a trace with `slots` on the
  scaler record each queued delivery to the video buffer, on the buffer's thread, tied
  to its emission; on the widgets demo and the tour, whose connections are all lambdas
  and member-function pointers, only the counts change. Both are in
  [rough-edges.md](../rough-edges.md), with the slot named only by its class.
- **Not run here:** ThreadSanitizer, and the chaos test, which runs only in its
  container. CI's TSan job runs the unit tests and the smoke test, whose sweep calls both
  tools with `slots`; the chaos test draws `slots` at random, as it does every boolean
  argument, in both its CI runs.
- **Read as bytes, not through a cast.** The nightly chaos test, with UBSan, failed every
  seed from the day this merged: Sonde cast a `QMetaCallEvent` to its copy of the
  layout, a class the event isn't, and UBSan's `vptr` check reports that as undefined.
  "Read a queued call's fields as bytes, not through a cast" (2026-12-14) copies each
  field out with `memcpy`, at the offset the copy gives it; the copy is now only a map.
- **A member-function slot's name.** Design
  [0113](0113-naming-a-member-function-slot.md) ("Name a queued member-function slot
  (0113)", 2026-12-14) names the member function behind a queued delivery to a
  member-function pointer, rather than its class, reading the pointer from the slot object
  after the layout check has read one back.

"Fix what the 1.17.0 review found" (2026-12-16):

- A watch with `slots` stopped recording only when it ended, so a server destroyed with
  one still open left Qt's hooks installed, and every emission in the process went
  through them. Letting the watches go with the signals source now stops them, pending
  ones too.
- A trace's clocks started again after its objects were connected, while other threads
  could already read them: a data race. They start before.
- On Windows, naming a queued slot's function used DbgHelp on whichever thread delivered
  it, beside the sampler: one mutex now holds every use of Sonde's DbgHelp session.
- Left as known issues in the changelog: a `MetaCall` event read as a `QMetaCallEvent`
  before its type is checked, a followed object's first ties, Sonde's own count at a
  reused address, and receivers with a meta-object of their own taken for Sonde's.

"Read only Qt's queued calls as queued calls" (2026-12-18):

- The callback read every `QEvent::MetaCall` event as a `QMetaCallEvent` (1.17.0's known issues); QtDBus posts
  others of that type, laid out differently. It now reads one only if its virtual table is
  a queued call's: the table of the layout check's own calls, and those of
  `QMetaCallEvent` and `QQueuedMetaCallEvent`, looked up by their exported names
  (`_ZTV14QMetaCallEvent`, `??_7QMetaCallEvent@@6B@`), trusted only if the check's calls
  had one of them. The lookup is needed from Qt 6.11, where queued calls are
  `QQueuedMetaCallEvent`s and only blocking calls `QMetaCallEvent`s, so the check sees one
  class of the two; where it fails, blocking calls there go unrecorded, and count as
  unseen. Neither RTTI (Sonde builds without it) nor QtCore's private headers are needed.
  Other events are let through unread.

## References

- `src/core/signalspy.cpp`, `src/core/signalspy_p.h` (the spy set; `slotBegin` unused so far)
- `src/core/signaltrace.cpp` (`SpyRegistry`, `beginEmission()`, `qmlSignalEmitted()`)
- `src/core/signaltools.cpp`, `src/core/signalcapture_p.h` (`signal_watch`, `SignalCapture`)
- `tests/core/test_signalspylayout.cpp` (the layout test this would extend)
- `tests/gui/test_catalogue.cpp` (the tool list's budget)
- QtCore: `qobject.cpp` (`doActivate()`, `QMetaCallEvent::placeMetaCall()`),
  `private/qobject_p.h` (`QSignalSpyCallbackSet`, `QAbstractMetaCallEvent`,
  `QMetaCallEvent`), `qnamespace.h` (`QInternal::registerCallback()`),
  `qcoreapplication.cpp` (`notifyInternal2()`)
- [tools.md](../guide/tools.md) (signal traces)
