# 0116: The call a stall was in

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Implemented in** | "Name the calls a stall was in (0116)" (2026-12-15) |
| **Created** | 2026-12-15 |
| **Updated** | 2026-12-15 |
| **Updates** | [0058](0058-a-call-that-blocks-the-main-thread.md) (what the stalls event says of Sonde's calls) |
| **Related** | [0061](0061-stalls-while-they-last-and-every-thread.md) (ongoing stalls), [0080](0080-what-a-stall-was.md) (what a stall was), [0097](0097-faster-checks.md) (where this was found) |

## Summary

A `stalls` event says how long the main thread was blocked and, with stack samples, where.
When the main thread was blocked inside one of Sonde's own tool calls, the event doesn't
say so: its `calls` field lists only calls Sonde answered early (design 0058), after 30
seconds. This document proposes a new field, `insideCalls`, naming the tool calls and
resource reads whose handlers were running on the main thread during the stall: which
call, when it started relative to the stall, and how long it ran. An ongoing event names
the calls running at that moment.

## Motivation

On Windows CI the stream player's `state_snapshot` and `mark_read` calls took up to 23 s
("Keep Windows CI's smoke tests one after the other, and record why", 2026-12-15). Each
was a stall, and each stall event said `calls` was empty. Only the stack samples showed
`stateSnapshot` and `markRead`, and only because Sonde's frames have symbols; a release
build without them, or a stall in a library Sonde calls, would show addresses. An agent
reading the event sees "the main thread was blocked for 13.7 s" and may well blame the
application, when its own call was the cause. It is also the first thing an agent wants
to know: "was that me?".

Sonde has the facts. Each call whose handler runs on the main thread goes through
`ServerPrivate::startToolCall()`, which notes when the handler starts; resource reads go
through the same thread. Only the handler's return isn't kept, and nothing joins the two
to the stall.

Goals:
- A stall event names the calls the main thread was running during it, whatever the
  build's symbols.
- An ongoing event names the calls running when it is sent.
- Nothing changes for an event or a script that doesn't read the new field.

Non-goals:
- Saying whose code blocked. A call such as `ui_click` runs the application's slots
  inside its handler; the stack samples tell whose frames the time was in (design 0080).
- Calls that run off the main thread, such as `event_wait` in WorkerThread mode: they
  can't block it.
- Answering a blocked call sooner than design 0058 does.

## Prior art

### The MCP specification

Checked against the 2026-07-28 revision and the SEP survey
([mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)):

- **Progress** ([basic/patterns/progress](https://modelcontextprotocol.io/specification/2026-07-28/basic/patterns/progress)):
  a server reports a request's progress to the client that made it. It is per request,
  and says nothing of what else the server's process was doing. *Not suitable.*
- **Logging** ([server/utilities/logging](https://modelcontextprotocol.io/specification/2026-07-28/server/utilities/logging)):
  log messages with a level and a logger name. Sonde's events already cover what a
  stall says; a log line would say less and lose the event's sequence. *Not suitable.*
- **SEP-414, OpenTelemetry trace context** ([PR 414](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/414), Final):
  a client may put W3C `traceparent` in a request's `_meta`. Naming a call by its trace
  context would let a tracing client join the stall to its span. Few clients Sonde's
  users run send it, and an agent can't see it. *Watched:* D3's option C.
- **SEP-2448, server execution telemetry** ([PR 2448](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2448), closed):
  spans returned in a response's `_meta.otel`. Closed, and about a call's own spans, not
  the process's. *Not suitable.*

Nothing in MCP says what a server's process was doing during one of its requests: this
is Sonde's own event data.

### Other prior art

- **Sonde's own `calls` field** (design 0058): the calls Sonde answered early. Its
  entries (`call`, `answeredAfterMs`, `tookMs`, `outcome`) are the model for the new
  field's, but its meaning stays as it is (D2).
- **Chrome's "long tasks"** ([Long Tasks API](https://www.w3.org/TR/longtasks-1/)): a task
  over 50 ms is reported with a `TaskAttributionTiming`, the frame it ran in. *Used:* the
  idea of naming what ran, rather than leaving the reader to infer it from a stack.

## Decisions

### D1. Which calls a stall names

- **A (recommended): every call whose handler ran on the main thread during the stall:**
  it started before the stall ended and returned after it began. With nested event loops
  (an input tool waiting for the window to settle) more than one may overlap; each is
  named, outermost first.
- B: only the innermost call. Simpler to read, but the outer one is often the cause (its
  nested loop ran the inner one).
- C: only calls that started before the stall began. Misses a call that starts during a
  delay and then blocks.

*Decided (2026-12-15):* A, as recommended.

### D2. Where it goes

- **A (recommended): a new field, `insideCalls`,** and a line in the message: "Inside
  Sonde's `state_snapshot` call (started 0.1 s before it, ran 13.7 s)." `calls` keeps its
  meaning.
- B: more entries in `calls`, with a `kind` of "early" or "inside". Scripts and agents
  read `calls` as "Sonde answered these early"; giving it a second meaning breaks them,
  which 1.x doesn't allow.
- C: an event source of its own. A second event for one stall, to be joined by time.

*Decided (2026-12-15):* A, as recommended.

### D3. What names a call

- **A (recommended): its tool's name (or "reading" and the URI), when it started
  relative to the stall's start, and how long its handler ran (absent while it runs).**
  Enough to tell "was that me?" and which of an agent's calls.
- B: A and the call's arguments. They can be large, and `ui_type`'s text may be a
  password typed into a test application; the agent knows what it sent.
- C: A and the request's `traceparent` (SEP-414), when it has one. Useful to a tracing
  client; few send it. Could be added later without changing A.

*Decided (2026-12-15):* A, as recommended.

### D4. Ongoing events

- **A (recommended): name the calls running when it is sent,** from the same record, with
  no duration.
- B: only the event that ends the stall. An agent waiting on a long stall then can't tell
  it is its own call until it ends, which for a deadlock is never.

*Decided (2026-12-15):* A, as recommended.

## Design

**The record.** Each server keeps, under a mutex like `LateCallLog`'s, the main thread's
calls:
- `startToolCall()` notes a call when its handler starts, and its end when the handler
  returns, by `nowMs()` (the steady clock). A resource read does the same around its
  reader.
- The running calls are a stack (nested loops), and the last 16 finished ones a ring:
  enough for the calls of any stall still being reported.

**The stall.** When `StallEventSourcePrivate::takeReady()` builds the event that ends a
stall, it asks each server's record, as it does `lateCallLogs` now, for the calls that
overlap [began, ended], in the same steady clock. With any, the event gets:

```json
"insideCalls": [
  { "call": "state_snapshot", "startedMs": -120, "ranMs": 13700 }
]
```

- `call`: the tool's name, or "reading " and the URI.
- `startedMs`: from the stall's start to the call's; negative when the call started
  first.
- `ranMs`: how long its handler ran; absent if it is still running.

The message adds one line per call: "Inside Sonde's `state_snapshot` call (started 0.1 s
before it, ran 13.7 s)."

**Ongoing.** An ongoing event (design 0061) adds `insideCalls` with the calls running
then, without `ranMs`.

**Schema and guides.** The stalls source's schema gains the field; the event's
description in the reference guide and the agent guide say what it means. The change is
additive: a client that ignores unknown fields sees nothing new.

## Alternatives considered

- **Classify the stall as Sonde's.** A level of Info, or a `cause` of "sonde", when a
  call was running. Rejected: the call may be running the application's code (a click's
  slot), and calling that Sonde's would hide the application's bug. The samples tell.
- **Leave it to the samples.** They do say it, where Sonde's frames have symbols. A
  release build or a stripped package doesn't, and reading 8 frames to learn the tool's
  name is work every agent repeats.

## Implementation notes

- **Which finished calls a stall names** ("Name the calls a stall was in (0116)" (2026-12-15)). The design said a call that
  overlaps the stall. The stall's window starts at the last tick the source saw, so up
  to a tick (100 ms) of it may be idle, and a quick call just before the block overlapped
  it. A call that returned is named when it overlaps the stall by a tick, or by the
  stall's blocked time when that is shorter; a call still running is always named.
- **Calls one after another** in one stall are both named: on stream-player, armed at
  10 ms, a 22 ms stall named two `state_snapshot` calls, because the main thread never
  reached its timer between them.
- **The message** gives spans under a second in ms ("started 14 ms into it, ran 80
  ms"): in s, short calls read "0.0 s".
- **An ongoing event** comes from the sampler thread, so the record is a thread-safe
  list of the servers' records that the sampler's handler holds, `MainThreadCallRecords`.

## Open questions

- **Calls on another server.** An application with two Sonde servers (HTTP and a socket)
  has a record in each; the stall asks both. Whether to say which server, for now no.

## References

- `src/core/dispatch.cpp`: `ServerPrivate::startToolCall()`, and resource reads.
- `src/core/latecalls_p.h`: the `calls` field's log, the model for the record.
- `src/core/stalleventsource.cpp`: `takeReady()`, `ongoingEvent()`, the schema.
- `docs/guide/reference.md`: the stalls event.
- `docs/rough-edges.md`: "a stall that Sonde's own tool call causes doesn't name the call".
