# MCP proposals and extensions: what Sonde should adopt

A survey of the Model Context Protocol's accepted proposals (SEPs) and official
extensions, read on 8 December 2026, and what each means for Sonde. It is meant to feed
the 2.0 design document that maps every tool to its specification base type, and to find
the spec gaps that so far turned up by chance. In short: adopt the **Skills** and
**Events** extensions and the official **conformance suite**; watch Tasks, MCP Apps,
the grouping work and four smaller items; the rest doesn't concern Sonde.

## How this was done

- Every issue and pull request in
  [modelcontextprotocol/modelcontextprotocol](https://github.com/modelcontextprotocol/modelcontextprotocol)
  labelled `final`, `accepted`, `accepted-with-changes`, `in-review`, `extension` or
  `rejected`, read with `gh api`, and the `seps/` files on `main`, whose header gives the
  status.
- The extension pages under `docs/extensions/`, including the community-maintained
  client support matrix, and the `ext-*` and `experimental-ext-*` repositories.
- The changelogs of 2025-11-25, 2026-07-28 and the draft.
- Design 0073, *MCP without a handshake* (open as
  [pull request 16](https://github.com/asgeir/sonde/pull/16)), already covers the 2026-07-28
  core changes. This note checks against it and doesn't repeat it.
- For each proposal, what Sonde does today: `src/core/dispatch.cpp`, the event guide
  ([tools.md](../guide/tools.md#the-application-log-and-other-events)) and the design documents named below.

Sonde negotiates 2025-11-25 and 2025-06-18 today, so 2025-11-25 is the baseline. Its
changes are summarised in [one short table](#already-settled-the-2025-11-25-changes) at
the end.

## The survey

"Status" is the SEP's own status, then the extension's stage where it has one. An
extension is Experimental, Beta or Stable
([SEP-3392](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3392)).

### Core protocol, 2026-07-28 and after

| Proposal | Status | What it does | Bearing on Sonde | Sonde design |
|---|---|---|---|---|
| [SEP-2575](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2575) Make MCP stateless | Final | No `initialize`; version and capabilities in each request's `_meta`; `server/discover`; `subscriptions/listen` | In 0073 | 0073 |
| [SEP-2567](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2567) Sessionless MCP | Final | No `Mcp-Session-Id`; state in handles passed as tool arguments | In 0073 (Sonde's cross-call state is already named in arguments) | 0073 |
| [SEP-2322](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2322) Multi round-trip requests | Final | `resultType`, and `input_required` results instead of server-to-client requests | In 0073 (`"complete"` only; Sonde never asks the client) | 0073 |
| [SEP-2260](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2260) Server requests tied to a client request | Final | A server may only ask the client while answering it | Not relevant: Sonde sends no requests | — |
| [SEP-2549](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2549) TTL for list results | Final | `ttlMs` and `cacheScope` on lists and reads | In 0073 (decision 6) | 0073 |
| [SEP-2243](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2243) HTTP standardisation | Final | `Mcp-Method` and `Mcp-Name` headers; `x-mcp-header` | In 0073 (phase 2); `x-mcp-header` not relevant | 0073 |
| [SEP-2164](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2164) Resource not found is `-32602` | Final | Changes the error code from `-32002` | In 0073 (decision 7) | 0073 |
| [SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577) Deprecate roots, sampling and logging | Final | Logging deprecated; earliest removal in the first revision on or after 2027-07-28 | 0073 drops event log notifications for modern clients; Events (below) is the replacement | [0005](../design/0005-events.md), 0073 |
| [SEP-2106](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2106) Tool schemas are full JSON Schema 2020-12 | Final | Any 2020-12 keyword in `inputSchema` and `outputSchema`; any JSON in `structuredContent` | Not relevant: Sonde's argument check ignores keywords it doesn't know | [0031](../design/0031-public-api-for-1-0.md) |
| [SEP-414](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/414) OpenTelemetry trace context in `_meta` | Final | `traceparent`, `tracestate` and `baggage` keys | Watch | [0068](../design/0068-sonde-in-code-that-isnt-qt.md), [0056](../design/0056-a-website-for-people-and-agents.md) |
| [SEP-2133](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2133) Extensions framework | Final | `extensions` in client and server capabilities, in `initialize` and in `server/discover` | Adopt, as the way to declare Skills and Events | — |
| [SEP-3392](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3392) Extension lifecycle | Final (process) | Experimental, Beta and Stable stages; a `revision` string for breaking changes | Watch: Skills and Events are Beta | — |
| [SEP-2596](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2596) Feature lifecycle and deprecation | Final (process) | Deprecated features stay at least twelve months; a registry lists them | Watch: sets when Sonde may drop event log notifications | 2.0 |
| [SEP-2484](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2484) Conformance tests for Final SEPs | Final (process) | A standards SEP needs a scenario in the official conformance suite | Adopt: run the suite against Sonde | [0024](../design/0024-continuous-integration.md) |
| [SEP-3398](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3398) Release cycle | Accepted (process) | Releases in late March and September; the next is late March 2027 | Watch: the next survey is due at its soft freeze, about mid-January 2027 | — |
| [SEP-2792](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2792) Per-request language preference | Accepted, not merged | The user's language in `_meta` | Not relevant: Sonde's answers are for the model | — |
| [SEP-3371](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3371) Consistent SDK extension points | Accepted, not merged | How SDKs let users plug in extensions | Not relevant now; reread if Sonde's extension API ([extending.md](../guide/extending.md)) grows | — |
| Authorization: [SEP-2468](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2468), [SEP-2352](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2352), [SEP-2351](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2351), [SEP-2350](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2350), [SEP-2207](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2207), [SEP-837](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/837), [PR 2858](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2858) | Final | OAuth details: issuer checks, scopes, refresh tokens, client registration | Not relevant: Sonde uses a token from the endpoint file and the user's approval, not OAuth | [0033](../design/0033-approving-clients.md), [0069](../design/0069-trusting-the-endpoint-file.md) |

The draft changelog after 2026-07-28 has two entries so far (a newer Client ID Metadata
Document draft, and `_meta` restored on five client-side types). Neither concerns Sonde.

### Official extensions

| Extension | Status | What it does | Bearing on Sonde | Sonde design |
|---|---|---|---|---|
| [SEP-2640](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2640) Skills (`io.modelcontextprotocol/skills`) | Final; Beta | Serves Agent Skills (`SKILL.md` and files) as resources, with `skills/list` and `skills/get` | **Adopt** | [0040](../design/0040-what-the-model-sees.md), [0027](../design/0027-tool-names-and-token-cost.md), [0038](../design/0038-bridge-before-the-application.md) |
| [SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415) Events (`io.modelcontextprotocol/events`) | Final; Beta | Typed event subscriptions with cursors, delivered by poll, push or webhook | **Adopt**, after 0073 phase 1 | [0005](../design/0005-events.md), [0048](../design/0048-handing-control-between-user-and-agent.md), 0073 |
| [SEP-2663](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2663) Tasks (`io.modelcontextprotocol/tasks`) | Final; Beta, to core | A request may answer with a task handle that the client polls | Watch | [0048](../design/0048-handing-control-between-user-and-agent.md), [0049](../design/0049-show-me-recording-the-users-turn.md) |
| [SEP-1865](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/1865) MCP Apps (`io.modelcontextprotocol/ui`) | Final; Stable | A tool names a `ui://` HTML resource that the client renders in a sandboxed frame in the chat | Watch | [0011](../design/0011-qml-windows.md), [0034](../design/0034-instruments.md), [0071](../design/0071-windows-for-a-process-without-any.md) |
| [SEP-2127](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2127) Server Cards | Final (the pull request still carries `in-review`); Beta | A `.well-known` document describing an HTTP server before connecting | Not relevant: Sonde's servers are found through endpoint files | [0018](../design/0018-endpoints-per-checkout.md), [0069](../design/0069-trusting-the-endpoint-file.md) |
| OAuth client credentials ([SEP-1046](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1046)), enterprise-managed authorization ([SEP-990](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/990), [SEP-646](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/646)) | Final; Stable | Authorization without a user, and through an enterprise identity provider | Not relevant: no OAuth | — |

### Experimental extensions

None of these has an accepted SEP; each lives in an `experimental-ext-` repository and may
change without notice.

| Extension | What it does | Bearing on Sonde |
|---|---|---|
| [Variants](https://github.com/modelcontextprotocol/experimental-ext-variants) ([SEP-2053](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2053), closed to be reopened with the grouping work) | A server offers several versions of itself for the client to choose | Watch: the nearest thing to tool profiles (below) |
| [Tool annotations](https://github.com/modelcontextprotocol/experimental-ext-tool-annotations) | More tool annotations, about actions and trust | Watch: Sonde already sets `readOnlyHint` and `destructiveHint` |
| [Interceptors](https://github.com/modelcontextprotocol/experimental-ext-interceptors), [file uploads](https://github.com/modelcontextprotocol/experimental-ext-file-uploads), [filesystems](https://github.com/modelcontextprotocol/experimental-ext-filesystems) | Rewriting calls in flight; files to tools; resource listing and writes | Not relevant |

### Rejected and closed proposals that explain a gap

| Proposal | Status | Why it matters to Sonde |
|---|---|---|
| [SEP-1300](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1300) Tool groups and tags | Rejected, 2025-12-01 | The "tool profiles" Sonde hoped for. Closed in favour of a grouping working group. |
| [SEP-2084](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2084) Primitive grouping | Rejected, 2026-02-05 | The working group's result. The core maintainers judged it too early to standardise how clients search or filter tools. The work continues in [progressive-disclosure-wg](https://github.com/modelcontextprotocol/progressive-disclosure-wg). So the spec will not shrink Sonde's tool list for it; a short list (0027, [0041](../design/0041-the-order-of-the-tool-list.md), [0042](../design/0042-a-focused-set-of-tool-changes.md)) stays Sonde's own job. Skills are the one accepted form of progressive disclosure, which is part of why they are adopted below. |
| [SEP-2200](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2200) Tool result content visibility | Closed, not merged | Which parts of a tool result the model sees is still unspecified, so 0040's findings remain Sonde's guide. |
| [SEP-2692](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2692) Stdio process lifetime | Closed, not merged | No rule yet on when a stdio server process should exit; the bridge's behaviour ([0010](../design/0010-agent-loop.md), 0038) stays its own. |
| [SEP-2145](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2145) Standard `tools/call` failures | Closed as dormant, 2026-11-27 | Nothing new; Sonde already reports a failed tool with `isError`. |
| [SEP-1938](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/1938) `agencyHint` annotation | Rejected | Not relevant. |

## Adopt

### The Skills extension

**Why.** Sonde's advice to agents lives in three places today: the server's
`instructions`, read once when the client connects (and replaced by the bridge's own
while it waits for the application, 0038); [`templates/agent-instructions.md`](../../templates/agent-instructions.md),
which the user pastes into their agent's instructions; and the guide
[for agents](../guide/for-agents.md). Skills let the server carry the long version itself.
The client puts only each skill's name and description in context and reads the body when
it needs it, which is the progressive disclosure that 0027 and 0040 tried to get from the
tool list.

**Corrected on 2026-12-09** ([0088](../design/0088-a-skill-for-checking-work.md)): this
paragraph said the extension also works over `initialize` and that the client matrix lists
Claude Code, Claude on the web, VS Code Copilot, Glean and OpenCode as supporting it.
Both were wrong. The specification applies to "base protocol revision `2026-07-28` or
later" and is declared in `server/discover` only. The matrix lists partial support in
ChatGPT, Cherry Studio, fast-agent, Microsoft Agent Framework and MCP Inspector, and none
in Claude Code, Claude Desktop or VS Code Copilot. Tried with Claude Code 2.1.332, which
speaks 2026-07-28: it declares only the Tasks extension and never calls `skills/list`.
0088 therefore ships Sonde's advice as an Agent Skills file first, and serves it over MCP
when a client Sonde is tested with asks for it.

**What a design document would decide:**
- which skills Sonde ships, and how they stay in step with the agent-instructions
  template and the agent guide (one source, generated into the others);
- whether an application can add its own skills, as it adds tools: an addition to the
  public API, which 1.x allows;
- the URIs (`skill://sonde/...`), and whether skills appear in `resources/list` beside
  the event resources;
- whether the bridge serves Sonde's skills while it waits for the application, so the
  advice is there before the application is;
- what `instructions` says once skills exist (the specification lets it point to them);
- `resources/directory/read`: probably not needed for a handful of files;
- how to handle the Beta stage's `revision`, and how to test it (`test_catalogue.cpp`
  for the token cost, the smoke sweep, and a real client).

### The Events extension

**Why.** Sonde's events ([0005](../design/0005-events.md)) reach agents four ways:
`event_read`, `event_wait`, `events://` resources, and log notifications. Logging is
deprecated (SEP-2577) and 0073's decision 4 stops the log notifications for modern
clients. Events is the specification's model for what Sonde's buffer already is: named
event types with argument and payload schemas, an opaque cursor to resume from (Sonde's
sequence numbers), `truncated` when the cursor has fallen out of the buffer, and push or
poll delivery. The handover event (0048) and stalls are what the extension is for: a
client wakes the agent when they happen, instead of the agent holding a turn in a
ten-minute `event_wait`.

Two limits. The extension is defined only for 2026-07-28, so it comes after 0073's
phase 1. And client support is thin: the matrix lists push in OpenCode and webhooks in
ChatGPT, Hermes and OpenClaw, and no support in Claude Code or the IDEs. The case for
adopting it is that it replaces a deprecated path with the specified one, not an
immediate gain for today's agents. If 0073 is delayed, this moves to "watch".

**What a design document would decide:**
- event types: one per source (`log`, `signals`, `stalls`, `handover`, the application's
  own sources), or one type with a `source` argument; the arguments mirror `event_read`'s
  filters;
- the cursor: the sequence number together with the instance, so that a restarted
  application answers `truncated` rather than replaying the wrong events;
- delivery: poll and push only. Webhooks need an `https` callback that a local debugging
  aid has no business posting to;
- heartbeats, and `events/stream`'s exemption from `maxConcurrentToolCalls`, which the
  extension requires;
- the bridge: re-sending open `events/stream` requests on reconnect, as 0073 does for
  `subscriptions/listen`;
- `notifications/events/list_changed` when a source is added at run time;
- approval (0033) before any stream opens;
- `event_read` and `event_wait` stay, as 1.x requires and as every client without the
  extension needs.

### The official conformance suite

**Why.** Since SEP-2484, a standards SEP reaches Final only with a scenario in
[modelcontextprotocol/conformance](https://github.com/modelcontextprotocol/conformance), so
the suite follows the specification. Sonde writes the protocol by hand
(`dispatch.cpp`, the bridge) rather than through an SDK, so no SDK's conformance testing
covers it. 0073 makes Sonde dual-era, which is where hand-written protocol code drifts.
The suite has per-version runs (`--spec-version 2025-11-25`, `2026-07-28`) and a
`backcompat` suite, and it tests a running server over HTTP, which Sonde has.

**What a design document would decide:**
- which server to test: the suite expects an "everything" server with named test tools
  (for example `test_error_handling`), so a test application that registers them through
  the public API;
- which suites and versions, and the expected-failures file for what Sonde deliberately
  doesn't do (prompts, sampling, elicitation);
- pinning the npm package by version, in the `sonde-dev` image, rather than `npx` of the
  latest;
- where it runs: Linux CI only, to spare the macOS runners;
- what it can't cover: the local socket and the bridge (stdio), which the smoke test
  keeps;
- timing: 2025-11-25 now, then 2026-07-28 as 0073 phase 1's acceptance test.

## Watch

- **Tasks** (SEP-2663). Beta, meant for the core. It would let `event_wait` on
  `handover`, or a recording of the user's turn (0049), answer with a handle instead of
  blocking for minutes. Defined only for 2026-07-28. Look again when it is promoted, or
  when a client Sonde's users run polls tasks; the 2025-11-25 experimental tasks are not
  worth building on now.
- **MCP Apps** (SEP-1865). Verified: this is the extension's SEP, Final, Stable. It is not
  the same thing as `ui_open` or `sonde view`. An app is HTML in the *client's* chat,
  rendered by the agent's host; `ui_open` is QML in the *application*, and `sonde view` is
  QML in a window of its own (0071). An app could show an instrument or a screenshot in
  the chat, but the instruments are QML, and the matrix lists no terminal coding agent
  (Claude Code included) that renders apps. Look again if one does.
- **Grouping and variants** (progressive-disclosure-wg, `experimental-ext-variants`). If
  a grouping proposal is accepted, the 2.0 tool map should use it in place of Sonde's
  own list trimming.
- **OpenTelemetry trace context** (SEP-414). A client's `traceparent` could be stored
  with Sonde's request trace (`SONDE_TRACE`) and timing marks (0068), to line Sonde's
  timeline up with the agent's.
- **Deprecation windows** (SEP-2596). Logging's earliest removal is the first revision
  released on or after 2027-07-28: September 2027 on the new cadence. Sonde may stop
  sending event log notifications to legacy clients no earlier than that, and the 2.0
  plan can use the same date.
- **The March 2027 revision** (SEP-3398). Survey again at its soft freeze.

## Already settled: the 2025-11-25 changes

Sonde negotiates 2025-11-25 already. For completeness, how it stands with each change:

| Change | Sonde |
|---|---|
| Validation errors as tool errors ([SEP-1303](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1303)) | Done: `handleToolsCall()` reports them with `isError` |
| Tool name format ([SEP-986](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/986)) | Sonde's names (0027) fit it |
| Icons, `Implementation.description` ([SEP-973](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/973)) | Not used; `description` could join `server/discover` in 0073 at no cost |
| JSON Schema 2020-12 as the default dialect ([SEP-1613](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1613)) | Sonde's schemas are plain enough to be valid in it |
| Experimental tasks ([SEP-1686](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1686)) | Not used; replaced by the Tasks extension |
| Elicitation changes ([SEP-1036](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/887), [SEP-1330](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1330), [SEP-1034](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1034)), sampling with tools ([SEP-1577](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1577)) | Not relevant: Sonde asks the client nothing |
| SSE polling ([SEP-1699](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1699)) | Not used; removed again in 2026-07-28 |
| Authorization changes ([SEP-835](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/835), [SEP-985](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/985), [SEP-991](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/991)) | Not relevant: no OAuth |
| `403` for a bad `Origin` | Done: `HttpTransport::originAllowed()` |
