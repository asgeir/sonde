# 0173: Threads that block the signal

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "List a thread that blocks the signal at once" (2026-12-29) |
| **Created** | 2026-12-29 |
| **Updated** | 2026-12-29 |
| **Updates** | [0061](0061-stalls-while-they-last-and-every-thread.md) (every thread's stack), [0172](0172-an-ongoing-stall-decided-when-sampled.md) (its open question) |
| **Related** | [0135](0135-stack-samples-a-debugger-lets-through.md) (the signal Sonde samples with), [tour run 13](../field-tests/tour-runs.md#run-13-after-run-12s-fixes) |

## Summary

On Linux, Sonde samples another thread by sending it a signal. A thread that blocks the
signal never takes it, and Sonde waits the full 50 ms for each one before listing it as not
sampled. Mesa starts every thread of its own with all signals blocked, so an application
that draws with Mesa has a dozen or more such threads, and the capture takes over a second.
This document has Sonde read each thread's blocked signals from `/proc` before it signals
it, and list one that blocks the signal at once, saying so.

## Motivation

**What tour run 13 showed** (2026-12-29): the `stalls` event while chapter 9's freeze lasted
came 3.3 s into it, where the sampler is due at about 2.1 s. 25 threads were listed as "not
sampled, as it didn't take the signal in time": `llvmpipe-0` to `llvmpipe-11`, 12 queue
threads named after the application, and `sonde-t:disk$0`. At 50 ms each (`kThreadTimeout`),
that is about 1.25 s.

**Why:** Mesa creates its threads with every signal blocked, so that no signal meant for the
application lands in a driver thread. In the tour's image, the Quick demo under llvmpipe has
these masks (`SigBlk` in `/proc/<pid>/task/<tid>/status`):

| Threads | `SigBlk` |
|---|---|
| 12 `llvmpipe-*`, 12 named after the application, the disk-cache thread | `fffffffe3ffbfaff` |
| Qt's: the GUI thread, `QXcbEventQueue`, `QSGRenderThread`, `QQmlThread`, ... | `0000000000000000` |

That mask blocks both of Sonde's signals, `SIGURG` and `SIGRTMIN + 3` (0135). These threads
can never be sampled by a signal, and waiting for them gains nothing.

**What it costs:**
- Any Linux application that draws with Mesa, as on most desktops without a vendor driver,
  in containers and in CI, pays it on every capture: the event while a stall lasts and
  `app_status` during a stall.
- Since 0172 the sampler decides whether a stall still lasts once the threads are captured.
  A stall that ends during those 1.3 s gets no event while it lasts, which is the case 0172
  left open.
- The reason given, "it didn't take the signal in time", suggests a busy thread, not one
  that never could.

Goals:
- A thread that blocks the signal costs no wait, and the event says why it wasn't sampled.
- What the event says of the other threads stays the same.

Non-goals: sampling those threads another way (see Alternatives); ThreadSanitizer, which holds
signals back without blocking them, so its threads still time out.

## Prior art

### The MCP specification

Not applicable: this is how Sonde samples threads inside the application. The specification
revision 2026-07-28 and the survey in `docs/research/mcp-seps-2026-12.md` have nothing on it.

### Other prior art

- **proc(5):** `/proc/<pid>/task/<tid>/status` has `SigBlk`, the thread's blocked signals,
  as a hexadecimal mask, bit *n* − 1 for signal *n*. It is read without stopping the thread.
  *Used.*
- **Mesa's `u_thread_create()`** blocks every signal but a few before `pthread_create()` and
  restores the mask after, so its threads start with them blocked. *The cause*; seen in the
  masks above, not taken from its source.

## Decisions

### D1. How Sonde knows a thread blocks the signal

- **A (recommended): read its `SigBlk` from `/proc/self/task/<tid>/status` just before
  sending.** One small read per thread, with no wait, right before the signal, so the mask is
  as fresh as it can be. A thread that changes its mask between the read and the signal is
  handled as now: it times out, or takes it.
- B: remember a thread that timed out, by its id, and skip it next time. The first capture
  still pays, ids are reused, and a thread busy once is skipped for good.
- C: shorten the timeout for every thread. A busy thread that would answer in 30 ms is then
  lost, and blocked threads still cost something each.

*Decided (2026-12-29):* A, as recommended.

### D2. What the event says of such a thread

- **A (recommended): "not sampled, as it blocks the signal".** A reason of its own, in the
  same `notSampled` field and the same one-line folding as the other reasons, so the text
  reads "25 thread(s) not sampled, as it blocks the signal: llvmpipe-0 to llvmpipe-11, ...".
  It tells a reader that waiting longer wouldn't help.
- B: keep "it didn't take the signal in time". Nothing changes in the text, but it is wrong.
- C: leave such threads out of the event. Shorter, but a reader can no longer tell that the
  list is incomplete, or why.

*Decided (2026-12-29):* A, as recommended.

### D3. 0172's open question: a budget for the capture

- **A (recommended): still not.** With D1, a thread that blocks the signal costs no wait, and
  what is left is ThreadSanitizer's 50 ms per blocked thread, which 0172 measured. Keep the
  question open in 0172 for that.
- B: add the budget now as well. It bounds ThreadSanitizer's case, but adds a rule that the
  case run 13 found no longer needs.

*Decided (2026-12-29):* A, as recommended.

## Design

### The capture (`src/core/stackcapture.cpp`, Linux)

`captureOther()`, before it sends the signal:
1. Opens `/proc/self/task/<tid>/status` with `open()`, reads it into a buffer on the stack,
   and finds the `SigBlk:` line. No allocation, as a capture of the other threads makes
   none between them.
2. If bit `g_signal - 1` is set, returns "it blocks the signal" at once, without sending it.
3. If the file can't be read or the line isn't there, carries on as now.

The reason goes into `notSampled` as the others do, and the existing folding gives it a line
of its own. `kThreadTimeout`, the other reasons and the event's fields don't change.

A test hook, `StackCapture::setSkipMaskCheckForTests()`, keeps the late-signal test,
`ASignalToAnotherThreadIsIgnored`, sending to a thread that blocks the signal, which is how it
makes a request time out.

### Tests

- `tests/core/test_stacksamples.cpp` (Linux): a thread that blocks Sonde's signal is listed
  with "it blocks the signal", and the request returns before its timeout: asked with a
  timeout of 10 s, it returns, which a timed-out request couldn't in the test's time.
- An event while a stall lasts with such a thread among the others gives the new line.
- By hand, in the tour's image: the Quick demo's ongoing event comes at about 2.1 s, its Mesa
  threads in one line, "as it blocks the signal".

### Documentation

[tools.md](../guide/tools.md#a-stall-that-lasts-and-every-thread)'s limits say that a thread
that blocks the signal on Linux is listed at once, and why Mesa's threads do; the changelog
has it under "Fixed".

## Alternatives considered

- **Sampling such threads without a signal:** `ptrace` can't attach to a thread of its own
  process, and reading a thread's registers needs it. `process_vm_readv` reads memory but not
  registers, so it can't find the stack pointer.
- **Unblocking the signal in those threads:** Sonde would have to run code in them, and Mesa
  blocks signals on purpose.

## Implementation notes

Implemented in "List a thread that blocks the signal at once" (2026-12-29).

- **Not the thread that answered the last request.** The kernel blocks the signal while a
  thread runs its handler, and Sonde's handler says its sample is ready just before it
  returns. A request right after, to the same thread, could read the mask while it was
  still leaving the handler: `SamplesOfAThreadRegisteringFramesAllComplete`, 2000 samples of
  one thread in a row, failed after 555. The check now skips the thread that answered the
  last request, which evidently takes the signal. `SA_NODEFER` would have kept the signal
  unblocked in the handler, but let a request right after run the handler inside the last
  one.
- **A stopped sampler says so first:** a thread stuck in Sonde's handler blocks the signal
  too, and `AStuckHandlerStopsSamplingInsteadOfHanging` expects "stack samples are off".
- **The test hook** is `StackCapture::skipMaskCheckForTest()`, which
  `ASignalToAnotherThreadIsIgnored` uses to make a request time out.
- **Measured** in the tour's image, the Quick demo frozen for 5 s with `app_freeze`: the event
  while it lasted came at 2004 ms, where it came at 3351 ms before, and its 25 Mesa threads
  are one line, "not sampled, as it blocks the signal".

## Open questions

- **ThreadSanitizer's threads** still cost 50 ms each, kept in 0172's open question.

## References

- `src/core/stackcapture.cpp`, `src/core/stacksampler.cpp`
- `tests/core/test_stacksamples.cpp`
- proc(5), `/proc/pid/task/tid/status`
