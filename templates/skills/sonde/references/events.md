<!-- Written by tools/skill_references.py from docs/guide/tools.md: edit those, then run it. -->

# The log and other events

Read this for reading the application's log and Sonde's other events, filtering them, and stalls. Sections of Sonde's guides, as of Sonde 1.34.0.

## The application log and other events

`installStandardTools()` adds a `LogEventSource`, which captures everything
written with `qDebug()`, `qInfo()`, `qWarning()`, `qCritical()` and the
categorized versions (`qCDebug(lcNetwork)` and so on). Your console output is
not affected: messages are still passed to the previous handler.

Each message's level is its Qt type: `qDebug()` is "debug", `qInfo()`
"info", `qWarning()` "warning", `qCritical()` "error" and `qFatal()`
"critical". So filter on "error" to see `qCritical()` messages.

Each event has the file, line and function that logged it, when Qt keeps them.
Qt drops them where `QT_NO_DEBUG` is defined, and its CMake package defines that
for every configuration but `Debug`, a build without a `CMAKE_BUILD_TYPE`
included. To keep them there, define `QT_MESSAGELOGCONTEXT`:
`target_compile_definitions(myapp PRIVATE QT_MESSAGELOGCONTEXT)`.

Which messages are captured follows the normal Qt logging rules. If a category
is disabled, for example with `QT_LOGGING_RULES="myapp.net.debug=false"`, its
messages never reach Sonde either.

The exception is a category Sonde turns on for itself, with
`LogEventSource::captureCategory("some.category", QtInfoMsg)`: its messages
become events, but reach your console only at the levels your own rules
enable. `installQuickIntegration()` does this for `qt.qml.binding.removal`
(bindings broken by assignments; see `qml_binding`).

Every event is stored in a buffer (the newest 5000 by default; change this
with `setEventBufferCapacity()`) and made available in four ways:

- the `event_read` and `event_wait` tools, which are what agents normally use.
  Before acting, `event_read {"limit": 0}` gives the buffer's `lastSequence` and no
  events; after acting, `event_wait` with that as `sinceSequence` waits for what the
  action caused. What a call logged on the main thread before it returned is in the
  buffer by the time its reply arrives, with a server thread too, so an `event_read`
  straight after finds it ([0110](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0110-a-calls-log-before-its-reply.md)).
- MCP log notifications (`notifications/message`), which clients may show.
  Clients that never set a level receive `info` and above. MCP 2026-07-28
  deprecates them, so its clients get none.
