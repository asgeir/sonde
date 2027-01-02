# 0061: Stalls while they last, and every thread's stack

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Report a stall while it lasts, with every thread's stack" (2026-12-06) |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-06 |
| **Updates** | [0016](0016-main-thread-stack-samples.md) (stack samples of the main thread) |
| **Updated by** | [0172](0172-an-ongoing-stall-decided-when-sampled.md) (when the event while a stall lasts is decided), [0173](0173-threads-that-block-the-signal.md) (threads that block the signal), [0200](0200-the-other-threads-of-a-stall-in-fewer-bytes.md) (idle threads in fewer bytes) |
| **Related** | [0058](0058-a-call-that-blocks-the-main-thread.md) (a call that blocks the main thread), [0057](0057-a-pipeline-with-worker-threads.md) and [its field test](../field-tests/stream-player.md) |

## Summary

When the main thread blocks, Sonde says so only once it runs again, and shows only where
the main thread was. A deadlock that never ends gives no `stalls` event at all, and the
other half of a deadlock, a worker waiting on the main thread, never shows. With this
design:
- **A stall that lasts gets an event while it lasts:** once it has gone on for 2 s, the
  `stalls` source reports it, with the main thread's samples so far. The event when it
  ends follows as now.
- **That event has every thread's stack,** taken once, at that moment: the main thread's
  and each other thread's, named, with threads idle in their event loop folded into a
  line. `app_status` and 0058's answer to a blocked call show the same.

## Motivation

From the stream-player field test ("Blocking: a call into a deadlock waits without
limit"):
- **A stall that never ends gives no event.** Both runs that reproduced the deadlock armed
  sampling and watched the `stalls` events, which stayed empty: the event comes when the
  stall ends. One run found the samples in `app_status` instead, by chance.
- **The other half of the deadlock wasn't visible.** A pool thread waited on the main
  thread, which waited on the pool thread. Both runs inferred the pool thread from the
  code; one read thread states from `/proc` inside the container.

0058 since answers a call that blocks the main thread, after 30 s, with the main thread's
samples. That ends the silent wait, but still shows one side.

What Sonde does now (0016):
- **The stalls source** notices a stall on the main thread's next tick, so only once it is
  over, and then emits one event with its samples.
- **The sampler,** a thread of Sonde's, samples the main thread while it is blocked: it
  knows a stall is going on, and for how long.
- **Capture** targets one thread, the main thread, set up when sampling starts:
  a signal on Linux, `thread_suspend` on macOS, `SuspendThread` on Windows.

**Goals:**
- An agent waiting on `event_wait` for `stalls` hears about a stall that is still going
  on, in WorkerThread mode, where Sonde can answer while the main thread is blocked.
- Each thread's stack, once per long stall, readable at a glance: what the threads that
  aren't idle are doing.

**Non-goals:**
- **Naming the application's own frames on Linux.** The field test asked for that too.
  0016's phase 2 (symbol files) is the way, and stays a design of its own.
- **Stalls of other threads.** A worker that stops making progress shows only through
  what it stops doing, as now.
- **A profiler:** no sampling of threads while nothing is stalled.

## Design

### A stall that lasts gets an event

The sampler already knows when the main thread has been blocked for a while. When a stall
has lasted `ongoingAfter`, 2 s by default, it emits a `stalls` event from its own thread
(`EventSource::emitEvent()` may be called from any thread, and the server records the
event at once):

```text
warning stalls: The main thread has been blocked for 2.0 s, and still is; 3 stack samples so far:
  ...
Other threads, at 2.0 s:
  s1-audio-decode (thread 4182):
    QWaitCondition::wait(...)                        QtCore
    Player::Decoder::run()                           stream-player
    ...
  QThreadPool thread 2 (thread 4190):
    QMutex::lock()                                   QtCore
    ...
  7 threads idle in their event loop: sonde-io, s1-audio-queue, ...
```

- **One such event per stall,** at `ongoingAfter`. The event when the stall ends follows
  as now, and says the stall was reported while it lasted (`data.reportedAt`, the
  milliseconds into the stall), so a client can tell the two apart.
- **Its data:** `ongoing: true`, `beganAt`, `blockedMs` so far, the main thread's samples
  as now, and `threads`: each thread's id, name and frames, in the same form as the
  samples' frames, with one table of modules for all of them.
- **`app_stall_arm`** gains an `ongoingAfterMs` argument, for a client that expects a
  freeze and wants to hear sooner. `StallEventSource::setOngoingAfter()` sets the default.
- **In ServerThread mode** the event is recorded just the same, but no one can read it
  until the main thread runs again, since the server answers on that thread. It then comes
  before the event that ends the stall.

### Every thread's stack, once per long stall

When it emits the event above, the sampler takes one stack of every other thread of the
process, one thread at a time, with the machinery 0016 uses for the main thread:
- **Finding the threads:** `/proc/self/task` on Linux, `task_threads()` on macOS,
  `CreateToolhelp32Snapshot()` on Windows.
- **Each thread's stack:**
  - **Linux:** the same real-time signal, sent to the thread with `tgkill()`. The handler
    writes only for the thread the request names, so a late signal from an abandoned
    request is ignored.
  - **macOS and Windows:** suspend the thread, read its registers, walk or unwind, resume,
    as for the main thread.
- **0016's rules hold for each thread:** no allocation, no lock and no instrumented code
  between suspend and resume or in the handler; only the thread's own stack is read.
- **Names:** the operating system's name of each thread (`/proc/self/task/<id>/comm`,
  `pthread_getname_np()`, `GetThreadDescription()`), which `QThread` sets from its
  `objectName`. Frames are named as the main thread's are.
