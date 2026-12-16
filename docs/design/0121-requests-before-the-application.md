# 0121: Requests sent before the application is there

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Hold requests sent before the application is there (0121)" (2026-12-16) |
| **Created** | 2026-12-16 |
| **Updated** | 2026-12-16 |
| **Updates** | [0038](0038-bridge-before-the-application.md) (what a waiting bridge does with a request it can't answer) |
| **Related** | [0010](0010-agent-loop.md) (`--reconnect` and `--hold`), [0105](0105-a-name-another-copy-holds.md) (why a bridge waits), [0073](0073-mcp-without-a-handshake.md) (MCP without a handshake) |

## Summary

A bridge that waits for the application (`--wait`, `--wait-timeout`, `--reconnect`)
answers the client's `initialize` itself after 2 s (`--answer-after`, design 0038), and
from then on refuses every tool call at once with "The application isn't running yet".
A script that sends `initialize` and its tool calls together, as the package test did,
has its calls refused if the application takes more than 2 s to start, whatever
`--wait-timeout` it gave. This design makes such a bridge hold those requests, as it
already does after a restart, and pass them on when the application comes; and makes its
waiting line say "nothing listens there yet" in place of Qt's "Invalid name".

## Motivation

The package test on Windows CI failed now and then: the installed consumer took more
than 2 s to start listening, the bridge answered `initialize` itself, and refused
`app_info` and `ui_template_list`. The test, which gave `--wait-timeout 20`, read that as
"no answer". #118 fixed the test by passing `--answer-after 20`, and the rough edge
("`sonde-bridge --wait --wait-timeout 20` refuses a tool call after 2 s") says a user's
script would hit the same thing.

`--wait-timeout 20` reads as "wait up to 20 s for the application". It does, for the
connection; but a request that arrives meanwhile gets 2 s. The two numbers mean
different things, and only one of them is in the usage line most people read.

The 2 s is right for what 0038 made it for: an MCP client gives up on a server whose
`initialize` isn't answered by its connection timeout, and marks it failed for good. So
`initialize` must stay quick. A tool call is different: the client sends it only after
`initialize` was answered, and waits for it under its own per-request timeout, which is
longer.

Waiting also prints "sonde-bridge: waiting for 'NAME' (QLocalSocket::connectToServer:
Invalid name)". "Invalid name" is Qt's text for a name nothing listens on yet, on macOS
and Linux as on Windows, and reads as if the name were wrong.

## Prior art

### The MCP specification

