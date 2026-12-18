# 0005: Events

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-29 (after the fact) |
| **Updated** | 2026-11-29 |
| **Implemented in** | "Add QtMcp: an embeddable MCP server for Qt 6.8+ applications" (2026-11-29); fixes in "Fix code review findings: UB on client input, lifetimes, complexity" (2026-11-29), "Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29) |
| **Updated by** | [0009](0009-signal-watches.md) (the `signals` source), [0022](0022-qml-binding-inspection.md) (categories captured for Sonde only), [0013](0013-models-state-and-layout.md) (the `stalls` source), [0015](0015-threaded-transport.md) (events are recorded on the emitting thread, and read on the worker), [0131](0131-what-an-input-logged.md) (an input's reply gives the events it caused) |
| **Related** | [0011](0011-qml-windows.md) (events in QML) |

## Summary

Anything that happens in the application can become an *event*:
- a Qt log message, through `LogEventSource`;
- a signal emission, through `signal_watch`;
- a main-thread stall;
- the application's own events, through `EventSource`.

The server numbers events and keeps them in a ring buffer. Clients read
them with `event_read`, wait for them with `event_wait`, subscribe to
`events://<source>` resources, and receive them as MCP log notifications.

## Motivation

After acting, an agent needs to know what the application *did*.
Screenshots show the result, but not "the save failed with a warning", or
"the request timed out". The Qt log usually says. An agent also needs to
*wait* for something to happen, without sleeping and polling.

MCP log notifications alone aren't enough. Many clients don't show them to
the model, and they can't be read back later or waited for.

## Design

- **`EventSource`:** a named stream. `emitEvent()` is safe from any thread:
  from another thread the event is queued to the source's thread. Add
  sources with `Server::addEventSource()`.
- **The buffer:** the newest 5000 events, each numbered with an increasing
  sequence number. `event_read` filters by source, level, category, text,
  regular expression and `sinceSequence`. It pages, and says when older
  events were dropped.
- **`event_wait`:** waits up to a timeout for the first matching event
  after `sinceSequence`. Note `lastSequence` before acting, then wait from
  it, and nothing that happened in between is missed.
- **`LogEventSource`:** a Qt message handler.
  - It *chains* to the previous handler, so the console output stays.
  - It follows Qt's logging rules.
  - Only one can be active per process; a second one reports that it is
    inactive.
- **Each source is also** a subscribable resource (`events://name`), and
  each event an MCP `notifications/message` at its level.

## Alternatives considered

- **Log notifications only:** clients often ignore them, and there's no
  history and no way to wait.
- **Tailing a log file:** applications don't all log to files, and the
  sequence numbers and waiting would be lost.

## Implementation notes

- **An automatic clang-tidy fix** moved `m_active = true` into a
  constructor's initializer list. A second, *inactive* `LogEventSource` then
  believed it was active, and its destructor would have removed the first
  one's message handler. It was found and fixed by hand. The lesson, to
  read tool-generated diffs as carefully as hand-written ones, is in
  [reviewing.md](../guide/reviewing.md).
- **"Fix code review findings: UB on client input, lifetimes, complexity" (2026-11-29):** destroying a `LogEventSource` restored *its* previous handler
  even when another handler had been installed after it, which broke the
  chain. It now only restores the handler if its own is still the current
  one.
- **Later additions:**
  - the `signals` source ([0009](0009-signal-watches.md));
  - the `stalls` source, whose stalls while the application is in the
    background are marked as such since "Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29)
    ([0013](0013-models-state-and-layout.md));
  - the `sonde` object in agent-made QML windows, which receives every
    event ([0011](0011-qml-windows.md)).

## References

- `src/core/events.cpp`, `eventsource.cpp`, `logeventsource.cpp`
- [using.md, "The application log and other events"](../guide/tools.md#the-application-log-and-other-events)
- `tests/core/test_events.cpp`
