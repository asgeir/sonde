# 0057: A pipeline with worker threads, and a field test on it

| | |
|---|---|
| **Status** | Implemented: the application is built and the field test run ([the report](../field-tests/stream-player.md)) |
| **Implemented in** | "Add the stream-player example" (2026-12-05); "Report the stream-player field test" (2026-12-05) |
| **Created** | 2026-12-05 |
| **Updated** | 2026-12-13 |
| **Related** | [0015](0015-threaded-transport.md) (WorkerThread mode), [0016](0016-main-thread-stack-samples.md) (stack samples), [0009](0009-signal-watches.md) (signal watches), [0021](0021-signal-traces.md) (signal traces), [the Wireshark field test](../field-tests/wireshark.md) |

## Summary

Sonde sees an application's main thread well, and the rest of it hardly at
all. Many Qt applications do their real work elsewhere: media players,
instrument software, simulators, anything with a data pipeline. This design
adds an example application shaped like such a pipeline, `stream-player`,
and a field test on it. The application receives streams from simulated
network sessions, decodes their audio and video on worker threads, queues
and plays the audio against the session clock, and hands video frames to
the GUI thread to draw. Its stages can be put together in different orders,
with processing steps inserted, as in a GStreamer pipeline. The field test
gives an agent bugs to find in it with Sonde as it is today, and writes down
every point where the agent needed something Sonde couldn't give. That list
is the evidence for the worker-thread design that follows. The example then
becomes that design's test bed.

## Motivation

**What Sonde does with other threads today:**
- `signal_watch` refuses an object that lives in another thread.
- `signal_trace` leaves such objects out, and only counts them.
- The object-tree tools run on the GUI thread.
- Stall detection and stack samples cover only the main thread.
- Log messages from any thread arrive as events.

So in a pipeline, an agent sees the supervisor, the window, and the log
lines from everything else. It doesn't see the network sessions, the
decoders or the queues, nor whether a worker is stuck.

**We don't yet know what an agent needs there.** A design written from
first principles would guess: per-thread object trees, signal rates across
threads, worker stalls, snapshots from threads without an event loop. A
field test on a realistic application shows which of these matter, in what
order, and what is missing from the list.

**No suitable application is at hand.** None of the examples in the
repository starts a thread of its own (pump-monitor's network peer is a
separate process). Real
pipelines are large, or private. The Wireshark field test showed that bugs
which are too easy can't answer the question; a pipeline's bugs (backlogs,
drift, deadlocks, work on the wrong thread) are hard by nature.

**The shape is common.** A supervisor on the main thread, services on their
own threads that open sessions, decoders per session, queues that play
against a clock, and a GUI that renders: many teams arrive at this on their
own, for video, audio, telemetry or sensors. An example of it is useful
beyond this field test.

**Goals:**
- An example application with the shape of a real media pipeline, small
  enough to read in an afternoon.
