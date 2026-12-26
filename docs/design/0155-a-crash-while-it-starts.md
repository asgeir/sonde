# 0155: A crash while the application starts

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-26 |
| **Updated** | 2026-12-26 |
| **Implemented in** | "Record a crash while the application starts (0155)" (2026-12-26), "Give each of Sonde's crash handlers a function of its own (0155)" (2026-12-26) |
| **Updates** | [0139](0139-saying-that-the-application-crashed.md) (when Sonde's crash handler goes in, and how it hands a signal on) |
| **Related** | [0147](0147-unwinding-a-crash-afterwards.md) (the stack in the record), [0153](0153-the-call-that-crashed-it.md) (the call that a crash cuts off says it), [rough edges](../rough-edges.md#open) (2026-12-25) |

## Summary

Sonde records a crash only from the first turn of the application's event loop. A crash
before that, in `main()` or in the main window's constructor, leaves nothing. This design has
Sonde record from the moment it listens. Two handlers of Sonde's may then have one of the
application's between them, so it also says in which order they are called.

## Motivation

A widgets application that crashed 2.5 s after it began to listen, just before `exec()`,
answered the call in progress with "there is no record of a crash", with `SONDE_THREADED=1`
and without (macOS, 2026-12-26). Its log said nothing either. An application often crashes
there: its windows are made, its settings and files read. An agent that has just changed
that code then has to attach a debugger to learn what Sonde says of any later crash.

Sonde waits for the event loop so that its handler goes in after the application's own (0139,
D2). KCrash's, for one, replaces whatever handler is there.

**A second gap, found while trying this out:** a crash in a running application can go
unrecorded too. If two handlers were there before Sonde's, and the later one puts the earlier
one back and returns, Sonde takes the fault for repaired, and removes the record. Breakpad's
and Qt Test's handlers do that.

**Goals:** a record of a crash from when Sonde listens; every handler of the application's
still called as it would be without Sonde. **Not a goal:** a crash before Sonde listens (D3).

## Prior art

### The MCP specification

Checked on 2026-12-26: the changelogs of
[2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28/changelog), the current
revision, and of the [draft](https://modelcontextprotocol.io/specification/draft/changelog).
Neither has a way for a server to say that it, or what is behind it, crashed or failed to
start. *Nothing to use,* as in 0139 and 0153.

### Other crash handlers

How they treat a handler that was there before, read on 2026-12-26 in each one's main branch:

| Handler | Earlier handler | After its own work |
|---|---|---|
| [Qt Test](https://github.com/qt/qtbase/blob/dev/src/testlib/qtestcrashhandler_unix.cpp) | saved | puts it back, and returns, so the fault happens again |
| [Breakpad](https://github.com/google/breakpad/blob/main/src/client/linux/handler/exception_handler.cc) | saved | the same, if it didn't handle the crash; else the default action |
| [Python's `faulthandler`](https://github.com/python/cpython/blob/main/Modules/faulthandler.c) | saved | puts it back, and raises the signal |
| [Abseil](https://github.com/abseil/abseil-cpp/blob/master/absl/debugging/failure_signal_handler.cc) | saved | the default action, and raises; with an option, puts it back and raises |
| [KCrash](https://invent.kde.org/frameworks/kcrash/-/blob/master/src/kcrash.cpp) | ignored | the default action, and raises, or starts DrKonqi |

*Used:* putting the earlier handler back is the common way to hand a signal on, so what Sonde
does has to work with it. KCrash is why Sonde's handler can't only go in first.

## Decisions

### D1. When Sonde's handler goes in

- **A (recommended): when Sonde begins to listen, and again on the event loop's first turn.**
  The first records a crash during start-up. The second puts Sonde's over a handler that the
  application installed in between, as today. A handler from before Sonde listened is called
  after Sonde's, as today. One gap is left: the application installs a handler that ignores
  earlier ones, such as KCrash's, after Sonde listens, and crashes before the loop's first turn. On
  macOS, as today, Sonde leaves a signal alone that the application handles already.
- B: only when Sonde begins to listen. One handler and no order to get right. But a KDE
  application that starts KCrash after that would lose the record it has today, for every
  crash.
- C: as it is, and the guide says so (it does since 2026-12-26).

*Decided (2026-12-26):* A, as recommended.

### D2. The order in which the handlers are called

It matters with D1's A, where the application's handler may lie between Sonde's two, and it
closes the second gap whatever D1 is.

- **A (recommended): each once, from the last installed to the first, then the default
  action.** Sonde keeps what each of its two installations replaced, and for each signal which
  is next. When a handler has been called and is still in place, unchanged, it repaired
  the fault: the record goes, and the application goes on. If it put anything else in its
  place, it handed the signal on: the record stays, and if it comes back to Sonde, the one
  below is next. It is about 30 lines in the signal handler, which has to stay safe there.
- B: on the first turn, put Sonde's over the application's only if that isn't one that can
  hand back. Sonde can't tell: the system doesn't say what a handler does.
- C: leave the order as it is. Tried, below: a crash then never ends with a handler such as
  Qt Test's, since Sonde's and the application's put each other back for ever.

*Decided (2026-12-26):* A, as recommended.

### D3. A crash before Sonde listens

- **A (recommended): leave it out.** The record's place is beside the socket, no call can be in
  progress, and `sonde start` already says that the application exited, with the last lines
  of its log. The guide says so. An application that listens early in `main()`, right after
  it makes its `QApplication`, has little before that; with Sonde injected, it listens as
  the `QApplication` is made.
- B: also record from when Sonde's library is loaded, if `SONDE_LOCAL` names the socket. It covers
  static initialisation and early `main()`, but puts signal handlers into an application that
  may never use Sonde in that run, before its own code runs.

*Decided (2026-12-26):* A, as recommended.

## Design

`CrashRecord::install()` is called when the local transport listens. It installs the handlers
at once, and asks for the event loop's first turn as it does now. The application's main
thread waits meanwhile, also when the transport has a thread of its own, so it can't install a
handler of its own at the same moment.

On the first turn, for each signal:

- If Sonde's handler is still in place, nothing changes.
- If another is, it is kept as the second one replaced, and Sonde's goes over it. On macOS it
  stays instead, as the system doesn't say whether it was installed for one signal only. If it
  hands the signal on, it reaches Sonde's below it, so the crash is recorded, where today it isn't.

When a signal comes, the handler writes the record, once. Then it hands the signal to the next
handler, as D2 says. For an application that installed `own` between Sonde's two and had
`base` before them: Sonde, `own`, Sonde again if `own` hands on (it writes nothing), `base`,
and the default action.

`uninstall()` puts back what the first installation replaced, if Sonde's handler is in place and
nothing went between; otherwise what the second replaced.

What a user sees doesn't change: the same record, the same line in the log and the same
answers, from earlier on. `SONDE_CRASH_RECORD=0` still turns all of it off. The guide's
paragraph on start-up crashes then says only what D3 leaves out.

### Tried

A program that listens, installs a handler of its own, and faults either before the event loop or
in it, on Linux on 64-bit Arm (2026-12-26). It ran with and without a handler from before
Sonde listened, and with six kinds of its own: none; one that puts the earlier one back and
returns, or raises; one that takes the default action and raises; one that calls the
earlier one; one that repairs the fault. That is 24 combinations, each with three versions of Sonde:

| | Today | D1's A with D2's C | D1's A with D2's A |
|---|---|---|---|
| Crash before the loop recorded | 0 of 10 | 8 of 10 | 8 of 10 |
| Crash in the loop recorded | 8 of 10 | 10 of 10 | 10 of 10 |
| Crashes that never end | 0 | 4 | 0 |
| Handlers called as without Sonde | all | not: 4 never end, and 1 leaves out the earlier one | all |
| Repaired faults that go on, with no record | 4 of 4 | 4 of 4 | 4 of 4 |

The two not recorded are D1's gap. Not tried yet: macOS, and the real handlers in the table
under "Prior art".

### Tests

The combinations above become tests, with the crash record's program in `tests/core/`, on
Linux and macOS, and under the sanitizers.

## Alternatives considered

- **Watching for a handler that replaces Sonde's,** by looking at the signals now and then
  during start-up. It would close D1's gap only by chance, since nothing runs in the
  application's thread while it starts.
- **Intercepting `sigaction()`,** as the sanitizers do. It would close the gap, but changes how the
  application's own calls behave, for one rare case.

## Implementation notes

In "Record a crash while the application starts (0155)" (2026-12-26):

- **Sonde's handler stays on top until a fault is dealt with.** D2 leaves the record in place
  when a handler has put another in its own place. That other one may repair the fault, and an
  application that lives on would have had a record of a crash. So Sonde's goes over it once
  more, and calls it next.
- **Each thread has its own place in the order.** Two threads may crash at once. With one place
  for all, the second would have got the default action, and ended the process while the first
  one's crash reporter was at work. Sixteen threads have a place; one more gets the default
  action.
- **A handler that calls Sonde's itself stays installed** if the one below repairs the fault,
  as it would have without Sonde.
- **What a repaired fault leaves:** at the event loop's first turn, Sonde's goes over that
  handler once more, so such an application may pay for two records, not one. `uninstall()` can
  leave Sonde's below a handler of the application's; it then writes nothing, and hands on.
- **The combinations became 72:** a handler installed before Sonde listens too, and an earlier
  one that repairs. Each runs with the record and without, and has to call the same handlers in
  the same order and end the same way. The handler from before this design fails 7 of the 12
  groups on Linux, and the test of four threads that crash together. On macOS they pass as well,
  with nothing to change there.
- **The open question, the stack:** built with GCC's `-O2` on 64-bit Arm, Sonde's handler keeps
  624 bytes while others run, where it kept 912, since what writes the record and the log is no
  longer inlined into it. With Sonde's called twice inside each other that is 1,248 bytes, 336
  more than before.

In "Give each of Sonde's crash handlers a function of its own (0155)" (2026-12-26), after a review for 1.27.0,
which found that the first version went wrong where the application does more with Sonde's
handler than put it back once:

- **Each installation has its own handler function,** in place of each thread's place in the
  order. The application keeps the function it replaced, so the one called says which handler is
  next, with nothing to count. With one function for both, a handler that the application had
  removed was still called, and put back when the server closed; and a thread whose handler
  had jumped out of a fault (`siglongjmp()`) got the default action for its next.
- **`signal()` puts Sonde's back without `SA_SIGINFO`,** and the system then passes no context,
  which Sonde read. It now installs itself again and sends the signal once more. Called by the
  application's handler with the signal alone, it records the signal without a stack.
- **A handler that calls Sonde's itself is never replaced** meanwhile, as the next may jump out.
- **A crash dialog's event loop** is no longer taken for the application going on, which removed
  the record; nor is another signal repaired during a crash.
- **A handler registered twice,** before Sonde listens and again after, has only Sonde's to hand
  on to, and would do so for ever. It is called once or twice, and then the process ends.
- **Left as they are,** each rare: a repairing handler gets a sent signal's `siginfo` after the
  second sending above; a crash dialog in a handler installed with `SA_NODEFER` still loses the
  record; and an application that resets a signal to the default action each time it starts the
  server again has it recorded for the first four times.
- **The combinations are 240 now,** with those cases. The first version fails at least 15 of their 24
  groups on Linux. Sonde's handler keeps 752 bytes at `-O2`, measured as above.

KCrash's and Breakpad's own handlers weren't tried, only ones that do what they do.

## Open questions

- Whether the handler's stack is enough when three handlers are called inside each other: on
  an alternate stack of the application's that is small, each adds its frame. To measure when
  implementing. *Measured:* see the implementation notes.

## References

- The rough edge "a crash while the application starts leaves no record" (2026-12-25), in
  [rough-edges.md](../rough-edges.md).
- [0139](0139-saying-that-the-application-crashed.md): the crash record.
