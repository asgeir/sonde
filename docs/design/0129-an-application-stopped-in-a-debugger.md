# 0129: An application stopped in a debugger

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-18 |
| **Updated** | 2026-12-18 |
| **Implemented in** | "Answer for an application stopped in a debugger (0129)" (2026-12-18) |
| **Updates** | [0105](0105-a-name-another-copy-holds.md) (what a waiting bridge answers while the holder is silent), [0038](0038-bridge-before-the-application.md) (when the bridge answers the client itself) |
| **Related** | [0010](0010-agent-loop.md) (`bridge --reconnect`), [0121](0121-requests-before-the-application.md) (requests sent before the application is there), [0073](0073-mcp-without-a-handshake.md) (the 2026-07-28 era) |

## Summary

When an agent's session starts while the application is stopped in a debugger, the
bridge answers the client's `initialize` with an error after 5 s. The client marks the
server as failed and doesn't use it again in that session, even once the user continues
the application. This design has a bridge that waits (`--wait`, `--reconnect`) answer
`initialize` itself in that case, as it already does when the application isn't running,
with no tools and a message that says who holds the socket and why it may be silent. When
the application answers again, the bridge replays the handshake and tells the client its
tools have changed, so the session gets them without a restart.

## Motivation

Sonde is a debugging tool, so an application sitting at a breakpoint when an agent's
session starts is an ordinary case, not an edge case. 1.17.0 listed it as a known issue:
"`sonde-bridge` answers `initialize` with an error when the application's socket accepts
but the application doesn't answer, as when it is stopped in a debugger."

Reproduced on master (2026-12-18), macOS, Qt 6.12: the widgets demo stopped with
`SIGSTOP`, then `sonde-bridge --reconnect` and an `initialize`.

- After 5 s, `initialize` was answered with error -32000: "Something holds the socket …
  but hasn't answered in 5 s: pid 4455 (…/sonde-widgets-demo). It may be stopped in a
  debugger, paused, hung or busy."
- After `SIGCONT`, the bridge said "the application answers again" on stderr, but the
  client had already been refused. Claude Code shows a server whose `initialize` failed
  as failed and doesn't try it again by itself; the user has to reconnect it by hand.
  Other clients I haven't checked.
- A `tools/list` sent just after `SIGCONT`, before the bridge saw the application's
  answer, was also answered with the old error.

The message is right; the trouble is that it's the answer to `initialize`. The same bridge
handles an application that isn't running at all much better ([0038](0038-bridge-before-the-application.md)):
it answers `initialize` itself, with no tools, and adds the tools when the application
comes. A stopped application is, for the client, the same situation: tools that will be
there, but aren't yet.

The error came from [0105](0105-a-name-another-copy-holds.md), whose case was a *stale*
copy holding the socket name while a newer copy couldn't listen. Its implementation notes
chose to answer `initialize` with the error, so that the client hears why at once. That
stays right for a bridge that doesn't wait; for one that waits, it loses the session.

## Prior art

### The MCP specification

Checked against revisions 2025-11-25 and 2026-07-28 on 2026-12-18:

- **Lifecycle** ([2025-11-25/basic/lifecycle](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle)):
  says senders "SHOULD establish timeouts for all sent requests", and lists the error
  cases to handle (version mismatch, capabilities, timeouts). Nothing about a server that
  is temporarily unavailable or not ready, or about retrying `initialize`. *Not
  suitable:* there's no form for "not ready yet" to use.
