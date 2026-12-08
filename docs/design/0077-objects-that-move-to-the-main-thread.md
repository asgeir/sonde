# 0077: Objects that move to the main thread

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Order lookups after a move to the main thread" (2026-12-08) |
| **Created** | 2026-12-08 |
| **Updated** | 2026-12-08 |
| **Updates** | [0059](0059-objects-on-worker-threads.md) (objects on worker threads) |
| **Related** | [0060](0060-every-tool-on-worker-threads.md) (every tool on worker threads), [0029](0029-randomised-tests.md) (the chaos test) |

## Summary

A roots provider may return an object that another thread has just moved to the main
thread. Sonde then sees the object as the main thread's own and reads it, with nothing
ordering the read after the move: a data race, which ThreadSanitizer found in the chaos
test. Sonde now orders itself after any finished move of each provider object before it
uses it, by taking the post-event mutex that `moveToThread()` holds while it moves.

## Motivation

The TSan workflow's chaos test reported a data race (run 48133631748, seed
278524287845251, threaded, report tsan.242): the main thread in `ObjectTree::find()`
reading a worker's `objectName()`, against the worker's thread moving that worker with
`moveToThread()`.

What happens, in Qt 6.8's source (`qobject.cpp`, `qcoreapplication.cpp`, `qproperty_p.h`):
- **Reading an object of another thread is not the problem.** `QObject::objectName()`
  compares the calling thread with the object's, and from another thread returns
  `valueBypassingBindings()`. As long as the application doesn't rename the object (0059's
  rule), that read is safe. A test that moves an object between two worker threads while
  the main thread looks it up gets no report, on master and since.
- **Reading an object that has just come to the main thread is.** The chaos test moves
  workers to any thread, the main one included. `moveToThread()` writes the object's
  binding status and then publishes its new thread data with a release store. But
  `QObject::thread()` and `objectName()` load the thread data *relaxed*. The main thread
  sees "mine", takes the path for its own objects, and reads the binding status that the
  move wrote, with nothing ordering the two.
- **It isn't only names:** every read of such an object from the main thread (properties,
  children, `visible`) is unordered with the move, and with everything the other thread
  did to the object before it.

In an application, the provider usually returns what the main thread's own bookkeeping
holds, updated when a queued signal arrives, and that signal orders it. But nothing makes a
provider wait, and Sonde can't tell.

## The MCP specification

Nothing in MCP bears on this: it is about how Sonde reads the application's state, not about
the protocol. Checked: the 2026-07-28 revision and the survey in
`docs/research/mcp-seps-2026-12.md`; no SEP touches server-side introspection. Verdict: not
applicable.

## Design

1. **Sonde orders itself after the move of each provider object it sees as the main
   thread's,** in `ObjectTree::roots()`, before it uses it. Only an object without a parent
   can move, so only a root can come from another thread. An object of another thread is
   left alone: `objectName()` reads it safely, and the other reads aren't made from here
   (0059).
2. **How:** `QCoreApplication::removePostedEvents(object, type)`, with an event type Sonde
   registers and never posts. Through `QCoreApplicationPrivate::lockThreadPostEventList()`
   it loads the object's thread data with acquire, which pairs with `moveToThread()`'s
   release store, then locks that thread's post-event mutex and checks again. It returns at
   once when the object has nothing posted; otherwise it looks through the list and removes
   nothing. It doesn't warn or assert for an object of another thread: the only assertion
   is for an event type of 0, in a debug build of Qt.
3. **The cost:** one lock of the main thread's own post-event mutex per provider object on
   the main thread, each time the tree is walked.
4. **Not for objects of other threads:** there, `removePostedEvents()` reads that thread's
   post-event list under its mutex, but Qt 6.8's `sendPostedEvents()` increments the list's
   `recursion` before it takes the mutex. ThreadSanitizer reported that race (Qt's, for a
   function documented as thread-safe) when the first version synchronised every provider
   object, in the stream-player example.

### What it depends on

