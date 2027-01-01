# 0183: Recording a surface

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Record what the user does in a window the application draws (0183)" (2026-12-31) |
| **Created** | 2026-12-31 |
| **Updated** | 2026-12-31 |
| **Updated by** | [0184](0184-holds-and-sticks-in-a-recording.md) (holds and sticks), [0186](0186-taking-control-without-qt-gui.md) (taking control) |
| **Related** | [0035](0035-repro-scripts.md) (repro scripts and `sonde record`), [0048](0048-handing-control-between-user-and-agent.md) (the hand-over panel), [0049](0049-show-me-recording-the-users-turn.md) (show me), [0158](0158-input-for-an-application-without-qt-gui.md) (surfaces, spaces and places), [0176](0176-gamepad-input-for-a-surface.md) (gamepads) |

## Summary

`sonde record` and "show me" record what the user does through a Qt event filter, and
"show me" hands over with a panel that is a Qt window. An application that draws its own
window as a `Sonde::Surface`, without Qt GUI, has neither: Sonde sends it input, and never
sees the user's. Such an application gains a call to report the input its user gave, as
the `InputEvent`s Sonde already sends it; Sonde records those as the surfaces' input tool
calls, for `sonde record` and for "show me"; and `app_handover` comes to an application
without Qt GUI, which shows the turn in its own UI and hands control back through its port.

## Motivation

From Mote's list (2026-12-31): a user of Mote, a game engine on `Sonde::Embedded` with an
SDL window, can't show a bug for the agent to turn into a repro script. `sonde record`
fails, as the recorder's methods aren't there without Qt GUI, and `app_handover` isn't a
tool there at all. So the user describes in words what they did, and the agent guesses the
clicks: the very thing "show me" (design 0049) was made to end.

The application already turns Sonde's `InputEvent`s into its own events (an SDL game:
`SDL_PushEvent`). Reporting its user's events is the same mapping the other way, in the
loop that polls them.

## Prior art

### The MCP specification

- [Elicitation](https://modelcontextprotocol.io/specification/2026-07-28/client/elicitation)
  in the current specification: a server asks the user, through the client, for
  structured input. *Not suitable:* it asks the user a question in the agent's client;
  here the user works in the application, and the agent needs what they did there. Design
  0048 weighed it for the hand-over itself, with the same verdict. (Not fetched again for
  this design.)
- [The SEP survey](../research/mcp-seps-2026-12.md) lists nothing on recording a user's
  input. *Nothing to use.*

### Elsewhere

From memory, not fetched for this design:

- **SDL's own event recording,** as in SDL's test harness, which writes events to a file
  and plays them back: in SDL's terms, not as calls an agent can read or edit. *Not
  suitable* as the record; it is the application's job to map its events, which it
  already does the other way.
- **Playwright's codegen:** records a user's actions as calls of its own API. *Used as
  the model,* as `sonde record` already is: the record is the calls the agent would make.

## Decisions

### D1. How a surface's user input reaches Sonde

- **A (recommended): `ThreadPort::reportInput(surface, event)`, an `InputEvent` the
  application's user gave, called on the loop's thread where it polls its events.** The
  same struct the input function takes, so an SDL game maps `SDL_Event` to `InputEvent`
  beside the mapping it already has the other way. Cheap when nothing records: Sonde
  drops it at once. Sonde's own events come back through the application's event queue
  too: Sonde drops a reported event that matches one it delivered to that surface and
  that hasn't come back yet, in order, as it delivered them.
- B: an optional `Surface::userInput` function that Sonde calls each pump, for the events
  since the last. The application must queue them meanwhile, and Sonde's own events still
  need telling apart.
- C: Sonde reads the application's events itself (an SDL event watch). Sonde would depend
  on SDL, and on each toolkit an application might use.

*Decided (2026-12-31):* A, as recommended.

### D2. What a surface's recording holds

- **A (recommended): the surfaces' input tool calls, aimed as an agent would aim them: at
  a place where the event was on one (`object`, with `x` and `y` within it if not near its
  middle), else in the surface's logical pixels.** Press and release make a click or a
  drag, as the Qt recorder makes them; keys make `input_keys`, text `input_text`, the
  wheel `input_scroll`, a gamepad `input_gamepad`. Pauses are commented-out `sleep()`s as
  now. A place moves with the game, as a cell or a button does, so a place's name keeps
  the step working after the view scrolls.
- B: pixels only. Simpler, but a script breaks once the view scrolls or the window is
  another size.
- C: in a space, such as world cells, when the surface has one. A game knows its cells,
  but a click on its own menu isn't in world cells; which space fits is the application's
  knowledge, and a place says it.

*Decided (2026-12-31):* A, as recommended.

### D3. Handing over without Qt GUI

- **A (recommended): `app_handover` in an application without Qt GUI, with the turn shown
  by the application.** It refuses the acting tools during the user's turn as in Qt
  (`ServerPrivate::holdTools`), and has the same `handover` event source. The application
  learns of each change through `ThreadPort::setHandover(function)`, on its loop's thread:
  who has control, the agent's message, whether it records; and gives control back with
  `port.handBack(reply)`. An application that sets no handover function has no
  `app_handover`, as now: with no panel, the user couldn't hand back.
- B: only `sonde record`, from a terminal, for surfaces: no hand-over. Smaller, but the
  agent can't ask to be shown, which is Mote's case.
- C: Sonde draws a panel onto the surface's frame. Sonde would draw into the application's
  pixels, in whatever renderer it uses, and take input meant for the game.

*Decided (2026-12-31):* A, as recommended.

## Design

Assuming the recommendations:

- `ThreadPort::reportInput(const std::string &surface, const InputEvent &event)`: on the
  port's thread. Dropped at once unless a recording is on. One that matches the oldest
  event Sonde delivered to that surface and hasn't yet seen come back (kind, position,
  button, key, text) is Sonde's own, and dropped.
