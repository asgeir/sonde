# 0080: What a stall was, from its samples

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Take a stall's level from its stack samples (0080)" (2026-12-09) |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-13 |
| **Related** | [0005](0005-events.md) (events and their levels), [0013](0013-models-state-and-layout.md) (stalls in the background marked), [0016](0016-main-thread-stack-samples.md) (stack samples), [0061](0061-stalls-while-they-last-and-every-thread.md) (ongoing stalls, `idleIn()`), [0079](0079-activating-a-window-inside-qt.md) (input from the background) |

## Summary

A `stalls` event's level depends only on whether the application was in
the background. In the background, every stall is `info`, with a note that
it "may not be a real block", because the system may delay a background
application's timers. The tour trial run showed a real one-second block
reported that way, though its stack samples showed the main thread busy
in the application's own code.

This design proposes deciding from the main thread's stack samples, when
there are any. A sample in real code means a real block: `warning`, with no
note, in the background too. If every sample shows the thread waiting in
its event loop, nothing blocked it; the system held its timers back. That
is `info`, in the foreground too, and says so. With no samples to go by,
the background rule stays as it is.

## Motivation

**The tour trial run** (finding 2 of its triage, 2026-12-08). Chapter 9 has
the agent arm the stall detector, then click "Process all", which blocks
the main thread for about a second on purpose. The person was typing to the
agent in another window, so the application was in the background. The
event came at `info`, saying "this may not be a real block", while its
samples named `TourWindow::processAll`. The user agent took the note at its
word and doubted the stall.

**Agents act from the background.** Since 0079, an agent's input reaches
the application while it is in the background, as it nearly always is when
an agent drives it. So the background note is on nearly every stall an
agent causes, and nearly always wrong for them.

**What the samples already say.** While the main thread is blocked past
the threshold, Sonde's sampler takes a sample of its stack, then one a
second (0016). Design 0061 added `idleIn()`, which tells from a thread's
frames whether it is waiting in an event loop or a thread pool, and folds
such threads in the ongoing event. The main thread's samples go through no
such check. When the system delays a waiting application's timers, the
main thread's samples show it in the event loop's wait. When the
application blocks it, they show the application's code.

**The catch: folding.** A sample is folded before it is stored: library
frames below the top five become one `{"folded": n}` entry. On macOS the
event loop's frame (`QCocoaEventDispatcher::processEvents`) is a dozen
frames below the top (`mach_msg2_trap` up through `CFRunLoopRunSpecific` and
`NSApplication`), so it is folded away. The check has to run on the
sample before it is folded, as `sampleOtherThreads()` already does for the
other threads.

## The MCP specification

