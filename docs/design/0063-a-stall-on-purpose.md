# 0063: A stall on purpose

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Freeze a thread on purpose: app_freeze" (2026-12-06) |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-06 |
| **Related** | [0057](0057-a-pipeline-with-worker-threads.md) and [its field test](../field-tests/stream-player.md), [0058](0058-a-call-that-blocks-the-main-thread.md) (a call that blocks the main thread), [0061](0061-stalls-while-they-last-and-every-thread.md) (stalls while they last), [0062](0062-threads-without-an-event-loop.md) (thread ports) |

## Summary

A new tool, `app_freeze`, blocks the main thread, or the thread of a given object, for a
given time, as a hang would. It answers first and then blocks, so the agent can act while
the thread is frozen. The `stalls` event it causes says that `app_freeze` caused it.

## Motivation

From the stream-player field test ("Threads without Qt, and driving", and its list of
what Sonde should change):
- **Stalling the main thread on purpose** was the first step for the wrong-thread bug.
  Both runs that chased it used a busy loop in `qml_eval`, and both called it a hack.
- **One run's first try failed,** because the object it chose wasn't declared in QML.
- **The list asks for** "a deliberate stall of the main thread, for a given time, so
  that an agent can reproduce 'when the window hangs' without a script".

What there is today:
- **A busy loop in `qml_eval`:** works only in an application with QML, and only from an
  object that QML can name. It takes a second tool's worth of knowledge to write, and
  holds the call open until it ends, so in the default threading mode nothing else
  happens meanwhile.
- **An invokable of the application's own,** such as stream-player's
  `Supervisor::stallWithPool(ms)` (0061), which the smoke test uses. Every application
  would need its own.
- **Nothing for a worker thread.** A stall of a decoder's thread, to see what the rest of
  a pipeline does when one stage falls behind, needs code in the application.

**Goals:**
- An agent can make the main thread hang for a given time, in any application, with one
  call, and act while it hangs.
- The same for a worker thread that Sonde can reach (0059's event-loop threads, 0062's
  pumped threads).
- What it causes is told apart from a real stall.

**Non-goals:**
- **Other faults:** a slow disk, a lost connection, memory pressure. Each has its own
  shape; this one is about time on a thread.
- **A thread Sonde can't reach,** such as a plain `std::thread` with no port, or one
  that only publishes a snapshot: Sonde has no way to run code there.

## Design

### The tool

```
app_freeze {"ms": 3000}                          # the main thread, for 3 s
app_freeze {"ms": 500, "object": "s1-video-decode.loop"}   # that object's thread
```

- **`ms`** (required) is how long, from 1 ms to 60 s: the same cap as `app_stall_arm`'s
  `forMs`.
- **`object`** (optional) is an object spec: the thread it lives on is frozen. Without
  it, the main thread.
- **The answer comes first.** It says which thread, for how long, and when it will end,
  such as "Freezing the main thread for 3000 ms, from now. Calls that need it will wait;
  app_status answers meanwhile with SONDE_THREADED=1."
- **Then the thread blocks:**
  - the main thread, or a worker thread with an event loop: a queued call, run once the
    answer is on its way;
  - a pumped thread (0062): a request on its port, run inside its next `pump()`. The
    answer says that it starts at the thread's next `pump()`, not at once.
- **It blocks by waiting,** on a condition variable with a deadline, as a thread does on
  a lock or a slow call. It doesn't use a CPU.

### What the agent sees

- **During the freeze,** calls that need that thread wait, as they would in a real hang.
  On the main thread in WorkerThread mode, `app_status` says it is blocked, and from
  `ongoingAfter` the `stalls` event while it lasts carries every thread's stack (0061).
- **After it,** the usual `stalls` event.
- **Both events, and `app_status`'s `recentStalls`, say `"cause": "app_freeze"`,** and
  their message starts "app_freeze:". The stack samples show Sonde's own frames on top,
  which on Linux are a module and offset only; the cause says what they are, so the agent
  doesn't chase them.
- **A worker thread's freeze** gives no `stalls` event: Sonde watches only the main
  thread for stalls. Its effect is what the agent looks for, such as a queue that fills
  or a counter that stops.

### Where it goes

- **In the `app` group,** registered by `installStateTools()` with `app_stall_arm`, so
  `installStandardTools()` includes it.
- **Its description is one sentence,** about 250 bytes with its schema. The tool list's
  budget goes from 23,100 to 23,400 bytes: it has 2 bytes left.
- **Annotations:** not read-only, not destructive, not idempotent.

### The example, guides and tests

- **Unit tests:**
  - the answer arrives before the main thread blocks, in both threading modes;
  - the `stalls` event, and the one while it lasts, carry the cause;
  - a worker thread with an event loop, and a pumped thread, block for about the time
    asked, compared as a ratio of what was asked;
  - an object spec that matches nothing fails, and `ms` out of range is refused.
- **The smoke test** freezes a stream-player decoder's thread and checks that its loop's
  `decoded` count stops while the other decoder's goes on; and the main thread,
  checking the cause on the `stalls` event. `stallWithPool` stays: it makes a deadlock,
  which `app_freeze` can't.
- **The tool sweep** (`tests/smoke/sweep.py`) calls it on the main thread and on a
  worker object.
- **Guides:** `tools.md` gets "A stall on purpose" next to the stall sections, and the
  tool tables in `tools.md` and `README.md` a row; `features.md` a line; the changelog's
  "Unreleased" an entry linking to the guide.

## Alternatives considered

