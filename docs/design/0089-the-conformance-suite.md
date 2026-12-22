# 0089: Running MCP's conformance suite

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-22 |
| **Implemented in** | "Run MCP's conformance suite in CI (0089)" (2026-12-09) |
| **Related** | [0073](0073-mcp-without-a-handshake.md) (2026-07-28), [0074](0074-protocol-limits.md) (protocol limits), [0075](0075-the-events-extension.md) (Events), [0024](0024-continuous-integration.md) (CI) |

## Summary

Sonde writes its MCP protocol code by hand (`dispatch.cpp`, `modern.cpp`, the HTTP
transport, the bridge), so no SDK's conformance tests cover it, and since 0073 it speaks
two eras of the protocol. MCP's official conformance suite tests a running server over
HTTP, scenario by scenario, for 2025-11-25 and 2026-07-28, and checks every message
against the specification's schema. This document proposes a small fixture application
that registers the suite's test tools and resources through Sonde's public API, a Linux
CI job that runs the suite's required scenarios for both revisions against it, and an
expected-failures file in which every entry says why: something Sonde doesn't do on
purpose, a gap in the public API, or a bug to fix.

## Motivation

### What found the spec gaps so far

The gaps Sonde has had with the specification were found by chance: 0040 misread how
text and structured content relate, 0073 found the handshake gone, and 0074's limits came
from a review. Each was a reader noticing. A suite that tests the wire does it every
push.

### Why now

The suite now covers 2026-07-28 (`--spec-version 2026-07-28`), which Sonde has spoken
since 0073, and SEP-2484 makes a conformance scenario a condition for any standards SEP
to become Final. So the suite follows the specification as it changes, which is the
part of Sonde most likely to drift.

### Goals and non-goals

- **Goal:** run the scenarios each revision requires against Sonde's HTTP transport, in
  CI, with a reason for every scenario that fails.
- **Goal:** schema-check every message Sonde sends in those scenarios.
- **Non-goal:** the local socket and the bridge (stdio): the suite tests only a URL. The
  smoke test keeps covering them.
- **Non-goal:** features Sonde doesn't offer (prompts, sampling, elicitation): the suite
  shows they are absent; it is not a reason to add them.

## The MCP specification

Checked on 2026-12-09:

