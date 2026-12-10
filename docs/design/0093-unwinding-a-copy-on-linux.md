# 0093: Unwinding a copy of the stack on Linux

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-10 |
| **Updated** | 2026-12-10 |
| **Implemented in** | "Unwind a copy of the stack on Linux (0093)" (2026-12-10) |
| **Updates** | [0090](0090-a-sampler-that-cant-hang.md) (Linux keeps `backtrace()` in the handler) |
| **Related** | [0016](0016-main-thread-stack-samples.md) (stack samples), [0061](0061-stalls-while-they-last-and-every-thread.md) (every thread), [0085](0085-folding-qt-and-sonde-frames.md) (naming) |

## Summary

On Linux, Sonde's stack sampler unwinds inside a signal handler, with `backtrace()`.
Design 0090 kept that, because on the common path libgcc's unwinder takes no lock that
can deadlock. It said that if a non-recursive lock turned up on a common path, a
copy-and-unwind design would follow. It has: Mesa's llvmpipe registers its JIT code with
libgcc, once per shader, so every Qt Quick application on software OpenGL is on the
dangerous path. A reproduction shows the result: a sample taken while the thread
registers frames hangs that thread for good, or crashes the process, within tens of
samples. This document moves the unwinding out of the signal handler, as 0090 phase 2
did on Windows. The handler only copies the registers and the stack; the sampler unwinds
the copy afterwards, with a reader of DWARF call-frame information of Sonde's own, and
never calls libgcc. Frames with no unwind information, such as JIT code, are followed
by their frame pointer. That also lets samples reach past Qt's QML JIT, where
`backtrace()` stops today.

## Motivation

### What was found

