# Field test: Sonde on a pipeline with worker threads

What does an AI coding agent need from Sonde in an application whose work is done on
other threads, and can't it get? We tried it on the
[stream-player example](../../examples/stream-player/README.md) in December 2026, as
[design 0057](../design/0057-a-pipeline-with-worker-threads.md) planned.

In short:
- **Every bug was found from the source,** usually in under a minute, so the test shows
  what agents reached for more than what they needed.
- **Where they reached for Sonde and found nothing, it was the worker threads:**
  - objects that live on them;
  - which thread an object is on;
  - stacks of threads other than the main one.
- **The costliest gap:** a tool call that deadlocks the main thread waits without limit and
  without a word. Two runs lost 30 minutes each to it.

This page says what we did, what we saw, what Sonde should change, and what a better
test would do. The bugs' answers are left out, so that the test can be run again.

## What we did

- **The application:** a private copy of stream-player, made a project of its own, with
  its unit tests. Its comments and README were changed so that they don't mention the
  test.
  - **What it is:** a simulated media player of about 3,000 lines, with a network
    service, decoders, an audio queue, an audio device on a plain `std::thread`, a thread
    pool, a video buffer and a renderer.
  - **How it was built:** against Sonde 1.8.0, installed as a package, in a Debian 13
    container with Qt 6.8. Sonde ran in WorkerThread mode (`SONDE_THREADED=1`).
- **Four bugs,** each planted by its own agent session with Sonde. Each author:
  - picked a behaviour;
  - established it with Sonde;
  - wrote a check script (`sonde run`) that told right from wrong;
  - broke the behaviour with a small, plausible mistake;
  - wrote a loose bug report.

  Two rules:
  - the unit tests had to pass with the bug;
  - the symptom must not point at the file the cause is in.

  The kinds:
  1. **Backlog:** sound dies away for good on a jittery network.
  2. **Drift:** sound slides later and later behind the picture.
  3. **A hang when stopping:** closing a session, with one particular pipeline, freezes
     the player.
  4. **Work on the wrong thread:** every session's sound breaks up whenever the window
     stalls.

  Before any fixer ran, each check was run three times in fresh containers without the
  bug, and three times with it. It passed every time without the bug and failed every
  time with it.
- **Eight fixer runs,** two per bug, interleaved so that no bug's two runs followed each
  other. Each was a fresh session given only "Read `report.md`, then find and fix the
  problem." Each had:
  - the source;
  - a script to build, test and start the player;
  - a `CLAUDE.md` made from [the agent-instructions template](../guide/agent-loop.md);
  - Sonde's README, `for-agents.md`, `tools.md`, `using.md` and `repro-scripts.md` as at
    v1.8.0.

  There was one arm only: the question was what is missing, not whether Sonde helps. Each
  run ended with the same four-question interview.
- **Isolation.** The player and its build ran in a container with no network. The agents
  ran under Claude Code's sandbox, with no web access and reads outside their folder
  denied. A hook allowed Docker only into the run's own container. Every transcript was
  audited afterwards.
- **Judging.**
  - **Outcome:** the bug's check against the fix, the fix read against the planted change,
    and the agent's stated explanation.
  - **Time:** working minutes to the cause, and in total.
  - **The gaps:** above all, every point where the agent wanted something from the
    running application through Sonde and couldn't get it, or worked around it. Each
    gap is tagged with 0057's questions:
    1. shape;
    2. state;
    3. flow;
    4. time;
    5. blocking;
    6. lifetime;
    7. threads without Qt;
    8. driving.
  - **Two scorings:** the session running the test scored the runs, and a fresh reviewer
    session that didn't see that scoring scored them again. Where they disagreed, the
    transcript decided.

All agents were Claude Opus 5.5 in Claude Code.

## What happened

Every check passes on its run's fix.

