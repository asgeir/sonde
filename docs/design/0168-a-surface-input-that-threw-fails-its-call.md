# 0168: A surface input that threw fails its call

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Fail a surface input that threw (0168)" (2026-12-28) |
| **Created** | 2026-12-28 |
| **Updated** | 2026-12-28 |
| **Updates** | [0158](0158-input-for-an-application-without-qt-gui.md) (D6, what an input's reply says) |
| **Related** | [0160](0160-a-port-method-that-returns-values.md) (a method that throws fails its call), [0130](0130-what-an-input-changed.md) (what an input changed) |

## Summary

When a surface's input function throws on an event, the input tool's call fails, with the
first reason at the start of its text. It now succeeds, and says "Clicked", with the throws
in a later sentence. The header of `Sonde::Surface` already promises the failure ("what they
throw is the call's error"), so this makes the code do what the header says. An event the
application returns `false` for ("didn't take it") stays an answer, not an error.

## Motivation

Mote's roguelike shows its map as a surface, `world`, whose input function throws for a
cell outside the camera's view (Mote's design 0019). With the camera panned away,

```
sonde --app roguelike call input_click '{"window":"world","x":20,"y":20}'
```

answered:

> Clicked at (20, 20) in surface 'world': 3 events over 3 pumps of its thread. Its input
> function threw on: move (...), press (...), release (...)

and the call succeeded, so `sonde` exited 0. An agent that reads the first words, or a
script that reads the exit status, takes it that the click landed
([rough edges](../rough-edges.md), 2026-12-28, from Mote's list).

The cause is `reply()` in `src/core/surfacetools.cpp`. It sorts each event into taken,
refused and threw, and returns `ToolResult::text` whatever they are. Only the surface
disappearing, its thread ending, or an aim that can't be found fail the call. The header
says otherwise: `Sonde::Surface`'s comment in `sonde/threadport.h` ends "what they throw is
the call's error", and a port method that throws fails its call (0160).

### Goals

- An input whose input function threw is an error: in MCP's `isError`, and in `sonde`'s
  exit status.
- The error says first what threw and why, and keeps what the reply says now (the
  clock, what changed, what was logged), which is often why it threw.

### Non-goals

- A surface for screenshots only, with no input function: its own rough edge, and its own
  design.
- What the Qt input tools do with an event nothing accepted: they report it, and that
  stays.

## Prior art

### The MCP specification

- **Tools, "Error Handling"**, revision 2025-11-25
  ([tools](https://modelcontextprotocol.io/specification/2025-11-25/server/tools#error-handling)):
  *used.* It separates protocol errors (JSON-RPC errors, for a malformed request or an
  unknown tool) from tool execution errors, which are "reported in tool results with
  `isError: true`", such as business logic errors, so that the model can correct itself. An
  application refusing an event is a tool execution error: the result keeps its text,
  with `isError: true`. The specification has no rule on partial success, which D1 decides.
- **The draft revision**
  ([tools](https://modelcontextprotocol.io/specification/draft/server/tools)): *watched.*
  The error text is unchanged. It adds that an output schema's rules don't apply to a
  result with `isError: true`. The surface tools give no structured content, so this
  doesn't arise.

### Other prior art

- **Sonde's port methods** (0160): *used.* A method that throws fails `object_invoke`, and
  `callForValues` is for an answer such as "not reloaded, because". The same split here:
  a throw is an error, `false` is an answer.
- **Sonde's Qt input tools** (`src/gui/inputtools.cpp`): *used.* They fail a call when the
  input couldn't be given (the window closed, a modal window opened), and report, without
  failing, an event that was given and that nothing used. A surface's `false` is that
  second case.

## Decisions

### D1. When the call fails

- **A (recommended): when the input function threw on any event of the call.** That is
  what the header promises, and what a port method does. A click whose press threw didn't
  happen, even if its move and release were taken, so "some threw" is as much a failure as
  "all threw". Each event is one call of the function; there is no event whose throw is
  harmless to the rest.
- B: only when it threw on every event, as Mote's entry proposes. It fixes Mote's case,
  but a click whose press alone threw still succeeds, and the header's promise stays
  broken.
- C: never; put the throws first in the text instead. An agent reading the start would
  see it, but `isError` and the exit status would still say it worked.

*Decided (2026-12-28):* A, as recommended.

### D2. An event the application didn't take

The input function returns `false`: the application says it didn't use the event, such as
a wheel over nothing or a key no binding wants.

- **A (recommended): it stays a success, and the text says so as now ("The application
  didn't take: wheel").** It is the application's answer, as an event nothing accepted is
  in Qt, and checking that a key does nothing is a test an agent writes. The application
  that wants a refusal to fail the call throws, with a reason.
- B: fail the call when the application took none of its events. It would fail every
  test of "this key does nothing", and the application can already throw.

*Decided (2026-12-28):* A, as recommended.

### D3. The events after one that threw

- **A (recommended): Sonde delivers them, as now, and the error lists each that threw.**
  A tool's events are planned as a whole: a release follows its press, a key's up its
  down. Stopping at the first throw could leave a button down that the application took,
  when only the move before it threw. Delivering the rest keeps the pairs, and the held
  keys stay as delivered (`input_keys` with `hold` reports them as now).
- B: stop at the first throw, and let up what is held, as a delivery that is given up
  does. Fewer events after a failure, but which events reached the application would
  depend on where the throw was.

*Decided (2026-12-28):* A, as recommended.

### D4. What the error says

- **A (recommended): the first reason first, then the reply as it is now.** For example:
  "The input function threw on press at (20, 20) in surface 'world': cell (20, 20) is out of
  the camera's view. 3 events over 3 pumps of its thread. Its input function threw on:
  move (...), press (...), release (...). The application's clock: ...". What changed and
  what was logged stay, since a log line is often the reason.
- B: only the first reason. Shorter, but it drops what was logged and what changed, which
  the agent then has to ask for.

*Decided (2026-12-28):* A, as recommended.

## Design

As decided.

`reply()` in `src/core/surfacetools.cpp` gives `ToolResult::error` when any event threw,
and `ToolResult::text` otherwise. The error's text starts with the first event that threw,
where it was aimed and its reason, then continues as the reply does now from the count of
events. The tool's heading ("Clicked", "Dragged", "Pressed") is left out of an error, so
the text never starts with a word that says it worked.

Nothing else changes: delivery, the held keys, `false`, and the errors that fail a call
now (a surface removed, its thread ended, an aim not found).

`docs/guide/without-qt.md` ("Input for a window you draw") says that an event the input
function throws on fails the call, with the first reason, and that `false` doesn't. The
changelog's "Fixed" says the same, and that a script that read the exit status now sees the
failure.

### Compatibility

No API, tool or argument changes. The tools' text may change in any release
([Stability](../guide/reference.md#stability)). A call that succeeded now fails, which the
header already documented; a script that relied on the exit status was misled before.

## Implementation notes

- "Fail a surface input that threw (0168)" (2026-12-28): as designed. A key's event is named
  by its key where a mouse event has its position ("key down of 'Q'"), and text has
  neither. The test, `Embedded.ASurfaceInputThatThrewFailsItsCall`, is skipped in a build
  without exceptions, where nothing can throw.

## References

- [0158](0158-input-for-an-application-without-qt-gui.md), the surfaces and their input
  tools.
- `src/core/surfacetools.cpp`, `reply()` and `deliverStep()`.
- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md),
  2026-12-28.
