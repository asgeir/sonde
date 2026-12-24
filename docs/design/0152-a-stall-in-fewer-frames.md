# 0152: A stall in fewer frames, and once

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-24 |
| **Updated** | 2026-12-24 |
| **Updates** | [0149](0149-smaller-stall-replies.md) (`app_status`'s recent stalls), [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) (the top five frames) |
| **Implemented in** | "Keep two library frames above the application's, and one stall's stacks (0152)", "Name what the application called in a deep stack too (0152)" (2026-12-24) |
| **Related** | [0085](0085-folding-qt-and-sonde-frames.md) (folding Qt's templates), [0150](0150-the-code-behind-an-event.md) (names on Linux), [tour run 7](../field-tests/tour-runs.md#run-7-1240), [rough edges](../rough-edges.md#open) (2026-12-24) |

## Summary

`app_status` repeats the stacks of up to three earlier stalls in every reply, and a sample
begins with up to five library frames that seldom say more than two of them would. This
design gives the stacks of one stall in `app_status`, and keeps two library frames above the
application's own function: where the thread was, and what the application had called.

## Motivation

0149 made stall replies smaller. Then 0150 gave the application's frames their names on
Linux, and they grew again. Chapter 9 of tour run 7 has one stall of 1.2 s, sampled every
100 ms after `app_stall_arm`, in a debug build:

| Reply, run 7 (Linux) | Bytes | Of which |
|---|---|---|
| `event_wait` for the stall | 11,287 | `message` 3,916, `data` 7,182 (samples 5,812, modules 1,209) |
| `app_status`, in the next freeze | 11,805 | `recentStalls` 10,106, the stall in progress 1,510 |

**Earlier stalls.** The guide called `app_status` to learn about the freeze it was in. Of
the reply, 86% was two stalls that were over, and it had just read the larger with
`event_wait`.

**The top frames.** This is the top of the first sample:

```
std::remove_reference<long long&>::type&& std::move<long long&>(…)  (sonde-tour)
std::enable_if<…>::type std::swap<long long>(…)  (sonde-tour)
QArrayDataPointer<QString>::swap(…)  (sonde-tour)
QArrayDataPointer<QString>::reallocateAndGrow(…)  (sonde-tour)
QArrayDataPointer<QString>::detach(…)  (sonde-tour)
... 2 frames in sonde-tour
prepareBatch(…)  (sonde-tour)
```

The five frames kept are Qt's and the standard library's templates. The frame that would
explain them, the function of `QList` that `prepareBatch()` called, is one of the two that
are folded.

**What isn't a problem:** a stall that nobody armed. It is sampled once a second, so the
same stall is one sample and 3 kB.

## Goals and non-goals

- `app_status` answers "is it frozen, and where" without repeating what is over.
- A sample still says where the thread was, what the application called, and from where.
- 1.x: no field is renamed or removed from the schema, and `sonde symbolize` of any 1.x
  version works with any 1.x application.
- *Not here:* fewer samples, and an event's own stack (0150), which is given only when
  asked for.

## Prior art

**The MCP specification** (the draft revision, read on 2026-12-24):
- [Tools, structured content](https://modelcontextprotocol.io/specification/draft/server/tools#structured-content):
  as 0149 found, a tool that returns structured content should also return it as text, with
  nothing on size. *Not suitable:* nothing to use.
- [SEP-2200](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2200),
  which parts of a result the model sees: still closed, not merged. A search of the
  proposals for result size, verbosity and truncation found no other.

**In Sonde:** `sonde symbolize --last` (0149) already takes "the stall in progress, or else
the newest" as the one an agent means. *Used* in D1.

## Decisions

### D1. The stalls that are over, in `app_status`

- **A (recommended): the stacks of one stall only:** the one in progress, or else the
  newest. Each other entry of `recentStalls` keeps its number, time, length and calls, and
  leaves out `samples` and `modules`; its message says how to get them, as an input's reply
  does (0149, D4). Run 7's reply would be 3.1 kB, with D2 or without. `sonde symbolize`, which
  names all of them, gets the rest from `event_read`, which every version has.
  The cost: an older `sonde symbolize` without `--last` names one stall of a newer
  application, not up to four. With `--last` it works as before.
- B: no stacks of any stall that is over. The simplest rule, and the smallest reply when
  nothing is in progress: 1.7 kB, instead of 6.2 with D2. But an older `sonde symbolize` would then
  say that no stall was sampled, which is wrong.
- C: as it is, with D2 only: about 9.2 kB.

*Decided (2026-12-24):* A, as recommended.

### D2. The library frames above the application's function

Now the top five frames are kept, whatever they are.

- **A (recommended): two, when the application's function is near:** the top frame, which
  is where the thread was, and the one that the application's function called. Those between
  are folded, as other library frames are. The sample above becomes:

  ```
  std::remove_reference<long long&>::type&& std::move<long long&>(…)  (sonde-tour)
  ... 5 frames in sonde-tour
  QList<QString>::…  (sonde-tour)
  prepareBatch(…)  (sonde-tour)
  ```

  "Near" is within the top 16 frames. If it is further down, the top five stay as now: when
  Qt paints for a second, the only function of the application's may be `main()`, and the
  top frames are all there is to say what Qt was doing.
  Run 7's event would be some 7.2 kB instead of 11.3; the same stall on macOS some 8.4
  instead of 9.6, since its frames differ more below.
  The cost: the names of the frames between are gone from the data too, as those of other
  folded frames are.
- B: the same, but in the text only. The data keeps five, and stays the larger part: some
  9.7 kB.
- C: the frame that was called only. The smallest, some 6.4 kB, but `QMutex::lock()` or
  `QFile::read()` without the frame at the top doesn't say whether the thread was waiting
  or working.
- D: three frames from the top. Simple, some 9.7 kB, and still not the one that matters.

*Decided (2026-12-24):* A, as recommended.

### D3. The stacks in both the message and the data

0149's D2 kept both, and run 7's guide names it again.

- **A (recommended): keep both.** With D2 the text is 2.2 kB of 7.2. It is what a model
  reads; the data is what `sonde symbolize` and scripts read, and 1.x keeps it.
- B: only the message's first lines, with a pointer to the data. Saves the 2.2 kB, but the
  model then reads frames whose module is a number to look up.

*Decided (2026-12-24):* A, as recommended.

## Design

As decided:

1. **Folding (D2).** `foldLibraryFrames()` takes how the top is kept. For stall samples, if
   the first frame that isn't a library's is within the top 16, the frames above it are
   folded but for the first and the last. An event's own stack (0150) keeps five.
2. **`sonde symbolize`** folds by the same rule after naming (0149, D6), so a stripped
   build's samples end up the same.
3. **`app_status` (D1)** adds `samples` and `modules` to an entry of `recentStalls` only if
   no stall is in progress and it is the newest. The other entries' messages end with the
   `event_read` call for that stall.
4. **`sonde symbolize`** without `--last` or a file reads the stall in progress from
   `app_status`, and the last three from `event_read`.
5. **The guide** ([stack samples](../guide/tools.md#where-the-main-thread-was-stack-samples))
   says both, and shows a sample folded so.

| Reply | Run 7 | With this design, about |
|---|---|---|
| `event_wait` | 11.3 kB | 7.2 kB |
| `app_status`, with a stall in progress | 11.8 kB | 3.1 kB |
| `app_status`, with none | 10.4 kB | 6.2 kB |

Worked out by applying the folding to run 7's records. They have already lost the names of
some frames, so the frame that was called is counted there at the size of a folded entry.

## Alternatives considered

- **An argument to `app_status` that asks for the stacks.** The tool list has almost none
  of its budget left, and `event_read` already gives them.
- **Shorter names,** with a template's arguments left out of the text. After D2 it saves
  about 0.1 kB.
- **Leaving out what the session has read.** Rejected in 0149: the same call would answer
  differently.

## Implementation notes

All in "Keep two library frames above the application's, and one stall's stacks (0152)"
(2026-12-24). What the design doesn't say, or what differs:

- **16 frames is right for "near".** A program that stalled in 24 ways, in debug builds on
  Linux (Qt 6.8, GCC) and macOS (Qt 6.12, Clang), was sampled 40 times in each. Waiting for
  a lock, a process or a semaphore, and reading a file, are at most 10 frames deep; sorting,
  containers, JSON and regular expressions mostly 4 to 13, with a few samples past 16; laying
  out widgets, `QWidget::grab()` and JavaScript are often deeper, and keep their top five.
- **The search stops at the event loop,** as 0150's does. When Qt blocks in the event loop
  itself, `main()` can be among the top 16, and it called nothing that matters.
- **`QString` is Qt's.** 0085 folds the members of Qt's class templates in the
  application's module, and leaves other `Q` classes alone, as the application may have its
  own. So `QString::~QString()` was taken for the application's function. Classes that every
  Qt application has, and so can't define itself, are now folded too, in every stack, and so
  are Qt's `qt_` helpers and `operator new`. For
  another `Q` class, the search prefers a function that isn't of one, as 0150 does, and the
  frame is kept.
- **The frames below a shared run are folded.** 0149 left them as they were, when the sample
  before was cut higher up: up to ten lines of the event loop on macOS.
- **The newest stall with samples** is the one whose stacks `app_status` has, so that `sonde
  symbolize --last` of an older version finds the same stall as before. The other threads'
  stacks (0061) are left out with the samples.
- **Measured** in the tour's chapter 9, with `--json`, on the same day before and after:

  | Reply | Linux, before | Linux, now | macOS, before | macOS, now |
  |---|---|---|---|---|
  | `event_read`, the stall | 6.5 to 9.8 kB | 6.0 to 6.9 kB | 10.1 kB | 7.3 kB |
  | `app_status`, in the freeze after it | 6.8 to 8.8 kB | 2.8 kB | not measured | 4.1 kB |
  | `app_status`, after both | 12.1 to 14.2 kB | 3.1 kB | not measured | 4.3 kB |

  Four runs each on Linux, one on macOS. The stall's size depends on where the samples land,
  so the event shrinks by less than was worked out from run 7, which was a large one. It no
  longer has the largest sizes.

In "Name what the application called in a deep stack too (0152)" (2026-12-24), after a look
at the replies:

- **Further down than 16 frames, the frame that the application called is kept too,** beside
  the top five. This was the open question here, and the maintainer decided it: one line more
  says `QWidget::grab()` or `QJSValue::call()`.
- **An application's own `notify()` isn't the function to look for,** as in 0150: it is under
  every event, and the frames above it were lost.
- **More library code is known for what it is,** in every stack that is folded, and where 0150
  looks for the code behind an event: what Homebrew and MacPorts install, the `Qt::`
  namespace, names that start with `__`, and operators and `qHash()` that take none of the
  application's types. A function without a name is taken for the application's only if no
  other near it is.
- **Measured** with the 24 stalls: the frame that the application called was in 790 of 952
  samples on macOS and 800 of 905 on Linux with only the first two changes, and then in 916 of
  940 and 875 of 894. Most of the others are in a class of the program's own, which is right.

## Open questions

None.

## References

- `src/core/stackcapture.cpp` (`foldLibraryFrames`), `src/core/stacksampler.cpp`,
  `src/core/server.cpp` (`recentStalls`), `tools/cli/symbolize.cpp`
- [Tour runs](../field-tests/tour-runs.md#run-7-1240)
