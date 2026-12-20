# 0135: Stack samples a debugger lets through

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Sample with SIGURG, which debuggers pass through (0135)" (2026-12-20) |
| **Created** | 2026-12-20 |
| **Updated** | 2026-12-20 |
| **Updates** | [0016](0016-main-thread-stack-samples.md) (main-thread stack samples) |
| **Related** | [0061](0061-stalls-while-they-last-and-every-thread.md) (stalls while they last, and every thread), [0090](0090-a-sampler-that-cant-hang.md) (a sampler that can't hang), [0129](0129-an-application-stopped-in-a-debugger.md) (an application stopped in a debugger) |

## Summary

On Linux, Sonde takes a stack sample of a stalled thread by sending it a signal,
`SIGRTMIN + 3`. gdb stops the application on every real-time signal by default, so an
agent that attaches gdb to an application with Sonde stops at "SIG37" whenever a stall
is sampled, until it finds `handle SIG37 nostop noprint pass`. Seven runs in the KDE
field tests hit it. This design samples with `SIGURG` instead, a signal debuggers pass
through without stopping, as Go's runtime does for the same reason.

## Motivation

In the second KDE field test and design 0134's measurement (2026-12-19 and 2026-12-20),
agents attached gdb to Kate and Dolphin to get a backtrace of a crash or of what closed
a menu. Each stopped on `SIG37` first:

- "gdb in batch mode stopping on SIG37 until I told it to ignore real-time signals";
- "Real-time signals (SIG37) stopped `continue` in batch mode";
- "gdb first stopped on SIG37 instead of the crash".

The interviews asked, more than once, for the skill or the guide to say how. That would
help only the agent who reads it at the right moment, and each would still spend a
round on it. gdb's defaults, read from gdb 18.1 (2026-12-20):

```text
SIGPROF       No	No	Yes		Profiling timer expired
SIG37         Yes	Yes	Yes		Real-time event 37
```

Nothing in 0016 needs a real-time signal: it chose `SIGRTMIN + 3` as one an application
is unlikely to use ("Which signal is free in applications that use signals
themselves?"). The handler already ignores a signal it didn't ask for (0061, 0090).

Sonde doesn't know whether a debugger is attached: 0129 tells a stopped application
from its silence, not by looking for one.

## Prior art

### The MCP specification

Checked on 2026-12-20 against the
[2026-07-28 specification](https://modelcontextprotocol.io/specification/2026-07-28) and
the survey in `docs/research/mcp-seps-2026-12.md`: MCP says nothing about how a server
inspects its own process, signals or debuggers. *Not relevant.*

### Other prior art

- **Go's runtime** preempts goroutines with a signal, and chose `SIGURG`
  ([`src/runtime/signal_unix.go`](https://github.com/golang/go/blob/master/src/runtime/signal_unix.go),
  the comment on `sigPreempt`). Its four tests: passed through by debuggers by default
  (on Linux: `SIGALRM`, `SIGURG`, `SIGCHLD`, `SIGIO`, `SIGVTALRM`, `SIGPROF`,
  `SIGWINCH`); not used inside libc; harmless when it arrives spuriously; and not a
  real-time signal, which macOS lacks. `SIGURG` meets them and is almost never used for
  its meaning (out-of-band socket data). *Used:* Sonde's needs are the same, but the
  last; Sonde samples macOS without signals.
- **`TracerPid`** in `/proc/self/status` names the process tracing this one. Checked in
  the field test's container: 8 (`comm` gdb) while gdb was attached, 0 after it
  detached. *Not used* for the recommended design (D1's B).
- **Profilers** (`gperftools`, `ITIMER_PROF`) take `SIGPROF`, which gdb also passes
  through. *Not suitable:* an application that profiles itself would turn Sonde's
  samples off, or the reverse.

## Decisions

### D1. How a debugger stops stopping on samples

- **A (recommended): sample with `SIGURG` by default.** gdb passes it through without
  stopping or printing, so a debugger and Sonde's samples work together: a stall while
  gdb is attached still gets its samples. Its default action is to ignore it, where a
  real-time signal's ends the process, so a signal that comes late is harmless even
  without Sonde's handler. Costs: an application that uses `SIGURG` itself (rare; one
  that embeds Go's runtime does) has samples off, as one using `SIGRTMIN + 3` has now
  (D2); and the default changes, which `SONDE_STACK_SAMPLES_SIGNAL` and the changelog
  cover.
- B: keep `SIGRTMIN + 3`, and send no signal while `TracerPid` names a tracer; the stall
  event says why there is no sample. No signal changes, but no samples while a debugger
  or `strace` is attached, and a read of `/proc/self/status` before each sample.
- C: say how in the guide and the skill (`handle SIG37 nostop noprint pass`, or
  `SONDE_STACK_SAMPLES=off`). No code, but each agent must find it, which the field test
  says they don't.

*Decided (2026-12-20):* A, as recommended, over B, which the maintainer had first chosen
before `SIGURG` was found.

### D2. When the application already handles the signal

- **A (recommended): fall back to `SIGRTMIN + 3`, and say so** in `app_status` and once
  in the log: "the application handles SIGURG; sampling with signal 37, which a
  debugger stops on". Samples go on in an application that uses `SIGURG`. With
  `SONDE_STACK_SAMPLES_SIGNAL` set, no fallback: the user chose.
- B: turn sampling off and say so, as now for `SIGRTMIN + 3`. Simpler, but an
  application embedding Go loses samples it has today.

*Decided (2026-12-20):* A, as recommended.

## Design

Assuming the recommendations:

1. **`chosenSignal()`** (`src/core/stackcapture.cpp`) returns `SONDE_STACK_SAMPLES_SIGNAL`
   when set, else `SIGURG`.
2. **`StackCapture::prepare()`**, finding a handler on `SIGURG` and no variable set, tries
   `SIGRTMIN + 3` the same way, and keeps a line saying so for `app_status` and the
   log. Finding a handler on both, it turns sampling off as now, naming both.
3. **Nothing else changes:** the handler, the request word and the eventfd are the same;
   `SIGURG`, like the real-time signal, is delivered to the thread `pthread_kill` or
   `tgkill` names. A second `SIGURG` sent while one is pending is merged into it, where
   real-time signals queue: the sampler sends one at a time and waits for it (0090), so
   none is pending when the next is sent.
4. **The guides:** the stack samples section of `tools.md` and `reference.md`'s
   `SONDE_STACK_SAMPLES_SIGNAL` row name `SIGURG`, the fallback, and that gdb passes it
   through; `Server::setStackSampling`'s documentation in `server.h` too.
5. **Tests:** `test_stacksamples.cpp` names `SIGRTMIN + 3` in one test of an
   application's own handler; it gains one for the fallback (a handler on `SIGURG`,
   samples with `SIGRTMIN + 3`) and one for both taken.

## Alternatives considered

- **Both A and B of D1:** `SIGURG`, and nothing sent while traced. B only matters for a
  debugger set to stop on `SIGURG`, which none is by default.
- **Another pass-through signal:** `SIGIO` and `SIGWINCH` are used for their meaning
  (asynchronous I/O, terminal resizes) more than `SIGURG`; `SIGALRM` and `SIGPROF` by
  timers and profilers; `SIGCHLD` by every process that starts another.

## Open questions

- **lldb on Linux:** whether it stops on `SIGURG` by default. Not checked; gdb is what
  the field tests used.

## Implementation notes

From "Sample with SIGURG, which debuggers pass through (0135)" (2026-12-20):

- **`app_status` says the fallback** on its own line, "Stack samples during stalls: on;
  the application handles SIGURG, so stack samples use signal 37, which a debugger such
  as gdb stops on.", and in `stackSamples.note`; the log has the same once. A stall
  event says nothing of it: its samples are there either way.
- **An application that ignores `SIGURG`** (`SIG_IGN`) counts as handling it, as it did
  for `SIGRTMIN + 3`: Sonde doesn't undo what the application set.
- **The signal is chosen once per process,** when sampling first starts, as before: an
  application that installs its own `SIGURG` handler later replaces Sonde's, and
  sampling turns off with the reason it already gave ("the application replaced Sonde's
  handler").

- **Under ThreadSanitizer, a sample could stop short** ("Unwind from the handler when
  ThreadSanitizer gives the signal late" (2026-12-20)). CI's TSan job failed
  `StackCaptureLinux.ASampleHasTheFramesOfTheThreadsOwnBacktrace` once, on the first run
  with SIGURG. Not SIGURG's doing: TSan holds a signal for a thread that isn't blocked
  until its next call into TSan, and passes the handler a copy of the registers from
  when it arrived (2000 of 2000 times in a small test with GCC's TSan; never without
  it), while the stack is copied later. When the context isn't beside the handler's
  frame, the handler now takes its own registers with `getcontext()`.

## References

- Go's choice of `SIGURG`:
  [`src/runtime/signal_unix.go`](https://github.com/golang/go/blob/master/src/runtime/signal_unix.go)
- [docs/rough-edges.md](../rough-edges.md), "gdb stops on the stack samples' signal"
