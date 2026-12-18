# 0105: A name another copy holds

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-13 |
| **Updated** | 2026-12-13 |
| **Implemented in** | "Say who holds a refused socket name (0105)" (2026-12-13) |
| **Updated by** | [0129](0129-an-application-stopped-in-a-debugger.md) (what a waiting bridge answers while the holder is silent) |
| **Related** | [0010](0010-agent-loop.md) (the agent loop, `bridge --reconnect`), [0018](0018-endpoints-per-checkout.md) (endpoints per checkout), [0038](0038-bridge-before-the-application.md) (a bridge started before the application), [0069](0069-trusting-the-endpoint-file.md) (trusting a file `sonde` reads) |

## Summary

When an application can't listen on its local socket name because another process holds
it, Sonde only writes a warning to the application's output. The application then runs
without Sonde, and the agent hears about it only through the bridge, which says the
application "is not running (it may be restarting or have crashed)". This design makes
each side say what happened. The application names the process that holds the name, and
leaves a record of its refusal beside the socket. The bridge, and `sonde status`, read
the record and the socket's holder, and tell the agent which process holds the name,
whether it answers, and which one couldn't start.

## Motivation

In the KDE field test (rough edge of 2026-12-11), a fixer debugged Dolphin with gdb, then
restarted it with the field test's own start script while gdb still held the old
process stopped. The old process kept `kde-mcp`. The new one logged "Sonde: local server
name 'kde-mcp' is in use by another process" and ran without Sonde. The agent's next
calls through `sonde bridge --docker` got:

- "The application closed the connection before answering (it exited, crashed or is
  restarting)", as the old connection went;
- then "The application is not running (it may be restarting or have crashed); waited
  15 s for it", because the bridge's new connection to the stopped process never got an
  answer.

Both point away from the cause. The agent found it only by reading the application's log.

`sonde start` already handles this case for an application it starts: it refuses to
start while something answers on the name, reads "Sonde: local server name" from the
application's output, and asks the holder for `app_info`. Nothing does for an
application started another way (from an IDE, a script or a container's own start
command), which is where an agent has only the bridge.

There are two cases, and both happen:

1. **The holder doesn't answer.** It is stopped in a debugger, paused, or hung. The
   bridge's connection opens, because the operating system queues it for the listening
   socket, but nothing answers. This is the field test's case.
2. **The holder answers.** It is an older copy, still running. The bridge talks to it,
   everything works, and the agent tests old code without knowing it. Nothing says so
   anywhere but the new copy's output.

Goals:
- The agent learns, from the bridge's answers, which process holds the name, whether it
  answers, and which copy couldn't listen.
- `sonde status` says the same.
- Nothing an attacker can write reaches the agent as text.

Non-goals:
- Taking over the name. Sonde never removes a live socket (`LocalTransport::listen`
  refuses while something answers), and this design keeps that.
- HTTP. A taken port has `{instance}`, which takes the next free port (design 0018); a
  fixed port that is taken is reported as it is today.
- `sonde doctor`, which the rough edge named: there is no such command. `sonde status` is
  the command that reports on an application.

## Prior art

### The MCP specification

Checked against revision 2026-07-28:

