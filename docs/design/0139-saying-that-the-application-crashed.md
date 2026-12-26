# 0139: Saying that the application crashed

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Say that the application crashed, and where (0139)" (2026-12-21) |
| **Created** | 2026-12-21 |
| **Updated** | 2026-12-22 |
| **Updated by** | [0147](0147-unwinding-a-crash-afterwards.md) (on Linux, the stack is unwound afterwards), [0153](0153-the-call-that-crashed-it.md) (the call that a crash cuts off says it), [0155](0155-a-crash-while-it-starts.md) (recording from when Sonde listens) |
| **Related** | [0016](0016-main-thread-stack-samples.md) (stack samples), [0105](0105-a-name-another-copy-holds.md) (why the bridge waits), [0129](0129-an-application-stopped-in-a-debugger.md) (an application stopped in a debugger), [0135](0135-stack-samples-a-debugger-lets-through.md) (SIGURG), [0136](0136-pointing-to-the-local-socket.md) (the socket's record) |

## Summary

When the application crashes, Sonde says only that it isn't running. An agent then
attaches gdb and repeats its steps to learn that it crashed, and where. This design has
Sonde say that the application crashed, with the signal and the crashing thread's stack,
wherever Sonde can tell: in the bridge's error, and in `sonde`'s.

## Motivation

In design 0134's measurement (2026-12-20), three runs' applications crashed while the
agent drove them. `sonde-bridge` answered "The application is not running (it may be
restarting or have crashed); waited 15 s for it." Each run attached gdb and repeated the
steps to learn that it had crashed, and where (the rough edge of 2026-12-20). None of
those applications was started by `sonde start`: the test's harness started them, with
Sonde injected.

Reproduced on master (2026-12-21) with acme-orders, started by `sonde start` and then
sent SIGSEGV:

- `sonde status`: "not running (as far as sonde knows; a copy started elsewhere, e.g. by
  your IDE, isn't tracked)", and "local socket '…': nothing listens on it";
- `sonde app_info`: "nothing is listening at http://127.0.0.1:28898/mcp";
- `sonde log`: the application's last lines, with nothing about a crash.

The socket's record from 0136, `NAME.sonde` beside the socket, outlived the crash. It
still held `{"pid":33629}`, a process that no longer existed. Sonde removes that record
when its server shuts down, so a record whose process is gone means that the
application ended without shutting Sonde down: it crashed, or was killed.

Nothing else can learn the exit status later. `sonde start` returns once the application
listens, and only a process's parent can wait for its status. So which signal it was,
and where, can only come from inside the application.

## Prior art

### The MCP specification

Checked on 2026-12-21:

