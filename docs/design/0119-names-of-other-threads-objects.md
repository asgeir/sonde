# 0119: Names of other threads' objects

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Read other threads' objects' names on their own threads (0119)" (2026-12-16) |
| **Created** | 2026-12-16 |
| **Updated** | 2026-12-16 |
| **Updates** | [0059](0059-objects-on-worker-threads.md) (where the name of a worker object is read) |
| **Related** | [0062](0062-threads-without-an-event-loop.md) (thread ports), [0077](0077-objects-that-move-to-the-main-thread.md) (objects that move to the main thread), [0103](0103-slots-in-signal-traces.md) (Qt layouts Sonde mirrors) |

## Summary

Sonde reads the `objectName` of a worker thread's object from the main thread, to show it in
the tree and to match specs (0059). Qt 6 doesn't allow that: `objectName` is a bindable
property, and "a bindable property must not be read or modified by any thread other than
the one it was created in". ThreadSanitizer found the race in the chaos test of 1.17.0's
review, and 1.17.0 shipped it as a known issue.

With this design, Sonde keeps a copy of each such object's name. The object's own thread
reads it, and `objectNameChanged` keeps it current. The main thread reads only the copy.
A tool call that meets an object whose copy is still on its way waits for it, briefly,
before it runs. An object on a thread that runs no event loop and pumps no port shows
its class, and says why its name is missing.

## Motivation

### What goes wrong

`QObject::objectName()` is `d->extraData ? d->extraData->objectName : QString()`, and
`objectName` is a `QObjectCompatProperty`, whose getter does this before it returns the
value (Qt 6.8 to 6.12, `qproperty_p.h`):

```cpp
const QBindingStorage *storage = qGetBindingStorage(owner());
if (storage->bindingStatus && storage->bindingStatus->currentlyEvaluatingBinding
    && !inBindingWrapper(storage))
    storage->registerDependency_helper(this);
```

From another thread that reads, without any ordering:
- **`extraData`,** which the object's thread creates the first time the object needs it,
  such as when it starts a timer, takes a dynamic property or gets an event filter. An
  unnamed object can get it at any time.
- **`bindingStatus`,** which `moveToThread()` rewrites. That's the race TSan reported:
  `matches()` (objecttree.cpp:516) against `QObjectPrivate::setThreadData_helper()`,
  while the chaos test moved a worker timer between two worker threads.
- **The owning thread's `currentlyEvaluatingBinding`.** If that thread is evaluating a
  property binding at that moment, the main thread registers the name as a dependency of
  that thread's binding: it changes another thread's binding from the main thread. That
  corrupts memory, and needs no move at all.

0059's rule for applications, "give each object its `objectName` before it moves to its
thread, and don't change it afterwards", covers only the name's value. It doesn't cover
any of these.

### Where Sonde reads such a name

Only roots come from other threads: Sonde doesn't walk below an object of another thread
(0059), and every root of another thread comes from a roots provider. The main thread reads
their names in:
- `matches()`, for every spec part with a name (`#name`, a bare name, `Class#name`);
- `describeBrief()` and `describe()`, for the tree's lines, find results and errors;
- `ownSpecs()`, for the specs Sonde suggests for an object.

Elsewhere, names are read on the object's own thread (`briefOnAnyThread()`, and
`object_inspect` through `runOnObjectThread()`), or on the emitting thread of a signal
trace (`describeAnywhere()`), which may describe an object of a third thread.

### Goals

- No read of another thread's object's name, or of any other state it guards, from a
  thread that doesn't own the object.
- Specs and the tree work as now for objects on threads with an event loop or a port.
- No change to the public API, and nothing an application must add.

### Non-goals

- Other properties of other threads' objects: 0059 already reads them on their own thread.
- `QObject::thread()`, which loads the thread data atomically; 0077 orders it where it
  matters.
- The class name, from `metaObject()`, which is fixed for the object's life.

## Prior art

### The MCP specification

Not applicable: this is how Sonde reads its own application's objects, below the protocol.
No tool, argument or result changes shape.

### Other prior art

