# 0015: Answering while the main thread is blocked

| | |
|---|---|
| **Status** | Implemented (phase 6 moved to 0016) |
| **Created** | 2026-11-29 |
| **Updated** | 2026-11-29 |
| **Implemented in** | Phases 1 and 2: "Make ToolCall thread-safe and give dispatch a catalog snapshot" (2026-11-29). Phase 3: "Move the transports and sessions to an optional worker thread" (2026-11-29). Phase 4: "Answer when the main thread is blocked: a start timeout and app_status" (2026-11-29). Phase 5: "Record events on the emitting thread and read them on the worker" (2026-11-29) |
| **Updates** | [0002](0002-core-server.md) (one thread; ToolCall; dispatch), [0005](0005-events.md) (events are recorded on the emitting thread) |
| **Updated by** | [0016](0016-main-thread-stack-samples.md) (takes over phase 6), [0110](0110-a-calls-log-before-its-reply.md) (a call's log before its reply) |
| **Related** | [0005](0005-events.md) and [0013](0013-models-state-and-layout.md) (the stall source, which stays independent), [0007](0007-limits-hardening-fuzzing.md) (limits) |

This was the first document written *before* its implementation. It
assumes you have read [architecture.md](../guide/architecture.md),
especially "Rules the code relies on".

- [The problem](#the-problem)
- [Goals and non-goals](#goals-and-non-goals)
- [The idea in one picture](#the-idea-in-one-picture)
- [Public API](#public-api)
- [Who owns what](#who-owns-what)
- [A tool call, step by step](#a-tool-call-step-by-step)
- [When the GUI thread doesn't answer](#when-the-gui-thread-doesnt-answer)
- [Tools that may run on the worker](#tools-that-may-run-on-the-worker)
- [Rules that replace "one thread"](#rules-that-replace-one-thread)
- [Starting and stopping](#starting-and-stopping)
- [Testing](#testing)
- [Phases](#phases)
- [Rejected alternatives](#rejected-alternatives)
- [Decisions](#decisions)
- [Implementation notes](#implementation-notes)

## The problem

All of Sonde runs on one thread, the one that owns the `Server`, which in
practice is the GUI thread. That keeps the code simple: no locks, and tool
handlers may touch widgets, Qt Quick items and models directly.

The price is paid exactly when an agent could help most. When the GUI thread
is blocked (a long computation, a synchronous network call, a deadlock, a
modal loop gone wrong), Sonde can't read the sockets either:

- a client's request hangs until the client gives up, with no explanation;
- `ping`, `initialize` and `tools/list` hang too, so the client can't even
  tell the application is alive;
- the `stalls` event source reports the freeze, but only after it ends.

An agent asked "why does the app freeze when I click Export?" sees nothing
while the freeze happens.

## Goals and non-goals

Goals:

1. **The protocol keeps working while the GUI thread is blocked.**
   `initialize`, `ping`, `tools/list`, `resources/list` and session handling
   answer at once.
2. **A tool call that the GUI thread can't start fails clearly.** For
   example: "the main thread has not responded for 4.2 s; it may be blocked
   (see app_status)". It does not hang.
3. **The agent can ask whether, and for how long, the GUI thread is
   blocked,** through a new `app_status` tool, while it is happening.
4. **Tool handlers don't change.** Every existing handler, ours and every
   user's, keeps running on the GUI thread, with the same `ToolCall` API.
5. **It is opt-in.** Without it, Sonde behaves and performs exactly as today.

Non-goals:

- Running ordinary tools on another thread. They touch GUI objects, which Qt
  only allows on the GUI thread.
- Inspecting objects while the GUI thread is blocked. It might be in the
  middle of changing them.
- A pool of worker threads. One is enough for a debugging server.
- Main-thread stack samples ("where is it stuck?"). That is the natural next
  step, but needs platform-specific code; see [Phases](#phases).

## The idea in one picture

```
 GUI thread (the Server's thread)            worker thread ("sonde-io")
 --------------------------------            --------------------------
 Server object, registries                   HttpTransport, LocalTransport
 tool handlers, resource readers   <--post--  sessions, JSON-RPC dispatch
 event sources, ObjectTree         --post-->  replies, notifications
 heartbeat timer  ----(atomic time)---------> "GUI unresponsive for N ms"
```

The worker owns everything that talks to clients. The GUI thread owns
everything that touches the application. They only exchange messages: queued
calls (`QMetaObject::invokeMethod(..., Qt::QueuedConnection)`), plus a few
atomics and immutable snapshots. Neither side reaches into the other's state.

## Public API

```cpp
// sonde/server.h
enum class ServerThreading {
    GuiThread,   ///< Everything on the server's thread (today's behaviour, the default).
    WorkerThread ///< Transports and dispatch on a worker; tools still on the server's thread.
};

/// Must be called before the first listen*() call; returns false (with a warning) afterwards.
bool setThreading(ServerThreading threading);
ServerThreading threading() const;

struct ServerLimits {
    // ... existing fields ...
    int guiResponseTimeoutMs = 5000; ///< WorkerThread only: a tool call the GUI thread hasn't
                                     ///< started within this time fails with an explanation.
};
```

The default comes from the environment: with `SONDE_THREADED=1` a new
`Server` starts in WorkerThread mode, unless `setThreading()` says
otherwise. A developer can switch it on without rebuilding, and the test
suite runs every test in both modes this way.

Everything else keeps its signature. A few functions change behaviour, all
from the GUI thread's point of view:

| Function | In WorkerThread mode |
|----------|---------------------|
| `listenHttp()`, `listenLocal()`, `close()` | Run on the worker. The GUI thread waits for the result (see rule 3). |
| `sessionCount()` | Reads an atomic counter the worker keeps. |
| `sessionStarted` / `sessionEnded` | Still emitted on the GUI thread, queued from the worker. |
| `addTool()`, `removeTool()`, `addResource()`, ... | Update the registry, then publish a new snapshot to the worker. |
| `sendLogMessage()`, `notifyResourceUpdated()` | Post to the worker, where the sessions are. Every event becomes a log notification this way, so events reach clients without the GUI thread touching sessions. |
| `setHttpAuthToken()` | Posts to the worker, which owns the token from the first `listen*()` on. |
| `isListeningHttp()`, `httpPort()`, `httpUrl()`, `isListeningLocal()`, `localServerName()` | Ask the worker, and wait (see rule 3). |
| Coalesced `list_changed` notifications | `addTool()` and the other registry changes post "this list changed" to the worker, which coalesces and sends them. |
| `ToolCall::finish()`, `reportProgress()` | May be called from any thread, in both modes (a change from today). |

## Who owns what

Every piece of state has exactly one owning thread. Only that thread
writes it.

| State (today in `ServerPrivate` / `Session`) | Owner | How the other thread sees it |
|---|---|---|
| Tools, resources, instructions, server info | GUI | An immutable `Catalog` snapshot (see below) |
| Sessions: protocol version, client info, log level, subscriptions, `notify` | Worker | Only through queued messages |
| Active tool calls per session (`activeCalls`) | Worker | Not at all |
| `ToolCallPrivate` | Shared, behind a mutex | See [the next section](#a-tool-call-step-by-step) |
| Transports, sockets, HTTP connections | Worker | Not at all |
| Event buffer, waiters (`events`, `waiters`) | GUI, until phase 4 | Phase 4: a mutex, so `events_*` can run on the worker |
| `list_changed` coalescing | Worker | The GUI thread posts "this list changed" |
| `events://` resource-update throttling (`eventResourceTimer`, `dirtyEventResources`) | GUI, with the event buffer | It calls `notifyResourceUpdated()`, which posts to the worker |
| Event sources, `LogEventSource`, `ObjectTree`, integrations | GUI | Unchanged |
| Heartbeat | GUI writes | The worker reads an `std::atomic<qint64>` |
| `ServerLimits` | GUI sets, before listening | Copied to the worker when it starts |

**The catalog snapshot.** `tools/list`, `resources/list`, `initialize` and
argument validation need the registries, which belong to the GUI thread. The
worker must not wait for the GUI thread to read them, because that is
exactly what fails while it is blocked. So:
- After every change, the GUI thread builds a new
  `std::shared_ptr<const Catalog>`, holding definitions and schemas but not
  the handlers, and swaps it in under a small mutex.
- The worker copies the pointer and reads the snapshot without any lock.
- Changes are rare (registration happens at startup), so copying is cheap.
- `list_changed` is sent once the new snapshot is published.

## A tool call, step by step

A call has two links, both `HomeLink`s from phase 1: one to the **GUI
thread**, which runs the handler and the cancel callbacks, and one to the
**worker**, which owns the session, sends the reply and progress, and keeps
`activeCalls`. In GuiThread mode both point at the same thread, so
everything runs inline, as it always has.

1. **On the worker,** the transport hands `tools/call` to dispatch.
   - Dispatch checks the session and the concurrent-call limit, and checks
     the arguments against the catalog snapshot.
   - It creates the `ToolCallPrivate`, records it in `activeCalls`, and
     notes the time.
2. **The worker posts the call to the GUI thread,** with
   `invokeMethod(guiContext, ...)`. Nothing waits.
3. **On the GUI thread:**
   - It looks the handler up in the real registry. The tool may have been
     removed since the snapshot; then it answers "unknown tool".
   - It marks the call **started**, creates `context()` (a GUI-thread
     QObject, as today), and runs the handler.
4. **The handler finishes the call,** now or later, from the GUI thread or
   any other. `finish()`:
   - takes the mutex, marks the call finished (a second `finish` does
     nothing), and takes the reply out;
   - posts the reply to the worker;
   - has the context deleted on the GUI thread.
5. **On the worker,** the reply is written to the client, and the call
   leaves `activeCalls`.

**Cancelling** (`notifications/cancelled`, or the session ending) starts on
the worker:
- It marks the call cancelled under the mutex. If the call has started, it
  posts the cancel handlers to the GUI thread, because handlers expect to
  run there, exactly as today.
- If the call hasn't started, the GUI thread will find it cancelled and
  never run the handler.
- Either way the call finishes silently on the worker, as cancelled calls
  always have. The cancel callbacks are posted, so they may run just after
  that: they mustn't assume the call is still in `activeCalls`.

## A resource read, step by step

`resources/read` is answered at once today, but resource readers belong to
the GUI thread, just as tool handlers do. In WorkerThread mode it takes the
same path as a tool call:

1. **On the worker,** dispatch checks the session, and posts the read to the
   GUI thread. The reply function waits on the worker. Other requests on the
   connection continue in the meantime; an HTTP POST simply stays open, as
   for an asynchronous tool.
2. **On the GUI thread,** it looks the resource up (it may have gone since)
   and runs its reader, then posts the response to the worker.
3. **On the worker,** the response is sent.

The start timeout of phase 4 applies here too, with the same message. Phase
5 can mark the `events://` resources thread-safe, like the `events_*` tools,
so they're read on the worker. In GuiThread mode the read stays
synchronous, as today.

**Progress** (`reportProgress()`) posts a notification to the worker.

## When the GUI thread doesn't answer

**The heartbeat.** A 100 ms timer on the GUI thread stores the current time
in an atomic. It uses the same idea as `StallEventSource`, but is a
separate timer: see [Decisions](#decisions). The worker computes "GUI
unresponsive for N ms" as now minus that time, minus 100 ms.

**The start timeout.** When dispatch posts a call, it starts a single-shot
timer on the worker of `guiResponseTimeoutMs`. If the call hasn't *started*
when it fires:
- the worker marks it cancelled, so a late start does nothing, and answers
  with a tool error:

  > The application's main thread has not responded for 5.3 s, so `window_screenshot`
  > could not run. It is probably blocked (a long computation, a synchronous
  > call or a deadlock). `app_status` reports how long; the `stalls` events
  > will say when it recovers.

- The timeout only covers *starting*. A call that started and is still
  running, such as a 30-second `event_wait` or an asynchronous tool waiting
  for the application, is not limited, as today.

**`app_status`**, a new tool that runs on the worker, returns:
- whether the GUI thread is responding, and for how long it hasn't been;
- the number of calls waiting to start, and how long the oldest has waited;
- the last few stall events, once phase 4 makes the buffer readable from
  the worker.

## Tools that may run on the worker

Some tools never touch the application: they read Sonde's own thread-safe
state. A new field marks them:

```cpp
// internal: ServerPrivate::ToolEntry, not the public ToolDefinition (see Decisions)
struct ToolEntry {
    // ...
    bool threadSafe = false; ///< WorkerThread mode: run the handler on the worker thread.
};
```

The handler of a `threadSafe` tool runs on the worker, and must not touch
GUI objects. In GuiThread mode the field does nothing. Built-in candidates:
- `app_status`;
- after phase 4, `event_read` and `event_wait`, so the agent can watch the
  log while the GUI thread is stuck. Log messages from other threads, and
  `stalls`, still arrive.

The flag stays internal at first (see [Decisions](#decisions)). If it is ever
made public, its documentation must say plainly what it promises.

## Rules that replace "one thread"

Rule 1 in architecture.md ("one thread") becomes these:

1. **Two threads, one owner per piece of state** (the table above). Change
   state only on its owning thread.
2. **Threads only exchange queued messages,** plus the heartbeat atomic, the
   catalog snapshot and the `ToolCallPrivate` mutex. Nothing else is shared.
3. **The worker never waits for the GUI thread.** Not with
   `BlockingQueuedConnection`, not with a mutex the GUI thread holds while
   running application code. The GUI thread may wait for the worker, in
   `listen*()`, `close()` and the destructor, because the worker never waits
   back, so this can't deadlock.
4. **Tool handlers, resource readers and cancel handlers run on the GUI
   thread,** unless the tool is `threadSafe`.
5. **No `QObject` is used from both threads,** and none is moved across them
   except the transports, which are created on the worker.

## Starting and stopping

- **Starting:** the first `listen*()` call in WorkerThread mode starts a
  `QThread` called "sonde-io", and creates the transports on it. It then
  waits for the listen result.
- **Stopping** happens in `~Server`, `close()` or at application exit, on
  the GUI thread:
  1. Ask the worker to close the listeners and every session, and wait. The
     sessions' calls are cancelled, and their cancel callbacks are posted to
     the GUI thread.
  2. Stop the thread, and wait for it to finish. This doesn't deadlock: the
     worker never waits for the GUI thread.
  3. Deliver the events posted to the server meanwhile
     (`QCoreApplication::sendPostedEvents(server)`), so the cancel callbacks
     from step 1 run now, before the registries go. Then clear the
     `HomeLink`s, and destroy the rest, as today.
- `HomeLink` gains one rule for this: code for the link's *own* thread always
  runs inline, even after the link is cleared. That is what lets `~Server`,
  in either mode, still run the cancel callbacks of calls it ends itself.
  Only *posts* from other threads are dropped once a link is cleared.
- **If the application exits while the GUI thread is blocked,** nothing new
  happens: the process just ends.

## Testing

- **Both modes, everywhere:** the core and GUI test programs run twice under
  ctest, once with `SONDE_TEST_THREADING=worker`. The fixtures read it and
  call `setThreading()`. Every existing test becomes a test of the new mode.
- **New tests:**
  - With the GUI thread blocked (a test tool that sleeps), `ping`,
    `initialize` and `tools/list` answer at once.
  - A call made while it is blocked fails after `guiResponseTimeoutMs` with
    the "not responded" message; `app_status` reports the block.
  - After the block, calls work again. A call that timed out doesn't run
    late.
  - Races: `finish` against `cancel`, a session ending during a call,
    `removeTool` while a call is queued, and destroying the server with
    calls in flight.
- **ThreadSanitizer:** a TSan build (`-fsanitize=thread`) of the whole suite
  in both modes. It is the only tool that sees data races; the existing
  UBSan and ASan runs can't. Phase 1 showed that it works against a normal
  Qt, not built with TSan, as long as every hand-over between threads goes
  through `HomeLink`. Its mutex makes the hand-over visible to TSan; see
  architecture.md, "`ToolCall` and `ToolCallPrivate`". The command is in
  developing.md's sanitizer section.
- **The fuzzers** drive `handleMessage` on one thread, as now. A second
  fuzz target sends messages through the worker while the GUI thread is
  busy.
- **The smoke test** gains a run with `SONDE_THREADED=1`.

## Phases

Each phase is a separate change that leaves everything working.

1. **Make `ToolCall` thread-safe.** A mutex in `ToolCallPrivate`;
   `finish()`, `cancel()` and `reportProgress()` safe from any thread.
   Nothing else changes. This is also useful on its own: async handlers that
   finish from a worker thread.
2. **The catalog snapshot,** used by dispatch in both modes. There's still
   only one thread.
3. **The worker thread.** `setThreading()`, the transports and sessions on
   the worker, tool calls posted to the GUI thread. The tests run in both
   modes, plus the TSan build.
4. **The heartbeat, the start timeout and `app_status`.**
5. **A thread-safe event buffer,** `threadSafe` tools, and `events_*` on the
   worker.
6. **Moved to [0016](0016-main-thread-stack-samples.md):** main-thread stack
   samples in `app_status` ("where is it stuck?"). They need platform-specific
   code with risks and decisions of their own, so they got a document of
   their own. 0015 is finished when phase 5 is.

Phases 1 and 2 are safe to do first, even if the rest waits. Both are done:
- **Phase 1:** `ToolCall` is thread-safe, with `HomeLink`.
- **Phase 2:** dispatch reads a `Catalog` snapshot, and `startToolCall()`
  is split from `handleToolsCall()`.

Their tests are in `tests/core/test_toolcall.cpp`. The full suite is clean
under ThreadSanitizer.

## Rejected alternatives

- **A helper that moves the whole `Server` to a worker thread.** Every GUI
  tool would then touch widgets and items from the wrong thread. That
  crashes now and then, rather than failing cleanly. It is the trap this
  design exists to avoid.
- **A second, tiny server on its own thread, answering only `ping` and
  status.** Clients connect to one endpoint, so they would need two MCP
  servers configured, and the main one would still hang.
- **Letting the bridge answer on the application's behalf.** It only covers
  the local socket. And the bridge can't tell "blocked" from "slow" without
  a heartbeat from the application, which needs the same thread.
- **`BlockingQueuedConnection` from the worker to the GUI thread for each
  call.** Simple, but the worker would block with the GUI thread, which
  defeats the purpose. It also deadlocks if the GUI thread ever waits for
  the worker.

## Decisions

The questions this proposal first left open, as decided:

1. **`guiResponseTimeoutMs` defaults to 5 seconds,** and is configurable
   through `ServerLimits`. Some applications do long-running work on the GUI
   thread on purpose; they raise it.
2. **GuiThread stays the default for now.** WorkerThread may become the
   default in a later release, but GuiThread remains an option for
   applications that won't allow the extra thread.
3. **`threadSafe` stays internal** (a field of the private tool entry, not of
   the public `ToolDefinition`) until someone needs it.
4. **The `stalls` source stays independent** of the threading mode and of the
   worker. It keeps its own timer on the GUI thread. The worker's heartbeat is
   a separate GUI-thread timer, so a busy worker can't skew the stall
   reports, and the stall reports don't depend on the server.
5. **Windows is out of scope.** The project is developed and tested on Linux
   and macOS. Nothing in the design is meant to rule Windows out, but it isn't
   tested there.

Phases 1 and 2 are approved to start.

## Implementation notes

**Phases 1 and 2** ("Make ToolCall thread-safe and give dispatch a catalog snapshot", 2026-11-29):
- **`HomeLink`.** A call finished on another thread posts its reply to the
  server's thread. It must not post to a `Server` that is being destroyed
  on its own thread, because `QMetaObject::invokeMethod` on such an object
  is a race. So posts go through `HomeLink`, whose mutex `~Server` takes to
  clear it before tearing anything down. This wasn't in the design; the
  lifetime question came up while writing phase 1.
- **ThreadSanitizer works against a normal Qt.** The design expected TSan to
  need a TSan build of Qt, because it can't see the locking inside an
  uninstrumented Qt's event queue. Phase 1's first TSan run reported every
  hand-over as a race: 11 false positives. A process-wide hand-over mutex,
  taken around each post and again before the posted function touches its
  captures, makes the ordering visible. The whole suite is now clean under
  TSan, so phase 3 won't need a special Qt. The rule that all hand-overs go
  through `HomeLink` follows from it.
- **The call's `context` is created in `startToolCall()`,** on the server's
  thread, not in `handleToolsCall()`. In phase 3 that code runs on the
  worker, and the context has to live where the handlers use it.
- **`startToolCall()` checks the registry again,** because a tool can be
  removed between dispatch reading the catalog and the call starting. It
  also skips calls cancelled before they started. Both are tested, single
  threaded for now.
- **`handleInitialize()`, `handleToolsCall()` and `startToolCall()` became
  `const`,** since they no longer touch the registries. clang-tidy asked for
  it.

**Before phase 3**, the design was checked against the code. Three things
were missing, and were added to the design above:
- **`resources/read`** was answered synchronously in dispatch. In worker mode
  it needs the posted path that tool calls take. This is the new section, "A
  resource read, step by step".
- **Replies** were sent through the *server's* thread in phase 1. In worker
  mode they must go to the worker, which owns the sessions, while handlers
  run on the GUI thread. Hence two links per call.
- **GUI-side functions that touch sessions:** `sendLogMessage()`, which every
  event goes through, `notifyResourceUpdated()`, the `list_changed`
  coalescing, the token, and the listening queries. They are now in the API
  table, with the thread each runs on.

Two smaller decisions were made at the same time:
- **`SONDE_THREADED`** sets the constructor's default, not just
  `listenFromEnvironment()`'s, so the test suite can run every test in both
  modes without changing the tests.
- **`HomeLink` runs same-thread code inline even once cleared** (see
  "Starting and stopping").

Phase 6 moved to [0016](0016-main-thread-stack-samples.md).

**Phase 3** (the worker thread):
- **A real bug, found by the new tests.** `addTool()` runs before
  `listen*()`, while the worker doesn't exist yet. So `scheduleListChanged()`
  queued its coalescing timer on the GUI thread, and the timer fired after
  the worker had started. `tools/list_changed` was then broadcast from the GUI
  thread to sessions owned by the worker. That wrote to their sockets from
  the wrong thread, and a tool reply on the same socket was lost. Qt only
  said "QSocketNotifier: Socket notifiers cannot be enabled or disabled from
  another thread", which a message handler with a backtrace traced back to
  `broadcast()`. The fix is that the timer's callback goes through `ioLink`
  again, so the flush runs wherever the sessions are by then.
  - **The lesson:** anything scheduled *before* the worker starts must
    re-check where to run when it fires. That is now in architecture.md.
- **`runOnIo()` needed the hand-over mutex too.** It waits through a
  `BlockingQueuedConnection`, whose semaphore TSan can't see, so the first
  TSan run in worker mode reported 811 warnings, all of this kind. The mutex
  is now taken on both sides, before and after the call, and TSan reports
  nothing, in either mode.
- **`SONDE_THREADED` as the constructor's default** let ctest run every test
  a second time in worker mode (suffix `.worker`), without changing a test:
  436 tests in all. They all passed before the new phase 3 tests were
  written. That says the tests rarely depend on timing, but it doesn't
  prove worker mode was in use, so `test_threading.cpp` checks that
  directly:
  - the protocol answers while the main thread sleeps;
  - handlers, readers and signals run on the main thread;
  - a call made during a block runs afterwards;
  - `~Server` runs the cancel callbacks.

  The registration itself went unchecked until 2026-12-28: CMake before
  4.4 drops the second variable of `ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SONDE_THREADED=1"`
  in `gtest_discover_tests`, so on Linux CI (CMake 3.31) and in the GCC
  image (4.3) every `.worker` test ran in the main thread again. The worker
  copies now take `SONDE_THREADED` from `ENVIRONMENT_MODIFICATION`, and the
  ctest `Tests.WorkerCopies` checks each one.
- **A test client on a plain `std::thread`** has to be a blocking one.
  `LocalClient` drives its socket with an event loop, which such a thread
  doesn't have.
- **The pre-push hook** runs the smoke test a second time with
  `SONDE_THREADED=1`.

**Phase 4** (the heartbeat, the start timeout and `app_status`):
- **Expiring is one step, not "mark cancelled, then answer".** The design
  had the worker mark a late call cancelled. But between the worker's check
  and its answer, the GUI thread could start the call, so it could both run
  and fail. `ToolCallPrivate::expire()` instead checks `started` and sets
  `finished` under the call's mutex, in the same step `finish()` uses
  (`complete(result, onlyIfNotStarted)`). `startToolCall()` sets `started`
  under the same mutex, and does nothing if the call has finished. So each
  call either runs or expires.
- **Resource reads** have no `ToolCallPrivate`, so a shared atomic state
  (waiting, started, timed out) does the same job, with a compare-exchange
  on each side. A late read answers with a JSON-RPC error, since a resource
  has no `isError` result.
- **The `threadSafe` flag came forward from phase 5,** because `app_status`
  needs it. It is not a field on the tool entry, as sketched: an internal
  `ServerPrivate::addThreadSafeTool()` registers the tool, and the catalog
  carries its handler, so dispatch on the worker can call it without the
  registry. Such a handler gets a `ToolCall` with its own context on the
  worker, and must use only the thread-safe entry points (architecture.md
  lists them).
- **`app_status` doesn't report stall events yet.** It needs the
  thread-safe event buffer of phase 5. It does report the threading mode,
  whether the main thread is responding (blocked for at most 250 ms counts
  as responding, so a busy frame doesn't), the time since its last
  heartbeat, the waiting calls, the sessions and the timeout. In GuiThread
  mode it says that it can only answer when the main thread does.
- **The timeout's clock is `std::chrono::steady_clock`,** not
  `QDateTime`, so a change of the system time can't expire calls.
- **The tests** block the main thread from inside a tool call, and make
  requests from a `std::thread` with the blocking client of phase 3:
  - a call that can't start in time fails during the block, and its handler
    never runs, not even after the block;
  - a resource read does the same;
  - a call that started in time may run longer than the timeout;
  - a timeout of 0 waits forever;
  - `app_status` reports a block while it lasts, and in GuiThread mode says
    which mode it is in.
- **One older test had a race in worker mode,** seen once under UBSan:
  `LimitsTest.ConcurrentToolCallLimit` finished a call and at once sent
  another, expecting a free slot. The slot is freed when the reply is sent,
  which in worker mode is posted to the worker, so the new call could come
  first. The server behaves correctly: a client that waits for the reply
  always finds the slot free. The test now waits for it.

**Phase 5** (the event buffer on the worker):
- **A thread-safe buffer was not enough.** Before this phase,
  `EventSource::emitEvent()` and the log handler queued an event from another
  thread to the source's thread, the main thread, before it reached the
  buffer. So during a block nothing new arrived, however thread-safe the
  buffer was. The design's "Log messages from other threads ... still
  arrive" assumed otherwise. Now an event is recorded on the thread that
  emits it:
  - `emitEvent()` emits `eventOccurred` on the calling thread, and the
    server receives it with a direct connection. This is a change to the
    public API's behaviour, documented on the signal: receivers that connect
    with a context object still get it on their own thread.
  - The log handler does the same for messages from other threads. Messages
    on the source's own thread are still queued, as before.
- **`EventBuffer`** replaces the buffer fields of `ServerPrivate`. It has a
  mutex, and is shared with the sources' connections, so an emission on
  another thread can't touch a half-destroyed server.
- **Recording only does bookkeeping.** `record()` can run inside the
  message handler, or inside a transport (a warning on the worker), so it
  must not send anything there. Under its mutex it numbers the event,
  appends it, and takes the waiters that match. It then posts one flush,
  always queued, even on its own thread (the new `HomeLink::post()`). The
  flush sends the log notifications in sequence order, answers the matched
  waiters, and throttles the `events://` updates. It goes through `ioLink`
  again, for the reason phase 3 found.
- **The resource-update throttle moved** from a `QTimer` on the server's
  thread to a single-shot timer on the sessions' thread, next to the
  sessions it notifies.
- **Whoever removes a waiter answers it.** A match, the timeout and a cancel
  can now happen on different threads, so each removes the waiter under the
  mutex, and only the one that removed it answers. `queryOrWait()` looks at
  the buffer and registers the waiter in one step.
- **`addThreadSafeResource()`**, beside `addThreadSafeTool()`, so the
  `events://` resources are read on the worker too. The catalog carries their
  readers.
- **`app_status` lists the last three stalls,** as the design planned once
  the buffer was readable from the worker.
- **Tests** (`test_threading.cpp`):
  - while the main thread is blocked, `event_read` returns an event and a
    log message emitted on another thread;
  - `event_wait` is answered by an event from another thread;
  - `events://` is readable;
  - `app_status` lists stalls;
  - a stress test has four threads emit 1200 events while a client reads and
    waits, and checks that every event is buffered and notified once, in
    order. It is meant for ThreadSanitizer, which reports nothing.

  The first three fail against the code before this phase.
- **Not done: the second fuzz target** from "Testing" (messages through the
  worker while the main thread is busy). The tests above, and the whole suite
  in both modes under TSan, cover the same ground for now.
