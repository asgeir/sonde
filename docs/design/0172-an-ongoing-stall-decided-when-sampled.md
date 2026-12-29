# 0172: An ongoing stall, decided when it is sampled

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Decide an ongoing stall when its threads are captured" (2026-12-28) |
| **Created** | 2026-12-28 |
| **Updated** | 2026-12-28 |
| **Updates** | [0061](0061-stalls-while-they-last-and-every-thread.md) (the event while a stall lasts) |
| **Updated by** | [0173](0173-threads-that-block-the-signal.md) (threads that block the signal) |
| **Related** | [0016](0016-main-thread-stack-samples.md) (stack samples of the main thread), [0032](0032-threadsanitizer-in-ci.md) (ThreadSanitizer in CI) |

## Summary

A stall that lasts 2 s gets a `stalls` event while it lasts (0061). Before it sends that
event, the sampler captures every other thread's stack and names the frames, and it drops
the event if the stall ended meanwhile. Naming takes long enough to lose the event for a stall
that was still going when its threads were captured. Twice on CI's TSan job, a 3 s deadlock
got no such event. This document has the sampler decide whether the stall still lasts when
it has captured the threads, before it names them, so naming can no longer lose the event.

## Motivation

**The failure.** The smoke test's "a deadlock of 3 s is reported while it lasts" failed on
CI's TSan job twice, on pull requests #225 and #228, whose changes couldn't touch it
(`docs/rough-edges.md`, 2026-12-28). The second time, the check's diagnostics showed that the
sampler saw the deadlock from its start and measured it (3092 ms), but sent only the event
that ends it.

**The cause**, measured on 2026-12-28 in the TSan image (arm64, a spike build that timed
`StackSampler::reportOngoing()`, kept off the main branch):

| Load | The sampler woke | Capturing 17–18 threads | Naming their frames | The event at |
|---|---|---|---|---|
| none | on time | | | ~2190 ms |
| 4 CPUs, 6 busy loops | 0–5 ms late | ~140 ms | ~230 ms | ~2350 ms |

The deadlock ends at about 2990 ms, so on arm64 there is 650 to 800 ms to spare. Of the
capture, 100 ms is two blocked threads that each use up their 50 ms (`kThreadTimeout`),
because ThreadSanitizer holds the signal back until a thread leaves its blocking call. With a
deadlock of 2250 ms, four rounds of four gave no event while it lasted, only the one that
ended it: what CI saw. CI's x86_64 runner, with both smoke tests side by side, needed more
than about 900 ms. That last is inferred, not measured.

**It is the code users run, not the test.** The time to capture and name grows with the
number of threads (up to `kMaxThreads`, 64) and how slowly frames are named. ThreadSanitizer
widens the window enough for a 3 s stall to fall in it, but an application with many threads
and slow naming has the same window. Loosening the check would hide that.

Goals:
- A stall still going when its threads were captured gets its event while it lasts.
- The event that ends a stall still comes after the one while it lasted.

Non-goals: making the capture faster. Under ThreadSanitizer, each blocked thread still costs
50 ms; see Open questions.

## Prior art

### The MCP specification

Not applicable: this is when Sonde emits one of its own events, which reach the client as
tool results of `event_read` and `event_wait`. The protocol has nothing on when a server's
data is collected. The specification revision 2026-07-28 and the survey in
`docs/research/mcp-seps-2026-12.md` have no SEP on server-side event timing.

### Other prior art