- **Leave it to `qml_eval` or the application.** That is the hack the field test
  reported, and it doesn't reach worker threads.
- **A busy loop rather than a wait.** A hang caused by work looks like one caused by a
  wait, to everything outside the thread. A busy loop also takes a core, which on a small
  machine starves the threads the agent is watching. An option for it would cost tokens
  for a difference almost no one needs.
- **Answer when it ends.** Then, in the default threading mode, the agent can do nothing
  during the freeze, which is what a freeze is for.
- **Let a second call end it early.** It would work only in WorkerThread mode, where the
  sessions' thread can take the call while the main thread waits. The agent knows how long
  it needs; a fixed time is simpler to reason about, and repeatable in a repro script.
- **Names:**
  - `app_stall`: next to `app_stall_arm`, which arms sampling and causes nothing, the two
    would be easy to confuse.
  - `app_block`: could be read as blocking input.
- **Its own install function,** kept out of the standard set, so an application opts
  in. Every tool already lets an agent disrupt the application it drives (`qml_eval` can
  loop, `object_invoke` can quit it), and the field test's agents needed this one in an
  application whose author hadn't thought of it.

## Implementation notes

- **The tool** is `freezeThread()` in [statetools.cpp](../../src/core/statetools.cpp),
  registered by `installStateTools()`. The wait is `Detail::freezeFor()` in
  [freeze.cpp](../../src/core/freeze.cpp): `std::this_thread::sleep_until()` with a
  deadline, which both libstdc++ and libc++ resume after the `EINTR` of a Linux stack
  sample, rather than a condition variable, since nothing ends it early.
- **The answer first, in ServerThread mode:** the answer was written to the socket's
  buffer at once, but Qt sends a socket's buffer from the event loop, which the freeze
  then blocks. The local and HTTP transports now `flush()` each message as they write it,
  which doesn't wait. In WorkerThread mode the sessions' thread writes it anyway.
- **The mark:** `freezeFor()` on the main thread counts its freezes and sets a flag while
  it lasts. The stalls source's tick notes whether the count changed since the previous
  tick (the stall that ends), and the event while it lasts reads the flag on the sampler's
  thread; `app_status` reads the flag.
- **Which thread:** a stand-in of a port, or of one of its objects, freezes the port's
  thread (`Detail::portOfStandIn()`); a snapshot's is refused. Any other object of another
  thread freezes it through its port if it has one, else through its event loop. An object
  of the main thread, and no object, freeze the main thread.
- **The budget:** the tool came to 362 bytes, not the 250 estimated, after trimming its
  title and argument texts. To stay within 23,400 bytes, `app_status`'s description and
  the `sinceSequence` and `ongoingAfterMs` arguments' were shortened, without dropping what
  they say.
- **Tests:** `tests/core/test_freeze.cpp` (the answer, measured by a client on a thread
  of its own, comes before the freeze; the events' cause, and none on a stall of the
  application's own; an event-loop thread; bad arguments) and two in
  `test_threadports.cpp` (a pumped thread; a snapshot's refused). The smoke test freezes a
  stream-player decoder, whose loop then answers only after the freeze while the other
  decoder's answers at once, and the main thread, whose `stalls` event has the cause; the
  sweep calls it on the main thread, a worker object and a port's object. The repro-scripts
  example's `sonde.d.ts` was written again.

## Decisions as proposed

1. **A tool, `app_freeze`,** that blocks a thread for a given time. *Alternatives:* leave
   it to `qml_eval` and the application; another name (`app_stall`, `app_block`).
2. **It blocks by waiting,** not by a busy loop. *Alternative:* a `busy` option.
3. **It answers first, then blocks.** *Alternative:* answer when it ends.
4. **The main thread by default, or an object's thread,** with an event loop or a port.
   *Alternative:* the main thread only.
5. **A fixed time, up to 60 s,** with no way to end it early. *Alternative:* a second call
   ends it (WorkerThread mode only).
6. **The stall it causes says so:** `"cause": "app_freeze"` on `stalls` events and in
   `app_status`. *Alternative:* unmarked, with Sonde's frames on top of the stack as the
   only hint.
7. **In the standard set,** in the `app` group; the budget goes to 23,400 bytes.
   *Alternatives:* its own install function; cut words elsewhere instead.
8. **The release:** 1.11.0, with 0062. *Alternative:* a release of its own.

## Decisions

All eight settled as recommended (2026-12-06).

1. **A tool, `app_freeze`,** that blocks a thread for a given time.
2. **It blocks by waiting,** not by a busy loop.
3. **It answers first, then blocks.**
4. **The main thread by default, or an object's thread,** with an event loop or a port.
5. **A fixed time, up to 60 s,** with no way to end it early.
6. **The stall it causes says so:** `"cause": "app_freeze"` on `stalls` events and in
   `app_status`.
7. **In the standard set,** in the `app` group; the budget goes to 23,400 bytes.
8. **The release:** 1.11.0, with 0062.

## References

- The field test: [stream-player.md](../field-tests/stream-player.md), "Threads without
  Qt, and driving" and "What Sonde should change".
- Stall sampling and its settings: `installStallArm()` in
  [statetools.cpp](../../src/core/statetools.cpp).
- Reaching a worker thread: `runOnObjectThread()` in
  [introspectiontools.cpp](../../src/core/introspectiontools.cpp), and thread ports
  (0062).
- The budget: `kMaxListBytes` in [test_catalogue.cpp](../../tests/gui/test_catalogue.cpp).
