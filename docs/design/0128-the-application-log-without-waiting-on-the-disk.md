# 0128: The application's log, without waiting on the disk

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-18 |
| **Updated** | 2026-12-18 |
| **Implemented in** | "Write the application's log through a relay (0128)" (2026-12-18) |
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

## Implementation notes

"Write the application's log through a relay (0128)" (2026-12-18):

- **The relay is `sonde __relay FILE`,** hidden, as `__man` and `__complete` are. Its pid
  is in `.sonde/state/relay.pid`, with its start time, as the application's is, so a pid
  the system gave to another process is never waited for or killed.
- **`start` waits for the relay too when the application exits before it is ready:** the
  lines it prints from `app.log` are the ones that say why, and they may not have reached
  the file yet.
- **The test of a slow disk is a unit test, not the smoke test's `SIGSTOP`.** Stopping the
  relay stops its reading thread as well as its writing one, so it would test only the
  pipe's own buffer (D3 is about reading while a write waits). `relay()` takes its read and
  write as functions; the test gives it a write that doesn't return, and checks that
  reading goes on until the limit is held, then waits, and that nothing is lost. Removing
  the limit makes it fail. The smoke test checks the rest: every line, stdout and stderr
  in the order written, the relay a process of its own, `SIGTERM` ignored, the last line
  written as the application was stopped, and the relay gone after it.
- **On Windows, each child inherits only its standard handles.** CI's first run found the
  relay never ending there: for `setStandardOutputProcess`, Qt makes both ends of the pipe
  inheritable, and `CreateProcess` gives a child every inheritable handle, so the relay,
  started first, held the end the application writes to. `startInOwnGroup` now passes
  `CreateProcess` a list of the child's standard handles
  (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`). Starting the application first would also have
  ended it, but the application would then have held the relay's end, and its writes would
  wait, not fail, if the relay were gone.
- **Windows** is checked by CI, as decided (open questions): the smoke test's order and
  exit checks run there; the last-line check doesn't, since `stop` ends a Windows
  application at once.

## Open questions

- **D2's spike:** does the pipe made by `setStandardOutputProcess()` outlive `sonde`, on
  each platform?
  *Settled (2026-12-18) for Linux and macOS: it does.* A throwaway launcher started an
  application and a relay as `start` would (output and error merged, each in a session
  of its own), and exited without deleting either `QProcess`. On macOS (Qt 6.12) and on
  Linux (Qt 6.8.2), both outlived it; the relay had every line, in order, and lines
  arrived within the application's 100 ms between them; and the relay saw the end of
  its input when the application exited, so the launcher keeps no end of the pipe.
  Stopping the application's session mid-run lost nothing. The relay has to read with
  `read()`, which returns what has arrived: `fread()` waits to fill its buffer. Windows
  is tested by the implementation's own CI, as the maintainer chose: if the pipe
  doesn't hold there, Windows alone makes it by hand (D2 B).
- **What if the relay dies?** The spike found that on Linux and macOS, once the relay is
  gone, the application's next write raises `SIGPIPE`, which ends it, where a file
  never could.
  *Settled (2026-12-18): the relay is hard to stop by accident,* as recommended. Besides
  its own session, which keeps Ctrl+C and `stop` from reaching it, it ignores `SIGTERM`,
  `SIGINT` and `SIGHUP`, so a `pkill sonde` or a closed terminal doesn't end it; only
  `SIGKILL` or a crash of its own can. Rejected: Sonde ignoring `SIGPIPE` inside the
  application, which would make the application behave differently under `sonde`;
  doing both; and only documenting it. On Windows a write to a pipe without a reader is
  expected to fail rather than end the application; CI checks it.

## References

- `tools/cli/run.cpp`: `startApplication()`, `stop()`, `tail()`, `listenErrors()`
- `tools/cli/processstart.cpp`: the application's own group or session
- `tests/smoke/scripts.py`: `stress.js`, where it was found
- [agent-loop.md](../guide/agent-loop.md): `.sonde/state/`
