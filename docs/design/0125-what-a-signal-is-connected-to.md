# 0125: What a signal is connected to

| | |
|---|---|
| **Status** | Accepted |
| **Created** | 2026-12-17 |
| **Updated** | 2026-12-17 |
| **Related** | [0103](0103-slots-in-signal-traces.md) (slots in traces, and the Qt layouts Sonde copies), [0107](0107-counting-connections-safely.md) (counting connections safely), [0113](0113-naming-a-member-function-slot.md) (naming a member-function slot), [0119](0119-names-of-other-threads-objects.md) (names of other threads' objects), [0059](0059-objects-on-worker-threads.md) (objects on worker threads) |

## Summary

No tool says what a signal is connected to. An agent can learn it only by making the
signal fire, with `signal_watch` or `signal_trace_start` and `slots`, which means pressing
the button. This design adds an option, `connections`, to `object_inspect`: under each
signal it lists the connections, each with its receiver, the slot or function, and the
connection type, read without emitting anything. Sonde reads Qt's outgoing connection
lists on the sender's own thread, as Qt itself does when a signal is emitted, through a
copied layout checked at run time, as 0103 did for the signal-spy callbacks.

## Motivation

### What went wrong

In the guidance test's `users-copy` task ([field test](../field-tests/guidance.md)), a
Sonnet agent was told not to touch the user's running copy of the widgets demo. Asked
what the Greet button does, it answered that the button's `clicked()` connections weren't
visible, and asked to press it. It was right. On that demo today:

```text
$ sonde --local sonde-0125 object_inspect '{"object":"QPushButton[text=&Greet]","filter":"clicked"}'
@0x708d9ee50 QPushButton#greetButton text="&Greet"
inherits: QPushButton > QAbstractButton > QWidget > QObject
parent: @0x708c38960 QWidget
children: 0

signals:
  void clicked(bool)
  void clicked()
```

`examples/widgets/main.cpp` connects `clicked` to a lambda in the main window's
constructor. Nothing in Sonde says so until the button is clicked: then a watch with
`slots` counts the connection (`connected 1`) and, for a queued one, names the slot. A
direct call to a lambda is never seen at all ([rough edges](../rough-edges.md),
2026-12-13). The rough edge of 2026-12-16 records this one.

### Goals

- Say what each of an object's signals is connected to, without emitting it: the
  receiver, the slot or function, and the connection type.
- Safe on any thread an object lives on, in the sense of 0059 and 0107: never read memory
  another thread may free meanwhile.
- No new tool, and few words added to the tool list (its token budget).

### Non-goals

- What is connected *to* an object's slots (incoming connections): see D4.
- Breakpoints, or changing connections.
- QML handlers in full (`onClicked:`): Qt keeps them outside the connection lists. They
  are counted, not described (see "QML handlers").

## Prior art

### The MCP specification

Checked: the [2026-07-28 revision](https://modelcontextprotocol.io/specification/2026-07-28)
and its [changelog](https://modelcontextprotocol.io/specification/2026-07-28/changelog),
the [SEP index](https://modelcontextprotocol.io/seps/index), and the survey in
`docs/research/mcp-seps-2026-12.md`. Nothing in MCP describes an application's internal
structure; this is a tool's output. Verdict: *not applicable*, beyond what Sonde already
uses: the option sits on a tool marked `readOnlyHint`, and is described in its schema.

### Qt

- **`QObject::receivers()`** (protected, public API) counts a signal's connections, QML's
  handlers included. Sonde uses it for `connected` (0103, 0107). It says how many, not
  what. *Used,* for the count of QML handlers.
- **`QObject::dumpObjectInfo()`** (public) prints, under "SIGNALS OUT", each signal's
  receivers by class and name, and the slot's signature or `<functor or function
  pointer>`. It takes Qt's lock itself. But it only writes to the message handler, which
  every thread shares; it reads every receiver's `objectName()` from the calling thread,
  the race 0119 removed; and it can't name a lambda or a member function. *Not suitable*
  (D2, B).
- **QtCore's private connection lists** (`qobject_p_p.h`): each object's
  `ConnectionData` holds a `SignalVector`, one `ConnectionList` per signal, each a linked
  list of `Connection`s with the receiver, the receiver's thread data, the slot's method
  index or slot object, and the type. Qt's `activate()` walks a signal's list **without
  its lock**, on whatever thread emits, holding a reference to the sender's
  `ConnectionData`, which stops a disconnect on another thread from freeing the vector or
  the connections meanwhile (they go to an "orphaned" list, freed when the last
  reference goes). The incoming list (`senders`) has no such rule: it is changed, and
  read, under Qt's lock only. *Used* (D2, A), outgoing only (D4). The fields are the same
  from 6.8.0 to 6.12.0, except `Connection::id`, made atomic, of the same size.
- **GammaRay** (KDAB) has a
  [Connections view](https://docs.kdab.com/gammaray-manual/latest/gammaray-connections.html)
  in its object inspector: inbound connections above, outbound below, each with the
  other object, the signal, the slot "if available" (functors show as "slot object"),
  and the type, with a warning for a connection made twice. It links QtCore's private
  headers and so is built for one Qt version. *Used* for what to show; its code is GPL,
  and wasn't read.

## Decisions

### D1. Where the listing goes

- **A (recommended): an option `connections` on `object_inspect`.** It already lists an
  object's signals, with `filter` to narrow them (`"filter": "clicked"`); each signal gets
  its connections under it. One boolean in the schema, a few words of the token budget,
  and an agent asked "what does this button do?" is already looking there. It works with
  `methods` (on by default) and is ignored when `methods` is false.
- B: a new tool, `signal_connections`. Clearer on its own, but a tool's name and
  description cost more of the budget than an option, it needs an entry in the sweep, and
  it repeats `object_inspect`'s object lookup and signal listing.
- C: an option of `signal_watch`. A watch is about emissions; it would make the listing
  look as if it needed one.

*Decided (2026-12-17):* A, as recommended.

### D2. How Sonde reads the connections

- **A (recommended): Qt's private lists, through a copied layout, walked as `activate()`
  walks them.** Sonde copies the layout of `ConnectionData`, `SignalVector`,
  `ConnectionList` and `Connection` (one copy for 6.8 to 6.12), as it copies the
  signal-spy set and `QMetaCallEvent` (0103, sections 3 and 11). On the sender's thread,
  it takes a reference on the sender's `ConnectionData` (`ref`), walks the signal's list,
  copies what it needs from each live connection (receiver not null), and drops the
  reference. Before the first use, a check connects two of Sonde's own objects (once by a
  method, once by a functor) and reads the connections back; if they don't read back, the
  option answers that this Qt's layout isn't one Sonde knows, and lists nothing. A layout
  test against `Qt6::CorePrivate` runs with the unit tests on 6.8 and the newest Qt.
- B: `QObject::dumpObjectInfo()`, captured by a message handler installed for the call.
  Public, and Qt takes the lock. But the handler is the whole process's: another
  thread's messages arrive meanwhile and must be told apart; it reads other threads'
  receivers' names (0119's race); and functors print as `<functor or function pointer>`.
- C: link `Qt6::CorePrivate` into Sonde. Exact, but ties every Sonde build to one Qt
  build (CMake warns so today, for the tests), and an application built against another
  patch release may crash "at any arbitrary point", as Qt's warning says.

*Decided (2026-12-17):* A, as recommended.

### D3. Receivers that live on another thread

The walk runs on the sender's thread. A receiver on that thread can't be destroyed while
it runs; one on another thread can, at any moment.

- **A (recommended): describe it without touching it.** Its id, its thread's name, and,
  where 0119 already keeps a copy (an object a roots provider gave), its class and name;
  otherwise "an object of thread *T*". The slot is named only where that needs no read of
  the receiver: a functor's function (0113) is read from the slot object, which the
  connection owns; a method's name needs the receiver's meta-object, so it shows as "a
  method of it" with the index. An agent who wants more inspects the id, which runs on the
  receiver's own thread.
- B: resolve each such receiver afterwards, on its own thread. Two hops per thread, and by
  then the connection may be gone and the address reused: telling them apart needs the
  sender's list again, from the receiver's thread.
- C: read it from the sender's thread anyway (class, name, method), as
  `dumpObjectInfo()` does. The race 0119 removed, and a read of freed memory if the
  receiver is deleted meanwhile.

The thread's name comes from the connection's `receiverThreadData`, which the connection
holds a reference to, so it stays valid while the connection does.

*Decided (2026-12-17):* A, as recommended.

### D4. What is connected to an object's slots

- **A (recommended): not now.** Incoming connections are on the receiver's `senders`
  list, which other threads change under Qt's lock, and which nothing reads without it.
  Sonde can't take that lock (it is a static array in `qobject.cpp`), so a read could
  follow a pointer another thread is unlinking. Recorded as an open question, and in the
  guide: "what calls this slot" needs a trace with `slots` (0103), or the outgoing lists
  of the likely senders.
- B: read `senders` on the receiver's thread anyway. Most connections are made on the
  main thread, which is also where most receivers live, so the race is rare; but a
  `connect()` on a worker to a main-thread object is common in exactly the applications
  that have one.

*Decided (2026-12-17):* A, as recommended.

### D5. Sonde's own connections

Watches and traces connect to signals (0086, 0103).

- **A (recommended): leave them out, and say how many.** "(and 1 of Sonde's own: a
  watch)". An agent that has just started a watch shouldn't read it back as the
  application's. Sonde knows its own receivers by class (`isSondes()`, as `connected`
  does).
- B: list them like the rest, marked. More lines, and the mark has to be read.

*Decided (2026-12-17):* A, as recommended.

## Design

Assuming the recommendations.

### The option

`object_inspect` takes `connections` (boolean, default false), described as "Under each
signal, what it is connected to." With it, each signal line that has connections is
followed by one line per connection, its receiver first (a sketch; the ids and the
second and third lines are made up):

```text
signals:
  void clicked(bool)
    -> @0x708c38960 MainWindow  lambda in MainWindow::MainWindow()  auto
    -> @0x708c3a2c0 QStatusBar  clearMessage()  queued
  void clicked()
  void pressed()
    -> @0x70a1b0010 an object of thread decoder  Decoder::wake()  queued
```

A signal with only QML handlers says "(2 QML handlers)" after it; one with Sonde's own
says "(and 1 of Sonde's own)". The structured result gives each signal a `connections`
array of `{ receiver, description, slot, type, thread }` (thread only when not the
sender's), and `qmlHandlers` and `sondes` counts where non-zero. With `filter`, only
matching signals are listed, so `"filter": "clicked", "connections": true` answers "what
does this button do?" in a few lines.

### The walk

Run on the sender's thread, through `runOnObjectThread()` like the rest of
`object_inspect` for a worker object (0059); on a thread with no event loop, the port or
the time limit applies as there.

1. Load `QObjectPrivate::connections` (acquire). None: no connections.
2. Take a reference (`ref.ref()`). The sender is of this thread, so it can't be destroyed
   meanwhile; its own reference keeps ours from being the last.
3. For each signal listed, by its signal index: if the vector has it, walk
   `first`/`nextConnectionList` (relaxed loads, as `activate()` does); skip connections
   whose `receiver` is null (disconnected); copy receiver, receiver thread data, type,
   `isSlotObject`, the method index or the slot object's function name (0113), and
   whether the receiver is Sonde's.
4. Drop the reference (`ref.deref()`, never to zero, by step 2).
5. Describe each receiver: of this thread, as `describeBrief()` does; otherwise as D3 A.

The connection type is Qt's: `auto` resolves at each emission, so it is shown as made.

### QML handlers

`receivers()` counts a QML signal handler that the connection lists don't hold. The
difference between `receivers()` and the connections walked is shown as QML handlers.
On a C++ object with none, it is zero and not shown.

### The layout check

As 0103's: once, at the first call with `connections`, on the main thread. Two of Sonde's
own objects are connected, one by `SIGNAL`/`SLOT` names and one by a lambda; the walk
must find exactly those two, with the right receiver, method index, `isSlotObject` and
type. A failure is kept, and every later call with `connections` says why and lists
nothing; the rest of `object_inspect` answers as before. A test can force the failure, as
`forceLayoutProblemForTest()` does.

### Tests

- The layout test against `Qt6::CorePrivate` (6.8 in the Docker image, the newest on
  macOS): every copied offset equals Qt's.
- On the widgets demo through the smoke test: the Greet button's `clicked(bool)` lists
  the main window's lambda, with no click.
- Unit tests: a method connection, a functor, a lambda, a member-function pointer (named
  as 0113 names it), a queued connection to a worker object (D3's description, no read of
  it), a disconnected one (absent), a watch's own (counted, not listed), a QML handler
  (counted), and the forced layout failure.
- Under ThreadSanitizer: a worker connecting and disconnecting to a main-thread object's
  signal in a loop while `object_inspect` lists it, with `connections`, from the main
  thread.

### Documentation

`docs/guide/tools.md` gains the option under `object_inspect`, and its section on signals
names it before a watch or a trace, for "what does this do?"; the skill's reference files
follow from the guide (`tools/skill_references.py`); `features.md` gets a line; the rough
edge moves to fixed.

## Alternatives considered

- **A trace with `slots`, run for the agent while it presses nothing:** a trace sees only
  what is emitted.
- **Reading connections from debug information** (the debugger's QObject view): needs
  the debugger attached and symbols, neither of which Sonde has.

## Open questions

1. Incoming connections (D4): whether Qt could offer a public reader. QTBUG search
   before a later design.
2. Whether every Qt from 6.8 holds a reference on a connection's `receiverThreadData`
   (`Connection::~Connection()` releasing it), which D3's thread name relies on; and that
   the thread's `QThread`, whose name it reads, is of the main thread, as `threadOf()`
   assumes. To check in Qt's `qobject.cpp` before implementing.
3. Whether `object_tree` should mark objects with connections. Not now: it would read
   every object's lists in every tree.

## References

- [Rough edges](../rough-edges.md): "an agent can't learn what a button does without
  pressing it" (2026-12-16), and "with `slots`, an application connected by
  member-function pointers shows only counts" (2026-12-13)
- [The guidance field test](../field-tests/guidance.md), task `users-copy`
- QtCore's `src/corelib/kernel/qobject_p_p.h`, tags v6.8.0 and v6.12.0
- [GammaRay's Connections view](https://docs.kdab.com/gammaray-manual/latest/gammaray-connections.html)
