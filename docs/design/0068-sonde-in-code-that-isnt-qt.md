# 0068: Sonde in code that isn't Qt, and timing marks

| | |
|---|---|
| **Status** | Implemented (phase 1 in 1.12.0, phase 2, the gRPC adapter, in 1.13.0) |
| **Implemented in** | "Add timing marks, sonde marks and Sonde::Embedded (design 0068, phase 1)" (2026-12-07); "Wake a gRPC loop through its completion queue (0068, phase 2) (#11)" (2026-12-07) |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-13 |
| **Updated by** | [0102](0102-what-the-non-qt-api-lacks.md) (Sonde in code that isn't Qt), [0166](0166-marks-lost-and-marks-overwritten.md) (marks lost and marks overwritten) |
| **Related** | [0062](0062-threads-without-an-event-loop.md) (thread ports and snapshots), [0052](0052-objects-that-arent-qobjects.md) (stand-ins), [0015](0015-threaded-transport.md) (the server's thread), [0051](0051-a-docker-bridge-that-stays.md) (the Docker bridge), [0016](0016-main-thread-stack-samples.md) and [0061](0061-stalls-while-they-last-and-every-thread.md) (stalls) |

## Summary

Sonde lives inside a Qt application. A process with no Qt, such as a server written in
plain C++ around its own event loop, can't have it today, although
[0062](0062-threads-without-an-event-loop.md) already gave such code a header with no Qt
types. This design adds three things:
- **A library for code that isn't Qt:** one object that starts Sonde's server on a hidden
  thread of its own, with Qt inside it, behind a header with no Qt types. The application
  shows its state through 0062's thread ports and snapshots.
- **Timing marks:** a named point in time with a correlation id, taken from any thread in
  a few tens of nanoseconds, in Qt applications and in the new library alike. A new tool
  reads them, and `sonde marks` matches marks from several processes by id, to time each
  leg of a round trip.
- **An adapter for a gRPC completion queue,** the event loop of a gRPC C++ async server, so
  its thread can pump a thread port without polling.

The case that drives it: a Qt client sends a command over gRPC to a server with no Qt, the
server's state changes, and an update streams back to the client. How long does that take,
and where does the time go?

## Motivation

**The round trip.** Today the client can time the whole round trip itself, from sending to
seeing the update. It can't split it: how much is the request on its way, the server's
work, the update's way back, and the client's own handling. That split is what says where
to look. It needs a point in time taken in each process, on one clock, matched by the
command they belong to.

**The server.** It has no Qt, and its event loop is a completion queue: the thread blocks
in `CompletionQueue::Next()` and runs whatever tag comes out. To see its state, Sonde needs
to run inside the process and to get a turn on that thread at a safe point.

**What there is:**
- 0062's `ThreadPort` and `Snapshot` take no Qt types, but they live in `Sonde::Core`,
  which needs a Qt event loop and a `Server` that the application makes.
- A plain C++ application could do that itself today: link Qt, start a `std::thread`, make
  a `QCoreApplication` and a `Sonde::Server` on it. That's twenty lines of Qt that its
  authors don't know, with traps (which thread is Qt's "main" one, shutting down before
  `exit()`), and Qt types in its build.
- Events (0005) carry a wall-clock `QDateTime` to the millisecond. That's too coarse for
  legs of a few hundred microseconds, and the wall clock can step.

**Goals:**
- A C++ application with no Qt starts Sonde with a few lines, and builds with no Qt
  headers.
- Its threads show state through 0062's ports and snapshots, and a completion-queue thread
  pumps without polling.
- Any process with Sonde, Qt or not, takes timing marks cheaply enough to leave them in.
- An agent, or a person at a shell, gets each leg's timings across processes on one
  machine, with counts and percentiles, and is told when the clocks can't be compared.

**Non-goals:**
- **Rewriting Sonde's server without Qt.** QtCore and QtNetwork stay inside.
- **A C API.** The header is plain C++17 with standard types, as 0062's is; a C layer can
  wrap it later.
- **Clocks on different machines.** Marks are compared only within one kernel's clock.
  Comparing across machines needs synchronised clocks (PTP) and stays out.
- **Replacing tracing.** OpenTelemetry and similar tools trace across services and keep the
  data. Marks are for an agent's question now, in a running process; the design leaves room
  to export them later.
- **Marks taken by gRPC itself.** Interceptors could mark sending and receiving, but not
  "the state changed" or "the update was shown", which only the application knows. See
  [Alternatives](#alternatives-considered).

## Design

### The library: Sonde on a hidden thread

```cpp
#include <sonde/embedded.h>   // no Qt types

int main(int argc, char **argv)
{
    Sonde::EmbeddedServer sonde("order-server", "1.4.0");
    sonde.start();          // listens as SONDE_* in the environment say, as Qt applications do

    Server server;          // the application, unchanged
    server.run();
}                           // ~EmbeddedServer stops Sonde's thread and joins it
```

- **A new target, `Sonde::Embedded`,** a shared library with `<sonde/embedded.h>` and
  `<sonde/marks.h>`, plus 0062's `<sonde/threadport.h>`. Its public headers use no Qt
  type, so an application builds without Qt's headers or CMake package. It links QtCore,
  QtNetwork and `Sonde::Core` privately.
- **`start()`** starts a thread that makes the `QCoreApplication` and a `Sonde::Server`,
  calls `listenFromEnvironment()` (or listens as options say: `setLocalName()`,
  `setHttp()`, `setToken()`), and runs Qt's loop. It returns once Sonde listens, or false
  with `lastError()`. A process without the `SONDE_*` variables runs as if Sonde weren't
  there, as a Qt application does.
- **`stop()`, and the destructor,** quit that loop and join the thread. Sonde must stop
  before `main()` returns: Qt's static destructors would otherwise run while its thread
  does. The guide says so, and a debug build warns from an `atexit` handler if it hasn't.
- **One per process.** `start()` refuses if the process already has a `QCoreApplication`:
  such a process is a Qt application, and links `Sonde::Core` as one.
- **What the agent sees:** the tools of `Sonde::Core`. The tree holds the application's
  ports and snapshots (0062) as stand-ins. `object_inspect`, `object_set` and `state_wait`
  work on them; `app_info` names the process. GUI tools don't exist, as in any
  `QCoreApplication`.
- **Stalls:** Qt's main thread here is Sonde's own, which is never busy, so stall
  detection (0016, 0061) watches nothing useful and is off. A port's thread that stops
  pumping shows in how old its values are; watching it for stalls is a later step.
- **Qt's "main thread"** is, here, Sonde's hidden thread. I expect that to work for a
  `QCoreApplication` (unlike a `QGuiApplication`, which macOS ties to the process's first
  thread), but it isn't verified: the first phase checks it on Linux, macOS and Windows
  before anything is built on it ([question 1](#open-questions)).

### How Qt is linked

Dynamically, as any Qt application links it. The application's image needs QtCore and
QtNetwork and what they depend on (ICU among them on most Linux builds of Qt), which
`sonde-dev`'s Docker image already has. A
process that loads another Qt for its own reasons is a Qt application, and `start()`
refuses (above). A statically linked Qt inside, built in its own namespace (`-qtnamespace`),
would avoid both the dependency and a clash, but brings LGPL obligations for a static link
(the user must be able to relink) and a Qt build per platform: it can come later, if
someone needs it.

### Timing marks

```cpp
#include <sonde/marks.h>   // no Qt types; in Sonde::Core and Sonde::Embedded

// The client (a Qt application)
Sonde::mark("client.send", commandId);
stub->async()->Apply(&context, &request, &reply, ...);

// The server (no Qt), on its completion-queue thread
Sonde::mark("server.received", request.command_id());
apply(request);
Sonde::mark("server.applied", request.command_id());

// The client, when the update arrives and again when it is shown
Sonde::mark("client.update", update.command_id());
```

- **`Sonde::mark(name, id)`** records the name, the id, the time and the thread (the
  thread port's name if the thread has one, else the system's name for it, else its id). `id` is a
  `std::string_view` or a 64-bit integer. The application chooses it and carries it in its
  own messages: Sonde knows nothing of gRPC.
- **The time** is `std::chrono::steady_clock`, in nanoseconds: `CLOCK_MONOTONIC` on Linux,
  which processes on one kernel share, containers included.
- **Cost:** a clock read, one atomic add and a copy into a fixed slot. No lock, no
  allocation, no system call beyond the clock (a vDSO call on Linux). It never waits, so it
  is safe on a completion-queue thread and in a real-time one.
- **Storage:** a ring of fixed slots per process (65,536 by default,
  `Sonde::setMarkCapacity()` before the first mark). A slot holds a name of up to 31 bytes
  and an id of up to 39 (a UUID fits); longer ones are cut and flagged. When the ring is
  full the oldest marks go, and the reader says how many it lost. Each slot has a sequence
  number, so a reader skips a slot being written rather than reading half of it.
- **Before Sonde listens:** marks are kept anyway. In a process where Sonde never starts,
  `mark()` costs the same and nobody reads the ring.
- **Off in a build:** `SONDE_NO_MARKS` defines `Sonde::mark` as nothing, for a release
  build that wants no trace of it.

### The clock, and when it can't be compared

Two processes' marks can be subtracted only on the same clock. Each process says which
clock it has:
- **Linux:** the kernel's boot id (`/proc/sys/kernel/random/boot_id`), and the offset of its
  time namespace (`/proc/self/timens_offsets`). Docker doesn't give containers a time
  namespace by default, so the offset is usually 0; when it isn't, `sonde marks` adds it.
- **macOS and Windows:** the boot time (`kern.boottime`; on Windows the system time less
  `GetTickCount64()`, to the second), enough to tell two machines apart.

`sonde marks` refuses to subtract marks from different clocks and says why. The common way
to meet it: a client on macOS and a server in Docker Desktop, which runs containers in a
Linux virtual machine with a kernel, and a clock, of its own.

### Reading marks: `mark_read`

A new tool in `Sonde::Core` (the output shows the shape; the numbers are made up):

```text
mark_read {"after": 18231, "names": ["server.*"], "limit": 2000}
clock linux boot=6f1c… timens=0  lost=0  next=20231
1733500123456789012 server.received 7f3a… t=cq-0
1733500123459012345 server.applied 7f3a… t=cq-0
…
```

- **One line per mark:** time in nanoseconds, name, id, thread. Compact, because a
  measurement reads thousands.
- **`after`** is a cursor, so a reader takes each mark once; **`names`** filters by name,
  with `*`; **`limit`** caps the reply (default 2,000, at most 10,000).
- **The first line** gives the clock, the marks lost to a full ring, and the next cursor.

Its description should cost about 250 bytes of the tool list's budget (23,400 bytes);
if that doesn't fit, words are cut elsewhere, as for any new tool.

### Matching across processes: `sonde marks`

The numbers below are made up, to show the shape:

```text
$ sonde marks --app client --app server=docker:grpc-server \
      --legs client.send,server.received,server.applied,client.update --for 30
                                    count     p50      p90      p99      max
client.send → server.received       4,812   182 µs   240 µs   611 µs   2.1 ms
server.received → server.applied    4,812    41 µs    77 µs   190 µs   1.4 ms
server.applied → client.update      4,809   305 µs   498 µs   1.2 ms   9.8 ms
client.send → client.update         4,809   531 µs   820 µs   2.0 ms   11 ms
unmatched: 3 ids reached server.applied but not client.update
```

- **Several applications at once:** each `--app` names one, as `sonde` names one today: the
  project's own (bare), `local:NAME`, `url:URL`, `docker:CONTAINER[:SOCKET]`, with an
  optional label before `=`.
- **`--legs`** gives the order of the marks; each consecutive pair is a leg, and the whole
  is the last line. Marks are matched by id. An id missing a mark is counted as unmatched,
  by where it stopped.
- **`--for SECONDS`** reads marks taken from now on, for that long; without it, the marks
  already in the rings. `--json` prints every matched id's times, for an agent's own
  analysis or a chart.
- **Within one process** it works the same with a single `--app`.

An agent runs it from a shell. Through MCP alone it would call `mark_read` on each server
and match the marks itself, at a cost in tokens that grows with the count.

### The gRPC completion-queue adapter

```cpp
#include <sonde/grpc.h>   // header-only; the application links gRPC, not Sonde

Sonde::CompletionQueuePort port("cq-0", *cq);   // a ThreadPort, woken through the queue
port.addObject({ "Orders", "orders", [this] { return values(); } });

void* tag; bool ok;
while (cq->Next(&tag, &ok)) {
    if (port.handles(tag))   // Sonde's wake: pumps the port, here, at a safe point
        continue;
    static_cast<Call*>(tag)->proceed(ok);
}
```

- **A `ThreadPort` (0062) whose wake sets a `grpc::Alarm`** on the queue, due now. The
  alarm's tag comes out of `Next()` on the loop's thread, which calls `handles(tag)`; that
  pumps the port and returns true.
- **One alarm in flight at most:** an atomic flag coalesces wakes, so a burst of requests
  costs one tag. The adapter cancels the alarm when it goes, before the queue is shut down
  and drained.
- **Header-only,** so `Sonde::Embedded` doesn't link gRPC, whose ABI differs between
  versions and builds. CI builds it against the version Ubuntu's `libgrpc++-dev` has; the
  oldest gRPC it supports is set then.
- **A loop that uses `AsyncNext()` with a deadline** doesn't need it: it calls
  `port.pump()` each time round, and a request waits at most until the deadline. The guide
  shows both.
- **Several queues, several threads:** one adapter per queue and thread, each a port with
  its own name.

Marks don't need the adapter: `mark()` works on any thread. The adapter is for inspecting
the server's state on its own thread.

### The example, tests and guides

- **An example with no gRPC, built everywhere:** `examples/plain-server`, a server in plain
  C++ with its own small loop, which pumps a port and marks each command, and a Qt client
  that sends commands over a local socket and marks them. CI builds and drives both on
  Linux, macOS and Windows, and the smoke test runs `sonde marks` across them.
- **The gRPC adapter** is built and tested only when CMake finds gRPC
  (`SONDE_BUILD_GRPC_EXAMPLE`); the Linux CI job installs `libgrpc++-dev` and runs a small
  gRPC server with the adapter.
- **Tests:** `mark()` from many threads while a reader reads (under TSan); a full ring
  loses the oldest and says so; long names and ids are cut and flagged; `EmbeddedServer`
  starts, answers and stops in a process without Qt in `main()`, and refuses in one with a
  `QCoreApplication`; marks matched across two processes; different clocks refused. The tool
  sweep (0060) gains `mark_read`.
- **Guides:** a new guide, "Sonde in code that isn't Qt" (the library, ports, the adapter);
  marks and `sonde marks` in tools.md and using.md; features.md, the changelog,
  architecture.md's map.

### Compatibility (1.x)

Additions only: a target, three headers, a tool and a command. Nothing changes for
existing applications, except one tool more in their tool list.

### Phases

1. **The library and marks:** `Sonde::Embedded`, `<sonde/marks.h>`, `mark_read`,
   `sonde marks`, the plain-server example. This alone answers the round-trip question.
2. **The gRPC adapter,** with its CI job: for inspecting the server's state on its own
   thread.

## Alternatives considered

- **A guide, and no library:** show how to start Qt and a `Sonde::Server` on a thread of
  one's own. No new target, but every application repeats the traps, and its build needs
  Qt's headers and CMake package.
- **Sonde's server without Qt:** an MCP server, HTTP and local sockets in plain C++. A
  rewrite of `Sonde::Core`, in two copies from then on.
- **A separate process** that the server talks to over a pipe: no Qt in the server at all,
  but its state would have to be sent out, every read would cross processes, and the
  process would have to be started and found.
- **Marks as events (0005):** no new tool, but events have millisecond wall-clock times,
  go through Qt's thread with an allocation each, and would push everything else out of the
  event buffer during a measurement.
- **Marks through gRPC interceptors:** automatic for sending and receiving, but they can't
  see the state change or the update being shown, and they'd tie Sonde to gRPC's
  experimental interceptor API. An application can call `mark()` from its own interceptor.
- **Exporting to OpenTelemetry instead:** spans across services, kept in a collector. Much
  more to set up for a question asked now, and its spans don't share a monotonic clock
  across processes. An exporter from marks to spans can come later.
- **Only `mark_read`, with the agent matching:** no new command, but matching thousands of
  marks by id through tool replies costs tokens and is easy to get wrong.
- **Waking the completion-queue thread by polling:** `AsyncNext()` with a short deadline
  just for Sonde. Costs wakeups for nothing, and changes the loop's timing.

## Decisions as proposed

1. **A library with Qt inside on a hidden thread,** `Sonde::Embedded`, with no Qt types in
   its headers. *Alternatives:* a guide only; a server without Qt; a separate process.
2. **Qt linked dynamically;** `start()` refuses in a process that already has a
   `QCoreApplication`. *Alternative:* a static, namespaced Qt inside.
3. **The names:** target `Sonde::Embedded`, class `Sonde::EmbeddedServer`, header
   `<sonde/embedded.h>`. *Alternatives:* `Sonde::Host`, `Sonde::Standalone`.
4. **Stall detection off** in the library. *Alternative:* watch a port's thread for stalls
   now (a later step as proposed).
5. **Timing marks** in `Sonde::Core` (so Qt applications have them too), on
   `steady_clock`, in a lock-free ring of fixed slots, never waiting. *Alternative:* marks
   as events.
6. **The clock check:** boot id and time-namespace offset; marks from different clocks are
   refused. *Alternative:* trust the user.
7. **A tool, `mark_read`,** compact lines after a cursor. *Alternative:* no tool, with marks
   read only by the command (it would then need a way in other than a tool).
8. **`sonde marks`** matches by id across several `--app`s and prints legs with
   percentiles. *Alternative:* the agent matches through `mark_read`.
9. **The gRPC adapter header-only,** a port woken by one coalesced `grpc::Alarm`.
   *Alternative:* a compiled `Sonde::Grpc` library linking gRPC.
10. **The examples:** plain-server everywhere, a gRPC server on Linux CI only.
    *Alternative:* a gRPC example on every platform (gRPC's build is heavy on macOS and
    Windows runners).
11. **Two phases:** the library and marks first, the adapter second. *Alternative:* one.
12. **The release:** 1.12.0 after phase 1, 1.13.0 after phase 2. *Alternative:* one
    release when both are done.

## Decisions

All twelve settled as recommended (2026-12-06).

1. **A library with Qt inside on a hidden thread,** `Sonde::Embedded`, with no Qt types in
   its headers.
2. **Qt linked dynamically;** `start()` refuses in a process that already has a
   `QCoreApplication`.
3. **The names:** target `Sonde::Embedded`, class `Sonde::EmbeddedServer`, header
   `<sonde/embedded.h>`.
4. **Stall detection off** in the library.
5. **Timing marks** in `Sonde::Core` (so Qt applications have them too), on
   `steady_clock`, in a lock-free ring of fixed slots, never waiting.
6. **The clock check:** boot id and time-namespace offset; marks from different clocks are
   refused.
7. **A tool, `mark_read`,** compact lines after a cursor.
8. **`sonde marks`** matches by id across several `--app`s and prints legs with
   percentiles.
9. **The gRPC adapter header-only,** a port woken by one coalesced `grpc::Alarm`.
10. **The examples:** plain-server everywhere, a gRPC server on Linux CI only.
11. **Two phases:** the library and marks first, the adapter second.
12. **The release:** 1.12.0 after phase 1, 1.13.0 after phase 2.

## Implementation notes

### Qt on a hidden thread (open question 1), 2026-12-06

A probe program, built against `Sonde::Core` on macOS (Qt 6 from Homebrew) and on Linux
(the `sonde-dev` image), made a `QCoreApplication` and a `Sonde::Server` on a
`std::thread`, while `main()`'s thread kept pumping a `ThreadPort` of its own. `sonde
--local NAME` then called `object_tree` and `object_inspect` (the port's object) on it.
On both:

- **When nothing touched Qt first,** Qt took the hidden thread as its main thread
  (`QThread::isMainThread()` true there), with no warning; timers, a `QTcpServer`, Sonde's
  local socket and a port made on `main()`'s thread *after* the start all worked, and the
  thread quit and joined cleanly.
- **When `main()`'s thread touched Qt first,** by making a `ThreadPort` before the start
  (its constructor calls `QThread::currentThread()`), Qt took `main()`'s thread as its main
  one and warned "QApplication was not created in the main() thread". The calls still
  worked, but Sonde's own code assumes the application object's thread is Qt's main
  thread, so this must not happen.

So `ThreadPort` and `Snapshot` must not touch Qt until a `QCoreApplication` exists: they
find their `QThread` on the first pump or read after Sonde starts. `Sonde::mark()` never
touches Qt. Then the order of `start()` and the application's own Sonde calls doesn't
matter. `start()` also refuses, with a clear error, if it finds itself not Qt's main
thread after making the application object.

### Timing marks and `mark_read`, 2026-12-06

- **A ring per thread, not one per process.** One shared ring has writers that meet when
  it wraps, and a slow writer's slot can then be torn. With a ring per thread each has one
  writer, a seqlock per slot, and every field an atomic (so TSan and the C++ memory model
  are satisfied). A global counter numbers the marks, so the reader orders them and counts
  the lost. A ring whose thread ended is given to the next new thread. So
  `setMarkCapacity()` sets each thread's ring (8192 by default, about 800 KB) and applies
  to threads that mark after the call, rather than only before the first mark.
- **Names up to 32 bytes, ids up to 40,** since the lengths are stored apart.
- **A thread port names its thread** in marks; a snapshot doesn't, since it may be made on
  another thread.
- **`mark_read` is listed only once the process has taken a mark** (decided 2026-12-06).
  Even cut to 412 bytes, it took the tool list 407 bytes over its budget, which had 5 to
  spare. The first mark, on whatever thread, queues the tool's registration to the
  server's thread, which then sends `tools/list_changed`. An application that never marks
  pays nothing.
- **A new group, `mark`,** in the naming rule of 0027.
- **Times as offsets:** each mark is `[ns after baseNs, name, id, thread]`, with `baseNs` a
  string, because nanoseconds since boot pass 2^53 after about 104 days, beyond what a
  JSON number holds exactly in many parsers.

### The rest of phase 1, 2026-12-07

- **`sonde marks` takes its applications as arguments,** `[LABEL=]WHERE` with WHERE
  `here`, `local:NAME`, `url:URL` or `docker:CONTAINER[:SOCKET]`, rather than a repeated
  `--app` (open question 3): the command parser takes one value per option, and the
  arguments read as well. Other commands keep `--url`, `--local` and `--docker`. Without
  `--legs` it counts each application's marks by name.
- **`mark_read`'s cursor:** marks are numbered from 1, `after` is the last one read, and
  `next` is the cursor for the next call. `sonde marks --for` first moves each cursor past
  the marks there already are.
- **Sonde::Embedded is linked two ways.** With static libraries (the default), it is a
  shared library holding all of Sonde::Core (`WHOLE_ARCHIVE`), whose marks and ports it
  exports; its package component needs no Qt to build against
  (`CMAKE_DISABLE_FIND_PACKAGE_Qt6` in the package test). With `BUILD_SHARED_LIBS`, it
  links the shared Sonde::Core beside it, without Core's usage requirements
  (`$<LINK_ONLY:...>`); the package then finds Qt for it. On Windows a static Sonde::Core
  marks nothing for export, so Sonde::Embedded needs `BUILD_SHARED_LIBS` there.
- **`start()` meets Qt first.** It calls `QThread::currentThread()` on its thread before
  asking `QThread::isMainThread()`: Qt records its main thread when a thread first meets
  it, and until then `isMainThread()` is false everywhere. Found when the first version
  refused to start in the example.
- **A `ThreadPort` looks up its `QThread` only once a `QCoreApplication` exists,** in its
  constructor or at a pump. In a Qt application nothing changes.
- **The example, `examples/plain-server`:** a server in plain C++ whose loop waits in
  `select()` and is woken through a datagram to a socket of its own, and a Qt client. The
  smoke test times its legs with `sonde marks` and then makes each command 2 ms slower
  through the loop's port: the server's own leg must then take at least 2 ms, a bound that
  holds however busy the machine is.
- **stream-player marks its decoding,** so the tool sweep (0060) calls `mark_read`, read
  while decoder threads mark.
- **Tests:** [test_marks.cpp](../../tests/core/test_marks.cpp) (as above, and `mark_read`
  end to end), [test_embedded.cpp](../../tests/embedded/test_embedded.cpp) (a process
  whose `main()` never meets Qt; each test in its own process), the smoke test, and the
  package test, which builds and runs an application with no Qt against the install.

### The gRPC adapter (phase 2), 2026-12-07

- **`stop()`, beyond the design's API.** The design had the adapter cancel its alarm when
  it goes, before the queue is shut down. Two things in gRPC rule that out. An alarm set on
  a queue that is shutting down is an error (an assertion in gRPC), so the alarms must
  stop *before* `Shutdown()`, while the port must still exist; and a cancelled alarm's tag
  still comes out of the queue, so a port destroyed first would leave a tag that nothing
  recognises, which the loop would take for one of its own calls. So the order is the one
  gRPC asks for any tag: `stop()` (which retires the wake function, waiting for a wake
  running just then), `Shutdown()`, drain with every tag passed to `handles()`, then
  destroy the port. The destructor calls `stop()` too, and a debug build asserts that no
  alarm is left.
- **The flag is cleared when the tag comes out, before the pump.** A pump runs only what
  had come in when it began, so a request arriving during it must set the next alarm.
  Clearing the flag after the pump lost such a request until an unrelated wake; a test
  posts a request from inside another and fails that way.
- **The alarm is reused:** one `grpc::Alarm` per port, set again once its tag has come
  out, as gRPC allows. A second `Set()` while it is set aborts in gRPC, which is how a
  test that drops the coalescing fails.
- **The tag is the alarm's address,** which only the port has; `handles()` compares it.
- **`SONDE_BUILD_GRPC_EXAMPLE` is off by default,** rather than on wherever CMake finds
  gRPC, and when on it requires gRPC: CI turns it on for Linux, so a gRPC that CMake can't
  find fails the build there instead of skipping the adapter's tests quietly. It also
  builds `tests/grpc/test_grpcport.cpp` and adds `<sonde/grpc.h>` to the header check.
- **Debian's and Ubuntu's gRPC CMake package** (1.51) links `protobuf::libprotobuf`
  without finding Protobuf, and checks that `grpc_cpp_plugin` exists: the build finds
  Protobuf first, and CI installs `libprotobuf-dev` and `protobuf-compiler-grpc` beside
  `libgrpc++-dev`. 1.51 is the oldest gRPC supported.
- **The example uses gRPC's generic async API** (`AsyncGenericService`, `GenericStub`),
  so it needs no `.proto` or generated code; a generated async service is served the same
  way. It is POSIX only (it waits for SIGTERM with `sigwait()`), and the smoke test drives
  it: woken while idle, the client's calls counted on the loop, `object_set` through the
  port, and a clean exit on SIGTERM.
- **Tests:** [test_grpcport.cpp](../../tests/grpc/test_grpcport.cpp). Each was checked
  against the code broken the way it describes: without coalescing (gRPC aborts), with the
  flag cleared after the pump, and with a `stop()` that does nothing.
- **Under TSan (open question 2),** with Debian's gRPC 1.51, which isn't built with TSan,
  in the TSan Qt image: the tests, 60 times in each threading mode, report nothing in
  Sonde's code. The one report is inside Abseil's deadlock detector
  (`GraphCycles::GetId`, under `absl::Mutex`), between gRPC's timer thread and the loop's,
  where TSan can't see the locking of uninstrumented code. The example's server and its
  client, which has no Sonde at all, report races inside gRPC's own poller and channel
  arguments, for the same reason, and none with a frame of Sonde. So the weekly TSan run
  doesn't build the adapter: it would need a gRPC built with TSan in its image, which can
  come if the adapter grows.

## Open questions

1. **Qt on a thread that isn't `main()`'s.** Answered for macOS and Linux: it works, as
   long as nothing touched Qt on `main()`'s thread first (see the implementation notes).
   Windows is checked by phase 1's test in CI. If it fails there, the fallback is the
   application calling `Sonde::EmbeddedServer::run()` from `main()` on a thread it gives up
   to Sonde.
2. **`grpc::Alarm::Set()` from another thread.** The wake is called from Sonde's thread
   while the loop's thread may be in `Next()`. gRPC's completion queue is thread-safe, but
   I haven't found the alarm documented as safe to set from a thread other than the one
   that cancels or destroys it. The adapter's flag keeps a set and a cancel from
   overlapping: `stop()` waits for a wake running just then, and the alarm is destroyed
   only after it. Answered as far as an uninstrumented gRPC allows: no report in Sonde's
   code under TSan (see the implementation notes).
3. **`--app`'s syntax** for `sonde marks`: settled as arguments (see the implementation
   notes). Whether other commands should accept the same forms, so that one project can
   name both its client and its server, is left for later.

## References

- Thread ports and snapshots: [0062](0062-threads-without-an-event-loop.md),
  [threadport.h](../../src/core/sonde/threadport.h).
- The server and its threads: [server.h](../../src/core/sonde/server.h),
  [0015](0015-threaded-transport.md).
- The Docker bridge: [0051](0051-a-docker-bridge-that-stays.md).
- gRPC's async API: `grpc::CompletionQueue`, `grpc::Alarm`.
