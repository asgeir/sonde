# 0184: Holds and sticks in a recording

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Record holds and stick moves (0184)" (2026-12-31), "Hold mouse buttons down (0185)" (2026-12-31) |
| **Created** | 2026-12-31 |
| **Updated** | 2026-12-31 |
| **Updates** | [0183](0183-recording-a-surface.md) (recording a surface) |
| **Updated by** | [0185](0185-mouse-buttons-held-down.md) (mouse buttons held down) |
| **Related** | [0035](0035-repro-scripts.md) (repro scripts), [0163](0163-keys-held-down.md) (keys held down), [0176](0176-gamepad-input-for-a-surface.md) (gamepads) |

## Summary

A recording of a surface (design 0183) keeps what was pressed, but not for how long, and a
gamepad stick only where it ended. In a game that is most of what the user did: holding W
walks, and a stick pushed and let go steps aside. A key, button or gamepad button held
past a short time becomes a hold and a release, with the time between kept as a wait the
replay keeps; a stick's movement becomes a step at each turn of its path.

## Motivation

The release review of 1.32.0 found that a recording of the user walking into a wall,
holding W for two seconds, replays as one tap; a stick pushed right for half a second and
let go records `left_x: 0`, so the replay doesn't move; and a stick moved for ten seconds
is one step. Mote, the game that asked for 0183, is moved this way.

## Prior art

### The MCP specification

- The [current specification](https://modelcontextprotocol.io/specification/2026-07-28) and
  the SEPs in [the survey](../research/mcp-seps-2026-12.md): nothing about input, or about
  recording it. *Not relevant*, as 0183 found.

### Elsewhere

- Unity's Input System records raw events with their time stamps in an
  [`InputEventTrace`](https://docs.unity.com/en-us/com.unity.inputsystem/7.1.0/manual/record-events),
  and its
  [`ReplayController`](https://docs.unity.com/en-us/com.unity.inputsystem/7.1.0/script-reference/unityengine/inputsystem/lowlevel/inputeventtrace/replaycontroller)
  replays them at their original timing, or a frame at a time. *Used in part:* timing is
  what makes a hold a hold. A raw trace is not: the agent reads the steps, and a script of
  events is not one of tool calls.
- Playwright's [`keyboard.down()` and
  `keyboard.up()`](https://playwright.dev/docs/api/class-keyboard): a hold as two calls, and
  what comes between them under the hold. *Used:* the surfaces' tools already have it, as
  `hold` and `release` (design 0163).

## Decisions

### D1. What a hold becomes

- **A (recommended): a hold and a release, with the wait between.** A key, mouse button or
  gamepad button down for 250 ms or more becomes the tool's step with `hold: true` at its
  press and `release: true` at its release, and what came between in order: W held while
  Space is tapped is a hold of W, Space, and its release. Shorter is a tap, as now. It is
  what the tools already take, and overlapping holds come out right.
- B: one step with `frames`, the pumps the port ran between the press and the release.
  Exact for a game with a fixed step, but nothing else can happen during it, so W held
  while jumping can't be written; and the port counts no pumps today.
- C: a step with `holdMs`, which the tools would have to learn. New arguments in every tool
  for what A says with the ones they have.

*Decided (2026-12-31):* A, as recommended.

### D2. How the replay keeps the time

Today a pause of a second or more is written as a commented-out `sleep()`, as a script
should not wait for the user's thinking. Under a hold, the time is the action.

- **A (recommended): a wait under a hold is real.** While something is held, `sonde record`
  writes the time to the next step as `sleep(ms)`, not commented out; a pause with nothing
  held stays as now. The event's steps for "show me" carry it as `pauseMs` as they do, with
  `held: true` beside it, so the agent knows that one matters.
- B: every pause real. A script then waits wherever the user hesitated, the thing 0035
  avoided.
- C: a wait in pumps (a new `input_wait {frames}`): exact for a fixed step, but a new tool,
  against the token budget, and a wall-clock hold is what the user did.

*Decided (2026-12-31):* A, as recommended.

### D3. What a stick's movement becomes

- **A (recommended): a step at each turn.** A run of axis moves becomes a step where the
  value turns back (an extreme) and where it comes to rest (within 0.1 of 0), with the
  time between as in D2, since a stick off-centre is held. A flick right and back is
  `left_x: 1` held, a wait, and `left_x: 0`. A merge never spans more than 250 ms from the
  run's first event, so a long sweep is a few steps, not one.

*Decided (2026-12-31):* A, as recommended.
- B: a sample every 100 ms. Simple, but many steps for a stick held still, and it misses a
  short flick's peak.
- C: keep the end value, as now, and only stop the merge resetting its clock. The flick is
  still lost.

## Design

As the recommendations: a hold of 250 ms or more is `hold: true`, the steps under it, and
`release: true`; the time to the next step while anything is held, a stick off rest
included, is a real `sleep()` in `sonde record`'s script and `held: true` beside `pauseMs`
in "show me"'s steps; a stick's path is its turns and its rests. All of it is in
`StepMaker`, from the events kept, as 0183 made the steps when asked.

### Tests

The recording test in `tests/embedded/test_embedded.cpp` gains W held for 400 ms with a
tap of Space under it, and a stick flicked right and back; the script it writes holds W,
taps Space, waits, and lets go, and the replay's events have W down across Space.

## Alternatives considered

The options under each decision.

## Implementation notes

Built in "Record holds and stick moves (0184)" (2026-12-31), in `StepMaker` in
`src/core/surfacerecording.cpp`, with the `held` wait written by `reproscript.cpp`.

- **The holds and a stick's steps are found looking ahead,** in a pass over the events
  before the steps are made (`findHolds()`, `findAxisSteps()`): a press is a hold only
  once its release is seen, and a stick's turn only once it has come back from it, and a
  step must come out in its place among the others.
- **A key that types is never a hold:** a key with text after it is typing, and the text
  records it, repeats and all. A held key's repeated presses are dropped. A modifier alone
  is never a hold either; a chord carries it.
- **A wait under a hold is kept from 10 ms;** less is the same moment. While anything is
  held, steps don't merge, so each keeps its own wait. Moves of a gamepad's axes within
  50 ms share a step.
- **A mouse button held is still a click:** the surfaces' `input_click` takes no `hold` or
  `release`, unlike `input_keys` and `input_gamepad`, so D1 is built for keys and gamepad
  buttons only. A mouse hold waits for the tool to take one: built with 0185 in "Hold
  mouse buttons down (0185)" (2026-12-31), for a press held still.
- **Replaying the test's script found a bug of 0163's:** `sonde run` lets go of the keys a
  script held at its end, and with none held the release planned no events, whose first
  step never ran; the call waited 10 seconds for the watch to give up. A plan with no
  events is now answered at once.

## Open questions

- 250 ms is a guess at what a tap is: a quick tap in a game is 50–120 ms. The review of
  the first real recording from Mote should settle it.

## References

- The release review of 1.32.0 (2026-12-31), and 0183's implementation notes.