- [2026-07-28/basic/lifecycle](https://modelcontextprotocol.io/specification/2026-07-28/basic/lifecycle)
  (served as "Versioning and Compatibility"): nothing about a server saying why it can't
  serve, such as a back end that crashed.
- [2026-07-28/server/utilities/logging](https://modelcontextprotocol.io/specification/2026-07-28/server/utilities/logging):
  deprecated by SEP-2577 in this revision. A server sends `notifications/message` only on
  a request that asked for it, so it can't announce a crash.
- The SEPs in `docs/research/mcp-seps-2026-12.md`: nothing about a server's back end
  going away.

*Nothing to use.* The error of the call that finds the application gone is where an
agent reads it, as today.

### Other prior art

- **KCrash and DrKonqi** (KDE): a handler for the fatal signals starts DrKonqi, which
  takes a backtrace with gdb. Whether KCrash calls a handler installed before its own
  isn't checked here (its source isn't in the test's image). *Used* for D2's order:
  Sonde's handler goes in after the application's own, and calls it, so it doesn't depend
  on that.
- **Breakpad and Crashpad** write a minidump from a handler, or from a second process.
  *Not suitable:* far more than a signal and a stack, and a second process per
  application.
- **glibc's `backtrace_symbols_fd()`** writes frames from a handler without allocating.
  *Used* for the idea: raw frames written with `write()`, named later.
- **Sonde's own stack samples** (0016, 0135) unwind a thread from a signal handler on
  Linux, and `sonde symbolize` names frames the application couldn't. *Used:* the crash
  record has the same frames and modules.

## Decisions

### D1. How Sonde tells that the application crashed

- **A (recommended): by the socket's record.** A record whose process is gone means that
  the application ended without shutting Sonde down. It works however the application
  was started, whether Sonde was linked in or injected, and needs nothing new in the
  application. It can't tell a crash from `kill -9`, so the text says "crashed or was
  killed" unless D2 recorded a signal. There is no record on Windows, where Sonde
  listens on a named pipe; there, the error stays as it is.
- B: only for `sonde start`, by a process that waits for the application. It would have
  the exit status, but it misses every application started in another way, as all three
  of the rough edge's were.

*Decided (2026-12-21):* A, as recommended.

### D2. Whether Sonde records the signal, and where it happened

- **A (recommended): a handler for the fatal signals that writes them down.** For
  SIGSEGV, SIGBUS, SIGILL, SIGFPE and SIGABRT, Sonde's handler writes the signal, the
  time, and the crashing thread's frames (return addresses, and the modules they are in)
  to `NAME.crash` beside the socket. It uses only `open()` and `write()`, on a path
  prepared at start. Then it puts back the handler that was there before and raises the
  signal again, so KCrash, a core dump or the debugger's stop still follows.
  - It is installed once the application's first event-loop turn has run, after KCrash
    and the like have installed theirs, so Sonde's runs first and then calls theirs.
    If one is installed later, Sonde's is not called, and D1's text still holds.
  - It is not installed under a debugger, which stops on the signal itself (0129).
  - `SONDE_CRASH_RECORD=0` turns it off.
  - The frames are named by `sonde symbolize`, as a stall's are: naming them in the
    handler isn't safe.
- B: no handler, D1 only. Nothing new runs in the application, but the agent learns only
  "crashed or was killed", and still needs gdb for where.
- C: name the frames in the handler, with `dladdr()` and the symbol tables. The answer is
  readable at once, but `dladdr()` takes the loader's lock, which a crash inside the
  loader holds.

*Decided (2026-12-21):* A, as recommended.

### D3. Where it is said

- **A (recommended): wherever Sonde now says that the application isn't there.**
  - The bridge's errors: "The application crashed (SIGSEGV, 10:42:07) …" or "The
    application ended without shutting Sonde down (it crashed or was killed) …", in
    place of "is not running (it may be restarting or have crashed)".
  - `sonde`'s "nothing is listening" for the configured socket, and `sonde status`: the
    same line, plus, when `sonde start` started it, the log's last lines.
  - With D2's record, the crashing thread's top frames follow, and how to name them:
    `sonde symbolize NAME.crash`.
  - A record is read only while nothing listens on the socket. A new copy that listens
    removes the old record, as it replaces the socket.
- B: the bridge only. That is where the rough edge was hit, but a script using `sonde`
  would still see "nothing is listening".

*Decided (2026-12-21):* A, as recommended.

## Design

The server's local transport already writes `NAME.sonde` with its pid, and removes it
when the server shuts down (0136). After the first event-loop turn, on Linux and macOS,
Sonde installs a handler for the five fatal signals, unless a debugger is attached or
`SONDE_CRASH_RECORD=0`. On a fatal signal, it writes `NAME.crash`: a small JSON object
with `signal`, `pid`, `time` and `frames`, and the modules' names, paths, load addresses
and build IDs, collected at start, as the stall samples carry them. Then it puts back the
earlier handler and raises the signal again.

The bridge and `sonde`, finding no one on the socket, read `NAME.sonde`. If its process is
gone, they read `NAME.crash` if it has the same pid, and say what happened. `sonde
symbolize` reads `NAME.crash` as it reads a stall. Starting Sonde again on the name
removes both files.

The guide on the agent loop says how a crash shows, and the tools guide's section on
stack samples says how to name the frames.

## Alternatives considered

- **A process beside each application that waits for it** (Breakpad's out-of-process
  model, or `sonde start` staying behind). It gets the exit status of every crash, but
  it is a second process per application, and only for those Sonde starts.
- **A core dump.** It is off on most desktops, and reading it needs gdb, which is what
  the agent should no longer need.

## Open questions

- On macOS a crash in the application's own code is common, but frames from the system's
  libraries can't be named without their symbols. `atos` names what it can.
- An application that uses SIGABRT for a controlled exit (an assertion) is reported as a
  crash, which it is.

## Implementation notes

In "Say that the application crashed, and where (0139)" (2026-12-21):

- **The record is lines of text, not JSON,** and the modules are written at the crash,
  not collected at start: on Linux a copy of `/proc/self/maps`, on macOS the images dyld
  reported as they loaded, kept in a table the handler only reads. Plugins loaded after
  start are then in it, and the handler escapes nothing. `CrashReport::read()` turns it
  into the frames and modules a stall has.
- **No build IDs.** Reading them in the handler isn't safe, and collecting every
  module's at start costs time at each start. `sonde symbolize` takes a module's file as
  it is now if it hasn't changed since the crash, and leaves the frames of one that
  has unnamed, as it does a rebuilt one in a stall.
- **The earlier handler is called, not raised to.** Sonde's handler puts the earlier one
  back and calls it with the same arguments, so it sees the fault's own `siginfo` and
  context. If it returns, the default action follows: the signal is raised again,
  blocked until the handler returns, and then ends the process.
- **No check for a debugger.** A debugger is told of a fatal signal before any handler
  runs, so the handler changes nothing there; it is installed under a debugger too.
- **`sonde stop` removes the socket's record.** It ends the application with
  `SIGTERM`, which skips Qt's clean-up, and the application was then reported as
  having "ended without shutting Sonde down".
- **The text without a record** says the application "crashed, was killed, or exited
  without closing Sonde's server": an application that calls `exit()` early, or ends on
  `SIGTERM`, leaves the record too.
- **`sonde` over HTTP** says it as well, when the checkout's endpoint has a local socket
  beside the URL.
- **Checked** by crashing acme-orders with `kill -SEGV` and `kill -ABRT` after
  `sonde start` on a Mac, and by the tests' program that faults in a function of its
  own: `sonde symbolize` named that function with its file and line.

"Fix what the review of 1.21.0 found" (2026-12-22), a review of the code before the release:

- **If the earlier handler returns, the application goes on.** The note above, "the
  default action follows", was wrong: a handler may repair the fault, as a language
  runtime's does, and Sonde then ended an application that would have lived. The record
  is removed, unless the handler put back the default action, and Sonde's handler isn't
  put back for that signal, so a runtime doesn't pay for a record at each fault. One that
  leaves with `siglongjmp()` can't be seen: its record stays. The handler is called as
  the kernel would: with its `sa_mask`, and once only with `SA_RESETHAND`.
- **On macOS, a signal the application already handles is left to it,** without a
  record. `sigaction()` there never reports `SA_RESETHAND`, so a crash logger installed
  for one signal, put back without the flag, ran for ever on the same fault.
- **With no earlier handler,** a fault is left to happen again rather than raised, so a
  core dump has its own `siginfo`.
- **`uninstall()` takes the socket,** and the record moves to another socket that still
  listens. Any socket's end used to turn it off for all of them.
- **Unwinding on Linux is guarded.** `backtrace()` isn't safe in a signal handler: on a
  broken stack libgcc's unwinder may fault, which ended the process before the
  application's own handler ran, and it may wait for a lock the crashed thread holds. The
  record now has where the thread stopped and the mappings first. Then the unwinder runs
  with the fatal signals let through and a timer of two seconds: a fault in it, or the
  timer, jumps back out, and the record says that it gave up. Copying the raw stack and
  unwinding it in `sonde symbolize`, which needs nothing unsafe in the handler, is left
  for a design of its own.
- **The record is made anew, never opened through a link,** a second thread's crash waits
  up to three seconds for it, and the handler's buffers are static, for small signal stacks.
- **The link register's frame is marked** (`lr`), left out of the message, and dropped by
  `sonde symbolize` when it is in the same function as the frame before it.
- **Also:** `sonde symbolize -` takes a record, `sonde stop` clears the record of a socket
  outside the temporary directory, a module mapped twice has the right base, `sonde`
  connects only to sockets Sonde marked, and macOS images are tracked as they unload.

## References

- The rough edge "a crash shows only as "not running"" (2026-12-20), in
  [rough-edges.md](../rough-edges.md).
- [0136](0136-pointing-to-the-local-socket.md): the socket's record.
