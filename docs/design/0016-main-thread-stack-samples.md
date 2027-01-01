# 0016: Main-thread stack samples

| | |
|---|---|
| **Status** | Accepted (phase 1 implemented, released in 1.1.0; phase 2 to do) |
| **Created** | 2026-11-29 |
| **Updated** | 2026-12-23 |
| **Updates** | [0015](0015-threaded-transport.md) (takes over its phase 6) |
| **Updated by** | [0044](0044-an-arming-that-lasts.md) (an arming covers every stall until it runs out), [0061](0061-stalls-while-they-last-and-every-thread.md) (every thread, and stalls while they last), [0135](0135-stack-samples-a-debugger-lets-through.md) (a signal debuggers pass through), [0150](0150-the-code-behind-an-event.md) (names on Linux), [0190](0190-a-stall-soon-after-another-is-sampled.md) (a stall soon after another) |
| **Related** | [0013](0013-models-state-and-layout.md) (the `stalls` source), [0023](0023-qml-template-library.md) (finding the project directory), [0027](0027-tool-names-and-token-cost.md) (tool names), [0031](0031-public-api-for-1-0.md) (the 1.x API rules) |

## Summary

When the main thread is blocked, Sonde can say *that* it is blocked, and for
how long ([0015](0015-threaded-transport.md)), but not *where*. This
document proposes that while the main thread is stalled, a small thread of
Sonde's takes samples of its call stack, and the `stalls` event that reports
the stall carries them. It works in both threading modes, is on by default
while the server listens, and is easy to turn off. An agent that expects a
freeze can arm sampling beforehand for a closer look. Frames are named only
from sources that can't be wrong; the rest are given as module and offset,
for `sonde` to name. A second phase adds symbol files in Breakpad's format,
so the application's own frames are named, with file and line, on every
platform.

