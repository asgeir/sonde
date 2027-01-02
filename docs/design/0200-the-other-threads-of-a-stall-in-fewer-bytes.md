# 0200: The other threads of a stall in fewer bytes

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2027-01-02 |
| **Updated** | 2027-01-02 |
| **Implemented in** | "Leave idle threads' frames out of a stall's reply (0200)" (2027-01-02) |
| **Updates** | [0061](0061-stalls-while-they-last-and-every-thread.md) (what is said of every thread), [0149](0149-smaller-stall-replies.md) (its open question on other threads) |
| **Related** | [0196](0196-an-events-whole-stack.md) (`"stacks": "full"`), [0040](0040-what-the-model-sees.md) (what the model sees) |

## Summary

A stall that lasts reports every other thread of the application. In tour run 19 that
was 38 threads and 6.8 kB of the event's 9 kB of data, and the model read it twice more
in `app_status`. Almost all of it said that a thread was waiting for work. This design
counts Qt's waiting threads as idle even without Qt's symbols, leaves an idle thread's
frames out of the data unless asked for, and leaves the stacks out of `app_status`'s text
while a stall lasts. The thread that is doing something keeps every frame.

## Motivation

Four tour runs (6, 16, 17 and 19) said the stall replies were too large. 0149 made the
main thread's samples smaller, and left the other threads as an open question: they are
sampled once, so folding samples does nothing for them.

Run 19's stall, in WorkerThread mode on Linux, as `event_wait` on `stalls` gave it:

| Part | Bytes |
|---|---|
| `message` | 2,542, of which 2,037 the other threads |
| `data.threads` | 6,845 |
| `data.modules` | 1,490 |
| `data.samples` | 684 |

The 38 threads in `data.threads`:

