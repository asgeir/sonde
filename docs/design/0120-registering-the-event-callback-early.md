# 0120: Registering the event callback early

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Register the event callback as Sonde loads (0120)" (2026-12-16) |
| **Created** | 2026-12-16 |
| **Updated** | 2026-12-16 |
| **Updates** | [0103](0103-slots-in-signal-traces.md) (decision 3: when to register the event-notify callback) |
| **Related** | [0119](0119-names-of-other-threads-objects.md) (whose tests found it), [0117](0117-sonde-in-an-application-that-doesnt-embed-it.md) (Sonde injected into a running application) |

## Summary

Sonde registers a callback with Qt, for the queued slots a `slots` trace records (0103),
when the signal tools are installed. Qt keeps its callbacks in a table with no lock and
reads it on every thread for every event, so a thread delivering an event while Sonde
registers may read a list as it is freed. 0103 accepted that, and the guide says to
install the tools before starting threads. This design registers the callback when Sonde's
library is loaded, before `main()` and any thread, in a process whose environment says the
server will listen; elsewhere it stays as it is.

## Motivation

0119's first tests made the server after a worker thread was running, and ThreadSanitizer
reported the race: `SlotRecording::registerEventNotify()` growing Qt's table against
`QInternal::activateCallbacks()` on the worker. It's the race 0103 section 3 describes.

The guide's rule, install the tools before starting threads, is easy to break and
sometimes can't be kept:

- **"A server the application owns"** (`new Sonde::Server(&app)`, in
  [using.md](../guide/using.md)) is for an existing application whose `main()` is hard
  to change. Its threads may well be running by the time the server is made.
- **Qt's own threads** may run event loops before the application reaches Sonde: on a
  Linux desktop, Qt's D-Bus thread can start with the platform theme. *Not verified;*
  the implementation checks it.
- **A pipeline that starts in its constructor,** as many do, puts the rule in the hands
  of whoever orders `main()`.

Breaking the rule costs nothing visible until a worker reads a freed list: a crash on
rare runs, at startup, in a process that only wanted to be inspectable.

## Prior art

### The MCP specification

Not applicable: this is when Sonde registers a callback inside its own process, below the
protocol. No tool, argument or result changes.

### Other prior art

- **Qt's callback table** (`qglobal.cpp` on qtbase's `dev` branch, read on 2026-12-16):
  `registerCallback()` resizes the outer list and appends to the inner one, and
  `activateCallbacks()` checks the size and copies the inner list, neither under a lock;
  only the table's creation is guarded, by `Q_GLOBAL_STATIC`. `notifyInternal2()` calls
  `activateCallbacks()` for every event. *Used:* the race this design removes.
