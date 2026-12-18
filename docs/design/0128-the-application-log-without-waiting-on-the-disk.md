# 0128: The application's log, without waiting on the disk

| | |
|---|---|
| **Status** | Accepted |
| **Created** | 2026-12-18 |
| **Updated** | 2026-12-18 |
| **Updates** | [0010](0010-agent-loop.md) (where `sonde start` puts the application's output) |
| **Related** | [0030](0030-sonde-command-in-cpp.md) (the `sonde` command in C++), [rough edges](../rough-edges.md#open) (2026-12-17) |

## Summary

`sonde start`, `restart` and `run` give the application `.sonde/state/app.log` as its
standard output and error, so every line the application logs is a write to that file
on its GUI thread. When the disk is slow, the GUI thread waits: on Windows CI one
`qCInfo` took 481 ms, and Sonde's own stall detector reported a freeze that a run from
an IDE or a terminal wouldn't have had. This design gives the application a pipe
instead, read by a small process of `sonde`'s that writes the file, so the application
waits only when the pipe is full.

## Motivation

The [rough edge](../rough-edges.md#open) of 2026-12-17: in PR 135's Windows job,
`stress.js repeat 30` failed its "the UI never froze" check. The stack sample put the
block in acme-orders' `placeOrder()`, under its `qCInfo`, below Sonde's message handler
and Qt's, in the C runtime's write to stderr, which was `app.log`. A re-run passed.

This is not only a CI problem. Under `sonde start`, the agent's usual way to run the
application ([agent-loop.md](../guide/agent-loop.md)):

- **Sonde makes a freeze the application doesn't have.** An IDE reads the application's
  output through a pipe, and a terminal is fast; a file on a slow disk (a network home
  directory, a virus scanner, a busy CI runner) is neither.
- **Sonde then reports that freeze** as the application's (`app_stall_arm`, the `stalls`
  event source), with a stack in the application's own logging. An agent chasing it is
  on a false lead.

Goals:

- The application never waits on `app.log`'s disk, only on a pipe, and only when it is
  full.
- Nothing the application writes is lost, also when it exits, is stopped, or crashes.
- `sonde log`, and `start`'s checks that read the log while it waits for the listeners,
  see lines as promptly as now.

Non-goals:

- **The application's own log files,** and how it logs. A `qInfo()` is still a
  synchronous write to whatever stderr is.
- **A log that rotates or has a limit.** `app.log` is emptied at each start, as now.
- **The build's output,** which `sonde` reads itself while it waits for the build.

## Prior art

### The MCP specification

Not applicable: this is how the `sonde` command starts a process and keeps its output,
not anything the server says. MCP's logging (`notifications/message`) carries log
messages to a client; Sonde already offers the application's log through `event_read`,
and that doesn't change here.

### Other prior art

- **daemontools, runit and s6:** a supervised service writes to a pipe, and a separate
  logger process (`multilog`, `svlogd`, `s6-log`) reads it and writes the files. The
  service never waits on the logger's disk unless the pipe fills. *Used:* this design's
  shape.
- **systemd** gives a service's output to journald, through a socket, rather than to a
  file the service writes. *Used* as the same idea, and as a reminder that it only moves
  the wait: the reader has to keep up (D3).
- **`QProcess::setStandardOutputProcess()`** connects one started process's output to
  another's input, through a pipe Qt makes. *Watched,* for D2: whether the pipe outlives
  the `QProcess` objects and `sonde` itself, as this needs, needs a spike.
- **`nohup` and redirecting to a file,** what `sonde` does now. *Not suitable:* the
  problem.

## Decisions

### D1. Who reads the application's output

The application outlives `sonde`: `start` returns once the application listens, and
`sonde` exits. Whatever reads a pipe has to outlive it too.

- **A (recommended): a relay process of `sonde`'s own.** `sonde` starts a second process,
  `sonde` itself in a hidden mode, that reads the pipe and appends to `app.log`. It lives
  as long as the application's output is open, and exits at the end of it. It is the
  daemontools shape, and it costs one small process per running application.
- B: Sonde, inside the application, passes Qt's messages to the previous handler on a
  thread of its own. No second process, but it changes every application that embeds
  Sonde, also run from an IDE, reorders or loses messages at a crash, and leaves
  `printf` and `std::cerr` writing to the file.
- C: keep the file, and make the freeze checks ignore a stall inside a write. Rejected:
  it hides what the checks are for, and the agent still sees the freeze.

*Decided (2026-12-18):* A, as recommended.

### D2. How the pipe is made

- **A (recommended): with Qt, if a spike shows it holds.**
  `QProcess::setStandardOutputProcess()` from the application to the relay, both started
  in their own group or session as now. The spike checks that the pipe stays open once
  `sonde` exits without deleting either `QProcess`, on Linux, macOS and Windows, and
  that `sonde` keeps no end of it, which would stop the relay seeing the end of the
  output.
- B: by hand: `pipe()` and `CreatePipe()`, with the ends' inheritance set, and the
  application and relay started with them. Certain, and what A falls back to; more code
  per platform.

*Decided (2026-12-18):* A, as recommended: the spike first, and B if it fails.

### D3. How much the relay holds

A pipe's buffer is 64 KiB on Linux, and smaller or growing on demand on macOS; on
Windows it is what `CreatePipe()` is asked for, and its default size isn't documented.
The relay itself can wait on the disk; while it does, the application fills the pipe and
waits again.

- **A (recommended): the relay reads on one thread and writes on another,** with up to
  16 MiB between them. The reading thread keeps the pipe empty while the disk is slow;
  only past 16 MiB unwritten does the application wait, and then it waits, rather than
  lose output.
- B: rely on the pipe's buffer. Simpler, and enough for a stall like CI's; a burst of
  output during a longer stall still blocks the application, and with Qt's pipe (D2)
  its size can't be asked for.
- C: drop output past a limit, with a line saying how much. Never blocks, but loses
  lines from the log the agent reads when something went wrong.

*Decided (2026-12-18):* A, as recommended.

### D4. When the relay writes

`start` scans `app.log` for Sonde's "cannot listen" warnings while it waits, and
`sonde log` shows the end of it.

- **A (recommended): each read is written at once,** without buffering in the relay
  beyond D3's queue, so the file is as current as the disk allows.
- B: write in timed batches, say every 100 ms. Fewer writes, and up to 100 ms late.

*Decided (2026-12-18):* A, as recommended.

### D5. What stop does

`sonde stop` signals the application's process group or session.

- **A (recommended): the relay is not in it.** It runs in a session of its own, and
  exits when every writer has closed the pipe: the application, and any child that
  inherited its output. So the application's last lines, written as it was stopped, are
  in the file. `stop` then waits up to a second for the relay, so a `start` right after
  it doesn't truncate a file still being written.
- B: in the same group, stopped with it. Simpler, but the last lines may be lost, and
  those are often the ones that say why.

  A child that left the application's group with its output still open keeps the pipe
  open, and the relay running; the wait is bounded for that reason. If an earlier relay
  is still running when `start` begins, `start` stops it before emptying `app.log`, so
  two runs' lines never mix.

*Decided (2026-12-18):* A, as recommended, with the bounded wait and `start` stopping an
earlier relay.

## Design

Assuming the recommendations.

- **`startApplication()`** (`tools/cli/run.cpp`) starts two processes: the relay,
  `sonde` with a hidden argument naming `app.log`, and the application, whose standard
  output and error are the pipe to the relay's standard input. `app.log` is emptied
  first, as now. The relay is started first and is in a session or process group of its
  own; the application is in its own, as now.
- **The relay** reads its standard input on one thread into a queue of at most 16 MiB,
  and appends each chunk to `app.log` on another, unbuffered. When the queue is full,
  the reading thread waits. At the end of its input it writes what is left and exits.
  It reads nothing else and opens nothing else.
- **`stop`** signals the application's group, as now, then waits up to a second for the
  relay, whose pid is in `.sonde/state/relay.pid`. **`start`** stops a relay still
  running from an earlier run before it empties `app.log`.
- **Windows** keeps `QT_FORCE_STDERR_LOGGING=1` (0030); the pipe is anonymous, and
  inherited only by the application.
- **The checks:** a smoke test on Linux and macOS starts an application through `sonde
  start`, stops the relay with `SIGSTOP` (a disk that doesn't answer), has the
  application log 32 KiB while a stall detector of 100 ms is armed, and expects no
  stall; then continues the relay and expects every line in `app.log`, in order. A
  second test stops the application and expects its last line in the file. On Windows,
  where there is no `SIGSTOP`, the smoke test checks the lines arrive and are in order.

## Alternatives considered

- **Sonde logging asynchronously inside the application** (D1 B).
- **Ignoring stalls in writes** (D1 C).
- **Writing `app.log` to a temporary directory,** which may be faster. It moves the
  problem, and a slow disk is still possible.

## Open questions

- **D2's spike:** does the pipe made by `setStandardOutputProcess()` outlive `sonde`, on
  each platform?

## References

- `tools/cli/run.cpp`: `startApplication()`, `stop()`, `tail()`, `listenErrors()`
- `tools/cli/processstart.cpp`: the application's own group or session
- `tests/smoke/scripts.py`: `stress.js`, where it was found
- [agent-loop.md](../guide/agent-loop.md): `.sonde/state/`
