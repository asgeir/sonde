# 0110: A call's log before its reply

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-14 |
| **Updated** | 2026-12-14 |
| **Implemented in** | "Record a call's log before its reply (0110)" (2026-12-14) |
| **Updates** | [0015](0015-threaded-transport.md) (phase 5: when a main-thread log line reaches the buffer) |
| **Related** | [0005](0005-events.md) (events), [0102](0102-what-the-non-qt-api-lacks.md) (`Sonde::log()`) |

## Summary

With a server thread, a line a tool call logs on the main thread can reach the event
buffer after the call's reply. An agent that calls `object_set` and then `event_read`
may not find the line its own call logged. This design records those lines just before
the reply leaves the main thread, so a call's log is in the buffer by the time its
result arrives.

## Motivation

The Windows job of "Reach a project's socket when it has no URL (0109)" (2026-12-14)
failed one smoke check, "debug-level category logging captured", in the run with
`SONDE_THREADED=1`. The check sets `colorCombo`'s `currentIndex`, whose handler logs
"Color changed to Blue" with `qCDebug`, and then calls `event_read`. It found nothing.

The cause:

- **The log handler queues a line logged on the main thread.** `post()` in
  `src/core/logeventsource.cpp` emits `eventOccurred` directly for another thread's
  line, which 0015's phase 5 added so that lines arrive while the main thread is
  blocked. For a line on the source's own thread, the main thread, it still queues the
  emission with `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`. The reason is
  in its comment: the handler runs inside whatever code logged, and the signal's other
  receivers on the main thread shouldn't run there. `Sonde::log()` lines (0102) on the
  main thread are queued the same way.
- **The reply doesn't wait for that queue.** `ToolCallPrivate::complete()` hands the
  reply to the server thread through `link->run()` as soon as the call finishes.
- **`event_read` is answered on the server thread** (`addThreadSafeTool`, in
  `src/core/events.cpp`), from the buffer, without the main thread.

So when the main thread has other queued work ahead of the log line, the next call's
`event_read` can run first. A spike test reproduced it on macOS every time: a tool that
queues 500 ms of other work, then logs, then returns. `event_read` straight after its
reply found 0 events, and the same read a second later found the line.

Without a server thread nothing goes wrong in practice: the next request comes in through
the main thread's event loop, which delivers the queued line first. Nothing guarantees
that order, though.

## Prior art

### The MCP specification

Checked against revision 2026-07-28, the one modelcontextprotocol.io presents.

