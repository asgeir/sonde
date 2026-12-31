# 0178: How long a call took

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Say how long a method took (0178)" (2026-12-31) |
| **Created** | 2026-12-31 |
| **Updated** | 2026-12-31 |
| **Related** | [0102](0102-what-the-non-qt-api-lacks.md) (port methods), [0164](0164-arguments-by-name.md) (arguments by name), [0174](0174-a-port-request-that-takes-its-time.md) (a port request that takes its time), [0068](0068-sonde-in-code-that-isnt-qt.md) (timing marks), [0027](0027-tool-names-and-token-cost.md) (the tool list's cost) |

## Summary

`object_invoke` says what a method returned, but not how long it ran. An agent timing
application code has only the time around `sonde call`, which includes `sonde`'s own start
of about 100 ms. This design lets `object_invoke` take `"timed": true`, and then say how
long the method ran, measured in the application around the call: "Invoked run -> "1"
in 48.2 ms", with `durationMs` in the structured content.

## Motivation

Mote, a game sandbox that embeds Sonde, wrote in its rough edges (2026-12-30) that it timed
how long its Lua takes to make a world by calling it through Sonde:

```bash
sonde call object_invoke '{"object":"lua","method":"run","args":{"code":"return require(\"worlds\").create(...)"}}' --json
```

The reply is `{"images":[],"text":"Invoked run -> \"1\""}`. Both that call and one with a
bare `return 1` took about 100 ms, mostly `sonde`'s own start, so the answer, about 50 ms,
is the difference of two noisy numbers. Mote proposed a duration in the reply, measured in
the application around the invoke.

Sonde already measures some things over time: `Sonde::mark` and `sonde marks --legs` time
stretches of the application's own code, and `SONDE_TRACE` records when each request came
and its reply went. Neither answers "how long did this method take" without changing the
application or reading a trace.

### Goals

- An agent can read how long one method ran, measured in the application.
- Replies stay as they are unless the agent asks, so walkthroughs and tests that compare
  them word for word don't change.

### Non-goals

- Profiling: what inside the method took the time. Stack samples and marks do that.
- Timing every tool.

## Prior art

### The MCP specification

- The [current specification's tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools):
  a `CallToolResult` has `content`, `structuredContent` and `_meta`. Nothing in it reports
  how long a call took. `_meta` may carry it, but a client needn't show `_meta` to the
  model. *Used* for `durationMs` in the structured content (D2), *not used* for `_meta`.
  (The revision is the one Sonde's servers announce; its page wasn't fetched for this
  design.)
- [SEP-414](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/414),
  OpenTelemetry trace context in `_meta` (Final): links a request to the client's trace,
  but carries no duration. *Watched*, as in `docs/research/mcp-seps-2026-12.md`; not for
  this.

### Elsewhere

- **HTTP's [`Server-Timing`](https://www.w3.org/TR/server-timing/) header:** the server
  says how long its parts took, in metadata beside the response. *Used as the model* for
  measuring in the application rather than in the client.
- **psql's `\timing` and the shell's `time`:** timing is asked for, not always on.
  *Used* (D2 A): off unless asked.
- **Sonde's marks** (`Sonde::mark`, `sonde marks --legs`): the application marks its own
  code. *Not suitable* for this: it needs the application changed for each thing timed.

## Decisions

### D1. Which tools say how long they took

- **A (recommended): `object_invoke` only.** It is the tool that runs the application's own
  code, a Qt method's or a port's, and the one whose time is the question. The others
  read state, or send input, which has its own measures (the stall source, `state_wait`).
- B: `object_invoke` and `qml_eval`. QML's time is a question too, but `qml_eval` runs an
  expression the agent wrote, seldom the application's code.
- C: every tool, in `_meta`. Uniform, but most tools' time is Sonde's, not the
  application's, and the clients an agent uses rarely show `_meta`.

*Decided (2026-12-31):* A, as recommended.

### D2. How it is asked for and shown

- **A (recommended): an argument, `"timed": true`.** The reply then ends "in 48.2 ms", and
  its structured content has `durationMs`, which `sonde call --json` and a repro script
  read as a number. Without it, the reply is as now. It costs the tool list a few words
  (the budget in `tests/gui/test_catalogue.cpp`).
- B: always, in `_meta`, and `sonde call --time` prints it. Costs no words, and a reply's
  text never changes, but an agent calling the tool through MCP rarely sees `_meta`.
- C: always, in the text. Every agent sees it, but every reply changes from run to run, so
  the walkthroughs and the tests that compare replies word for word can't.

*Decided (2026-12-31):* A, as recommended.

### D3. What is measured

- **A (recommended): the method's own run,** from just before Sonde calls it to just after
  it returns, on the thread it runs on, with a steady clock. A port's wait for its thread
  to pump, or a Qt object's wait for its thread's event loop, is left out: that is the
  thread's business, which 0174's progress and the stall source report.
- B: the whole call, from the request to the reply. Easy to measure, but it adds the wait
  for the thread, which varies with what the thread was doing, and is what Mote wanted to
  subtract.

*Decided (2026-12-31):* A, as recommended.

## Design

Assuming the recommendations:

- `object_invoke` takes `timed`, a boolean, default false.
- A Qt method: Sonde measures around `QMetaMethod::invoke` on the object's thread. A port
  method: around `call` or `callForValues` in `PortState::invokeObject`, which runs on the
  port's thread at its pump.
- With `timed`, the reply's text ends " in 48.2 ms" (to 0.1 ms; "in 0.0 ms" below 0.05),
  and its structured content is `{"durationMs": 48.2}`, with `$message` the text as for
  other tools with structured content. A method that threw is answered as now, with the
  time it ran before it threw: "run threw: ... (after 3.1 ms)".
- Without `timed`, nothing changes.
- `tools.md` says how, with Mote's case; the changelog says it.

### Tests

A Qt method that sleeps 20 ms, and a port method that does the same, timed: `durationMs`
at least 20, and less than the time around the whole call; untimed: the reply as now. A
port method timed while the thread pumps late: the wait isn't in `durationMs`. A timing
test compares with the same machine's clock, not a fixed limit.

## Alternatives considered

D1 B and C, D2 B and C, and D3 B, above.

## Implementation notes

"Say how long a method took (0178)" (2026-12-31):

- The text gives the duration rounded to a tenth, the number `durationMs` holds, so
  `sonde` leaves the field out of its printout, as it does a count the message gives
  (0106).
- An invoke that changes its window had its reply rebuilt with the changes from the
  result's text blocks, which for structured content hold its JSON, so the reply carried
  `{"$message": ...}`. `finishWithChanges` now takes the message. Found trying it on the
  tour; a GUI test covers it.
- `timed` cost the tool list 66 bytes over its budget: `object_invoke`'s description lost
  its second example and "from JSON", and the argument's is "Time it."

## Open questions

None.

## References

- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md)
  (2026-12-30), and Sonde's [rough edges](../rough-edges.md).
- `invokeOnPort` and `invokedText` in `src/core/introspectiontools.cpp`;
  `PortState::invokeObject` in `src/core/threadport.cpp`.