- **Left out:** Sonde's sampler thread itself.
- **Idle threads are folded:** a thread whose stack has Qt's event loop waiting for events
  at the top (`QEventLoop::exec()` below a wait in the event dispatcher) is listed by name
  only, on one line. The data has every thread's frames.
- **Limits:** at most 64 threads, each with at most 64 frames as now; each thread is given
  50 ms. A thread that doesn't answer in time, such as one that blocks the signal on
  Linux, is listed as "not sampled".

**`app_status`** shows the threads of the stall that is going on, from its event, and
**0058's answer** to a blocked call includes them, so an agent whose call hangs sees both
halves at once.

### What it costs the application

- **macOS and Windows:** each thread is suspended for the time it takes to read its stack,
  once per long stall.
- **Linux:** each thread gets one signal, once per stall that lasts 2 s. A blocking call
  that the kernel doesn't restart after a signal, such as `poll()` or `nanosleep()`,
  returns early with EINTR, in threads that weren't stalled at all. Qt's own waits retry;
  other code might not. 0016 accepted this for the main thread while it was stalled; here
  it reaches every thread.

So the application can keep sampling to the main thread: `StackSampling::MainThread`, a
new value, samples the main thread as `DuringStalls` does now, and sends nothing to other
threads. `DuringStalls`, the default, samples every thread once per long stall. The
`SONDE_STACK_SAMPLES` environment variable gains `main` for the same.

### API

Additions only, as 1.x allows:
- `StackSampling::MainThread`;
- `StallEventSource::setOngoingAfter()` and `ongoingAfter()`;
- `app_stall_arm`'s `ongoingAfterMs`;
- new fields in `stalls` events (`ongoing`, `reportedAt`, `threads`) and in
  `app_status`'s `structuredContent`.

### Guides and tests

- **Guides:** tools.md (stalls and stack samples), reference.md (what sampling costs, and
  `StackSampling`), release.md (another reason to turn sampling off in a shipped build:
  the stacks of every thread), features.md, the changelog, and the agent-instructions
  template's line on blocking calls.
- **Tests:**
  - a main thread blocked for longer than `ongoingAfter` gives an event while it lasts,
    then the usual one;
  - a deadlock between the main thread and a worker shows both stacks, the worker's
    waiting on the lock the main thread holds;
  - a thread idle in its event loop is folded; a thread that blocks the signal on Linux is
    listed as not sampled;
  - `StackSampling::MainThread` sends nothing to other threads.
- **The smoke test** makes stream-player deadlock its main thread with a pool thread, for
  a few seconds, through a new invokable of its supervisor (`stallWithPool(ms)`, which
  holds a lock the pool task needs while waiting for that task). In WorkerThread mode, it
  checks that the `stalls` event while it lasts shows both threads.

## Alternatives considered

- **Every thread in every sample.** The frames of a thread waiting on a lock don't change
  while it waits, and on Linux each sample would signal every thread again. Once, when the
  stall has lasted, shows the deadlock at a fraction of the cost.
- **Only the threads that are waiting** (blocked in a lock or a wait, not running). Most
  idle threads wait too, in their event loop, and telling a lock from an idle wait needs
  the stack anyway. Folding idle event loops does what this was for.
- **An ongoing event at every sample,** or every few seconds. One while it lasts and one
  when it ends tell the story; `app_status` has the latest.
- **Reading thread states from the system instead of stacks** (`/proc/<id>/stat`,
  `thread_info()`): cheap and safe, but a state says "sleeping", not on what.
- **Every thread off by default.** The deadlock it is for comes before anyone thinks to
  turn it on, as 0016 found for the main thread.

## Implementation notes

From "Report a stall while it lasts, with every thread's stack" (2026-12-06):

