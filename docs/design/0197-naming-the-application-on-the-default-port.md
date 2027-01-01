# 0197: Naming the application on the default port

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Name the application on the default port (0197)" (2027-01-01) |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Related** | [0018](0018-endpoints-per-checkout.md) (endpoints per checkout), [0109](0109-a-project-with-only-a-socket.md) (`sonde` checks the copy it calls), [0132](0132-whose-copy-the-agent-drives.md) (whose copy the agent drives), [0136](0136-pointing-to-the-local-socket.md) (where `sonde` looked), [rough edges](../rough-edges.md#open) (2027-01-01) |

## Summary

With no `--url`, `SONDE_URL`, `SONDE_LOCAL` or `.sonde/config.json`, `sonde` calls
`http://127.0.0.1:8765/mcp` and drives whatever application answers there, without saying
which one it is. On a machine where several agents each run an application, that is often
someone else's. This document proposes that `sonde` name the application it reached on the
default port, on standard error, once each time it starts a session there: its executable
and process id, as `app_info` gives them.

## Motivation

Checking a fix for the 1.33.0 release from a worktree without a configuration,
`build/sonde input_click '{"object": "volumeSlider", "hold": true}'` said "nothing is
listening at http://127.0.0.1:8765/mcp". A moment later another session started its own
widgets demo on the default port, and the next command, `build/sonde input_move ...`,
moved the pointer in that session's application. Nothing in the reply said whose
application it was. The move was harmless; a click or `object_set` would not have been.

A configured checkout is already safe: `sonde start` records the executable it started
(design 0018), and `sonde` compares it with `app_info`'s `executable` when it starts a
session, refusing another copy (0109's `checkExecutable()`). The default port has no record
to compare with, so it checks nothing.

The default can't simply go. The guides start an application with `SONDE_HTTP=8765
./myapp` and then call `sonde` with nothing configured ([using.md](../guide/using.md)), and
1.x stays source compatible; a refusal there would break that first step.

## Prior art

### The MCP specification

Checked on 2027-01-01, revision 2026-07-28 and the current SEPs:

- **`serverInfo`** (`name`, `title`, `version`), in `initialize`'s result and, since
  [SEP-2575](https://github.com/modelcontextprotocol/modelcontextprotocol/blob/main/seps/2575-stateless-mcp.md),
  in `server/discover`'s `_meta` as `io.modelcontextprotocol/serverInfo`
  ([Discovery](https://modelcontextprotocol.io/specification/draft/server/discover)):
  what the server is, not which process. Every Sonde server says "sonde". Not suitable.
- **Server cards**
  ([SEP-1649](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1649)),
  a static description at `/.well-known/mcp/server-card.json`: the same identity, for
  finding a server before connecting. Not suitable: it names the implementation, and a
  local port answers for whichever process holds it.
- **Roots** and **`instructions`**, as [0132](0132-whose-copy-the-agent-drives.md)
  found: roots are deprecated, and the instructions reach an MCP client's model, not
  `sonde`'s output.

Verdict: nothing in MCP names the process behind an endpoint; `app_info` does, and `sonde`
already calls it for a configured checkout.

### Elsewhere

- **`kubectl`** prints nothing about its context by default, and the common fix is the
  shell prompt showing it (`kube-ps1`); commands that change things in the wrong cluster
  are its best-known accident. The lesson taken: say it where the command is run.
- **`docker` with `DOCKER_HOST`** and **`psql` with no host** both connect to a default
  quietly; `psql` at least prints the server's version on connecting interactively.

## Decisions

### D1. What `sonde` does on the default port

- **A (recommended): names what answered.** When `sonde` starts a session on the default
  URL, it calls `app_info`, as it does for a configured checkout, and writes one line to
  standard error:

  ```text
  sonde: nothing configured here, so the default http://127.0.0.1:8765/mcp: /path/to/sonde-widgets-demo (pid 4242)
  ```

  It keeps the default, and the guides' first step, as they are; the agent sees whose
  application it is in the output of the command that reached it. Standard output is
  unchanged, so `--json` and scripts reading it are too.
- B: refuses the default port unless `--url` names it. Safest, but it breaks
  `SONDE_HTTP=8765 ./myapp` followed by `sonde app_info`, the guides' first step, in a
  minor release.
- C: warns only when the executable isn't under the current checkout's folder. Sharper,
  but CMake build trees outside the source folder are common, so it would warn at
  applications that are the user's own, and it says nothing when it does match, which
  is when a mismatch of a similar path is easiest to miss (0132).

*Decided (2027-01-01):* A, as recommended.

### D2. How often it says so

- **A (recommended): once per session,** when `sonde` starts one. `sonde` keeps one session
  per URL between commands; a different application on the port refuses that session's id,
  so `sonde` starts another and names the new application. It costs one `app_info` call
  when a session starts, and one line.
- B: on every command. The agent can't miss it, but it costs an `app_info` call and a line
  each time, for an answer that changes only when the application does.

*Decided (2027-01-01):* A, as recommended.

### D3. Which endpoints it applies to

- **A (recommended): the default URL only.** A `--url`, `SONDE_URL` or `SONDE_LOCAL` names
  its server on purpose, and a configured checkout already compares the executable and
  refuses another.
- B: every endpoint not from this checkout's configuration. `SONDE_URL` left set in a shell
  from earlier work has the same trap, but naming the application on each of those
  sessions would be noise for the containers and remote hosts it is mostly set for.

*Decided (2027-01-01):* A, as recommended.

## Design

When `clientFrom()` falls back to `kDefaultUrl` (`tools/cli/client.cpp`), the client
remembers it (`m_defaultUrl`, already kept for `whereItLooked()`). `newSession()` then calls
`app_info` after `initialize`, as it does when it has an executable to expect, and writes
the line to standard error with the `executable` and `pid` from the structured result. A
server without `app_info` (a release build's narrow tools) gets the line without them:
"an application without app_info". `checkExecutable()` and the new note share the call.

The rough edge's entry moves to "Fixed" with the implementing commit. The note is described
in [using.md](../guide/using.md), where the default is, and the skill's line on checking
the copy ([0132](0132-whose-copy-the-agent-drives.md)) says that `sonde` names it on the
default port.

## Implementation notes

In "Name the application on the default port (0197)" (2027-01-01):

- **The note is described in [agent-loop.md](../guide/agent-loop.md#3-choose-how-the-agent-connects),**
  beside what `sonde` says when it finds no server there, rather than in using.md, whose
  example sets `SONDE_URL` and so never sees it.
- **The skill's line is as it was.** Its wording was measured in
  [0132](0132-whose-copy-the-agent-drives.md); the note puts the executable in front of the
  agent without a call, and the line's comparison applies to it as it does to `app_info`'s.
- **The test stands a port of its own in for the default,** which another copy on the
  machine may hold, as 0136's test does: a client made as the default's is, at an HTTP
  server in the test.

## Alternatives considered

D1's B and C, D2's B and D3's B, each with why not in its decision.

## References

- `Client::newSession()`, `Client::checkExecutable()` and `clientFrom()` in
  `tools/cli/client.cpp`.
- [rough-edges.md](../rough-edges.md#open), 2027-01-01: "with no configuration, `sonde`
  drives whatever listens on port 8765".