- **Qt's documentation of bindable properties**
  ([bindableproperties.qdoc](https://github.com/qt/qtbase/blob/dev/src/corelib/doc/src/objectmodel/bindableproperties.qdoc),
  "Bindable Properties and Multithreading"): a bindable property must not be read by
  another thread, and an object with a property used in a binding must not be moved.
  *Used:* the rule this design follows. `objectName` is such a property.
- **Qt's thread affinity of QObject** ([Threads and QObjects](https://doc.qt.io/qt-6/threads-qobject.html)):
  QObject is reentrant, not thread-safe, and an object is used from its own thread, or
  through queued connections and posted events. *Used:* the copy is read on the object's
  thread, and handed over by a queued signal.
- **GammaRay** ([`ObjectDataProvider::name()`](https://github.com/KDAB/GammaRay/blob/master/core/objectdataprovider.cpp)):
  calls `obj->objectName()` from its own thread for every object it lists, whatever the
  object's thread. *Not suitable:* the same race.
- **Sonde's mirrored Qt layouts** (0103's `QSignalSpyCallbackSet` and `QMetaCallEvent`):
  read Qt's private data without its private headers, checked at startup. *Considered* for
  D1's option B: `extraData` is `QObjectPrivate`'s first member in Qt 6.8 and 6.12, and the
  name follows four lists in `ExtraData`.
- **Sonde's own `runOnObjectThread()`** (0059) **and thread ports** (0062): run work on an
  object's thread, through its event loop or its port. *Used:* to read the first copy.

## Decisions

### D1. Where the main thread gets the name from

- **A (recommended): a copy, read on the object's own thread.** The first time a roots
  provider returns an object of another thread, Sonde connects its `objectNameChanged` to
  a Sonde object on the main thread (queued), then posts a read of the name to the
  object's thread, through its event loop or its port. Both come back as queued calls
  carrying the name by value, in order, so the last one is the current name. It follows
  Qt's rule exactly, needs nothing from the application, and survives moves: posted
  events and connections go with the object. It costs a round trip the first time Sonde
  sees each object, which D2 is about, and nothing for threads that can't answer, which D3
  is about.
- B: read Qt's private data, bypassing the binding check. Mirror `QObjectPrivate::extraData`
  and `ExtraData::objectName`, check the layout at startup against a named object, and read
  the stored `QString` with no binding check. That removes the binding corruption and the
  race TSan saw, and keeps everything synchronous. But it still reads `extraData` and the
  string from another thread with nothing ordering it, against Qt's rule, and an unnamed
  object's `extraData` can appear at any time: on a weakly ordered CPU (Apple silicon) the
  main thread can see the pointer before the `ExtraData` it points to is built, and crash.
  It also adds a Qt layout to the ones Sonde must follow across versions.
- C: the application names them. Roots providers would return names with their objects, from
  the application's own main-thread bookkeeping. It's clean, but it's a new public API, and
  until an application adopts it, its worker objects lose their names.
- D: keep reading on the main thread, and widen 0059's rule: no bindings on worker threads,
  no moves between worker threads of objects Sonde can see. It costs nothing, but it asks
  applications to avoid ordinary Qt, and still reads `extraData` unordered.

*Decided (2026-12-16):* A, as recommended.

### D2. A tool call that meets a copy still on its way

The first walk after a new object of another thread appears, such as the first call after
the application starts, sends the read and can't have the answer yet.

- **A (recommended): the call waits, briefly, before it runs.** Before a tool call runs,
  Sonde calls the roots providers. If any object of another thread is new, Sonde posts its
  reads, and starts the call when every one has answered, or after a limit:
  `guiResponseTimeout` (5 s) for the first wait on that object, then no wait for it again
  until it answers. Calls stay correct from the first one, with nothing for agents to
  retry, and the cost falls only on calls that meet a new object: usually a few
  milliseconds.
- B: answer without it. The object shows its class and "name not read yet", and a spec
  with its name doesn't match it until the copy arrives. Simple, but the first
  `object_inspect s1.video.1.decode` after a start fails, and agents and tests must retry.
- C: wait inside the lookup, with a nested event loop. That's narrower, but nested loops
  re-enter the application, which Sonde avoids.

*Decided (2026-12-16):* A, as recommended.

### D3. An object whose thread can't answer

A thread that runs no event loop and pumps no port never runs the read. Today its objects'
names are matched; stream-player's decoders pump a port, so only such threads lose them.

- **A (recommended): its class only, saying why.** The tree shows
  `@0x… QTimer  (thread chaos-busy, which runs no event loop or port: name unknown)`, a spec
  by name doesn't match it, and a lookup that finds nothing says that such objects
  exist and how to reach them: run an event loop, or pump a port (0062). It's honest,
  and the same rule as everything else Sonde does on such threads.
- B: read the name on the main thread for these only, as now. It keeps their names, and
  keeps the race for them.
- C: D1's option C, the application names them, for these only. It's a new API for a rare
  case.

*Decided (2026-12-16):* A, as recommended.

### D4. Who may read the copy

`describeAnywhere()` runs on the emitting thread of a signal trace, and may describe an
object of a third thread.

- **A (recommended): any thread, under a mutex.** The copies live in a hash guarded by a
  `QMutex`, keyed by the object, removed on `destroyed`. A trace's description of an
  object of another thread uses the copy, and so does everything on the main thread.
- B: the main thread only. `describeAnywhere()` would give the id and class of an object of
  another thread, without its name: shorter traces, for no saving worth having.

*Decided (2026-12-16):* A, as recommended.

## Design

### The copies

`src/core/objectnames.cpp` (private), `Detail::ObjectNames`:
- **`watch(QObject *o)`,** on the main thread, for an object of another thread that a roots
  provider returned: once per object, connects `objectNameChanged` to a context object on
  the main thread with `Qt::QueuedConnection`, connects `destroyed` to remove the copy, and
  posts the first read with the same path as `runOnObjectThread()`: the object's thread's
  port if it has one, else a queued call on the object. The read runs `o->objectName()`
  on that thread, and posts the result back. Connecting first, then reading, means the last
  name to arrive is the current one.
- **`name(const QObject *o)`,** on any thread: the copy, or nothing if none has arrived.
- **`state(const QObject *o)`:** known, on its way (since when), or unanswerable (no event
  loop and no port, or no answer within the limit).

Unanswerable is decided without waiting when Sonde can tell (a thread without an event loop
and without a port: `QThread::eventDispatcher()` is null on a thread that never ran one, and
Sonde knows its ports), and otherwise by the D2 limit. A late answer still lands.

### Reading names

A helper replaces the direct calls, `nameOf(const QObject *o)`: `o->objectName()` when `o`
is the current thread's, else the copy. `matches()`, `describeBrief()`, `describe()`,
`ownSpecs()` and `describeAnywhere()` use it. A check in `tools/check.py`'s clang-tidy run,
or a grep in `check.py`, keeps `objectName()` out of the files that read other threads'
objects, except through the helper.

### Before a call

`ServerPrivate::startToolCall()` calls the roots providers, as the tree would, and `watch()`es
each new object of another thread. If any read is on its way and inside its first wait, the
call starts when the last one answers or the limit passes. Resource reads do the same.

### What the agent sees

- Unchanged for objects on a thread with an event loop or a port.
- On a thread with neither: the class, and "name unknown", with the reason, in the tree; a
  failed lookup adds a line naming such objects' threads and what would reach them.
- tools.md's section on worker threads, and extending.md's, say this. 0059's rule for
  applications stays: give an object its name before Sonde can see it.

### Tests

- **Unit:** a worker on an event-loop thread, named, then renamed on its thread: the tree
  and specs follow, with no read of the name from the main thread (a test object whose
  `objectName` binding asserts its thread); a first call after the object appears matches
  it by name; an object on a thread with neither loop nor port says why it has no name.
- **TSan:** the chaos test as it is, whose moves found the race; a test that evaluates a
  `QProperty` binding on a worker in a loop while the main thread walks the tree.

## Alternatives considered

- **Reading names on demand, through the object's thread, for each lookup:** every spec
  match would post to every worker thread and wait, making each call as slow as the
  slowest thread. The copy pays that once per object.

## Implementation notes

"Read other threads' objects' names on their own threads (0119)" (2026-12-16):

- **The wait is half the start limit,** not `guiResponseTimeout` itself: with a server
  thread (`SONDE_THREADED=1`), a call not started within `guiResponseTimeout` is answered
  "not responding", and a name that took that long would have made the call itself time
  out. With no limit set, the wait is 2.5 s.
- **What can't answer is found out by the wait's limit,** once, for every kind of
  thread, and the tree then says "didn't run Sonde's request for its name". The first
  version gave up at once on a thread with no event dispatcher, meaning a `std::thread`;
  but a `QThread` makes its dispatcher on its own thread just after `start()` returns, so
  an object moved to a thread just started was given up on, and stayed nameless. CI's
  slower runners showed it, in `GuiTest.QmlEvalRefusesAnObjectOfAnotherThread` and the
  moving-object test. Now only a finished thread, or none, is given up on at once; a
  read posted early waits in the thread's queue. A `std::thread` costs one wait.
- **The copies are written on the object's thread under the mutex,** by direct
  connections to `objectNameChanged` and `destroyed`, rather than queued to the main
  thread as the design had it. A queued `destroyed` would arrive after the address could
  be reused by a new object; a direct one runs before the object's memory goes. The
  waiters are still run on the GUI thread.
- **`object_set` refused a worker object's `objectName` at first.** Its reason, the main
  thread's read, was gone, and the copy would follow a rename, but lifting the refusal
  was a change of behaviour left for the maintainer (open question 2). It was lifted in
  "Let object_set rename worker objects (0119)" (2026-12-16): the write runs on the
  object's thread like any other, and `objectNameChanged` updates the copy there before
  the call answers.
- **Tests:** `WorkerObjects.ABindingOnTheWorkerIsLeftAlone` (a worker evaluating property
  bindings from a timer while specs match it) and
  `WorkerObjects.AnObjectMovingBetweenWorkersKeepsItsName` (an object moving between two
  worker threads while a spec finds it by name, as in the chaos test) are clean under
  ThreadSanitizer. With the old read, their first version, which made the server after
  the threads had started, gave 8 reports whose frame in Sonde's tree was the test's
  `moveToThread()`, and none with the copies; their files weren't kept, so the other side
  is unconfirmed. The final versions don't report with the old read: something on their
  path orders the main thread's read after the worker's writes, so they check the
  behaviour, not the race. The race itself is the chaos test's report from 1.17.0's
  review, which needed a random seed to meet it; the fix is that no name of another
  thread's object is read from the main thread at all. Also
  `WorkerObjectsTest.ARenameOnItsThreadIsFollowed`, and the test of a thread without an
  event loop, which now finds its object by class and checks the tree's and the failed
  lookup's words.
- **Found on the way:** installing Sonde after a busy worker thread has started races in
  Qt's callback table (`QInternal::registerCallback()`), as the first versions of these
  tests showed. It's older than this design, and in the rough edges.

"Fix what the 1.18.0 review found in the names' copies (0119)" (2026-12-17), from the
release review:

- **A call made while another waited for a name ran without it.** Each copy was waited
  for once, so two calls sent together, as an agent's parallel calls are, didn't wait
  alike: the second found the object nameless. A call now waits for every copy still
  coming, those another call waits for too; the first call's limit gives up on them, so
  the second waits no longer than it. `WorkerObjects.ACallMadeWhileAnotherWaitsForANameWaitsWithIt`.
- **The wait could make a call time out after all.** The first note above was half the
  start limit, counted from when the main thread starts the call; the limit counts from
  when it was posted. A main thread late to a call by more than half the limit, and a
  thread that never answered, then had the call answered "not responding", blaming the
  main thread. The wait is now half of what is left.
  `WorkerObjects.WaitingForANameLeavesTheCallTimeToStart`.
- **An object destroyed before its `destroyed` was connected left its entry,** and the
  next object at its address inherited its name, unasked. Each entry, and each waiter's
  list, now keeps a `QPointer` to its object, and an entry whose object is gone counts
  as none. `WorkerObjects.AnObjectAtAGoneObjectsAddressIsAskedItsOwnName` takes the
  connection away and makes the next object in the same place.

## Open questions

1. Whether calling the roots providers before every tool call costs enough to matter in a
   large application. It's what the first walk does anyway; if it shows, the providers can
   be called once per event-loop turn.
2. ~~Whether `object_set` may rename a worker object, now that Sonde reads the name on its
   thread.~~ *Answered (2026-12-16):* yes; see the implementation notes.

## References

- `src/core/objecttree.cpp`: `matches()`, `describeBrief()`, `describe()`, `ownSpecs()`,
  `syncWithMoveHere()`.
- `src/core/introspectiontools.cpp`: `runOnObjectThread()`, `briefOnAnyThread()`.
- `src/core/signaltrace.cpp`: `describeAnywhere()`.
- `src/core/dispatch.cpp`: `startToolCall()`.
- `tests/chaos/main.cpp`: `moveWorker()`.
- The changelog's 1.17.0 known issues, and the roadmap's "Next".

"Fix the rest of what the 1.18.0 review found" (2026-12-17), from the release review:

- **A thread's name was still read from the main thread.** `threadOf()` and the list of
  threads that didn't answer read the `QThread` object's name, assuming it belongs to the
  main thread. One made by a worker belongs to that worker. Both now read it through
  `threadName()`: directly when the `QThread` object is this thread's, else from a copy,
  which `roots()` asks for beside the object's. `WorkerObjects.AThreadMadeByAWorkerIsNamedFromItsCopy`
  renames such a thread on its owner while the main thread reads it.
- **A main-thread object described from a worker had lost its name.** `describeAnywhere()`
  used `nameOf()`, which had copies only of other threads' objects, so a slot delivery on
  a worker to a main-thread receiver was unnamed where 1.17.0 named it (racily). A worker
  that finds no copy of a main-thread object now asks the main thread to keep one,
  updated by `objectNameChanged` there: the first delivery is unnamed, later ones are
  named. Copying every receiver at the start of a trace was the alternative, rejected for
  its cost and for missing receivers connected later.
  `SlotsTest.AMainThreadReceiverCalledOnAWorkerIsNamedFromItsCopy`.
