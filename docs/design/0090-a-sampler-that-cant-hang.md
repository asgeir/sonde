# 0090: A stack sampler that can't hang the application

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-22 |
| **Implemented in** | "A stack sampler that can't hang the application (0090 phase 1), and a sonde view fix" (2026-12-10), "Unwind a copy of the stack on Windows (0090 phase 2)" (2026-12-10) |
| **Updated by** | [0093](0093-unwinding-a-copy-on-linux.md) (Linux unwinds a copy) |
| **Related** | [0016](0016-main-thread-stack-samples.md) (stack samples), [0061](0061-stalls-while-they-last-and-every-thread.md) (every thread, late signals), [0080](0080-what-a-stall-was.md) (a stall's level), [0085](0085-folding-qt-and-sonde-frames.md) (naming) |

## Summary

The repository review of 2026-12-07 found six problems in `src/core/stackcapture.cpp`,
the code that reads another thread's stack. Two could, in the worst case, leave the
application's main thread stopped for good:

- on Windows, the sampler unwinds while the thread is suspended;
- on Linux, the signal handler calls `backtrace()`.

None of the six has been seen to happen. Four are certain from the code. The two
deadlocks depend on what the interrupted thread holds, and are plausible, not shown.
This document fixes the four certain ones directly. For the deadlocks, Windows moves
the unwinding out of the suspension. Linux keeps `backtrace()` but bounds every wait,
and stops sampling, saying why, if a handler never finishes.

## Motivation

Stack samples are taken when the application is already in trouble (a stall, 0016 and
0061). A sampler that makes that worse, by freezing the thread for good or by naming the
wrong thread, is worse than none. The findings, checked against today's code:

| # | Finding | Where | Verdict |
|---|---|---|---|
| 16 | Windows unwinds with `RtlLookupFunctionEntry` and `RtlVirtualUnwind` while the target is suspended. If the target holds a lock those take (the dynamic function table's, for code registered at run time), the sampler waits for a thread it has suspended, and neither ever runs again | `suspendAndUnwind` | Plausible: which locks those functions take isn't documented |
| 17a | The Linux handler calls `backtrace()`, which isn't async-signal-safe. Interrupted while it holds a lock the unwinder takes (for example during a C++ throw), the thread deadlocks on itself | `onSampleSignal` | Plausible: depends on libgcc's version |
| 17b | After a timeout, if the handler has just claimed the request, the sampler waits for it with no limit (`sem_wait`). A handler that never finishes hangs the sampler thread too | `requestSample` | Certain |
| 27 | A late signal can pass the thread check for the old request, then claim a new request for another thread: one thread's stack is reported under another's name. The handler checks the thread, then the state, in two steps, and an abandoned request leaves the state `Abandoned` until the next one stores its thread | `onSampleSignal`, `requestSample` | Certain; the window is narrow |
| 36 | The timeout is an absolute `CLOCK_REALTIME` deadline (`sem_timedwait`): a clock step back makes the wait longer by the step, and a step forward ends it early | `requestSample` | Certain |
| 25 | Naming reads a module's headers (Mach-O load commands, the PE debug directory) after `dladdr()` or `GetModuleHandleEx(..._UNCHANGED_REFCOUNT)`, without holding the module. One unloaded in between is read after it is gone | `moduleFacts`, `functionStart` on macOS and Windows | Certain; Linux reads its build ID inside `dl_iterate_phdr`, under the loader's lock, and is safe |
| 26 | DbgHelp is initialised on the process's own handle (`SymInitializeW(GetCurrentProcess(), nullptr, TRUE)`). An application, or a crash reporter in it, that uses DbgHelp too shares that session: whichever initialises second fails or changes the other's options, and DbgHelp isn't thread-safe | `dbgHelpReady` | Certain that it is shared; harm depends on the application |

## The MCP specification

Not applicable: this is how Sonde reads its own process's stacks, which MCP doesn't
cover. No MCP feature or SEP targets it.

## Design

### Linux: one atomic word, a monotonic clock, and bounded waits

- **The request is one word.** `g_state` and `g_requestTid` become one
  `std::atomic<quint64>`: the thread's id and the state together. The handler claims the
  request with one compare-and-swap of `{Requested, its own tid}` to
  `{Writing, its own tid}`, so a late signal on another thread can't match. Every
  request ends by putting the word back to `Idle`, abandoned ones included.
  `std::atomic<quint64>` is lock-free on x86_64 and arm64, so the handler may use it;
  a `static_assert` says so.
- **An eventfd, not a semaphore.** The handler writes to an eventfd (`write()` is
  async-signal-safe), and the sampler waits with `poll()`. `poll()`'s timeout is
  relative, and measured on a monotonic clock, so a clock step changes nothing. The
  sampler recomputes what is left with `std::chrono::steady_clock` after an `EINTR`.
  `sem_clockwait()` would do too, but it needs glibc 2.30, and Sonde names no
  minimum glibc.
- **Every wait is bounded.** When the timeout ends just after the handler has claimed the
  request, the sampler waits once more, for a short grace period (100 ms). If the
  handler still hasn't finished, it is stuck, so the thread it interrupted is stuck too.
  Sampling then stops for the rest of the process: the buffer is the stuck handler's,
  and is never read or reused. The stall's event says why: "the sampled thread stopped
  inside Sonde's signal handler; stack samples are off until the application restarts".
- **`backtrace()` stays in the handler.** The alternative is to copy the stack and
  registers in the handler, which is async-signal-safe, and unwind the copy outside it.
  That needs an unwinder that reads a copy: libunwind's remote mode, or Sonde's own
  reader of DWARF call-frame information. It is a new dependency or a large piece of
  code, for a deadlock not yet seen. The bounded waits mean the sampler never hangs,
  and the event says when the application has. Phase 1 checks how likely the deadlock
  is: the locks `_Unwind_Find_FDE` takes in the libgcc of Ubuntu 24.04 and Debian 12,
  the distributions CI and the Docker test use (the Docker image turned out to be Debian 13, not 12). It records the answer in this document.
  If a non-recursive lock remains on the common path, the copy-and-unwind design is
  proposed separately.

### Windows: copy the stack while suspended, unwind after resuming

While the thread is suspended, the sampler only:

- reads its registers;
- copies its stack from the stack pointer to the top, into a buffer allocated before
  `SuspendThread`, capped at 1 MiB (the default stack size);
- resumes it.

Only then does it unwind, on the copy:

- it points `Rsp` and `Rbp` into the copy;
- it rewrites the copy's words that point into the original stack, by the copy's
  offset, so frames that saved a frame pointer unwind within the copy;
- it reads leaf functions' return addresses from the copy.

`RtlLookupFunctionEntry` and `RtlVirtualUnwind` then run with every thread running, so a
lock they take is released in time. Chromium's sampling profiler works the same way.
I haven't read its code for this design, so that is what I recall, not a source.

A sample keeps at most 64 frames (`RawStack::kCapacity`), which rarely span 1 MiB. A
frame beyond the copy ends the sample, as a frame outside the stack's bounds does today.

### macOS and Windows: hold a module while reading it

- **Windows:** `GetModuleHandleExW` without `..._UNCHANGED_REFCOUNT`, so it takes a
  reference, and `FreeLibrary` once the headers are read.
- **macOS:** `dlopen(path, RTLD_NOLOAD)` holds the image if it is still loaded, and
  `dlclose` releases it. If it is no longer loaded, the frame keeps its address and
  module offset, without a name.
- **Linux:** unchanged; it reads inside `dl_iterate_phdr`.

A module unloaded since the sample was taken, with another loaded at the same address,
would still get the other's names. Today's code has the same hole. Closing it would mean
recording each module's identity at capture time, in the thread that is stopped, which
is the opposite of what this document is for. It stays a known limit, written in
[tools.md](../guide/tools.md).

### Windows: a DbgHelp session of Sonde's own

`SymInitializeW` takes any unique value as the session's handle when it isn't asked to
load the process's modules itself. Sonde therefore duplicates the process handle,
initialises DbgHelp with the duplicate (`fInvadeProcess` false), and loads each module's
symbols when a frame first needs them (`SymLoadModuleExW`). That makes Sonde's session
separate from any the application has.

DbgHelp's functions are still not thread-safe across sessions. An application that calls
DbgHelp on another thread while Sonde names frames is not protected. Crash reporters
call it when the process is crashing, when sampling no longer matters. The limit is
written in [tools.md](../guide/tools.md).

### Tests

- **Linux:** a unit test drives the request word through its states with a fake handler
  call, including a late claim by another thread. Another stops a thread inside the
  handler's grace period, which a test hook makes long, and checks that the sampler
  returns and sampling is then off.
- **Windows:** the existing stack-sample tests run unchanged, so the copied unwind must
  give the same frames as today's. One test samples a thread in a deep recursion and
  checks that it still gets 64 frames.
- **macOS:** naming a frame in a plugin that has been unloaded gives an address, not a
  crash (`QPluginLoader` or `dlopen`/`dlclose` of a test library).

No test steps the clock: that needs privileges a test shouldn't have. The eventfd wait
uses no wall clock at all, which a reader can check.

### Phases

1. Linux: the request word, the eventfd, the bounded waits, and the libgcc check.
   macOS: module pinning.
2. Windows: the copied unwind, module pinning, and DbgHelp's own session. Checked in CI
   and by the Windows tests, since this machine has no Windows.

## Alternatives considered

- **Copy and unwind outside the handler on Linux now.** See above: a new dependency or
  a DWARF reader, for a deadlock not seen. It stays the next step if phase 1's check
  finds a lock on the common path.
- **Frame pointers on Linux.** 0016 tried them: they stop inside Qt, which is built
  without them.
- **Keep unwinding while suspended on Windows, with a watchdog.** Nothing can break the
  deadlock from outside: the thread holding the lock is the suspended one, and resuming
  it means the sampler isn't stuck. A watchdog thread could resume it, but then the
  sampler is inside `RtlVirtualUnwind` with the thread running. That reads a moving
  stack, the race the suspension was for.
- **`sem_clockwait()`.** Fine where glibc is 2.30 or newer; the eventfd works everywhere.
- **Stop using DbgHelp.** No other API reads PDBs in-process.

## Decisions

All accepted on 2026-12-09, as proposed:

1. **Linux keeps `backtrace()` in the handler,** with every wait bounded, and sampling
   stopped (and said) if a handler never finishes. Phase 1 checks libgcc's locks.
2. **The request is one atomic word** of state and thread id, and every request ends
   `Idle`.
3. **An eventfd and `poll()`,** not `sem_timedwait` on the wall clock.
4. **Windows copies the stack while suspended and unwinds after resuming,** with the
   copy capped at 1 MiB.
5. **Modules are held while their headers are read** on macOS and Windows; an address
   reused by another module stays a known limit.
6. **DbgHelp gets a session of its own,** under a duplicated handle; concurrent use by
   the application stays a documented limit.
7. **Two phases:** Linux and macOS first, then Windows.

## Implementation notes

Phase 1, 2026-12-09.

- **libgcc's locks** (decision 1). Read from the `releases/gcc-12` and `releases/gcc-14`
  branches of GCC's sources, and glibc's `elf/dl-iteratephdr.c`; not the exact package
  revisions the distributions ship:
  - **No frames registered at run time** (the common path): `_Unwind_Find_FDE` takes no
    libgcc lock in either version. It checks a flag (GCC 12) or an empty b-tree (GCC 14)
    without locking, then walks the loaded objects with `dl_iterate_phdr`, which takes
    glibc's `dl_load_write_lock`. That lock is recursive, so a handler on the thread that
    holds it doesn't deadlock. It can read the loader's list mid-update if the thread was
    inside `dlopen`, which is unsafe but not a hang.
  - **Frames registered at run time** (`__register_frame_info`, as JITs use): GCC 12
    takes a non-recursive `object_mutex` on every lookup. A signal during a throw or a
    registration deadlocks the handler. GCC 14's lookup is lock-free, but takes
    `object_mutex` on the first unwind through a registered object, and spins while a
    writer holds a node lock. Both can hang the handler.

  So the bounded waits cover the case that remains, and `backtrace()` stays. Whether
  Qt's QML JIT registers frames on Linux wasn't checked: if it does, QML applications are
  in the second case, and copy-and-unwind becomes worth a design.
- **Who registers frames** (checked 2026-12-10, on Debian 13, aarch64, Qt 6.8.2, Mesa 25.0
  with LLVM 19, GCC 14's libgcc):
  - **Qt's QML JIT doesn't.** `libQt6Qml` imports no `__register_frame*`, and its Unix
    function table (`qv4functiontable_unix.cpp`, the same on 6.8 and `dev`) only writes a
    perf map when `QV4_PROFILE_WRITE_PERF_MAP` is set. Only 64-bit Windows registers
    JIT code (`RtlAddFunctionTable`). Unwinding stops at a JIT frame, with no FDE: a
    shorter stack, not a hang.
  - **Mesa's llvmpipe does.** An interposer on `__register_frame*` around a surfaceless
    EGL context saw `libLLVM` call `__register_frame` once for each shader it compiled:
    three for one triangle, none at context creation. So a Qt Quick application on
    software OpenGL (VMs, containers, CI, boards without a GPU) is in the second case
    above from its first frame on. A signal that lands while the sampled thread is
    inside a registration, which is while it compiles a shader, leaves the handler
    waiting on a lock its own thread holds: sampling stops, as designed, and that thread
    stays stuck. Not reproduced as a hang; the window is short, and largest while shaders
    compile at start-up. Logged in [rough-edges.md](../rough-edges.md).
- **The request word.** `g_request` holds the state in its low byte and the thread's id
  above it. The `Abandoned` state is gone: a request given up goes back to `Idle`, which
  no late signal can claim.
- **The eventfd** is created once, non-blocking, in `prepare()`. Each request first
  drains it.
- **A stuck handler.** After the timeout and a 100 ms grace period, sampling stops for
  the process. `StackCapture::stopped()` gives the reason, and `app_status` reports
  `stackSamples` off with it. The main thread's sampler doesn't put the reason in the
  stall's event, as the design said; `app_status` is where the reason is shown.
- **macOS** holds an image with `dlopen(path, RTLD_NOLOAD)` while reading its load
  commands or a symbol's name, and checks that the address is still in it. The main
  executable is never unloaded, and isn't reopened.
- **Tests.** `StackCaptureLinux.AStuckHandlerStopsSamplingInsteadOfHanging` holds the
  handler with a test hook. `ASignalToAnotherThreadIsIgnored` signals one thread
  repeatedly while a request for another waits. Both pass on Debian 13 (GCC 14.2, glibc
  2.41), in both threading modes. There is no macOS test for an unloaded image: once an
  image is gone, `dladdr()` already finds nothing, so the old code passes too. The race
  is between `dladdr()` and the read, which a test can't hit on demand.

Phase 2 (Windows), 2026-12-10. Written on macOS, so it was compiled and run only by CI's
Windows job.

- **Registers, not words, are moved into the copy.** The design rewrote every word of the
  copy that points into the original stack. Instead, after each unwinding step, the
  sampler moves each register that points into the original stack (`Rsp`, `Rbp`, and the
  other non-volatile registers, which a step restores from the stack) into the copy.
  The unwinder reads memory only through those registers, so that is enough. It also
  costs nothing per word, and never changes data that only looks like a stack address.
- **The copy's end.** The buffer has 64 KiB of slack past the 1 MiB copy. When the copy
  doesn't reach the stack's top, unwinding stops 64 KiB before its end, so a frame cut
  off by the copy is never read past the buffer.
- **Modules are held while unwinding,** too: `GetModuleHandleExW` takes a reference to the
  module of each frame before `RtlLookupFunctionEntry`, and `FreeLibrary` drops it after
  `RtlVirtualUnwind`. The thread is running by then, so its module could otherwise be
  unloaded between the two.
- **DbgHelp's session.** `SymSetOptions` is global to DbgHelp, not per session, so
  Sonde's options still apply to the application's session. They were applied before this
  change too. A module loaded again at the same base from another file is unloaded from
  the session and loaded again.
- **Test.** `StackCaptureOther.ADeepStackGivesAFullSample` samples a thread 200 calls
  deep and expects 64 frames. It runs on macOS too, where it checks the test itself.

## References

- `src/core/stackcapture.cpp`, `src/core/stackcapture_p.h`, `src/core/stacksampler.cpp`
- The repository review of 2026-12-07, findings 16, 17, 25, 26, 27 and 36
- `eventfd(2)`, `poll(2)`, `signal-safety(7)`; `SymInitializeW`, `SymLoadModuleExW`,
  `GetModuleHandleExW` (Microsoft's documentation)