0090's implementation notes left one question open: does anything in a Qt application
register frames with libgcc at run time? Checked on 2026-12-10 (Debian 13, aarch64,
Qt 6.8.2, Mesa 25.0 with LLVM 19, GCC 14's libgcc), with an interposer on
`__register_frame*`:

- **Qt's QML JIT registers none on Linux.** `libQt6Qml` imports no `__register_frame*`,
  and its Unix function table (`qv4functiontable_unix.cpp`, the same on 6.8 and `dev`)
  only writes a perf map. Only 64-bit Windows registers JIT code.
- **Mesa's llvmpipe does,** once for each shader it compiles: three calls from
  `libLLVM` to draw one triangle through a surfaceless EGL context. Software OpenGL is
  what Qt Quick gets in VMs, containers, CI and on boards without a GPU.

### What it does

A small program reproduced it; it becomes the first test, below. One
thread registers and unregisters a copy of the program's `.eh_frame` in a loop, as
llvmpipe does per shader. The main thread signals it, and the handler calls
`backtrace()`, as Sonde's does:

| Run | Result |
|---|---|
| Registration loop alone, no signals | 27 million registrations in 5 s, three runs, no fault |
| With samples, run 1 | `SIGILL`: libgcc's assertion, reading its table mid-update |
| With samples, run 2 | The handler never returned, at sample 7 |
| With samples, run 3 | The handler never returned, at sample 29 |

0090 bounds the sampler's wait, so Sonde turns sampling off and says why. But the thread
the handler interrupted stays stuck, and a crash takes the application with it. The
loop is the worst case: llvmpipe registers only while it compiles shaders, which is
mostly at start-up and when a scene first shows. That is also when stalls are likeliest
to be sampled.

### Goals and non-goals

- **Goal:** the signal handler does only what is async-signal-safe: no unwinder, no
  allocation, no lock.
- **Goal:** samples at least as deep as today's, and deeper through JIT code.
- **Non-goal:** macOS, whose sampler suspends the thread and reads frame pointers (no
  unwinder), and Windows, done in 0090.
- **Non-goal:** naming frames, which is unchanged (0085).

## The MCP specification

Not applicable: this is how Sonde reads its own process's stacks, which MCP doesn't
cover. No MCP feature or SEP targets it (as for 0090).

## Design

### In the handler: registers and a copy of the stack

The handler claims the request as today (0090's one-word request), then:

- copies the interrupted registers from its `ucontext_t`: on x86_64, the 16
  general-purpose registers and `rip`; on aarch64, `x0`-`x30`, `sp` and `pc`;
- copies the stack, from the interrupted stack pointer up to the thread's stack top, at
  most 1 MiB, into a buffer allocated once, before the first request, with a plain
  loop, so the handler calls no library function for it;
- marks the request done and writes the eventfd, as today.

The sampler learns the thread's stack bounds before it sends the signal, with
`pthread_getattr_np()` on the target, and puts them in the request. The handler clamps
the copy to them, so it never reads past the top of the stack.

A thread's stack holds at most 64 sampled frames (`RawStack::kCapacity`); 1 MiB covers
them in practice, as on Windows. A frame beyond the copy ends the sample.

### On the sampler's thread: Sonde's own reader of `.eh_frame`

Once the thread runs again, the sampler unwinds the copy:

- **Finding a frame's unwind information:** from the modules' `.eh_frame_hdr` sorted
  tables, found with `dl_iterate_phdr()` as the naming code does today. Not
  `_Unwind_Find_FDE()`: it takes libgcc's lock, which a stalled thread may hold, and
  would block the sampler instead.
- **Reading it:** the CIE and FDE, and the call-frame instructions GCC and Clang emit
  for x86_64 and aarch64: the `DW_CFA_def_cfa*`, `offset*`, `restore*`, `same_value`,
  `register`, `remember_state`/`restore_state`, `advance_loc*` and `nop` families, and
  `DW_CFA_AARCH64_negate_ra_state` (return addresses signed with pointer
  authentication have their signature removed). A rule that needs a DWARF expression
  (`DW_CFA_*expression`, used by signal trampolines) ends the sample there.
- **Reading the stack:** every read of the stack goes through the copy, translating an
  address in the original stack to its place in the copy. A read outside the copy ends
  the sample; nothing outside the copy and the modules' own unwind tables is read.
- **A frame with no unwind information** (JIT code, which is in no module): follow the
  frame pointer, if it points into the copy and above the current frame. Qt's JIT sets
  up a standard frame on both architectures (`push rbp; mov rbp, rsp` on x86_64, the
  `fp, lr` pair on aarch64), so a sample continues past JIT'd QML into the C++ that
  called it. Otherwise the sample ends there, as `backtrace()` does today.

### Where it applies

Linux on x86_64 and aarch64, the two architectures Sonde is tested on. Other Linux
architectures keep `backtrace()` in the handler, with 0090's bounded waits, and
`tools.md` says so.

### What stays

- 0090's request word, eventfd and bounded waits. A handler that copies can't get stuck
  on a lock, but the wait stays bounded anyway.
- The test hook that holds a handler (`g_holdForTest`), and the "stuck handler" path.
- Naming, folding (0085) and the event's shape.

### Tests

- **The reproduction:** a thread registers and unregisters frames in a loop while it is
  sampled many times. On today's code it hangs or crashes within seconds; it must pass
  with every sample taken.
- **The same frames as `backtrace()`:** a thread stops at a known point in deep,
  optimised C++ code with many callee-saved registers, and both its own `backtrace()`
  and a sample of it are taken; the frames must match.
- **Past the QML JIT:** a sample of a thread running JIT'd JavaScript (with
  `QV4_JIT_CALL_THRESHOLD=0`) reaches the C++ frames below it.
- **A copy that is nonsense** (random words, a stack pointer at the edge) ends the
  sample without a crash.

All on Debian 13 in Docker (aarch64) and Ubuntu 24.04 in CI (x86_64), in both threading
modes.

## Alternatives considered

- **Keep `backtrace()` and skip a sample while the thread is inside libgcc,** by
  exporting Sonde's own `__register_frame*` and `_Unwind_Find_FDE` that set a
  per-thread flag and call libgcc's. libgcc calls `_Unwind_Find_FDE` through its PLT,
  so this would work with a shared libgcc. But Sonde would replace libgcc's symbols in
  every application that embeds it, it can't with `-static-libgcc`, and it covers only
  the locks it knows of.
- **Frame pointers only, in the handler.** Async-signal-safe and short, but, as the
  existing code says, frame pointers stop inside Qt's own binaries, which aren't built
  to keep them everywhere.
- **libunwind's remote mode** reads a copy through callbacks. A new dependency on every
  Linux build, and its lookup doesn't see frames registered with libgcc, so it wouldn't
  reach further than Sonde's own reader.
- **elfutils' `libdw`.** Larger, and pulls in more of elfutils.
- **`_Unwind_Find_FDE` on the sampler's thread,** to find unwind information, including
  for registered JIT code. Outside a signal handler its lock is an ordinary wait, but a
  stalled thread holding it would block the sampler, and llvmpipe's frames are rarely
  the ones a stall needs.
- **Leave it, and document it.** A crash or a hung thread from a diagnostic tool, in a
  common set-up, is worse than no samples.

## Implementation notes

"Unwind a copy of the stack on Linux (0093)" (2026-12-10):

- **The copy is made with `process_vm_readv()`, not a loop within known bounds.** The
  sampler knows a thread other than the target only by its id, and
  `pthread_getattr_np()` needs a `pthread_t`. The system call, on the process itself,
  copies from the stack pointer up and stops at the first page that can't be read
  (checked: two readable pages before a `PROT_NONE` one give two pages), so the handler
  needs no bounds and can't fault. `prepare()` tries it once; where a seccomp filter
  forbids it, the handler calls `backtrace()` as before, and `tools.md` says so.
- **The unwinding holds the loader's lock.** It runs inside a `dl_iterate_phdr()`
  callback, so no module is unloaded while its tables are read. The list of modules is
  kept between samples, and made again when the loader's counters (`dlpi_adds`,
  `dlpi_subs`) move.
