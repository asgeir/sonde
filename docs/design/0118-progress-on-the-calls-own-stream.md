# 0118: Progress on the call's own stream

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Implemented in** | "Send a session's progress on its call's own answer (0118)" (2026-12-15) |
| **Created** | 2026-12-15 |
| **Updated** | 2026-12-15 |
| **Updates** | [0073](0073-mcp-without-a-handshake.md) (where a session's progress goes over HTTP) |
| **Related** | [0074](0074-protocol-limits.md) (the write mark), [0089](0089-the-conformance-suite.md) (the conformance suite) |

## Summary

Over HTTP, a client in a session (MCP 2025-11-25 and earlier) gets a call's progress on
the session's GET stream and the call's answer on the POST that asked for it. They are two
TCP connections, so the last progress can reach the client after the answer. This document
proposes that a POST's answer becomes an event stream when its call reports progress, as
2026-07-28 answers already do: the progress, then the answer, in order, on one connection.

## Motivation

MCP's conformance suite failed on [#112](https://github.com/asgeir/sonde/pull/112)'s first
run with "tools-call-with-progress: Expected at least 3 progress notifications, got 2". Its
client reads the progress it has received as soon as the answer arrives. Sonde wrote the
third progress, then the answer, but on different sockets, and the answer won. The re-run
passed. The failure is in the code users run, not in the test: any client that does what
the suite does, or that has no GET stream open, loses progress. A client without a GET
stream loses all of it.

The specification also says so. Progress belongs to a request, and messages on the GET
stream "SHOULD be unrelated to any concurrently-running JSON-RPC request from the client".

Goals:
- A session's progress reaches the client before the call's answer, on the POST's own
  connection, whether or not the client has a GET stream open.
- A call that reports no progress is answered as it is now, with plain JSON.

Non-goals:
- Resumable streams (event ids, `Last-Event-ID`). They are optional in the specification
  and would be a feature of their own.
- Changing the local socket, which has one stream and is in order already, or 2026-07-28
  over HTTP, which already does this (0073, phase 2).

## Prior art

### The MCP specification

- [2025-11-25 Streamable HTTP, "Sending Messages to the Server"](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports#sending-messages-to-the-server):
  a POST with a request is answered with `application/json` or `text/event-stream`, and the
  client MUST support both. The stream MAY carry requests and notifications before the
  response, and they "SHOULD relate to the originating client request". The server SHOULD
  end the stream after the response. **Used:** this is the design. The same words are in
  [2025-06-18](https://modelcontextprotocol.io/specification/2025-06-18/basic/transports)
  and [2025-03-26](https://modelcontextprotocol.io/specification/2025-03-26/basic/transports),
  every revision Sonde speaks with sessions.
- The same page, "Listening for Messages from the Server": GET stream messages "SHOULD be
  unrelated to any concurrently-running JSON-RPC request". **Used:** what Sonde breaks now.
- The same page, item 6: the server SHOULD start a stream with a priming event (an event id
  and empty data), so the client can reconnect, and MAY close the connection and have the
  client poll. "Resumability and Redelivery": event ids and replay are MAY. **Not used:**
  without resumption a priming event has nothing to resume (D3).
- [2025-11-25 Progress](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/progress):
  progress MUST only name tokens of active requests and MUST stop after completion. It
  names no stream. **Used:** progress ends with its call's answer on the same stream, so
  none can follow it.
- 2026-07-28 Streamable HTTP, which 0073 implemented: progress goes only on its request's
  stream. **Used:** Sonde's implementation of it is the model.

### Other prior art

- The official [TypeScript SDK](https://github.com/modelcontextprotocol/typescript-sdk)'s
  Streamable HTTP server transport (`packages/server/src/server/streamableHttp.ts`) routes
  a message with a related request id to that request's POST stream, and others to the GET
  stream. Its answers are event streams by default; with `enableJsonResponse` a related
  notification is dropped, never sent on GET. Event ids and a priming event only with an
  event store. **Used:** the routing; Sonde keeps JSON for calls with no progress (D1).
- The [Python SDK](https://github.com/modelcontextprotocol/python-sdk)
  (`src/mcp/server/streamable_http.py`) does the same: `related_request_id` picks the
  POST's stream, JSON mode drops related notifications, priming only with an event store.
  **Used,** as above.

Both readings rest partly on a summary of the source rather than every line.

## Decisions

### D1. When a POST's answer becomes a stream

- **A (recommended): at the call's first progress.** The answer is written as JSON, as now,
  unless the call reports progress before it finishes; then the headers say
  `text/event-stream`, the progress follows, and the answer is the last event. It is what
  Sonde's 2026-07-28 answers do (`startModernStream()`), so the code is shared, and every
  other call is unchanged on the wire.
- B: whenever the request carries a `progressToken`. Simpler to state, but a client that
  always sends a token (the conformance suite's and some SDK clients do) gets every answer
  as a stream, for nothing.
- C: keep progress on the GET stream and hold the answer until the GET socket has written
  everything. It can't work: written is not received, and two connections give no order.

*Decided (2026-12-15):* A, as recommended.

### D2. Which notifications go on a POST's stream

- **A (recommended): only progress with that call's token.** It is the only notification a
  session sends on behalf of one request. Log messages, list changes and resource updates
  belong to the session and stay on the GET stream. Event streams (0075) exist only in
  2026-07-28, which already streams.
- B: also log messages sent while a call runs. Sonde can't tell which call a log line is
  from; most come from the application. It would move unrelated messages onto a request's
  stream, which the specification asks not to do.

*Decided (2026-12-15):* A, as recommended.

### D3. How the stream ends

- **A (recommended): the answer is the last event, then the connection closes**
  (`Connection: close`), with no event ids and no priming event, as 2026-07-28 answers do. A
  request pipelined behind it is read and dropped, and the client sends it again on another
  connection, as now for 2026-07-28. The SDKs send no ids or priming either without an
  event store.
- B: chunked transfer, so the connection stays open for the next request. Saves one TCP
  connection per call that reports progress, at the cost of a chunked writer Sonde doesn't
  have, used only here.
- C: event ids and resumption through `GET` with `Last-Event-ID`. A feature of its own, for
  connections that break mid-call, which on localhost they rarely do. Later, if asked for.

*Decided (2026-12-15):* A, as recommended.

### D4. Batches (2025-03-26)

A 2025-03-26 POST may carry several requests, answered now as one JSON array.

- **A (recommended): the stream carries each response as its own event as it is ready,
  and ends after the last.** The specification allows it, and a batch's progress then
  arrives in order too.
- B: batches never stream, and their progress stays on the GET stream. Less code, but the
  race stays for them.

*Decided (2026-12-15):* A, as recommended.

## Design

Each session gets a table of the POSTs it is answering, by request key
(`requestKey(id)`), next to its `notify`. `HttpTransport::dispatchPost()` adds an entry for
each request it waits on, a function that writes to that POST's socket, and removes it
when the POST is answered or its connection closes.

`ToolCall::reportProgress()` already runs its notification on the sessions' thread with
the call's session; it passes the call's request key too, through a new
`ServerPrivate::notifyRequest(session, key, method, params)`. That looks the key up in the
session's table:

- Found (an HTTP session POST): the function turns the POST's answer into an event stream
  if it isn't one yet (shared with `startModernStream()`), and writes the progress as an
  event. Above the write mark (0074) the progress is dropped, as it is on the GET stream.
- Not found on the local socket, which has no table: `notify`, the one stream, as now.
- Not found in an HTTP session (the POST's connection closed): dropped. The GET stream
  would break the specification's SHOULD, and nobody waits on the POST; the SDKs drop it
  too.

`finishPost()` learns the streamed case: if the answer became a stream, each response is
written as an event (one for a single request, one per request for a batch, D4), and the
connection closes after the last (D3). Otherwise JSON, as now. A cancelled lone request is
still answered with its error.

2025-11-25's `tools-call-with-progress` then passes every time. A unit test in
`tests/core` drives a session over HTTP with no GET stream: a tool that reports progress
three times answers with `text/event-stream`, three progress events before the result,
and a tool that reports none answers with JSON. Another, with a GET stream open, checks
that no progress reaches it.

The changelog says it under "Changed": clients in a session get a call's progress on the
POST's answer, which can now be an event stream; the guide on HTTP says so too.

## Alternatives considered

The decisions' options B and C. Also: always answering POSTs with event streams, as the
SDKs do by default. It changes every answer on the wire for nothing in the common case,
and a client's simplest path (read JSON) stays the one most calls take.

## Implementation notes

"Send a session's progress on its call's own answer (0118)" (2026-12-15):

- The 2026-07-28 stream flag and function became `answerStream` and
  `startAnswerStream()`, shared by both eras.
- A session marks itself `progressOnRequest` at its first HTTP POST; the local socket
  never does, so its progress still goes through `notify`.
- In a batch, a response that was ready before the answer turned into a stream is
  written when the batch completes, after those written as they came.
- The 2026-07-28 tests' reader of a streamed POST moved to the test support, as
  `StreamedPost`, for the session tests.
- The conformance suite's `tools-call-with-progress` passes; its client counts the
  progress it has when the answer arrives, which is now all of it.

"Fix three things the 1.17.0 review found in 0118" (2026-12-16):

- Input pipelined behind an answer that became a stream, already read when it became
  one, is dropped at once, as later input was; left unread, closing the connection could
  reset it and lose the stream's end. No test reaches the already-read case reliably; the
  test checks the behaviour around it.
- A request reusing the id of a call still running is refused (0074), and no longer
  takes the running call's place in `requestStreams`, which had left that call's progress
  with nowhere to go.
- A cancelled lone request whose answer became a stream gets no answer: the stream ends
  without one, as a 2026-07-28 stream does. Only a JSON answer needs the error.

## Open questions

- Is there a client Sonde's users use that sends a session POST but can't read an event
  stream answer? The specification says every client MUST, and the SDKs' servers stream
  by default, so it is unlikely; the smoke test's HTTP clients and `sonde`'s own will show
  it.

## References

- The failure: #112's first CI run, 2025-11-25 conformance, 2026-12-15.
- [Streamable HTTP, 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports).
