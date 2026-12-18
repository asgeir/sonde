# 0038: A bridge started before the application

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-03 |
| **Updated** | 2026-12-03 |
| **Implemented in** | "Implement design 0038: a bridge started before the application" (2026-12-03) |
| **Updates** | [0010](0010-agent-loop.md) (the bridge's `--reconnect`) |
| **Updated by** | [0096](0096-guidance-that-reaches-the-agent.md) (the instructions while it waits), [0121](0121-requests-before-the-application.md) (requests sent before the application is there), [0129](0129-an-application-stopped-in-a-debugger.md) (a silent holder answered as an absent application) |
| **Related** | [0006](0006-containers.md) (bridging into containers), [0030](0030-sonde-command-in-cpp.md) (`sonde bridge`) |

## Summary

An MCP client often starts before the application it is meant to reach:
the agent's session starts, and the agent builds and starts the
application later. Today the bridge holds the client's `initialize` until
the application is there. The client gives up at its own connection
timeout and marks the server failed, and doesn't try again on its own.
This design makes a waiting bridge answer `initialize` itself, with no
tools, and add the application's tools, with `tools/list_changed`, when the
application appears. It uses what `--reconnect` already does after a
restart.

## Motivation

In the [Wireshark field test](../field-tests/wireshark.md) (finding 9), two
of the four sessions that planted bugs started before their Wireshark was
running. Claude Code gave up on the server and those agents used `sonde`
over HTTP instead. In an agent loop this is the usual order: the agent
comes first, then builds and runs the application.

What Claude Code does, from its MCP documentation (read 2026-12-03):
- A stdio server that fails its **first** connection is marked failed. It
  isn't retried automatically: a person picks Reconnect in `/mcp`, and an
  agent can't.
- It **does** act on `notifications/tools/list_changed` in an interactive
  session, fetching the new list without reconnecting; in `-p` mode and the
  Agent SDK it refreshes the tool list.
- The startup timeout can be raised with `MCP_TIMEOUT`, but no timeout
  helps when the agent itself is what starts the application.

**Goals:** a client started before the application gets the application's
tools once it is up, with no person reconnecting anything; nothing changes
when the application is already running.

**Non-goals:**
- Clients that ignore `list_changed`. They keep today's choice: start the
  application first, or use `sonde` over HTTP.
- A container that isn't running yet (see decision 5).

## Design

### 1. A waiting bridge answers `initialize` itself

When the bridge waits for the application (`--wait`, `--reconnect`, and
so `sonde bridge`, which uses `--reconnect`) and the application hasn't
answered within a **grace period** (decision 2), the bridge answers the
client's `initialize` with:

- the client's protocol version if Sonde supports it, else Sonde's newest;
- the capabilities a Sonde server always has (`tools` and `resources`
  with `listChanged`, resource `subscribe`, `logging`);
- `serverInfo` `{"name": "sonde-bridge", "version": <Sonde's>}`;
- instructions for while it waits (decision 4).

Until the application connects, the bridge answers the client itself:
- `ping`: an empty result;
- `tools/list`, `resources/list`, `resources/templates/list`: empty lists;
- `logging/setLevel` and `resources/subscribe`: an empty result, and kept
  for the replay;
- `tools/call` and anything else: a JSON-RPC error, "The application isn't
  running yet; start it, and its tools appear in this server's list."

### 2. When the application connects

This is the reconnection path of `--reconnect` (design 0010), unchanged:
the bridge replays the client's handshake (`initialize`,
`notifications/initialized`, the log level, the subscriptions) with ids of
its own, swallows the answers, and sends `tools/list_changed` and
`resources/list_changed`. The client fetches the list and gets the
application's tools.

If the application answers the replayed `initialize` with a different
protocol version from the one the bridge chose, the bridge says so on
stderr and carries on: every Sonde 1.x server speaks every version the
bridge would choose.

### 3. What doesn't change

- An application that is already running, or appears within the grace
  period, gets the client's own `initialize`, as now.
- `sonde-bridge` without `--wait` or `--reconnect` still fails at once when
  nothing is listening.
- The protocol between the bridge and the application doesn't change, so a
  new bridge works with an older Sonde application and the other way round.

## Decisions as proposed

