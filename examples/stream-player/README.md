# Stream Player: a media pipeline on worker threads

A player for simulated network streams, shaped like a real media pipeline:
a supervisor on the main thread, a network service on its own thread that
opens sessions, and for each session decoders, an audio queue, an audio
device and a video buffer on threads of their own, with the frames drawn on
the GUI thread against the session clock. Stages can be inserted while it
runs, as in a GStreamer pipeline.

It is the subject of a field test
([design 0057](../../docs/design/0057-a-pipeline-with-worker-threads.md)):
what an agent needs from Sonde in an application whose work is done on
other threads. It has no bugs planted in it; the field test plants its own,
in a private copy.

Everything is simulated: no network, no codecs, no sound card. It needs
nothing beyond Qt Gui, Qml and Quick.

## Running it

It is built with the other examples:

```bash
SONDE_HTTP=8799 build/examples/stream-player/stream-player
```

Or, from this folder, `sonde start`: its [.sonde/config.json](.sonde/config.json)
builds and starts it.

| Option | What it sets |
|---|---|
| `--sessions N` | Sessions opened at the start (2) |
| `--audio TEXT`, `--video TEXT` | The pipelines, as described below |
| `--loss PERCENT` | Packets lost on the network (0.5) |
| `--jitter MS` | Up to this much network delay per packet (10) |
| `--decode-cost US` | Microseconds to decode a packet, four times as much for a key frame (1000) |
| `--delay MS` | Playout delay: from capture to playing or showing (150) |
| `--seed N` | Seeds loss, jitter and the first sequence numbers (1) |
| `--first-sequence N` | The first sequence number, to reach the wrap at 65536 sooner |

The window has a panel for each session: its video, with the frame number,
its time in milliseconds and the input events the sender has had; what the
pipelines measure; and controls to ask for a key frame, close the session,
and insert a stage. A click on the video is an input event, sent back to
the sender over the backchannel.

## The pipeline

A session's audio and video each go through a pipeline, written in the
manner of `gst-launch`. The defaults:

```text
audio: depacketize ! decode ! resample 48000 ! queue ! device
video: depacketize ! decode ! deinterlace ! scale 640x360 ! buffer ! render
```

| Stage | What it does | Where it runs |
|---|---|---|
| `depacketize` | Checks and decrypts a packet | The previous stage's thread |
| `decode` | Decodes: a tone for audio, a numbered picture for video. A video decoder that misses a packet drops frames until a key frame, and asks the sender for one | A `QThread` of its own whose `run()` loops on a queue, with no event loop |
| `resample RATE` | Converts audio to RATE samples a second | The previous stage's thread |
| `gain DB` | Changes the audio's level | The previous stage's thread |
| `deinterlace` | Combines an interlaced frame's two fields | The previous stage's thread |
| `scale WxH` | Scales frames, each as a task; they may come out of order | A `QThreadPool` of its own |
| `overlay TEXT` | Draws TEXT on each frame | The previous stage's thread |
| `tap` | Counts what passes, and the level of the audio | The previous stage's thread |
| `queue` | Puts audio in playback order and hands it on shortly before it is due | A `QThread` with an event loop |
| `device` | Plays audio as a sound card's callback would, every 10 ms | A `std::thread`, with no Qt |
| `buffer` | Holds frames in time order until just before they are due | A `QThread` with an event loop |
| `render` | Shows frames | The GUI thread |

"The previous stage's thread" means the stage is called directly by the
stage before it, on whichever thread that one runs, such as the network
thread for `depacketize`. Its object stays with the supervisor, on the
main thread.

A description needs one each of `depacketize`, `decode`, the `queue` or
`buffer`, and the `device` or `render`, last. `resample`, `gain`,
`deinterlace`, `scale`, `overlay` and `tap` can be inserted into a running
pipeline, from the window or by calling `SessionHandle::insertStage()`.
An item in flight while a stage goes in may be lost, but none goes through
twice.

## What there is to look at

- `supervisor` (the `Supervisor`): the open `sessions`, `threadsRunning`
  (the threads the player started), the settings for sessions opened next,
  and `openSession()` and `closeSession()`. `stallWithPool(ms)` deadlocks the
  main thread with a thread of the global pool for `ms`, to see how Sonde
  shows a deadlock: the `stalls` event while it lasts
  ([tools.md](../../docs/guide/tools.md#a-stall-that-lasts-and-every-thread)).
- `session1`, `session2`, ... (`SessionHandle`): the pipelines'
  descriptions, and what they measure, read five times a second: frames
  shown, audio played, how late audio and video are against when they were
  due, the offset between them, underruns, packets lost, key frames asked
  for. `insertStage()`, `sendInput()` and `requestKeyFrame()`.
- The log: `player.net`, `player.decode`, `player.audio`, `player.video` and
  `player.supervisor`.
- The network service, each session's `networkSession1`, ..., its
  pipelines (`s1.audio`, `s1.video`) and their stages (`s1.audio.3.queue`
  is session 1's audio queue): not children of anything on the main thread,
  and many on threads of their own. `main()` hands them to Sonde with a
  roots provider, so `object_tree` shows each with its thread, and
  `object_inspect` reads it on that thread. The decoders' threads run no
  event loop, so a decoder's own thread can't be asked; a decoder object
  itself stays on the main thread (design
  [0059](../../docs/design/0059-objects-on-worker-threads.md)).

## How it is split

- **`stream-player-core`**: everything but `main()`, also used by
  [the tests](../../tests/stream-player/test_pipeline.cpp):
  [media.h](media.h) (what flows, the session clock, the thread count),
  [stages.h](stages.h), [network.h](network.h), [pipeline.h](pipeline.h)
  (descriptions and running pipelines), [supervisor.h](supervisor.h) and
  [frameview.h](frameview.h), with the window in [Main.qml](Main.qml).
- **`stream-player`** ([main.cpp](main.cpp)): the options and the Sonde
  server.

The smoke test ([tests/smoke/streamplayer.py](../../tests/smoke/streamplayer.py))
drives it through Sonde: two sessions play, the audio queue is inspected
on its own thread, a stage goes into a running pipeline, and closing a
session stops the five threads it started.