- **Frame for frame, the same as `backtrace()`.** A thread 20 calls deep takes its own
  `backtrace()` and waits; a sample of it ends with exactly those return addresses.
- **Past the JIT, checked.** On the old code a sample of a thread in JIT-compiled
  JavaScript was one frame, the JIT's; now it reaches `QJSEngine::evaluate()`.
- **The reproduction needed one FDE, not a whole `.eh_frame`.** Registering all of the
  test program's unwind information spends nearly all of each registration walking
  thousands of entries outside libgcc's lock, and 2,000 samples on the old code all
  completed. Registering one CIE and FDE, as a JIT does for a function, failed on the old
  code three times in three, each within 2 s, once with a `SIGILL` from libgcc's
  assertion.
- **A test of this kind needs care with incremental builds.** The old code was checked
  by building a copy of the tree with the old `stackcapture.cpp`; ninja compares times,
  so switching trees without touching the file silently built the new code, which made
  the JIT test look as if the old code passed it.

## Decisions

All accepted on 2026-12-10, as proposed:

1. **Copy in the handler, unwind afterwards,** on Linux x86_64 and aarch64; other
   architectures keep `backtrace()`.
2. **Sonde's own `.eh_frame` reader**, with lookup through `.eh_frame_hdr` and no
   libgcc call.
3. **Follow the frame pointer through frames with no unwind information.**
4. **Copy at most 1 MiB,** as on Windows.
5. **One phase, in 1.15.0,** before the release review.

## References

- `src/core/stackcapture.cpp`: the Linux handler, `requestSample()`.
- [0090](0090-a-sampler-that-cant-hang.md): the request word, the bounded waits, and the
  Windows copy-and-unwind this follows.
- [tools.md](../guide/tools.md): the paragraph on Linux stack samples.
- [rough-edges.md](../rough-edges.md): the open entry this closes.