Checked on 2026-12-09, from the survey
([docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)) and
the specification:
- **Logging** ([2025-11-25, utilities/logging](https://modelcontextprotocol.io/specification/2025-11-25/server/utilities/logging)):
  `notifications/message` carries an RFC 5424 level, which is what a
  `stalls` event's level becomes. Deprecated by
  [SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577),
  but the level carries over into the Events extension (0075). Verdict: use
  the level as it is; this design only chooses it better.
- **The Events extension** (0075): events have a level and free-form data.
  Nothing in it, nor in any SEP in the survey, describes a stall, a hang or
  a delayed timer. Verdict: nothing to adopt; the new data fields are
  Sonde's own, in the event's data schema.

## Design

### 1. Each sample says whether the thread was waiting

The sampler runs `idleIn()` on each main-thread sample before folding it,
and adds `"idle": "event loop"` (or `"thread pool"`, which can't happen on
the main thread but costs nothing) to the sample when it is waiting. The
other threads' entries already have this field. `formatSamples()` marks such
a sample "(waiting in the event loop)" instead of listing frames that say
nothing.

### 2. What the stall was

When the stall ends, Sonde sorts it by its main-thread samples:

| Samples | The stall was | Level | Message |
|---|---|---|---|
| At least one not waiting | **a block** | `warning` | "The main thread was blocked for about 1840 ms", with no background note |
| Every one waiting (at least one) | **a delay** | `info` | "The main thread waited about 1840 ms for its timers: it was idle in its event loop, so the system held them back (App Nap, timer coalescing, or a paused process); nothing blocked it" |
| None to go by | unknown | as today | as today: `info` with the note in the background, `warning` in the foreground |

**A sample at the very end doesn't count as waiting.** A block that ends
returns to the event loop, and the overdue tick is dispatched a moment
later. A sample in that moment shows the thread waiting, although it was
blocked until just before. So a waiting sample taken in the stall's last
100 ms (one tick) is left out. A busy sample always counts.

"None to go by" covers: sampling turned off (`Server::setStackSampling`,
or no server), a stall too short for a sample (the first comes at the
threshold), a sample that failed, and frames without names (Qt on Windows
without its PDBs), where `idleIn()` can't tell.

### 3. The data

- `"delayed": true` on a delay. Absent otherwise.
- `"background"` stays, with its meaning unchanged: the application was in
  the background. A block in the background has `"background": true` and
  no note.
- `"blockedMs"` keeps its name on a delay, though nothing blocked the thread:
  it is how late the tick came, and scripts such as `stress.js` sum it.
  Its schema description says so.

### 4. Ongoing stalls

The event sent while a stall still lasts (0061) is `warning` today, always.
It gets the same sorting from the samples so far: a delay of more than two
seconds is possible under App Nap. Its message then says "The main thread
has waited 2.0 s for its timers, and still does". Its other threads are
sampled either way.

### 5. Elsewhere

- **`sonde symbolize`** titles a delay "Stall #7, 12:00, timers delayed
  about 900 ms" instead of "blocked for".
- **tools.md** ("Events", and "Where the main thread was"): the level rule,
  the table above in prose, and the sample's `idle` field.
- **TOUR.md** chapter 9: nothing to change; its stall now comes as a
  warning.
- **`setBackgroundCheck()`** keeps its meaning. Its documentation says it
  decides only when the samples can't.

### Tests

- **The sorting**, as a function of the samples, the stall's length and
  the background flag, on frames recorded on macOS, Linux and Windows:
  busy, waiting, waiting in the last tick, mixed, none, unnamed.
- **A real block in the background:** `setBackgroundCheck` returning true,
  sampling on, a 600 ms busy loop on the main thread: `warning`, no note,
  `"background": true`, a sample without `idle`. This is the trial run's
  case, and fails today.
- **No samples:** sampling off, background: `info` with the note, as today
  (`StallsInTheBackgroundAreMarked` keeps passing).
- **A real delay** can't be made on demand in a unit test: nothing makes
  the system hold a waiting thread's timers back. To be checked by hand on
  macOS (an App-Napped application); see the implementation notes.

## Decisions

Each with a recommendation first. All six recommendations were accepted on 2026-12-09.

### 1. What decides the level

- **Recommended: the main thread's samples, then the background flag** when
  there are none. The samples are evidence of what the thread did; the
  background flag is only a reason it might have been delayed.
- *The background flag only, with the note reworded* ("check the samples"):
  no code, but every stall an agent causes still comes as `info`, which
  `event_wait` with a `minLevel` of `warning` misses.
- *Always `warning`:* simple, but App Nap delays of several seconds would be
  reported as freezes, which 0013 fixed.

### 2. A mix of busy and waiting samples

- **Recommended: a block.** Something blocked the thread for at least part
  of the stall; the waiting samples were before it began or after it ended.
- *Report the busy part only* (from the samples' times): a guess, since
  samples are a second apart.

### 3. A delay in the foreground

- **Recommended: `info`, as a delay, wherever it happens.** A waiting main
  thread with a late tick means the system didn't run the process: sleep,
  a paused process, a busy machine. That isn't the application's freeze.
- *Only in the background:* keeps today's behaviour in the foreground, but
  calls a delay a block because of where the window was.

### 4. The waiting sample at the end

- **Recommended: leave out a waiting sample taken in the stall's last tick.**
  Without it, a block just over the threshold whose one sample lands as it
  ends is called a delay, which is the trial run's mistake the other way.
- *Count every sample:* simpler, and wrong in that race.

### 5. How the data says it

- **Recommended: `"delayed": true` on the event, and `"idle"` on each
  waiting sample,** as the other threads have it. `blockedMs` and
  `background` keep their names and meanings (1.x).
- *A `"kind": "block" | "delay" | "unknown"` field:* tidier, but a third
  value that means "as before" is noise in every event.
- *Rename `blockedMs` for a delay:* breaks scripts that read it.

### 6. Ongoing events too

- **Recommended: yes,** by the same rule, so an ongoing delay isn't a
  warning that the final event then takes back.
- *Leave them at `warning`:* they come only after two seconds, which App
  Nap can reach.

## Alternatives considered

- **Ask the system whether it delayed the timers.** macOS has no public
  "was App-Napped" query for the process itself; `NSProcessInfo`'s
  activity API prevents App Nap but doesn't report it. Linux and Windows
  coalesce timers without telling. The stack is the evidence that works on
  every platform.
- **Turn App Nap off** while the server listens
  (`beginActivityWithOptions`): changes the application's power use behind
  its back, and does nothing for coalescing elsewhere.
- **Measure CPU time** of the main thread during the stall: a block on a
  lock or I/O uses none either, so it can't tell a delay from a wait on a
  mutex. The samples can.

## Implementation notes

Implemented on 2026-12-09, in `src/core/stackcapture.cpp` (`sampleKind`),
`stacksampler.cpp` (`addSample`, `kindOf`) and `stalleventsource.cpp` (`describe`).

- **`idleIn()` missed the macOS GUI main thread.** A probe on 2026-12-09 sampled an idle
  `QGuiApplication`'s main thread: it waits in `QCocoaEventDispatcher::processEvents`,
  under `-[NSApplication run]`, not in a `QEventDispatcher...` frame. `idleIn()` now takes
  any `...EventDispatcher...::processEvents` as the event loop. This also changes the
  other threads' folding in an ongoing stall, for a thread with a dispatcher of another
  name.
- **A sample is busy** only when it has a named C++ function that isn't a wait. Frames
  without names, or only C and Objective-C ones, tell nothing: `SampleKind::Unknown`. On
  Linux the application's own frames have no names, but the Qt frames below them do, so a
  block in the application's code is still busy.
- **The stall's message is written once its samples are in** (`describe()`, from
  `takeReady()`), since the kind depends on them; `stallOf()` keeps the facts.
- **`app_freeze`** is always a block, whatever its samples show.
- **Not checked by hand:** a real delay. The tour application, hidden and idle for four
  minutes on macOS 26, had no App Nap delays at all, so no delay could be caught. The
  waiting case is tested on the recorded frames from the probe. A real block from the
  background (the tour's "Process all") came at `warning`, with nine busy samples.

## Open questions

- **Windows without Qt's PDBs:** Qt's frames have no names, so `idleIn()`
  can't tell and every stall falls back to the background rule. How often
  that is the case in practice, a Windows field run would tell.

## References

- The tour trial run's triage, finding 2 (2026-12-08, private notes).
- `src/core/stalleventsource.cpp` (`stallOf`, `ongoingEvent`),
  `src/core/stacksampler.cpp`, `src/core/stackcapture.cpp` (`idleIn`,
  `foldLibraryFrames`), `tools/cli/symbolize.cpp`.
