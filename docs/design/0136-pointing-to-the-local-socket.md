# 0136: Pointing to the local socket

| | |
|---|---|
| **Status** | Accepted |
| **Created** | 2026-12-20 |
| **Updated** | 2026-12-20 |
| **Related** | [0018](0018-endpoints-per-checkout.md) (endpoints per checkout), [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) (the CLI over a socket, `sonde --docker`), [0105](0105-a-name-another-copy-holds.md) (a name another copy holds), [0109](0109-a-project-with-only-a-socket.md) (a project with only a socket) |

## Summary

`sonde` run where the application listens only on a local socket, with no `SONDE_LOCAL`
and no `.sonde/config.json`, says "nothing is listening at http://127.0.0.1:8765/mcp",
or asks for a configuration, and never mentions the socket. This design has it name the
local sockets it finds, with the process that holds each, and the `--local` that reaches
it.

## Motivation

In the second KDE field test (2026-12-19), Kate and Dolphin ran in a container with
Sonde injected and listening on the local socket `kde-mcp`. The MCP tools reached it
through `sonde bridge --docker`. Two runs also ran `sonde` inside the container:

- `sonde app_info` said "nothing is listening at 127.0.0.1:8765";
- `sonde status` and `sonde endpoint` said "no .sonde/config.json here or in a parent
  directory (see sonde --help)".

Both runs found `--local /tmp/kde-mcp` in the end, by listing `/tmp`. Reproduced on
master (2026-12-20) in the `sonde-dev` image, with acme-orders listening on
`acme-orders-mcp` and `SONDE_LOCAL` unset in the calling shell:

```text
$ sonde app_info
sonde: nothing is listening at http://127.0.0.1:8765/mcp
$ sonde status
sonde: no .sonde/config.json here or in a parent directory (see sonde --help)
$ sonde --local acme-orders-mcp app_info
{ "activateInsideQt": "on", ...
```

The application was started with `SONDE_LOCAL`, but a second shell, such as
`docker exec`, doesn't inherit it. The default URL is the last of four places `sonde`
looks (`--url`, `SONDE_URL`, `SONDE_LOCAL`, the checkout's endpoint), and the message
names only that last one.

## Prior art

### The MCP specification

Checked on 2026-12-20 against the
[2026-07-28 specification](https://modelcontextprotocol.io/specification/2026-07-28) and
`docs/research/mcp-seps-2026-12.md`:

- **[SEP-2127](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2127)
  Server Cards:** a `.well-known` document describing an HTTP server, read at an address
  already known. *Not suitable:* the problem is finding the address, and a local socket
  has no `.well-known`.
- **`server/discover`**
  ([SEP-2575](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2575)):
  what a server offers, asked once connected. *Not relevant* for the same reason.

### Other prior art

- **Sonde's own `LocalName`** (`src/core/localname_p.h`, design 0105): `listenerOf()`
  learns the process at the other end of a connected local socket from the kernel
  (`SO_PEERCRED` on Linux, `LOCAL_PEERPID` on macOS), without a byte sent, and
  `describe()` names it ("pid 1127 (/build/bin/dolphin)"). *Used.*
- **`sonde bridge --docker auto`** finds the containers that have a socket of a known
  name. *Not suitable:* it needs the name.
- **`ssh-add` and `SSH_AUTH_SOCK`:** without the variable, `ssh-add` says "Could not
  open a connection to your authentication agent" and doesn't look for agents' sockets.
  What Sonde does now; the field test says it isn't enough.

## Decisions

### D1. What `sonde` does when the default refuses

- **A (recommended): say where it looked, and name the local sockets it found,** with
  the `--local` for each:

  ```text
  sonde: nothing is listening at http://127.0.0.1:8765/mcp, the default when there's no
  --url, SONDE_URL, SONDE_LOCAL or .sonde/config.json. A local socket here may be the
  application's:
    acme-orders-mcp   pid 7 (/home/app/build/examples/acme-orders/acme-orders)
  Use --local acme-orders-mcp, or set SONDE_LOCAL=acme-orders-mcp.
  ```

  Nothing changes for a caller that names its server; only the failure says more.
- B: as A, and with exactly one socket found, use it, saying so on stderr. One step
  less, but a call can reach an application the caller didn't name: 0047's `auto`
  refuses to choose between several for the same reason, and a socket from a stale
  process would be chosen silently.
- C: say where it looked, and name no sockets. Cheaper, but leaves the agent to list
  `/tmp`, which is what took the field test's runs a while.

*Decided (2026-12-20):* A, as recommended.

### D2. Which sockets are named

- **A (recommended): every local socket in the temporary directory, as the user's,
  that a live process holds,** named with that process. `sonde` connects to each and
  closes, sending nothing, and learns the holder from the kernel. A socket nothing holds
  (a copy that crashed) is left out. At most five, then "and N more".
- B: only those that answer `app_info`. Exact, but sends an MCP request to every socket
  of the user's in the directory, whatever program holds it.
- C: only those whose holder maps a Sonde library (`/proc/<pid>/maps`). Sends nothing,
  but misses an application that links `Sonde::Core` statically, which is the usual way.

*Decided (2026-12-20):* A, as recommended.

### D3. Where the hint appears

- **A (recommended): both failures:** the tool-calling commands' "nothing is listening"
  for the default URL, and the project commands' "no .sonde/config.json" (`status` and
  `endpoint` among them), which add "To call an application's tools without a
  project, use --local NAME:" and the list.
- B: the tool-calling commands only. The project commands are right to need a
  configuration, but the field test's runs reached them looking for the same thing.

*Decided (2026-12-20):* A, as recommended.

## Design

Assuming the recommendations:

1. **`LocalName::listeners()`** (header-only, beside `listenerOf()`): the socket files
   in `QDir::tempPath()` this user owns, each with the process that holds it, connected
   to and closed without a byte; those nothing holds are left out. Linux and macOS; on
   Windows, where a pipe has no directory, nothing.
2. **`client.cpp`:** when the default URL refuses (no `--url`, `SONDE_URL`,
   `SONDE_LOCAL` or endpoint record), the message names where it looked, then the
   sockets and the `--local` for the first. With `--wait`, the same once the wait ends.
3. **`project.cpp`:** "no .sonde/config.json here or in a parent directory" gains the
   same list when there is one.
4. **The guide:** `reference.md`, where `--local` is explained, says what the message
   lists, and the changelog says it.
5. **Tests** in `tests/cli/`: a test server on a local socket, `sonde app_info` with no
   configuration in an empty directory, and the message names the socket and its
   process; a socket nothing holds isn't named.

## Alternatives considered

- **Sonde's server writes a marker beside its socket,** so `sonde` lists only Sonde's.
  Exact without sending anything, but a change to the server, and a file that a crash
  leaves behind; the holder check already leaves dead sockets out.
- **A `sonde sockets` command.** The hint is needed where the failure is; a command
  could come later if the list is useful on its own.

## Open questions

- Whether a desktop's temporary directory holds enough other programs' sockets to make
  the list noise. In the containers of the field tests there was one.

## References

- [docs/rough-edges.md](../rough-edges.md), "the `sonde` command inside a container
  gives no hint about `--local`"
