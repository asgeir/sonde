# 0062: Threads without an event loop

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Reach threads without an event loop: thread ports and snapshots" (2026-12-06) |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-13 |
| **Updates** | [0059](0059-objects-on-worker-threads.md) (objects on worker threads) |
| **Updated by** | [0102](0102-what-the-non-qt-api-lacks.md) (thread ports), [0165](0165-a-stand-ins-own-values.md) (a stand-in's own values), [0174](0174-a-port-request-that-takes-its-time.md) (how long a port's request may take), [0201](0201-signals-of-a-port-object.md) (signals of a port object) |
| **Related** | [0057](0057-a-pipeline-with-worker-threads.md) (question 7) and [its field test](../field-tests/stream-player.md), [0052](0052-objects-that-arent-qobjects.md) (stand-ins), [0061](0061-stalls-while-they-last-and-every-thread.md) (every thread's stack) |

## Summary

Sonde reaches an object of a worker thread through that thread's event loop (0059). Two
kinds of thread have none, and stay out of reach:
- **A thread that loops on work of its own,** such as a `QThread` whose `run()` takes
  packets from a queue: it could do something for Sonde between two pieces of work, if it
  were asked.
- **A thread that must never wait or run anyone else's code,** such as an audio callback
  or a plain `std::thread` driving hardware: it can only hand over what it knows.

This design gives each a small API, in a header with no Qt types, so code that doesn't use
Qt can call it:
- **A thread port** that the thread *pumps*: Sonde queues its requests, and the thread runs
  them when it calls `pump()`, at a point where its own state is consistent. `object_inspect`,
  `object_set`, `object_invoke` and `signal_watch` then work on its objects as they do on an
  event-loop thread's.
- **A snapshot** that the thread *publishes*: a few named values, handed over without ever
  waiting. Sonde shows them, with how old they are.

What a thread offers appears in the object tree as stand-ins (0052), named by the thread.

## Motivation

From the stream-player field test (0057's question 7, "Threads without Qt"):
- **The audio device's thread** has no Qt and no object. Both runs chasing its drift worked
  out its real tick period from audio played against wall time. One called the lack
  "expected".
- **The decoders' threads** loop on a queue with no event loop, so since 0059
  `object_inspect` on a decoder's own objects says "lives on thread s1-audio-decode, which
  didn't run the request within 5 s".

What there is today:
- **Atomics read from the main thread:** stream-player's device keeps its counters in
  `std::atomic`s, behind properties of an object on the main thread. Every value must be
  foreseen, and kept atomic, by the application's author.
- **Stand-ins (0052)** show things that aren't QObjects, but read their properties on the
  main thread, which for such a thread would race.
- **Stack samples (0061)** show where such a thread is during a long stall, but not its
  state.

**Goals:**
- A thread with no event loop can let Sonde read, write and call its objects, on its own
  thread, at points it chooses.
- A thread that must never wait can show its state, at no risk to its timing.
- Code without Qt can use both.

**Non-goals:**
- **A C API.** The header is plain C++ with standard types, so a C layer can wrap it later
  (the idea of Sonde for applications that aren't Qt, after 2.0's spec map).
- **Reaching a thread that does neither,** without the application's help.
- **Signals of a thread without Qt:** it has none. `signal_watch` covers a pumped thread's
  QObjects.

## Design

### A thread port: requests run at a safe point

```cpp
#include <sonde/threadport.h>   // no Qt types

void DecoderLoop::run()
{
    Sonde::ThreadPort port("s1-audio-decode");     // on this thread; goes with it
    port.setWake([this] { m_decoder->wake(); });  // to be pumped while it waits
    port.addObject({ "Decoder", "s1.audio.1.decode-loop",
                     [this] { return Sonde::Values{ { "queued", m_queued }, { "keyFrame", m_waitingForKey } }; },
                     [this](const std::string &name, const Sonde::Value &v) { return set(name, v); } });
    while (auto packet = m_decoder->take()) {
        port.pump();                              // here its state is consistent
        m_decoder->decode(*packet);
    }
}
```

- **`pump()`** runs what Sonde has queued for this thread, then returns. With nothing
  queued it is one atomic load. It runs at most what has come in so far, so it can't be
  kept busy.
- **`setWake()`:** a thread that waits for work (here on a `QWaitCondition`) doesn't call
  `pump()` while it waits. Sonde calls the wake function after it queues a request, and the
  application wakes the thread, which pumps and goes back to waiting.
- **Its objects:** `addObject()` gives a class, a name, and functions that read its values
  and, optionally, write one. Sonde calls them only inside `pump()`, on this thread.
- **QObjects of the thread:** a QObject that lives on a `QThread` with a port is reached
  through the port too: `object_inspect`, `object_set`, `object_invoke` and `signal_watch`
  queue their work to it instead of the event loop that isn't there. (In stream-player the
  decoder object stays on the main thread; its loop's state is the port's own object.)
- **Time limits:** a request the thread doesn't pump within `guiResponseTimeout` (5 s)
  fails, as 0059's do, saying the thread didn't pump.
- **When the port goes** (the thread ends), its objects leave the tree, and requests still
  queued fail with "the thread has ended".

### A snapshot: state handed over without waiting

```cpp
void AudioDevice::run()
{
    Sonde::Snapshot state("s1-audio-device", "AudioDevice");
    while (!m_stopping) {
        tick();
        state.publish({ { "tickMs", tickMs }, { "ringFill", fill }, { "lateMs", lateMs } });
    }
}
```

- **`publish()` never waits.** It takes a lock only if no reader holds it (`try_lock`), and
  otherwise drops this snapshot; the next one gets through. It allocates nothing beyond the
  values it is given: in a real-time thread, publish numbers.
- **Sonde reads the latest** on the main thread, at any time, and shows each value with the
  snapshot's age: `updatedMsAgo`. A thread that stopped publishing shows a growing age.
- **Read-only:** a snapshot has no write and no method. Driving such a thread is for a
  port, on a thread that can take requests.

### Values

`Sonde::Value` holds nothing, a `bool`, a 64-bit integer, a `double` or a `std::string`;
`Sonde::Values` is a map of them by name. Sonde shows them as JSON, as it shows any property.

### Where they appear

Each port and each snapshot is a stand-in under the application object, with the thread's
name and class `Sonde::Thread`; a port's objects are stand-ins below it, a snapshot's values
its properties:

```text
@0x6000… Sonde::Thread#s1-audio-decode
  @0x6000… Decoder#s1.audio.1.decode-loop
@0x6000… AudioDevice#s1-audio-device  (snapshot, 12 ms old)
```

Specs, `object_tree`, `object_inspect` and `state_wait` work on them as on any stand-in;
for a port's objects, every read runs on the thread through `pump()`.

### API

Additions only, as 1.x allows: `<sonde/threadport.h>` in `Sonde::Core`, with
`Sonde::ThreadPort`, `Sonde::Snapshot`, `Sonde::Value` and `Sonde::Values`. No tool and no
argument changes: the existing tools reach the new objects.

### The example, guides and tests

- **stream-player:** the decoders pump a port between packets, woken through their queue;
  the audio device publishes a snapshot each tick, with its real tick period.
- **Guides:** extending.md (a section on threads without an event loop), tools.md (the
  worker-threads section), features.md, the changelog.
- **Tests:** a pumped thread's object read and written on its own thread, and woken while it
  waits; a request to a thread that doesn't pump fails clearly; a port that goes fails what
  is queued; a snapshot read while the thread publishes, its age growing when it stops;
  `publish()` never blocking while a reader holds the lock. The tool sweep (0060) gains the
  decoder's port and the device's snapshot.

## Alternatives considered

- **Only snapshots.** Simple, and enough to read state, but nothing could be written or
  called, and every value must be foreseen.
- **Only ports.** A real-time thread can't run Sonde's requests, and waking it would
  disturb what it is timing.
- **Reading such a thread's objects from the main thread,** and leaving safety to the
  application (atomics, as stream-player does today). That's how it is now: it works only
  for what the author foresaw, and a mistake is a race Sonde can't see.
- **Qt types in the header** (`QVariantMap`, `QString`). Simpler for Qt code, but a thread
  without Qt, in a library that doesn't include Qt, couldn't use it.
- **A C API first.** It would serve more callers, but this design doesn't need it, and the C
  layer belongs with Sonde for applications that aren't Qt.

## Implementation notes

From "Reach threads without an event loop: thread ports and snapshots" (2026-12-06):

- **Where they appear:** at the top of the tree, as roots, not below the application
  object. Their stand-ins stand below an object of Sonde's that isn't in the tree: owned by
  the application object, each walk below it forgot them, since they come from a roots
  provider and not a children provider (design 0052's cleanup), and a port's object was
  deleted while a call to it was on its way.
- **A port's objects show the values of the last pump.** A walk of the tree reads them from
  a cache and queues a read for the next pump; `object_inspect` and `object_set` wait for a
  read (or a write and a read) on the thread before they answer.
- **`Sonde::Value` is a class,** not a bare `std::variant`: in C++17, a variant made from
  an `int` is ambiguous between the integer, the `double` and the `bool`.
- **stream-player's core library links `Sonde::Core` now.** It needed nothing of Sonde
  before; the decoders' ports and the device's snapshot need its header, not a server.
  The decoder loop's object is called `<thread>.loop`, apart from the thread's own name,
  which a bare spec would otherwise also match. Its `extraCostUs` slows the decoder, a way
  to drive the pipeline (0057's question 8). The private field test's drift patch no
  longer applies to the device's run loop.
- **Found by using it:** the ambiguous name above; and the smoke test's helper didn't read
  a stand-in's `(dynamic)` values.
- **Tests:** [test_threadports.cpp](../../tests/core/test_threadports.cpp) (a pumped
  thread read and written on its thread, woken while it waits; one that doesn't pump; a
  port that ends with a request waiting; a QObject on a pumped `QThread`; a snapshot and
  its age; `publish()` while a reader holds the lock), and the smoke test, which reads and
  writes a decoder loop and reads the device's snapshot, in the tool sweep too.

## Decisions as proposed

1. **Two mechanisms:** a port that the thread pumps, and a snapshot it publishes.
   *Alternatives:* only one of them.
2. **A header with no Qt types,** in `Sonde::Core`. *Alternative:* Qt types.
3. **A port's requests run inside `pump()`,** at most what had come in, with a wake function
   for a thread that waits. *Alternative:* no wake (requests wait until the thread's next
   piece of work).
4. **QObjects that live on a pumped thread** are reached through its port by the object
   tools and `signal_watch`. *Alternative:* only the port's own objects.
5. **A snapshot's `publish()` never waits,** dropping a snapshot when a reader holds the
   lock; it is read-only and shows its age. *Alternative:* a lock-free double buffer
   (never drops, but harder to get right with strings).
6. **They appear as stand-ins** under the application object, named by the thread.
   *Alternative:* under a root of their own.
7. **stream-player** uses both: its decoders pump, its audio device publishes.
   *Alternative:* a new example.
8. **The release:** 1.11.0. *Alternative:* a patch release.

## Decisions

All eight settled as recommended (2026-12-06).

1. **Two mechanisms:** a port that the thread pumps, and a snapshot it publishes.
2. **A header with no Qt types,** in `Sonde::Core`.
3. **A port's requests run inside `pump()`,** at most what had come in, with a wake function
   for a thread that waits.
4. **QObjects that live on a pumped thread** are reached through its port by the object
   tools and `signal_watch`.
5. **A snapshot's `publish()` never waits,** dropping a snapshot when a reader holds the
   lock; it is read-only and shows its age.
6. **They appear as stand-ins** under the application object, named by the thread.
7. **stream-player** uses both: its decoders pump, its audio device publishes.
8. **The release:** 1.11.0.

## References

- 0057's question 7 and the field test's "Threads without Qt, and driving".
- Stand-ins: [0052](0052-objects-that-arent-qobjects.md), `<sonde/standin.h>`.
- Objects on worker threads: [0059](0059-objects-on-worker-threads.md),
  `runOnObjectThread()` in [introspectiontools.cpp](../../src/core/introspectiontools.cpp).
- The example: [stages.cpp](../../examples/stream-player/stages.cpp).
