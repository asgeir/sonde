# 0006: Applications in containers

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-29 (after the fact) |
| **Updated** | 2026-12-13 |
| **Implemented in** | "Add container workflow: guide, dev image, docker bridge and Docker test" (2026-11-29) |
| **Updated by** | [0010](0010-agent-loop.md) (`--reconnect`, and where it doesn't help), [0028](0028-one-command-and-one-directory.md) (`qtmcp-docker-bridge`) |
| **Related** | [0002](0002-core-server.md) |

## Summary

When the application runs in a Docker container, perhaps started from an
IDE, the agent connects through `docker exec`:
- `tools/sonde bridge --docker` waits for the container, found by name or by
  label;
- it then runs `sonde-bridge` *inside* the container, on the application's
  local socket.

The agent sees a plain stdio MCP server: no ports, and no HTTP.

## Motivation

- Some agents refuse HTTP MCP servers, even on localhost.
- Publishing a port from a container is easy to get wrong
  (`-p 8765:8765` publishes it on every interface).
- The typical moment is "I hit a bug in the app my IDE started in a
  container; agent, help". It shouldn't need any setup at that point.

## Design

- **The application listens on a local socket** in development builds
  (`SONDE_LOCAL`). It costs nothing and opens no port.
- **The container is labelled.** `sonde bridge --docker label=myapp` waits for
  a running container with that label, then does
  `docker exec -i <container> sonde-bridge --wait <name>`.
- **The MCP configuration is committed** to the project (`.mcp.json`), so
  every agent session can connect.
- **A development image** (`examples/docker/Dockerfile`, Debian 13 with Qt
  6.8.2) builds Sonde and runs its tests, and `tests/docker_test.py`
  checks the whole workflow.

## Alternatives considered

- **HTTP with a published port:** documented as the alternative, with
  `-p 127.0.0.1:...` and a token. Some agents can't use it.
- **A socket on a bind mount**, with the bridge on the host: on Docker
  Desktop for macOS the application can't even create the socket
  (`QLocalServer::listen: Unknown error 22`, `EINVAL`). It may work on native
  Linux, but that is untested.

## Implementation notes

All of these were found by running the workflow for real (in "Add container workflow: guide, dev image, docker bridge and Docker test", 2026-11-29):
- **Containers without fonts** rendered every piece of text as empty boxes,
  and nothing was logged. The image installs fonts, and the guide warns
  about it.
- **The bind-mounted socket failure** above made `docker exec` the main
  route.
- **The bridge retried permission errors silently,** waiting forever when the
  container's user differed from the bridge's. It now reports them and exits.
- **When the container stops,** the bridge exits with status 0 or 137
  (killed), depending on a race with Docker. The test accepts either.
- **`sonde` crashed on an HTTP 401.** It now says the token is missing
  or wrong.
- **Later** ([0010](0010-agent-loop.md)): `sonde-bridge --reconnect` survives
  restarts of the *application*, but not of the container, because the
  bridge runs inside it.

## References

- `tools/sonde bridge --docker`, `examples/docker/Dockerfile`, `tests/docker_test.py`
- [containers.md](../guide/containers.md)
