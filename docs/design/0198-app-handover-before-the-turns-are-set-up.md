# 0198: app_handover before the turns are set up

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Implemented in** | "Wait for app_handover before the turns are set up (0198)" (2027-01-01) |
| **Related** | [0183](0183-recording-a-surface.md) (`app_handover` without Qt GUI), [0186](0186-taking-control-without-qt-gui.md) (taking control without Qt GUI), [0038](0038-bridge-before-the-application.md) (a client before the application), [rough edges](../rough-edges.md#fixed) (2027-01-01) |

## Summary

An application without Qt GUI gets `app_handover` when its port's thread calls
`ThreadPort::setHandover()`, which a game does once its loop runs: after the server listens,
and so after `sonde start` says ready. A call in between answers "Unknown tool:
app_handover", as if it never will be there. This document proposes that such a call wait a
few seconds for the tool to be added, then run; and that, if it still isn't there, the
refusal say how the tool comes and that it hasn't.

## Motivation

Mote, a game that draws its own window, reported it on Sonde 1.33.0:
`sonde --app roguelike start --no-build -- --start dungeon` printed "ready: local socket …",
and the next command, `sonde call app_handover '{"to": "user", "message": "…"}'`, answered
"Unknown tool: app_handover". The same call two seconds later worked.

The order is the application's, and is right for it: the server listens from `main()`, and
the game thread makes its port and sets its hand-over when its loop starts, since
`setHandover()` must be called on the port's thread. `setHandover()` queues adding the tool
on the server's thread (`portHasHandover()` and `addHandoverTool()` in
`src/core/surfacerecording.cpp`), which then sends `notifications/tools/list_changed`.

`sonde start` can't wait for it: nothing tells Sonde before `setHandover()` that the
application will have turns, and most applications without Qt GUI have none. An agent that
reads "Unknown tool" concludes the application has no turns and gives up, or, told by the
guides never to sleep, has no good way to wait.

Only `app_handover` comes this late. A port's objects and methods are reached through
`object_inspect` and `object_invoke`, which are there from the start; Qt GUI's
`app_handover` is installed with the window tools.

## Prior art

### The MCP specification

Checked on 2027-01-01, revision 2026-07-28:

- **Unknown tool**
  ([Tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools),
  "Error Handling"): a protocol error, JSON-RPC `-32602`, with "Unknown tool:
  invalid_tool_name" as the example; tool execution errors are results with `isError`.
  Used: the refusal stays `-32602` and keeps "Unknown tool:" first, adding why.
- **`notifications/tools/list_changed`** (the `tools.listChanged` capability): the server
  says when its list changes, and Sonde already does when `app_handover` is added. Used as
  it is, but it doesn't help a call made before it, and `sonde` doesn't listen for it.
- Nothing in the specification or the current SEPs for a tool that is coming, or for a
  call that waits for one.

Verdict: nothing in MCP for this; the wait is Sonde's, inside `tools/call`, and the error
is the specification's.

### Elsewhere

- **Sonde's own waits:** `--wait SECONDS` waits for a server that isn't there yet (0038),
  and the acting tools wait in a user's turn rather than refuse. A short wait for what is
  about to be there is already Sonde's habit.

## Decisions

### D1. What a call to `app_handover` gets before the application has set up its turns

- **A (recommended): it waits for the tool, then runs.** The call waits until
  `app_handover` is added, and then runs as if it had been there; an agent's "ready, then
  hand over" works as written, with no change to the application. If it isn't added within
  the wait (D2), the call is refused with why (see Design).
- B: refused at once, with why and "try again in a moment". Simpler, but every agent then
  needs a retry loop, the thing Sonde's guidance tells it not to write.
- C: the application declares at the start that it will have turns (a new `ThreadPort`
  option, or a function on the server called before it listens), so `app_handover` is
  listed from the start and waits for `setHandover()`. It also puts the tool in the first
  `tools/list`, but every application must change to get it, it adds API, and a call still
  has to wait between the declaration and `setHandover()`.

*Decided (2027-01-01):* A, as recommended.

### D2. How long it waits

- **A (recommended): up to 5 seconds,** ending as soon as the tool is added. Mote's gap was
  under 2 s; a game's start can take longer under a debugger or a sanitizer. Only an
  application that never has turns pays the whole wait, once per call, before its refusal.
- B: 2 seconds: enough for Mote on its own machine, not under TSan or a loaded CI runner.
- C: the call's own timeout (the client's): an application without turns would then hang
  the call for as long as the client allows.

*Decided (2027-01-01):* A, as recommended.

## Design

In `ServerPrivate::handleToolsCall()` (`src/core/dispatch.cpp`), a call to
`app_handover` when the catalogue hasn't got it doesn't answer at once. It waits on the
server's thread, without blocking it, for the catalogue to gain `app_handover`: checked
when the tools change and at the end of the wait. Once it is there, the call is dispatched
as any other; if the wait ends first, it is refused with `-32602`:

```text
Unknown tool: app_handover. An application without Qt GUI has it once its thread calls
ThreadPort::setHandover(), and this one hasn't within 5 s; with Qt GUI, it comes with the
window tools.
```

Other unknown names answer at once, as now. A session that ends during the wait gets no
answer, as for any call. [without-qt.md](../guide/without-qt.md) says that the tool comes
with `setHandover()`, and that a call made before it waits.

## Alternatives considered

D1's B and C, and D2's B and C, each with why not in its decision.

## Implementation notes

In "Wait for app_handover before the turns are set up (0198)" (2027-01-01):

- The wait is in `ServerPrivate::waitForLateTool()` (`src/core/dispatch.cpp`), which
  checks every 50 ms on the sessions' thread rather than on each change of the tools: a
  call waiting is rare and short, and a check on a timer needs no hook in the catalogue.
  A session that ends during the wait gets no answer; a call cancelled during it isn't
  yet in the session's calls, so it is answered anyway, within the 5 s.
- The tests: `LateTool.*` in `tests/core/test_toolcall.cpp`, which orders the call and the
  tool's coming with a `ping` rather than a sleep, and
  `Embedded.AHandOverCalledBeforeTheGameSetsUpItsTurnsWaitsForThem`, Mote's order through
  `sonde`, which failed with "Unknown tool: app_handover" every time without the wait.

## References

- `ThreadPort::setHandover()`, `portHasHandover()` and `addHandoverTool()`, in
  `src/core/threadport.cpp` and `src/core/surfacerecording.cpp`.
- `ServerPrivate::handleToolsCall()` in `src/core/dispatch.cpp`.
- [rough-edges.md](../rough-edges.md#open), 2027-01-01: "`app_handover` is 'Unknown tool'
  just after `sonde start` says ready".
