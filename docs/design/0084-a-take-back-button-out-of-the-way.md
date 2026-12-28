# 0084: A Take back button out of the way

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Implement five fixes from the tour's trial run (0082-0086)" (2026-12-09) |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-13 |
| **Updates** | [0048](0048-handing-control-between-user-and-agent.md) (the hand-over panel's button) |
| **Updated by** | [0171](0171-the-hand-over-panel-and-the-keyboard.md) (the buttons and the keyboard) |
| **Related** | [0049](0049-show-me-recording-the-users-turn.md) (recording the user's turn), [0076](0076-the-tour-with-an-agent-as-the-user.md) (the tour trial run), [0079](0079-activating-a-window-inside-qt.md) (activating a window) |

## Summary

The hand-over panel has one button. It says "Hand to agent" while the user has control,
and "Take back" while the agent has it. The panel sits at the bottom of the window, so the
button stays under the pointer when its meaning flips. A second click, a double-click, or
a click that seemed not to register takes control straight back. This document moves
"Take back" to the panel's heading row, as a smaller button. While the agent works, the
bottom row shows only the state. A press of a button that changed its meaning less than
half a second ago is ignored.

## Motivation

- **The tour's trial run (0076)** reported that "Hand to agent" and "Take back" are the
  same button, toggled in place. The triage confirmed it in the source
  (`HandoverState::primaryText()`). A double-click, or a second press by a user who
  thinks the first didn't register, takes control straight back. An agent acting as the
  user works from screenshots taken seconds apart, so it is the most likely to press
  twice.
- **The other direction has the same trap.** When the agent hands control to the user,
  "Hand to agent" appears where the user may already be clicking. Their click hands it
  straight back, with an empty reply.
- **"Take back" must stay easy to reach.** It is how the user interrupts an agent doing
  the wrong thing (0048), so it can't be hidden behind a menu or a confirmation.

The refusal text that the triage also asked for is done: the input tools now say "they
took it back at HH:mm with the hand-over panel's button".

## The MCP specification

Not relevant: the panel is a widget inside the application's window, and its events
already go through Sonde's `handover` event source. The MCP specification has nothing on
an application's own UI. MCP Apps
([SEP-1865](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/1865)) are
for UI in the client, not in the application.

## Design

### 1. Where each button is

| State | Heading row | Bottom row |
|---|---|---|
| The user has control ("Your turn", "Question") | light, heading, time | reply box, **Hand to agent** |
| The agent has control ("Agent working") | light, heading, time, **Take back** | the message only |
| Recording a turn (0049) | as the user has control | **Hand to agent**, **Hand back without it** |
| Bug recording | unchanged | unchanged |

"Take back" is a small, flat button, right-aligned in the heading row, in place of the
time; the time moves into the message line. It is on the opposite side of the panel from
where the user's last click was. The folded panel (the light alone) is unchanged:
unfolding it is a click in itself.

### 2. A short guard after a change

A press of either button is ignored for 500 ms after the panel's state changed. That is
longer than a double-click (the platform's `QStyleHints::mouseDoubleClickInterval()` is
400 ms by default) and short enough not to be noticed. Return in the reply box is guarded
too. The guard applies to the person's presses only. The agent's `app_handover` calls
aren't presses, and are never ignored.

### 3. The same in both panels

The Widgets panel (`src/widgets/handoverpanel.cpp`) and the Qt Quick panel
(`src/quick/handoverpanel.cpp`) both follow `HandoverState`. The layout change goes into
both, and the guard goes into `HandoverState::primary()` and `secondary()`, so both get it
from one place. A third-party panel built on `GuiIntegration::createHandoverPanel()` gets
the guard without changes.

### 4. Object names

The panel's buttons keep `sondeHandoverButton` (now only "Hand to agent", "Stop and
save", "Close") and `sondeHandoverWithoutButton`. "Take back" is
`sondeHandoverTakeBackButton`. The tour and the tests find the buttons by these names.
The panel stays out of `object_tree`, but `input_click` on a window coordinate reaches
it, as before.

### Tests

- `tests/gui`: after "Hand to agent", the bottom row has no button, and "Take back" is in
  the heading row. A second press within 500 ms changes nothing. A press after 600 ms
  takes control back. Both panels are tested.
- `app_handover` right after a press is not ignored.
- The tour's hand-over chapter is run again with an agent as the user, and its
  walkthrough output updated from that run.

## Alternatives considered

- **Only the guard:** the smallest change, but a user who waits a second and clicks again,
  thinking the first press failed, still takes control back. An agent acting as the user,
  working from screenshots taken seconds apart, is the most likely to do that.
- **A confirmation before "Take back":** safe, but slow, just when the user wants to stop
  the agent.
- **Two buttons always visible, one disabled:** both meanings stay under the pointer, and
  a disabled "Take back" while the user has control says nothing useful.
- **Telling agents not to press the panel:** the tour's user agent *is* the user, so it
  must press it.

## Decisions

Each with a recommendation first. All recommendations were accepted on 2026-12-09.

### 1. Moving "Take back"

- **Recommended: to the heading row, as a small button,** with the bottom row showing
  only the message while the agent works.
- *Only the guard:* see Alternatives.

### 2. The guard

- **Recommended: 500 ms, on both buttons and Return, in `HandoverState`.**
- *The platform's double-click interval:* follows the user's setting, but it can be as
  short as 200 ms, which doesn't cover a press that seemed not to register.
- *No guard:* the move alone covers "Take back", but not "Hand to agent" appearing under
  a click.

### 3. Where the time goes

- **Recommended: into the message line,** "Your turn ended; the agent is working.
  (10:42)". The heading row then has room for the button.
- *A second line in the heading:* a taller panel.

## Implementation notes

Implemented on 2026-12-09, in `src/gui/handover.cpp` (`HandoverState::takeBack()`,
`takeBackText`, the guard), `src/widgets/handoverpanel.cpp` and
`src/quick/handoverpanel.cpp`.

- **`takeBackText`** is a property of its own; `primaryText` is empty while the agent
  works, and the panels hide a button with no text.
- **The guard** starts on every change of who has control, on a recording starting, and
  on a bug recording starting or ending. `HandoverState::setPressGuard()` sets its length;
  the GUI tests set 0, except the test of the guard, which sets an hour, so how fast the
  machine is doesn't matter.
- **Checked by hand** on the tour on macOS, with `build/sonde`: the user's turn, with the
  time beside the message. The agent's turn needs the user's press, which the agent can't
  make while the user has control; the unit tests check its layout (`Take back` above the
  bottom row).

## References

- `src/gui/handover.cpp` (`HandoverState::primary()`, `primaryText()`), `src/gui/handover_p.h`
- `src/widgets/handoverpanel.cpp`, `src/quick/handoverpanel.cpp`
- [tools.md](../guide/tools.md) (the hand-over panel), `examples/tour/TOUR.md` (the
  hand-over chapter)
