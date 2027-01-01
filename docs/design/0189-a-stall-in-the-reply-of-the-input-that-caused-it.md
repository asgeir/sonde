# 0189: A stall in the reply of the input that caused it

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Implemented in** | "Wait in an input's reply for the stall it caused (0189)" (2027-01-01) |
| **Updates** | [0131](0131-what-an-input-logged.md) (what an input logged) |
| **Related** | [0149](0149-smaller-stall-replies.md) (a stall in one line), [0116](0116-the-call-a-stall-was-in.md) (the call a stall was in), [0080](0080-what-a-stall-was.md) (what a stall was), [0172](0172-an-ongoing-stall-decided-when-sampled.md) (naming that outlasts a stall), [0092](0092-tools-that-do-what-they-say.md) (the settle time), [rough edges](../rough-edges.md#open) (2027-01-01) |

## Summary

An input's reply lists the events logged since the input began (0131), a stall among
them. A stall's event is written only on the stall detector's next tick once the sampler
has named its stack samples, so a stall the input itself caused can be written a moment
after the reply is built. The next input's reply then leaves it out as a stall that was
over before that input began. The agent is told of it in neither reply. This document has
the reply wait, for two ticks at most, while the `stalls` source still owes an event for a
stall that has ended; and if the wait runs out, the reply says a stall is still being
described and where its event will be.

## Motivation

**The rough edge of 2027-01-01** ([rough edges](../rough-edges.md#open)), found while
fixing the flaky `InputLogged.AStallOverBeforeTheClickIsLeftOut`: a button whose `clicked`
blocks the main thread for 400 ms, clicked with `input_click` on an idle macOS machine,
had no stall in the click's "Logged:" in about 1 run in 15.

**Reproduced** (2027-01-01, a spike kept off the branch): a test on `GuiTest` whose
button's `clicked` runs `QThread::msleep(400)`, clicked with `input_click`, then
`event_read {"sources": ["stalls"]}`, then a second click that doesn't block. In a Debug
build on macOS, offscreen, 40 runs in one process:

| | Runs |
|---|---|
| The stall in the first click's "Logged:" | 5 |
| Not there; its event in `event_read`, `insideCalls` naming `input_click` | 35 |
| The stall in the second click's "Logged:" | 0 |

In the 35 runs that missed it, the stall source found the stall's sample still being
named (`takeReady()` returned nothing, with `blockedMs` 329 to 347), and wrote the event
103 to 106 ms after the block ended: one tick later. The reply, built by the 100 ms settle
timer that started when the click was delivered, came first. In the 5 that had it, the
event was written at once. A Debug build names frames more slowly than the release build
the rough edge was seen with, which is why it missed far more often here.

**Why the sample is still being named.** The sampler takes its first sample of a stall
`threshold` after the last tick (250 ms with the standard tools), then one each second
(`StackSampler::Settings`). Naming a sample's frames takes tens of milliseconds, more in
a Debug build, and seconds on Windows when DbgHelp first loads a PDB. When the block ends
while a sample is being named, `StackSampler::takeStall()` returns nothing, and
`StallEventSourcePrivate::takeReady()` leaves the stall pending for a later tick. A block
that ends within the naming time after a sample, about 350 ms after the tick before it,
or a second after that, is the common case for a click that does a few hundred
milliseconds of work.

**Why the next reply leaves it out.** `stallBefore()` in `src/core/events.cpp` drops a
stall that began a tick or more before the input and lasted less than the time to it
("Leave a stall that was over before an input out of what it logged", 2026-12-19). The
click's stall is exactly that, seen from the next input.

**A second way to miss it,** found reading the code: when the block happens during the
settle time rather than during delivery (a queued call the click posted), the settle
timer and the stall detector's tick are both overdue when the block ends. Qt fires them in
order of when they were due; if the settle timer was due first, the reply is built before
the stall source has even seen its late tick, and nothing is pending yet.

**What it costs the agent.** 0131's motivation applies as it did then: a freeze during the
input matters as much as a log line, and an agent that reads a reply without it concludes
the click was quick. The event is in `event_read`, but only an agent that reads `stalls`
after every input finds it, which is what 0131 set out to spare.

**Goals:**
- A stall that ended during an input, or during its settle time, is in that input's
  reply, described as its event describes it.
- A reply with no stall pending takes no longer than now.
- When the event can't be had in time, the reply still says a stall happened.

**Non-goals:**
- A stall that begins after the reply is built, from work the input queued for later. It
  is the input's doing, but no reply waits for it; `settleMs` and `state_wait {"still":
  true}` are for that.
- Faster naming. Naming on the sampler thread is what keeps the application from waiting
  for it (0172); this design doesn't change when events are written.

## Prior art

### The MCP specification

Checked on 2027-01-01:

- **Tools** ([2026-07-28/server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)):
  nothing on a result reporting what happened around the call, and no timeout values;
  only that clients SHOULD implement timeouts for tool calls. The draft revision
  ([draft/server/tools](https://modelcontextprotocol.io/specification/draft/server/tools),
  [draft/changelog](https://modelcontextprotocol.io/specification/draft/changelog))
  changes only how `outputSchema` applies to errors. *Nothing to use;* a reply that takes
  up to 200 ms longer is well inside any client's timeout.
- **Progress** ([2026-07-28/basic/utilities/progress](https://modelcontextprotocol.io/specification/2026-07-28/basic/utilities/progress)):
  optional notifications against a client's progress token; the page says nothing of
  timeouts. *Not suitable:* a wait this short has no progress worth reporting.
- **The Events extension** ([SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415),
  Final, Beta): events by poll, push or webhook, with cursors. In the part of the SEP read
  (the page was cut off about two thirds through), nothing ties an event to the request
  that caused it, or delivers an event late for an earlier call. *Not suitable,* as 0131
  found: a subscription delivers events apart from the call. *Used,* as in 0131: the
  cursor, as the `sinceSequence` the reply names.
- **Tasks** ([SEP-2663](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2663),
  Beta, watched in `docs/research/mcp-seps-2026-12.md`): a request may answer with a
  handle the client polls. *Not suitable:* it would turn every input into a task for the
  sake of a wait of a tenth of a second.

### Elsewhere

- **Playwright MCP's `waitForCompletion()`**
  (`microsoft/playwright`, `packages/playwright-core/src/tools/backend/utils.ts`, read
  2027-01-01): an action's reply waits for the requests the action started, the page's
  load if one navigated, bounded at 5 s, then settles again before the snapshot. *Used*
  as the shape: the reply waits for what the input started and is known to be coming,
  not for a fixed time, with a bound.
- **Sonde's own scroll wait** (`finishWhenStill()` in `src/gui/inputtools.cpp`, 0092):
  after the settle time, the reply polls every 16 ms while a view still scrolls, for 3 s
  at most, and says how long it waited. *Used:* the stall wait joins it, in the same
  place.

## Decisions

### D1. How the reply gets a stall whose event isn't written yet

- **A (recommended): it waits for the event,** for a short bounded time (D3), when the
  `stalls` source owes one (D2). The reply then lists the event as it lists any other,
  the same line 0149 gives, with the same words as `event_read`. Only a reply with a
  stall pending waits, and that input has already cost the agent a quarter of a second
  or more.
- B: it lists the stall at once from what the source knows before naming: `blockedMs`,
  `beganAt` and the calls it was in. No wait. But whether it was a block or a delay, the
  event's level and its first words, is decided from the samples (0080): a 340 ms stall
  in the background may be timers held back, "nothing blocked it". The reply would say
  less, or say something the event then contradicts.
- C: the next input's reply keeps a stall whose `insideCalls` names an earlier input.
  No wait, but the agent hears of it an action late, beside the wrong input; there may
  be no next input, the agent having concluded the click was quick; and the next reply
  would have to know whether the earlier one listed it.
- D: the source writes the stall's event at once, without its stacks, and the stacks in
  a second event. Every stall becomes two events, which changes what scripts and agents
  counting `stalls` see (0061 made the ongoing event the only second one).

*Decided (2027-01-01):* A, as recommended.

### D2. What counts as a stall still owed

- **A (recommended): a stall the source holds pending, or a tick that is late past the
  threshold and not yet handled.** The first is the case reproduced. The second is a
  block during the settle time, whose late tick Qt hasn't fired yet when the settle timer
  fires (Motivation); `since.elapsed()` already measures it. Both are read on the
  server's thread, where the source lives (`ServerPrivate::startSampling` refuses
  another), from every `StallEventSource` the server has.
- B: only a stall the source holds pending. Simpler, and covers the case reproduced, but
  leaves the second way to miss it.
- C: always wait for one more tick after the settle time. No new query, but every reply
  takes up to 100 ms longer, stall or not.

*Decided (2027-01-01):* A, as recommended.

### D3. How long the reply waits

- **A (recommended): two ticks, 200 ms, past the point where it would have replied.**
  The sample being named when the block ends is written on the first tick after naming
  ends: 103 to 106 ms after the block ended in the spike, about 5 ms past the reply. Two
  ticks cover a sample that takes another tick to name, as on a loaded CI runner. It
  doesn't cover DbgHelp's first PDB load, which takes seconds; D4 is for that.
- B: one tick. Enough for every run of the spike, but a slower naming misses by a few
  milliseconds, as the settle time does now.
- C: until the event is written. Never misses, but a first PDB load on Windows would hold
  a click's reply for seconds.

*Decided (2027-01-01):* A, as recommended.

### D4. What the reply says when the wait runs out

- **A (recommended): one line for the stall still owed,** from what is known before
  naming, in words that don't claim a block: "Timers on the main thread came about 340 ms
  late during this input; its `stalls` event is still being written: event_wait
  {\"sources\": [\"stalls\"], \"sinceSequence\": N}." It counts in `logged`, since the
  event will be found from `sinceSequence`. The agent hears of it, and knows where to
  look, without a claim the samples may contradict.
- B: nothing, as now. The rare miss stays, and stays silent.
- C: the next reply keeps it (D1's C, as a fallback). Late, and beside the wrong input.

*Decided (2027-01-01):* A, as recommended. The reply shows the `event_wait` arguments as
plain JSON, ready to pass, not escaped as in the example above.

### D5. Which replies wait

- **A (recommended): every reply that lists what an input logged:** the input tools,
  the surface tools' inputs, `object_set` and `object_invoke` on an object in a window
  (0131). They share `Detail::InputEvents`, so they share the wait, and an agent sees the
  same rule wherever it acts.
- B: the input tools only. Fewer paths to change now, but a slow slot run by
  `object_invoke` is as likely to be missed.

*Decided (2027-01-01):* A, as recommended.

### D6. `settleMs: 0`

- **A (recommended): no wait; the D4 line instead.** An agent that asks for no settle
  time asks for the reply at once; the scroll wait is skipped for it too. D4's line still
  tells it a stall is owed.
- B: wait even so. The stall is always described, but the agent asked for speed.

*Decided (2027-01-01):* A, as recommended.

## Design

**What is owed.** `StallEventSourcePrivate` answers whether it owes an event: a stall in
`pending`, or `since.elapsed()` past `kTick` plus the effective threshold (a late tick not
yet handled). It also gives, for each, what the D4 line needs: `blockedMs` (for a late
tick not yet handled, `since.elapsed() - kTick`) and the calls it was in, from
`callRecords->during()`. `ServerPrivate` answers for all its `stalls` sources.

**The wait.** `Detail::InputEvents` gains a way to ask whether a stall is owed, through
the server it recorded (`record()` already finds it). Where a reply is built today it
first asks; while a stall is owed and less than 200 ms (`2 * kTick`) has passed since it
would have replied, it asks again 16 ms later, as the scroll wait does. In
`finishWhenStill()` the two waits are one: the reply goes when no view scrolls and no
stall is owed, or when its bound runs out; the scroll wait's 3 s bound is unchanged, and
the stall wait's 200 ms runs from the end of the settle time. `finishWithChanges()` and
the surface tools' inputs poll the same way. With `settleMs: 0` nothing waits.

**The reply.** `InputEvents::report()` lists the events as now. When a stall is still
owed once the wait is over, it adds the D4 line after them, counted in `logged`. A stall
the wait caught is listed by 0149's one-line form, which already names the input it was
inside ("Inside Sonde's `input_click` call").

**Time.** A reply with no stall owed takes as long as now: the check is a few reads on
the server's thread. A reply after a stall takes at most 200 ms more, about 5 ms in the
spike.

**`stallBefore()`** is unchanged. A stall the input caused is now in the input's own
reply, so the next reply is right to leave it out.

### Tests

- `InputLogged.AStallTheClickCausedIsInItsReply`: the spike's test, the button blocking
  for 400 ms; the reply lists the stall, and the next click's reply doesn't. It missed 35
  runs in 40 before the change.
- A stall still owed after the wait: a tests-only hook on the sampler that holds a sample
  in naming; the reply has the D4 line, counted in `logged`, with the `sinceSequence`
  where `event_wait` then finds the event.
- A block during the settle time (a `QTimer::singleShot(20, ...)` that blocks): the reply
  lists it.
- A click with no stall takes no longer than one with the change reverted: compared on
  the same machine, as AGENTS.md asks of a timing test. (Later counted instead of timed:
  see the implementation notes.)

## Alternatives considered

- **Lengthen the default settle time.** Every reply would take longer, and the miss
  would only move: a block that ends just before the new settle time is missed the same
  way.
- **Name samples on the main thread when a stall ends.** The event would be ready at
  once, but the application would wait for naming, which takes seconds with DbgHelp;
  0172 moved naming off the path that matters for the same reason.

## Implementation notes

In "Wait in an input's reply for the stall it caused (0189)" (2027-01-01):

- **"During this call", not "during this input".** `object_set` and `object_invoke`
  share the line (D5), and they aren't inputs.
- **The line's `sinceSequence` is the buffer's newest when the reply is built,** not
  where the input began, which the structured content's `sinceSequence` still gives:
  from there `event_wait` would return the first stall the reply already listed, not the
  one still owed.
- **A stall owed that ended before the input began** neither holds the reply nor gets a
  line, for the reason `stallBefore()` leaves its event out: it isn't the input's.
- **"Waited N ms for scrolling to stop"** counts the scroll wait only, now that the stall
  wait shares its loop in `finishWhenStill()`.
- **The tests' hooks.** `StackSampler::setSampleNamingDelayForTests()` holds a sample of
  the watched thread in naming; 0172's `setNamingDelayForTests()` delays only the other
  threads'. `InputEvents::stallWaitPolls()` counts the wait's polls, which are all it
  costs: `AClickWithNoStallTakesNoLonger` checks that a click whose reply names no stall
  made none.
- **Counted, not timed.** The test first compared the medians of seven clicks with the
  wait and seven without, within a tenth, and failed once while a GCC build loaded the
  machine (134 ms against 121). Not a stall it waited for: under 24 busy loops on 12
  cores, 84 clicks, none of whose replies named a stall, took 107 to 199 ms with the wait
  or without, and the medians crossed both ways. A single click varies by more than the
  margin; a poll of the wait is what it was there to find, and is counted now. Checked
  against a wait that polls with nothing owed: 8 polls, where 0 pass.
- **Each test checked against the code without its part.** With the wait off,
  `AStallTheClickCausedIsInItsReply` failed 8 runs in 10. `ABlockDuringTheSettleTimeIsInTheReply`
  passed without the late-tick check of D2 while it clicked with the default settle time,
  since the stalls source's tick is then nearly always due before the settle timer; it
  clicks with `settleMs: 10` instead, and without that check failed 10 runs in 10.
- **The sampler can miss a stall that follows another** (rough edges, 2027-01-01). Once
  it has sampled a stall, it sleeps until its next sample is due, a second after the
  last, and a stall that begins meanwhile isn't sampled until then: its event has no
  samples, and is written on the tick that sees it. Found because the test after a
  warm-up stall got no sample; the tests wait out that second. Not changed here.

## Open questions

- None.

## References

- `src/core/events.cpp`: `Detail::InputEvents::record()`, `report()`, `stallBefore()`,
  `shortLine()`.
- `src/core/stalleventsource.cpp`: the tick, `stallOf()`, `takeReady()`.
- `src/core/stacksampler.cpp`: `takeStall()`, the sampling loop and `m_inFlight`.
- `src/gui/inputtools.cpp`: `finishWhenStill()`, the settle time.
- `src/core/statetools.cpp`: `Detail::finishWithChanges()`.
- `src/core/surfacetools.cpp`: the surface inputs' reply.
- `tests/gui/test_inputlogged.cpp`: the tests of what an input logged.
- `tests/gui/test_inputstalls.cpp`: the tests of this design.