| Kind | Threads | Bytes |
|---|---|---|
| Idle in their event loop | 6 | 2,224 |
| Neither idle nor not sampled | 7 | 2,764 |
| Not sampled (Mesa's, which block the signal) | 25 | 1,781 |

Six of the seven "neither" were Qt's thread pool's threads, named "Thread (pooled)",
waiting in `QWaitCondition::wait` for a task. They weren't counted idle in a thread pool
because that test looks for `QThreadPoolThread::run`, which Qt's release build doesn't
name: it was one of "3 frames in libQt6Core.so.6". So the text listed each of them with
seven frames, the same seven. The seventh was `QXcbEventQueue`, Qt's thread reading the X
server, waiting in `poll`. The one thread that mattered was the main thread, in
`freezeOnPurpose`, and it came first; the agent had to read past the rest.

`app_status` gave the same stall again as `currentStall` (9,058 bytes) and, in its text,
the same stacks (2,754 bytes). Claude Code gives the model the structured part
([0040](0040-what-the-model-sees.md)), so the model read all of it; the text part of the
result, the same JSON again, doubles what goes over the wire.

## Prior art

### The MCP specification

- **Tool results** ([2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/server/tools),
  [draft](https://modelcontextprotocol.io/specification/draft/server/tools)). Nothing
  limits, pages or truncates a tool's result; pagination is for `tools/list` only. *Not
  suitable:* there is nothing to use.
- **`resource_link` content.** A tool may return a link the client may fetch. The stall's
  whole data could be a resource. *Not suitable:* nothing requires a client to fetch it,
  Claude Code gives the model only the structured part, and fetching it would cost the
  agent a call it makes today without one.
- **Content annotations** (`audience`, `priority`). *Not suitable:* they mark a block of
  content, not a field of the structured part, and the specification says nothing of a
  client leaving out a block meant for the user.
- **The text repeats the structured part** ("SHOULD also return the serialized JSON").
  *Watched:* [SEP-3676](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3676),
  "Unified typed tool results", open and in review in the Core Primitives Working Group,
  would have one typed result in place of both. It would halve what goes over the wire;
  it changes nothing of what the model reads.
- **A search of the specification's repository** for large results and result sizes
  found no proposal on them; the nearest, field projection for output schemas (issue
  1704), was closed without one.

### Elsewhere

- **gdb's `thread apply all bt`** and **lldb's `bt all`** print every thread in full;
  Visual Studio's Parallel Stacks and **py-spy dump** fold threads with the same stack
  into one. *Used:* the text already folds idle threads, as these do; this design makes
  more threads count as idle.
- **Sonde's own `"stacks": "full"`** ([0196](0196-an-events-whole-stack.md)), an
  `event_read` argument that gives what was folded. *Used:* the same argument gives the
  frames left out here.

## Decisions

### D1. Qt's threads waiting for work, without Qt's symbols

A thread pool's thread, or Qt's own thread reading the window system, waiting for work,
isn't counted idle unless its frames name the function it waits in, which Qt's release
builds don't.

- **A (recommended): a thread is idle, "waiting in Qt", when it waits and none of its
  frames is the application's.** It waits when its topmost named frame is a wait
  (`pthread_cond_timedwait`, `poll`, `QWaitCondition::wait` and the like), and none of
  its frames is in a module that isn't a library (`isLibraryModule`). A thread of Qt's
  at work, decoding an image, say, has no wait on top and keeps its frames. Run 19's seven would be one line. A thread blocked in the
  application's own code keeps its frames, since its stack has the application's frame:
  a task deadlocked on its own mutex is still listed in full.
- B: only Qt's pool threads, by their name "Thread (pooled)". Precise, but misses
  `QXcbEventQueue`, Qt D-Bus's thread and others, and Qt may rename them.
- C: as now.

*Decided (2027-01-02):* A, as recommended.

### D2. An idle thread's frames in the data

The text says an idle thread in one line; the data gives its frames, the same each time
(2,224 bytes for run 19's six, some 5 kB with D1's seven).

- **A (recommended): leave an idle thread's `frames` out, and give them with `"stacks":
  "full"`.** Its `id`, `name` and `idle` stay, so a script still sees every thread and
  why it was left short. `event_read` and `event_wait` with `"stacks": "full"` give every
  thread's frames, as now. A script that read an idle thread's frames gets none until it
  asks; `sonde symbolize` doesn't read `threads`. Run 19's `data.threads` would be some
  2.2 kB instead of 6.8, and the event's data some 4.4 kB instead of 9.
- B: keep the frames, and shorten only the text (D1). The data stays 6.8 kB, which is
  what the model reads in Claude Code.
- C: fold threads with the same frames into one entry with several ids. Saves as much,
  but changes the entries' shape, which scripts read.

*Decided (2027-01-02):* A, as recommended.

### D3. `app_status` while a stall lasts

`app_status` gives the stall in progress twice: its stacks in the text, and
`currentStall` in the data. An agent mostly calls it to learn whether the application is
frozen (0149, D3), and `event_wait` on `stalls` gives the same stall.

- **A (recommended): leave the stacks out of `app_status`'s text, as 0149 did for its
  recent stalls, and keep `currentStall`.** The text keeps where the main thread is, how
  long, and the calls it is in, and says that `currentStall` and `event_wait` on `stalls`
  have the stacks. With D2, run 19's `app_status` would be some 5 kB instead of 12.
- B: also leave the samples and threads out of `currentStall` unless asked for. Some
  1 kB, but `currentStall` is documented with them, and an older `sonde` reads them.
- C: as now, with D1 and D2 only: some 7.5 kB.

*Decided (2027-01-02):* A, as recommended.

## Design

- **Idle.** `idleIn` counts a thread "waiting in Qt" when its topmost named frame is a
  wait and none of its modules is the application's. The text folds such threads into one line,
  "7 thread(s) waiting in Qt: QXcbEventQueue, Thread (pooled) ×6", with the event loop's
  and the thread pool's.
- **The data.** An idle thread's entry is `{"id", "name", "idle"}`. `"stacks": "full"` on
  `event_read` or `event_wait` gives its `frames` too. A thread that is neither idle nor
  not sampled keeps its frames, as does every main-thread sample.
- **`app_status`.** Its text names the stall in progress in a line and its calls, and
  says where the stacks are. `currentStall` is as before, with D2.

Run 19's stall, with all three:

| Reply | Now | After |
|---|---|---|
| `event_wait` on `stalls`, the structured part | about 11.5 kB | about 5.5 kB |
| `app_status`, the structured part | about 12 kB | about 5 kB |

### Documentation

`tools.md`, "A stall that lasts, and every thread": idle threads have no frames unless
asked with `"stacks": "full"`, and "waiting in Qt". The changelog, under Changed.

### Tests

- A thread waiting in a `QWaitCondition` with no application frame is "waiting in Qt"; one
  waiting in a function of the test's own is not.
- An idle thread's entry has no `frames`, and has them with `"stacks": "full"`.
- `app_status`'s text during a stall has no stacks, and `currentStall` has them.

## Alternatives considered

- **A smaller limit on threads** (64 now). Would drop the thread that matters as readily
  as one that doesn't.
- **Only the main thread by default** (`SONDE_STACK_SAMPLES=main` does this). Every thread
  is there to find the worker the main thread waits for (0061); that thread has the
  application's frames, and D1 keeps it.

## Implementation notes

Implemented in "Leave idle threads' frames out of a stall's reply (0200)" (2027-01-02).

- **D1's name.** A thread such as `QXcbEventQueue` waits in `poll`, in the C library, with
  only libxcb's and Qt's frames below: not in Qt as such. Its `idle` is `"waiting"`, and
  the text says "waiting in Qt's or the system's code, none in the application's", with
  like names folded as for threads not sampled. A wait is one of a list of blocking calls
  (`blockingCall()`, for Linux, macOS and Windows) or Qt's waits, not any C function as
  `waitingFrame()` has it: a Qt thread in `inflate` is at work. A frame in a module the
  data doesn't list counts as the application's.
- **D2: only `event_read` takes `"stacks"`.** The design said `event_read` and
  `event_wait`; `event_wait` has no `stacks`, and adding it would cost the tool list's
  budget. The event's schema says where the frames are. The Events extension gives
  idle threads without frames too, and so do `app_status`'s recent stalls; the log
  notifications to older clients keep the whole event.
- **D3's line** names where the main thread is: the latest sample's topmost named frame in
  the application's code (`whereIn()`), else its topmost named frame. The answer to a call
  that has blocked the main thread for 30 s shares the code, and keeps its stacks as text:
  it is the one reply the agent gets.
- **The test of a stall read while it lasts** reads from a `QThread`, not a
  `std::thread`: the test client waits by running its thread's events.

## Open questions

- Whether a not-sampled thread's entries (1.8 kB for Mesa's 25) are worth folding. The
  text folds them already; the data keeps one entry each, with its name.
- The next tour run says whether an agent finds the thread that matters sooner.

## References

- `src/core/stackcapture.cpp` (`idleIn`, `waitingFrame`, `isLibraryModule`,
  `formatThreads`), `src/core/stacksampler.cpp` (`nameOtherThreads`),
  `src/core/stalleventsource.cpp`, `src/core/server.cpp` (`app_status`)
- Tour run 19, in [the tour runs](../field-tests/tour-runs.md)