- **[Logging](https://modelcontextprotocol.io/specification/2026-07-28/server/utilities/logging),
  "Per-request log level":** a server may send a request's `notifications/message` "on
  the response stream of that request, before the final response". *Used as the model:*
  a call's log comes before its result. The feature is deprecated in this revision, and
  0073 sends Sonde's events to modern clients without it, so this design changes nothing
  on the wire.
- **[Transports](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports):**
  says how messages are carried, and nothing about their order. *Not applicable.*
- **[Events extension](https://github.com/modelcontextprotocol/ext-events/blob/main/specification/beta/events/events.mdx)
  (Beta):** each event carries a cursor, the subscription's position after it, and core
  notifications keep their own mechanisms. It doesn't say whether an event a request
  caused must be visible by the time of the response. *Watched:* Sonde's sequence numbers
  are its cursor (0075), and this design makes them include a call's own lines.

### Other prior art

- **`QCoreApplication::sendPostedEvents(receiver, QEvent::MetaCall)`** delivers, on the
  calling thread, the queued calls posted to one object, and nothing else. *Used:* it
  drains the log source's queued lines without changing how the handler queues them.
- **Loggers that flush at a boundary,** such as spdlog's `flush_on` and a web server's
  per-request log flush: the log is complete at a known point, not at each line.
  *Used* in spirit: the boundary is the reply.

## Decisions

### D1. How a call's log reaches the buffer before its reply

- **A (recommended): drain the log source's queue just before the reply leaves the main
  thread.** Where the main thread hands a reply to the server thread, it first delivers
  the log source's queued lines with `sendPostedEvents(source, QEvent::MetaCall)`. The
  handler still queues, so receivers still don't run inside a `qDebug()`. They run at
  the reply instead, a point Sonde chooses, as they do for `emitEvent()` from a tool. It
  costs one `sendPostedEvents` per reply, which finds nothing to do on most calls. A spike
  checked the mechanism: with the tool calling `sendPostedEvents` before it returns, the
  `event_read` straight after found the line in 5 runs of 5, against 0 of 5 without.

*Decided (2026-12-14):* A, as recommended.
- B: record a main-thread line in the handler, as another thread's line is. This is the
  smallest change to the buffer. But the other receivers of `eventOccurred` on the main
  thread would then run inside whatever code logged, even inside Qt's own code while it
  holds a lock. That is the risk the queue was kept for in phase 5.
- C: have `event_read` and `event_wait` wait for the main thread to empty its queue
  first. The reply would be right, but these tools were moved to the server thread so
  that they answer while the main thread is blocked (0015, phase 5). A wait would give
  that up, or need a timeout that brings the race back.
- D: document the order, and tell agents to use `event_wait`. This costs nothing, but
  it leaves the trap where agents fall into it: `event_read` after an input or a set is
  how an agent checks what its call did.

### D2. Which replies drain the queue

- **A (recommended): every reply sent from the main thread.** That means tool calls
  (`ToolCallPrivate::complete()`), other methods (`startMethod()`) and resource reads.
  It is one rule with nothing to remember, and a resource read can log as a tool can. An
  early answer (0058) isn't one of them: the server thread sends it while the main
  thread is blocked, so there is nothing to drain.
- B: tool calls only. This covers the case that failed, but a reader that logs would
  keep the race, and the rule would be harder to state.

*Decided (2026-12-14):* A, as recommended.

## Design

- **A drain.** `LogEventSource` gets a private static function,
  `Detail::deliverQueuedLogLines()`. On the active source's thread it calls
  `QCoreApplication::sendPostedEvents(source, QEvent::MetaCall)`. On any other thread it
  does nothing, since lines from there are already recorded. It holds the state mutex
  only to find the source, as `post()` does, and calls `sendPostedEvents` outside it.
- **Where it runs.** It runs just before each `link->run()` or `io->run()` that carries
  a reply from the main thread: in `ToolCallPrivate::complete()`, `startMethod()` and
  `startResourceRead()`. Both threading modes run it. Without a
  server thread it makes guaranteed what the event loop's order gives today.
- **What it covers:** lines from `qDebug()` and the other Qt macros, and from
  `Sonde::log()`, logged on the main thread before the call finishes. A line logged later,
  by a timer the call started for example, isn't the call's, and comes when it comes.
  The same goes for a call answered early (0058) while the main thread is still blocked:
  its later lines come after the reply.
- **Tests.** The spike becomes a test in `test_threading.cpp`: a call that queues other
  work and logs, then an `event_read` straight after its reply finds the line. A second
  test covers a resource reader that logs. The smoke check stays as it is, since it
  checks what agents do.
- **Docs:** tools.md's "The application log and other events" says that a call's own log is
  there by the time its reply is, and 0015 gets "Updated by 0110".

## Open questions

- Should events from `emitEvent()` on another thread, made while a call runs, be covered
  too? They are recorded as they come, so they are in the buffer already, unless the
  other thread is still working when the call returns. That is ordinary concurrency, and
  not this design's concern.

## Implementation notes

Implemented as designed, in "Record a call's log before its reply (0110)" (2026-12-14):
`Detail::deliverQueuedLogLines()` in `src/core/logeventsource.cpp`, declared in
`log_p.h`, and called in `ToolCallPrivate::complete()`, `startMethod()` and
`startResourceRead()`. It stays outside the state mutex because the emissions run
receivers, and one that logs would take that mutex again, which isn't recursive. Tested
by `Threading.ACallsLogIsInTheBufferByItsReply` and
`Threading.AResourceReadsLogIsInTheBufferByItsReply`, which fail 3 of 3 with the drain
turned off. The same commit moves 0108's changelog entry out of 1.16.0, where it had
gone under the first "Fixed" heading in the file.

## References

- [0015](0015-threaded-transport.md), phase 5's implementation notes
- [0005](0005-events.md)
- [0058](0058-a-call-that-blocks-the-main-thread.md) (calls answered early)
- [0102](0102-what-the-non-qt-api-lacks.md) (`Sonde::log()`)
