# 0085: Folding Qt's templates and Sonde's own frames

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Implement five fixes from the tour's trial run (0082-0086)" (2026-12-09) |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-13 |
| **Updated by** | [0149](0149-smaller-stall-replies.md) (frames shared with the sample before) |
| **Updates** | [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) (folding library frames) |
| **Related** | [0016](0016-main-thread-stack-samples.md) (stack samples), [0061](0061-stalls-while-they-last-and-every-thread.md) (every thread's stack), [0076](0076-the-tour-with-an-agent-as-the-user.md) (the tour trial run), [0080](0080-what-a-stall-was.md) (what a stall was) |

## Summary

A stall event's stack samples are large: one 1.1 s stall in the tour, with sampling
armed, is a 68 KB event. Library frames are already folded (0047), on the main thread as
on the others. What isn't folded is Qt's inline code, compiled into the application's
own binary: `QtPrivate::FunctorCall<…>`, `QArrayDataPointer<char16_t>::~…`, each name
hundreds of characters long. Sonde's own frames, from the tool call that caused the
stall, aren't folded either. This document folds both by name, as the C++ standard
library's frames already are. It also merges a run of identical samples into one entry
with a count. The event's shape stays as it is, apart from one optional field.

## Motivation

The tour's trial run (0076) reported a 131 KB `event_wait` answer for one 1.2 s stall. The
triage put this down to main-thread frames not being folded. Measured again on 2026-12-09,
on macOS with a debug build of the tour and `app_stall_arm` before "Process all", that
wasn't the cause:

| | Bytes |
|---|---|
| The whole event | 68,217 |
| Its `message` (the samples as text) | 15,849 |
| Its `samples` (8 samples, 30–42 frames each) | 49,974 |
| … of which frame names | 36,437 |
| … of which `QtPrivate::` frames (86) | 23,248 |

The main thread's library frames *are* folded (`StackSampler::addSample()` calls
`foldLibraryFrames()`). But the rule looks at the frame's module, and these frames are in
the application's module. Templates from Qt's headers are instantiated there, and in a
debug build they aren't inlined. Sonde, linked statically as in the tour, is in the same
module. The frames that matter, `prepareBatch()` and `TourWindow::processAll()`, are 2 of
about 37 per sample.

Folding by name (section 1) on the same samples:

| Rule | `samples` bytes |
|---|---|
| Today | 49,974 |
| Qt's private namespaces | 23,126 |
| … and Qt's class templates | 21,596 |
| … and Sonde's own frames | 10,822 |

After that, a sample is 12–15 entries, and `prepareBatch()` and `processAll()` are two of
them.

A hang is the other big case. All its samples are the same, and armed sampling takes up
to 50 of them. A 1.2 s `app_freeze` gave 8 identical samples, 27 KB. The text already
folds identical samples (`formatSamples()`), but the data repeats them.

Goals:

- A stall event small enough to read whole, keeping the frames that explain it.
- No change to the event's shape that a reader would break on.
- `sonde symbolize` works as before.

## The MCP specification

Not relevant: this is the content of an event's `data`. The Events extension
([SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415), 0075)
says nothing about a size limit or the shape of `data`. 0074's limits on a response's
size are unchanged.

## Design

### 1. Library frames, by name too

A frame below the top five (`kTopFramesKept`) is a library frame when, as today, its
module is Qt's or the system's, or its function is in the C++ standard library. Also
when:

- **its function is in Qt's private namespaces:** `QtPrivate::`, `QtMetaContainerPrivate::`,
  `QHashPrivate::`, `QtGlobalStatic::`, `QtSharedPointer::`;
- **its function is a member of a Qt class template:** a scope that starts with `Q`, a
  capital letter, and has template arguments, such as `QList<QString>::` or
  `QArrayDataPointer<char16_t>::`;
- **it is Sonde's:** the module is one of Sonde's libraries (`SondeCore`, `SondeGui`,
  `SondeWidgets`, `SondeQuick`, `SondeEmbedded`, with their platform prefixes and suffixes), or the
  function is in the `Sonde::` namespace. The second rule covers a static link.

A run of two or more is folded into `{"folded": n, "modules": [...]}`, as today. The
modules listed are the frames' modules, so a folded run of Qt templates says
`"sonde-tour"`.

Not folded: a Qt class that isn't a template (`QString::~QString()`,
`QMetaMethod::invoke()`). Its name is short, and an application class named like a Qt
one, such as `QMyWidget`, must not be folded. Only frames with a name are judged.
Frames without one, from a release build without symbols, are kept, as today, for
`sonde symbolize`.

### 2. Identical samples, once

Consecutive samples of the same thread whose frames are the same (the key
`formatSamples()` already uses) become one entry:

```json
{"atMs": 120, "lastAtMs": 1180, "repeats": 8, "frames": [...], "idle": "event loop"}
```

`repeats` counts the samples the entry stands for, and `lastAtMs` is the last one's
time. A sample that isn't repeated has neither field. A reader that ignores them still
gets every distinct stack, at the time it was first seen. Merging is done when the stall
is taken from the sampler (`takeStall()`, `currentStall()`), after folding, so samples
that differ only in folded frames merge too.

0080's classification counts samples: a delay is "every sample waiting". The kinds are
kept per merged entry, and a merged entry counts once per sample it stands for. The
rule for the waiting sample in the last tick looks at the entry's `lastAtMs`.

### 3. The text

`formatSamples()` prints the folded runs as one line, as now, and a merged entry as
"at 120–1180 ms (8 samples):". The message shrinks with the data.

### 4. The schema

The event's data schema gains `repeats` and `lastAtMs` on a sample, both optional. The
frame schema is unchanged. The changelog lists the new fields under "Changed", since what
a sample's frames contain changes.

### Tests

- `tests/core`: `foldLibraryFrames()` on frames named like the tour's: `QtPrivate::`, a Qt
  class template, a Qt class that isn't one, `QMyWidget::`, `Sonde::`, and a frame in a
  module named `libSondeCore.so.1`. The top five are always kept.
- Identical samples merge, with `repeats` and `lastAtMs`. Samples that differ don't. A
  delay of merged samples is still a delay.
- The stall test in `test_stacksamples.cpp` checks the application's own frame
  survives, as it does now.
- On the tour, the same measurement as above, in the implementation notes.

## Alternatives considered

- **Shorten long names** (cut template arguments): keeps every frame, but 37 frames of
  which 2 matter is still the problem.
- **A table of distinct stacks, with samples pointing into it:** smaller still for a
  busy loop, but it changes every sample's shape, and `sonde symbolize` and every reader
  with it.
- **Share the stack's bottom between samples:** measured on the same stall, it saved
  nothing. Samples are cut at a depth from the top, so their bottoms differ.
- **Fold every class whose name starts with `Q`:** saves 3 KB more on the tour (17.9 KB),
  but folds an application's own `QMyWidget`.

## Decisions

Each with a recommendation first. All recommendations were accepted on 2026-12-09.

### 1. What else is a library frame

- **Recommended: Qt's private namespaces, Qt's class templates and Sonde's own frames,
  by name, below the top five.**
- *Qt's private namespaces only:* the safest rule, and most of the gain (23 KB), but
  Sonde's own frames stay, and those are never what the application's developer is
  looking for.

### 2. Sonde's frames when Sonde caused the stall

- **Recommended: folded like any other library frame.** The top five are always kept,
  `app_freeze` says `cause` already, and a stall that a tool call caused shows the tool's
  frames in the top five when Sonde is what blocked.
- *Kept when the stall's cause is a tool:* more code for a case `cause` covers.

### 3. Identical samples

- **Recommended: merged, with `repeats` and `lastAtMs`.** A hang's 50 identical samples
  become one entry. The fields are additive.
- *Kept as they are:* the data stays simple, but a 5 s hang stays 50 copies of one stack.

## Implementation notes

Implemented on 2026-12-09, in `src/core/stackcapture.cpp` (`isQtOrSondeInlineFunction()`,
`isLibraryModule()`, `formatSamples()`) and `src/core/stacksampler.cpp`
(`appendSample()`).

- **Merging is `StackSampler::appendSample()`,** taken out of `addSample()` so the tests
  can call it. `Stall::sampleCount()` counts the samples behind the entries, for the
  messages and `app_status`.
- **A merged entry is judged by its first sample:** `kindOf()` reads its `atMs`. A run of
  waits that reaches into the stall's last tick still counts, as all but its last would
  have before.
- **Measured again** on the tour (macOS, debug build), as in Motivation: "Process all"
  with sampling armed, 8 samples, now 11.3 KB of samples (was 50 KB) and a 19.7 KB event
  (was 68 KB); none merged, since each sample was somewhere else. `app_freeze` of 1.2 s:
  9 samples in one entry, 1.4 KB (was 27 KB).

## References

- `src/core/stackcapture.cpp` (`foldLibraryFrames()`, `isLibraryModule()`,
  `isStandardLibraryFunction()`, `formatSamples()`), `src/core/stacksampler.cpp`
  (`addSample()`, `takeStall()`, `currentStall()`)
- `src/core/stalleventsource.cpp` (the data schema)
- [tools.md](../guide/tools.md) (the `stalls` source), `tools/cli/symbolize.cpp`