A spike answered the draft's questions before this design
([The questions, and what the spike found](#the-questions-and-what-the-spike-found)).

## Motivation

"The main thread has been blocked for 4.2 s" tells an agent there is a
freeze. "It is in `QNetworkReply::waitForReadyRead` called from
`ExportDialog::accept`" tells it the cause. Today a developer finds that by
attaching a debugger and pausing the process. An agent can't do that, and
attaching a debugger to a debug build in a container, or on a remote
machine, isn't trivial for a person either.

Most freezes are short: half a second to a few seconds. An agent usually
learns about one afterwards, from the `stalls` event, when it's too late to
ask where the thread was. So the samples have to be taken during the stall,
without anyone asking, and arrive with the event.

Goals:
- the main thread's stack while it is blocked, with names where they are
  certain, and module and offset everywhere;
- Linux, macOS and Windows, the platforms Sonde is tested on;
- both threading modes;
- safe: taking a sample must never crash, deadlock or corrupt the
  application, even if that means giving no sample.

Non-goals:
- a profiler: nothing is sampled while the main thread is responsive;
- the stacks of other threads;
- downloading symbols, or naming Qt's frames without Qt's debug information.

## Design

### When samples are taken

`StallEventSource` already measures, on the main thread, how late its timer
is, and reports a stall once the thread is back. It gets a **sampler**: a
small thread of its own, started while the server listens, that watches the
source's tick through an atomic.

- When the main thread has been unresponsive for the source's threshold
  (250 ms with the standard tools), the sampler takes a sample. It takes
  another every second while the stall lasts, up to 10 per stall.
- When the stall ends, the `stalls` event carries the samples, with when
  each was taken. Identical samples mean stuck; different ones mean slow but
  moving.
- `app_status` shows the samples of the stall in progress, when it can
  answer during one (WorkerThread mode).
- Nothing is sampled while the main thread is responsive.

Because the sampler belongs to the stall source and not to the server's
threading, it works in ServerThread mode too. Nothing can answer during a
freeze in that mode, but the event afterwards still says where the main
thread was.

### Arming sampling for an expected stall

A tool, `app_stall_arm` (the name follows [0027](0027-tool-names-and-token-cost.md); open
to a better one), sets sampling up for the next stall, or for a stated time:

| Argument | Default | |
|----------|---------|---|
| `thresholdMs` | 100 | Sample stalls from this long, below the source's threshold |
| `intervalMs` | 100 | Time between samples |
| `maxSamples` | 50 | The cap for this stall |
| `forMs` | 60000 | Give up after this long without a stall (at most 60 s) |

It ends after the next stall or the time limit, whichever comes first, and
the defaults apply again. Twenty samples across a 2-second freeze show where
the time goes, not only where it ended up. The agent's loop is the one
`event_wait` already has: arm, act (`input_click` on Export), `event_wait`
on `stalls`, read the samples.

Arming in C++, just before a call known to be slow, is a possible
follow-up, left out of the first version.

### Turning it off

Using Sonde is the opt-in: it is a debug tool, and its server only listens
when the user or the application says so. Sonde's side of that contract is
to make it easy to tell it to stay out of the way. So sampling is **on by
default, on every platform**, and:

- **the user** turns it off with `SONDE_STACK_SAMPLES=off`;
- **the application** turns it off with
  `Server::setStackSampling(StackSampling::Off)`, the other value being
  `StackSampling::DuringStalls` (an enum, not a bool, as 0031 asks). This is
  for an application that has code which mishandles EINTR (see below), or
  uses the signal itself;
- **off means off:** `app_stall_arm` is refused with the reason, so the
  application's choice wins over a client's request;
- **`app_status` says** whether sampling is on, and why not if it is off.

### How a sample is taken

| | Method |
|---|---|
| macOS | Suspend the thread (`thread_suspend`), read its registers, walk the frame pointers within the thread's stack bounds, resume |
| Linux | Send a real-time signal to the thread; the handler records the stack with `backtrace()` into a buffer allocated beforehand, and hands it back through an atomic state |
| Windows | Suspend the thread, read its registers, unwind with `RtlLookupFunctionEntry` and `RtlVirtualUnwind`, resume |

The rules that keep it safe, from the spike:

- **Between suspend and resume, or in the signal handler, run only code
  that doesn't allocate, takes no lock and is not instrumented by a
  sanitizer** (`no_sanitize("thread")` and the like). Under TSan, an
  instrumented access while the target was suspended inside TSan's runtime
  deadlocked.
- **Read only the target's own stack,** within its bounds, so a bad frame
  pointer ends the walk instead of faulting.
- **Linux uses the unwind tables (`backtrace()`), not frame pointers:** Qt's
  own binaries are built without them, and a frame-pointer walk stops
  inside Qt. `backtrace()` is called once when sampling starts, so that its
  first call, which loads `libgcc_s` and allocates, never happens in the
  handler.
- **A sampler that gives up waiting never reads a half-written sample:** the
  handler claims the request with a compare-and-swap, and a request the
  sampler abandoned is ignored.
- **Mask pointer-authentication bits** from return addresses on arm64.
- **The Linux signal** is a real-time signal, `SIGRTMIN + 3` unless
  `SONDE_STACK_SAMPLES_SIGNAL` names another. The handler is installed when
  sampling starts. If the application already has a handler on that signal,
  Sonde leaves it alone, turns sampling off, and says so in a warning and in
  `app_status`.

**What it costs the application.** On macOS and Windows, nothing it can
see. On Linux, the signal makes a blocking call that the kernel doesn't
restart, such as `poll()` or `nanosleep()`, return early with EINTR. Qt's
own waits retry correctly; other code might not. It happens only to a
thread already stalled past the threshold, at most 10 times per stall by
default. The documentation says so, next to how to turn sampling off.

### What a sample looks like

Two forms, as other tools have: compact text for the model, and full data
in the event's data and `structuredContent`.

```
warning stalls: The main thread was blocked for about 1840 ms; 3 stack samples:
  at 600 ms:
    QBasicMutex::lockInternal()                      QtCore
    appWaitForExportLock(QMutex&)                    myapp  exporter.cpp:88
    ExportDialog::accept()                           myapp  exportdialog.cpp:41
    ... 14 frames of Qt's event loop, down to main
  at 1100 ms, at 1600 ms: the same
```

- Frames of the signal handler, the kernel's return trampoline and Sonde's
  own code are left out.
- Identical samples are folded into "the same".
- The top 20 frames are shown and the rest summarised; the data has them
  all.
- A frame without a certain name shows as `myapp+0x3d40`.

The data has, for each sample, when it was taken (milliseconds into the
stall) and its frames (module, offset, and name, file and line when known),
and once per event a table of modules: path, load address and **build ID**
(the ELF build ID, the Mach-O UUID, or the PDB signature and age). With the
build ID, whatever names the frames later can check that it has the same
binary, and refuse with "rebuilt since this sample" instead of guessing.

Limits: at most 64 frames per sample; the cap per stall above; samples live
only in their event, and go when the event buffer drops it.

### Names

An agent reads stall events from the server, through MCP; the `sonde`
command isn't in that path. So **the library names the frames** when it
builds the event: on the sampler thread, after the main thread runs again.
That also means a later rebuild can't make the names wrong.

**Phase 1: only names that can't be wrong.**
- **Linux:** `dladdr()`'s name, when the address is within the symbol's
  recorded size (glibc checks that).
- **Windows:** DbgHelp's name, only for a module whose PDB is loaded.
  Without one, DbgHelp gives the nearest exported name, however far away:
  in the spike, every Qt frame came out as `QFileInfo::filePath`.
- **macOS:** `dladdr()`'s name, when the module has its full symbol table.
  Mach-O symbols have no size, so in a stripped library the nearest symbol
  could be far away. The exact rule is left to the implementation, and
  tested against Apple's own libraries.
- Everything else: module and offset.

**`sonde symbolize`** names a stall event's data afterwards, with
`addr2line`, `atos` or `llvm-symbolizer`, after checking build IDs. Where a
module has no build ID (lld and some clang setups add none unless asked,
with `-Wl,--build-id`), it names the frames with a warning that it couldn't
check them. Deterministic builds and ccache don't get in the way: build IDs
are hashes of the linked output, so a byte-identical rebuild gets the same
ID, rightly, and ccache caches objects, never the link.

**Phase 2: symbol files, in Breakpad's format.** A build step writes a
symbol file for each module, named by build ID, in Breakpad's text format
and directory layout: `.sonde/symbols/myapp/<build ID>/myapp.sym` in the
project directory.

- The library finds them as it finds the template library (0023), and
  reads them lazily on the sampler thread. The application's own frames are
  then named, with file and line, on Linux too.
- Old files stay, keyed by build ID, so a sample from a binary rebuilt since
  still finds its own. `sonde` keeps the last few per module.
- `sonde symbols <binary>` writes them, called from a CMake function in
  Sonde's package after each build, and by `sonde restart`. A first
  extractor reads function names and sizes from the ELF and Mach-O symbol
  tables; line numbers from DWARF come later, or from Breakpad's `dump_syms`
  where it is installed. Windows needs no file for the application's own
  code: its PDB already works in the process.
- Breakpad's format means its tools can read the files too.

Phase 2 doesn't change the event format, so it can follow phase 1 in a
later minor release.

### API

Additions only, as 1.x allows:
- `enum class StackSampling { Off, DuringStalls }` and
  `Server::setStackSampling()` / `stackSampling()`;
- the `app_stall_arm` tool, `sonde symbolize`, and in phase 2
  `sonde symbols` and its CMake function;
- new fields in `stalls` events and in `app_status`'s `structuredContent`.

## Alternatives considered

- **Sampling only on request, from `app_status`.** Simpler, but it misses
  the common case: a freeze that is over before anyone asks.
- **Sampling continuously.** A profiler: a non-goal, and on Linux it would
  interrupt a healthy main thread all the time.
- **Sampling only in WorkerThread mode.** Most users keep the default mode,
  and the stall event afterwards is useful in either.
- **Off by default, or off by default on Linux.** The freeze someone wants
  to understand would almost always happen before they turned it on; and a
  default that differs by platform is one more thing to explain.
- **Arming that bypasses the opt-out.** The application's choice should win
  over a client's.
- **Walking frame pointers on Linux.** Faster, and needs no signal-safe
  library call, but it stops inside Qt's own binaries.
- **Naming only in `sonde`.** The agent never sees `sonde`'s output for
  events it reads through MCP.
- **Trusting the nearest symbol everywhere.** Wrong names, which are worse
  than none.

## The questions, and what the spike found

The draft asked these questions before there was a design:

1. **macOS: how to read the stack.** One option is to suspend the thread
   (`thread_suspend`), read its registers (`thread_get_state`) and walk its
   frame pointers, then resume it. Frame pointers are on by default for
   arm64 on Apple platforms, but not always in optimized x86_64 builds.
   What happens when the walk meets a frame without one?
2. **Linux: how to read the stack.** Send a signal to the GUI thread
   (`pthread_kill`), and in the handler record the stack with `backtrace()`
   or a frame-pointer walk, into a pre-allocated buffer. Only
   async-signal-safe calls are allowed there, and `backtrace()` isn't
   guaranteed to be one (its first call may allocate). Which signal is free
   in applications that use signals themselves?
3. **Symbols:** `dladdr()` gives exported names only. Does it need
   `libbacktrace`, `addr2line`-style DWARF reading or `atos`? Or should it
   return addresses and module offsets, and let the agent symbolize them with
   the build's tools? The agent may have the build directory.
4. **Demangling:** `abi::__cxa_demangle` allocates, so it has to run on the
   worker, after the sample is taken.
5. **When to sample:** on request only (`app_status`), or automatically
   when a stall passes a threshold? Automatic sampling every second of a
   long stall could also show whether the thread is stuck in one place or
   making progress.
6. **Risks:** suspending a thread that holds a lock the sampler then needs,
   such as the allocator's, deadlocks. The sampler mustn't allocate or take
   locks while the target is suspended. How to test that under ASan and TSan,
   which add their own locks and signals?
7. **Opt-in:** sending signals to, or suspending, the GUI thread is
   intrusive. Should it be a separate opt-in, beyond WorkerThread mode?

### What the spike found

"Add a spike for design 0016: sampling the main thread's stack" (2026-12-02,
commit f7504ae, on a branch `spike-0016` deleted once this design was
accepted; what it found is all below) is a small Qt program that blocks its main thread
in four ways: spinning in its own code, waiting for a `QMutex` inside Qt,
in `QThread::msleep()`, and in a raw `poll()`. Another thread samples the
main thread's stack with each platform's method. A stress mode samples every
millisecond for 5 seconds while the main thread allocates and takes locks,
with a watchdog that reports a deadlock. It ran on macOS (arm64, Homebrew's
Qt), on Linux on arm64 (Debian's Qt, in Docker) and on x86_64 (Qt's own
binaries, in CI), and on Windows (x64, MSVC, Qt's own binaries, in CI), and
under ASan and TSan on macOS and Linux.

| | macOS | Linux | Windows |
|---|---|---|---|
| Method | Suspend the thread, read its registers, walk the frame pointers | A signal; the handler calls `backtrace()`, which follows the unwind tables | Suspend the thread, read its registers, unwind with `RtlLookupFunctionEntry` and `RtlVirtualUnwind` |
| Complete stacks, through Qt to `main` | Yes, in every scenario | Yes, in every scenario | Yes, in every scenario |
| Time per sample | 10 to 25 µs | 10 to 350 µs | 70 to 375 µs |
| Stress: samples, failures, deadlocks | About 3,300 per run; none; none | 2,200 to 4,700 per run; none; none | 416 (the 1 ms pause rounds up to Windows' timer tick); none; none |
| Under ASan and TSan | Clean, after the fix below | Clean | Not tried |
| Disturbs the main thread | No | Yes: `poll()` returned early with EINTR | No |

The answers to the questions above:

1. **macOS:** suspending and walking frame pointers works, and is fast.
   Apple's arm64 ABI keeps frame pointers everywhere, so the walk always
   reached `main`. Return addresses in Apple's arm64e libraries carry
   pointer-authentication bits, which have to be masked off. Taking the
   caller of a leaf function from the `lr` register added a spurious
   duplicate frame in a function that had already saved its caller; the
   design needs a better rule, or to drop that frame (x86_64 Macs were not
   tried).
2. **Linux:** a signal and `backtrace()` work, with `backtrace()` called once
   at start-up so that its first call, which loads `libgcc_s` and allocates,
   doesn't happen in the handler. Walking frame pointers in the handler
   instead **failed with Qt's own binaries** on x86_64: it stopped inside Qt
   after one to ten frames, because Qt is built without frame pointers. On
   arm64 it reached `main`, but return addresses in Debian's libraries carry
   pointer-authentication bits. So Linux needs the unwind tables, as
   `backtrace()` uses. The handler hands its sample back with an atomic
   state, so that a sampler that gave up waiting never reads a half-written
   sample. The top two frames are the handler and the kernel's return
   trampoline, to skip.
3. **Symbols:** names in the process are not enough, and differ by
   platform:
   - macOS: `dladdr()` names every frame, the application's own static
     functions included.
   - Linux: `dladdr()` names only exported functions, so none of the
     application's own frames, even linked with `-rdynamic`: functions in
     anonymous namespaces, lambdas and template instances are never
     exported. `addr2line` on the module offsets named every frame, with
     file and line.
   - Windows: DbgHelp named the application's frames with file and line,
     from its PDB. Qt's frames, whose PDBs weren't installed, all came out
     as `QFileInfo::filePath`: without a PDB, DbgHelp gives the nearest
     exported name, however far away. **A wrong name is worse than none.**

   So a sample should always carry module and offset, with names only from
   a source that is reliable (macOS's symbol table; DbgHelp only when a PDB
   is loaded). The `sonde` command, which runs where the build directory is,
   can name the rest with `addr2line`, `atos` or `llvm-symbolizer`, with
   file and line.
4. **Demangling** ran on the sampler thread, after the target ran again, as
   planned. DbgHelp demangles by itself.
5. **When to sample:** two samples 400 ms apart showed the same stack in a
   blocked wait, and the same innermost function in a busy loop. Comparing
   samples does tell stuck from progressing. Whether to sample on request
   or automatically is a design decision; see 7.
6. **Risks:** **under TSan on macOS, sampling deadlocked** within seconds,
   and TSan reported races where the sampler read the target's stack. The
   sampler suspended the main thread inside TSan's runtime, then made an
   instrumented memory access, which needs the lock the main thread held.
   Marking the sampling function `no_sanitize("thread")` fixed both, over
   three runs. The rule: between suspend and resume, run only code that is
   not instrumented, does not allocate and takes no lock. On Linux, TSan
   delays the signal until the main thread next calls a function it
   intercepts; a loop that never calls into libc would not be sampled under
   TSan. Not tried: a QML JIT on the stack, whose code may have no unwind
   tables, and Windows on arm64.
7. **Opt-in:** on macOS and Windows, sampling is invisible to the
   application. On Linux it is not: the signal made `poll()` return early
   with EINTR twice in 1.5 s, and the process restart flag doesn't cover
   `poll()`, `nanosleep()` and the like. Qt's own waits retry correctly;
   code that doesn't would see an error. That argues for sampling on Linux
   only when asked, or only during a stall, never continuously, and for
   letting an application turn it off.

## Implementation notes

Phase 1, on the branch `stack-samples`:

- **Where it lives.** The sampler is `StackSampler` (`stacksampler.cpp`), owned
  by `StallEventSourcePrivate`. The server starts it when it starts
  listening and stops it when it closes, through
  `ServerPrivate::updateStackSampling()`, and keeps the running samplers in
  a registry guarded by a mutex, which `app_status` and `app_stall_arm` read
  on any thread. Sampling needs the stall source on the server's thread;
  otherwise `app_status` says so.
- **When.** The first sample is taken once the main thread is late by the
  source's threshold, counted from when its tick was due, so a block of B ms
  shows as a stall of B - 100 to B ms. The tests leave room for that.
  Arming also lowers the threshold at which the source *reports* a stall, or
  an armed short stall would be sampled and never reported.
- **The last sample is handed over.** A sample is named on the sampler
  thread after the main thread resumes, and naming can take longer than the
  rest of a short stall: on Windows the first names load DbgHelp and the
  PDBs. So a stall's event comes when its last sample is named: if a sample
  is still being named when the stall ends, the source keeps the stall and
  reports it on a later tick, from the main thread, which never waits.
  Stall events keep their order: a later stall waits behind one still
  waiting for its sample. A capture that fails is given up, and the stall
  is reported without it. When sampling stops, the stalls waiting get the
  samples already taken and are reported on the next tick; a stall source
  that is destroyed drops them, with nobody left to read them.
- **One target per process:** a second stall source that tries to sample is
  told another thread is sampled already.
- **Linux:** the handler stays installed once Sonde has installed it: a
  signal still on its way after sampling stopped must not meet the default
  action, which ends the process. When sampling starts again, Sonde checks
  that the application hasn't replaced the handler since.
- **macOS, a certain name:** `dladdr()`'s symbol must start the very
  function that contains the address, by the image's `LC_FUNCTION_STARTS`.
  Where those can't be read (some images in the shared cache), the frame is
  module and offset. Where the linker folded identical functions into one,
  the name is one of them; `atos` says `<deduplicated_symbol>` instead.
- **Windows:** x64 only. A name needs the module's PDB loaded
  (`SymPdb`), and the address within the symbol's size.
- **The text** elides each name's parameter list ("`Export::run(…) const`");
  the data keeps the full names. `Event::toLine()` summarises lists of
  objects in an event's data as "(N items)", so `event_read` doesn't print
  every frame.
- **QML** on the stack is sampled like any other code: the interpreter's
  frames (`QV4::Moth::VME::exec` and the like) are named on macOS.
- **`sonde symbolize`** takes the stalls from `app_status` by default, or
  JSON from a file. It reads ELF build IDs and Mach-O UUIDs from the files
  itself. On Windows it does nothing: the application names frames from the
  PDBs itself.

## Decisions

Discussed with the maintainer on 2026-12-02, one at a time:

1. **When:** automatically during stalls, never while the main thread
   responds, with `app_status` showing the samples of the stall in progress;
   in both threading modes. And arming beforehand, for a stall someone
   expects.
2. **Opt-in:** on by default everywhere, because using Sonde is the opt-in;
   easy to turn off, by the user or the application, and off means off.
3. **Format:** compact text and full data; identical samples folded; the
   top 20 frames shown; build IDs, so names are never guessed.
4. **Names:** in the library, from sources that can't be wrong; `sonde`
   for the rest; Breakpad symbol files in a second phase.

## Plan

1. **Phase 1:** the sampler in `StallEventSource` on the three platforms,
   the safety rules above, the event format, `app_status`, `app_stall_arm`,
   `StackSampling` and `SONDE_STACK_SAMPLES`, certain names in the process,
   and `sonde symbolize`. Tests: a fixture that blocks the main thread in
   the spike's four ways and checks the samples on each platform; the
   stress test under ASan and TSan; a test that a signal handler the
   application installed first is left alone.
2. **Phase 2:** `sonde symbols`, its CMake function, and reading symbol
   files in the library.

## References

- [0015](0015-threaded-transport.md): the worker thread, the heartbeat and
  `app_status` that this builds on.