- **[The conformance suite](https://github.com/modelcontextprotocol/conformance).** An npm
  package, `@modelcontextprotocol/conformance` (latest release v0.1.16; `main` is
  0.2.0-alpha.12). `conformance server --url <url>` runs scenarios against a running
  server over HTTP; `--spec-version` takes `2025-11-25`, `2026-07-28` or `draft`;
  `--requirements <revision>` runs the scenarios that revision requires and scores them;
  `--expected-failures <file>` turns a known failure into a pass and a known failure that
  now passes into a failure, so the file can't go stale. Results are written to
  `results/server-<scenario>-<time>/checks.json`. Every scenario also checks that each
  message the server sends matches the specification's JSON schema
  (`wire-schema-valid`). No scenario connects over stdio. **Verdict: used.**
- **Fixtures.** Most scenarios call named fixtures, the same as the suite's reference
  server (`examples/servers/typescript/everything-server.ts`): tools such as
  `test_simple_text`, `test_image_content`, `test_audio_content`,
  `test_embedded_resource`, `test_multiple_content_types`, `test_tool_with_progress` and
  `test_error_handling`; resources `test://static-text`, `test://static-binary`,
  `test://watched-resource` and the template `test://template/{id}/data`; prompts such as
  `test_simple_prompt`. Some need none: `server-initialize`, `tools-list`,
  `resources-list`, `sep-2164-resource-not-found`, and most of `server-stateless`
  (`server/discover`, version negotiation, `_meta` validation). A missing fixture is
  reported as a failure of its scenario, or as untestable. **Verdict: Sonde provides
  them in a fixture application.**
- **[SEP-2484](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2484).**
  Final: a standards SEP needs a scenario before it is Final. It binds SEP authors, not
  servers. **Verdict: the reason the suite tracks the specification; nothing to do.**
- **Published results.** No page lists servers' conformance results; `tier-check` is a
  local report for SDKs. **Verdict: nothing to publish to.**

Not verified: which scenarios outside tools, resources, prompts, lifecycle and stateless
need fixtures (tasks, skills, caching, the HTTP header and SSE scenarios), and whether a
release newer than v0.1.16 is on npm.

## Design

### The fixture application

`tests/conformance/fixture.cpp`, a `QCoreApplication` that registers the suite's
fixtures with `Sonde::Server` and listens on HTTP at a port given on its command line.
It uses only the public API, so a fixture Sonde can't register is a fact about the API,
not about a test hook. From what the API has today:

| Fixture | How | |
|---|---|---|
| `test_simple_text`, `test_error_handling` | `ToolResult::text`, `ToolResult::error` | yes |
| `test_image_content` | `ToolResult::image` | yes |
| `test_audio_content`, `test_embedded_resource`, `test_multiple_content_types` | `ToolResult::addContent` with an audio or resource block | yes |
| `test_tool_with_progress` | an async tool and `ToolCall::reportProgress` | yes |
| `test://static-text`, `test://static-binary` | `ResourceContents::fromText`, `fromBlob` | yes |
| `test://watched-resource` | a resource and `notifyResourceUpdated` | yes |
| `test_tool_with_logging` | `Server::sendLogMessage` (2025-11-25 only: modern clients get no log notifications, 0073) | yes |
| `test://template/{id}/data` | Sonde has no resource templates | expected failure |
| prompts, `test_sampling`, `test_elicitation` | Sonde has no prompts, sampling or elicitation | expected failure |

It is built with the tests (`SONDE_BUILD_TESTS`) and not installed.

### The run

`tests/conformance/run.py <build-dir>` starts the fixture on a free port, then runs the
suite twice, `--requirements 2025-11-25` and `--requirements 2026-07-28`, each with its
expected-failures file (`tests/conformance/expected-2025-11-25.yaml`, and one for
2026-07-28), stops the fixture, and prints each failing check with its scenario. Its exit
status is the suite's.

The suite is pinned: `tests/conformance/package.json` and its `package-lock.json` name an
exact version, installed with `npm ci`, never `npx` of the latest. Moving to a newer
version is a commit of its own, which may add expected failures, as moving Doxygen is.

### Every expected failure says why

Each entry in an expected-failures file has a comment with one of three reasons:

- **Not offered,** with the design that decided it (prompts, sampling, elicitation);
- **API gap,** a fixture the public API can't register (resource templates), which
  becomes a candidate for a design of its own;
- **Bug,** with what fixes it: an entry like this is temporary, and phase 2 removes it.

### Where it runs

A job `conformance` in `ci.yml`, on Linux with the release build of the `test` job's Qt,
which sets up Node with the version the docs workflow uses. Not on macOS or Windows: the
protocol code is the same on every platform, and macOS runners are scarce. Not in
`tools/check.py pre-push`: it needs Node and the network, and takes longer than a hook
should; a contributor runs `tests/conformance/run.py` when changing the protocol, as
[developing.md](../guide/developing.md) will say.

### Phases

1. The fixture, `run.py`, the pinned suite and the CI job; the first run's failures go
   in the files, each with its reason, and the results in this document.
2. The bugs the first run finds are fixed, each in a commit of its own or a design if it
   changes behaviour, and their entries removed.

## Alternatives considered

- **Run it against an example application** (the widgets demo). No fixtures, so only the
  handful of fixture-free scenarios would run, and most failures would say "no such
  tool", not anything about Sonde.
- **A fixture inside Sonde,** compiled in with a flag. It would test hooks, not the API
  users have, and the API gaps would stay hidden.
- **`npx` of the latest version.** A new release would fail CI for reasons unrelated to
  the change being tested.
- **Every platform.** Triples the cost for code that doesn't differ by platform.
- **In the pre-push hook.** Needs Node and a download, and the hook is already three
  minutes.

## Decisions as proposed

1. **A fixture application on the public API only;** what it can't register is an
   expected failure marked "API gap". *Alternative:* an example application with the
   fixture-free scenarios only.
2. **Both revisions, by `--requirements`,** each with its own expected-failures file.
   *Alternative:* 2025-11-25 only until 2026-07-28 leaves Beta in clients.
3. **Every expected failure has a reason:** not offered, API gap, or bug.
   *Alternative:* a bare list.
4. **The suite pinned to an exact version** with `package-lock.json`; updates are
   commits of their own. *Alternative:* `npx` of the latest.
5. **A Linux CI job only,** and `tests/conformance/run.py` for contributors; not in the
   pre-push hook. *Alternative:* also in pre-push when Node is present.
6. **Two phases:** the run and its baseline first, fixes second. *Alternative:* fix
   everything before the job is required.

## Decisions

1. **Accepted (2026-12-09): a fixture application on the public API only;** what it
   can't register is an expected failure marked "API gap".
2. **Accepted (2026-12-09): both revisions, by `--requirements`,** each with its own
   expected-failures file.
3. **Accepted (2026-12-09): every expected failure has a reason:** not offered, API gap,
   or bug.
4. **Accepted (2026-12-09): the suite pinned to an exact version** with
   `package-lock.json`; updates are commits of their own.
5. **Accepted (2026-12-09): a Linux CI job only,** and `tests/conformance/run.py` for
   contributors; not in the pre-push hook.
6. **Accepted (2026-12-09): two phases:** the run and its baseline first, fixes second.

## Implementation notes

Phase 1, 2026-12-09.

- **The suite's version.** The latest release, 0.1.16, has no `--requirements`, and
  lists no 2026-07-28 scenarios. `tests/conformance/package.json` pins 0.2.0-alpha.12,
  npm's `alpha` tag, with its lock file. Move to a release when one has
  `--requirements`.
- **Where it runs.** Two steps of the Linux `test` job, not a job of their own: they use
  the build that job has just made and take about three seconds, where a job would build
  Sonde again. Decision 5 is otherwise as accepted.
- **The fixture** registers what the table under "The fixture application" says, and
  three more the first run asked for: `test_logging_tool` and `test_trigger_tool_change`
  (2026-07-28's `server-stateless`, which checks that nothing is logged without a log
  level, and that a listen stream hears `tools/list_changed`), and
  `json_schema_2020_12_tool`, whose input schema's 2020-12 keywords reach the client
  unchanged. `test_missing_capability` stands for a tool that needs sampling; Sonde
  asks the client for nothing, so it is "not offered", not an API gap.
- **Warnings fail.** The suite counts a WARNING, a SHOULD, as a failure in its baseline
  check. Without `test_trigger_tool_change`, the list-changed check warned and failed.
- **Results.** Every message Sonde sent was valid against the schema
  (`wire-schema-valid` passed in every scenario). The failures, all in the
  expected-failures files:

  | | 2025-11-25 | 2026-07-28 |
  |---|---|---|
  | Required scenarios | 30 | 37 |
  | Not offered: prompts and completions | 6 | 7 |
  | Not offered: sampling, elicitation, multi round-trip requests | 4 | 15 |
  | Not offered: `initialize` on a 2026-07-28 request | | 1 check |
  | API gap: resource templates | 1 | 1 |
  | Bug | 0 | 0 |

  Scenarios that each fail as a whole count once; 2026-07-28's `server-stateless` and
  `caching` have entries for single checks, so the other checks in them must pass.
- **`initialize` on 2026-07-28.** `server-stateless` sends `initialize` with the
  2026-07-28 header and expects 404, for a server that doesn't implement it. Sonde does:
  it serves both eras on one endpoint, and `initialize` starts a 2025-11-25 session
  whatever its header says (0073). That is on purpose, so it is "not offered", not a bug.
- **Phase 2** has no bugs to fix. Resource templates are in
  [rough-edges.md](../rough-edges.md), for a design of their own if an application
  needs them.
- **Resource templates since** (2026-12-22): design [0111](0111-resource-templates.md)
  added them to the public API, so no expected failure is an API gap any more, and
  phase 2 has nothing left to do.

## References

- `src/core/dispatch.cpp`, `src/core/modern.cpp`, `src/core/httptransport.cpp`: the
  protocol code under test
- `src/core/sonde/types.h` (`ToolResult`, `ToolCall::reportProgress`,
  `ResourceContents`), `src/core/sonde/server.h`
- `.github/workflows/ci.yml`, `.github/workflows/docs.yml` (Node)
- [docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md), "The official
  conformance suite"