- MCP's Events extension (`events/list`, `events/poll`, `events/stream`), for
  MCP 2026-07-28 clients ([the Events extension](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/reference.md#the-events-extension)).
- a resource per source, e.g. `events://log`, which clients can subscribe to

`installStandardTools()` also adds a `stalls` source. It reports each time
the main thread was blocked for more than 250 ms, once it is running again,
for example "The main thread was blocked for about 1840 ms". While it is
blocked, Sonde can't answer either, so these events are the record that the
UI froze, and for how long. A process paused in a debugger, or a laptop that
went to sleep, shows up as a stall too.

**Blocked, or only delayed.** The system may also hold back the timers of
an application that is waiting for events, on purpose: App Nap on macOS,
timer coalescing elsewhere, mostly while it is in the background. Then
nothing blocked the main thread. The stack samples (below) tell the two
apart (design [0080](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0080-what-a-stall-was.md)):
- A sample in the application's code, or Qt's, means a block: `warning`,
  "The main thread was blocked for about 1840 ms", in the background too.
- If every sample shows the thread waiting in its event loop, it was a
  delay: `info`, "The main thread waited about 1840 ms for its timers ...
  nothing blocked it", with `"delayed": true`. A sample taken in the
  stall's last 100 ms doesn't count as waiting, since a block that ends
  goes back to the event loop just before the stall is seen to end.
- With no sample to go by (sampling off, a stall too short for one, or
  frames without names), a stall in the background is `info`, with a note
  that it may not be a real block, and in the foreground `warning`.

The data has `"background": true` when the application was in the
background, whichever it was. Use `StallEventSource` from
`<sonde/stalleventsource.h>` on its own for another threshold, and
`setBackgroundCheck()` to decide what "background" means; it decides only
when the samples can't.

A stall's event comes once it is over, so it can come after actions that
started later. Its data says when it began, `beganAt`, in the same clock and
format as the event's `timestamp`: to count only the stalls during your own
actions, compare that with when they started, as
[stress.js](https://github.com/asgeir/sonde/blob/v1.34.0/examples/repro-scripts/stress.js) does.

### A stall inside Sonde's own call

When the main thread was blocked inside one of Sonde's own calls, the
event names it (design [0116](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0116-the-call-a-stall-was-in.md)).
Its data has `insideCalls`, and its message a line for each:

```
The main thread was blocked for about 13600 ms; ...
Inside Sonde's `state_snapshot` call (started 20 ms into it, ran 13.7 s).
```

- **Each entry** has `call` (the tool's name, or "reading" and a resource's
  URI), `startedMs` (from the stall's start; negative if the call started
  first) and `ranMs` (how long its handler ran).
- **Every call the thread was in** is named, outermost first: an input tool
  that waits in a nested event loop, and a call that loop ran.
- **While it lasts,** the ongoing event names the calls running then,
  without `ranMs` ("still running").
- **It doesn't say whose code blocked.** A call such as `ui_click` runs the
  application's slots: the stack samples say where the time went.
- **`calls`** is something else: calls Sonde answered early, after 30 s,
  that finished afterwards (design
  [0058](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0058-a-call-that-blocks-the-main-thread.md)).

### Where the main thread was: stack samples

A stall event also says *where* the main thread was, not only that it was
blocked (design [0016](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0016-main-thread-stack-samples.md)). While
the server listens, a small thread of Sonde's watches the `stalls` source's
tick. Once the main thread has been blocked past the threshold, it takes a
sample of the main thread's call stack, then one a second while the block
lasts, up to 10. A block that starts soon after another, in the second
before that one's next sample, is sampled at its own threshold too (design
[0190](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0190-a-stall-soon-after-another-is-sampled.md)). The event
carries them:

```
warning stalls: The main thread was blocked for about 1840 ms; 3 stack sample(s):
  at 310-1610 ms (3 samples):
    QBasicMutex::lockInternal()  (QtCore)
    Exporter::waitForLock(…)  (myapp)
    ExportDialog::accept()  (myapp)
    ... 14 more frame(s), down to start  (dyld)
```

Samples in a row with the same frames are one entry: the thread was stuck
there. In the JSON that entry has `"repeats": 3` and `"lastAtMs"`, the time of
the last of them (design [0085](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0085-folding-qt-and-sonde-frames.md)).
A sample of the thread waiting in its event loop is one line, `at 310 ms:
waiting in the event loop`, and has `"idle": "event loop"` in the JSON.
Samples that differ mean it was busy, and show where the time went. They often
differ only at the top, so the frames that a sample has in common with the one
before are one entry, `... 56 frames as before` in the text and `{"folded": 56,
"asBefore": true}` in the JSON; an earlier sample has them (design
[0149](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0149-smaller-stall-replies.md)). The text
shows the top 20 frames of each sample with their parameter lists elided;
the event's JSON (`toJson()`, the `events://` resources) has the full names, and for each module its path, load
address and build ID.

**Short, where you didn't ask for the stacks.** An input that caused a stall
lists it as one line, with the `event_read` call that gives its stacks.
`app_status` has the stacks of one stall (design
[0152](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0152-a-stall-in-fewer-frames.md)), in its data only: the one
in progress, in `currentStall`, where its text gives the main thread's place
in a line, or else the newest in `recentStalls`. Each
other entry has the stall's number, time, length and calls, and its message the
`event_read` call that gives its stacks.

**Library frames are folded** (design
[0047](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md)).
Of those above the application's own function, two are kept: the top frame,
which is where the thread was, and the one that the application called, such
as `QString::toLower()`. If the application's function isn't among the top 16
frames, as in a `QWidget::grab()` of a large widget, the top 5 are kept beside
the one it called. If Qt does the work by itself, such as painting, there is
no such function, and the top 5 are kept. Of the others, each run of two or
more frames in Qt, in the system's libraries or in the C++ standard library
(such as the `std::_Bind` wrappers that a `std::function` adds) becomes one
line, `... 8 frames in libQt6Core.so.6, libc.so.6`. So does Qt's own code
compiled into the application, such as `QtPrivate::` functions and members of
Qt's class templates (`QList<QString>::`) and of classes such as `QString`,
and Sonde's own frames, from the tool call that caused the stall, for example
(design [0085](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0085-folding-qt-and-sonde-frames.md)). In the JSON it
is one entry, `{"folded": 8, "modules": [...]}`, in place of the frames. The
application's own frames, and the bottom frame, are all kept.

A library that you built and installed among the system's, such as a framework
in `/usr/lib64`, isn't folded: on Linux, one that still has its symbol table is
taken for yours, since distributions strip theirs, and has `"own": true` in
`modules`. Strip it, and its frames are folded as the system's are.

**Names.** A frame is named only when the name can't be wrong; otherwise it
shows as module and offset, such as `myapp+0x3d40`:
- **macOS** names every function, the application's own static ones
  included. Where the linker merged identical functions into one, the name
  is one of them.
- **Linux** names exported functions, and those in the symbol table of the
  module's own file, which any build that isn't stripped has, with or without
  debug information. The file must be the one that was loaded: after a rebuild,
  or in a stripped binary, the application's frames that aren't exported are
  module and offset.
- **Windows** names frames from the PDBs it finds beside the modules, with
  file and line; a module without one is module and offset. Samples are
  taken on x64 only, not on arm64. Qt's PDBs come
  with its debug information, which the installer leaves out by default.

`sonde symbolize` names the rest, with `addr2line` (or `llvm-symbolizer`) on
Linux and `atos` on macOS, with file and line. With no argument it takes the
stall in progress and the last three stalls, or with `--last` only the stall in
progress, or else the newest; given a file (or
`-` for standard input), it reads stall events as JSON, or the record a crash
left beside the local socket
([the application crashed](connecting.md#the-application-crashed)). It first checks each
module's build ID against the file: if the application was rebuilt since,
it says so and leaves those frames unnamed rather than guess. It also leaves
unnamed the frames of a stripped library (one without a full symbol table,
such as most Linux distributions' Qt) that it can't name with a source line:
the only name it could give is the nearest exported function, often the
wrong one. Install the library's debug symbols to name them. The library frames
that it could name are then folded like the others; `--json` has every one.

**A closer look at an expected freeze.** Before an action you expect to
freeze the application, call `app_stall_arm`. For the next 10 seconds
(`forMs`), every stall from 100 ms on is sampled every 100 ms, up to 50
samples each; then the defaults apply again. Then act, and `event_wait` on
`stalls`. Short stalls on the way, such as the click's own, are reported
too, so look for the longest stall reported.

```bash
sonde app_stall_arm
sonde input_click '{"object": "exportButton"}'
sonde event_wait '{"sources": ["stalls"]}'
```

### A stall that lasts, and every thread

A stall's event comes when it ends, so one that never ends would give none.
Once a stall has lasted 2 s, the `stalls` source also reports it while it
lasts, with the main thread's samples so far and one stack of **every
other thread** (design
[0061](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0061-stalls-while-they-last-and-every-thread.md)): what the
other half of a deadlock is waiting on.

```text
warning stalls: The main thread has been blocked for 2.0 s, and still is; 2 stack sample(s) so far:
  at 272 ms:
    QSemaphore::tryAcquire(…)  (QtCore)
    Player::Supervisor::stallWithPool(…)  (stream-player)
    ...
Other threads, at 2.0 s:
  Thread (pooled) (thread 26547725):
    QBasicMutex::lockInternal()  (QtCore)
    Player::Supervisor::stallWithPool(int)::$_0::operator()() const  (stream-player)
    ...
  3 thread(s) idle in their event loop: sonde-io, s1-audio-queue, s1-video-buffer
  2 thread(s) of the system's own: thread 26544187, thread 26544188
```

- **Threads are named** as the system knows them; a `QThread` gets its
  `objectName`. A thread idle in its event loop or in a thread pool, or with
  only the system's own frames, is folded into a line. So is one waiting with
  none of the application's code on its stack, "waiting in Qt's or the
  system's code": a thread pool's thread waiting for a task where Qt's release
  build doesn't name `QThreadPoolThread::run`, or Qt's thread reading the X
  server. A thread with a frame of the application's is listed in full, even
  when it waits: it may be what the main thread waits for.
- **The event's data** has every thread (`data.threads`), and `ongoing: true`.
  A thread folded as idle has its `id`, `name` and `idle` but not its frames,
  which are the same each time; `event_read` with `"stacks": "full"` gives
  them (design
  [0200](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0200-the-other-threads-of-a-stall-in-fewer-bytes.md)).
- **Reading it while it lasts** needs WorkerThread mode (`SONDE_THREADED=1`),
  since only then does Sonde answer while the main thread is blocked: wait on
  it with `event_wait` on `stalls`. `app_status` has the same threads in
  `currentStall`, and its text says in a line where the main thread is. The
  answer to a call that has blocked the main thread for 30 s shows them as text. In
  ServerThread mode the event comes once the thread runs again, before the
  one that ends the stall.
- **The event that ends it** follows as before, with `reportedAt`: when the
  stall was reported while it lasted.
- **Its time is the moment the threads were captured.** Naming their frames
  comes after, and can take longer than the rest of the stall; the event still
  comes, before the one that ends it, and its `blockedMs` and "and still is"
  are of the capture (design
  [0172](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0172-an-ongoing-stall-decided-when-sampled.md)).
- **A delay that lasts** (every sample so far waiting in the event loop) is
  reported at `info`, "The main thread has waited 2.0 s for its timers, and
  still does", with `"delayed": true`.
- **Sooner or later:** `app_stall_arm`'s `ongoingAfterMs`, or
  `StallEventSource::setOngoingAfter()` (0 never).
- **Limits:** at most 64 threads, 64 frames each, 50 ms each. A thread that
  doesn't answer in time is listed as not sampled, in a line for each reason.
  On Linux, a thread that blocks Sonde's signal is listed at once, "as it
  blocks the signal", without the wait: Mesa's threads do, so an application
  that draws with Mesa has a dozen or more (design
  [0173](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0173-threads-that-block-the-signal.md)). So, under ThreadSanitizer on Linux, is a thread waiting on a
  lock: TSan holds the signal back until the thread wakes. A thread TSan gives
  the signal late has a sample from that later moment, with TSan's own frames
  at its top.
- **Folding needs names:** a thread is folded as idle when its event
  dispatcher's frame is named. On Windows that takes Qt's PDBs; without them
  an idle thread is listed in full.

**What it costs, and turning it off.** Nothing is sampled while the main
thread responds, nor while the server isn't listening. On macOS and Windows
the main thread is suspended for a few microseconds, and can't tell. On
Linux a sample is taken by a signal, `SIGURG`, which a debugger such as gdb
passes through without stopping (design
[0135](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0135-stack-samples-a-debugger-lets-through.md)): a blocking
call that the kernel doesn't restart, such as `poll()` or `nanosleep()`,
returns early with `EINTR`. Qt's own waits retry; code that doesn't would see
an error. If the application handles `SIGURG` itself, Sonde leaves it alone
and uses `SIGRTMIN + 3`, which gdb stops on until told
`handle SIG37 nostop noprint pass` (37 is the usual number; `app_status` says
which it is). If the application handles both, Sonde samples nothing.
`SONDE_STACK_SAMPLES_SIGNAL` names another signal, and then only that one is
tried. To turn samples
off, set `SONDE_STACK_SAMPLES=off`, or call
`server.setStackSampling(Sonde::StackSampling::Off)` in the application.
`app_status` says whether samples are on, and why not if they're off.

On Linux, on x86_64 and arm64, the signal handler only copies the thread's
registers and its stack, at most 1 MiB of it, and Sonde unwinds the copy once
the thread runs again, with the unwind tables of each module. The handler calls
no unwinder, so it is safe even while the thread registers unwind information
at run time, as Mesa's software OpenGL (llvmpipe) does for each shader it
compiles. Code with no unwind tables, such as what Qt's QML JIT compiles, is
followed by its frame pointer, so a sample goes on past JavaScript into the C++
that called it.

The copy is made with the `process_vm_readv()` system call. Where a sandbox
forbids it, and on other processors, the handler reads the stack with
`backtrace()`, which isn't guaranteed to be safe there: it can get stuck if
the signal comes while the thread registers unwind information.
If a handler ever gets stuck, Sonde stops waiting for it a tenth of a second
after its usual timeout, and takes no more samples until the application
restarts. `app_status` then says so.

On Windows the sampler suspends the thread only long enough to copy its
registers and stack, at most 1 MiB of it, and unwinds the copy once the
thread runs again. A stack deeper than that gives the frames that fit, which
are almost always more than the 64 a sample keeps. Sonde names frames with a
DbgHelp session of its own, apart from any the application has. DbgHelp's
functions aren't thread-safe, though, so an application that calls DbgHelp on
another thread while Sonde names frames can still clash with it. Crash
reporters usually do so only while the process crashes.

The stacks of the other threads are taken once per stall that lasts 2 s:
each is suspended for a moment on macOS and Windows, and on Linux gets the
signal once, with the same effect on its blocking calls, in threads that
weren't stalled at all. To keep sampling to the main thread, set
`SONDE_STACK_SAMPLES=main`, or call
`server.setStackSampling(Sonde::StackSampling::MainThread)`.

### A stall on purpose: `app_freeze`

To see what the application does while its window hangs, `app_freeze` blocks
the main thread for a given time (design
[0063](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0063-a-stall-on-purpose.md)). It answers first, then blocks,
so the agent can act during the freeze: click, type, or watch what piles up.
From stream-player, in the default threading mode:

```text
$ sonde app_freeze '{"ms": 2500}'
Freezing the main thread for 2500 ms, from now. Calls that need it wait for it; in ServerThread mode, nothing answers meanwhile. The stalls event that follows says cause app_freeze.
```

The messages of the `stalls` events that follow:

```text
app_freeze: The main thread has been blocked for 2.0 s, and still is; 2 stack sample(s) so far:
  ...
app_freeze: The main thread was blocked for about 2416 ms (reported while it lasted, at 2.0 s); 2 stack sample(s):
  at 857 ms:
    __semwait_signal  (libsystem_kernel.dylib)
    nanosleep  (libsystem_c.dylib)
    std::__1::this_thread::sleep_for(…)  (libc++.1.dylib)
    ...
```

- **`ms`** is from 1 to 60,000. The thread waits, as on a lock; it doesn't use
  a CPU. There is no way to end it early.
- **The `stalls` events it causes** start with "app_freeze:" and have
  `"cause": "app_freeze"` in their data; so does `app_status` while it lasts.
  The stack samples show Sonde's own frames, which the cause explains.
- **With `object`,** it freezes that object's thread instead: a thread with
  an event loop, from when the loop takes the request, or a thread that pumps
  a [port](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/extending.md#threads-without-an-event-loop), from its next
  `pump()`. Sonde watches only the main thread for stalls, so look for the
  effect instead: a queue that fills, a count that stops. From stream-player,
  freezing one decoder:

  ```text
  $ sonde app_freeze '{"ms": 1500, "object": "s1-video-decode.loop"}'
  Freezing thread s1-video-decode for 1500 ms, from its next pump() of its port.
  ```

  A thread that only publishes a snapshot can't be frozen: Sonde runs nothing
  there.
- **A real deadlock** needs the application's own code: `app_freeze` blocks
  one thread, and nothing else waits on it. stream-player's
  `stallWithPool(ms)` makes one with a pool thread.
