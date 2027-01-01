# 0185: Mouse buttons held down

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Hold mouse buttons down (0185)" (2026-12-31) |
| **Created** | 2026-12-31 |
| **Updated** | 2026-12-31 |
| **Updates** | [0163](0163-keys-held-down.md) (keys held down), [0184](0184-holds-and-sticks-in-a-recording.md) (holds in a recording) |
| **Related** | [0158](0158-input-for-an-application-without-qt-gui.md) (surfaces), [0176](0176-gamepad-input-for-a-surface.md) (gamepads), [0027](0027-tool-names-and-token-cost.md) (the tool list's cost) |

## Summary

An agent can hold keys and gamepad buttons across calls (0163, 0176), but not a mouse
button: `input_click` presses and lets go within a call, and `input_drag` holds the button
only while it moves. A game charges a shot while the button is down, fires while it is,
or aims with the right button held; a user who did so in a recording gets a click (0184
left it out). `input_click` gains `hold` and `release`, as `input_keys` has them; while a
button is held, `input_move` moves with it down; and a recording of a surface records a
mouse button held still as a hold and a release.

## Motivation

0184 records a key or gamepad button held as a hold, but a mouse button held still
records as a click: the surfaces' `input_click` has no way to say "and keep it down".
0163 named this as a non-goal, to follow the same pattern if asked for. Mote's games
charge and aim with the mouse, so a recorded "charge the shot, then let go" replays as a
tap, and an agent can't fire while it moves.

## Prior art

### The MCP specification

- The [current specification](https://modelcontextprotocol.io/specification/2026-07-28)
  and the SEPs in [the survey](../research/mcp-seps-2026-12.md): nothing for synthesising
  input, as 0163 found. *Not applicable.* Sessionless MCP (SEP-2567) still means held
  state belongs to the window, not to a session (0163, D3).

### Elsewhere

- [W3C WebDriver, Actions](https://www.w3.org/TR/webdriver2/#actions): a pointer source's
  `pointerDown` adds its button to the source's pressed buttons until a `pointerUp`, and
  [Release Actions](https://developer.mozilla.org/en-US/docs/Web/WebDriver/Reference/BiDi/Modules/input/performActions)
  lets go of what is still down. *Used:* as 0163 used it for keys.
- [Playwright's mouse](https://playwright.dev/docs/api/class-mouse): `down()` and `up()`
  with a `button`, and `move()` between them moves with it down. *Used:* the shape, a move
  while held is a drag.
- Selenium's
  [`pointer_up`](https://www.rubydoc.info/gems/selenium-webdriver/3.6.0/Selenium/WebDriver/PointerActions)
  lets go "at the current mouse location". *Used:* a release with no point lets go where
  the pointer is.

## Decisions

### D1. How an agent holds a mouse button

- **A (recommended): `hold` and `release` on `input_click`.** `"hold": true` moves to the
  point and presses the button, and leaves it down; `"release": true` lets go, at the
  point given, or where the pointer is when none is. Two booleans in one schema, as on
  `input_keys` and `input_gamepad`, and a script reads the same for all three.
- B: two new tools, `input_mouse_down` and `input_mouse_up`. Clearer, but two more tools
  against the token budget, for `input_click` with a switch.
- C: `hold` on `input_drag`, leaving the button down at the end. Covers "press, move,
  keep holding", but not a button held still, which is what a charge is.

*Decided (2026-12-31):* A, as recommended.

### D2. Where it works

- **A (recommended): a surface and a Qt window alike,** as 0163 made keys: the same
  arguments in both. In Qt, the press and release go through the same path as a click's
  (`qt_handleMouseEvent`), and moves while held carry the button, as a drag's do.
- B: a surface only, as the recording needs. Half the work, but the tools would differ
  between a Qt window and a surface, which 0163 set out to avoid.

*Decided (2026-12-31):* A, as recommended.

### D3. What other input does while a button is held

- **A (recommended): input carries it.** `input_move` moves with the button down, as a
  drag: a game sees it held while aiming. A key, the wheel, and another button's click go
  as usual, their events with the held button in their state. A click or drag of the held
  button itself is refused, naming it, as it is already down; `release` first. Every input
  tool's reply says "Buttons still held: left" as it says which keys are, and `window_list`
  lists them.
- B: a held button changes nothing else; moves are plain. Simpler, but a drag across calls,
  the reason to hold, isn't one.

*Decided (2026-12-31):* A, as recommended.

### D4. When a held button is let go

- **A (recommended): as a held key,** by 0163's D3: at a `release`, when its window or
  surface goes, and at the end of a `sonde run` script, which lets go of what it held. A
  `release` with nothing held answers at once, saying so.
- B: at the end of the call that held it unless renewed: a lease, which 0163 turned down
  for keys.

*Decided (2026-12-31):* A, as recommended.

### D5. What a recording makes of a mouse button held

- **A (recommended): held still, a hold and a release;** a press held 250 ms or more that
  moved less than a click's 4 pixels is `input_click` with `hold`, the steps under it, and
  `input_click` with `release`, the wait kept as 0184 keeps it. A press that moved stays
  an `input_drag`, as now.
- B: also a moving hold as `hold`, the pointer's path as `input_move` steps, and
  `release`. Exact for aiming while held, but moves aren't recorded now, and a path is many
  steps; a later design, if a recording needs it.

*Decided (2026-12-31):* A, as recommended.

## Design

Assuming the recommendations.

**`input_click`** takes `hold` and `release`, booleans, on a Qt window and a surface:

| Call | Does |
|---|---|
| `{"x": 10, "y": 20, "hold": true}` | Moves there, presses the left button, leaves it down |
| `{"button": "right", "object": "start", "hold": true}` | Presses the right button on a place |
| `{"release": true}` | Lets go of the left button where the pointer is |
| `{"release": true, "x": 50, "y": 60}` | Moves there with it down, and lets go |

`hold` and `release` together, `count` with either, or `frames` with `release` are
refused. A `hold` of a button already held is refused, naming it; a `release` of one not
held says nothing was held, at once.

While a button is held, `input_move` moves with it down, and every event carries it in its
buttons. A surface keeps the held buttons beside its keys and gamepads (`HeldOn`), and a Qt
window beside its held keys. Replies end with "Buttons still held: left", and
`window_list` lists them.

A surface's recording finds a still press of 250 ms or more as a hold, by 0184's rules,
and writes `input_click` with `hold` and `release`.

### Tests

- A surface: hold the left button, move twice, release at a point: the events are a press,
  two moves with the button, and a release there; the replies say what is held.
- A Qt window: hold on a widget, move, release on another: the widget sees press, moves
  with `Qt::LeftButton`, and release; a held button's click is refused.
- The recording test: a still press of 300 ms records as a hold and a release.

## Alternatives considered

The options under each decision.

## Implementation notes

Built in "Hold mouse buttons down (0185)" (2026-12-31).

- **A Qt window's held buttons are the pointer's own:** Sonde's input tools already kept
  the buttons they had pressed (`PointerState`), for every later mouse and wheel event, so
  a hold is a press without its release, and nothing new keeps them. They go with the
  window the pointer was in, as 0092's do, and `window_list` lists them for that window.
- **On a surface, held presses sit with the held keys** in `HeldOn`'s list, so the
  delivery that already noted presses and releases keeps them between calls; a move
  updates where a held button is, for a release with no point. `input_keys` sees only the
  keys.
- **The structured results and `window_list` name them `heldButtons`,** beside the keys'
  `held`, which stays as it was.
- **`sonde run` notes each `input_click` hold,** by window and button, and lets go of
  them at the end of the script, as it does keys and gamepads.
- **The Qt test lets go in the same widget,** at another point, rather than on another
  widget: what it checks, the move with the button down and the release there, is the
  same.
- **A held button grabs the pointer,** found in the 1.33.0 review and fixed in "Fix what
  the 1.33.0 review found" (2027-01-01). Qt keeps a press's window for its moves and
  release only when the platform gives it no window, and Sonde names one, so a move over
  another window took the button there, and that window got the release. While
  `input_click`'s hold is down, the pointer's events now go to the window it was pressed
  in, at the same point on the screen.

## Open questions

- A touch screen's long press is this on a phone; Sonde's touch input (if it comes) would
  want the same shape.

## References

- [0163](0163-keys-held-down.md)'s non-goals, and 0184's implementation notes.
