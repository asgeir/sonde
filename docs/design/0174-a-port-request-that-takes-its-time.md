# 0174: A port request that takes its time

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Let a port request that has started take its time" (2026-12-29) |
| **Created** | 2026-12-29 |
| **Updated** | 2026-12-29 |
| **Updates** | [0062](0062-threads-without-an-event-loop.md) (how long a port's request may take) |
| **Updated by** | [0201](0201-signals-of-a-port-object.md) (D3, a late result) |
| **Related** | [0058](0058-a-call-that-blocks-the-main-thread.md) (the same question on the main thread), [0102](0102-what-the-non-qt-api-lacks.md) (port methods), [rough edges](../rough-edges.md) |

## Summary

A call that a thread port has started, such as `object_invoke` of a port method that runs
for a while, fails after 5 seconds today ("request started on thread game-loop but hasn't
finished within 5.0 s"), though the method goes on and finishes. That breaks Sonde's own
rule, which reference.md states for the main thread: "a call that started in time may take
as long as it needs". With this design a port's request is treated as the main thread's
call is: the 5 seconds (`guiResponseTimeout`) bound only how long it may wait to start;
once it has started, it may run for `blockedCallTimeout` (30 seconds), sending progress
meanwhile; after that Sonde answers that it is still running and goes on. A call waiting
behind it says what the thread is busy with.

## Motivation

From Mote's list, on 2026-12-29:

```bash
sonde --app showcase call object_invoke \
    '{"object":"sim_stats","method":"step","args":{"ticks":600}}'
```

answered "request started on thread game-loop but hasn't finished within 5.0 s". Yet the
600 ticks ran: the tick count was 600 a few seconds later, and the next calls waited
behind it. With a third storey in the showcase, a step of 120 ticks passed the 5 seconds
too. Mote's workaround is steps of 100 ticks or fewer.

What is wrong:
- **The answer says it failed, and it didn't.** An agent that believes it retries, and
  steps 1,200 ticks, not 600. Sonde already guards against that for a request that never
  started ("dropped and won't run later"), but not for one that did.
- **The result is lost.** A method that returns a value answers nothing.
- **Nothing can wait longer.** Mote proposed a `--timeout` for `sonde call`, but the CLI
  already waits up to 330 seconds: the 5 seconds are the server's.
- **It contradicts the documented rule** for the main thread (design 0058,
  reference.md), and `ServerLimits::guiResponseTimeout`'s own documentation, which says it
  is how long a call may wait to *start*.

The cause is one function. `Detail::failIfNotPumped()` (`src/core/introspectiontools.cpp`)
fires once `guiResponseTimeout` has passed, whatever the request's state: if the request
hasn't started, it is abandoned, and the call fails truthfully; if it has started, the call
fails anyway. Its callers are `onPortObject()` (object_inspect, object_set),
`invokeOnPort()` (object_invoke) and `readPortRows()` (model_read).

**Goals:** a started port request may take as long as the main thread's call may; a call
Sonde answers before its request finishes says that the request goes on; a call that
waits behind a busy port says what the port is busy with.

**Non-goals:** stopping a port method that runs (Sonde can't stop code in the
application's thread); requests on the main thread, which 0058 settled.

## Prior art

### The MCP specification

Read on 2026-12-29, revision 2026-07-28, and the Tasks extension.

- **Timeouts** ([cancellation, "Timeouts"](https://modelcontextprotocol.io/specification/2026-07-28/basic/utilities/cancellation)):
  the *requester* sets them ("Implementations SHOULD establish timeouts for all sent
  requests"), and "MAY choose to reset the timeout clock" when progress arrives, within a
  maximum. A timeout ends in cancellation. The specification has no notion of a server
  giving up on its own request while the work goes on, which is what Sonde does today.
  **Used:** Sonde should not be stricter than the client on a request it has started; and
  progress (below) is how it keeps a client's clock from running out.
- **Progress** ([progress](https://modelcontextprotocol.io/specification/2026-07-28/basic/utilities/progress)):
  sent only for a `progressToken` the client put in the request's `_meta`;
  `notifications/progress` with an increasing `progress`, an optional `total` and
  `message`. Sonde has it already, as `ToolCall::reportProgress()`. **Used** (D4).
- **Cancellation of a started request** (same page): the server "SHOULD" stop and not
  answer; it "MAY ignore" a cancellation it can't act on. **Used as is:** Sonde can't
  stop a port method, so the method goes on, as today; nothing changes here.
- **Tasks** ([extension overview](https://modelcontextprotocol.io/extensions/tasks/overview.md),
  [SEP-2663](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2663),
  merged 2026-05-15): a server may answer with a task handle (`taskId`, `ttlMs`,
  `pollIntervalMs`) that the client polls with `tasks/get`, getting the result when it
  is `completed`. Only for a client that declared `io.modelcontextprotocol/tasks` for
  that request, and the server must have the task "durably created" first. **Not suitable
  now** (D6): it is the right shape for a request that runs for minutes, but it needs task
  storage and `tasks/*` methods in Sonde's protocol layer, and only some clients declare
  it. The survey ([mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)) already lists it
  under "Watch"; this design keeps it there and leaves room for it (D2's answer is what a
  task would replace).

### Sonde's own

- **[0058](0058-a-call-that-blocks-the-main-thread.md)**: a call the main thread started
  is answered by Sonde once the main thread has been blocked inside it for
  `blockedCallTimeout` (30 s): an error saying the call started, where the thread is, and
  that it goes on. **Used:** the same limit and the same kind of answer for a port.
- **[0062](0062-threads-without-an-event-loop.md)**: thread ports, and the 5 s for a
  thread to pump. **Kept** for a request that hasn't started: it is dropped, and never
  runs later.

## Decisions

### D1. When a started port request fails

- **A (recommended): not at `guiResponseTimeout`.** The 5 seconds bound only the wait for
  the thread to pump, as the limit's documentation already says; a request that has
  started runs on, under D2. One rule for the main thread and for ports, and the one the
  guides state.
- B: keep 5 s, but answer that the request goes on. Honest, but every request over 5 s
  still loses its result, and Mote's 600 ticks still come back as an error.
- C: let a port method say it is slow (a field on `PortMethod`). An API addition every
  application must know to use, and a method's time depends on its arguments.

*Decided (2026-12-29):* A, as recommended.

### D2. A started request that runs on

- **A (recommended): `blockedCallTimeout` (30 s) after it started, Sonde answers** with an
  error that says the request is still running on that thread, for how long, and that it
  goes on and won't be repeated; Mote's call would read "sim_stats's request has run on
  thread game-loop for 30.0 s and goes on: it can't be stopped from here. Don't repeat
  it; check its effect in the thread's objects." The same limit and kind of answer as
  0058, so a deadlocked port method can't hang a call forever. 0 waits forever, as for
  the main thread.
- B: wait forever. A port method that deadlocks hangs the call, which is the problem 0058
  fixed for the main thread.
- C: a limit of its own (`ServerLimits::portCallTimeout`). A new public member, for a
  difference no one has asked for.

*Decided (2026-12-29):* A, as recommended.

### D3. The result of a request answered before it finished

- **A (recommended): dropped, and D2's answer says so.** The effect is in the thread's
  port objects, which the answer points to. Small; a later design can add a report if a
  method's return value turns out to matter.
- B: an event when it finishes, with its result, as 0058 and
  [0116](0116-the-call-a-stall-was-in.md) report in the `stalls` event that ends a block
  (`ToolCall` keeps a late result for it). But a busy port thread is not a stall of the
  main thread, so it would need a source or event kind of its own, for a rare case.

*Decided (2026-12-29):* A, as recommended.

### D4. Progress while it runs

- **A (recommended): a progress notification every 5 seconds while a port request
  runs,** if the client sent a `progressToken`: "running on thread game-loop, 10 s". A
  client that resets its timeout on progress keeps waiting, as the specification allows;
  one that doesn't loses nothing.
- B: none. Simpler, but a client with a short timeout of its own cuts the call off before
  Sonde's 30 s.

*Decided (2026-12-29):* A, as recommended.

### D5. A call that waits behind a busy port

Today a second call to the same port, while the first runs, fails after 5 s with "didn't
pump its port within 5.0 s: it may be busy, or waiting with no wake set".

- **A (recommended): say what it is busy with,** when it is running another request:
  "thread game-loop is running object_invoke's request on sim_stats, started 12.3 s ago;
  this request was dropped and won't run later." The port knows which request it is in.
- B: unchanged. The guess "it may be busy" is right, but leaves the agent to work out
  that its own earlier call is the cause.

*Decided (2026-12-29):* A, as recommended.

### D6. A `--timeout` for `sonde call`, or a task

- **A (recommended): neither.** The CLI waits up to 330 s already; the limit that bit was
  the server's, which D1 and D2 change. Tasks (prior art) would be the general answer to
  long requests, for every tool; it belongs in a design of its own when clients Sonde's
  users run declare it.
- B: `--timeout SECONDS` on `sonde call`, as Mote proposed. It would change nothing for
  Mote's case.
- C: answer with a task, past D2's limit, to a client that declared the extension.

*Decided (2026-12-29):* A, as recommended.

## Design

### The request's time (`src/core/threadport_p.h`, `src/core/introspectiontools.cpp`, `src/core/tablerows.cpp`)

`PortRequestState` records when it started (`start()`, on the port's thread), and what it
is (the tool and the object's brief description), so the port can say which request it is
in (D5).

`failIfNotPumped()` becomes two steps:
1. **After `guiResponseTimeout`:** if the request hasn't started, abandon it and fail the
   call, as today, naming the port's current request if there is one (D5). If it has
   started, do nothing (D1).
2. **While it runs:** every 5 s, `call.reportProgress()` with the seconds so far (D4).
   Once it has run for `blockedCallTimeout`, fail the call with D2's answer. 0 for either
   limit leaves that step out.

The request finishing first answers the call as today, and stops the timer. A result that
comes after D2's answer is dropped (D3); `ToolCall` already ignores a second answer.

### Tests

In `tests/core/test_threadports.cpp`, with a port method that waits for the test:
- a request that runs for longer than a short `guiResponseTimeout` (300 ms) and finishes
  answers with its result, not an error (D1);
- one that runs past a short `blockedCallTimeout` gets D2's answer, and the method still
  finishes (D2, D3);
- progress arrives while it runs, for a call with a `progressToken` (D4);
- a second call meanwhile fails naming the first (D5).

Each checks the old behaviour fails first. And Sonde on Sonde: the plain-server example's
port, with a method that sleeps, through `build/sonde`.

### Documentation

- reference.md: the rule "a call that started in time may take as long as it needs"
  covers thread ports, with the 30 s answer; `guiResponseTimeout` and
  `blockedCallTimeout` in the limits table say so.
- extending.md's thread-port section: what happens to a request that takes long.
- The rough edge moves to Fixed; the changelog.

## Alternatives considered

- **Raising `guiResponseTimeout`.** An application can, today; but it would also delay
  the honest failure of a thread that doesn't pump, and it has to be done by every
  application with a slow method.

## Implementation notes

In "Let a port request that has started take its time" (2026-12-29):

- **The port notes what it runs.** D5 needs the request a port is running.
  `PortState::begin()` starts a request and notes it as the port's current one, and
  `pump()` puts back what was there once the request's run returns, so a run that pumps
  again inside doesn't lose it. The three tools' requests, and readPortObjects()'s reads,
  start through it; the others (a surface's, runOnObjectThread()'s) don't, and a call
  waiting behind one of them gets the old message.
- **Progress comes every sixth of `blockedCallTimeout`, at most every 5 s.** At the default
  30 s that is the 5 s the design says; with a short limit, as the tests set, the call
  hears of it five times before the answer, and a test needn't wait 5 s for it.
- **The request's own description is in D5's message:** "which is still running
  object_invoke of step on @0x… SimStats#sim_stats, started 11.9 s ago". When the object is
  the same as the waiting call's, it is named twice; it often isn't.
- **Checked through Sonde** on a scratch program with a 10 ms-a-tick `step` on a thread
  port, as Mote's showcase: `step` of 600 ticks answered "Invoked step -> 600" after 7.2 s;
  `object_inspect` behind a step of 3,500 ticks failed after 5 s, naming it; that step was
  answered at 30.0 s as going on, and the tick count was 4,100 once it had finished.

## References

- `src/core/introspectiontools.cpp`: `failIfNotPumped()`, `onPortObject()`,
  `invokeOnPort()`
- `src/core/tablerows.cpp`: `readPortRows()`
- `src/core/threadport_p.h`: `PortRequestState`
- `src/core/sonde/server.h`: `ServerLimits::guiResponseTimeout`, `blockedCallTimeout`
- `docs/guide/reference.md`, `docs/guide/extending.md`
