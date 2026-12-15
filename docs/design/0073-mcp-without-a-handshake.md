# 0073: MCP without a handshake (protocol version 2026-07-28)

| | |
|---|---|
| **Status** | Accepted; phases 1 and 2 implemented |
| **Created** | 2026-12-08 |
| **Updated** | 2026-12-15 |
| **Updated by** | [0118](0118-progress-on-the-calls-own-stream.md) (a session's progress over HTTP goes on the POST's answer) |
| **Related** | [0002](0002-core-server.md) (the server), [0005](0005-events.md) (events), [0015](0015-threaded-transport.md) (the sessions' thread), [0031](0031-public-api-for-1-0.md) (the 1.0 API), [0033](0033-approving-clients.md) (approving clients), [0038](0038-bridge-before-the-application.md) (the bridge before the application), [0071](0071-windows-for-a-process-without-any.md) (`sonde view`) |

## Summary

MCP's 2026-07-28 revision has no `initialize` handshake and no sessions. Every request
carries its protocol version and the client's capabilities in `_meta`, and a new method,
`server/discover`, which every server must answer, says what a server supports. The
revision calls the handshake versions "legacy". Sonde speaks only those today, so a client
that speaks only 2026-07-28 fails against it, and a client that speaks both falls back to
the handshake. This document proposes that Sonde speak both eras ("dual-era", in the
specification's words): the library answers each request by the era it comes in, the bridge
and `sonde view` answer `server/discover` while they wait for the application, and Sonde's
own clients learn to probe. It also says how Sonde's sessions, which 0033's approval, the
resource subscriptions and the event notifications hang on, map onto a protocol without
them. Nothing in the C++ API is renamed or removed.

## Motivation

### What 2026-07-28 changes, as far as Sonde is concerned

From the [changelog](https://modelcontextprotocol.io/specification/2026-07-28/changelog),
read against Sonde's code. Each item is a change Sonde has to make for modern clients, or
says why none is needed.

| Change | Today in Sonde | What it needs |
|---|---|---|
| No `initialize`; every request carries `io.modelcontextprotocol/protocolVersion` and `clientCapabilities` in `_meta`, optionally `clientInfo`. A request missing a required field gets `-32602`. | `initialize` sets the session's version, client info and capabilities (`handleInitialize()`); other requests before it get an error (0033). | Read the version per request; answer modern requests without a handshake. |
| `server/discover`, a **MUST**: supported versions, capabilities, `instructions`, server info. On stdio a client that speaks both eras sends it first, and falls back to `initialize` on any error that isn't a modern one, or on no answer. | Unknown method: "Method not found". This is why dual-era clients fall back today. | Answer it, in the library and wherever the bridge answers for the application. |
| An unsupported version gets `UnsupportedProtocolVersionError` (`-32022`) with `data.supported` and `data.requested`. | `initialize` with an unknown version is answered with the newest Sonde knows. | The error, for modern requests. |
| Every result has `resultType`: `"complete"`, or `"input_required"` for multi round-trip requests. | No such field. | Add `"complete"` to modern results. Sonde never asks the client anything, so never `"input_required"`. |
| `ttlMs` and `cacheScope` are required on `server/discover`, `tools/list`, `resources/list`, `resources/templates/list` and `resources/read`. | No such fields. | Add them (decision 6). |
| `io.modelcontextprotocol/serverInfo` in every result's `_meta` (a SHOULD). | Server info only in `initialize`'s result. | Add it. |
| `resources/subscribe`, `resources/unsubscribe` and the HTTP GET stream are replaced by `subscriptions/listen`: a long-lived request whose stream carries only the notification types it asked for, each tagged with `io.modelcontextprotocol/subscriptionId`. | Subscriptions and `list_changed` are per session; over HTTP, notifications go to the GET stream. | `subscriptions/listen` on both transports (decision 5). |
| `ping`, `logging/setLevel` and `notifications/roots/list_changed` are removed. The log level is per request (`io.modelcontextprotocol/logLevel`), and a server **MUST NOT** send `notifications/message` for a request that didn't set it. Logging, Roots and Sampling are deprecated. | Every event goes to every session as `notifications/message`, filtered by its `logging/setLevel` (`sendLogMessage()`). | No event broadcast to modern clients (decision 4). |
| Progress and `notifications/message` go only on the stream of the request they belong to. Over HTTP, closing a request's response stream cancels it. | Over HTTP, progress goes to the session's GET stream; POST answers are plain JSON. | POST answers as event streams when there is something to stream (phase 2). |
| Streamable HTTP: no `Mcp-Session-Id`, no resumable streams; `MCP-Protocol-Version`, `Mcp-Method` and `Mcp-Name` headers are required and must match the body (`HeaderMismatch`, `-32020`); an unknown method is `404`. | Sessions by `Mcp-Session-Id`, a GET stream, DELETE. | A second, sessionless way through the HTTP transport (phase 2). |
| Error codes: `-32002` must no longer be sent; resource not found is `-32602`. `-32000` to `-32019` is legacy, `-32020` to `-32099` is the specification's. | Resource not found is `-32002`, and so is "not admitted" (`JsonRpc::NotAdmitted`). | Other codes for modern requests (decision 7). |
| The server **MUST NOT** send requests to the client (multi round-trip results replace them). | Sonde never sends any. | Nothing. |
| `tools/list` **SHOULD** be in a deterministic order. | It is (0041). | Nothing. |
| List results no longer vary per connection. | The catalogue is the server's, not a session's. | Nothing. |
| Looser `inputSchema`, `outputSchema` and `structuredContent`; tasks move to an extension; OpenTelemetry keys in `_meta`; authorization changes. | Sonde uses none of these. | Nothing. |

### Who is affected

The [compatibility matrix](https://modelcontextprotocol.io/specification/2026-07-28/basic/versioning#compatibility-matrix)
gives the cases. A legacy client against Sonde works, and keeps working. A dual-era client
works too, by falling back to `initialize`: that is today's behaviour, and it costs a probe
per process. A client that speaks only 2026-07-28 **fails**: on stdio, `server/discover`
gets "Method not found", and the client has nothing to fall back to. Nobody can say when
the first agent drops the handshake, but nothing in the specification keeps them from it,
and once one does, Sonde is unusable from it.

Goals:
- a client that speaks only 2026-07-28 works with Sonde, over the bridge, `sonde view` and
  HTTP, with every tool, resource and notification it has today;
- every legacy client works as now;
- 0033's approval keeps its guarantee: no request from a client the user hasn't approved
  is answered, except the ones that reveal nothing about the application;
- 1.x stays source compatible.

Non-goals:
- dropping the handshake (that is a 2.0 question, and the specification still allows
  dual-era servers);
- multi round-trip requests, the tasks extension, elicitation, or any other new feature:
  Sonde has nothing to ask the client;
- the HTTP+SSE transport of 2024-11-05, which Sonde never had.

## The MCP specification

This document is about the specification, so Motivation already reads the 2026-07-28
changelog line by line. What it uses, each checked against its page on 2026-12-08:
- **Used:** [SEP-2575](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2575)
  (stateless MCP, `server/discover`),
  [SEP-2567](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2567)
  (sessionless),
  [SEP-2322](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2322)
  (`resultType`; Sonde only sends `"complete"`),
  [SEP-2549](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2549)
  (caching hints, decision 6),
  [SEP-2243](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2243)
  (HTTP headers, phase 2),
  [SEP-2164](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2164) and
  the error code policy (decision 7), and the subscriptions, caching and stdio
  backward-compatibility pages (decisions 5, 6 and 8).
- **Deprecated, so not built on:**
  [SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577)
  (logging; decision 4).
- **Watched, as the successor for pushed events:** the Events extension,
  [SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415)
  (decision 4), in a document of its own after phase 1.
- **Not relevant:** multi round-trip requests beyond `"complete"`, tasks, elicitation:
  Sonde has nothing to ask the client.

The survey of proposals is [docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md).

## Design

### Two eras, chosen per request

Sonde becomes a dual-era server. The rule is the specification's: a request whose `_meta`
has `io.modelcontextprotocol/protocolVersion` is **modern**, and is answered statelessly,
by that version. Anything else follows today's rules: **legacy**, needing `initialize`
first. The two can mix on one connection (the specification allows it), but in practice a
client is one or the other.

`supportedProtocolVersions()` gets `2026-07-28` at the front. `initialize` keeps its own
list (the four legacy versions), and a modern request with a legacy version, or any version
Sonde doesn't know, gets `UnsupportedProtocolVersionError` with all five.

A modern request missing `clientCapabilities` gets `-32602`, as the specification asks.
Sonde reads nothing from the client's capabilities today, so nothing else depends on them.

### `server/discover`

Answered at once, on the sessions' thread, from the published catalogue (as `tools/list`
is):

```json
{
  "resultType": "complete",
  "supportedVersions": ["2026-07-28", "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"],
  "capabilities": {
    "tools": { "listChanged": true },
    "resources": { "subscribe": true, "listChanged": true }
  },
  "instructions": "…the application's instructions…",
  "ttlMs": 0,
  "cacheScope": "private",
  "_meta": { "io.modelcontextprotocol/serverInfo": { "name": "orders", "version": "1.4.0" } }
}
```

No `logging` capability for modern clients (decision 4). The instructions matter more than
they look: a modern client that never sends `server/discover` never sees them. The
specification recommends the probe on stdio, so most will; Sonde can't do more.

### What a modern request gets that a legacy one doesn't

- `resultType: "complete"` in every result;
- `io.modelcontextprotocol/serverInfo` in every result's `_meta`;
- `ttlMs` and `cacheScope` on the five cacheable results;
- the modern error codes (decision 7).

Legacy results stay byte for byte as they are. The dispatch code passes the era down with
the request; the reply helpers (`JsonRpc::result()`) add the fields.

### Sessions, without the handshake

Today a session is a connection on the local socket, or an `Mcp-Session-Id` over HTTP, and
it holds the negotiated version, the client's info, the approval, the subscriptions, the
log level, the notification stream and the calls in flight. Under 2026-07-28:

| Held by a session today | Modern |
|---|---|
| Protocol version, client info, capabilities | Per request, from `_meta`. Client info is remembered from the first request that has it, for `sessions()` and the approval prompt. |
| Approval (0033) | Per connection on the local socket; see decision 2 for HTTP. |
| Resource subscriptions, `list_changed` | Per `subscriptions/listen` request, which lives on its connection (decision 5). |
| Log level and event notifications | Gone (decision 4). |
| Calls in flight, cancellation | As now on the local socket: `notifications/cancelled` by request id. Over HTTP, a closed response stream. |
| Progress | Already per request (`progressToken`); over HTTP, on the request's own stream. |

The specification forbids treating a connection as a conversation: a server must not rely
on earlier requests on a connection for context. Sonde doesn't: no tool keeps state per
session (`ToolCall::sessionId()` is public, but nothing in Sonde reads it), and state that
spans calls, such as marks, recordings and watches, is the application's and is named in
the tool arguments. What stays per connection is what really belongs to the connection:
who is at the other end (the approval is about the peer process), its open subscription
streams, and its calls in flight.

So, on the local socket, a modern connection **is** a session for the C++ API: it appears
in `sessions()`, `sessionStarted` and `sessionEnded` are emitted, and `endSession()` closes
it, as today. Over HTTP, modern requests belong to no session (decision 3).

### The bridge and `sonde view`

The bridge relays lines, so a modern client reaches a dual-era application through it
unchanged. It is era-aware only where it speaks for the application itself:

- **Waiting for the application (0038).** The answer timer starts at the client's first
  request, `server/discover` or `initialize`, not only at `initialize`. When it fires, a
  modern request is answered in the modern way: `server/discover` with the bridge's
  versions, its own instructions and `ttlMs: 0`; `tools/list` and the other lists empty,
  with `ttlMs: 0`; anything else an error. `ttlMs: 0` tells the client not to keep the
  empty list.
- **Connecting, and connecting again.** The legacy handshake is replayed as now. For modern
  clients there is no handshake; instead, the bridge re-sends each open
  `subscriptions/listen` with the client's own id (the subscription id is the request id,
  so the client's notifications stay tagged correctly) and drops the second
  acknowledgement. It then sends `tools/list_changed` and `resources/list_changed` on the
  streams that asked for them, tagged with their subscription id, and on no others.
- **An application older than the bridge.** On each connection the bridge sends its own
  `server/discover` (with its own id, as the replayed `initialize` has today) to learn the
  application's era. If the bridge answered a modern `server/discover` itself while waiting
  and the application turns out to be legacy, the client is in the wrong era: the bridge
  answers its modern requests with an error that says so (decision 8).
- **Answers the bridge makes for an extension** (`sonde view`'s tools, 0071) get
  `resultType` and `serverInfo` when the request was modern, and the bridge keeps the
  application's `ttlMs` and `cacheScope` when it appends the extension's tools to
  `tools/list`.

`sonde view` needs nothing of its own: it is the bridge with an extension. Its client of
the daemon (`DaemonClient`), and the `sonde` command, stay legacy clients until phase 3.

### Phases

1. **The library on the local socket, and the bridge.** Era per request, `server/discover`,
   the result fields, the errors, `subscriptions/listen`, approval per connection, the
   bridge as above. Every stdio client reaches Sonde through the bridge, so this is
   the phase that makes Sonde work for a modern-only agent. Tests: unit tests for each
   row of the table above, against raw JSON-RPC; the smoke test and `tests/smoke/sweep.py`
   once more as a modern client; the bridge's waiting and reconnecting with a modern
   client. Proposed for 1.15.0, not to delay `sonde view` in 1.14.0.
2. **HTTP.** A POST without `Mcp-Session-Id` whose body is modern is served without a
   session: the three headers checked against the body, `404` for an unknown method, the
   answer as an event stream when the request asked for progress or is a
   `subscriptions/listen`, a closed stream cancelling the request. Legacy HTTP is
   unchanged, GET and DELETE included.
3. **Sonde's own clients.** The `sonde` command and `DaemonClient` probe with
   `server/discover` and use 2026-07-28 when the application offers it, falling back to
   `initialize` when it doesn't. They must keep working with older applications, and a
   later Sonde that drops the handshake would need them modern.

## Decisions to make

Each with a recommendation first.

### 1. Where 2026-07-28 is implemented

- **Recommended: in the library, dual-era,** with the bridge era-aware only where it
  answers for the application. HTTP clients reach the library directly, so it has to speak
  2026-07-28 sooner or later anyway, and one implementation is easier to keep right than
  two.
- *In the bridge only, translating.* The bridge does the `initialize` with the application
  itself and turns modern requests into legacy ones: adds the result fields, maps
  `subscriptions/listen` onto `resources/subscribe`. Quick, and it would also cover an
  application with an older Sonde. But it does nothing for HTTP, it makes the bridge a
  second implementation of the protocol, and it is work that phase 1 would throw away.
- *Wait* until a client drops the handshake. Dual-era clients work today, at the cost of a
  probe. But the first modern-only agent would find Sonde unusable, with no notice.

### 2. Approving a modern client (0033)

- **Recommended:**
  - *Local socket:* per connection, as now. The first request on a connection asks the
    application. `server/discover` is answered at once, approved or not: it reveals the
    application's name, version and instructions, and nothing of its state, and a client
    probing with it times out if the user takes a while. Every other request **waits**
    for the answer, instead of getting an error as before `initialize` today: a modern
    client has no `initialize` to wait on. `limits().approvalTimeout` bounds the wait; a
    refusal fails the waiting requests (decision 7) and closes the connection.
  - *HTTP with an approval handler set:* modern requests are answered as a legacy server
    answers them today (`400`, "Missing Mcp-Session-Id header", no JSON-RPC body). A
    dual-era client then falls back to `initialize` and is approved in a session, as
    today. A modern-only client can't be approved over HTTP; the `400`'s text says why.
    Without a handler, modern HTTP requests are served.
- *Approve HTTP clients by their `clientInfo` and address,* remembered until `endSession()`
  or the server stops. But `clientInfo` is the client's own claim, and the specification
  says not to base security on it. Another process with the token could claim the name and
  skip the prompt; today's session id is a secret it would not have.
- *Answer `server/discover` only after approval too.* Simpler, but a probe that waits for a
  person times out, and the client falls back to `initialize`, or gives up.
- *Errors instead of waiting* on the local socket. That needs the client to retry, and no
  modern client knows what to retry on.

### 3. Modern HTTP requests and the session API

- **Recommended:** they belong to no session. They don't appear in `sessions()` or
  `sessionCount()`, emit no `sessionStarted`, and `ToolCall::sessionId()` is empty for
  them. `ServerLimits::maxConcurrentToolCalls` applies to them together, as if they were
  one session; `maxSessions` and `sessionIdleTimeout` don't apply. Nothing in the API
  changes, and nothing about it is untrue.
- *A synthetic session per client,* keyed by address and `clientInfo`: the same weakness as
  decision 2's alternative, and the session would never end, since nothing says the client
  has gone.
- Later, if an application wants to see its modern HTTP clients, an addition such as a
  signal per request can come in its own document.

### 4. Events, which go to every session as log notifications today

- **Recommended: none to modern clients.** No `logging` capability in `server/discover`,
  `io.modelcontextprotocol/logLevel` ignored, no `notifications/message`. The events stay
  readable as they are for agents now: the events resources, with
  `notifications/resources/updated` through `subscriptions/listen`, and `event_read` and
  `event_wait`.
  Logging is deprecated in 2026-07-28, so building on it now would be built to be removed.
- *Honour `logLevel` per request:* send the events that happen while a request with it is
  in flight, on that request's stream. It fits the letter of the specification, but an
  event that happens between requests reaches no one, so it is not what the broadcast does
  today, and it is work for a deprecated feature.

### 5. Subscriptions

- **Recommended: `subscriptions/listen`** with all four notification types:
  `toolsListChanged` and `resourcesListChanged` from the catalogue's changes,
  `resourceSubscriptions` from `notifyResourceUpdated()`, and `promptsListChanged`
  acknowledged as not supported (Sonde has no prompts). A session keeps a list of its open
  listen requests, each with its filter; `notifications/cancelled` for one, or the
  connection closing, ends it; `Server::close()` answers each with a completion result
  first, as the specification asks for a graceful end. Legacy sessions keep
  `resources/subscribe` and the session-wide `list_changed`.
- There is no real alternative: a modern client has no other way to hear of changes,
  except polling, which `ttlMs: 0` invites anyway.

### 6. Caching hints

- **Recommended: `ttlMs: 0` and `cacheScope: "private"` everywhere.** Sonde's tool list
  changes while the application runs (tools are added and removed at run time, and the
  bridge's empty list is replaced when the application arrives), and resources are live
  state. `0` keeps every client correct, and `list_changed` already says when to fetch
  again. `"private"`, because an application's tools and state are no business of a
  shared proxy, and it costs nothing when nothing is kept anyway.
- *A long TTL on `tools/list`* (minutes), relying on `list_changed` to invalidate it.
  Fewer `tools/list` requests, but only clients with an open `subscriptions/listen` hear
  of a change, and the bridge's empty list would stick.
- *`"public"` lists.* Allowed, since the lists don't depend on who asks, but it gains
  nothing at `ttlMs: 0`.

### 7. Error codes

- **Recommended, for modern requests only:**
  - resource not found: `-32602`, as the specification now requires;
  - not approved, or refused by the user: a new code outside the JSON-RPC range, `-31001`
    ("not admitted"), since `-32002` must not be sent and `-32020` to `-32099` belong to
    the specification;
  - unsupported version: `-32022`, with `data.supported` and `data.requested`.

  Legacy requests keep `-32002` for both, as today: changing them would break a client
  that checks the code.
- *Change the legacy codes too,* for one set of codes. A behaviour change for no gain to
  anyone already working.

### 8. A modern client, a bridge that answered for the application, and an older application

- **Recommended: say so, and stop.** The bridge answers the client's modern requests with
  an error: "the application speaks MCP only up to 2025-11-25; restart the client to
  connect with that version". It happens only when the bridge was newer than the
  application *and* had to answer before it arrived; restarting the client sends the
  probe to the application itself, which answers "Method not found", and the client falls
  back. A note on stderr says the same.
- *Translate modern to legacy* in the bridge for such an application: decision 1's
  alternative, for one rare case.
- *Never answer `server/discover` while waiting,* so a client always learns the era from the
  application. But the client would time out and fall back to `initialize`, and stay
  legacy for the life of the process even with a modern application.

## Decisions

1. **Accepted (2026-12-08): in the library, both eras,** with the bridge era-aware only
   where it answers for the application. A known limit: an application built with an older
   Sonde speaks only the legacy era, and nothing translates for it; a modern-only client
   can't use it until it is rebuilt with this Sonde (decision 8 says how the bridge reports
   that).
2. **Accepted, with two additions (2026-12-08): approval per connection on the local
   socket, `server/discover` answered at once; over HTTP with an approval handler, modern
   requests get today's `400`.** The additions:
   - **This changes 0033's guarantee, and the design says so.** Today nothing is answered
     before approval: `initialize`'s result, with the name, version and instructions, is
     sent only once the user approves (`handleInitializeRequest()` in `sessions.cpp`). With
     2026-07-28, an unapproved process learns the application's name, version and
     instructions from `server/discover`. The name and version are already in the endpoint
     file; the instructions are the application's own text. Waiting instead would make a
     modern-only client's probe time out, and leaving the instructions out would mean
     modern clients never get them.
   - **The approval guide tells application authors** that their instructions are visible
     before approval.
3. **Accepted (2026-12-08): modern HTTP requests belong to no session.** They share one
   `maxConcurrentToolCalls` limit, so a busy client can hold back another; Sonde's HTTP
   transport serves one machine, for development, so that is accepted, and the guide says
   so. An application that shows its clients sets an approval handler, and under decision 2
   its modern HTTP clients fall back to sessions, so none of them goes unseen.
4. **Accepted (2026-12-08): no log notifications for modern clients;** events stay
   readable through the `events://` resources and `event_read` and `event_wait`. Logging is
   deprecated ([SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577)).
   The successor for pushed events is the Events extension
   ([SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415),
   final, Beta), to be adopted in a document of its own after phase 1.
5. **Accepted, with an addition (2026-12-08): `subscriptions/listen`** as designed, checked
   against the specification's subscriptions page: the subscription id is the request id,
   the acknowledgement lists only what the server agreed to, and on stdio the server keeps
   nothing across reconnections. The addition: **when the application goes away behind the
   bridge, the bridge does not end the client's subscriptions** (no completion result). To
   the client they are still alive; the bridge re-sends them when the application returns.
   The specification's "the server tears it down" rule is for the application's own
   shutdown, not for the bridge.
6. **Accepted (2026-12-08): `ttlMs: 0` and `cacheScope: "private"` everywhere.** Checked
   against the specification's caching page: `0` means immediately stale, `list_changed`
   invalidates at once, and clients should not poll on the TTL. The specification suggests
   `"public"` for tool lists; at `0` nothing is kept, and `"private"` is the safe side if
   HTTP ever serves more than one token.
7. **Accepted, with an addition (2026-12-08): for modern requests, resource not found is
   `-32602` and an unsupported version `-32022`; legacy requests keep today's codes.**
   Checked against the specification's allocation policy (`basic/index.mdx`, "Error
   codes"): `-32000` to `-32019` is legacy and new implementations should not use it;
   `-32020` to `-32099` is the specification's alone; `-32002` must not be sent. The
   addition: Sonde's own errors for modern requests take a block outside the JSON-RPC
   range, listed in the reference guide:
   - `-31001`: not approved, or refused by the user;
   - `-31002`: the application isn't connected (the bridge, instead of
     `kNotConnectedCode`, `-32000`);
   - `-31003`: the application speaks only the legacy era (decision 8).
8. **Accepted, changed (2026-12-08): while it waits, the bridge answers `server/discover`
   with `-31002` ("the application isn't connected; start it"), until it has seen the
   application speak 2026-07-28.** The stdio fallback rules (`basic/transports/stdio.mdx`)
   send a dual-era client to `initialize` on any error that isn't a modern one, so such a
   client works with an old or a new application, staying legacy for that process, which
   costs nothing while the library speaks both. A modern-only client gets an error that
   says what to do. Once the bridge's own `server/discover` to the application has
   succeeded, on this or an earlier connection, it answers modern `server/discover` while
   waiting, as designed above. `-31003` remains only for an application downgraded to an
   older Sonde while a modern client is connected.

   The design as proposed, a modern answer while waiting and "restart the client" on a
   legacy application, was rejected: a bridge newer than the application is common while
   applications move to a new Sonde (`sonde` comes from one install, the application pins
   its own Sonde), and starting the agent first is the workflow 0038 exists for, so it
   would break dual-era clients that work today.

## Implementation notes

Phase 1, "Speak MCP 2026-07-28 on the local socket and through the bridge (0073)"
(2026-12-08):
- The library's side is in `src/core/modern.cpp`. A modern request is told apart in
  `handleMessage()` before the admission check, and goes through the same `route()` as a
  legacy one once admitted; a `ModernReply` around its reply function adds `resultType`,
  `serverInfo` and the caching hints, and turns `-32002` into `-32602` for
  `resources/read` and `-31001` for anything else. The approval code moved out of
  `handleInitializeRequest()` into `askApproval()`, which both eras use.
- The bridge's own `server/discover` holds the client's lines on each connection until it
  is answered, so that no 2026-07-28 request reaches an application that can't answer it.
  It carries no `clientInfo`, so the application's list of sessions shows the client's.
- **Decision 8, changed in effect:** the bridge answers for the application only before
  its first connection (0038); after one, it holds requests until the application is
  back. So "once it has seen the application speak 2026-07-28, answer `server/discover`
  itself while waiting" can't arise in one bridge process, and wasn't built: the bridge
  answers every 2026-07-28 request with `-31002` while it waits. Remembering the
  application's era across bridge processes would need a place to keep it, such as the
  project directory; not proposed.
- With `subscriptions/listen` answered while waiting gone with it, a listen sent before the
  application's first connection gets `-31002` too.
- Over HTTP, a modern request in a legacy session (one with `Mcp-Session-Id`) gets
  `-32600` until phase 2: a `subscriptions/listen` there would hold its POST for ever.
- The application ends a listen (completion result, then `notifications/cancelled`) only
  as it closes the session, in `endSession()`. A process ended by a signal sends nothing;
  the bridge drops both anyway, keeping the listen (decision 5).
- Closing the local transport waits up to 200 ms, for all connections together, for what
  ending their sessions wrote, before `abort()`: on Windows a named pipe has one write in
  flight at a time, and `abort()` threw away the queued `notifications/cancelled`. CI's
  Windows job found this on the first push.
- `Server::sendLogMessage()` and the dropped-notifications notice skip modern sessions;
  `scheduleListChanged()` sends through `notifyListChanged()`, which tags each listen's
  notification, and `broadcast()` went.
- Tests: `tests/core/test_modern.cpp` (a test for each row of the table that needed a
  change, in both threading modes), `run_modern_bridge()` in the smoke test (waiting,
  reconnecting, cancelling a listen, an application with an older Sonde), a second sweep of
  stream-player through the bridge as a modern client, and a modern call of `sonde view`'s
  own tools.

Phase 2, "Speak MCP 2026-07-28 over HTTP (0073, 0075)" (2026-12-08), checked against the
specification's Streamable HTTP and cancellation pages:
- **A 2026-07-28 body is served without a session even with `Mcp-Session-Id`,** not only
  without one as the phase said: the specification has a server ignore the header. Sonde
  tells such a POST apart by its body (as on the local socket) or by an
  `MCP-Protocol-Version: 2026-07-28` header, before it looks for a session. One inside a
  legacy session's batch still gets `-32600`, since it couldn't be streamed.
- **Each request gets a session of its own, `sessionless`,** registered with the others
  so that the list changes, resource updates and event flushes reach it, but admitted at
  once and kept from the application (decision 3): not in `sessions()`, `sessionCount()`
  or the health report, no session signals, an empty `ToolCall::sessionId()`, not against
  `maxSessions` (`maxHttpConnections` bounds them) and never idle-expired. The calls and
  event streams of all of them count against one `maxConcurrentToolCalls`.
- **Header checks** (`headerMismatch()`): `MCP-Protocol-Version`, `Mcp-Method`, and
  `Mcp-Name` for `tools/call`, `resources/read` and `prompts/get`, decoded from
  `=?base64?…?=`. They and `modernMetaError()` (the `_meta` checks, shared with the local
  socket) are answered with `400`, so that a dual-era client can tell them from a legacy
  server's errors; `-32020` has no `data`, as the specification shows none.
- **The answer streams when there is something to stream,** not by a rule on the method:
  the first notification for the request starts the event stream. That covers progress,
  `subscriptions/listen` and `events/stream` alike, and leaves every other answer plain
  JSON, which is also where `404` for an unknown method can still be sent. The stream
  ends with `Connection: close` rather than chunked encoding: nothing can follow it on
  the connection anyway.
- **Closing the connection cancels the request** and ends its session; nothing more is
  written to it. A `notifications/cancelled` POSTed by the client gets `202` and is
  ignored: the specification says HTTP has none, and there is no session to look the
  request up in.
- **Closing the server** ends these sessions before the connections close, and waits up
  to 200 ms for what that wrote, as the local transport does, so that a listen or a stream
  gets its completion result. The first run of the tests found this.
- **With an approval handler,** a 2026-07-28 POST gets `400` with `-32600`, as one without
  `Mcp-Session-Id` did before (decision 2), with a message that says why.
- Tests: `tests/core/test_modernhttp.cpp` (no session and nothing shown to the
  application, `Mcp-Session-Id` ignored, `404`, each header check, an encoded name, the
  version and `_meta` errors, batches, responses and notifications, approval, progress
  streamed, closing cancelling, the shared limit, a listen until the server closes, and the
  Events extension), and a third sweep of the stream player in the smoke test, over HTTP
  with `ModernHttpClient` (`tests/mcptest.py`).

The review of 1.15.0 (2026-12-10) found two gaps, each with a test that fails on the code
before it:
- **Open `subscriptions/listen` requests had no limit,** unlike event streams, though each
  is held open and gets every change. They are now counted as event streams are
  (`listensOpen()`), against `maxConcurrentToolCalls` and apart from calls: one more is
  refused with `-32025`, `data.limit` `subscriptions`.
- **A request pipelined behind a streamed answer** went through the parser of a
  connection already answering, and ended the stream it was behind: the request being
  streamed was cancelled. Input on such a connection is now read and dropped. Its answer
  says `Connection: close`, so the client sends the request again elsewhere; dropping it
  rather than leaving it unread keeps a close from resetting the connection before the
  client has read the stream's end.

## Alternatives considered

The alternatives of each decision are listed with it. Two wider ones:

- **Modern only, dropping the handshake.** Every client that hasn't moved, which today is
  every client, would fail, and 1.x promises not to break them.
- **A Sonde extension instead of the core changes** (an `extensions` entry for, say,
  event streaming). Extensions sit on top of whichever era the client speaks; they don't
  replace `server/discover` or the per-request `_meta`, which are core.

## Open questions

Settled 2026-12-08:
- **Which modern clients to test against.** Phase 1 must have unit tests and a smoke run
  that send raw modern JSON-RPC, one for each row of the table in Motivation. An
  end-to-end test with an official SDK client (TypeScript or Python) is added only if one
  speaks 2026-07-28 as a client when phase 1 starts.
- **`supportedVersions` lists only `2026-07-28`,** in `server/discover` and in
  `-32022`'s `data.supported`. The specification has a client pick a version from that
  list and continue without a handshake, so a listed legacy version would invite modern
  requests that need `initialize`. A dual-era client knows how to fall back without it.
  (This changes the example in "`server/discover`" above and the five versions in "Two
  eras, chosen per request".)
- **`SessionInfo` gains `protocolVersion`,** a member at the end of the struct (source
  compatible), in phase 1, so an application's list of clients can show each one's era.

## References

- The 2026-07-28 specification: [changelog](https://modelcontextprotocol.io/specification/2026-07-28/changelog),
  [versioning](https://modelcontextprotocol.io/specification/2026-07-28/basic/versioning),
  [`server/discover`](https://modelcontextprotocol.io/specification/2026-07-28/server/discover),
  [stdio](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/stdio),
  [Streamable HTTP](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/streamable-http),
  [subscriptions](https://modelcontextprotocol.io/specification/2026-07-28/basic/patterns/subscriptions),
  [caching](https://modelcontextprotocol.io/specification/2026-07-28/server/utilities/caching).
- `src/core/dispatch.cpp`: `supportedProtocolVersions()`, `handleMessage()`,
  `handleInitialize()`, `handleRequest()`.
- `src/core/sessions.cpp`: `handleInitializeRequest()` and the approval.
- `src/core/server_p.h`: `Session`, `JsonRpc::NotAdmitted`.
- `src/core/server.cpp`: `sendLogMessage()`, `notifyResourceUpdated()`,
  `scheduleListChanged()`.
- `src/core/httptransport.cpp`, `src/core/localtransport.cpp`: the transports.
- `tools/bridge/bridge.cpp`: `Handshake`, the answers while waiting, `protocolVersions()`.
- `tools/viewer/daemonclient.cpp`, `tools/cli/client.cpp`: Sonde's own clients.
- `src/core/sonde/session.h`, `src/core/sonde/server.h`: the session API.
