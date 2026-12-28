# 0153: The call that crashed it

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-24 |
| **Updated** | 2026-12-28 |
| **Updates** | [0139](0139-saying-that-the-application-crashed.md) (where a crash is said, and with what) |
| **Implemented in** | "End the application on a fault's signal that is sent, on macOS", "Say that a call crashed the application, and where (0153)" (2026-12-24), "End a busy application on a sent SIGSEGV, on macOS" (2026-12-28) |
| **Related** | [0147](0147-unwinding-a-crash-afterwards.md) (the record's stack), [0150](0150-the-code-behind-an-event.md) (function names from ELF files), [rough edges](../rough-edges.md#open) (2026-12-24) |

## Summary

Since 0139 Sonde writes down a crash's signal and stack, and says so when a later call finds
the application gone. The call that the crash cut off gets no such answer: only that the
connection closed. This design has that call's own answer say that the application crashed
and where, names the functions in it on Linux, and leaves a line in the application's log.

## Motivation

In a field test on 2026-12-24, two of four agents crashed the application with their first
fix, during an `input_drag`. The answer was:

> The application closed the connection before answering (it exited, crashed or is
> restarting). sonde-bridge reconnects when it is back; send the request again then.

Both then read the application's log, which had nothing about it. Both started the
application again under gdb, and repeated the drag to see the backtrace.

The rough edge asked whether 0139 can reach an application that Sonde didn't start. It
does. In the same image, with Sonde injected in the same way, `kill -SEGV` left a full
record beside the socket, and `sonde app_info` said "crashed: SIGSEGV". Three things kept
it from the agents:

- **The answer doesn't look.** `onDisconnected()` in the bridge answers the calls that were
  cut off without reading the record. Only a call sent afterwards does, and only after the
  15 s it is held. `Stream::closedEarly()`, `sonde`'s own, doesn't look either.
- **Starting again removes the record.** That is right (0139, D3), but it is the first thing
  both agents did, so the later answer never came.
- **The log says nothing,** and it is where both looked next.

Reproduced on master with acme-orders on a Mac, by a SIGABRT during an `event_wait` through
`sonde-bridge --reconnect`. It showed a fourth:

- **A process that ended but wasn't collected counts as running.** `isAlive()` asks
  `kill(pid, 0)`, which succeeds for a zombie. While the parent hadn't waited for the
  application, a call sent afterwards said "not running (it may be restarting or have
  crashed)" after its 15 s, with the record there to read. A program started in a container
  without an init may stay like that. Even with a parent that waits, the connection closes a
  moment before the process is collected.

### What the answer would have said

The message gives addresses, `libc.so.6+0x976ec`, and says to run `sonde symbolize`. That
command names functions only in files that aren't stripped, so Qt's frames stay as offsets on
a distribution. The crash was in Qt's xcb plugin, below the application's function. What
could name the frames gdb showed:

| Frame | `.symtab` | `.dynsym`, by size | What gdb used |
|---|---|---|---|
| `QXcbDrag::handleDrop()` | stripped | no | `.gnu_debugdata` |
| `QXcbDrag::drop()` | stripped | no | `.gnu_debugdata` |
| `QBasicDrag::eventFilter()` | stripped | **yes** | either |
| The application's own | **yes** | – | `.symtab` |

So the answer would have been a SIGSEGV in `libQt6XcbQpa.so.6`, called by
`QBasicDrag::eventFilter()`: Qt's own code for a drop, after the application's handler had
returned. That is most of what the agents concluded from gdb. It isn't certain that they
would have stopped there.

### Goals and non-goals

- **Goal:** the answer to the call that a crash cut off says that it crashed, and where.
- **Goal:** on Linux, it names the functions, without another command.
- **Non-goal:** names on macOS. Its symbols have no sizes, so a name could be the wrong
  function's; `atos` does better, and `sonde symbolize` runs it.
- **Non-goal:** Windows, which has no record (0139).
- **Non-goal:** variables, and other threads' stacks. That is a debugger's work.

## Prior art

### The MCP specification

Checked on 2026-12-24, revision 2026-07-28, the current one:

- [stdio, "Unexpected Termination"](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/stdio):
  if the server process exits, "any in-flight requests are simply lost". It is about the
  server itself. The bridge is still there, and can answer. *Nothing to use.*
