# 0196: An event's whole stack

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Read an event's whole stack (0196)" (2027-01-01) |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Related** | [0085](0085-folding-qt-and-sonde-frames.md) (folding Qt's and Sonde's frames), [0179](0179-a-wait-as-easy-as-sleep.md) (the runs that found it), [rough edges](../rough-edges.md#open) (2026-12-31) |

## Summary

`event_read` with `"stacks": true` gives each focus change, window and watched signal the
call stack it happened in, with runs of Qt's and Sonde's frames folded into one line:
"... 11 frames in libQt6Widgets". Usually those frames are noise. Sometimes they are the
answer, and then nothing in Sonde shows them. This document adds `"stacks": "full"`,
which gives the same stacks unfolded, and has each folded line say how to ask for it,
with the exact call for that event.

## Motivation

**The rough edge of 2026-12-31** ([rough edges](../rough-edges.md#open)): in 0179's
measuring runs on a KDE application, two agents read focus events with `stacks: true`.
The stacks named the application's function behind the change, and then "11 frames in
libQt6Widgets" folded the frames between it and the focus change: the ones that explained
why the focus moved. Both agents attached gdb to see them.

Folding is right for most questions (0085 measured a tour stall going from 60 KB to
18 KB), so it should stay the default. What is missing is a way to unfold one event's
stack when its folded frames are what matters.

**It costs little.** An event keeps every frame it was named with (`NamedStack::frames`);
`EventCallStack::addedTo()` folds them only when the event is read. Unfolding is skipping
that step.

Goals:
- Read an event's stack with every frame, on request.
- Say, where frames are folded, how to see them.
- Keep the default as it is, and the tool list within its budget.

Non-goals:
- Stall samples (`app_status`, the stall events). They are folded when they are sampled,
  to keep a long stall's samples small (0085), so their frames are gone by the time they
  are read. Keeping them whole is a memory cost for every sample; a stall's top five
  frames are always kept, and `app_stall_arm` samples more often.

## Prior art

### The MCP specification

Checked on 2027-01-01, revision 2026-07-28:

- **Tool input schemas** (`Tool.inputSchema`): a JSON Schema object. A property can take
  a list of types and an `enum`, which Sonde's own argument check already supports
  (`checkArgument()` in `src/core/dispatch.cpp`). Used: `stacks` becomes a boolean or
  `"full"`.
- **Reading part of a result, or more of it on request:** nothing, as design 0195 found
  for the same revision; a folded run is not a part the agent can page through. Not
  applicable.

Verdict: nothing in MCP for this; it is a tool argument.

### Elsewhere

- **gdb's `bt` and `bt full`, LLDB's `bt` and `bt all`:** the debugger's default is short,
  and a word asks for more. The same shape as `"stacks": "full"`.
- **Browsers' developer tools** fold library frames ("Show ignore-listed frames") and
  unfold them with one click, per stack.
- **Python's tracebacks** and most test runners keep library frames unless asked to hide
  them; Sonde's default is the other way, for its token cost (0085).

## Decisions

### D1. How an agent asks for the whole stack

- **A (recommended): `"stacks": "full"` on `event_read`.** `stacks` takes `true` (folded,
  as now) or `"full"` (every frame). One argument, one more word in its description;
  `true` keeps meaning what it means.
- B: a new boolean, `fold: false`, beside `stacks`. Clear, but a second argument that only
  matters with the first, and more bytes in the budget.
- C: a new tool that gives one event's stack by its sequence. The narrowest, at a tool's
  cost in the budget (about 300 bytes).

*Decided (2027-01-01):* A, as recommended.

### D2. What the folded line says

- **A (recommended): the exact call that shows this event's frames.** A folded line ends
  with it: `... 11 frames in libQt6Widgets; event_read {"sinceSequence": 41, "limit": 1,
  "stacks": "full"} shows them`. The event's sequence is known where the line is written,
  so the call reads just that event. Only the first folded line of each stack says it; the
  rest are as now.
- B: a general hint once per reply: "`stacks: \"full\"` shows folded frames". Shorter, but
  the agent has to work out how to read one event, and may ask for every event's whole
  stack.
- C: nothing; the guide and the description say it. The agents in 0179 didn't look.

*Decided (2027-01-01):* A, as recommended.

### D3. What "full" unfolds

- **A (recommended): every frame the event was named with.** Qt's, Sonde's and the
  system's, top to bottom. Sonde's own delivery frames, which `nameStack()` removes before
  the stack is kept, stay out: they are how Sonde took the stack, not how the event came
  about.
- B: Qt's frames only, with Sonde's still folded. Closer to what the agents wanted, but
  a second folding rule to explain, for a handful of frames.

*Decided (2027-01-01):* A, as recommended.

## Design

### `event_read`

`stacks` is `{"type": ["boolean", "string"], "enum": [true, false, "full"]}`, described
as: "With the call stacks of focus and signals; \"full\": unfolded." `EventFilter::stacks`
becomes an enum: none, folded, full. `EventCallStack::addedTo()` takes it, and calls
`foldLibraryFrames()` only for folded.

With `"full"`, the message and `data.samples[0].frames` have every frame, and
`data.modules` every module they use, as `withUsedModules()` gives it now.

### The folded line

`formatFrames()` gets the event's sequence. The first line of a stack that is a folded
run, not "as before", ends with:

```text
  ... 11 frames in libQt6Widgets; event_read {"sinceSequence": 41, "limit": 1, "stacks": "full"} shows them
```

`sinceSequence` is the event's own minus one, so the call reads it and nothing else. The
folded frame in `data` is unchanged: the hint is for the text.

### `sonde`

`sonde event_read '{"stacks": "full"}'` works as any argument does. Nothing new.

### Tests

- `event_read` with `"stacks": "full"` on a signal emitted from inside Qt (a
  `QTimer::singleShot` in the test's event loop): the frames include Qt's, with no
  `folded` entry; with `true`, they are folded, and the first folded line gives the call
  with the event's sequence, which reads that one event.
- `"stacks": "yes"` is refused by the schema, naming the values.
- The token budget test: `event_read`'s description stays within it.

### Documentation

- `tools.md`: "Which code did it" says how to see folded frames; the tool table's
  `event_read` line.
- The changelog's Added section, linking to it; `features.md`; the rough edge to Fixed.
- The skill references, regenerated.

## Implementation notes

In "Read an event's whole stack (0196)" (2027-01-01):

- **No `enum` in the schema.** `stacks` is `{"type": ["boolean", "string"]}`, and
  `EventFilter::fromArguments()` refuses another string: "\"stacks\" is true, false or
  \"full\"". The `enum` and the longer description took the tool list 57 bytes over its
  budget. The description is "Call stacks of focus and signals; \"full\" unfolds.", and
  three descriptions shared with `event_wait` lost a word each ("Text in message or
  category.", "Regex on message or category.", "Most events; 0: only lastSequence.").
- **The hint is added by `formatFrames()`,** which takes the text to end the first folded
  line with; a run folded "as before" doesn't count. Only event stacks pass one.
- **Checked through Sonde** on the widgets demo: a click into `nameEdit` gave a focus
  event whose stack folded "8 frames in QtGui, libglib-2.0.0.dylib, QtCore"; the call the
  line gave read that event alone, with the 8 frames from
  `QWindowSystemInterface::sendWindowSystemEvents` to `QCoreApplication::exec`.

## Alternatives considered

D1's B and C, D2's B and C, and D3's B, each with why not in its decision.
