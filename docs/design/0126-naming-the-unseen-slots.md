# 0126: Naming the slots a trace didn't see

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Name the connections a trace or watch didn't see (0126)" (2026-12-17) |
| **Created** | 2026-12-17 |
| **Updated** | 2026-12-17 |
| **Updates** | [0103](0103-slots-in-signal-traces.md) (section 8: what the trace says about what it can't see) |
| **Related** | [0125](0125-what-a-signal-is-connected-to.md) (what a signal is connected to), [0113](0113-naming-a-member-function-slot.md) (naming a member-function slot), [0059](0059-objects-on-worker-threads.md) (objects on worker threads), [0062](0062-threads-without-an-event-loop.md) (thread ports) |

## Summary

A trace or watch with `slots` can't see a direct call to a lambda or a member-function
pointer: Qt calls no hook for it (0103, section 8). It counts such calls ("1 not seen")
but can't say what they were. 0125 gave Sonde a safe reader of a signal's connections.
This design uses it when a trace or watch ends: for each signal with deliveries not
seen, it lists the connections no delivery was seen for, each with its receiver and its
function, in the same form as `object_inspect`'s `connections`. The calls themselves
stay unseen; what was connected is named.

## Motivation

### What goes wrong

The rough edge of 2026-12-13 ([rough edges](../rough-edges.md#open)): on the widgets
demo, a click's `clicked()` said "connected 1, unseen 1", the tour's trace chapter run
again with `slots` showed no delivery, and on stream-player a watch on
`s1.video.2.deinterlace`'s `output` ended "10 not seen over 10 emission(s)": every
direct connection there is to a member-function pointer or a lambda.

On the widgets demo today (2026-12-17), a trace with `slots` around a click on Greet:

```text
$ sonde --local sonde-0126 signal_trace_start '{"object":"greetButton","slots":true,"depth":0}'
$ sonde --local sonde-0126 input_click '{"object":"greetButton"}'
$ sonde --local sonde-0126 signal_trace_stop '{"trace":2}'
Trace 2 ended (stopped), after 168 ms: 3 emission(s) of 3 signal(s) from 1 object(s); 3 recorded as events from 'signals'.
Direct connections to member-function pointers and lambdas aren't seen; what they emit is.
By cause, each under what caused it:
  #1 @0xbb2c49590 QPushButton#greetButton pressed()           main       27.501
  #2 @0xbb2c49590 QPushButton#greetButton released()          main       27.587
  #3 @0xbb2c49590 QPushButton#greetButton clicked(false)      main       27.608
```

The text says nothing about what `clicked` called; only the structured content has
`"signal": "clicked(bool)", "connected": 1, "unseen": 1`. The answer is in the button's
connections, which `object_inspect` with `connections` now lists:

```text
  void clicked(bool)
    -> @0x16eed94a0 QMainWindow#mainWindow  MainWindow::MainWindow()::'lambda'()  auto
```

An agent following a click has to know to ask for that, on every sender, and match it
against the trace by hand.

### Goals

- When a trace or watch with `slots` ends, name what each unseen delivery could have been:
  the connections of the signal no delivery was seen for.
- No new reading of Qt's internals: 0125's walk, on the sender's thread, as it is.
- No new argument, and nothing for an agent to ask for: it comes with `slots`.

### Non-goals

- Seeing the calls themselves (when, how long, what they emitted on their own): that
  needs the slot object's function replaced, which 0103 rejected, and still does.
- Traces and watches without `slots`, which count no deliveries.

## Prior art

### The MCP specification

The same check as 0125's, on the same day: the
[2026-07-28 revision](https://modelcontextprotocol.io/specification/2026-07-28), its
[changelog](https://modelcontextprotocol.io/specification/2026-07-28/changelog), and the
[SEP index](https://modelcontextprotocol.io/seps/index). This is a tool's output, which
MCP doesn't describe. Verdict: *not applicable*.

### Sonde

- **0125's walk** (`Detail::connectionsOf()`): a signal's connections, read on the
  sender's thread, receivers of other threads given only by address. *Used,* as it is.
- **0103's counts:** `connected` and `unseen` per signal, and the slot rows (receiver,
  slot or function, connection type) of what was seen. *Used:* the rows are what a
  connection is matched against.
- **0103's rejected alternative,** "walk the sender's connection list at each emission":
  rejected for the layout and the lock-free protocol, both of which 0125 has now built
  and checked. It is D2's option B.

## Decisions

### D1. What is named

- **A (recommended): the connections no delivery was seen for.** For each signal with
  `unseen` above 0, its connections at the end, less those a seen delivery matches (same
  receiver; same method, or same function), less Sonde's own. That is the gap, and only
  the gap: what was seen is already a slot row.
- B: every connection of each signal with `unseen` above 0, seen ones marked. Simpler (no
  matching), but repeats the slot rows, and a long list hides the one that matters.

A connection to another thread's receiver can't be matched by its function (0125, D3′):
it is named, by receiver only, when no delivery to that receiver was seen.

*Decided (2026-12-17):* A, as recommended.

### D2. When the connections are read

- **A (recommended): when the trace or watch ends, on each sender's thread.** As
  `object_inspect` reads them (0125): a main-thread sender at once; a sender of another
  thread through its event loop or its port (0062), which the end waits for, no longer
  than the server's `guiResponseTimeout`; a thread that doesn't answer gets "not named:
  its thread didn't answer". The cost: `signal_trace_stop` and `signal_unwatch` answer
  later for a worker sender, a trace that ends by itself emits its summary later, and the
  connections named are those at the end, not at the emission ("connected now"). A
  connection made and broken during the trace isn't named; nor is a single-shot one.
- B: at each traced signal's first emission, in the signal-spy callback, when it runs on
  the sender's thread. The connections as they were. But telling the emitting thread is
  the sender's needs one more of Qt's private layouts (`QThreadData::threadId`, as
  `activate()` reads it), and the walk runs inside the application's emission.
- C: when the trace starts. Misses the connections the traced action makes, which are
  often the ones in question.

*Decided (2026-12-17):* A, as recommended.

### D3. Where they are shown

- **A (recommended): in the text and the structured content.** The reply's text holds the
  summary's notes, not its per-signal rows, which are structured content only (0040). So
  the text gains a note after the order lines, one block per signal with deliveries not
  seen, each connection as `object_inspect` gives it:

  ```text
  Not seen, of the connections there at the end:
    @0xbb2c49590 QPushButton#greetButton clicked(bool), 1 of 1 delivery:
      -> @0x16eed94a0 QMainWindow#mainWindow  MainWindow::MainWindow()::'lambda'()  auto
  ```

  A watch's end line ("slots: … 10 not seen over 10 emission(s)") is followed by the same
  block. The structured content: each signal row gains `unseenConnections`, an array in
  `object_inspect`'s form (`receiver`, `description`, `slot`, `type`, or `otherThread`).
- B: in the structured content only. Fewer words, but an agent reading the text, which is
  most of them, still sees only a count.

*Decided (2026-12-17):* A, as recommended.

### D4. How many are named

- **A (recommended): at most 5 a signal, then "and *N* more".** A signal with dozens of
  connections (a model's `dataChanged`) would otherwise fill the reply. Those not named
  are counted, and `object_inspect` lists them all.
- B: all of them.

*Decided (2026-12-17):* A, as recommended.

## Design

Assuming the recommendations.

### What happens at the end

`Trace::end()` and a watch's end, on the main thread, today make the summary at once.
With `slots`, and at least one signal with `unseen` above 0:

1. Group those signals by sender.
2. For each sender, read its signals' connections on its thread, as `object_inspect`
   does: at once for a main-thread sender, else posted to its thread or its port. A
   sender destroyed meanwhile gets "not named: the object is gone".
3. When every answer has come, or the limit has passed, match (D1) and make the summary.

`signal_trace_stop` and `signal_unwatch` become asynchronous tools (`addAsyncTool`), as
`object_inspect` is. A trace that ends by itself (its time, or its root destroyed) does
the same before it emits its summary event.

### Matching

A seen delivery's slot row has the receiver's id, and the method's signature or the
function's name. A walked connection matches a row of the same signal when:

- the receiver's id is the row's, and
- for a method, the signature is the row's `slot`; for a slot object, its function's name
  is the row's `function` (both come from 0113's naming, so they are the same string, or
  the same module and offset).

A receiver of another thread (0125: only an address) matches any row with its id.

### The output

D3's note, after the order lines; D4's cap. "Of the connections there at the end" says the
list is of the end, not of the emission. A watch's end line, "slots: … 10 not seen over 10 emission(s)", is
followed by the same lines.

### Tests

- Unit: a trace with `slots` over a signal connected to a lambda, a member-function
  pointer and a method: the method is seen, the other two are named; a watch's end names
  them too; a worker sender's are read on its thread; a thread that doesn't answer is
  said so; a seventh connection is "and 1 more".
- Smoke: the widgets demo's Greet click with `slots` names the main window's lambda.
- The sweep already stops traces and watches on every kind of object.

### Docs

`tools.md`'s "Which slots ran?" section, and its gap paragraph; the changelog; the
rough edge of 2026-12-13, which stays open for the calls themselves; 0103's section 8 gets
an "Updated by" link.

## Alternatives considered

- **Replace the slot object's function,** to see the calls: 0103 rejected it; it writes
  into Qt's objects, and nothing here changes that.
- **Tell the agent to run `object_inspect` with `connections`** in the trace's gap line,
  and do nothing else: no new code, but it leaves the matching to the agent, for each
  sender.

## Open questions

1. Whether a watch's events (each emission) should name unseen connections too, rather
   than only its end line. Not now: an emission is one line, and the end says it once.

## References

- [Rough edges](../rough-edges.md): "with `slots`, an application connected by
  member-function pointers shows only counts" (2026-12-13).
- [0103](0103-slots-in-signal-traces.md), section 8, and its alternatives.
- [0125](0125-what-a-signal-is-connected-to.md): the walk.

## Implementation notes

"Name the connections a trace or watch didn't see (0126)" (2026-12-17):

- **A trace's read is always at once.** A trace spies only on objects of its own thread
  (0103), so every sender with a handler is the main thread's, and its connections are
  read before the summary, with no wait. Only a watch, which can be on a worker's object,
  posts to another thread and waits.
- **A followed signal isn't named.** Its sender has no handler, so the trace holds no
  guard on it, and its address alone can't be read safely. The guide says so.
- **The count line says "N not seen",** not the sketch's "1 of 1 delivery": it is the
  same count the watch's end line gives, and a delivery that was seen isn't part of it.
  A signal whose every connection matched a seen delivery (QML's, or a tie) gets no line.
- **"its thread didn't answer in time",** and a limit of 0 waits without one, as the
  server's other waits do.
- **A watch's block names the sender by id only:** the end line before it names it in
  full.
- **`object_inspect` shares the description.** The connection lines and rows moved to
  `describeConnection()` in `connections.cpp`, so the inspector and the note can't drift
  apart.
- **The answer from another thread goes to the application object,** and the trace's or
  call's guard is checked there: posting to the context itself, checked on the worker,
  could race with its deletion.

"Fix what the 1.19.0 review found" (2026-12-17):

- **A watch's read goes to its sender's thread, not through the sender.** The thread is
  the one recorded when the watch began, and the read is posted to an object of Sonde's
  own moved there: the sender, on its own thread, may be being destroyed as the watch
  ends. A sender that moved since is "not named, it moved to another thread"; one gone
  is "the object is gone" at once, not at the limit.
- **A thread that has ended says so at once,** also when its port ended just as the read
  was posted (then `post()` calls neither of its callbacks), so a limit of 0 doesn't wait
  for it. A thread that never runs the read still waits, as the server's other waits do
  with 0.
- **A trace's request is copied from its handler's guard,** and an object that moved to
  another thread during the trace isn't read.
