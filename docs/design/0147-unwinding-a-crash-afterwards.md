# 0147: Unwinding a crash afterwards

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Unwind a crash from its record, not in its handler (0147)" (2026-12-22) |
| **Created** | 2026-12-22 |
| **Updated** | 2026-12-22 |
| **Updates** | [0139](0139-saying-that-the-application-crashed.md) (on Linux, the handler unwinds) |
| **Related** | [0016](0016-main-thread-stack-samples.md) (stack samples), [0093](0093-unwinding-a-copy-on-linux.md) (unwinding a copy of the stack) |

## Summary

On Linux, Sonde's handler for a fatal signal unwinds the crashed thread with libgcc's
unwinder, inside the crashed process. That isn't safe there, and it stops at QML's
JIT-compiled code, so a crash in C++ that QML called shows nothing below it. This design
has the handler write down only the registers and the addresses found on the stack. The
program that reads the record unwinds them afterwards, with the reader of unwind tables
that stack samples have used since 0093.

## Motivation

0139's handler calls `backtrace()`. The review of 1.21.0 put a guard around it: a fault in
the unwinder, or two seconds, jumps back out, and the record then has only where the
thread stopped. Three things are left.

- **It stops at JIT-compiled QML.** Reproduced on 2026-12-22 (Debian 13, aarch64, Qt 6.8,
  GCC 14) with a small program without Sonde: a C++ method that JavaScript calls writes
  through a null pointer, and the handler prints `backtrace()`.

  | | Frames from the crash down |
  |---|---|
  | Interpreted | All of them, through the engine, to `callsTheEngine()`, `main()` and `_start` |
  | JIT-compiled (`QV4_JIT_CALL_THRESHOLD=0`) | 7, then the JIT's code, where it ends |

  Qt compiles the functions that are called often, so which of the two a crash gives
  depends on how long the application has run. 0093 found the same for stack samples, and
  fixed it there.
- **It can lose the stack when it matters.** On a stack that a bug overwrote, or when the
  crashed thread holds a lock the unwinder wants, the guard gives up, and the frames that
  could have been read are lost.
- **It delays the application's own handler.** KCrash and the like run up to two seconds
  later when the unwinder hangs, in a process whose unwinder was left in the middle.

0093 already did this for samples: its handler only copies, and Sonde's own code unwinds.

### Goals and non-goals

- **Goal:** on Linux, the crash handler calls only what is async-signal-safe.
- **Goal:** a crash's stack goes through JIT-compiled QML, as a sample's does.
- **Non-goal:** macOS, whose handler reads frame pointers and calls no unwinder, and
  Windows, which has no record.
- **Non-goal:** the other threads' stacks, and local variables. That is a core file's work.

## Prior art

### The MCP specification

0139 checked it on 2026-12-21, and found nothing about a server saying why it can't
serve. This design changes how the frames in that message are found, not the message.
*Nothing to use.*

### Other prior art

- **Sonde's own unwinder** (0093, `src/core/ehunwind.cpp`): unwinds a copy of a stack with
  the modules' `.eh_frame`, and by frame pointers through code that has none. *Used.* It
  reads the tables of the modules loaded in its own process; here they come from the files.
