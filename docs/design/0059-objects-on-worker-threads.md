# 0059: Objects on worker threads

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Reach objects on worker threads" (2026-12-06) |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-16 |
| **Updated by** | [0077](0077-objects-that-move-to-the-main-thread.md) (objects that move to the main thread), [0062](0062-threads-without-an-event-loop.md) (objects on worker threads), [0119](0119-names-of-other-threads-objects.md) (where a worker object's name is read) |
| **Related** | [0057](0057-a-pipeline-with-worker-threads.md) and [its field test](../field-tests/stream-player.md), [0058](0058-a-call-that-blocks-the-main-thread.md), [0009](0009-signal-watches.md) (signal watches), [0042](0042-a-focused-set-of-tool-changes.md) (objects found through properties) |

## Summary

Sonde sees the objects that hang off the main thread's object tree, and reads them on the
main thread. In an application whose work runs on worker threads, the objects that do the
work are out of its reach, and reading them from the main thread would race with their own
thread.

With this design:
- **An application names its worker objects** with the roots provider it can already
  register (`ObjectTree::addRootsProvider()`), now documented for this.
- **The tree shows each such object with its thread,** and Sonde doesn't read its children
  or properties from the main thread.
- **`object_inspect`, `object_set` and `object_invoke` on such an object run on its
  thread,** through that thread's event loop, and answer from there. A thread with no
  event loop is said to be one.
- **`signal_watch` works on such an object,** recording each emission on the emitting
  thread.
- **Bare object names with dots work as specs,** as `#name` already does.

Threads without an event loop, and a plain `std::thread`, are left for a later design
(0057's question 7).

## Motivation

In the stream-player field test, the gaps agents met most were about objects on worker
threads (questions 1 to 3 of design 0057):
- **The network session:** `signal_watch` on it answered "No object matches". It lives on
  the network thread with no parent on the main thread, so the tree never reaches it.
- **The stages:** their counters (`processed`, `dropped`, queue depth) couldn't be read.
  One run added `qDebug()` logging instead, and the logging changed the timing it was
  looking at.
- **Thread affinity:** two runs read a timer's thread in the code. Nothing in Sonde could
  confirm it in the running application.
- **Dotted names:** `object_inspect s1.video.1.decode` gave "Cannot parse object spec
  segment".

What Sonde does today:
- **Finding:** the tree starts from the application object, the top-level windows and any
  roots providers, and walks `children()`. A parentless object on another thread isn't
  reached unless a provider returns it. No public Qt API lists every object, or the objects
  of a thread.
- **Reading:** tools read objects on the main thread. `signal_watch` and
  `signal_trace_start` refuse or skip objects of other threads, and the walk through
  properties skips them (design 0042). But nothing stops `object_inspect` from reading an
  object of another thread that a provider returned, which would race with that thread.
- **Specs:** a bare name must be a C++ identifier. `#s1.video.1.decode` already works, but
  the error for the bare form doesn't say so.

## Design

### An application names its worker objects

`ObjectTree::addRootsProvider()` is public, and an application may return objects of any
thread from it. extending.md gets a section on applications with worker threads:
- **A provider** returns the objects an agent should see: for a pipeline, its stages and
  sessions. It is called on the main thread each time the tree is walked, so it returns
  what exists now, from the application's own main-thread bookkeeping.
- **Names:** give each object its `objectName` before it moves to its thread, and don't
  change it afterwards. Sonde reads the name and the class from the main thread, to show
  the object and to match specs, as the application itself would.

The stream-player example registers one, for its network sessions and stages.

### The tree shows them, and stops there

`object_tree` shows an object of another thread with its thread, and not its children:

```text
@0x6000038a1200 Player::AudioQueue#s1.audio.3.queue  (thread s1-audio-queue; 1 child not listed)
```

- **Thread names:** the thread's `objectName`, or "an unnamed thread".
- **Specs** match such an object by its class and name, and don't search below it.
- **Ids** of objects of other threads are accepted while the object is a root the provider
  returns.
- **`object_inspect`** shows the thread for any object not on the main thread.

### Reading and writing run on the object's thread

For an object of another thread, `object_inspect`, `object_set` and `object_invoke` post
their work to the object's thread, through its event loop, and answer when it has run:
- **Where the work runs:** properties are read and written, and methods called, on the
  object's own thread, as the application's own code does.
- **If the thread doesn't run an event loop,** or is busy for longer than
  `guiResponseTimeout` (5 s), the call fails and says so: "Player::Decoder#s1.audio.1.decode
  lives on thread s1-audio-decode, which didn't run the request within 5 s: it may have no
  event loop (a QThread whose run() doesn't call exec()), or be busy." A decoder of
  stream-player is such a thread.
- **The tools' descriptions don't change;** the tools.md section on worker threads says
  this.

### Signal watches on other threads

`signal_watch` accepts an object of another thread. Its handler records each emission on
the thread that emits, into the event buffer, which is thread-safe. The arguments are
copied into the event there, while they are still valid. `signal_unwatch` disconnects it
from the main thread, as Qt allows.

`signal_trace_start` still leaves such objects out. A trace connects every signal of every
object below a root, which on a busy worker could cost that thread a lot; that is for a
later design.

### Bare names with dots

A bare spec part that isn't an identifier, such as `s1.video.1.decode`, is taken as an
`objectName`, as if written `#s1.video.1.decode`. Class names never contain dots, so this
is unambiguous. The parse error for any other bad part says to write `#name`.

### Guides and tests

- **Guides:**
  - extending.md: the section on worker threads;
  - tools.md: object specs, and the worker-threads section, which now says what works;
  - features.md: a line;
  - the changelog.
- **Tests,** in `tests/core`:
  - an object on a worker thread with an event loop, returned by a provider, is shown with
    its thread, inspected, set and invoked on its thread (each checked with
    `QThread::currentThread()` inside the property or method);
  - an object on a thread without an event loop fails clearly;
  - a signal emitted on a worker is recorded;
  - a dotted bare name matches.
- **The smoke test** inspects a stream-player stage.

## Implementation notes

From "Reach objects on worker threads" (2026-12-06):

- **No child count in the tree.** The design showed "1 child not listed";
  counting another thread's children from the main thread would race with
  it, so the tree says "its children aren't listed". `object_inspect`,
  which runs on the object's thread, gives the count.
- **The object tools are asynchronous now.** `object_inspect`, `object_set`
  and `object_invoke` finish at once for an object of the main thread, as
  before. For one of another thread, the main thread does what needs the
  object tree (finding it, describing it, converting arguments, which may
  look objects up) and `runOnObjectThread()` posts the rest to the object.
  If the object goes first, the posted work is dropped with it and the
  limit answers. For such an object, `object_invoke` doesn't read a model
  cell argument (`{"row": ...}`), which would read its model from the main
  thread.
- **`object_set` describes a main-thread object after the write,** as
  before, so a text it set shows; an object of another thread is
  described as it was found.
- **An ended watch is disconnected, not deleted.** Another thread may be
  inside the watcher at the moment, and Qt's disconnect doesn't wait for
  it. The watcher goes when the object is destroyed, or with the signals
  source. An unwatch at the very moment the object is destroyed on its own
  thread is not guarded against. A full-repository review ("Fix the
  review's findings", 2026-12-06) extended this to every watch, and to a
  trace's handlers: a worker thread can emit a main-thread object's signal
  too.
- **The state tools keep off such objects** (from the same review):
  `state_snapshot` and `state_diff` list one without its properties, and
  `state_wait` and `state_record` refuse one. So do the walks of
  `action_list` and the bug recorder.
- **The failing test was the refusal itself:** `SignalTest`'s test that
  another thread's object is refused became test_workerobjects.cpp's test
  that its emission is recorded.
- **The stream-player example** hands Sonde its network service, network
  sessions, pipelines and stages from `main()`, and replaces the provider
  with an empty one before deleting what it reads. Its decoders' threads run
  no event loop, but a decoder object itself stays on the main thread, so it
  is read there.
- **Tests:** [test_workerobjects.cpp](../../tests/core/test_workerobjects.cpp),
  with a `WorkerObject` whose property and method note the thread they ran
  on, and the smoke test, which inspects the audio queue on its thread.

## Decisions as proposed

1. **How Sonde finds worker objects:** the application returns them from a roots provider.
   *Alternatives:*
   - Qt's private object hooks (`qtHookData`, as GammaRay uses), which see every object:
     private API that changes between Qt versions, and every internal object of Qt
     besides;
   - a new registration call (`exposeObject()`): a second way to do what providers do.
2. **What the tree shows:** the object and its thread, not its children, which Sonde would
   have to walk on that thread. *Alternative:* walk the children on the object's thread for
   `object_tree`, and in specs (every spec lookup would then wait on worker threads).
3. **Reads and writes on the object's thread,** through its event loop, with a clear
   failure where there is none. *Alternatives:*
   - read from the main thread anyway (a data race, which ThreadSanitizer would report);
   - refuse objects of other threads everywhere, as `signal_watch` does today.
4. **The limit for a worker thread to run the request:** `guiResponseTimeout` (5 s).
   *Alternative:* a new limit of its own.
5. **`signal_watch` on other threads:** yes, recorded on the emitting thread.
   *Alternative:* leave it refused, and leave question 3 (flow) open.
6. **`signal_trace_start`:** unchanged for now. *Alternative:* trace worker objects too.
7. **Bare dotted names** are taken as `objectName`s. *Alternative:* only a better error
   that says to write `#name`.
8. **The stream-player example** registers a provider for its sessions and stages, so that
   a later field test can measure what changed. *Alternative:* leave the example as it is,
   to keep it showing the problem.
9. **The release:** 1.9.0, with 0058.

## Decisions

All nine settled as recommended (2026-12-06).

1. **How Sonde finds worker objects:** the application returns them from a roots provider.
2. **What the tree shows:** the object and its thread, not its children.
3. **Reads and writes on the object's thread,** through its event loop, with a clear
   failure where there is none.
4. **The limit:** `guiResponseTimeout` (5 s).
5. **`signal_watch` on other threads:** yes, recorded on the emitting thread.
6. **`signal_trace_start`:** unchanged for now.
7. **Bare dotted names** are taken as `objectName`s.
8. **The stream-player example** registers a provider for its sessions and stages.
9. **The release:** 1.9.0, with 0058.

## Alternatives considered

- **Snapshots of worker state pushed to the main thread** (the application copies what
  matters into main-thread properties, as stream-player's `SessionHandle` does). Works
  today and stays the advice for threads without an event loop, but each value must be
  foreseen by the application's author.
- **Reading through atomics only.** Sonde can't know which properties are safe to read
  from another thread.

## References

- [The stream-player field test](../field-tests/stream-player.md): "Shape, state and flow:
  the pipeline is out of reach".
- Qt's documentation of `QObject` and threads: an object's methods and properties belong to
  its thread; connecting and emitting from different threads are safe.
