# 0060: Every tool against worker threads, and chaos with them

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Call every tool against worker threads, and run chaos with them under TSan" (2026-12-06) |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-06 |
| **Updates** | [0029](0029-randomised-tests.md) (the chaos test), [0032](0032-threadsanitizer-in-ci.md) (ThreadSanitizer in CI) |
| **Related** | [0057](0057-a-pipeline-with-worker-threads.md) (stream-player), [0059](0059-objects-on-worker-threads.md) (objects on worker threads) |

## Summary

Two additions to Sonde's own tests, so that a tool that reads an object of another thread
from the main thread, or a watch freed while a worker emits into it, is found by CI and not
by a review:
- **A tool sweep:** the smoke test calls every tool, with ordinary arguments, against the
  stream-player example: on the whole application, on a worker object and on a main-thread
  object. The ThreadSanitizer workflow already runs the smoke test, so a race shows there;
  every other CI run checks that each call is answered.
- **Worker threads in the chaos test:** its application gains objects on worker threads,
  some threads with an event loop and one without, handed to Sonde by a roots provider, and
  workers that emit a main-thread object's signals. The chaos test also runs under
  ThreadSanitizer against the instrumented Qt that 0032 built, in the TSan workflow.

## Motivation

The review of the whole repository on 2026-12-06 ("Fix the review's findings") found:
- **`state_snapshot` and `state_diff` read worker objects from the main thread,** and so did
  `state_wait`, `state_record`, `action_list` and the bug recorder. 0059 made such objects
  reachable, and guarded the three tools it changed, but not the others. A plain
  `state_snapshot` against stream-player was enough to race.
- **A signal watch could be freed while a worker emitted into it.**

Neither was found by the tests:
- **The smoke test drives stream-player** through `object_inspect`, `object_set` and
  `object_invoke`, the tools 0059 changed, and nothing else. The TSan job runs it, so a
  `state_snapshot` there would have reported the race at once.
- **The chaos test calls every tool at random,** but against an application whose objects
  all live on the main thread. Its ThreadSanitizer variant runs by hand only, against
  Debian's Qt, which isn't built with it and reports races inside Qt's own threads.

The next tool, or the next change to an old one, can make the same mistake. 0059's rule,
"Sonde doesn't read another thread's object from the main thread", needs a test that every
tool is held to.

**Goals:**
- Every tool is called at least once against an application with worker objects, under
  ThreadSanitizer, on every push. A new tool can't be left out.
- The chaos test's random orderings include worker threads: objects created and destroyed
  on them, watched, inspected and found while their thread changes them, and threads
  without an event loop.
- A race is reported with what led to it: the tool and its arguments for the sweep, the
  seed and the steps for the chaos test.

**Non-goals:**
- Checking each tool's output against worker objects. The sweep checks that every call is
  answered, and leaves the race to ThreadSanitizer. What a tool should answer is for its
  own tests.
- Threads without Qt (`std::thread`), which Sonde doesn't reach yet (0057's question 7).
  Stream-player's audio device runs on one; the sweep runs beside it, which is a test of
  its own kind.

## Design

### The tool sweep

A new part of the smoke test, `tests/smoke/sweep.py`, run after the stream-player part with
the same running example, in both threading modes as the rest of the smoke test is:
- **The calls:** a table in `sweep.py`, one entry per tool, giving ordinary arguments, the
  kind an agent sends. For a tool that takes an object or a root, the entry is called three
  times:
  - with no object or root, where the tool allows it (the whole application);
  - on a worker object: `s1.audio.3.queue`, on its own thread with an event loop;
  - on a main-thread object: the player's window.

  Other arguments come from the entry, such as a property name (`queued` on the worker
  object, `width` on the window) or a signal to watch. A watch or trace that the sweep
  starts, it also ends.
- **Every tool:** the sweep reads `tools/list` and fails if a tool has no entry, so a new
  tool must be added to it. An entry may name a tool that must run before it (`ui_close`
  after `ui_open`), or say why the tool is left out. The sweep runs last, so what it
  changes doesn't reach the rest of the smoke test.