- **Tools that change** ([2025-11-25/server/tools](https://modelcontextprotocol.io/specification/2025-11-25/server/tools)):
  a server that declares `tools.listChanged` "SHOULD send a notification" when its list
  changes, and the client fetches it again. *Used,* as 0038 uses it.
- **2026-07-28** ([changelog](https://modelcontextprotocol.io/specification/2026-07-28/changelog)):
  removes the handshake, adds `server/discover`, removes `ping`, and reserves -32020 to
  -32099 with no code for an unavailable server. Nothing about health or retry hints.
  *Not suitable;* the 2026-07-28 side follows what the bridge does for an absent
  application (D1).
- [0105](0105-a-name-another-copy-holds.md)'s survey of SEPs for health, status and
  proxies (2026-12-13) found nothing; this design doesn't repeat it.

### Other prior art

- **[0038](0038-bridge-before-the-application.md)'s answer before the application:** the
  bridge answers as a server with no tools, with instructions saying why, then replays the
  handshake. *Used* whole: this design only adds a reason to take that path.
- **Language servers and debug adapters:** an LSP server that is busy answers late; one
  that isn't running is restarted by the editor. Neither has a stopped-but-present state
  the client is told about. *Not suitable.*

## Decisions

### D1. What a waiting bridge answers while the holder is silent

The bridge connected, but the application hasn't answered its `server/discover` in 5 s.

- **A (recommended): answer as for an absent application.** The bridge answers
  `initialize` itself (0038): no tools, `listChanged` declared, and instructions that
  begin with 0105's message (who holds the socket; it may be stopped in a debugger,
  paused, hung or busy). A 2026-07-28 request gets what it gets while the application is
  absent (0073). When the application answers, the bridge replays the handshake and sends
  `tools/list_changed`. The session survives the breakpoint.
- B: keep the error, and document "continue the application before starting the agent's
  session". Costs nothing, but the agent's session usually starts first, and the user is
  told only after the session has lost the server.
- C: wait longer before the error, such as the client's own timeout. A short breakpoint
  would pass; a real debugging session wouldn't, and the agent waits for nothing.

*Decided (2026-12-18):* A, as recommended.

### D2. What a tool call gets while the holder is silent

After D1-A the client has a server with no tools, but an agent that knows Sonde's tool
names, or a client that kept an older list, may call one anyway.

- **A (recommended): the error at once,** 0105's message, as today. The agent learns why
  and can tell the user to continue the application; a call held until a breakpoint is
  left could wait minutes.
- B: hold it, as 0121 holds calls before an absent application, for the hold time (15 s
  or `--hold`), then the error. Better for a short pause, worse for a real breakpoint,
  where the agent only waits longer to be told the same thing.

*Decided (2026-12-18):* A, as recommended: an agent left waiting without a reason is
likely to write Sonde off.

### D3. Which bridges change

- **A (recommended): only bridges that wait** (`--wait`, `--reconnect`, and so `sonde
  bridge`, which runs `--reconnect`). A bridge without them has no way to give the client
  tools later, so the error stays the right answer. The bridge inside `sonde bridge
  --docker`'s container is started with `--answer-after 3600` and so keeps the error, as
  its relay expects (0105's notes); the relay outside answers the client as it does when
  the container is away.
- B: every bridge. A bridge that doesn't wait would then give a server that never gets
  tools: worse than the error.

*Decided (2026-12-18):* A, as recommended.

## Design

Assuming the recommendations:

1. **The trigger** stays 0105's: the bridge's `server/discover` unanswered 5 s after
   connecting (`kDiscoverTimeoutMs`). If the bridge waits, and the client's first request
   has waited at least `--answer-after`, the bridge takes 0038's path: it marks itself as
   having answered early, and answers what is pending with `localAnswer()`. The
   instructions in its `initialize` answer, and the first tool result (0096), carry 0105's
   message in place of "the application isn't running yet".
2. **Tool calls** and other requests that 0121 would hold are answered at once with 0105's
   error (D2), as `answerLocally()` already does when the bridge knows why the
   application can't come (`m_waitWhy`).
3. **When the application answers** its `server/discover`, `onProbed()` runs as after a
   reconnection: it replays the handshake with the bridge's own ids, re-sends listens and
   streams, and sends `tools/list_changed` and `resources/list_changed`. This is the path
   an application that starts late already takes.
4. **Requests between `SIGCONT` and the answer** (the race in the motivation): while the
   bridge has answered early, `tools/list` and the others 0038 answers locally get empty
   results, and the `list_changed` that follows corrects them; tool calls still get the
   error in that short window.
5. **A session that was already working when the application stopped** doesn't change:
   its calls go to the application and are answered when it continues, or the client's
   own timeout ends them. The bridge probes only when it connects.

### What doesn't change

- A bridge without `--wait` or `--reconnect` answers `initialize` with the error, as now.
- 0105's case, a stale copy holding the name, gets the same message, now in the
  instructions and tool errors rather than as the `initialize` error, plus the stale-copy
  note when the holder answers.
- The protocol between the bridge and the application doesn't change.

## Alternatives considered

- **The application answers while stopped.** Sonde's server could run on a thread of its
  own (`ServerThreading::WorkerThread`) and answer the protocol while the GUI thread is at
  a breakpoint. A debugger stops every thread, so this helps a busy application, not a
  stopped one.
- **The bridge re-probes on every request while silent,** to close the race in point 4.
  It adds a second probe path for a window of milliseconds; the `list_changed` already
  corrects the lists.

## Open questions

- Whether the smoke test's 0105 section, which expects the `initialize` error from a
  `--reconnect` bridge, should change to expect the local answer, or keep a bridge without
  `--reconnect` to check the error. The implementation decides by what each checks.

## Implementation notes

Implemented in "Answer for an application stopped in a debugger (0129)" (2026-12-18).

- **The trigger** compares the setting, not the time waited: the bridge answers for a
  silent application when `--answer-after` is no longer than the 5 s it waits for
  `server/discover`. Design point 1 said "the client's first request has waited at least
  `--answer-after`", which would have refused a client whose `initialize` came just before
  the 5 s ran out. The rule also needs that the application has never answered this
  client, so a bridge that answered early for an absent application, then found it
  stopped, goes on answering for it.
- **The instructions** say "don't start another copy" after "ask the user to continue
  it": a second copy can't listen on the name the stopped one holds (0105).
- **The late instructions' lead** (0096, 0098) now says the application "wasn't running or
  answering yet".
- **A 2026-07-28 request** gets -31002 as for an absent application, with 0105's message
  in place of "start it".
- **The open question:** the smoke test's 0105 section now expects the local answer from
  its `--reconnect` bridge, checks that its tools arrive when the holder continues, and
  adds a bridge without `--wait` that still gets the error. With the rule turned off, the
  new checks fail, and so does the `--docker` relay's: its inner bridge keeps the error only
  because of D3's `--answer-after` rule.

## References

- [0038](0038-bridge-before-the-application.md), [0105](0105-a-name-another-copy-holds.md),
  [0121](0121-requests-before-the-application.md), [0096](0096-guidance-that-reaches-the-agent.md)
- `tools/bridge/bridge.cpp`: `onDiscoverSilent()`, `answerEarly()`, `answerLocally()`,
  `onProbed()`
- 1.17.0's known issues in the [changelog](../../CHANGELOG.md)