- **Timeouts** ([2025-11-25, lifecycle](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle#timeouts)):
  a sender "SHOULD establish timeouts for all sent requests", and on expiry "SHOULD issue
  a cancellation notification for that request and stop waiting". *Used:* a held request
  is bounded by the client's own timeout as well as the bridge's, and the bridge's limit
  stays well under a typical one.
- **Cancellation** ([2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/cancellation)):
  a receiver should stop processing a cancelled request and not answer it; it may ignore
  a cancellation it can't act on, and both sides must handle the race. *Used:* a
  `notifications/cancelled` for a held request is held after it and passed on in order,
  as after a restart; the application ignores or honours it as it does now.
- **The stdio transport** ([2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports)):
  nothing on intermediaries or a server that isn't there yet; the client "SHOULD NOT
  send requests other than pings before the server has responded to the initialize
  request" (lifecycle). *Not applicable,* beyond confirming that tool calls come after
  `initialize`'s answer.
- **2026-07-28** has no handshake ([lifecycle](https://modelcontextprotocol.io/specification/2026-07-28/basic/lifecycle)).
  A waiting bridge answers its requests with -31002 so a client that speaks both eras
  falls back (0073). *Unchanged here.*

### Other prior art

- **The bridge's own hold after a restart** (0010, `--hold`, 15 s): requests that arrive
  while the application is away are held, passed on when it is back, and answered with
  an error when the hold runs out. *Used:* the same path, for the first start.
- **Qt's `QLocalSocket`** errors: `ServerNotFoundError`'s `errorString()` is
  "QLocalSocket::connectToServer: Invalid name". *Considered* for D3.

## Decisions

### D1. What a waiting bridge does with a request it can't answer itself

After answering `initialize` early, the bridge answers `ping`, the lists, `logging/setLevel`
and subscriptions itself (0038). This is about the rest: `tools/call`, `resources/read`
and the like.

- **A (recommended): hold it, as after a restart,** pass it on when the application
  connects (after the replayed handshake), and answer it with "The application isn't
  running yet" when the hold runs out or the wait gives up. `initialize` keeps its 2 s,
  so 0038's fix for MCP clients stands; a script's calls are answered once the
  application is up. An agent rarely meets this, since it calls only tools it was
  listed, but one that calls `app_info` as the application starts gets an answer instead
  of a refusal.
- B: when `--wait-timeout` is given, make it the default `--answer-after` (the rough
  edge's first idea). Fixes the script, but an MCP client configured with
  `--wait-timeout 30` would have its `initialize` held past its connection timeout,
  which is the bug 0038 fixed.
- C: keep refusing, and say in the usage line that a script passes `--answer-after`.

*Decided (2026-12-16):* A, as recommended.

### D2. How long such a request is held

- **A (recommended): `--hold` (15 s by default), and when `--wait-timeout` is given
  without `--hold`, until the wait gives up.** A client that named how long to wait has
  said it can wait that long; one that didn't gets the hold a restart gets.
- B: `--hold` always: one number for both cases, but `--wait-timeout 20` still refuses
  at 15 s.
- C: until the wait gives up, always: with `--wait`, which never gives up, a request
  waits for the client's own timeout.

*Decided (2026-12-16):* A, as recommended.

### D3. What the waiting line says when nothing listens yet

- **A (recommended): Sonde's words for "not found":** "sonde-bridge: waiting for 'NAME'
  (nothing listens there yet)". Other errors (refused, timed out, access denied) keep
  Qt's text, which is clear for them.
- B: keep Qt's text and add Sonde's: "(QLocalSocket::connectToServer: Invalid name:
  nothing listens there yet)". Keeps what a search engine knows, at the cost of a
  confusing word.
- C: leave it.

*Decided (2026-12-16):* A, as recommended.

## Design

**Holding.** In `Bridge::onLine()`, a line that arrives after the early answer goes to
`answerLocally()` as now; there, a request the bridge would refuse (`tools/call` and
anything else not answered locally) is appended to `m_held` with a deadline instead,
and the rest is answered as before. `onConnected()` already passes `m_held` on after
the replay, for a restart; it does so for the first start too. `expireHeld()` answers a
request whose deadline passed with `notRunningYet()` (not `heldTooLong()`, which says
"restarting"), and when the wait gives up (`--wait-timeout`), every held request is
answered so at once.

**The hold's length.** `RetryPolicy` learns whether `--hold` was given. A request held
before the first connection gets `--hold`'s seconds if it was given, else the time the
wait has left if `--wait-timeout` was given, else 15 s. After a restart nothing changes.

**The waiting line.** `LocalUpstream` sets the failure's message to "nothing listens
there yet" for `ServerNotFoundError`. The text an agent gets in an error doesn't change:
it already says the application isn't running.

**What doesn't change:** `initialize` and its 2 s; the requests the bridge answers
itself; 2026-07-28 requests, answered with -31002 while waiting; `--hold` after a
restart; a bridge that doesn't wait.

**Compatibility.** No option is added or removed. `--hold`'s description changes from
"With --reconnect" to "While waiting". A client that relied on an immediate refusal now
waits up to 15 s for it; the refusal's text is the same.

**Documentation.** `sonde-bridge --help` and `sonde bridge`'s usage; using.md's
paragraph on `--reconnect` ("Requests sent meanwhile wait up to 15 seconds"), which
then holds for the first start too; architecture.md's bridge notes; the rough edge
moved to Fixed; the package test and the smoke test keep `--answer-after 20`, which is
still right for them (they want the application's `initialize` answer).

**Tests.** In `tests/cli/test_cli.cpp`, beside 0038's tests of the early answer:
- a bridge with `--wait-timeout 20` gets `initialize` and `tools/call`, the server starts
  3 s later: `initialize` is answered by the bridge at 2 s, the call by the application;
- the same with `--hold 1`: the call is refused after 1 s with "isn't running yet";
- `--wait-timeout 2` with no server: the call is refused when the wait gives up;
- the waiting line says "nothing listens there yet".

## Implementation notes

"Hold requests sent before the application is there (0121)" (2026-12-16):

- **Where:** `answerLocally()` holds what `holdsUntilConnected()` says a server with no
  tools would refuse, with a `beforeFirst` flag on the held line, so `expireHeld()`
  answers it with "isn't running yet" rather than the restart's "may be restarting".
  `onConnected()` already passed held lines on after the replay, since the first
  connection after an early answer takes the reconnection path.
- **Not held when the bridge knows why the application can't come:** when another copy
  holds the name and doesn't answer (0105), the bridge answered a call at once with who
  holds it, and still does. The smoke test's stale-holder section caught it, its relay's
  call held for 15 s.
- **A tool call sent with `initialize`** is marked as one the instructions go with
  (0096) when it is held, so the first plain result still carries them.
- **When `--wait-timeout` gives up,** the bridge answers what is outstanding and exits,
  as before, so a held call gets "cannot connect to NAME: nothing listens there yet"
  rather than "isn't running yet".
- **`--hold` given** is now part of `RetryPolicy` (`holdGiven`), set by `sonde-bridge` and
  by `sonde bridge`, which passes it on.
- **Tests** are in the smoke test, where 0038's are, not `test_cli.cpp`: "sonde-bridge,
  requests before the application" (the package test's case, `--hold 1`, and
  `--wait-timeout 2` with no application) and 0038's own section, whose tool call sent
  while waiting is now answered by the application. With the hold switched off by hand,
  the first and the third fail.
- **The package test and the smoke test's "application exits"** keep `--answer-after 20`:
  they want the application's own `initialize` answer.

"Let the wait, not a second timer, answer a call held for --wait-timeout (0121)"
(2026-12-16):

- **The give-up raced the hold.** With `--wait-timeout` and no `--hold`, a held call's
  deadline was the moment the wait gives up, so two paths were due at once: `expireHeld()`,
  on its 250 ms timer, with "isn't running yet", and `onFailed()`, on the next failed
  attempt, with "cannot connect to NAME: nothing listens there yet". The smoke test's
  `--wait-timeout 2` step failed on macOS and Windows CI in one run; locally, 16 of 40
  runs gave the wrong message. Such a hold now has no deadline of its own, so only the
  wait's give-up answers it: 80 of 80 runs gave the right message.

## Alternatives considered

D1's B and C, D2's B and C, D3's B and C, above.

## References

- `tools/bridge/bridge.cpp`: `onLine()`, `answerEarly()`, `answerLocally()`,
  `expireHeld()`, `notRunningYet()`, `commandLineOptions()`.
- `tools/bridge/upstream.h`: `LocalUpstream`'s `errorOccurred` handler.
- 0038 (answering `initialize` early), 0010 (`--hold`).
- [docs/rough-edges.md](../rough-edges.md): "`sonde-bridge --wait --wait-timeout 20`
  refuses a tool call after 2 s" (2026-12-16).
- asgeir/sonde#118: the tests' fix.