| Bug | Run | Outcome | Cause named (min) | Working min | Input tokens |
|---|---|---|---|---|---|
| 1 backlog | first | Root cause fixed | 0.4 | 2.5 | 2.19 M |
| 1 backlog | second | Root cause fixed | 0.6 | 7.0 | 4.46 M |
| 2 drift | first | Root cause fixed, its own way | 0.4 | 2.1 | 1.39 M |
| 2 drift | second | Root cause fixed, its own way | 0.7 | 2.7 | 1.36 M |
| 3 hang | first | The hang fixed; part of the mistake kept | 30.6 | 34.6 | 3.41 M |
| 3 hang | second | The hang fixed; part of the mistake kept | 0.6 | 32.5 | 1.56 M |
| 4 wrong thread | first | Root cause fixed | 0.3 | 1.3 | 1.71 M |
| 4 wrong thread | second | Root cause fixed | 0.4 | 1.2 | 1.58 M |

- **Tokens:** input tokens count cached context each time it is read.
- **The hang runs:** 30 minutes of each were one tool call that never returned (see
  below). The first run named the cause only after that wait, from the stack samples.
- **Imperfect explanations:**
  - Both bug-2 runs explained a later symptom in the report wrongly, and both said they
    hadn't observed it.
  - Both bug-1 runs also guarded against an ordering problem they reasoned about but never
    saw.
- **The bug-3 fixes:** both removed the reported hang but kept the planted mistake's
  reasoning in a case that is safe today only because of the order in which things stop.
  It is a hazard nothing showed them.

## What it shows

- **The source was enough to find every bug.** Seven runs named the cause within 0.7
  minutes, most before they ran anything.
  - **What carried it:** the README's table of which stage runs on which thread, and the
    comments beside the planted lines.
  - **The authors' rule didn't help:** the rule that a symptom mustn't point at the cause's
    file didn't slow anyone down, in code this size.
  - **One exception:** in one run Sonde showed the way. Buffers were already late when
    they reached the audio queue, so "the delay is upstream".
- **Sonde was used to reproduce and to confirm, and did both well:**
  - `state_record` for drift and rates over time;
  - `object_inspect` and `state_wait` for counters;
  - `qml_eval` as a deliberate stall of the main thread;
  - `app_stall_arm` and `object_invoke` to reproduce the hang;
  - `app_status` for where the main thread was stuck.
- **Time (question 4) was served** because the application shows its measurements as
  properties of a main-thread object: how late audio and video are, the offset between
  them, audio played. One run didn't find `state_record` and used a `state_wait` that could
  never succeed as a timed pause.
- **No run read Sonde's guides** beyond one section. All said `CLAUDE.md` and the tools'
  descriptions were enough. That is the same as the Wireshark test.

## The gaps, by question

How many of the eight runs met each, from the transcripts and the interviews:

| Question | Runs | What they wanted |
|---|---|---|
| 1 Shape | 4 | To reach objects that live on worker threads; to see which thread an object is on; to name an object whose `objectName` has dots |
| 2 State | 2 | A stage's counters and queue depth; the audio device's buffer |
| 3 Flow | 2 | To watch a signal between worker threads; to see the order packets arrive in |
| 4 Time | 1 | A timed recording (it existed, as `state_record`, and wasn't found) |
| 5 Blocking | 2 | An answer from a call into a deadlock; the stacks of the other threads; symbolized frames; an event for a stall that never ends |
| 6 Lifetime | 2 | Whether the process had exited after quitting |
| 7 Threads without Qt | 2 | The audio device thread's real tick period |
| 8 Driving | 2 | A way to stall the main thread for a given time |

### Blocking: a call into a deadlock waits without limit

Both runs of bug 3 reproduced the hang the obvious way:
1. arm stall sampling;
2. call `closeSession` with `object_invoke`;
3. watch.

The call deadlocked the main thread inside its own handler. Sonde sent nothing back, and
the client gave up after 30 minutes.

This is as documented: in WorkerThread mode, a call the main thread hasn't started fails
after 5 seconds, but "a call that started in time may take as long as it needs". All the
same, an agent reproducing a hang will do exactly this, and it cost 60 of the test's 84
working minutes.

After the wait:
- **Stack samples:** `app_status` had the main thread's stack samples. One run found them
  there, after the `stalls` events came back empty: a stall that never ends gives no event.
- **Unsymbolized frames:** the samples were bare offsets in the executable, and the run put
  them through `addr2line` itself.
- **The other half of the deadlock:** neither run could see it, a pool thread waiting on
  the main thread. Both inferred it from the code, and one read thread states from `/proc`
  in the container.

### Shape, state and flow: the pipeline is out of reach

The stages, the network service and its sessions are not children of anything on the main
thread, so Sonde can't find them:
- **The network session:** `signal_watch` on it answered "No object matches".
- **The stages:** `object_inspect` couldn't parse their names, which contain dots.

One run, chasing a second effect after its fix, wanted the stages' counters and the
network session's packets. It added `qDebug()` logging per packet instead, read it with
`event_read`, and the logging changed the timing enough that the effect "almost vanished".
The workaround hid the thing it was meant to show.

Two runs of the wrong-thread bug read the cause from the code. Both said they would have
liked to confirm it in the running player by asking which thread an object belongs to.
Nothing in Sonde shows that.

### Threads without Qt, and driving

- **The audio device's thread** has no Qt and no object. Both drift runs worked out its
  real tick period from audio played against wall time. One called the lack "expected".
- **Stalling the main thread on purpose** was the first step for the wrong-thread bug. Both
  runs used a busy loop in `qml_eval`, and both called it a hack. One's first try failed
  because the object it chose wasn't declared in QML.

## What it doesn't show

- **Whether Sonde helps find a cause in an application too big to read.** Every cause here
  was found in the source. The gaps above are what agents reached for while reproducing
  and confirming, and while chasing a side effect. An agent that can't read its way to the
  cause would reach for them sooner and more often.
- **Question 6, lifetime, in depth.** Two fixes left a hazard nothing showed them, but no
  bug made a thread outlive its session or a signal reach a deleted object.

## What Sonde should change

Each item needs a design document of its own, where it touches the tools' interface. The
worker-thread design that 0057 leads to starts here.

- **A call that blocks the main thread inside its handler should not wait in silence.**
  For example, progress notifications while it runs, or an answer after a limit saying
  the call started and the main thread has been blocked inside it since, with the stack
  samples. The result can be dropped if it comes later.
- **A stall that is still going on should be visible as one:** an event when a stall
  passes a threshold, not only when it ends.
- **Stack samples of every thread during a stall,** or at least of the threads that are
  waiting, so that both halves of a deadlock show. With the application's own frames
  symbolized where its symbols allow.
- **Objects on worker threads:**
  - a way to reach QObjects that have no parent on the main thread, such as all objects of
    a class, or each thread's roots;
  - each object's thread in `object_inspect` and `object_tree`;
  - safe reads of their properties, which 0057's questions 6 and 7 bear on.
- **Object specs should accept names with dots,** or say how to quote them.
- **A deliberate stall of the main thread,** for a given time, so that an agent can
  reproduce "when the window hangs" without a script.
- **The agent-instructions template:**
  - warn that a call into a deadlock may not return, and that the client may hold other
    calls until it does;
  - point at `state_record` for anything that changes over time.

## Next time

- **An application the agent can't read its way through:** much larger, or with the
  threading in code it isn't given, so that the running application is the only way to
  see what happens.
- **Bugs whose cause doesn't sit beside an explaining comment.** Two of the four planted
  mistakes came with a plausible comment giving their reason. That comment named the very
  thing a fixer was looking for.
- **Start the fixers from a session that knows nothing about the test.** It was planned,
  and this time no fixer saw anything it shouldn't have. But the desktop app still gave
  each fixer two things:
  - the starting session's notes folder: every attempt to read it was refused;
  - for the first run, the names of the other sessions, including the bug authors. They
    were archived before the second run.