- **Logging** ([server/utilities/logging](https://modelcontextprotocol.io/specification/2026-07-28/server/utilities/logging)):
  deprecated in this revision (SEP-2577), and allowed only on the response stream of a
  request that asked for it. Not suitable: the bridge's message is the answer to the
  agent's own request, not a log line, and the application that failed has no server.
- **Tool errors** ([server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)):
  execution errors go in the result with `isError: true`, protocol errors are JSON-RPC
  errors. *Used* as the bridge uses them today: its "not connected" answers keep their
  form and get a better message.
- **Error codes:** the [changelog](https://modelcontextprotocol.io/specification/2026-07-28/changelog)
  reserves -32020 to -32099 for the specification and leaves -32000 to -32019 to
  implementations. Nothing names "upstream unavailable".
  [SEP-2678](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2678),
  which proposed more codes, was closed in favour of that allocation policy; none of its
  codes meant an unavailable upstream. *Not suitable;* the bridge keeps its code.
- **Health, status, proxies:** nothing in the revision, its changelog (which removes
  `ping`) or the SEPs found. `server/discover` gives versions and capabilities, not
  health.

### Other prior art

- **`sonde start`** ([run.cpp](../../tools/cli/run.cpp)): `alreadyAnswering()`,
  `whoHolds()` and `listenErrors()` already do this for an application it starts.
  *Used:* the same wording, and `whoHolds()`'s `app_info` question for a holder that
  answers.
- **Peer credentials:** Sonde already finds the process at the other end of a local
  connection, server side, in `Sonde::Peer::localSocketPeer()`
  ([peer.cpp](../../src/core/peer.cpp)): `SO_PEERCRED` on Linux, `LOCAL_PEERPID` on macOS,
  `GetNamedPipeClientProcessId` on Windows. The first two work on the connecting side
  too and give the listener; Windows has `GetNamedPipeServerProcessId` for that. *Used.*
- **Lock files with a pid** (`/var/run/*.pid`, Qt's `QLockFile`): a pid and a time in a
  file, checked for staleness by asking whether the process still lives. *Used* for the
  record's form; `QLockFile` itself is not, since nothing here is a lock.

## Decisions

### D1. What the bridge says when the name is held but nothing answers

- **A (recommended): name the holder, and say it doesn't answer.** When the bridge's
  connection opens but `server/discover` isn't answered within the hold time, the error
  says: "Something holds the socket 'kde-mcp' but doesn't answer: pid 1127
  (/build/bin/dolphin). It may be stopped in a debugger, paused or hung." The pid comes
  from the connection's peer credentials, the executable from the operating system, as
  `Peer::executableOf()` reads it. It needs the connecting side's lookup, which is new
  only on Windows.
- B: the same message without the pid. No new code per platform, but the agent then has
  to find the process itself, as the fixer in the field test did.
- C: leave it. The message stays wrong for this case.

*Decided (2026-12-13):* A, as recommended.

### D2. Where the refused copy leaves its record

- **A (recommended): a file beside the socket, read with care.** On a refusal, Sonde
  writes `<socket>.refused` (on Windows, where a pipe has no directory,
  `sonde-<name>.refused` in the temporary directory) with only numbers: the refused
  process's pid, the holder's pid if the probe found it, and the time. A successful
  listen on the name deletes it. A reader uses the file only if the current user owns
  it, and both pids are alive; it looks up each executable itself and shows only that,
  so nothing written in the file reaches the agent as text (design 0069's lesson). Next
  to the socket, it is wherever the socket is: inside a container for a bridge run with
  `--docker`, under any `XDG_RUNTIME_DIR` the application had.
- B: a directory of Sonde's own, such as the runtime directory. Tidier, but the
  application and the bridge don't always agree on it: in the field test the
  application had `XDG_RUNTIME_DIR=/tmp/xdg` and the bridge, run by `docker exec`, had
  none.
- C: no record; the log is enough. Only `sonde start` reads the log, because only it
  knows where the log is.

*Decided (2026-12-13):* A, as recommended.

### D3. Who reads the record, and when

- **A (recommended): the bridge, in each "not connected" answer and once per tool call,
  and `sonde status`.** In the answers of D1 and of a name nobody holds, the bridge adds
  "pid 1180 (/build/bin/dolphin) couldn't listen on it at 12:03:41". While connected
  (case 2), it checks the record before forwarding each `tools/call`; that is one `stat`
  of a file that is usually absent. `sonde status` reports the same as the bridge.
- B: only the "not connected" answers and `sonde status`. Case 2, where an agent tests
  an old copy, stays silent.
- C: watch the file with `QFileSystemWatcher`. Its parent is often `/tmp`, so the
  watcher would wake on every file anyone writes there.

*Decided (2026-12-13):* A, as recommended.

### D4. What the bridge does when the copy it talks to holds a name another copy wanted

- **A (recommended): answer the call, and add a note.** The bridge forwards the call,
  then adds one text block to the result: "Note: this answer came from pid 1127
  (/build/bin/dolphin), which holds 'kde-mcp'. pid 1180 (/build/bin/dolphin) started at
  12:03:41 and couldn't listen: stop 1127 and restart the application to use the new
  build." Once per refusal, so the note doesn't repeat on every call. The call's own
  content is unchanged, so this stays source compatible.
- B: refuse the call with that message. Safer against testing old code, but it stops an
  agent that meant to use the old copy, such as one debugging a copy it started itself.
- C: nothing (the same as D3's B).

*Decided (2026-12-13):* A, as recommended.

### D5. Whether the refused copy tries again

- **A (recommended): no.** `listenLocal()` keeps its contract: it fails, now with the
  holder named, and the application decides. The record tells the agent what to do.
- B: from `listenFromEnvironment()` only (development builds), try again every second
  until the name is free. The field test's copy would then have taken the name once gdb
  let go. But an agent that stops the old copy then gets the new one with no restart and
  no sign of the swap, and an application that called `listenLocal()` itself would
  behave differently from one that used the environment.

*Decided (2026-12-13):* A, as recommended.

## Design

As decided.

### The application

`LocalTransport::listen()` already probes the name before it listens. When the probe
connects:
- it reads the holder's pid from the probe's peer credentials, and warns "Sonde: local
  server name 'kde-mcp' is in use by pid 1127 (/build/bin/dolphin)";
- it writes the record (D2): `{"pid": 1180, "holder": 1127, "at": "2026-12-11T12:03:41Z"}`,
  created with the user's permissions only.

A successful listen on the name removes the record.

### The bridge

- **Connected, no answer:** when the hold time ends without an answer to
  `server/discover`, the error names the holder (D1) and, if there is a record, the
  copy that couldn't listen (D3).
- **Not connected:** a name nobody holds keeps today's message, with the record's copy
  added if there is one.
- **Connected and answered:** before each `tools/call`, one `stat` of the record. A
  record newer than the last one seen, whose holder is the bridge's peer, adds the note
  of D4 to that call's result.

### `sonde status`

Says the same as the bridge: who holds the name, whether it answers, and the record's
refused copy.

### Reading the record

A reader trusts the file only when:
- the current user owns it;
- both pids are alive (a dead refused copy makes the record stale, and it is ignored).

It shows only pids, the time, and executables it looks up itself.

## Open questions

- Whether `sonde start` should use the record too, in place of reading the log. The log
  works today, and the record would be a second source for the same fact; left for the
  implementation to decide by what is simpler.

## Implementation notes

Implemented in "Say who holds a refused socket name (0105)" (2026-12-13).

- **Who holds the name** comes from the connecting side's peer credentials, in a
  header both the library and the bridge include, `src/core/localname_p.h`: the bridge
  doesn't link Sonde::Core, since it runs in containers. On Windows that is
  `GetNamedPipeServerProcessId`; the smoke test, which stops the holder with `SIGSTOP`,
  runs on Linux and macOS only, so Windows is checked by the unit tests and the build.
- **The warning** keeps its old beginning and adds the holder: "Sonde: local server name
  'kde-mcp' is in use by another process: pid 1127 (/build/bin/dolphin)". `sonde start`
  finds the warning in the log by that beginning, and so prints the holder too; that
  settles the open question: `sonde start` doesn't read the record.
- **The record** is written to a file of its own, made new, then renamed over the
  record's name, rather than with `QSaveFile`: a rename replaces a link planted there,
  where writing to the name would follow it.
- **No answer (D1) has a time of its own,** 5 s from connecting, not the hold time,
  which counts only while the application is away. After it, what waits and what comes
  next is answered at once with the holder, `initialize` included; the connection stays,
  and the bridge goes on as usual if the holder answers. Not the hold time, because a
  relay's own requests wait that long too, and would run out before the bridge inside
  could say why. The cost: with the default threading, an application whose GUI thread
  is blocked for more than 5 s when a bridge connects is reported as "busy", and calls
  made then fail rather than wait; with `ServerThreading::WorkerThread` the protocol is
  answered regardless.
- **Through `sonde bridge --docker`,** the bridge inside answers the relay's probe with
  that error and keeps running. The relay gives it 2 s to exit, as a bridge that failed
  does, then ends it, keeps the error to answer calls with, and tries again, so it finds
  the application once the holder answers or goes.
- **The note (D4)** goes first in what a model reads: at the front of a structured
  result's `$message`, whose text block is rebuilt from the structure as Sonde builds it
  ([0040](0040-what-the-model-sees.md)), or as a text block of its own. A call answered
  with a JSON-RPC error passes it on to the next call. "Once per refusal" is once per
  record time, per bridge.

## References

- [src/core/localtransport.cpp](../../src/core/localtransport.cpp): `listen()`, the probe.
- [src/core/peer.cpp](../../src/core/peer.cpp): peer credentials.
- [tools/bridge/bridge.cpp](../../tools/bridge/bridge.cpp): `expireHeld()`, `onConnected()`,
  `probeEra()`.
- [tools/cli/run.cpp](../../tools/cli/run.cpp): `alreadyAnswering()`, `whoHolds()`,
  `listenErrors()`.
- [docs/rough-edges.md](../rough-edges.md): the entry of 2026-12-11.