- [Error codes](https://modelcontextprotocol.io/specification/2026-07-28/basic/index):
  -32000 to -32019 are legacy, and new codes go outside the reserved range. The bridge
  already gives a client of this revision a code of its own. *Used,* unchanged.
- [Tools, "Error Handling"](https://modelcontextprotocol.io/specification/2026-07-28/server/tools):
  clients should show the model a tool's error (`isError`), and may show it a protocol
  error, which the bridge sends. *Not used:* see the alternatives.
- The SEPs in `docs/research/mcp-seps-2026-12.md`: nothing about a back end that is gone.

### Other prior art

- **gdb** reads Fedora's
  [MiniDebugInfo](https://sourceware.org/gdb/current/onlinedocs/gdb.html/MiniDebugInfo.html),
  a compressed symbol table in `.gnu_debugdata`. *Not suitable:* it is LZMA, a new
  dependency for the bridge, and only some distributions have it.
- **Sonde's reader of ELF symbol tables** (0150, `elfsymbols.cpp`). *Used,* for D2.
- **[signal-safety(7)](https://man7.org/linux/man-pages/man7/signal-safety.7.html)** lists
  `fstat()`, `poll()` and `write()`. *Used,* for D3.

## Decisions

### D1. When the answer says that it crashed

- **A (recommended): at once, from the record, whether or not the process is gone.** When
  the connection closes with calls unanswered, a record with the pid of the application that
  was connected means that it crashed. The record is complete by then: the handler writes it
  before anything closes the socket. If the process still runs, as when a crash handler such
  as KCrash's closes its files and then works on, the answer says that too. Without a record,
  the bridge looks for up to 250 ms whether the process ends, and then gives 0139's "ended
  without shutting Sonde down", or today's text. A zombie counts as ended, here and wherever
  else Sonde asks. `sonde`'s commands and scripts say the same. The bridge reads one small
  file, and only when a connection breaks during a call.
- B: only once the process is gone, waiting for it as long as it takes. Never says "crashed"
  of a process that survived, but is late or silent when a crash handler runs on.
- C: hold the call until the application is back, then answer with both. The agent learns of
  the crash when it has already started a new copy, or after 15 s.

*Decided (2026-12-24):* A, as recommended.

### D2. Whether the answer names the functions

- **A (recommended): on Linux, the program that reads the record names them.** It takes a
  name from the file's symbol table, or from the exported ones if the file is stripped, and
  only where the address is within the function's size, so a name is never a guess (0016). A
  file that changed since the crash gives none, as for the stack (0147). `sonde symbolize`
  gets the same names for the frames it leaves as offsets today, and still adds files and
  lines. It costs a header shared by the bridge and `Sonde::Core`, and tens of milliseconds
  for a large file.
- B: the answer keeps its offsets, and says to run `sonde symbolize`. Nothing to build, but
  it is one more step, it needs `sonde` and `addr2line` where the application runs, and Qt's
  frames stay unnamed.
- C: as A, and read `.gnu_debugdata` too. It names every frame gdb did, on Fedora, for a
  dependency on liblzma.

*Decided (2026-12-24):* A, as recommended.

### D3. Whether the application's log says it

- **A (recommended): one line on standard error, from the handler:** "Sonde: the application
  crashed: SIGSEGV. Its stack is in /tmp/myapp.crash: sonde symbolize /tmp/myapp.crash".
  Both agents looked there first, and so does a person who has no agent. `poll()` first says
  whether the line fits, so a full pipe can't hang a crash; and `fstat()` that standard error
  is still the file it was at start. `SONDE_CRASH_RECORD=0` turns it off with the record.
- B: nothing in the log. The handler stays as it is, and only Sonde's own answers say it.

*Decided (2026-12-24):* A, as recommended.

## Design

**The answer.** `CrashReport::endedNote()` gets the pid that was connected, and decides as in
D1. The bridge's `onDisconnected()` puts its text first, and then says what to do:

> The application (pid 4711) crashed during this call: SIGSEGV, a bad memory access, at
> 10:12:39 UTC. Where: libQt6XcbQpa.so.6+0x140c4, in libQt6XcbQpa.so.6+0x172f4, in
> QBasicDrag::eventFilter(QObject*, QEvent*) (libQt6Gui.so.6), …, and on. For files and
> lines, before it starts again: sonde symbolize /tmp/myapp.crash. sonde-bridge reconnects
> when it is back.

It doesn't say to send the request again, which would crash it again. When several calls
were cut off, each says it: Sonde can't tell which one caused it, and "during this call" is
true of all.

**The frames.** Five are shown, as now. If none of them is the application's own function,
the first that is follows, as in a stall's samples (0152).

**The names.** The part of `elfsymbols.cpp` that reads a table moves to a header that needs
QtCore only, as `ehframe_p.h` did in 0147, and learns to read `.dynsym` when there is no
`.symtab`. A module counts as the one that crashed by its inode and its status change time,
as in 0147, since the record has no build IDs.

**The guides.** The agent loop's "The application crashed" gets the new answer and the line
in the log. The skill's advice to send a call again when the connection closed gets its
exception. The bridge's and `sonde`'s texts are the only output that changes.

### Tests

- Through the bridge and `sonde`: a program that faults during a call. The answer has the
  signal and the name of the function that faulted.
- The same while the parent hasn't collected the process, and while the application's own
  handler closes every file and runs on.
- `kill -9` and an ordinary exit during a call: neither is called a crash.
- A stripped library's exported function is named; an address between two functions isn't.
- Standard error closed, reused for another file, or a full pipe: the record is written, the
  process ends, and nothing is written to the other file.

## Alternatives considered

- **Keep the record of the copy before,** so that `sonde symbolize` works after a restart.
  With the names in the answer it is needed only for files and lines, and an old record can
  be taken for a new crash. It can be added if agents still miss it.
- **Answer a cut-off `tools/call` with a tool's error** instead of a protocol error, which
  clients should show the model. It fits the specification better. But a client that sends a
  call again on an error of the connection would take the crash for the tool's answer, and
  both agents did see the text. It would be a change to all the bridge's errors, not to this
  one.

## Implementation notes

- **A signal that is sent.** On a Mac with Apple silicon, the first `kill -SEGV` left the
  application running: a sent signal looks like a fault there, and the handler waited for
  the fault to happen again. "End the application on a fault's signal that is sent, on macOS"
  (2026-12-24).
- **A signal that is sent to a busy thread.** That fix read the thread's exception state,
  which says only what last stopped the thread by itself. A thread that took a page fault
  and then ran on in its own code until the signal came still looked as if it had faulted,
  and the application ran on. On macOS the signal is now sent again in every case, after a
  fault too, where it ends the process before the instruction runs again. "End a busy
  application on a sent SIGSEGV, on macOS" (2026-12-28).

"Say that a call crashed the application, and where (0153)" (2026-12-24):

- **The application's own function is always shown.** After the first five frames comes the
  application's nearest, if none of the five is one. Neither `main()` nor Sonde's code counts,
  and Qt's templates that call a slot are left out, as they filled the message.
- **The log's line with a handler of the application's own** says that it "got a SIGSEGV, which
  its own handler takes next", since that may repair the fault. The path is left out if the
  line would be longer than what a pipe takes in one piece.
- **A crash doesn't end with "send the request again".** The request may be what crashed it.
- **The crash from the field test, repeated** with the same faulty fix in the same image: the
  `input_drag` answers 1.6 s after it began, with
  `QBasicDrag::eventFilter(QObject*, QEvent*) (libQt6Gui.so.6.11.3)` as its third frame. The two
  above it are in the stripped `libQt6XcbQpa`, which doesn't export them.
- **GCC 16's false warning** in the reader of the symbol table went with the reader's move to
  a header that `sonde` and the bridge share.

"Fix what the review of 1.25.0 found" (2026-12-25):

- **A name could be a guess after all.** The linker lld doesn't pad segments, so the first page
  of a small library may be mapped twice, for its headers and for its code. The library was
  taken to start at the second, and each address in it named the function a page before. The
  file's own headers say where it starts now.
- **No record isn't no crash.** The answer said that the application was stopped. It may also
  have crashed where Sonde couldn't record it, as with the record turned off, and says so.

"Leave the program's start out of a crash message (0153)" (2026-12-25):

- **`_start()` doesn't count as the application's either.** It is linked into the program, so an
  application idle in its event loop got it as its nearest function, which says nothing.

## Open questions

- Whether agents then leave gdb alone. Only another field test can say.

## References

- `src/core/crashreport_p.h`, `src/core/elfsymbols.cpp`, `tools/bridge/bridge.cpp`
  (`onDisconnected()`), `tools/cli/stream.cpp` (`closedEarly()`).