- **What passes:** every call is answered within the server's limits, as a result or as a
  tool error. A refusal is an answer: `state_wait` on a worker object refusing, say. The
  process is still running at the end, and its log has no `QObject: Cannot ... from
  another thread` warnings. Under ThreadSanitizer, the job fails on any report, as it does
  now.
- **Its cost:** about 120 calls, a few seconds a mode.

### Worker threads in the chaos test

The chaos test's `World` gains worker threads, and its mutator changes them:
- **Threads:** two `QThread`s running an event loop, and one whose `run()` doesn't (as a
  decoder's might), each named.
- **Objects:** a small `ChaosWorker` class, with properties of plain types, a slot, an
  invokable and a signal, and properties that read and write members the thread also
  changes from its own timer. A roots provider returns the live ones, from the main
  thread's list of them, as stream-player does.
- **Changes the mutator makes:**
  - create a worker object, on a thread or moved there;
  - delete one, on its own thread (`deleteLater()` from there);
  - change its properties and emit its signal, from its thread's timer;
  - move a main-thread object to a worker thread, and back;
  - emit a main-thread object's signal from a `QThreadPool` task;
  - stop a thread's event loop for a while, and start it again.
- **Arguments:** object specs are drawn from the worker objects too, by name and by id, so
  the tools meet them as often as they meet widgets.
- **Invariants:** 0029's, which already cover what matters: every call is answered, within
  the limits, nothing is left behind. Plus one: a call on an object of a thread without an
  event loop is answered within `guiResponseTimeout`.

### The chaos test under ThreadSanitizer

The TSan workflow (0032) has an image with an instrumented Qt. The chaos test runs in it, as
it runs in its own image now: the same `tests/chaos/run.py --variant thread`, built on that
image, in a disposable container.
- **In the TSan workflow:** 3 fixed and 3 random seeds of 300 steps, in both threading
  modes, after the unit and smoke tests.
- **By hand, longer:** `chaos.yml`'s `thread` variant uses the same image, with its seeds
  and steps inputs.
- **Debian's Qt** goes out of the `thread` variant: its reports were about Qt's own threads.

### ThreadSanitizer on every push

The TSan workflow runs weekly, and by hand. It takes about 7 minutes, on a Linux runner,
which isn't the scarce kind. Every branch that changed threads lately had it dispatched by
hand. Running it on every push also checks a change that doesn't look like a threading
change, such as a new tool that walks the object tree. It runs on every push, as CI does,
and weekly as now; the sweep and the chaos runs above add a few minutes.

## Alternatives considered

- **Generate the sweep's arguments from each tool's schema,** as the chaos test does. Fewer
  lines, but random arguments are mostly refused at once, and a race needs the ordinary call
  that does the work. The chaos test covers the random ones.
- **A C++ test instead of the smoke test.** It would run in ctest, but against a made-up
  application, not one whose threads are real, and the smoke test already runs under TSan,
  in both modes, against the built example.
- **Only the sweep, no chaos change.** It finds a tool that reads across threads, but not an
  ordering, such as the watch freed during an emission: those need many interleavings.
- **The chaos test under TSan by hand, as now.** It runs only when someone remembers to, and
  against a Qt whose own races hide Sonde's.
- **ThreadSanitizer only weekly and by hand, as now.** It depends on remembering, for a
  check that costs 7 minutes of a plentiful runner.

## Implementation notes

From "Call every tool against worker threads, and run chaos with them under TSan"
(2026-12-06):

- **The sweep found three tools at once,** before ThreadSanitizer ran: `qml_binding` listed
  a worker object's properties and their bindings, `ui_open` bound one into a QML window,
  and the model tools would read a model of another thread. All three now refuse such an
  object. The answers to the worker-object calls showed it: every other tool refused, or
  only looked at the object's class.
