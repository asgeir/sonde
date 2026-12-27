# 0156: app_info without a GUI

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Implemented in** | "Answer app_info without a GUI (0156)" (2026-12-27) |
| **Related** | [0068](0068-sonde-in-code-that-isnt-qt.md) (Sonde::Embedded), [0018](0018-endpoints-per-checkout.md) (endpoints per checkout, the instance key), [0105](0105-a-name-another-copy-holds.md) (who holds a name), [0027](0027-tool-names-and-token-cost.md) (the tool list's cost), [rough edges](../rough-edges.md#open) (2026-12-27) |

## Summary

`sonde start` and `sonde status` ask the application for `app_info` to learn that it
answers, which copy it is, and which port it took. Only Sonde::Gui registers `app_info`,
so an application with Sonde::Core alone, or with Sonde::Embedded, has no `app_info`. For
those `sonde start` waits out its `readyTimeout` and says the application isn't listening,
and `sonde status` says it doesn't answer, while every tool works. This design moves
`app_info` into Sonde::Core, with the facts that need no GUI, and lets Sonde::Gui add its
own, and makes `sonde` tell an application without `app_info` from one that doesn't
answer.

## Motivation

A session embedding Sonde in Mote, a game engine in plain C++ with SDL3, found it on
2026-12-27, and the `plain-server` example shows the same. In a project whose
`.sonde/config.json` runs `build/examples/plain-server/plain-server` with
`"local": "plain-{instance}"` and `"http": "{instance}"`:

- `sonde start` printed `started pid 40525`, then, after the timeout, `not listening on
  local socket plain-cabin-remember-leaf, http://127.0.0.1:29573/mcp after 8 s (does it
  call listenFromEnvironment()?)`.
- `sonde status` said the socket was `held by pid 40525 (…/plain-server), which doesn't
  answer: it may be stopped in a debugger, paused, hung or busy`.
- `sonde tools`, with no `--local`, found no endpoint file and asked for `--local`.
- `sonde --local plain-cabin-remember-leaf tools` listed the tools, and `sonde --local
  plain-cabin-remember-leaf call app_info` said `Unknown tool: app_info`.

The cause is in `tools/cli/endpoints.cpp`. `appInfoOverSocket()` and `appInfoOverHttp()`
call `app_info`; an error reads as no answer. `sonde start` is ready only when
`Endpoints::learnPort()` has read `endpoints.http` from `app_info`, so it never writes the
endpoint file, and every later command lacks it. `sonde status`' socket report
(`socketReport()` in `tools/cli/run.cpp`) counts the same empty answer as "doesn't
answer".

Almost all of `app_info` needs no GUI: the name and version, `pid`, `executable`,
`instance`, `endpoints`, `profile`, `qtVersion`, `sondeVersion`, `toolCatalogue`,
`arguments` and `workingDirectory` (`appInfo()` in `src/gui/windowtools.cpp`). Only
`platform`, `applicationState`, `activateInsideQt`, `screens` and the focus fields come
from Qt GUI.

## Prior art

### The MCP specification

- [Lifecycle, revision 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle):
  `initialize` answers with `protocolVersion`, `capabilities`, `serverInfo` (`name`,
  `title`, `version`, `description`, `icons`, `websiteUrl`) and `instructions`. Nothing
  says which process or build a server is, or where it listens. *Not suitable* for
  telling copies apart; `app_info` stays Sonde's own.
- [SEP-2127, Server Cards](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2127):
  a `.well-known` document that describes an HTTP server before connecting. *Not
  suitable*: Sonde finds its servers through endpoint files and local sockets, as the
  survey in `docs/research/mcp-seps-2026-12.md` already says.
- `server/discover`, of protocol version 2026-07-28 ([0073](0073-mcp-without-a-handshake.md)):
  supported versions, capabilities, `instructions` and server info. *Not suitable* for
  the same reason as `initialize`; it carries no process or endpoint.

### Sonde itself

Sonde::Gui already adds fields to `app_info` from elsewhere: `Gui::appInfo()` returns
extra fields that `appInfo()` merges in, which is how Sonde::Quick and Sonde::Inject add
theirs. The same seam can carry the GUI's fields onto a Core `app_info`.

## Decisions

### D1. Where app_info lives

- **A (recommended): in Sonde::Core, with the fields that need no GUI; Sonde::Gui adds its
  fields to the same tool.** One tool, one name and one shape. A GUI application's
  `app_info` doesn't change; a Core or Embedded one gains the tool. The tool list grows by
  one only for those, and adding a tool is allowed in 1.x.
- B: a second tool in Sonde::Core, say `app_identity`, for `sonde` to call. Nothing moves,
  but two tools say mostly the same things, and an agent learns both.
- C: no tool change; `sonde` copes without `app_info` (D2 alone). An Embedded application
  can then never be told apart from another copy, and `{instance}` ports can't be learnt.

*Decided (2026-12-27):* A, as recommended.

### D2. What `sonde` does with an application that has no app_info

Applications built with Sonde before this change still have no `app_info` when they use
Sonde::Core or Sonde::Embedded alone.

- **A (recommended): an answer of any kind counts as answering, and `sonde` says what it
  couldn't learn.** `sonde status` says the socket's holder answers, but its Sonde has no
  `app_info`. `sonde start` is ready once the local socket answers or a fixed port is
  taken; with an `{instance}` port and no local name, it says it can't learn the port
  without `app_info`, and to give `"http"` a fixed port or rebuild with a newer Sonde.
- B: as A, and also try the `{instance}` range's ports with `initialize` alone. Without
  the pid and executable, `sonde` could adopt another checkout's copy, which 0018 exists
  to prevent.
- C: nothing; only applications built after this change work.

*Decided (2026-12-27):* A, as recommended.

### D3. app_info's description

The description is one text for every server: "Application name/version, process id, Qt
version, platform, screens, focus window and focused object."

- **A (recommended): one description that says the GUI parts are there only with a GUI**,
  such as "Application name/version, process id, Qt version, endpoints; with a GUI, also
  platform, screens and focus." The tool list's token budget (`test_catalogue.cpp`) must
  still hold.
- B: a description per library, Sonde::Gui replacing Core's. Exact for each, but the same
  tool would describe itself two ways.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

- Sonde::Core registers `app_info` (moved from `src/gui/windowtools.cpp`, with
  `endpointsJson()`), with the fields above that need no GUI, and asks a hook for more
  fields. Sonde::Gui's install sets that hook to add `platform`, `applicationState`,
  `activateInsideQt`, `screens`, `focusWindow`, `focusObject`, `focus` and
  `Gui::appInfo()`'s fields, as it does now.
- `appInfoOverSocket()` and `appInfoOverHttp()` in `tools/cli/endpoints.cpp` tell three
  cases apart: no answer, an answer without `app_info`, and `app_info`'s result.
  `sonde status` and `sonde start` say which, as D2 describes.
- The `app_info` description changes as D3 says.

### Tests

- A Sonde::Embedded test (`tests/embedded/`) that `app_info` answers with `pid`,
  `executable`, `instance` and `endpoints`.
- A test that drives `plain-server`, an Embedded example, through `sonde start`, `sonde
  status` and `sonde tools` with an `{instance}` local name and port, as the Motivation
  does by hand: `start` is ready, `status` says the holder answers, and `tools` needs no
  `--local`.
- The GUI's `app_info` keeps its fields: the existing tests.

## Alternatives considered

D1 B and C, and D2 B, above.

## Implementation notes

In "Answer app_info without a GUI (0156)" (2026-12-27):

- The hook is `ServerPrivate::moreAppInfo`, which Sonde::Gui's `installWindowTools()` sets.
  Core's `app_info` is installed with Core's state tools (`installStateTools()`), so
  Sonde::Gui no longer registers it.
- `sonde` asks with `askAppInfoOverSocket()` and `askAppInfoOverHttp()`, which say whether
  the server answered the call at all. With a local name and no `app_info`, `sonde start`
  is ready on the socket alone, and writes the endpoint file without a URL. With an
  `{instance}` port and no local name it doesn't stop at once, because an older copy of
  another checkout may answer on the range first: it waits, as before, and says at the
  timeout that a server answered without `app_info`.
- The description says "pid" rather than D3's "process id": the tool list was one byte over
  its budget (`test_catalogue.cpp`).
- `endpoints.local` is the socket's server name, its full path on Unix, as it was for a
  GUI application.
- The smoke test drives `plain-server` through `sonde start`, `status` and `app_info` from
  the endpoint file (`run_plain_server_project()` in `tests/smoke/plainserver.py`).
  `examples/repro-scripts/sonde.d.ts` changes with `app_info`'s description.

## Open questions

None yet.

## References

- `tools/cli/endpoints.cpp`: `appInfoOverSocket()`, `appInfoOverHttp()`,
  `Endpoints::learnPort()`.
- `tools/cli/run.cpp`: the wait in `start`, `socketReport()`.
- `src/gui/windowtools.cpp`: `appInfo()`, `installAppInfo()`.