That `moveToThread()` holds the post-event mutexes of both threads while it moves the
object (`QOrderedMutexLocker` around `setThreadData_helper()` in Qt 6.8's `qobject.cpp`), and
that `lockThreadPostEventList()` loads the thread data with acquire. That is how Qt is
written, not something its documentation promises. If a later Qt changed it, the TSan test
below would fail again.

### What it doesn't cover

A move to the main thread that finishes *after* `roots()` and before Sonde reads the object,
within one lookup, is still unordered: Qt's own check is a relaxed load. The window is the
length of one walk of the tree, against a move that the application started at that very
moment. Closing it would mean a lock at every place Sonde decides whose an object is.

## Alternatives considered

- **Read each name on the object's own thread, once, and keep it** (this document's first
  draft, accepted and then withdrawn): built on the belief that reading a name from another
  thread races. Qt 6.8 already makes that read safe, and the cache doesn't help where the
  race is, since an object that has come to the main thread is read directly. It also made
  the first lookup of every worker object fail with "(name not read yet)".
- **Make it the application's problem:** "don't let a provider return an object while
  another thread moves it to the main thread", and change the chaos test to match. Simpler,
  but Sonde would still race in any application that does it, and nothing would say so.
- **Suppress the report** in `tests/tsan/tsan.supp`: unlike the Qt bugs that file
  suppresses, this is Sonde reading an object without ordering, and the suppression would
  hide real races in applications.
- **Qt's private API** (`QObjectPrivate`, to load the thread data with acquire): Sonde would
  build against Qt's private headers, whose layout changes between minor versions.

## Testing

`WorkerObjectsTest.AnObjectMovedToTheMainThreadIsReadAfterTheMove`: the worker thread moves
the object to the main thread and then sets an atomic flag with relaxed ordering, which gives
ThreadSanitizer no ordering; the main thread spins on the flag, then finds the object by name
and inspects it. Built with TSan, it fails on every run without the fix (the same report as
tsan.242) and passes with it, in both threading modes. Built without TSan, it only checks the
answers. The TSan workflow runs the unit tests, so it would catch a change in Qt.

A behavioural test was tried first, holding a worker inside a binding's evaluation while the
main thread read the name, to show the name registered as a dependency of that binding. It
passed before any fix: Qt's `QBindingStorage::registerDependency_helper()` compares thread
ids, so a read from another thread never registers.

## Decisions

All settled on 2026-12-08:
1. **Take the main thread's post-event mutex,** through `removePostedEvents()` with an event
   type Sonde never posts, before using a provider object (recommended; the alternatives
   above rejected).
2. **Drop the name cache** of the first draft.
3. **Fix the chaos test's teardown in the same change:** it deleted running worker timers
   from the main thread after their threads had ended, which printed "QObject::killTimer:
   Timers cannot be stopped from another thread" (the test's doing, not Sonde's). Each
   worker on a thread with an event loop is now deleted on that thread before it quits.

## Implementation notes

"Order lookups after a move to the main thread" (2026-12-08):
- **`syncWithMoveHere()`** in `objecttree.cpp`, called by `roots()` for each provider object.
  `roots()` starts every walk of the tree, and the recorder's and the action tools' walks
  too, so all of them are ordered.
- **Verified with TSan** in the local image (arm64): without the call, the new test gives
  tsan.242's report, from `matches()` through `objectName()` to `qproperty_p.h:563`; with
  it, none. The chaos seed of the report didn't reproduce the race locally, before or
  after: it depends on timing, and CI runs x64.
- **First synchronised every provider object,** whatever its thread. The full TSan run then
  reported Qt's race on `postEventList.recursion` (decision 4 above) in the stream-player
  smoke test, whose stages live on worker threads. Only objects on the main thread are
  synchronised now.

## References

- `src/core/objecttree.cpp`: `syncWithMoveHere()`, `roots()`.
- `tests/core/test_workerobjects.cpp`, `tests/chaos/main.cpp` (`World::moveWorker()`,
  `World::~World()`).
- Qt 6.8: `QObject::moveToThread()`, `QObjectPrivate::setThreadData_helper()`,
  `QObject::objectName()` (`qobject.cpp`);
  `QCoreApplicationPrivate::lockThreadPostEventList()`,
  `QCoreApplication::removePostedEvents()` (`qcoreapplication.cpp`).