- **Sampling profilers** (`perf`, macOS's `sample`) take raw stacks in the moment and name
  them later, off the critical path. *Used*: the decision belongs with the capture; naming
  is presentation.
- **0061's implementation note** on the order of the two events: the stall is marked in
  flight while the ongoing event is prepared, so the event that ends it waits. *Used* as is:
  it already covers an event sent after the stall ended.

## Decisions

### D1. When the sampler decides that the stall still lasts

- **A (recommended): when it has captured the other threads, before naming them.** The
  capture is what the event shows, so the event is true of a moment while the stall lasted.
  The event that ends the stall waits for it, as now (the stall is in flight), so the order
  holds. Naming, the larger part, leaves the race; the capture, about 150 ms under
  ThreadSanitizer and far less without, stays in it.
- B: after naming, as now, but name faster: fewer frames, or names cached between stalls.
  The window shrinks but stays, and grows again with the threads.
- C: send the event first with the main thread only, and the other threads in a second event.
  Nothing is lost, but a client gets three events for one stall, and 0061's "one such event
  per stall" goes.

*Decided (2026-12-28):* A, as recommended.

### D2. What the event says it measured

- **A (recommended): `blockedMs` and "and still is" as of the capture.** `blockedMs` is the
  time into the stall when the threads were captured, as the message's "has been blocked for
  2.0 s, and still is" says. Both are true of that moment, which is the moment the stacks
  show. The text stays as it is, so clients and the tour's wording don't change.
- B: say when it was sent too, with a field such as `sentAtMs`. More precise, but nothing
  reads it, and the tool list's budget has no room for documenting it.

*Decided (2026-12-28):* A, as recommended.

### D3. Whether to bound the capture as well

- **A (recommended): not now.** Without ThreadSanitizer a capture answers in well under a
  millisecond, and under it the cost is 50 ms per blocked thread. A stall of the smoke test's
  kind has two. The Open questions keep it, with what would bring it back.
- B: a budget for all the captures, such as 500 ms, after which the remaining threads are
  listed as not sampled. It bounds the worst case, 64 blocked threads under ThreadSanitizer,
  3.2 s, at the cost of a rule and a reason more in the event.

*Decided (2026-12-28):* A, as recommended.

## Design

### The sampler (`src/core/stacksampler.cpp`)

`reportOngoing()` splits `sampleOtherThreads()` in two:

1. **Capture**, as now: the list of threads, then each thread's raw stack, one at a time.
2. **Decide:** with the lock, `stillStalled = m_lastTickMs.load() == began`, and
   `reportedAtMs`, the event's `blockedMs`, is the time into the stall now. If the stall
   has ended, stop here: `reportedAtMs` goes back to 0, and the event that ends it says
   nothing of this, as now.
3. **Name** the frames, without the lock, and send the event. The stall stays in flight
   until it is sent, so its closing event waits for it.

`sampleOtherThreads()` becomes `captureOtherThreads()`, returning the raw stacks, and
`nameOtherThreads()`, returning the event's `threads`. Nothing else changes: the event's
fields, its text and its order.

### Tests

- `tests/core/test_stacksamples.cpp`: a stall that ends while the other threads are being
  named still gets its event while it lasted, before the event that ends it. A test hook
  holds naming back, like `HandoverState::setPressGuard()`, so the test doesn't depend on
  how fast the machine names frames.
- The smoke test's check stays as it is. It failed on a real race, and with this it
  passes because the race is gone.
- By hand, in the TSan image: the measurement above with a deadlock of 2250 ms, where four
  rounds of four lost the event, now gives it each time.

## Alternatives considered

- **A longer deadlock in the check,** say 5 s: it would pass, and hide the race the check
  found.
- **Dropping the "still stalled" test** and always sending the event: a stall that ended
  before its threads were even captured would be reported as still going, with stacks of a
  thread that had moved on.

## Implementation notes

Implemented in "Decide an ongoing stall when its threads are captured" (2026-12-28).

- **`sampleOtherThreads()`** became `captureOtherThreads()`, `nameOtherThreads()` and
  `releaseOtherThreads()`: a stall that ended before the decision releases its threads
  unnamed.
- **The test hook** is `StackSampler::setNamingDelayForTests()`. The new test,
  `AStallThatEndsWhileItsThreadsAreNamedIsStillReported`, holds naming back 1.5 s in a
  stall of 1.8 s; on the code before, it failed with "no event while it lasted". It
  starts an idle thread of its own: on Linux without a server thread, the process had no
  other thread, and naming, with its delay, was skipped.

## Open questions

- **Bounding the capture** (D3): if a field test or CI shows the capture itself, not the
  naming, outlasting a stall, a budget for all the captures comes back.

## References

- `src/core/stacksampler.cpp`, `src/core/stacksampler_p.h`
- `tests/core/test_stacksamples.cpp`, `tests/smoke/streamplayer.py`
- [Stack samples](../guide/tools.md#where-the-main-thread-was-stack-samples)
