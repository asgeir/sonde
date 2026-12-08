# 0074: Limits in the protocol layer

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Fix the limits in the protocol layer (0074)" (2026-12-08) |
| **Created** | 2026-12-08 |
| **Updated** | 2026-12-08 |
| **Related** | [0002](0002-core-server.md) (the server), [0015](0015-threaded-transport.md) (the sessions' thread), [0033](0033-approving-clients.md) (approving clients), [0058](0058-a-call-that-blocks-the-main-thread.md) (blocked calls), [0073](0073-mcp-without-a-handshake.md) (MCP without a handshake), [0075](0075-the-events-extension.md) (the Events extension) |

## Summary

The full repository review of 2026-12-07 found seven faults in the protocol layer (its
group 4). A cancelled call leaves an HTTP POST or a whole batch unanswered. Input is
buffered without limit while a connection is busy. Nothing limits what is queued for
writing. Chunked bodies are decoded again from the start on every read. An `initialize`
sent as a notification holds a session slot for 30 minutes. `resources/read` and Sonde's
own methods have no concurrency limit. The session-expiry timer ignores `setLimits()`.
All seven are still there on 1.14.0. This document fixes them before 0073's phase 1, which
changes the same code. It adds one field to `ServerLimits`, at the end of the struct.

## Motivation

Each fault was checked against master at "Release 1.14.0" (2026-12-08).

| # | Fault | Where | What happens |
|---|---|---|---|
| 29 | A cancelled call never answers | `ToolCallPrivate::complete()` drops the reply; `dispatchPost()` and `handleBatch()` count replies down to zero | HTTP: the POST never gets a response; its connection stays busy for ever and holds one of the 32 connection slots. A batch, over HTTP or the local socket: cancelling one member loses the answers of all the others. `DELETE` or `Server::endSession()` during a POST does the same. |
| 30 | Input buffered without limit | `HttpTransport::onReadyRead()` reads everything before it looks at `busy` or `streaming` | A client sends without end on a GET stream, or while a long call or an approval is in progress, and the application's memory grows until it runs out. |
| 31 | Nothing limits what is queued for writing | every `write()`; nothing checks `bytesToWrite()` | A client that stops reading keeps receiving log notifications into its socket's buffer for ever. One that pipelines screenshots without reading grows memory by megabytes per request. |
| 32 | Chunked bodies decoded from the start on every read | `Http::decodeChunked()` | A body of one-byte chunks, sent slowly, costs quadratic CPU on the I/O thread, which is the GUI thread unless the server runs on a worker thread. |
| 33 | `initialize` as a notification | `HttpTransport::sessionFor()` matches the method without checking for an id | 32 such POSTs fill every session slot with sessions that nobody knows the id of, that `sessions()` doesn't list, and that the application can't end, for `sessionIdleTimeout` (30 minutes). The review said this skips approval; it doesn't, since the session is never admitted. |
| 34 | No concurrency limit on `resources/read` and Sonde's own methods | only `tools/call` checks `maxConcurrentToolCalls` | On a worker thread, with the GUI thread blocked, a flood of reads queues closures and timers on the GUI thread without limit. Sonde's own methods (`sonde/recordStart` and the others) have no start timeout either, so an HTTP POST for one waits as long as the GUI thread is blocked. |
| 35 | The session-expiry timer ignores `setLimits()` | the interval is set once, in `HttpTransport`'s constructor | Lowering `sessionIdleTimeout` after `listenHttp()` takes up to a minute to have effect; raising it leaves a 50 ms timer running. |

Goals:
- every request that expects an answer, inside or outside a batch, is answered or ended
  as the specification says, and no connection is held by a request that has gone;
- what a connection can make the application hold in memory is bounded, on both
  transports and in both directions;
- no work the client can start is unbounded in CPU or in queued work;
- 1.x stays source compatible.

Non-goals:
- denial of service by a client that has the token and is approved. Sonde is a debugging
  aid on one machine; the threat model in reference.md ("Who Sonde protects you from, and
  who not") says the agent is trusted. The limits here are against a client that misbehaves
  by accident (stops reading, leaks requests), and against unapproved processes;
- HTTP/2, or a rewrite of the HTTP parser.

## The MCP specification

Checked on 2026-12-08:
- **Cancellation**
  ([2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/cancellation),
  [2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28/basic/utilities/cancellation)):
  "receivers of cancellation notifications SHOULD … not send a response for the cancelled
  request", and "the sender of the cancellation notification SHOULD ignore any response to
  the request that arrives afterward". Under 2026-07-28 over HTTP, the client cancels by
  closing the response stream, so there is nothing to answer. Used in decision 1.
- **Streamable HTTP, 2025-11-25:** a POST with requests is answered with JSON or an event
  stream that ends with every response. The specification doesn't say what to send for a
  request that was cancelled while its POST was open. Decision 1 fills that gap.
- **Batches:** JSON-RPC 2.0 says the reply to a batch is an array of the responses, with
  none for notifications, and nothing at all if there are none. Used in decision 1.
- **The Events extension** ([SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415))
  has a signal for events skipped under back-pressure (`truncated`). 0075 uses it with
  decision 3's limit.
- Nothing in MCP sets limits on buffering, concurrency or sizes; those are the server's.

## Design

### No-decision fixes

These have one obvious fix, with no choice to discuss.

- **33.** `sessionFor()` treats a message as `initialize` only if it expects a response. A
  notification `initialize` falls through to the session-id path and gets today's `400`,
  "Missing Mcp-Session-Id header".
- **35.** `Server::setLimits()` reapplies the expiry timer's interval on the I/O thread,
  through a new private `HttpTransport::applyLimits()`.
- **30, on a stream.** Input on a connection that streams (a GET) is invalid: the
  response never ends, so nothing can follow it. Sonde closes the connection when any
  arrives. Today it is kept, and the comment on `Connection::streaming` says the opposite.
- **30, on a busy connection.** Every accepted socket gets `setReadBufferSize(64 KiB)`,
  and `onReadyRead()` returns without reading while the connection is busy, so TCP holds
  the client back. `finishPost()` already queues `onReadyRead()` again when the answer is
  written. (To be checked when implemented: that Qt keeps reading once the buffer drains
  below its size, on all three platforms. The test is a client that sends 10 MiB on a
  busy connection.)
- **32.** The parse state is kept per connection: where the head ends, the parsed head,
  the offset of the next chunk, and the body so far. `decodeChunked()` resumes from it
  and appends, so each byte is read once. The functions are internal (`httpparser_p.h`);
  their unit and fuzz tests change with them.

### 1. Cancelled calls (fault 29)

Inside Sonde, a cancelled call always completes: `ToolCallPrivate::complete()` hands the
transport an empty answer meaning "no reply", instead of nothing at all. Each transport
then does what the specification asks:

| Where | Answer to a cancelled request |
|---|---|
| Local socket, single request | Nothing, as today |
| Local socket or HTTP, batch | Left out of the array; the others are sent. If every member was cancelled, nothing (local socket) or `202` (HTTP) |
| HTTP, single request in a POST | A JSON-RPC error, code `-31004`, "cancelled" (see below) |
| HTTP, 2026-07-28 (0073 phase 2) | Nothing: the client cancelled by closing the stream |

Decision 1 is about the HTTP single-request row.

### 2. Who counts against `maxConcurrentToolCalls` (fault 34)

`resources/read` and Sonde's own methods count in the same per-session total as
`tools/call`. A request over the limit gets the error that a tool call over it gets
today. Sonde's own methods get the same start timeout as resource reads
(`guiResponseTimeout`, on a worker thread only), so a POST for one isn't held for as long
as the GUI thread is blocked. Decision 2 is about whether to reuse the field.

Not counted: requests answered at once on the I/O thread (`tools/list`,
`resources/list`, `server/discover` and the like), and, under 0075, `events/stream` and
`events/poll`. The Events extension requires that streams be exempt from any general
limit, and a poll is answered from the event buffer without waiting.

### 3. What is queued for writing (fault 31)

Each connection has a high-water mark: the bytes its socket has not yet sent
(`bytesToWrite()`). Above it:
- **No new requests are read** from that connection until it drains below half the mark
  (back-pressure, as fault 30's fix does for input). A response already started is always
  written whole, however large: a screenshot is never cut.
- **Notifications to it are dropped:** log notifications, `resources/updated`,
  `list_changed` and progress. When it drains, one log notification at warning level
  says how many were dropped, if the session receives log notifications. An events stream
  (0075) skips its events instead and says so with `truncated`, which is the extension's
  signal for a gap.

Nothing is closed for being slow: an agent that is busy thinking for a minute is normal,
and it would only reconnect to the same backlog.

Decision 3 is about where the mark comes from.

## Decisions to make

Each with a recommendation first.

### 1. A cancelled request in an HTTP POST

- **Recommended: answer it with a JSON-RPC error, `-31004`, "cancelled",** in the block of
  Sonde's own codes that 0073's decision 7 opened (`-31001` to `-31003`), for both eras.
  An HTTP request must get some response; the specification asks the client to ignore one
  that arrives after a cancellation, so this costs the client nothing, and it frees the
  connection at once.
- *Answer `202` with no body,* as for a POST of notifications only. Shorter, but a client
  waiting on a POST that held a request may treat a body-less `202` as a protocol error
  rather than ignore it.
- *The tool's "Cancelled" result (`isError: true`) for `tools/call`, an error for the
  rest.* That is a result the client is told to ignore, dressed as a real one; an error
  says what happened.

### 2. One limit for tools, reads and Sonde's own methods, or two

- **Recommended: the same `maxConcurrentToolCalls`,** with its documentation saying it
  counts every request that runs on the application's thread: tool calls, resource reads,
  and Sonde's own methods. A client rarely has more than a few of each in flight, and 16
  is far above that. No new field to explain.
- *A second field, `maxConcurrentRequests`, for reads and methods.* Clearer by name, but
  one more number nobody will tune, and the old name can't change in 1.x anyway.

### 3. The write high-water mark

- **Recommended: a new field at the end of `ServerLimits`, `maxPendingWriteBytes`,**
  default 64 MiB, per connection; 0 means no limit, as the other limits use 0. Large
  enough that a few full-size screenshots in a row never reach it, and a test can set it
  small. Adding a field at the end is source compatible and allowed in a minor release
  (reference.md, "Stability"), so this goes in 1.15.0.
- *Derived from `maxRequestBytes`* (four times it, 16 MiB by default). No API change, but
  a mark tied to a limit on the other direction is surprising, and an application that
  raises its request limit for big QML files raises the write mark without knowing.
- *A fixed constant.* Untestable without waiting for 64 MiB to pile up.

### 4. `sessionIdleTimeout` of 0

Today it ends an idle session at once (within the timer's 50 ms), unlike every other limit
in the struct, where 0 means "no limit".
- **Recommended: 0 means sessions never expire,** documented in `server.h`. Nobody sets 0
  to mean "expire at once": with that setting every session dies between two requests. So
  it is a fix, listed in the changelog.
- *Leave it, and document it.* Consistent with today, inconsistent with the rest.

### 5. Where this lands

- **Recommended: its own pull request, before 0073's phase 1,** on master, in 1.15.0 with
  phase 1. Phase 1 rewrites `dispatch.cpp`, the sessions and the bridge; landing the fixes
  first means phase 1 builds on code with tests for these cases, and keeps each pull
  request reviewable.
- *Folded into phase 1.* One pull request fewer, but a large diff mixing fixes with new
  protocol.

## Alternatives considered

- **Closing a connection that stops reading** instead of back-pressure. Simpler, but an
  agent pausing for a long time is normal, and it would lose answers to calls it made.
- **Limiting the total across connections** instead of per connection. A total needs
  a policy for whom to hold back when it is reached; per connection, the client at fault
  is the one held back.

## Implementation notes

"Fix the limits in the protocol layer (0074)" (2026-12-08):
- A cancelled call reaches its transport as an empty response (`ReplyFunction`'s
  documentation says so); the trace (0056) skips it.
- The write mark is checked in each transport, where the socket is: a notification over it
  is counted and dropped in the session's `notify`, and requests stop being read in
  `onReadyRead()` and between lines or requests. `bytesWritten` resumes them, through a
  queued call, since Qt can emit it from inside a write. The HTTP stream's `: ping` is
  skipped over the mark too.
- The local socket gets the same 64 KiB read buffer as HTTP, so a connection held above
  the mark holds its client back instead of filling Sonde's buffer.
- The parser keeps its state in `Http::ParseState`, an optional last argument of
  `parseRequest()`; without it, a call parses from the start as before, which the unit and
  fuzz tests still use. The fuzzer now also feeds each input a byte at a time and checks
  the result is the same.
- The "too many" message stays "Too many tool calls in progress", adding "resource reads
  included", so that what clients and the guides match on doesn't change.
- Not covered by a test: the HTTP side of the write mark (the local socket's test covers
  the shared rule; a TCP socket's buffers are megabytes, too slow to fill in a unit test).
- The chaos test's invariant (0029) said nothing is sent for a cancelled request; it now
  accepts `-31004` for one over HTTP, and fails it anywhere else. CI's chaos and TSan jobs
  found this on the first push.
- The open question about `setReadBufferSize()` is answered by a test that sends 1 MiB
  behind a busy request and expects it read once the call is answered
  (`ALargeRequestBehindABusyOneIsReadOnceItIsAnswered`), on every platform in CI.

## Decisions

All five accepted as recommended, 2026-12-08:
1. **A cancelled request in an HTTP POST gets a JSON-RPC error, `-31004`, "cancelled",**
   in both eras; in a batch the cancelled member is left out.
2. **`resources/read` and Sonde's own methods count against `maxConcurrentToolCalls`,**
   with tool calls; its documentation says it covers every request that runs on the
   application's thread.
3. **A new field at the end of `ServerLimits`, `maxPendingWriteBytes`,** 64 MiB by
   default, per connection, 0 for no limit; in 1.15.0.
4. **A `sessionIdleTimeout` of 0 means sessions never expire,** a fix listed in the
   changelog.
5. **Its own pull request, before 0073's phase 1,** both in 1.15.0.

## Open questions

- Whether `setReadBufferSize()` resumes reading reliably on Windows once drained (see the
  no-decision fixes). If not, the fallback is to read and drop the connection above
  `maxHeaderBytes + 2 × maxRequestBytes` with `413`, the cap the parser already uses.

## References

- The review's list, faults 29 to 35 (private, 2026-12-07).
- `src/core/toolcall.cpp`: `ToolCallPrivate::complete()`, `cancel()`.
- `src/core/httptransport.cpp`: `onReadyRead()`, `sessionFor()`, `dispatchPost()`,
  `finishPost()`, `expireSessions()`, `expireConnections()`.
- `src/core/localtransport.cpp`: `onReadyRead()`, `handleLine()`, `handleBatch()`,
  `Connection::write()`.
- `src/core/httpparser.cpp`: `parseRequest()`, `decodeChunked()`.
- `src/core/dispatch.cpp`: `handleMessage()`, `startResourceRead()`, `startMethod()`,
  `handleToolsCall()`.
- `src/core/server.cpp`: `setLimits()`, `sendLogMessage()`, `notify()`.
- `src/core/sonde/server.h`: `ServerLimits`.
- `tests/core/test_httpparser.cpp`, `tests/fuzz/fuzz_http_parser.cpp`,
  `tests/core/test_limits.cpp`, `tests/core/test_sessions.cpp`.