- **Ending a watch or trace touches nothing of the object.** The chaos test deletes worker
  objects on their own threads while calls run, which made the race 0059 left open (an
  unwatch while the object is destroyed) reachable. Watchers and trace handlers now keep
  their connections' handles, and `QObject::disconnect(QMetaObject::Connection)`, which Qt
  makes safe against the sender's destruction, ends them. A retired one is deleted by the
  `destroyed` handler made while the object was alive. Connecting `destroyed` to the
  watcher's own `deleteLater()` was tried first: its deferred delete could run before the
  watch's handler, which then found nothing to end.
- **The chaos test's worker objects are `QTimer`s,** since the test has no moc: properties,
  slots and a signal, and a dynamic `ticks` property their timer writes on their own
  thread. The main-thread objects a worker emits from are `QAction`s, whose `triggered()`
  a pool task invokes. Its server's `guiResponseTimeout` is 1 s, so calls on the thread
  without an event loop fail quickly; the client's 20 s limit checks they are answered.
- **The chaos test under TSan** runs the build the TSan container made, mounted read-only
  at its own paths in a second container of the image, locked down as
  `tests/chaos/run.py` locks its own. `tests/chaos/tsan.supp` and the chaos image's
  `thread` variant are gone; the Chaos workflow's `thread` variant runs
  `tests/tsan/run.py` with its seeds and steps.
- **A push to a branch** uses the branch's own Qt image only if it has one
  (`docker manifest inspect`), else master's.
- **Tests:** [tests/smoke/sweep.py](../../tests/smoke/sweep.py), run from the
  stream-player part of the smoke test, with the player's output in a log it checks and
  its template library in a temporary folder;
  [tests/chaos/main.cpp](../../tests/chaos/main.cpp)'s worker threads. Both chaos
  variants passed 12 runs each locally (3 fixed and 3 random seeds, both modes).

## Decisions as proposed

1. **The sweep lives in the smoke test,** against stream-player, in both threading modes.
   *Alternative:* a C++ test against a made-up application.
2. **Hand-written ordinary arguments,** one entry per tool, and a failure when a tool has
   none. *Alternative:* arguments generated from the schema.
3. **Three targets for an object tool:** the whole application, a worker object, a
   main-thread object. *Alternative:* the worker object only.
4. **A pass is an answer within the limits,** a refusal included; TSan finds the races.
   *Alternative:* also check each tool's answer about a worker object.
5. **Worker threads in the chaos test,** with the changes listed, a thread without an
   event loop among them. *Alternative:* a separate random test for threads.
6. **The chaos test under ThreadSanitizer against the instrumented Qt,** in the TSan
   workflow, with longer runs by hand; Debian's Qt dropped from that variant.
   *Alternative:* keep it by hand, against Debian's Qt.
7. **The TSan workflow runs on every push,** as well as weekly. *Alternative:* weekly and by
   hand, as now.

## Decisions

All seven settled as recommended (2026-12-06).

1. **The sweep lives in the smoke test,** against stream-player, in both threading modes.
2. **Hand-written ordinary arguments,** one entry per tool, and a failure when a tool has
   none.
3. **Three targets for an object tool:** the whole application, a worker object, a
   main-thread object.
4. **A pass is an answer within the limits,** a refusal included; TSan finds the races.
5. **Worker threads in the chaos test,** with the changes listed, a thread without an
   event loop among them.
6. **The chaos test under ThreadSanitizer against the instrumented Qt,** in the TSan
   workflow, with longer runs by hand; Debian's Qt dropped from that variant.
7. **The TSan workflow runs on every push,** as well as weekly.

## References

- The smoke test: [tests/smoke_test.py](../../tests/smoke_test.py),
  [tests/smoke/streamplayer.py](../../tests/smoke/streamplayer.py).
- The chaos test: [tests/chaos/main.cpp](../../tests/chaos/main.cpp),
  [tests/chaos/run.py](../../tests/chaos/run.py).
- The workflows: [tsan.yml](../../.github/workflows/tsan.yml),
  [chaos.yml](../../.github/workflows/chaos.yml).
- Developing and testing: [developing.md](../guide/developing.md).