- **[Breakpad](https://chromium.googlesource.com/breakpad/breakpad/+/HEAD/docs/getting_started_with_breakpad.md)**
  does it this way: a minidump holds the threads' stack memory, and another program unwinds
  it, by [unwind tables, then frame pointers, then by scanning the
  stack](https://chromium.googlesource.com/breakpad/breakpad/+/HEAD/docs/stack_walking.md).
  *Used* for the idea. Its handler can also
  [sanitize the stack](https://chromium.googlesource.com/breakpad/breakpad/+/HEAD/src/client/linux/handler/minidump_descriptor.h):
  it overwrites the words that are neither pointers into a mapping nor small integers.
  *Used,* more strictly, in D2.
- **[backtrace()](https://sourceware.org/glibc/manual/latest/html_node/Backtraces.html)** is
  marked "AS-Unsafe init heap dlopen plugin lock" in glibc's manual.
- **[signal-safety(7)](https://man7.org/linux/man-pages/man7/signal-safety.7.html)** lists
  `open()` and `write()`. `process_vm_readv()`, which 0093 copies the stack with, is a system
  call that fails rather than faults on memory that can't be read. *Used.*
- **[libunwind](https://github.com/libunwind/libunwind)** (MIT) unwinds other processes and
  core files, and **[elfutils](https://sourceware.org/elfutils/)** (libraries GPLv2+ or
  LGPLv3+) core files. *Not suitable:* a new dependency for what Sonde's own code does.
- **A small core file for gdb,** as Breakpad's
  [minidump-2-core](https://chromium.googlesource.com/breakpad/breakpad/+/HEAD/src/tools/linux/md2core/minidump-2-core.cc)
  writes. *Not suitable:* it needs gdb, which 0139 set out to do without.
- **[systemd-coredump](https://www.freedesktop.org/software/systemd/man/latest/systemd-coredump.html)**
  keeps core files where it is set up. *Not suitable* to rely on: containers and many
  systems don't have it.

## Decisions

### D1. Where the crashed stack is unwound

- **A (recommended): in the program that reads the record.** The handler writes the
  registers and what it needs of the stack (D2). `sonde` or the bridge unwinds that with
  0093's code, taking the unwind tables from the modules' files. The guard, its timer and
  `siglongjmp()` go. The cost: a module's file that was replaced or deleted since it was
  loaded, as by a rebuild while the application ran, has the wrong tables or none. Its
  frames then go by the frame pointer, or the stack ends there. Today those frames are
  found, though not named.
- B: in the crashed process, on a thread that waits for a crash. The tables in memory are
  always the right ones. But it is one more thread in every application, and it waits for
  any lock the crashed thread holds, such as the heap's, so it needs a time limit too.
- C: leave it as it is. Nothing to build, but a crash under JIT-compiled QML stays cut
  short, and the handler unsafe.

*Decided (2026-12-22):* A, as recommended.

### D2. What of the stack the record holds

A stack holds whatever the application worked on: text, passwords, keys. The record is
readable by its user only, and stays until a new copy starts.

- **A (recommended): only the words that point to code or into the stack itself.**
  Unwinding needs return addresses, saved frame pointers, and nothing else. The handler
  compares each word with the executable mappings, which it writes down anyway, and leaves
  out the rest. The registers are treated the same. The record then has no data of the
  application's, but for a value that happens to look like such an address. The cost: some
  forty more lines in the handler, which has to be simple.
- B: the stack as it is, as a core file has it. The handler is simplest, and the record
  could later show more. But a file with the application's secrets lies in `/tmp`, where
  today there is none.

Either way at most 1 MiB from the stack pointer up, as 0093 copies.

*Decided (2026-12-22):* A, as recommended.

### D3. Which programs unwind it

- **A (recommended): both `sonde` and `sonde-bridge`, and the first to read it writes the
  frames back.** Every message then has its top frames, as now, and a rebuild after the
  first message loses nothing: the frames replace the stack's words in the record. The
  bridge gets 0093's code built in. It still needs only QtCore and QtNetwork.
- B: `sonde` only. The bridge would say the signal and where the thread stopped, and which
  command shows the rest. That is less code in the bridge, but the rough edge behind 0139
  was hit through `sonde-bridge`.

Either way, a bridge in a container that can't see the application's files can't unwind: it
says where the thread stopped, and leaves the record as it is for a reader that can.

*Decided (2026-12-22):* A, as recommended.

### D4. Linux on other processors

0093's unwinder knows x86_64 and aarch64, the two that Sonde is tested on.

- **A (recommended): elsewhere, the record has the signal and where the thread stopped,**
  and no stack. The guard and `backtrace()` go everywhere.
- B: keep the guarded `backtrace()` there. Those platforms lose nothing, but its hardest
  code stays, for processors on which no test runs it.

*Decided (2026-12-22):* A, as recommended.

## Design

**The handler** (`crashrecord.cpp`, Linux) writes, with `open()`, `read()`, `write()` and
`process_vm_readv()` only:

1. the signal, the time, the thread, and where it stopped, as now;
2. `/proc/self/maps`, as now, noting the executable ranges in a table made beforehand;
3. the registers that point to code or into the stack, one line each;
4. the stack, in pieces of 4 KiB from the stack pointer up, until 1 MiB, the end of the
   stack's mapping, or memory that can't be read: a line with the address and the value of
   each word that D2 keeps. On aarch64 a return address may carry a signature, which is
   removed before the word is compared.

Then it goes on as now, to the handler that was there before.

The first line stays `sonde-crash 1`: an older `sonde` skips the lines it doesn't know, and
shows where the thread stopped. A record of 1.21.0, with frames, is read as before.

**The unwinder** (`ehunwind.cpp`) gets its modules from a list instead of from
`dl_iterate_phdr()` directly. For a sample that list is made as now. For a record it is
made from the mappings: each module's file is opened, and its unwind tables are read from
there, with the difference between where they were loaded and where they are now taken into
account. A file whose inode isn't the one in the mapping, or that changed after the crash,
gives no tables. The files are untrusted input to the reader, as the record is: every read
is checked against the file's size.

**The readers** (`crashreport_p.h`) unwind a record that has stack lines and no frames,
then write it again, by a temporary file and a rename, with the frames in place of the
stack. If it can't be written, the message is the same. `sonde symbolize` names the frames
as before.

**The guides:** the agent loop's "The application crashed" says what the record holds, and
when a stack ends early.

### Tests

- A crash in C++ called from JIT-compiled JavaScript has the frames below the JIT's.
- The frames of an ordinary crash are the ones `backtrace()` gives.
- A stack overflow, a stack pointer outside any mapping, and an overwritten stack: each
  leaves a record, and the application's own handler runs.
- A text put on the stack before the crash isn't in the record.
- A module's file replaced since the crash gives no wrong frames.
- A damaged or cut record, and damaged ELF files, don't crash the reader. A fuzz target
  covers both.
- The tests that make the unwinder fault or hang go with the guard.

## Alternatives considered

- **Unwind both ways,** in the handler under the guard, and afterwards if that gave up. It
  keeps the frames of a replaced module, but also everything unsafe, and two answers that
  may differ.
- **0093's unwinder in the handler.** It allocates, and takes the loader's lock.
- **Scanning the stack for return addresses** where neither the tables nor the frame
  pointer help, as Breakpad does. It also finds the addresses of calls long over. It could
  be added later, marked as a guess; the record has what it needs.

## Implementation notes

"Unwind a crash from its record, not in its handler (0147)" (2026-12-22):

- **The unwinder is in a header,** `ehframe_p.h`, since the bridge doesn't link
  `Sonde::Core`. `ehunwind.cpp` keeps what lists the modules of its own process, and
  `crashunwind_p.h` reads those of the crashed one from their files.
- **A module's tables are read only from `.eh_frame_hdr` on,** or from `.eh_frame` if that
  comes first, to the end of their segment, not the constants before them. Which file
  offset the crashed code was at gives where the module was loaded.
- **"Changed after the crash" goes by the file's status change time,** not its modification
  time, which a copy may keep. Both are compared in whole seconds, so a file written in
  place in the second of the crash isn't noticed.
- **The stack ends at the code of a file that was replaced or isn't here,** where D1 let it
  go on by the frame pointer. The test with a replaced file, built with optimisation,
  gave a wrong frame that way: such code may use the register for something else, and on
  aarch64 it doesn't give the caller's stack pointer.
- **A record ends with `end 1`.** One without it was cut short: it is unwound as far as it
  goes, and isn't written again.
- **A call of something that isn't code,** such as a null function, has no tables for where
  the thread stopped, and the frame pointer is still the caller's, so unwinding on from
  there leaves the caller out. The return address is taken from the link register or the
  top of the stack instead.
- **After an overflow** the stack pointer may be below the stack. The stack is then read
  from its first page that can be.
- **Qt's JIT keeps its code in a memory file** (`/memfd:JITCode:QtQml`) that `/proc` lists
  like any other. It is taken for code without tables, not for a file that is missing.
- **A return address of 0 now ends the stack as lost,** not as its outermost frame: what the
  record leaves out reads as 0.
- **The handler takes about 3 ms** more than none for a stack overflow, in a debug build on
  arm64: 1 MiB of stack, 10,349 words kept, 404 kB. For an ordinary crash, with 147 words,
  the difference is lost in the noise.
- **`fuzz_crash_record`** found nothing in 3.4 million runs. The fuzzers hadn't built for
  twelve days, which is in [the rough edges](../rough-edges.md).

## Open questions

None. How long the handler takes on a deep stack is in the implementation notes.

## References

- 0139's implementation notes, "Unwinding on Linux is guarded".
- `src/core/crashrecord.cpp`, `src/core/ehunwind.cpp`, `src/core/crashreport_p.h`.
