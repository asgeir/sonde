# 0190: A stall soon after another is sampled

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Implemented in** | "Sample a stall soon after another (0190)" (2027-01-01) |
| **Updates** | [0016](0016-main-thread-stack-samples.md) (main-thread stack samples) |
| **Related** | [0061](0061-stalls-while-they-last-and-every-thread.md) (stalls while they last), [0172](0172-an-ongoing-stall-decided-when-sampled.md) (naming that outlasts a stall), [0189](0189-a-stall-in-the-reply-of-the-input-that-caused-it.md) (a stall in its input's reply), [rough edges](../rough-edges.md#open) (2027-01-01) |

## Summary

Once the stack sampler has taken a sample of a stall, it sleeps until the next sample is
due, a second later, and nothing wakes it when that stall ends. A stall that begins in
that second is first looked at when the sleep ends: if it is over by then, its `stalls`
event has no stack samples; if not, its first sample comes late. This document caps the
sampler's sleep at one tick while it holds samples of the stall it last saw, so it notices
a new stall in time to sample it when the threshold says.

## Motivation

**The rough edge of 2027-01-01** ([rough edges](../rough-edges.md#open)), found writing
0189's tests: a click that blocked the main thread for 400 ms, less than a second after a
stall the sampler had sampled, got a `stalls` event with no stack samples. 0189's tests
work around it: their fixture waits a second after its warm-up stall
(`tests/gui/test_inputstalls.cpp`, `SetUp()`).

**Why.** `StackSampler::run()` (`src/core/stacksampler.cpp`) works out when the next
sample of the current stall is due and sleeps until then on `m_wake`:

- no sample of it yet: `began + kTick + threshold`, 350 ms after the last tick with the
  standard settings;
- samples taken, fewer than `maxSamples`: `lastSampleMs + interval`, a second after the
  last;
- the cap reached: `now + kTick`.

Only `stop()` and `arm()` notify `m_wake`. `tick()`, on the watched thread, only moves
`m_lastTickMs`, which the loop reads when it next wakes ("a tick only moves 'began',
checked next time"). In the first case that costs nothing: a new stall's `began` is later
and its due time later still, so the sampler wakes before it, reads the new `began` and
sleeps to the right time. In the second it costs up to a second: the sampler sleeps past a
stall that began and ended meanwhile.

**Who meets it.** Stalls come in runs more often than alone: a slow button clicked twice,
a slot run on every change of a value, a file dialog that blocks each time it opens. The
second and later stalls of a run are what an agent compares with the first to see what
repeats, and they are the ones with no samples. Their events then say less: 0080 decides
a block from a delay by the samples, so a sampled block is "blocked", and the same block
unsampled is "Unknown".

**Goals:**
- A stall that begins any time after the one before ended is first sampled at its
  threshold, as a first stall is.
- The watched thread does no more work than now.

**Non-goals:**
- A stall that begins while the sampler is still naming a sample of the one before.
  Naming takes tens of milliseconds, but DbgHelp's first names on Windows load PDBs and
  take seconds, once per process. D2 is about it.
- Sampling more often within a stall. The interval is 0016's.

## Prior art

### The MCP specification

Checked on 2027-01-01, as for 0189: the 2026-07-28 revision
([server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools),
[basic/utilities/progress](https://modelcontextprotocol.io/specification/2026-07-28/basic/utilities/progress))
and the Events extension ([SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415)).
*Nothing to use:* this is how a server measures its own application, below anything the
protocol says.

### Elsewhere

- **The sampler's own cap** (`run()`, the third case above): once a stall has
  `maxSamples`, the sampler already wakes every tick, doing nothing until the stall
  ends. *Used:* D1's A gives the second case the same bound.
- **0172** moved naming the other threads off the point that decides whether a stall
  still lasts, for the same kind of reason: the sampler thread's timing decided what an
  event said. *Used* as the standard: the sampler's own scheduling shouldn't change what
  a stall's event says.

## Decisions

### D1. How the sampler learns that a stall ended

- **A (recommended): it sleeps at most one tick while it holds samples of the current
  stall.** In `run()`, the second case's due time becomes
  `min(lastSampleMs + interval, now + kTick)`; waking early, it reads `began` again, and a
  new stall's first sample is due at its threshold as usual. The watched thread is
  untouched. The cost is the sampler thread waking up to ten times a second while a stall
  lasts, and once more after it ends: a lock, a few reads and a wait, no capture. The cap
  already does this.
- B: `tick()` wakes the sampler when a sampled stall ends, as the rough edge proposed: an
  atomic the sampler sets to the `began` of the stall it sampled, which `tick()` compares
  with the tick it replaces, calling `m_wake.notify_one()` on a match. The sampler sleeps
  no more often than now, but the main thread's tick gains a load and, after a stall, a
  notify; and the notify must not be lost between the sampler reading `began` and
  waiting, which takes the lock on the main thread, or a predicate on the atomic.
- C: `tick()` notifies on every tick. Simplest to write; a syscall on the main thread ten
  times a second, forever, for a case that is rare.

*Decided (2027-01-01):* A, as recommended.

### D2. A stall that begins while a sample is being named

- **A (recommended): left as it is, and recorded.** While the sampler names a sample, it
  can't take another. Naming takes tens of milliseconds, so a stall that begins then is
  first sampled a little late, not missed. Only DbgHelp's first names, once per process
  on Windows, take seconds; 0189's D4 line already covers a reply waiting on them.
  Recorded as an open rough edge, for when it is seen.
- B: capture on the sampler thread and name on a second thread, so capturing never waits
  for naming. It closes the gap, at the cost of a thread and a queue of raw stacks
  between them, whose lifetime rules 0172 had to work out once for the other threads.

*Decided (2027-01-01):* A, as recommended.

## Design

**The sleep.** In `StackSampler::run()`, when the current stall has samples and fewer
than `maxSamples`, the due time is the earlier of the next sample's and a tick from now.
The comment "a tick only moves 'began', checked next time" becomes true within a tick. A
stall that still lasts is sampled at its interval as before: an early wake finds the same
`began`, works out the same due time, and sleeps again.

**What changes for events.** A stall that begins after the one before ended has its first
sample at its threshold, and is a block or a delay by its samples (0080), as a first stall
is. Nothing else in the event changes.

**0189's tests.** The fixture's wait of a second after its warm-up stall goes, with its
comment: the warm-up stays, for the first names (DbgHelp, the application's tables).

### Tests

- `StackSamplesTest.AStallSoonAfterAnotherIsSampled`: a stall of 400 ms, 300 ms back in
  the event loop, then a second stall of 400 ms; both events have samples, and the
  second's first sample is at its threshold, not after a second. Fails before the change.
- `InputStalls` passes without the fixture's wait.
- The existing sampler tests, which check the interval (`ManySamplesWhileTheThreadAllocates`,
  `AStallThatLastsIsReportedWhileItLasts`), pass unchanged: an early wake doesn't take a
  sample.

## Implementation notes

"Sample a stall soon after another (0190)" (2027-01-01), as designed:

- The new test's first stall lasts until its sample is stored, so the second begins well
  inside the second the sampler used to sleep. Without the change it failed 10 runs in 10;
  with it, it passed 10 in 10.
- `std::min<qint64>`: `std::chrono::milliseconds::rep` is `long` with libstdc++ and
  `long long` with libc++, and `qint64` is `long long`.

## Alternatives considered

- **A shorter interval.** More samples of every long stall, and a stall that begins
  within the shorter interval is still missed.
- **The watched thread names the stall's start in `tick()`.** The main thread would do
  the sampler's bookkeeping; 0016 put it on a thread of its own so that the watched
  thread only stores a time.

## Open questions

- None yet.

## References

- `src/core/stacksampler.cpp`: `run()`, `tick()`, `takeStall()`.
- `src/core/stacksampler_p.h`: `Settings`, `m_wake`, `m_inFlight`.
- `tests/core/test_stacksamples.cpp`: the sampler's tests.
- `tests/gui/test_inputstalls.cpp`: 0189's fixture and its wait.
