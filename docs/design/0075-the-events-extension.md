# 0075: The Events extension

| | |
|---|---|
| **Status** | Accepted; phases 1 and 2 implemented |
| **Created** | 2026-12-08 |
| **Updated** | 2026-12-08 |
| **Related** | [0005](0005-events.md) (events), [0038](0038-bridge-before-the-application.md) (the bridge before the application), [0048](0048-handing-control-between-user-and-agent.md) (handing control), [0061](0061-stalls-while-they-last-and-every-thread.md) (stalls), [0073](0073-mcp-without-a-handshake.md) (MCP without a handshake), [0074](0074-protocol-limits.md) (limits in the protocol layer) |

## Summary

MCP's Events extension (`io.modelcontextprotocol/events`,
[SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415), Final,
Beta) is the specified way for a server to offer streams of events: typed, with arguments,
resumable from an opaque cursor, and delivered by polling, by a long-lived push request, or
by webhook. Sonde's event buffer (0005) is already that shape. This document proposes that
Sonde offer each event source as an event type, by poll and push, to clients that speak
2026-07-28. It replaces the log notifications that 0073 stops sending to those clients,
because logging is deprecated. `event_read`, `event_wait` and the `events://` resources
stay. Nothing in the C++ API changes.

## Motivation

Sonde's events reach an agent four ways today: the `event_read` and `event_wait` tools,
the `events://` resources with `resources/updated`, and every event as a
`notifications/message` log notification. Under 2026-07-28, logging is deprecated
([SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577)) and a
server must not send log notifications that a request didn't ask for, so 0073 (decision 4)
sends none to modern clients. Their only way to hear of an event without asking is then
`resources/updated` on `events://`, which says "something changed" and makes the client
read the whole buffer again.

What the extension adds for Sonde's users:
- **An agent woken by the application.** A handover (0048) or a stall (0061) is what
  the extension is for: a client that supports push can wake the agent when it happens,
  instead of the agent spending its turn in a ten-minute `event_wait`.
- **Resuming without loss.** A cursor carries over a reconnection of the bridge, or a
  restart of the client, and `truncated` says honestly when events were lost.
- **The specified shape** rather than Sonde's own, for the clients and SDKs that build on
  it.

The limit is today's clients. The specification's client matrix (checked 2026-12-08) lists
push in OpenCode and fast-agent, polling in fast-agent, and webhooks in ChatGPT, Hermes,
OpenClaw and Eve. Claude Code and the editors have none. So this is mainly about replacing a
deprecated path with the specified one, and being ready, not an immediate gain for most
agents.

Goals:
- every event source, Sonde's and the application's own, is an event type a modern client
  can poll or stream;
- a client resuming with a cursor gets every event it missed that is still buffered, and
  `truncated` when some aren't;
- through the bridge, a stream survives the application going away and coming back, as
  0073's subscriptions do;
- approval (0033) applies before any event is delivered.

Non-goals:
- webhooks (decision 3);
- the extension for legacy clients (decision 5);
- a public way for an application's own sources to describe their `data` (decision 7).

## The MCP specification

