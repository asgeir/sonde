# 0081: Tool profiles: what a client may do

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Add tool profiles: endpoints that only watch (design 0081)" (2026-12-10) |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-13 |
| **Related** | [0027](0027-tool-names-and-token-cost.md) (tool groups, and what the list costs), [0033](0033-approving-clients.md) (approving clients), [0069](0069-trusting-the-endpoint-file.md) (the endpoint file), [0071](0071-windows-for-a-process-without-any.md) (`sonde view`), [0072](0072-instructions-that-point-to-tools.md) (instructions that point to tools), [0016](0016-main-thread-stack-samples.md) (stack samples) |

## Summary

Today a client that is let in may call every tool the application installed: click, type,
set properties, run QML, freeze the main thread. The application can choose which tool
groups to install, but only once, for every client. This document adds *tool profiles*: three
fixed levels of what a session may do to the application, set by the application and
enforced by the server.

- **`full`:** every installed tool, as today, and the default.
- **`observe`:** nothing that changes the application. Reads may still cost it work:
  screenshots, tree walks, signal hooks.
- **`monitor`:** only cheap reads of what the application publishes or exposes: its
  events, marks, status and object properties. No rendering, no hooks on every signal, no
  tree walks, no stopping threads on demand.

A listener has a profile, so one application can offer a full endpoint to a developer's
agent and a monitoring one beside it. The approval hook can lower a session's profile
further. A session lists only its profile's tools, and its instructions only mention
those.

This is a limit on what a client may do, not a way to choose tools for a task. An agent's
tool discovery covers the task, and Skills say which tools fit it (see Alternatives).

## Motivation

- **Monitoring a live system.** For a running system such as a control-room display, a
  developer may want an agent, or a `sonde view` window, to watch it and never act on it.
  With Sonde today, the only way to make sure is not to install the input and state tools
  at all. Then the developer's own agent can't use them either.
- **Probe effects.** Some reads cost the application work. `signal_watch` hooks every
  signal emission in the process. `window_screenshot` renders a frame. `app_stall_arm`
  samples the main thread's stack often. `object_tree` walks every object. A monitoring
  client should not be able to start those, by mistake or by an agent's choice.
- **`sonde view` as a dashboard.** The viewer (0071) hosts the windows and instruments in
  its own process, and reads the application through MCP. Against a monitoring endpoint,
  the application does no rendering for it. It only answers reads of the objects being
  shown.
- **A shorter tool list, as a side effect.** A monitoring session lists 6 tools rather
  than 42.

Goals:

- An application can offer endpoints of different profiles at the same time.
- The limit is enforced in the application, so no client can get past it.
- An agent in a lower profile knows what it is in, and why a tool is missing.
- 1.x stays source compatible: everything is added; `full` behaves as today.

Non-goals:

- **Choosing tools per task** (debugging, layout, performance). See Alternatives.
- **Removing Sonde's own cost.** The server thread, the event sources and stack sampling
  (`StackSampling`) run whatever the profile. Reading an object's properties runs their
  getters on its thread. `monitor` limits what a client can make the application do on top
  of that.
- **Authentication.** A profile limits a session that was let in. Who is let in is still the
  approval hook's and the token's job (0033).

## The MCP specification

Checked against the 2026-07-28 revision, its extensions, and the survey in
`docs/research/mcp-seps-2026-12.md`, updated where noted:

- **Tool annotations** ([`ToolAnnotations`](https://modelcontextprotocol.io/specification/2026-07-28/schema),
  [tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)):
  `readOnlyHint`, `destructiveHint`, `idempotentHint`, `openWorldHint`. They are hints that
  a client must treat as untrusted unless they come from a trusted server. They don't
  limit anything.
  *Used:* an application tool's `readOnlyHint` decides its profile when the application
  says nothing else. Sonde completes its own annotations to match (decision 4). Here the
  server enforces its own hints, so their being untrusted doesn't matter.
- **Tool groups and tags,** [SEP-1300](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1300):
  rejected on 2025-12-01. **Primitive grouping,**
  [SEP-2084](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2084):
  rejected on 2026-02-05. The
  [progressive-disclosure interest group](https://github.com/modelcontextprotocol/progressive-disclosure-wg)
  has since settled on stateless `groups/list` and `groups/get`, with a `description` that
  says when to use a group (its decision log, 2026-10-27).
  *Not suitable:* that work is about discovery, so that a client loads fewer tools, not
  about what a client may call. *Watch:* if groups reach the specification, Sonde's
  groups (0027) map onto them within each profile.
- **Server variants,** [SEP-2053](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2053),
  and its [experimental extension](https://github.com/modelcontextprotocol/experimental-ext-variants):
  closed on 2026-09-23, to be reopened with the grouping work. A server offers several
  versions of itself, and the client picks one per request in `_meta`.
  *Not suitable:* the client chooses, so it can't be a limit. A profile is chosen by the
  application, and a client can only narrow it (decision 2).
- **Authorization:** MCP limits a client through OAuth scopes. *Not suitable:* Sonde uses
  no OAuth. It uses a token from the endpoint file and the application's approval
  (0033, 0069). Profiles play the part that scopes would.

Nothing in the specification, its extensions or open SEPs has a server enforce a
read-only or monitoring limit.

## Design

### 1. Three profiles, nested

```cpp
namespace Sonde {
/// What a session may do to the application (design 0081). Each profile includes the
/// ones before it.
enum class ToolProfile {
    Monitor, ///< cheap reads of what the application publishes or exposes
    Observe, ///< reads that change nothing, whatever they cost
    Full,    ///< everything installed
};
}
```

The built-in tools, by the lowest profile that lists them:

| Profile | Tools | The rule |
|---|---|---|
| `monitor` | `app_info`, `app_status`, `event_read`, `event_wait`, `mark_read`, `object_inspect` | Reads what the application publishes (events, marks) or exposes (an object's properties), at a cost bounded by the answer |
| `observe` | `window_list`, `window_screenshot`, `object_tree`, `object_at`, `model_read`, `action_list`, `state_wait`, `state_snapshot`, `state_diff`, `state_record`, `layout_explain`, `layout_overflow`, `qml_binding`, `signal_watch`, `signal_unwatch`, `signal_trace_start`, `signal_trace_stop`, `app_stall_arm`, `ui_template_list` | Changes nothing in the application, but may render, walk, hook or sample |
| `full` | `input_*` (6), `object_set`, `object_invoke`, `qml_eval`, `model_locate` (it scrolls), `window_resize`, `app_freeze`, `app_handover`, `ui_open`, `ui_close`, `ui_template_save`, `ui_template_delete` | Changes the application, its windows or its files |

`ui_open` is `full`: its window runs in the application. The viewer's own `ui_open` runs in
the viewer, so it is there whatever the application's profile (section 6).

### 2. A listener has a profile

```cpp
// Server: added overloads. The existing ones mean ToolProfile::Full.
bool listenLocal(const QString &name, ToolProfile profile);
bool listenHttp(const QHostAddress &address, quint16 port, ToolProfile profile,
                const QString &path = QStringLiteral("/mcp"));
void setHttpAuthToken(const QString &token, ToolProfile profile);
bool isListening(ToolProfile profile) const;
QString localServerName(ToolProfile profile) const;
QUrl httpUrl(ToolProfile profile) const;
```

There is one listener per transport and profile. `listenLocal(name, profile)` starts or
replaces that profile's local listener, as `listenLocal(name)` does for `full` today. So
"a full socket for the developer, and a monitoring port for the dashboard" is two calls.
An application that should only ever be monitored opens only a `monitor` listener.

An HTTP listener has its own token. A monitoring client then never holds the full
endpoint's token. Without a token of its own, a listener uses the `full` one.

`listenFromEnvironment()` reads `SONDE_PROFILE` (`full`, `observe` or `monitor`; default
`full`) for the listeners it starts. The endpoint file lists each listener with its
profile. `sonde` uses the `full` one unless `--profile` says otherwise.

### 3. A session's profile

A session gets its listener's profile. The approval hook may lower it:

```cpp
// SessionRequest: added.
ToolProfile profile() const;           // the listener's
void approve(ToolProfile atMost) const; // lets the client in with at most that profile
// SessionInfo: added.
ToolProfile profile;
```

`approve()` without an argument keeps the listener's profile. A profile higher than the
listener's is lowered to the listener's: the hook can only narrow. A notebook-style
application can then ask its user "let this client watch, or also act?".

A session's profile doesn't change while it lasts. A changing tool list would need
`notifications/tools/list_changed`, which clients handle unevenly, and it would empty the
client's prompt cache.

### 4. A tool's profile

```cpp
// ToolDefinition: added, last.
std::optional<ToolProfile> profile; ///< The lowest profile that lists the tool (design 0081).
```

Without it, a tool whose `readOnlyHint` is true is `observe`, and any other tool is `full`.
`monitor` is only by saying so: whether a read is cheap is the application's call. The
built-in tools set it as in the table.

Sonde completes its own annotations to match. `ui_template_list` gains `readOnlyHint`.
`signal_watch`, `signal_trace_start` and `app_stall_arm` stay without it, because they
change what Sonde records, though not the application. `test_catalogue.cpp` checks that
every built-in tool has a profile, and that a tool with `readOnlyHint` isn't `full`.

### 5. What the agent sees

- **`tools/list`** lists only the session's tools.
- **The instructions** (0072) include only the paragraphs for groups that have a listed
  tool. Below `full`, they open with one sentence: "This endpoint is for monitoring: it
  reads the application and never changes it." The paragraphs are then built per
  profile; there are at most three versions.
- **`app_info`** reports `"profile"`.
- **Calling a tool that isn't listed** fails as a tool error that names the profile:
  "`input_click` isn't available: this endpoint is for monitoring." The agent then
  knows the tool exists and why it can't use it, rather than taking Sonde for broken.
  Calling a tool that doesn't exist at all fails as today.
- **Event sources** are all readable in every profile. Reading them costs the application
  nothing more.

### 6. The bridge and the viewer

- **`sonde bridge --profile P` and `sonde view --profile P`** narrow on the client side.
  They list only P's tools, and refuse the rest without asking the application. This is for
  an agent's sake, such as a smaller list or a session that should only watch. It isn't a
  limit, since the application still accepts more. The server-side profile is the limit.
- **The viewer** reads the application's profile from `app_info`. Its own window tools are
  there whatever the profile. Below `full`, its instruments are read-only: a field that
  would call `object_set` is disabled, and says why.
- **`sonde` commands** report a refused tool with the same message, and `sonde status`
  shows each endpoint's profile.

### Tests

- A server with a `full` and a `monitor` listener: each lists its own tools, and a
  `monitor` session's call to `input_click` fails with the profile's message (`tests/core`).
- The approval hook lowers a session's profile, and can't raise it.
- An application tool's profile: explicit, from `readOnlyHint`, or `full`.
- The smoke test's sweep (`tests/smoke/sweep.py`) runs once per profile against
  stream-player. Every listed tool is answered, and every other one is refused with the
  message.
- The viewer against a `monitor` endpoint: a strip chart reads, and a field is disabled.

## Alternatives considered

- **Profiles per task** (debugging, layout, performance), chosen by the agent or the
  user. Rejected:
  - Picking the wrong profile costs more than a long list. 0039 and 0072 found that an
    agent's failure is missing a tool it has, not having too many, and a task's kind is
    rarely known at its start.
  - Switching mid-session needs `tools/list_changed` and empties the prompt cache.
  - Clients already load tools on demand (tool search), and Skills (SEP-2640, adopted)
    can say which tools fit a task without hiding any.
- **Named lists of tools, chosen by the application.** More flexible, but every
  application would have to classify 42 tools, and lists go stale when tools are added.
  The three levels classify new tools by a rule. An application that wants less still
  installs fewer groups.
- **A second `Server` for monitoring.** It needs no new API, but only one
  `LogEventSource` can be active per process, so the second server has no log events.
  Each server would also sample stacks on its own.
- **Profiles per token only.** That covers HTTP, but not the local socket, which has no
  token.
- **Hiding tools without refusing them** (client side only): not a limit (decision 2).

## Decisions

Each with a recommendation first. All six recommendations were accepted on 2026-12-09.

### 1. What a profile is

- **Recommended: three fixed, nested levels by effect** (`monitor`, `observe`, `full`).
  Every tool has a rule-based place, new tools included, and an agent can be told in one
  sentence what its endpoint does.
- *Named lists chosen by the application:* see Alternatives.
- *Two levels* (`read-only` and `full`): simpler, but then "read-only" still includes
  signal hooks, screenshots and stack sampling, the probe effects a monitoring endpoint
  is meant to avoid.

### 2. Who sets it

- **Recommended: the application, enforced in the server. A client may only narrow it**
  (`--profile` in the bridge and the viewer).
- *The client picks, as with Variants:* convenient, but it limits nothing.

### 3. How an application offers several

- **Recommended: a listener per transport and profile, and the approval hook may lower
  a session's.** Endpoints side by side cover "a dashboard beside the developer's
  agent". The hook covers "ask the user how far to trust this client".
- *Per session only* (the approval hook): one endpoint, but every application would have
  to write a hook to get a monitoring endpoint, and the hook only knows what a client
  says about itself.
- *A second `Server`:* see Alternatives.

### 4. Where `monitor` stops

- **Recommended: the six tools in the table,** including `object_inspect`. The viewer's
  instruments need it, and its cost is reading one object's properties.
- *Without `object_inspect`* (events, marks and status only): the least probe effect, but
  a dashboard could show only what the application publishes as events. That would need
  a new way to publish values.
- *With `model_read` and `state_wait`:* each is a bounded read too, but `state_wait`
  re-checks its condition at an interval, and `model_read` may make a model fetch more.
  They stay in `observe`.

### 5. Application tools without a profile

- **Recommended: `observe` when `readOnlyHint` is true, otherwise `full`.** Existing
  applications' tools fall into place with no change, and `monitor` is a promise only
  the application can make.
- *Always `full`:* safe, but a read-only tool vanishes from an `observe` endpoint until
  its author notices.

### 6. A refused call

- **Recommended: a tool error that names the profile.** The agent learns why, and stops
  trying.
- *"Unknown tool", as for a name that doesn't exist:* reveals nothing, but the profile
  isn't a secret, since `app_info` reports it, and the agent would take Sonde for broken.

## Open questions

- **Environment variables for two listeners.** `SONDE_PROFILE` gives every listener
  from the environment one profile. Should `sonde start` be able to open a `full` and a
  `monitor` endpoint together (`SONDE_MONITOR_LOCAL`, say), or is that the application's
  C++ to write? Recommendation: C++ only, until someone needs it in development.
- **A cheaper `object_inspect` for the viewer.** The viewer polls the whole inspection
  (classes, every property, signals, slots) to show one value. Reading only the named
  properties would cut the probe effect further. That is a separate change; it helps
  every profile.

## Implementation notes

Implemented on 2026-12-10. The server is in `src/core/server.cpp` (listeners,
instructions), `dispatch.cpp` (the catalog per profile, `tools/list`, the refusal) and
`sessions.cpp` (the approval); the bridge's narrowing in `tools/bridge/bridge.cpp`, the
viewer's in `tools/viewer/`. The tests are `tests/core/test_profiles.cpp`, the profile
check in `tests/gui/test_catalogue.cpp`, a viewer test in `tests/gui/test_viewer.cpp`,
and three sweeps of stream-player in the smoke test (`monitor` and `observe` from
`SONDE_PROFILE`, and `sonde-bridge --profile monitor` against a `full` endpoint).

What differs from the design, or wasn't in it:

- **The getters follow the existing names:** `isListeningHttp(profile)`,
  `isListeningLocal(profile)`, `httpPort(profile)`, `httpUrl(profile)` and
  `localServerName(profile)`, overloads of the functions there are, rather than a new
  `isListening(profile)`.
- **A session is answered only by the listener that made it.** HTTP sessions were found
  by id in one table for the server; a `full` session's id sent to the `monitor` port is
  now "Session not found", so a monitoring client that learns an id gains nothing.
- **How a narrowing client learns each tool's profile.** The bridge can't tell `monitor`
  from `observe` by `readOnlyHint`. Each `tools/list` entry carrying its profile in
  `_meta` would cost every session about 350 bytes of the tool list (11 tools whose
  profile isn't what their hint implies), for a feature few clients use. Instead a
  client asks: a `tools/list` request with `_meta: {"sonde/profiles": true}` gets
  `_meta["sonde/profile"]` on each entry. The bridge adds it to the client's requests
  only under `--profile`, and takes it out of the answer. Against a server older than
  1.15 it falls back to the hint.
- **`signal_watch`, `signal_unwatch`, the trace tools and `app_stall_arm`** set
  `profile = Observe` explicitly, since they have no `readOnlyHint` (section 4).
- **Instructions per profile.** Each tool set says which profiles its paragraph is for
  (`ServerPrivate::appendInstructions(text, lowest, highest)`); `Server::appendInstructions()`
  is for every profile, and `Server::instructions()` gives the `full` text. A paragraph
  goes with its group, so the `monitor` instructions keep the object-spec paragraph,
  which also names `object_tree` and `object_set`.
- **`app_info`'s `endpoints`** keeps `local` and `http` for the `full` listeners, as
  before, and lists the others under their profile's name. A session sees only the
  endpoints that can do no more than it can: a monitoring client doesn't learn the full
  socket's name.
- **A wrong `SONDE_PROFILE`** opens no listener, with a warning, rather than falling back
  to `full`: a typo must not give a client more than was asked for.
- **`sonde`'s side.** The endpoint file always has `"profile"`; `sonde status`, `sonde
  start` and `sonde endpoint` mention it only when it isn't `full`, so their output is
  unchanged by default. The profile comes from `SONDE_PROFILE` in the configuration's
  `"env"` or `sonde`'s environment, not from the application, which could open listeners
  of other profiles in its own code.
- **The viewer.** Sonde's own instruments never write, so "read-only below `full`" is the
  mirrors': `describe()` reports no property writable, and an assignment fails at once
  with "object_set isn't available: this endpoint is for monitoring.", in the window's
  log of failed writes. The viewer asks `app_info` for its own session's profile, and
  takes the lower of that and `--profile`.
- **Not limited by profile:** resources (an application's own as well as the event
  sources'), and Sonde's own methods (`sonde/record*`), which record what the user does
  rather than act.
- **The bridge refuses calls until the tools are listed (the 1.15.0 review, 2026-12-10).**
  It knew a tool's profile only from the client's `tools/list`, and passed on a tool it
  didn't know, so a client that called `input_click` without listing first got the click
  through a `monitor` bridge. Now, before the application's list has come, it refuses
  every call it can't place, saying to ask for `tools/list` first; the viewer's own tools
  still go through. After the list, a tool the application didn't list is passed on, and
  the application refuses it as before. `tests/smoke/streamplayer.py` checks both.

## References

- `src/core/sonde/server.h`, `src/core/sonde/session.h`, `src/core/sonde/types.h`
  (`ToolDefinition`)
- `tests/gui/test_catalogue.cpp`, `tests/smoke/sweep.py`
- `tools/viewer/mirrors.cpp` (how the viewer reads objects), `tools/bridge/`
- [tools.md](../guide/tools.md#groups-and-what-they-cost) (groups and their cost),
  [release.md](../guide/release.md) (approving clients)