- The ways real code uses threads, each at least once (see "Threading
  styles").
- Stages that can be inserted and rearranged, as in GStreamer.
- A field test that answers the questions below, run so that its result is
  evidence and not an anecdote.
- An example that later tests and walkthroughs of the worker-thread design
  can use.

**Non-goals:**
- Real networking, real codecs, real audio output. Everything is simulated
  in the process: no dependency beyond Qt Core, Gui and Quick (no Qt
  Multimedia, no FFmpeg).
- Changing Sonde. This design only makes the application and runs the test.
  What Sonde should change is the next design's question.
- Measuring whether Sonde makes an agent faster. That was the Wireshark
  test's question; this one asks what is missing.

## Design

### What the field test establishes

The questions, with the first five the core:

1. **Shape:** which threads exist, what runs on each, and which objects live
   in each. When a session starts, its decoders' threads appear, and they
   go away when it ends. In a rearranged pipeline: which stage feeds which.
2. **State:** for each stage, what someone debugging looks at: queue depth,
   packets in and out, drops, the latest timestamp, the current state.
3. **Flow:** the signals that cross threads (packets, decoded audio and
   video, the input backchannel): their rate, and how long each stage takes
   from input to output, which says where things back up.
4. **Time:** each stage against the session clock. Is audio drifting from
   video? Are frames late to the renderer? How much is buffered ahead?
5. **Blocking:** a worker that is stuck or deadlocked, found and explained
   as a main-thread stall is today.
6. **Lifetime:** what happens when a session ends while packets are still
   queued: threads that never stop, objects deleted while a signal to them
   is on its way, buffers that keep growing.
7. **Threads without Qt:** a real audio device calls back on its own thread,
   with no event loop. This is the case for pulling state at safe points
   (`sonde_pump()`) or for snapshots.
8. **Driving:** whether an agent can make things happen to reproduce a bug,
   not only watch: drop packets, slow a decoder, send a PLI, insert a stage.

Questions 6 and 7 decide the shape of the next design; 8 can come later.

### The application

`examples/stream-player`, a Qt Quick application. Its parts follow a real
pipeline:

- **Supervisor (main thread).** Starts and stops the network service, opens
  and closes sessions, owns the window. Its controls: open a session, close
  one, and per session the pipeline it runs (see "Stages").
- **Network service (its own thread).** Accepts "connections" and makes a
  network session for each. A session is a source of reassembled, decrypted
  packets, audio and video, each with a sequence number and a timestamp on
  the session clock. It is also a sink for the backchannel: picture loss
  indications (PLI, which ask the sender for a fresh key frame) and input
  events from the window. The packets come from a seeded generator, at a
  steady rate, with jitter and loss that the session's settings control. A
  PLI makes the generator send a key frame.
- **Decoders (a thread each, per session).** One for audio, one for video.
  "Decoding" is a fixed amount of work per packet, more for a key frame. A
  decoded audio packet is a buffer of samples; a decoded video frame is a
  small image showing the session, the frame number and its timestamp.
- **Audio queue (its own thread, per session).** Puts decoded audio packets
  in playback order, holds them until their time on the session clock, and
  hands them to the audio device.
- **Audio device (a plain `std::thread`, per session).** Stands in for a
  sound card's callback: every 10 ms it takes the next buffer from a
  lock-free ring, with no event loop and no Qt. It "plays" by keeping count
  of the samples and of underruns, and the level for the window's meter.
- **Video buffer and renderer.** Decoded frames are held until just before
  their time, then sent as signals to the GUI thread, which draws them. The
  window shows each session's current frame, its number and timestamp, the
  audio level, and the measured audio-video offset. A screenshot shows
  whether a session is in sync.

A session's settings (rate, jitter, loss, decode cost, the pipeline) come
from the command line or the window, so a bug report can say how to
reproduce it.

### Threading styles

Real code uses threads in several ways, and Sonde will need to handle each.
The example uses each at least once:

| Style | Where |
|---|---|
| A `QObject` worker moved to a `QThread` with an event loop | Network service, audio queue |
| A `QThread` subclass whose `run()` loops on a blocking queue, with no event loop | Decoders |
| `QThreadPool` / `QtConcurrent` tasks, which are not `QObject`s | A post-processing stage (see "Stages") |
| A `std::thread` with no Qt | Audio device |
| Queued signals from workers to the GUI thread | Video frames, statistics |
| Signals from the GUI thread to a worker | Backchannel: PLI and input |

### Stages

A session's pipeline is a list of stages, given as text in the manner of
`gst-launch`:

```text
audio: depacketize ! decode ! resample 48000 ! queue ! device
video: depacketize ! decode ! deinterlace ! scale 640x360 ! buffer ! render
```

Each stage has an input and an output signal, and says where it runs: on a
thread of its own, on the previous stage's thread, or in the thread pool.
The pre- and post-processing stages are small and deliberately ordinary:
`resample`, `gain`, `deinterlace`, `scale`, `overlay` (draw text on frames),
`tap` (count and pass on). A stage can be inserted into a running session,
as a GStreamer pipeline lets a probe or filter be added. That is how a team
adds a processing step at this point or that, and it is also where pipeline
bugs come from: a stage that changes the sample rate, the timestamps or the
thread that the next stage runs on.

### The bugs

The field test needs bugs that a pipeline really has, and that can't be
found by reading the screen. The kinds:

1. **Backlog:** a buffer with no limit, which grows when rendering or
   playback is slower than its input.
2. **Drift:** audio that slowly drifts from the session clock, for example
   when an inserted stage changes the sample rate and the queue still counts
   time at the old one.
3. **Teardown deadlock:** closing a session while a decoder waits on a full
   queue.
4. **Wrong thread:** work that runs on a thread it shouldn't, such as a
   connection made before `moveToThread()`, or a direct connection across
   threads. The network thread then decodes, falls behind and drops
   packets.
5. **Lifetime:** a session's thread that never stops, or a queued signal
   that reaches a stage after it was deleted.
6. **Ordering:** packets played out of order, for example when sequence
   numbers wrap around.

**The bugs are not in the repository.** An agent fixing a bug can read the
repository, this document included, so a bug that is planted in the example
gives its answer away. The example in the repository is correct. For the
field test, as for Wireshark, a separate agent session plants each bug in a
private copy: it picks a feature, establishes how it should behave, writes
a check script (`sonde run`), breaks the feature with a small, plausible
mistake, and writes a loose bug report as a user would. The kinds above
guide it; the bug itself is its own. A bug may later come into the
repository as a walkthrough, as acme-orders' did, once the field test no
longer needs it.

### The field test

- **One arm: Sonde as it is.** The question is what is missing, not whether
  Sonde helps, so there is no arm without Sonde. Sonde 1.8, with the
  standard tools, in WorkerThread mode (the main thread is not the only one
  that blocks here).
- **Four bugs,** of different kinds, each given to two fresh agent
  sessions, with the bug report, the source, Sonde's agent guides and a
  `CLAUDE.md` from the agent-instructions template. Two runs per bug, so
  that one run's luck isn't taken for a finding.
- **What the Wireshark test taught** ([Next time](../field-tests/wireshark.md#next-time)):
  - bugs the source doesn't give away: a cause in a different place, or a
    different thread, from the symptom, or one that shows only over time.
    The application is new, so the model hasn't read it;
  - the fixers are started from a session that knows nothing about the
    test, so their context can't point at the answer;
  - the harness's build is checked before the runs: a fixer's edit must
    reach the binary it tests;
  - each run is scored on its stated explanation as well as its fix.
- **What is recorded:** the transcript of each session, traced with
  `SONDE_TRACE`, and after each, a reading of the transcript for every point
  where the agent wanted something from Sonde and couldn't get it, or worked
  around it (added `qDebug()`s, read code to guess a queue's depth, ran the
  application under a debugger). Each such point is tagged with the
  question above that it belongs to.
- **Where it runs:** in the private field-test folder, in a disposable
  container, as the Wireshark test did. The copy with the planted bugs never
  leaves it.
- **The result:** `docs/field-tests/stream-player.md`, in the Wireshark
  report's shape, with the bugs' answers left out so that the test can be
  run again, and with the points above counted per question. That report
  starts the worker-thread design.

### Tests of the example

As for the other examples:
- It builds in CI on every platform.
- A smoke test starts it, opens two sessions, and checks with Sonde that
  frames reach the window and audio is played, and that closing a session
  stops its threads (the thread count goes back down).
- A unit test parses pipeline descriptions and inserts a stage into a
  running pipeline.

Timing in these tests compares ratios, never fixed limits: the runners are
of very different speeds.

### Guides

- The example's README: what it is, how to run it, the pipeline syntax.
- A row in [examples/README.md](../../examples/README.md).
- [features.md](../guide/features.md) needs no line until Sonde itself
  changes: the example is not a feature.

## Alternatives considered

- **A field test on a real open-source pipeline application**, such as a
  GStreamer-based player or OBS. Real code, but large, and its threads are
  mostly in C libraries without `QObject`s, so the test would show mostly
  what a C API is for, not what Qt applications with worker threads need.
  It is a good second field test, after this design's.
- **Write the worker-thread design first, from first principles.** Faster,
  but the Wireshark field test showed that what an agent actually does
  differs from what we expect it to do.
- **Plant the bugs in the repository**, as acme-orders does. Convenient for
  walkthroughs, but a fixer agent could read the answer. Walkthroughs can
  come later, from bugs the field test no longer needs.
- **A Qt Widgets application.** Simpler to draw, but video applications
  today mostly draw with Qt Quick, and Quick's render thread is one more
  thread that the test should meet.
- **Real audio through Qt Multimedia.** More realistic, but it brings a
  dependency, needs sound hardware on CI runners, and adds nothing the
  simulated device doesn't: the point is a callback thread without Qt.

## Implementation notes

From "Add the stream-player example" (2026-12-05):

- **Each stream stays in order on the network.** A session delivers
  reassembled packets, so jitter delays packets but never lets one overtake
  the one before it; loss still leaves gaps. Items get out of order inside
  the pipeline instead: the `scale` stage's thread pool finishes frames in
  any order, and the video buffer puts them back.
- **Sequence numbers start where the seed puts them,** as RTP's start at
  random, so a session may cross the wrap at 65536 at any time.
  `--first-sequence` puts it a second away, for tests.
- **A stage "on the previous stage's thread" keeps its object on the main
  thread.** It is called directly by the stage before it, on whichever
  thread that runs; inserting a stage before it changes that thread, and an
  object can't be moved off a thread from another one. So `object_inspect`
  would say the object lives on the main thread while its work runs on a
  decoder's. Real code does this too.
- **The audio device starts each buffer when it is due.** At first the
  queue handed buffers on just ahead of time and the device played whatever
  it had: its 10 ms ticks and the queue's 5 ms timer then left it without a
  buffer a few times a second. Now the queue hands buffers on 40 ms ahead,
  and the device waits until each is due, as a sound card with a buffer
  does.
- **No text is drawn on worker threads.** Drawing text on a `QImage` off
  the GUI thread isn't safe on every platform, so the decoder draws its
  numbers as seven-segment digits from rectangles, and `overlay` draws its
  text once, when it is made on the GUI thread.
- **Closing a session stops in order.** The sender stops on its own thread
  first, so nothing is delivered while the pipelines stop; then each stage,
  from the network to the sinks, and each event-loop stage moves itself back
  to the main thread before its thread ends, so that it can be deleted
  there.
- **Guides:** a section in [tools.md](../guide/tools.md#applications-with-worker-threads)
  says what Sonde sees of worker threads today, and how an application can
  show a worker's state meanwhile. The changelog's entry links to it, as
  [0054](0054-every-feature-in-a-guide.md) asks.
- **Tests:** [tests/stream-player/test_pipeline.cpp](../../tests/stream-player/test_pipeline.cpp)
  (descriptions, inserting stages, the wrap, key-frame recovery, closing a
  session whose decoders can't keep up) and the smoke test's
  `tests/smoke/streamplayer.py`, which drives it through Sonde.

From the field test ("Report the stream-player field test", 2026-12-05):

- **Run as planned,** with one change: a first backlog bug was replaced before
  any fixer saw it, because its symptom repeated the drift bug's.
- **Isolation:** the bug authors and each finished run were archived before
  the next run that could have reached them, because the desktop app lists a
  session's linked sessions to the sessions it starts.
- **The report:** [docs/field-tests/stream-player.md](../field-tests/stream-player.md).
  Every bug was found from the source; the gaps met were in blocking (a call
  into a deadlock waits without limit), shape, state and flow (the pipeline's
  objects are out of reach), threads without Qt, and driving. Its list of
  what Sonde should change starts the worker-thread design.

## Decisions

All settled on 2026-12-05. The first three, before this document was
written ("All as recommended"):

1. **What the field test establishes:** questions 1 to 8, with 1 to 5 the
   core.
2. **The example is simulated, in the repository,** as `examples/stream-player`:
   the idea is general.
3. **Design document first,** then the application, then the field test,
   then the worker-thread design from its findings.

Proposed in this document, each settled as recommended ("All as
recommended"), the rejected alternative after it:

4. **Stages that can be inserted and rearranged**, from a `gst-launch`-like
   description, including into a running session (the maintainer's
   suggestion). *Alternative:* a fixed pipeline (simpler, but misses the
   bugs that inserted stages bring, and the question of how an agent sees a
   pipeline's topology).
5. **Every threading style at least once** (the table above).
   *Alternative:* `QObject` workers only (the easiest for Sonde, and so the
   least informative).
6. **The bugs are planted per run in a private copy,** not in the
   repository, by planting agents guided by the six kinds. *Alternative:*
   planted in the repository (answers in reach of the fixer).
7. **One arm, Sonde as it is,** four bugs with two runs each, transcripts
   read for every missing capability, tagged by question. *Alternatives:*
   two arms, with and without Sonde (answers a question we aren't asking,
   at twice the cost); one run per bug (half the cost, but a single run's
   path can't be told from chance).
8. **Qt Quick** for the window. *Alternative:* Qt Widgets (see above).
9. **No dependency beyond Qt;** the network, codecs and audio device are
   simulated. *Alternative:* Qt Multimedia for real audio.

## References

- [docs/field-tests/wireshark.md](../field-tests/wireshark.md): the previous
  field test, whose method this one follows.
- [reference.md, WorkerThread mode](../guide/reference.md#if-the-main-thread-blocks-workerthread-mode).
- `src/core/signaltools.cpp` and `src/core/signaltrace.cpp`: where objects
  in other threads are refused or left out today.
- [examples/pump-monitor](../../examples/pump-monitor/): the closest
  example today, a network peer in another process.