- **Order of the two events.** While the sampler takes the other threads and emits the
  ongoing event, it marks the stall in flight, as it does for a sample being named, so the
  stalls source holds back the event that ends it until then. A stall that ends while the
  threads are being sampled isn't reported as ongoing, and its closing event says nothing
  of it.
- **Another thread's stack bounds** come from the kernel, never from the thread's own
  state: `mach_vm_region()` on macOS and `VirtualQuery()` on Windows, on its stack pointer,
  after suspending it. Asking pthread could take a lock the suspended thread holds. Names
  are read before suspending (`thread_info()` on macOS, `GetThreadDescription()` on
  Windows, `/proc/self/task/<id>/comm` on Linux).
- **On Linux,** the handler answers only a request for its own thread (`gettid()` against
  the request), so a late signal to a thread an abandoned request was for does nothing.
- **Folding:** besides threads idle in their event loop or a thread pool, a thread with
  only C frames (no `::` in any name) is folded as "of the system's own". On macOS the
  system's work-queue threads were otherwise listed in full.
- **Armed settings** keep the application's choice of threads, and the default
  `ongoingAfter` unless the arming gives one.
- **The tool list's budget:** `ongoingAfterMs` didn't fit, so `app_stall_arm`'s
  description and two of its arguments' got shorter, and `app_status`'s no longer
  mentions the thread pool, which its answer still shows.
- **Using it found a regression in 1.9.1.** Checking `stallWithPool` with two `sonde`
  calls at once, an `object_invoke` that blocks and an `event_wait` beside it, the second
  was refused as "A call with this id is still in progress". Every call of `sonde` shares
  the checkout's session, and all used id 1; 1.9.1 refuses an id in flight. Each call now
  has a random id.
- **Tests:** [test_stacksamples.cpp](../../tests/core/test_stacksamples.cpp) (a stall
  reported while it lasts; a deadlock with a waiting thread, and an idle one folded;
  `StackSampling::MainThread`), on macOS and in the Linux build; the smoke test's
  stream-player part, which calls `stallWithPool(3000)` in both threading modes and finds
  the pool thread waiting in the ongoing event.

## Decisions as proposed

1. **One `stalls` event while a stall lasts,** at `ongoingAfter` (2 s), then the one when
   it ends. *Alternatives:* one every few seconds; none (as now).
2. **The same event carries every thread's stack, taken once.** *Alternatives:* every
   thread in every sample; only waiting threads.
3. **Threads idle in their event loop are folded into a line,** with every stack in the
   data. *Alternative:* list every thread in full.
4. **Limits:** 64 threads, 64 frames each, 50 ms per thread. *Alternative:* no thread
   limit.
5. **On by default,** with `StackSampling::MainThread` and `SONDE_STACK_SAMPLES=main` to
   keep sampling to the main thread. *Alternative:* off by default, on by
   `StackSampling::AllThreads`.
6. **`app_status` and 0058's answer show the threads** of the stall that is going on.
   *Alternative:* only the event.
7. **`app_stall_arm` gains `ongoingAfterMs`.** *Alternative:* the default only.
8. **Naming the application's own frames on Linux stays 0016's phase 2,** a design of its
   own. *Alternative:* do it here.
9. **The release:** 1.10.0, as a new feature. *Alternative:* a patch release.

## Decisions

All nine settled as recommended (2026-12-06).

1. **One `stalls` event while a stall lasts,** at `ongoingAfter` (2 s), then the one when
   it ends.
2. **The same event carries every thread's stack, taken once.**
3. **Threads idle in their event loop are folded into a line,** with every stack in the
   data.
4. **Limits:** 64 threads, 64 frames each, 50 ms per thread.
5. **On by default,** with `StackSampling::MainThread` and `SONDE_STACK_SAMPLES=main` to
   keep sampling to the main thread.
6. **`app_status` and 0058's answer show the threads** of the stall that is going on.
7. **`app_stall_arm` gains `ongoingAfterMs`.**
8. **Naming the application's own frames on Linux stays 0016's phase 2,** a design of its
   own.
9. **The release:** 1.10.0.

## References

- The field test: [docs/field-tests/stream-player.md](../field-tests/stream-player.md),
  "Blocking: a call into a deadlock waits without limit".
- Stack samples: [0016](0016-main-thread-stack-samples.md),
  [src/core/stackcapture.cpp](../../src/core/stackcapture.cpp),
  [src/core/stacksampler.cpp](../../src/core/stacksampler.cpp),
  [src/core/stalleventsource.cpp](../../src/core/stalleventsource.cpp).
- The guide: [tools.md](../guide/tools.md#the-application-log-and-other-events).