Read on 2026-12-08:
[the SEP](https://modelcontextprotocol.io/seps/3415-events-extension) (Final, created
2026-10-05, merged 2026-11-19), and the normative text,
[`specification/beta/events/events.mdx`](https://github.com/modelcontextprotocol/ext-events/blob/main/specification/beta/events/events.mdx)
in `modelcontextprotocol/ext-events` (Beta, no `revision` string). Also the
[overview](https://modelcontextprotocol.io/extensions/events/overview), the
[client matrix](https://modelcontextprotocol.io/extensions/client-matrix), and the
conformance suite's draft scenarios
([conformance#521](https://github.com/modelcontextprotocol/conformance/pull/521), open:
`events-discovery`, `events-poll`, `events-push`, and two for webhooks).

What the extension is, in the parts Sonde uses:
- **Declared** in `server/discover`, under `capabilities.extensions`, with one setting,
  `listChanged`. Defined for 2026-07-28 and later only: it relies on per-request
  capabilities, `server/discover` and `subscriptions/listen`.
- **`events/list`**: event types, each with `name`, `description`, `delivery` (any of
  `poll`, `push`, `webhook`), `inputSchema` for its arguments and `payloadSchema` for its
  `data`.
- **`events/poll`** with `name`, `arguments`, `cursor`, `maxAgeMs`, `maxEvents`; the result
  has `events`, `cursor`, `truncated`, `hasMore` and `nextPollMs`.
- **`events/stream`**, a long-lived request with `name`, `arguments`, `cursor`,
  `maxAgeMs` and `heartbeatMs`. Its notifications, each tagged with the request id as
  subscription id: `notifications/events/active` (first, and again after a gap),
  `…/event`, `…/heartbeat` (the server MUST send one when `heartbeatMs` passes in
  silence), `…/error` (recoverable) and `…/terminated`. Server SDKs MUST exempt it from
  any general limit on concurrent requests. On stdio it ends with `notifications/cancelled`.
- **Each event** has `eventId`, `name`, `timestamp`, `data` and, when pushed, `cursor`.
- **Cursors** are opaque. `null` means "from now". `maxAgeMs` moves the start no earlier
  than that age. `truncated: true` is the only signal that events were skipped; the
  client persists the fresh cursor and carries on. The text is silent on an unknown or
  invalid cursor, and on restarts for poll and push.
- **Errors:** `-32602`, and `NotFound` `-32023`, `Forbidden` `-32024`,
  `ResourceExhausted` `-32025`, `Unsupported` `-32026`.
- **`notifications/events/list_changed`**, on `subscriptions/listen` streams that asked
  for it with `eventsListChanged`. Its parameters aren't specified.
- Log notifications, `resources/updated` and progress "are unaffected by this extension".

Verdicts: the extension is **used** for poll and push. **Webhooks are not** (decision 3).
**Tasks**
([SEP-2663](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2663)) was
considered for "wait until the user hands back" and is not a fit: a task is the result of
one request, not a stream.

## Design

### Event types

One type per event source, named as the source: `log`, `stalls`, `focus`, `signals`,
`handover`, and each source the application adds with `Server::addEventSource()`. The
name is already the `events://` resource's and `event_read`'s `source` filter value, so
an agent meets one name everywhere. `delivery` is `["poll", "push"]` for every type.

The description is the source's `description()`.

`inputSchema`: the filters of `event_read` that apply within one source, all optional:
`minLevel`, `category`, `contains`, `regex`. An invalid regex is `-32602`, as it is an
error in `event_read`.

`payloadSchema`: an object with the fields of `Event::toJson()` but for the source,
which is the type's name: `sequence`, `level`, `category`, `message`, and `data`, an
object whose contents depend on the source. The event's `timestamp` is the extension's own
field.

Sonde's own sources (`log`, `stalls`, `focus`, `handover`, `signals`) describe their `data`
in full: a schema written by hand for each, set through a private hook on `EventSource`
(decision 7). For any other source `data` stays `{"type": "object"}`. A unit test checks
every built-in source's events against its schema, so the two can't drift apart.

### Cursors and event ids

A cursor is `<instance>:<sequence>`, where `<instance>` is a random 64-bit value chosen
when the server is created, and `<sequence>` the last event's sequence number. The event id
is the same string for the event itself. To the client both are opaque.

| Cursor given | Delivery starts | `truncated` |
|---|---|---|
| `null`, or none | after the newest buffered event | false |
| This instance, still in the buffer | after it | false |
| This instance, older than the buffer's oldest | at the oldest buffered event | true |
| Another instance (the application restarted) | at the oldest buffered event | true |
| Not of this form | — | error `-32602` |

`maxAgeMs` moves the start later, never earlier, and sets `truncated` if it skips events
after the cursor, as the specification asks. A sequence number later than any yet
recorded, from this instance, can't happen; it is treated as "from now".

Filters apply after the cursor: events that don't match are skipped without being
truncation. The cursor returned is always the newest event *looked at*, matched or not,
so a quiet filter doesn't make the next poll rescan the buffer.

### Polling

`events/poll` is answered at once, on the I/O thread, from the buffer, as `event_read`
is. `maxEvents` defaults to 100 and is capped at 1,000; `hasMore` is true when more
matching events follow. `nextPollMs` is 1,000 when there were events and 5,000 when there
were none; the specification has clients apply a floor of 1,000 anyway.

### Pushing

`events/stream` answers with `notifications/events/active` at once, then sends the
buffered events from the cursor, then each new matching event as it is recorded, all
tagged with the request id. Heartbeats go out when nothing else has for `heartbeatMs`.

A stream ends when the client cancels it, when its connection closes, or with
`notifications/events/terminated`:
- `NotFound` (`data.kind: "event"`) when its source is destroyed;
- when the server closes, after a completion result, as 0073 does for
  `subscriptions/listen`.

Back-pressure (0074, decision 3): while the connection is above its write mark, the
stream's events are skipped; when it drains, the stream sends `notifications/events/active`
with `truncated: true` and the cursor of the newest event skipped, then carries on. This
is the extension's own signal for a gap, so a slow client loses events visibly, never
silently.

Events reach streams from the event buffer's existing flush on the I/O thread, the one
that sends log notifications today, so nothing new crosses threads.

### Eras and approval

The extension is declared, and `events/*` answered, only for requests in the 2026-07-28
era. A legacy request for `events/list` gets "Method not found", as the specification
asks of a server that didn't declare it.

`events/list`, `events/poll` and `events/stream` wait for approval like every other
request but `server/discover` (0073, decision 2). A refusal fails them with `-31001`.

### The event list changing

Sources come and go at run time, so the extension is declared with `listChanged: true`.
When a source is added or destroyed, each `subscriptions/listen` stream that asked for
`eventsListChanged` gets `notifications/events/list_changed`, with empty parameters, as
the specification leaves them unspecified.

### The bridge and `sonde view`

The bridge relays the extension's requests and notifications like any others. It keeps,
for each open `events/stream`, the last cursor it relayed. When the application goes
away behind it (0038):
- it sends heartbeats on the client's open streams itself, at their granted interval,
  with that cursor, so the client doesn't take the stream for dead;
- when the application returns, it sends each stream's `events/stream` again with that
  cursor in place of the client's original, and drops the second
  `notifications/events/active` unless it says `truncated: true`, which it passes on.

So after a restart of the application, the client sees one `active` with
`truncated: true` (the instance changed) followed by the new instance's events, and after
a reconnection without a restart it sees nothing at all.

`sonde view` (0071) reads events with `event_read` as before; it is a legacy client until
0073's phase 3.

### Phases

1. **The local socket and the bridge,** after 0073's phase 1 (which brings
   `server/discover`, the modern era and `subscriptions/listen`) and 0074 (which brings
   the write mark). Polling, pushing, list changes, the bridge. Tests: unit tests against
   raw JSON-RPC for each row of the cursor table, filters, `hasMore`, heartbeats, a
   destroyed source, back-pressure; the smoke test streaming through the bridge across an
   application restart; `tests/smoke/sweep.py` polling every type against the application
   with worker threads.
2. **HTTP,** with 0073's phase 2, which brings event-stream answers to POSTs.
3. **The conformance suite's events scenarios,** when the suite design (proposed next in
   the queue) runs the suite, if the scenarios have left draft by then.

## Decisions to make

Each with a recommendation first.

### 1. One event type per source, or one for all

- **Recommended: one per source.** Each type then has its own description, which is what
  tells an agent what `stalls` or `handover` is for, and a client can subscribe to just
  the handover. It matches `events://<source>` and the per-source buffer filter. The cost
  is a list that changes as sources come and go, which `list_changed` covers.
- *One type, `events`, with a `source` argument,* as `event_read` has. A fixed list, but
  one generic description, and a payload schema that can say nothing specific.

### 2. Cursors after a restart, or out of the buffer

- **Recommended: deliver from the oldest buffered event, with `truncated: true`,** for both.
  A restart is exactly when an agent wants what happened since: the new instance's first
  events are usually the ones that matter (why it restarted, its first warnings). The
  instance in the cursor is what lets Sonde tell a restart from an old cursor of the same
  run, so it never replays the wrong events.
- *From now, with `truncated: true`.* Allowed by the specification, and simpler, but it
  throws away the events most likely to explain a restart.
- *An error.* The specification defines none for a bad cursor and has clients handle gaps
  through `truncated`, so an error would leave clients with no defined recovery.

### 3. Delivery modes

- **Recommended: poll and push; no webhooks.** A webhook has the application POST to an
  `https` URL the client gives: an outbound network call from a debugging aid, which needs
  SSRF checks, TLS, signing, retries, endpoint verification, and subscriptions persisted
  across restarts for those without expiry. The clients that support only webhooks are
  hosted (ChatGPT and the like), and can't reach Sonde, which listens on the local machine,
  anyway.
- *Poll only.* Less to build, but push is what wakes an agent, the main gain.

### 4. Limits on streams

- **Recommended: at most `maxConcurrentToolCalls` (16 by default) open streams per
  connection, counted apart from the calls** (the specification requires that streams not
  count against a general limit). Over it, `ResourceExhausted` with `data.limit:
  "subscriptions"` and `data.max`. Heartbeats: the client's `heartbeatMs`, held between 5 s
  and 60 s, 30 s when it gives none. No new field in `ServerLimits`.
- *A new field, `maxEventStreams`.* One more number for a limit nobody has reached.
- *No limit.* Each stream costs a little memory and a filter run per event, so a client
  that leaks streams slows every event down.

### 5. Legacy clients

- **Recommended: the extension for 2026-07-28 requests only,** as the specification
  defines it. Legacy clients keep log notifications, which aren't deprecated for them, and
  `event_wait`.
- *Also for legacy clients,* declared in `initialize`'s capabilities (the extensions
  framework, SEP-2133, allows that). But the extension leans on `subscriptions/listen`,
  which legacy clients don't have, and no client is known to use it that way.

### 6. The log notifications to legacy clients

- **Recommended: unchanged.** 0073 already stops them for modern clients. For legacy
  clients they are the only push there is, and removing them is a 1.x behaviour change
  and, after SEP-2596's twelve months, a 2.0 question.
- *Off by default for legacy clients too.* Less traffic for agents that never read them,
  but some do, and nothing replaces them in that era.

## Alternatives considered

- **Tasks** (SEP-2663) for a wait on a handover: a task is the result of one request, and
  an event stream is what a handover is.
- **`resources/updated` on `events://`** as the only push for modern clients, which is
  what 0073 alone leaves. It says only that something changed, so the client reads the
  buffer again, with no cursor and no notion of a gap.

## Decisions

All six accepted as recommended, 2026-12-08:
1. **One event type per source,** named as the source.
2. **A cursor from another instance, or older than the buffer, delivers from the oldest
   buffered event with `truncated: true`.**
3. **Poll and push; no webhooks.**
4. **At most `maxConcurrentToolCalls` open streams per connection, counted apart from
   calls;** heartbeats held between 5 s and 60 s, 30 s by default; no new field.
5. **The extension for 2026-07-28 requests only.**
6. **Log notifications to legacy clients unchanged.**

Open questions settled as decisions 7 and 8, 2026-12-08:
7. **Schemas for the built-in sources only, through a private hook.** No public
   `EventSource::setDataSchema` in phase 1. Its shape has questions only a user can
   answer well (a plain `QJsonObject` or something checked; whether it can change after
   the source is added, which would need `listChanged`; whether `data` is checked against
   it), and nothing is known to read `payloadSchema` yet. The private hook can become the
   public API once those are answered. Rejected: no schemas at all (an agent can't tell
   what a stall's `data` holds); the public setter now (frozen for 1.x before anyone has
   used it).
8. **The extension's wire shape is not under the 1.x promise while it is Beta.** Phase 1
   adds to Stability's "Not promised" list (reference.md): the methods and fields of an
   MCP extension that is still Beta follow the extension, and may change in a minor
   release when it does; the guides name the date of the text implemented (2026-12-08).
   When the extension is final, its shape comes under the promise; C++ API added for it
   is promised from the start, as always. Rejected: promising the 2026-12-08 shape for
   1.x, which could leave Sonde serving two shapes of the protocol until 2.0.

## Implementation notes

Phase 1, "Add MCP's Events extension (0075)" (2026-12-08):
- The library's side is in `src/core/eventsextension.cpp`. `routeModern()` hands it the
  three `events/*` methods, so a legacy request for them is "method not found" as before.
  The event types are built into the catalog snapshot with the tools, so `events/list`
  and `events/poll` are answered on the sessions' thread without the server's.
- `EventBuffer::scan()` reads the buffer from a cursor by index (sequence numbers are
  consecutive there), and says whether events after the cursor had already been dropped
  and whether `maxAgeMs` skipped any: the two ways `truncated` comes about besides
  another instance's cursor. The instance is 64 random bits, in hex.
- **Back-pressure, changed from the design:** the design had a stream skip events while
  its connection is above the write mark, then report the gap with `active` and
  `truncated`. Since every event is in the buffer anyway, a stream instead stops where
  its last event failed to be written (`Session::notify` now says whether it wrote), and
  when the connection drains it carries on from the buffer. Nothing is lost unless the
  buffer itself dropped events meanwhile, and only then does it send `active` with
  `truncated: true`. The same path delivers new events: each flush scans the buffer from
  every stream's cursor rather than using the flush's own list, which is bounded and
  could drop events silently.
- `category` is a new, exact filter in `EventFilter`, which `event_read` doesn't take; the
  design listed it among the type's arguments.
- The schemas of the built-in sources are closed objects (`additionalProperties: false`),
  so `tests/core/test_eventschemas.cpp` and `tests/gui/test_eventschemas.cpp` catch a field
  added to an event but not to its schema. They use a small checker for the keywords
  Sonde's schemas use, `tests/support/jsonschema.h`. `stalls` and `signals` have several
  shapes of `data`; each has one schema listing every field, none required that isn't
  always there, rather than `anyOf` per shape.
- A stream the server ends (its session or its source gone) gets its completion result,
  as a listen does; a source destroyed sends `terminated` first.
- The bridge keeps each stream's last cursor and granted heartbeat from what it relays.
- The tests: `tests/core/test_eventsextension.cpp` (each row of the cursor table, the
  filters, `hasMore`, heartbeats, a destroyed source, the stream limit, and back-pressure
  with and without the buffer dropping events), the bridge's part of the smoke test
  (a stream across a restart of the demo), and the 2026-07-28 sweep, which polls every
  event type of the stream player.

Phase 2, with 0073's phase 2, "Speak MCP 2026-07-28 over HTTP (0073, 0075)" (2026-12-08):
- Nothing in the extension's code changed for HTTP: a stream's notifications go through
  its request's sessionless session, whose `notify` turns the POST's answer into a
  server-sent-event stream at the first one (`active`). The HTTP transport resumes a
  stream's gap from `onBytesWritten`, as the local one does.
- The stream limit counts every 2026-07-28 HTTP client's streams together, as their calls
  are (0073, decision 3), and its error says "over HTTP" rather than "on this connection".
- A client ends a stream by closing its connection; HTTP has no `notifications/cancelled`
  from the client. Closing the server writes each stream's completion result before the
  connections close, as for a listen.
- Tests: the Events case in `tests/core/test_modernhttp.cpp` (list, a stream with its
  `active` and an event, a poll, the shared limit, closing ending the stream), and a third
  sweep of the stream player in the smoke test, over HTTP, which polls every type.

## References

- `src/core/events.cpp`: `EventBuffer`, the filters, `event_read`, `event_wait`, the
  `events://` resources, `flushEvents()`.
- `src/core/sonde/eventsource.h`, `src/core/sonde/types.h` (`Event`).
- `src/core/dispatch.cpp`, `src/core/server.cpp`: where 0073 adds the modern era and
  `subscriptions/listen`.
- `tools/bridge/bridge.cpp`: the bridge's reconnection.
- `docs/research/mcp-seps-2026-12.md`, "The Events extension".