- **`Q_COREAPP_STARTUP_FUNCTION` and `qAddPreRoutine()`**
  ([QCoreApplication](https://doc.qt.io/qt-6/qcoreapplication.html#Q_COREAPP_STARTUP_FUNCTION),
  `qcoreapplication.cpp`): runs a function in `QCoreApplicationPrivate::init()`, after
  the main thread's event dispatcher is made and before the constructor returns; at once
  if the application object exists already. The documentation warns that the linker may
  drop it from a static library. Sonde's thread ports use it (`threadport.cpp`).
  *Considered* for D1's option C: it runs later than library load, after Qt has made
  its event dispatcher, and a GUI application's platform integration may start threads
  by then.
- **GammaRay** ([`core/probe.cpp`](https://github.com/KDAB/GammaRay/blob/master/core/probe.cpp)):
  doesn't register a `QInternal` callback there; it follows objects through `qtHookData`
  and spies on signals through `qt_register_signal_spy_callbacks`. *Not suitable:* no
  answer to this question.
- **0103's own alternatives** (decision 3): "at library load", unconditional, was
  rejected because every application linking Sonde would pay for the callback, its
  server started or not. *Used,* with that cost limited to processes that will listen
  (D2).

## Decisions

### D1. When the callback is registered

- **A (recommended): at library load, when the environment says the server will listen;
  otherwise when the tools are installed, as now.** A static initializer in the signal
  trace's source registers it before `main()` and before any thread the application
  starts, which removes the race for every application started with Sonde switched on,
  whatever order `main()` has. A process that won't listen pays nothing, as 0103 wanted.
  The install-time registration stays for a server that is told to listen in code
  rather than by the environment.
- B: at library load, always. No race in any process, but every application that ships
  Sonde switched off pays up to 3 ns an event on Linux (0103 section 10), which 0103
  rejected.
- C: as `QCoreApplication` starts (`Q_COREAPP_STARTUP_FUNCTION`). Later than A: after
  the event dispatcher, and perhaps after a GUI platform's threads; and as unconditional
  as B unless gated the same way.
- D: keep 0103's rule, and say it louder in the guide. Costs nothing, and leaves the
  crash to whoever gets the order wrong.

*Decided (2026-12-16):* A, as recommended.

### D2. Which environment means "will listen"

- **A (recommended): `SONDE_LOCAL` or `SONDE_HTTP` set,** the two that make
  `listenFromEnvironment()` listen. They are what a developer or an agent sets to switch
  Sonde on (`sonde start` sets them), so the processes that pay are the ones being
  inspected.
- B: any `SONDE_*` variable. Catches more, but `SONDE_PROFILE` or `SONDE_CHECK_THREAD`
  alone don't make a server listen.
- C: a new variable, such as `SONDE_SLOTS=1`. Precise, but one more thing to know, and
  the race stays for everyone who doesn't.

*Decided (2026-12-16):* A, as recommended.

## Design

**Registering.** `signaltrace.cpp` gets a static initializer that calls
`SlotRecording::registerEventNotify()` when `SONDE_LOCAL` or `SONDE_HTTP` is set and not
empty. `registerEventNotify()` already registers once (an atomic exchange), so the
install-time call becomes a no-op where the load-time one ran. The table is made by
`Q_GLOBAL_STATIC` on first use, and Qt Core is initialized before a library that links
it, so registering before `QCoreApplication` exists is allowed. The callback returns
after one load until a trace asks for slots, and its layout check still runs on the main
thread at the first `slots` trace, not at load.

**When the initializer runs.** In a static `Sonde::Core`, the object file is linked when
the application installs the signal tools (`installStandardTools()` or
`installIntrospectionTools()`), and its initializer runs before `main()`. In a shared
one, as the library loads: before `main()` for an application linked to it, at
`dlopen()` for one that loads it later.

**What still races.**
- *A server told to listen in code,* without the environment: it registers at install,
  as now, and the guide's rule still applies to it.
- *Sonde injected into a running application* (0117): `libsonde-inject` is loaded into a
  process whose threads are running, whatever the environment, and nothing it does can
  stop them meanwhile. That stays a known limit, named in the injection guide.
- *Threads started by another library's static initializers,* before Sonde's: rare, and
  out of Sonde's hands.

**The guide.** [using.md](../guide/using.md)'s note on `installStandardTools()` says the
order doesn't matter when Sonde is switched on by `SONDE_LOCAL` or `SONDE_HTTP`, and
that a server told to listen in code should still be made before the application's
threads.

**Tests.**
- A unit test, run by `ctest` with `SONDE_LOCAL` set, checks that the callback was
  registered before `main()` (a flag the initializer sets), and one without it, that it
  wasn't.
- 0119's first test shape, a busy worker thread started before the server, run under
  ThreadSanitizer with `SONDE_LOCAL` set: clean, where it reported before.
- On a Linux desktop session, whether Qt's own threads run before `installStandardTools()`
  in the widgets demo, to settle the motivation's unverified point.

## Alternatives considered

D1's B, C and D, and D2's B and C, above.

## Implementation notes

"Register the event callback as Sonde loads (0120)" (2026-12-16):

- **The initializer is Qt's `Q_CONSTRUCTOR_FUNCTION`,** in `signaltrace.cpp`, which
  calls `SlotRecording::registerAtLoad()`. It reads the variables as
  `listenFromEnvironment()` does, trimmed, so a value of spaces doesn't count.
- **Sonde injected by the loader is covered, not left racing** as the design expected.
  `LD_PRELOAD` and `DYLD_INSERT_LIBRARIES` load `libsonde-inject` before `main()`, with
  `SONDE_LOCAL` set, so its initializer runs before the application's threads too. Only a
  library loaded later, with `dlopen()`, still registers while threads may run.
- **Tests:** `sonde_early_callback`, a program of its own, since a test binary that has
  made a server once has the callback for good. `EventCallback.RegisteredAtLoadWhenTheServerWillListen`
  runs it with `SONDE_LOCAL` set: the callback was registered before `main()`, and a
  worker thread delivering events from a 0 ms timer runs while the server is made.
  `EventCallback.RegisteredAtInstallOtherwise` runs it with neither variable: it wasn't.
  Under ThreadSanitizer the first is clean; with the load-time registration switched off
  by hand, it gave 9 reports at `registerEventNotify()`, against the worker's
  `QInternal::activateCallbacks()`.
- **Not checked:** whether Qt's own threads run before `installStandardTools()` on a
  Linux desktop (the motivation's point). It no longer matters where the variables are
  set, which is how Sonde is switched on.

## Open questions

1. Whether `listenFromEnvironment()` should log once, where it registers the callback
   late, that threads started before it may race: Sonde can't tell if any did.

## References

- `src/core/signaltrace.cpp`: `registerEventNotify()`, `eventNotify()`.
- `src/core/signaltools.cpp`: `installSignalTools()`, where it's registered today.
- `src/core/threadport.cpp`: Sonde's existing `Q_COREAPP_STARTUP_FUNCTION`.
- 0103 section 3 and decision 3; section 10 for the cost.
- [docs/rough-edges.md](../rough-edges.md): "a server made after worker threads are
  running races with them in Qt's callback table" (2026-12-16).
