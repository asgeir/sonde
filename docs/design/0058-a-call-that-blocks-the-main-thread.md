# 0058: A call that blocks the main thread gets an answer

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Answer a call that blocks the main thread" (2026-12-05) |
| **Created** | 2026-12-05 |
| **Updated** | 2026-12-05 |
| **Updated by** | [0116](0116-the-call-a-stall-was-in.md) (the calls a stall was in) |
| **Related** | [0015](0015-threaded-transport.md) (WorkerThread mode), [0016](0016-main-thread-stack-samples.md) (stack samples), [0057](0057-a-pipeline-with-worker-threads.md) and [its field test](../field-tests/stream-player.md) |

## Summary

In WorkerThread mode, a tool call that the main thread has started and that then blocks
it, such as `object_invoke` of a method that deadlocks, waits until the main thread comes
back, which may be never. The agent hears nothing until its client gives up.

With this design, Sonde answers such a call itself, from its own thread, once the main
thread has been blocked inside it for 30 seconds (`ServerLimits::blockedCallTimeout`).
- **The answer:** an error saying that the call started, how long the main thread has
  been blocked inside it, and where the main thread is now (its stack samples).
- **If the call finishes later:** its result is dropped, since the request already has
  an answer, and the `stalls` event that ends the block says how the call ended.

## Motivation

In the stream-player field test, both runs of the hang bug reproduced it the obvious way:
1. arm stall sampling;
2. close the session with `object_invoke`;
3. watch.

Closing deadlocked the main thread inside `object_invoke`'s handler. Neither run got an
answer until Claude Code gave up after 1800 seconds. That cost 60 of the test's 84
working minutes.

This is as designed today. WorkerThread mode fails a call that the main thread hasn't
*started* within 5 seconds (`guiResponseTimeout`), but "a call that started in time may
take as long as it needs" (reference.md). A call can't be stopped once it runs, so Sonde
never answers it. Yet Sonde knows all along:
- **The main thread stopped responding:** the heartbeat stops.
- **Where it is:** the stack sampler has its samples.
- **Which call is inside it:** the call is in the session's list of calls in flight.
- **Sonde can still talk:** `app_status` answers from the worker thread the whole time.

What made it worse:
- **The agent couldn't ask anything else meanwhile.** Its client held the other calls
  until the first ended. One run sent three more `closeSession` calls alongside it, and
  they went out one at a time after the 30 minutes, each failing 5 seconds later.
- **It was a hang to be found.** An agent reproducing a reported hang will make exactly
  this call. A deadlock is the case where it matters most that the call comes back.

## Design

### When Sonde answers a call itself

In WorkerThread mode, a tool call or resource read whose handler runs on the main thread
gets an answer from Sonde when both hold:
1. **The main thread started it,** and it hasn't finished.
2. **The main thread has not responded for `blockedCallTimeout`** (default 30 seconds),
   measured by the heartbeat `app_status` already uses.

So the limit is on the main thread being blocked, not on the call taking long:
- **A call waiting in its own good time doesn't count:** `state_wait` or `event_wait`
  waiting for something, or any handler that has returned and finishes later, while the
  main thread goes on responding.
- **A call blocked by something else does count:** a call in flight while the main thread
  is blocked by something other than the call itself is also answered. The answer says the
  main thread was blocked while the call was in flight, which is still true.

A handler that does legitimately long work on the main thread, longer than 30 seconds,
also gets an early answer. That is the price of the default. Such a handler froze the
application's window for that long, which is worth knowing too.

`blockedCallTimeout` is a new member of `ServerLimits`. 0 waits forever, as today.

Calls whose handler runs on the worker thread (`app_status`, `event_read`,
`event_wait`) are not affected.

### What the answer says

An error result, with the same `$message`-first shape as other errors:

```text
object_invoke started 30.1 s ago, and the main thread has been blocked inside it since:
it may never finish. Where the main thread is now, 50 stack sample(s): ...
Anything the call does if it finishes still happens; its result will be in the stalls
event when the main thread recovers. Calls that need the main thread fail after 5 s until
then; app_status, event_read and event_wait still answer.
```

- **The stack samples** are those `app_status` gives: a sampler's current stall, if stack
  sampling is on.
- **The structured content** carries `blockedMs`, `startedMsAgo` and `currentStall`, as
  `app_status` does.
- **The call is marked answered,** and its cancel handlers run, so that a handler that
  can stop on cancel does.

### When the call finishes after all

Its result is not sent: the request already has an answer. The `stalls` event that ends
the block gets a `calls` field: each call answered early, with its tool name, how long it
took in all, and the first line of its result or error. Its message says so in words:

```text
warning stalls: The main thread was blocked for about 95200 ms. object_invoke, answered
after 30 s, finished after 95 s: Invoked closeSession(int) -> true
```

If the application has no stalls source, the outcome is not reported anywhere.

### ServerThread mode

Nothing changes. With everything on the main thread, nothing can answer while it is
blocked. reference.md says so, and says to use WorkerThread mode to get this.

### Guides