1. **Answer early, or document the order?** Recommendation: answer early,
   as above. The alternative is a note in the guides ("start the
   application before the agent's session, or raise `MCP_TIMEOUT`"). It
   costs nothing, but in an agent loop the agent starts first by design.
2. **The grace period.** Recommendation: **2 seconds**, and an option,
   `--answer-after SECONDS`, for tests and slow machines. Within it, a
   starting application gets the client's own `initialize`, with its real
   instructions. It must be well under the client's timeout; Claude Code's
   connection timeout isn't documented, but its MCP documentation mentions
   a 5-second connect timeout for one kind of server, so 2 s leaves room.
3. **Which bridges, and an option to turn it off?** Recommendation: every
   bridge that waits (`--wait`, `--reconnect`, `sonde bridge`), with no off
   switch. Holding `initialize` only ever produced a timeout, so nothing
   relies on it. 1.x adds and never removes: an option can still be added
   later if someone needs the old behaviour.
4. **The instructions while it waits.** The client reads a server's
   instructions only at `initialize`, so an early answer loses the
   application's own (the description of Sonde's tools and specs).
   Recommendation: short instructions that say the application isn't
   running yet, that its tools appear in this server when it is, and that
   `sonde describe` prints its full instructions then. The tool
   descriptions carry most of what an agent needs. The alternative, a
   fixed copy of Sonde's standard instructions in the bridge, would be
   wrong for applications that add their own, and goes stale.
5. **`sonde bridge --docker` before the container runs.** It waits for the
   container, then hands stdin to `docker exec ... sonde-bridge --wait`. The
   bridge inside the container answers early once it runs, which covers the
   field test's case (the container ran; the application didn't). Before
   the container runs, nothing answers. Recommendation: leave that case for
   now, and say in containers.md to start the container first. Covering it
   would mean `sonde bridge` relaying to `docker exec` as a child process,
   answering early itself and replaying the handshake into the container:
   a second transport for the bridge, for a rarer case.

## Implementation notes

All in "Implement design 0038: a bridge started before the application"
(2026-12-03).

- **The timer starts when the client's `initialize` arrives,** not when the
  bridge starts, and only in a bridge that retries (`--wait`,
  `--wait-timeout` above 0, `--reconnect`). When it fires and the
  application still isn't connected, the bridge answers what it was sent,
  and from then on answers every line itself until the application
  connects. That connection takes the reconnection path: `onConnected()`
  treats "answered early" as "was connected before".
- **`--answer-after` takes 0 to 3,600 seconds,** as `--hold` does, and is on
  `sonde bridge` too, passed on to the bridge (`sonde bridge` has to say it
  in its usage line, so the smoke test's copy of that line changed).
- **The version in `serverInfo`** is Sonde's, compiled into the bridge
  library, which has no other way to know it.
- **The protocol versions** the bridge may answer with are a list in the
  bridge (it doesn't link Sonde::Core). A unit test,
  `Bridge.ServersSpeakEveryProtocolVersionTheBridgeAnswersWith`, checks
  that a server answers each of them with the same version.
- **Stdin closing after an early answer** ends the bridge with status 0: it
  has answered everything it was sent.

## Decisions

Settled one at a time, in the order above, on 2026-12-03.

1. **Answer early:** accepted. A waiting bridge answers `initialize` itself
   instead of only documenting the order (2026-12-03).
2. **The grace period:** 2 seconds, with `--answer-after SECONDS` to change
   it (0 answers at once) (2026-12-03).
3. **Which bridges:** every bridge that waits (`--wait`, `--wait-timeout`,
   `--reconnect`, `sonde bridge`, and the one `--docker` runs in the
   container), with no off switch (2026-12-03).
4. **The instructions while it waits:** short ones of the bridge's own,
   saying the application isn't running, that its tools appear once it is,
   and that `sonde describe` then prints its full instructions (2026-12-03).
5. **A container that isn't running yet:** left for now. containers.md says
   to start the container before the agent's session; relaying to
   `docker exec` as a child process can be a later design if someone needs
   it (2026-12-03).

## Alternatives considered

- **A placeholder tool,** such as `app_wait`, listed while the bridge waits.
  It would let an agent wait for the application through MCP. Rejected: the
  tool list changes anyway, `sonde start` already waits until the
  application listens, and a tool that exists only sometimes confuses the
  catalogue checks and the documentation.
- **Reconnecting from the client.** Not something a server can ask for, and
  Claude Code doesn't do it for a failed first connection.
- **Holding `initialize` longer than the client's timeout.** That is the
  bug.

## References

- `tools/bridge/bridge.cpp` (the `Bridge` class, `Handshake`)
- `tools/cli/bridgecommand.cpp` (`sonde bridge`, `--docker`)
- [agent-loop.md](../guide/agent-loop.md), [containers.md](../guide/containers.md)
- `tests/smoke/` (the reconnection tests)
