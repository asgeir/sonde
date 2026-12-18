# 0010: The agent loop: sonde and bridge --reconnect

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-29 (after the fact) |
| **Updated** | 2026-12-18 |
| **Implemented in** | "Add input-delivery reports, signal_watch, qtmcp-run and bridge --reconnect" (2026-11-29); fixes in "Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29) |
| **Updates** | [0002](0002-core-server.md) (the bridge), [0006](0006-containers.md) |
| **Updated by** | [0018](0018-endpoints-per-checkout.md) (an endpoint for each checkout), [0038](0038-bridge-before-the-application.md) (a bridge started before the application), [0028](0028-one-command-and-one-directory.md) (`qtmcp-run`), [0030](0030-sonde-command-in-cpp.md) (`sonde-bridge`), [0128](0128-the-application-log-without-waiting-on-the-disk.md) (the application's output through a pipe) |
| **Related** | [0014](0014-code-style-and-hooks.md) |

## Summary

So that a coding agent can build, restart and check the application on its
own, as often as it needs:
- **`tools/sonde`** builds, replaces and stops a configured application,
  and waits until Sonde listens;
- **`sonde-bridge --reconnect`** keeps an MCP client's connection working
  across application restarts;
- **templates** for VS Code, CLion, `.sonde/config.json` and the agent's
  instructions set it up.

## Motivation

An agent that can only edit code has to ask whether its change worked. The
steps where agents usually fail:
- starting the application in the foreground and blocking;
- starting a second copy;
- losing their connection on every restart;
- not noticing that the build failed.

## Design

- **`sonde start|restart|stop|status|log`** reads `.sonde/config.json`
  (build command, run command, environment, local socket name, HTTP port).
  - It sets `SONDE_LOCAL` and `SONDE_HTTP`.
  - The output is short, for agents, and the exit status says what failed:
    0 success, 1 the application, 2 the build, 3 the configuration.
  - Its state (the pid and logs) is kept in `.sonde/state/`.
- **Two ways for the agent to connect:**
  - `sonde` over HTTP, from the agent's shell. It starts a new session
    by itself on a 404, so restarts don't matter.
  - An MCP server through `sonde-bridge --reconnect`.
- **`--reconnect`:** when the application goes away, the bridge keeps the
  client's side open:
  - it answers the requests left unanswered with a JSON-RPC error;
  - it holds new requests for up to 15 s (`--hold`);
  - when the application is back, it reconnects and replays the client's
    handshake (`initialize`, `notifications/initialized`, the log level,
    the subscriptions), using ids of its own and swallowing the answers;
  - it then sends `tools/list_changed` and `resources/list_changed`.
- **Way A and way B:** the agent runs the application (`sonde`), or you
  run it in your IDE and the agent connects. Both use the same socket name
  and port.

## Alternatives considered

- **Reconnecting in the MCP client:** most clients can't do it themselves,
  and agents can't ask them to.
- **Queueing requests forever while the application is away:** stale clicks
  would run against a new build long after they were sent. Holding them for
  a while, then giving an error, is predictable.

## Implementation notes

- **`sonde` said "ready" when another copy held the socket name.** Its
  readiness probe connected to *that* copy. It now refuses to start while
  something else answers, and reports Sonde's own listen errors from the
  application's output.
- **`--hold` was added** so the hold timeout could be tested in seconds
  rather than 15.
- **`PeerClosedError`** arrives as an error on every disconnect. It is left to
  the disconnect handler, so the bridge doesn't exit or retry twice.
- **Closing stdin while reconnecting** answers the held requests, then exits.
- **"Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29)**, from the review:
  - A pid file left behind after a reboot could have made `sonde`
    stop an unrelated process group, the one that now had that pid. It now
    records the process's start time too, and only signals a process that
    matches.
  - Another user's process counts as "not ours".
  - A stop prints one message, not two.

## References

- `tools/sonde`, `tools/bridge/main.cpp`, `templates/`
- [agent-loop.md](../guide/agent-loop.md)
- `tests/smoke_test.py` (`run_launcher`, `run_reconnect`)