- A surface recorder in Core, beside the surfaces' input tools: the `sonde/recordStart`,
  `recordSteps` and `recordStop` methods, where the Qt recorder isn't, so `sonde record`
  works unchanged. Its steps are the surfaces' input tools' calls (D2), with the window
  named when there is more than one surface.
- `app_handover` for an application without Qt GUI, when it has set a handover function:
  `user`, `question`, `show`, `agent` and `close`, as in Qt. `show` records the user's
  turn with the surface recorder, and the `handover` event carries the steps.
- `without-qt.md` shows the mapping back for an SDL game, `setHandover` and `handBack`;
  `repro-scripts.md` and `tools.md` say they work for surfaces too.

### Tests

An embedded server with a surface that reports events: Sonde's own come back and aren't
recorded; the user's are, as a click on a place, a drag in pixels, keys, text, and a
gamepad button. `sonde record` against it writes a script that runs and replays them.
`app_handover` with `show`: the handover function sees the turn; the acting tools are
refused; `handBack` ends it, and the event carries the steps.

## Alternatives considered

- **Recording `InputEvent`s raw, replayed as they were:** a record no one can read or edit,
  and not the calls the agent makes; D2 keeps the form of every other recording.
- **A hand-over without a handover function, ended by a timeout:** the user can't say they
  are done, nor what they saw.

## Implementation notes

Built in "Record what the user does in a window the application draws (0183)"
(2026-12-31), in `src/core/surfacerecording.cpp`, with the public calls in
`threadport.h`: `reportInput()`, `setHandover()` with a `PortHandover` struct, and
`handBack()`.

- **Sonde's own events are noted as they are delivered,** in `PortState::deliver()`, before
  the input function is called, since an application may report an event from inside it;
  one the surface didn't take, or threw on, is forgotten, as it won't come back. Moves
  aren't noted, as they aren't recorded. The matching also compares the wheel's deltas and
  a gamepad's values, beside the fields D1 named.
- **The steps are made when asked,** from the events kept, rather than as they come: a
  release completes its press, and a run of text or keys merges into one step, so making
  them at `recordSteps` keeps the port's thread to a copy under a lock. A recording keeps
  at most 20,000 events.
- **A key that types text gives way to its `Text` event:** a key named by one character, or
  `Space`, without Ctrl, Alt or Meta. Modifiers alone aren't recorded; a chord carries
  them. A gamepad axis is recorded with `hold`, at the value it reached, as the last of a
  run of moves.
- **A drag ends on a place** only when it ends near the place's middle (`toObject`);
  otherwise at the surface's pixels, as the tool takes `toX` and `toY` only there.
- **The handover function runs in the pump after `app_handover` is answered,** as every
  call into the port does; the reply doesn't wait for it. The process has one handover
  port, the one that set a function last. The acting tools held during the user's turn are
  the surfaces' input tools, `object_invoke` and `object_set`.
- **A port that ends during the user's turn** gives control back to the agent, and the
  event says so (`threadEnded`), as the Qt panel's window closing does.
- **The release review found three gaps,** fixed in "Fix what the review of surface
  recording found" (2026-12-31). A key that may type was dropped for the `Text` event
  expected after it, but a game that doesn't call `SDL_StartTextInput()` gets none, so
  `WASD` recorded nothing: the key is now held back and recorded as a key unless its text
  follows. With more than one surface, a double click and a run of wheel turns didn't
  merge, as the step's `window` wasn't in what the merge compared. And `setHandover({})`
  left `app_handover` able to give the user a turn nothing showed: it now ends the turns.
  How long a key or button was held, and a stick's path, aren't recorded yet: that needs a
  design of its own.

## Open questions

- Matching Sonde's own events by content can mistake a user's identical event, a click at
  the same point in the same pump, for Sonde's. While the user has control Sonde sends
  nothing, so this matters only for `sonde record` while an agent drives too.

## References

- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md),
  2026-12-31: "show me and sonde record can't record an application that draws its own
  window".
- [docs/rough-edges.md](../rough-edges.md), the same entry, brought here.