- **reference.md:** in "If the main thread blocks", the new limit and the answer.
- **tools.md:** the "Freezes and hangs" paragraph, and the worker-threads section.
- **features.md:** a line.
- **The changelog's "Unreleased":** an entry linking to reference.md.

### Tests

In `tests/core`, in WorkerThread mode, with the limit set low:
- **Answered early:** a tool whose handler blocks the main thread on a semaphore gets an
  early error. The test releases the semaphore only after it has the answer, so nothing
  depends on how long anything takes.
- **The late result:** then the handler finishes, its result is not sent, and the stalls
  event names it.
- **Not answered:** a call whose handler returns at once and finishes later, while the
  main thread keeps responding, is not answered early.
- **A late call:** a second call made during the block still fails at
  `guiResponseTimeout`.
- **0 waits forever.**

## Implementation notes

From "Answer a call that blocks the main thread" (2026-12-05):

- **The worker looks every 200 ms** (`scheduleBlockedCheck()`, a
  self-rescheduling single-shot timer on the worker's context, as the start
  timeout's are), so an answer comes up to 200 ms after the limit.
- **"Inside it" or not:** a call notes when its handler function returns
  (`handlerReturned`). Until then the main thread is blocked inside the
  call, and the answer says so; after it, the call was waiting
  asynchronously while something else blocked the thread, and the answer
  says the thread has been blocked while the call was in flight.
- **The call's context outlives the answer.** `answerEarly()` sends the
  answer and runs the cancel handlers, but keeps the context the handler may
  still be using; the late `finish()` deletes it.
- **Calls whose handlers run on the worker** (`app_status`, `event_read`,
  `event_wait`) never get a start time on the main thread, so they are never
  answered early.
- **A resource read's state** gained two values, answered early and
  answered by the reader, so exactly one of the reader, the start timeout
  and the early answer replies.
- **Late calls are kept** in a `LateCallLog` (at most 16) that each stalls
  source added to the server empties into its next event. An application
  with no stalls source never reports them.
- **Tests** ([test_threading.cpp](../../tests/core/test_threading.cpp)): a
  blocking handler waits on a semaphore that the client releases only after
  it has Sonde's answer, so the tests don't depend on how long anything
  takes.

## Decisions as proposed

1. **The mechanism:** Sonde answers the call itself, from the worker thread.
   *Alternatives:*
   - progress notifications while the call runs: they need the client to have asked for
     them, the model may never see their text, and Claude Code treats them as a sign of
     life that keeps a call waiting longer (its limit is on "no response or progress");
   - a `timeoutMs` argument on every tool: the agent must expect the hang, and every
     tool's schema grows, against the tool list's budget;
   - stopping the handler: code running on the main thread can't be stopped from outside.
2. **The condition:** the main thread unresponsive for the limit while the call is in
   flight, not the call's own duration. *Alternative:* the call's duration (it would also
   end `state_wait` and `event_wait`, which wait on purpose).
3. **The default:** 30 seconds.
   *Alternatives:*
   - 10 seconds: an agent loses less, but more legitimate long calls are cut short on slow
     machines; walking a large scene took over 5 seconds on a Windows CI runner;
   - 5 seconds, the same as `guiResponseTimeout`;
   - 0, off by default: today's behaviour unless the application opts in.
4. **The late result:** dropped, and reported in the stalls event that ends the block.
   *Alternatives:*
   - a new event source for calls: one more thing to install and look for;
   - Sonde's own log: mixed with the application's log;
   - not reported at all.
5. **What the answer holds:** the stack samples, and what still answers meanwhile.
   *Alternative:* the bare fact, with `app_status` for the rest (one more call, while the
   client may be holding calls back).
6. **Cancel handlers run** when Sonde answers. *Alternative:* leave the handler alone
   (one that could stop wouldn't know to).
7. **Resource reads too,** the same way. *Alternative:* tool calls only.
8. **The release:** 1.9.0, since `ServerLimits` gains a member and the behaviour changes.
   *Alternative:* a patch release (1.8.1), as a fix for the field test's finding.

## Decisions

All eight settled as recommended (2026-12-05).

1. **The mechanism:** Sonde answers the call itself, from the worker thread.
2. **The condition:** the main thread unresponsive for the limit while the call is in
   flight.
3. **The default:** 30 seconds (`ServerLimits::blockedCallTimeout`; 0 waits forever).
4. **The late result:** dropped, and reported in the stalls event that ends the block.
5. **What the answer holds:** the stack samples, and what still answers meanwhile.
6. **Cancel handlers run** when Sonde answers.
7. **Resource reads too,** the same way.
8. **The release:** 1.9.0.

## Alternatives considered

- **Leave it, and warn in the guides and the agent-instructions template.** Agents don't
  read the guides (both field tests), and a warning doesn't help an agent whose
  reproduction step is the call that hangs.
- **Fail every call into the main thread fast once it's blocked, and answer nothing
  else.** That is what happens today to calls that arrive during the block. The call
  already inside it is the one that matters.

## References

- Design 0015, WorkerThread mode: the start limit, and why a started call can't be
  stopped.
- [The stream-player field test](../field-tests/stream-player.md): "Blocking: a call into
  a deadlock waits without limit".
