# 0149: Smaller stall replies

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-22 |
| **Updated** | 2026-12-22 |
| **Updates** | [0085](0085-folding-qt-and-sonde-frames.md) (folding samples), [0131](0131-what-an-input-logged.md) (what an input logged) |
| **Updated by** | [0152](0152-a-stall-in-fewer-frames.md) (`app_status`'s recent stalls), [0200](0200-the-other-threads-of-a-stall-in-fewer-bytes.md) (the other threads) |
| **Implemented in** | "Make stall replies smaller (0149)" (2026-12-22) |
| **Related** | [0016](0016-main-thread-stack-samples.md) (stack samples), [0040](0040-what-the-model-sees.md) (what the model sees), [0061](0061-stalls-while-they-last-and-every-thread.md) (stalls while they last), [the tour runs](../field-tests/tour-runs.md#run-5-after-the-fixes), [rough edges](../rough-edges.md#open) (2026-12-22) |

## Summary

An agent that investigates one freeze reads the same stack samples up to four times, in
some 60 kB. Most of each sample is what the sample before it said. This design folds the
frames that a sample shares with the one before, lists a stall in an input's reply as one
line, leaves the stacks out of the text of `app_status`'s recent stalls, and lets `sonde
symbolize` name only the latest stall. No field is removed.

## Motivation

In both of the last two tour runs, stalls were the largest replies, and in run 5 the
guide put them first among what hindered it. Its chapter 9 has one freeze of 1.2 s,
sampled 11 times:

| Reply, run 5 (Linux) | Characters |
|---|---|
| `input_click`, which caused the stall and lists it under "Logged:" | 9,917 |
| `event_wait` for the stall | 21,375 |
| `app_status`, in a later freeze, with the stall in `recentStalls` | 23,825 |
| `sonde symbolize`, cut at 60 lines by the guide | 7,799 |

The first three are a third of all the text the tools answered with in the run.

**Where it goes.** The event is 21.3 kB: `message` 7.1 kB, and `data` 14.1 kB, of which
the samples are 13.0 kB. Each sample has 58 to 64 frames, 31 to 37 entries once library
frames are folded (0047, 0085). The thread was in one function throughout, so the samples
differ in their top few frames and repeat the rest: the way down through the click, Qt's
event delivery, and Sonde's own call. 0085 merges a sample only when it is wholly the same
as the one before, and here none was.

**On Linux it is worse,** because the application's own frames, and Sonde's in it, have no
names there, so 0085's folding of Sonde's frames can't recognise them.

The same freeze on macOS, a debug build, is 16.9 kB from `event_wait`, 17.2 kB from
`app_status` and 7.3 kB from the click (2026-12-22).

## Goals and non-goals

- An agent that follows chapter 9 reads each fact about a stall about once.
- What answers the question, the frames at the top and the way to them, stays.
- 1.x: no field, argument or option is removed, and every frame that was in the data can
  still be found in it.
- *Not here:* fewer samples, or naming the application's frames on Linux in the
  application (0016's phase 2).

## Prior art

**The MCP specification** (the draft revision, read on 2026-12-22):
- [Tools, structured content](https://modelcontextprotocol.io/specification/draft/server/tools#structured-content):
  a tool that returns structured content should also return it serialised in a text block.
  It says nothing of size, or of a short and a long form. *Not suitable:* nothing to use.
- [SEP-2200](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2200),
  which parts of a result the model sees: closed, not merged
  ([our survey](../research/mcp-seps-2026-12.md)). So what is sent is what is paid for,
  as 0040 found.

**Elsewhere:**
- [Java's `Throwable.printStackTrace()`](https://docs.oracle.com/en/java/javase/21/docs/api/java.base/java/lang/Throwable.html):
  a cause's trace ends in `... 3 more`, for the frames it has in common with the trace
  around it. *Used:* D1 is this, between a sample and the one before.
- [Python's `traceback`](https://docs.python.org/3/library/traceback.html): since 3.6, long
  runs of a repeated frame are abbreviated. *Used already,* in 0085's `repeats`, for whole
  samples.

## Decisions

### D1. The frames a sample shares with the one before

- **A (recommended): fold them in the event itself, so in both the data and the text.** A
  sample keeps the frames above the shared part, and then has one entry,
  `{"folded": 56, "asBefore": true}`, shown as `... 56 frames as before`. An entry with
  `folded` is what 0047 already puts in place of frames, so a reader of the data knows it;
  `asBefore` is new. The first sample is whole, so every frame is still in the event.
  Measured on run 5's stall: the samples from 13.0 to 3.2 kB, the text from 6.9 to 2.1 kB.
  The cost: a script that wants one sample's whole stack follows it back through the
  samples before.
- B: in the text only. The data stays whole for scripts, and stays the larger part: 13 kB.
- C: fewer samples, such as the first and the last. Smaller still, but the samples between
  them say where the time went.

*Decided (2026-12-22):* A, as recommended.

### D2. A tool's reply has the stacks twice, as text and as data

`event_wait` and `event_read` give an event's `message`, with the stacks as text, and its
`data`, with the same stacks as JSON.

- **A (recommended): keep both.** After D1 the text is 2 kB of 7. It is the form a model
  reads easily; the data has the modules and build IDs that `sonde symbolize` needs, and
  1.x keeps it.
- B: only the first line of the message, with the stacks in the data. Saves 2 to 3 kB more,
  but the model then has to look up each frame's module by its index.
- C: the text only, and the samples left out of the data. Saves the most, but removes what
  the guide says is there, and what scripts and `sonde symbolize FILE` read.

*Decided (2026-12-22):* A, as recommended.

### D3. `app_status`'s recent stalls

`recentStalls` repeats the last three stalls in full, in every call. An agent mostly calls
`app_status` to learn whether the application is frozen now.

- **A (recommended): keep each stall's data, and leave the stacks out of its `message`.**
  The message is then its first line and the calls it was in. `sonde symbolize`, of this
  version or an older one, reads the data as before. With D1, run 5's stall is some 4.5 kB
  there instead of 21.3. The stall in progress, `currentStall`, is as now, with D1.
- B: also leave `samples` out of the data, and have `sonde symbolize` ask `event_read`
  instead. About 1 kB for each stall, but it takes away what the guide documents, and an
  older `sonde` would find no samples in a newer application.
- C: as it is, with D1 only: some 6.7 kB for each stall.

*Decided (2026-12-22):* A, as recommended.

### D4. A stall in an input's reply

0131 decided one line for each event. A stall's message has many lines, and they all
appear: 7 kB after the click, before the agent has asked for anything.

- **A (recommended): its first line, the call it was in, and how to get the rest:**

  ```
  Logged:
    #103 warning stalls: The main thread was blocked for about 1209 ms; 11 stack sample(s): event_read {"sources": ["stalls"], "sinceSequence": 102}. Inside Sonde's `input_click` call.
  ```

  A stall that matters costs one more call.
- B: the same, with the first sample's stack: about 1 kB, and the extra call is often not
  needed. But the first sample is only where the thread was then, and most stalls in an
  input's reply are short ones that the agent isn't looking for.
- C: the whole text, with D1's folding: 2 to 3 kB in run 5.

*Decided (2026-12-22):* A, as recommended.

### D5. One stall from `sonde symbolize`

With no argument, it names the stall in progress and the recent ones, up to four.

- **A (recommended): a new option, `--last`:** only the stall in progress, or else the
  newest. That is the one an agent has just caused.
- B: `--stall N`, by the event's number. Exact, but the number has to be found first, and
  `app_status` has only the last three.
- C: make the latest the default. The shortest to use, but a script that reads them all
  with `--json` would lose some, which 1.x doesn't allow.

*Decided (2026-12-22):* A, as recommended.

### D6. Folding again once frames have names

On Linux, `sonde symbolize` gives names to frames that the application couldn't fold,
because it didn't know them: Sonde's own, the standard library's, and Qt's templates, whose
names run to 200 characters and more.

- **A (recommended): fold the text again after naming,** by the same rule (0085). `--json`
  keeps every frame, named.
- B: leave them. Sonde's frames and `QtPrivate::FunctorCall` are then most of the first
  sample.

*Decided (2026-12-22):* A, as recommended.

## Design

As decided:

1. **Folding (D1).** When the sampler adds a sample, it compares its frames with those of
   the sample before, from the bottom, and folds the run they share if that is two frames
   or more. A stack may be cut at the most frames a sample takes, so that two samples of
   the same place end at different frames: run 5 had one. So the run is shared if it
   reaches the bottom of either. The comparison uses the frames as taken, by module and
   offset, before any folding, so the sampler keeps the last sample's.
2. **The text** shows the entry as `... 56 frames as before`. A sample wholly the same is
   still merged by 0085.
3. **The event's schema** gains `asBefore` on a frame.
4. **`app_status`** takes the first line and the calls of each recent stall's message.
   For that the source keeps the two parts apart, instead of the message being cut at its
   first line break.
5. **An input's reply** uses the same short form, with the pointer.
6. **`sonde symbolize`** gets `--last`, and folds its text after naming.
7. **The guide** ([stack samples](../guide/tools.md#where-the-main-thread-was-stack-samples))
   shows the new form, and `TOUR.md`'s chapter 9 uses `--last`.

What run 5's chapter 9 would then cost, worked out by applying the folding to its records:

| Reply | Run 5 | With this design, about |
|---|---|---|
| `input_click` | 9.9 kB | 3 kB |
| `event_wait` | 21.4 kB | 7 kB |
| `app_status` | 23.8 kB | 7 kB |

The same stall on macOS shrinks less, from 16.9 to some 10 kB in `event_wait`: its frames
have names, and its samples differ more.

## Alternatives considered

- **An argument that chooses short or full,** on `event_read`, `event_wait` and
  `app_status`. The tool list has almost none of its budget left, and an agent learns that
  it wanted the short form only after it has paid for the long one.
- **Remembering which stalls a session has been given,** and leaving them out later. The
  same call would answer differently, depending on what came before it.
- **Cutting every stack at Sonde's own call.** With what the thread was doing known from
  `insideCalls`, the frames below the call's handler say nothing. On Linux it would need
  the stack's depth at the call, noted at each call. D1 leaves them in the first sample
  only, some 20 lines, so it can wait.

## Implementation notes

All in "Make stall replies smaller (0149)" (2026-12-22). What the design doesn't say, or what differs:

- **A stack that was cut is compared as far as it is known.** D1 compares a sample with
  the frames of the one before, as taken. On macOS, where the tour's stacks are deeper than
  the 64 frames a sample takes, how many are cut changes from sample to sample, so the
  frames below the cut came back each time the next stack was less deep. The sampler now
  keeps, below a cut stack, the frames known from the samples before, and compares with
  that. So "as before" can mean an earlier sample than the one just before.
- **Not after a waiting sample.** One that shows the thread waiting in its event loop is one
  line in the text, without its frames, so the sample after it is whole.
- **The message's stacks are found, not kept apart.** The design's sketch has the source
  keep the message's two parts. Instead, `withoutStacks()` makes the stacks' text from the
  event's data again and takes that out of the message, so that nothing is added to the
  event; a message that doesn't have it is left as it is. The other threads' stacks, in a
  stall that was reported while it lasted, go the same way.
- **A crash's stack isn't folded after naming** (D6): it is one stack, read once.
- **Measured** in the tour's chapter 9 with `--json`, against the design's figures. On
  Linux, in two runs, since the samples differ each time: the click 9.9 kB, now 0.7;
  `event_wait` 21.4, now 6.7 and 8.3; `app_status` 23.8, now 6.9 and 8.1 (with a stall in
  progress too); `sonde symbolize --last` prints 3.2 and 3.3 kB. On macOS, in one run: the
  click 7.3, now 0.7; `event_wait` 16.9, now 8.9; `app_status` 17.2, now 6.4; `symbolize`
  6.1, now 2.9.

## Open questions

- Whether the other threads of a stall that lasts (0061) are worth folding too. They are
  sampled once, so D1 does nothing for them.
- The next tour run says whether agents find their way with the short lines.

## References

- `src/core/stacksampler.cpp` (`addSample`, `appendSample`), `src/core/stackcapture.cpp`
  (`foldLibraryFrames`, `formatSamples`), `src/core/stalleventsource.cpp`,
  `src/core/server.cpp` (`recentStalls`), `src/core/events.cpp` (`InputEvents::report`),
  `tools/cli/symbolize.cpp`
- [Tour runs](../field-tests/tour-runs.md)
