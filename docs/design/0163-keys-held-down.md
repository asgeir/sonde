# 0163: Keys held down

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Keep keys held down (0163)" (2026-12-27) |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Updates** | [0158](0158-input-for-an-application-without-qt-gui.md) (input for a surface) |
| **Updated by** | [0185](0185-mouse-buttons-held-down.md) (mouse buttons held down) |
| **Related** | [0073](0073-mcp-without-a-handshake.md) (no session), [0035](0035-repro-scripts.md) (repro scripts), [0027](0027-tool-names-and-token-cost.md) (the tool list's cost) |

## Summary

`input_keys` presses a chord, any modifiers and one other key, and lets go of all of it
before it replies. An agent can't hold two keys at once (W and D, to walk diagonally),
can't hold one while doing something else (W while pressing Space, or while clicking),
and can't hold one for longer than a call. A game is played with keys held down, so an
agent can't control a player character. This design lets a chord have several keys, and
lets `input_keys` press keys and leave them down, with `"hold": true`, until a later call
lets them go, with `"release": true`. Every input tool's reply says which keys are still
held.

## Motivation

Mote, a game sandbox that embeds Sonde (its rough edges, 2026-12-27), found it couldn't
steer a player character: a character moves while its key is down, and turns or runs
diagonally while two are. With `input_keys`:

- **One key per chord.** `"keys": "W+D"` fails with "Unknown modifier 'W' in 'W+D'": a
  chord is modifiers and one key, as in a `QKeySequence`.
- **Nothing stays down.** Each call lets go of every key before it replies. On a surface,
  `frames` holds each key for up to 600 pumps, but the call's other keys come after it,
  not with it, and the agent can't act while it waits.
- **The same for Qt.** A game drawn in a `QWindow` or with Qt Quick has the same limits;
  Qt's `input_keys` presses and lets go in one go, with no frames at all.

### Goals

- An agent can hold several keys at once, hold them across calls, and do other things
  (look, click, press other keys) while they are held.
- It always knows what is still held, and nothing stays held by accident for long.
- The same arguments for a Qt window and a surface.

### Non-goals

- Holding a mouse button across calls (fire while moving): `input_drag` holds one within
  a call. It would follow the same pattern, later, if asked for.
- A timeline of several devices in one call, as WebDriver's actions have (see Prior art).
- Recording a user's held keys in "show me" ([0049](0049-show-me-recording-the-users-turn.md)): the recorder still records presses.

## Prior art

### The MCP specification

- The [current specification](https://modelcontextprotocol.io/specification/2025-11-25)
  and the SEPs surveyed in `docs/research/mcp-seps-2026-12.md` have nothing for
  synthesising input. *Not applicable:* the tools stay Sonde's own.
- [SEP-2567, Sessionless MCP](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2567)
  (Final): there is no session, and state across calls lives in handles passed as
  arguments (0073). *Used as a constraint:* held keys can't be let go "when the session
  ends", because there is none; they belong to the application's window, like its focus,
  and D3 says when they are let go.
- [SEP-2663, Tasks](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2663):
  a long call answered with a handle. *Not suitable:* a held key isn't a call that is still
  running; the agent has to be free to make other calls while it is held.

### Other prior art

- [W3C WebDriver, Actions](https://www.w3.org/TR/webdriver2/#actions) (the 2026-12-23
  draft). A `keyDown` adds the key to its source's pressed keys, and only a `keyUp` or
  *Release Actions* takes it out, so keys stay down from one *Perform Actions* command to
  the next. Release Actions lets go of every key and button still down, last pressed
  first. "There is no implicit key repetition." Several devices in one command run side by
  side in ticks. *Used:* held state across calls, release of everything, last pressed
  first, and no repeat. The ticks are *not suitable* for now: a timeline in one call
  doesn't let the agent look between steps.
- [Playwright's keyboard](https://playwright.dev/docs/api/class-keyboard): `down()` holds a
  key until `up()`, and a second `down()` of a held key is a repeat. *Used:* the shape,
  down and up, rather than a new tool for each.
- `xdotool keydown`/`keyup`: the same shape on X11. *Used* only as confirmation.

## Decisions

### D1. How an agent holds and lets go

- **A (recommended): two arguments of `input_keys`.** `"hold": true` presses the keys and
  leaves them down; `"release": true` lets go of the keys given, or of every held key when
  `keys` is left out. One tool, two booleans in its schema: a few tokens of the tool
  list's budget. The same arguments on a Qt window and a surface.
- B: two new tools, `input_key_down` and `input_key_up`. Clearer names, but two more tools
  in a list with a token budget, for what is `input_keys` with a switch.
- C: a timeline in one call, as WebDriver's actions: keys and the mouse, side by side, with
  pauses. Exact for a scripted combination, but nothing is held between calls, so the
  agent can't look while a key is down; a later design may add it.
- D: only D2 (several keys in a chord) with `frames`: holds W and D together, but still
  only within a call.

*Decided (2026-12-27):* A, as recommended.

### D2. Several keys in one chord

- **A (recommended): a chord may have several keys:** `W+D`, `Shift+W+D`. They go down in
  the order given, after the modifiers, and come up in the reverse order, before them. The
  `+` key itself is written as `QKeySequence` writes it, last: `Ctrl++`. For a Qt
  window, a chord of one key stays a `QKeySequence`, so shortcuts and `dryRun` work as
  today; a chord of several keys is pressed as key events only, and `dryRun` refuses it,
  as no shortcut has two keys.
- B: one key per chord, as now: W and D are held with two `hold` calls. Works with D1,
  but two calls where one would do, and the keys go down a call apart.

*Decided (2026-12-27):* A, as recommended.

### D3. When held keys are let go

- **A (recommended): when released, or when their window goes.** A held key stays down
  until a `release`, or until its window is closed or its surface removed (it is then let
  go as far as there is still something to tell). Every input tool's reply ends with
  "Held: W, D" while any are, and `window_list` lists them for each window, so an agent
  that forgot sees it on its next call. A repro script's run lets go of whatever it held
  when it ends, as `sonde run` stands for one run of the application.
- B: a lease: `hold` takes `seconds` (at most 60), after which the keys are let go unless
  held again. Nothing stays down for long by accident, but a slow agent's turn (a
  screenshot and some thinking can take 30 s) would need to renew, and a key coming up
  on its own is a surprise of its own.
- C: let go when the client that held them disconnects. MCP has no session (SEP-2567), and
  the HTTP transport has no lasting connection, so this would hold for stdio and the
  socket only.

*Decided (2026-12-27):* A, as recommended.

### D4. A held key's auto-repeat

- **A (recommended): none.** One key-down event, however long it is held, as in
  WebDriver. A game reads whether a key is down, not its repeats; a text field that wants
  repeats gets them from `repeat`.
- B: repeats as a keyboard gives them (after half a second, about 30 a second), for a Qt
  application that acts on `isAutoRepeat()`. Many events, a stream to explain in replies,
  and for a surface a rate in pumps rather than seconds.

*Decided (2026-12-27):* A, as recommended.

### D5. Held modifiers and other input

- **A (recommended): a held modifier is in every later event's modifiers** until it is let
  go: a click with Shift held is a shift-click, a scroll with Ctrl held zooms, and a chord
  pressed meanwhile has it too, as on a keyboard. Held keys that aren't modifiers change
  nothing else.
- B: held keys change nothing else; a modified click still says `shift` itself. Simpler,
  but "hold Shift, click three items" then needs `shift` on each click as well.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

**`input_keys`** takes two more arguments:

| Argument | Meaning |
|---|---|
| `hold` | Press the keys and leave them down. |
| `release` | Let go of the keys given, or of every held key without `keys`. |

A chord may have several keys, `W+D`; a sequence's chords are still parted by `, `.
With `hold`, every chord of the sequence goes down and stays down, in order. `repeat` and
`frames` mean what they do now; with `hold`, `frames` is the pumps between one key going
down and the next. Pressing a key that is already held is a key-down again, a repeat
(`isAutoRepeat()` for Qt), as Playwright's second `down()` is. Releasing a key that isn't
held is an error that names what is held.

**The held keys** belong to a window: for a Qt window, a list beside its focus; for a
surface, the `Delivery`'s `held` list of 0158 becomes the surface's, kept on its port
after the call. A surface still takes one tool's events at a time (0158); a hold doesn't
keep the surface after its call has replied. A hold given up after the time limit lets go
of what it pressed, as any delivery does.

**Replies.** Every input tool's reply ends with `Held: W, D` while keys are held, and its
structured result has `held`, a list of key names. `window_list` gives `held` for each
window with any.

**Modifiers.** A held `Shift`, `Ctrl`, `Alt` or `Meta` is added to the modifiers of every
later key, mouse and wheel event to its window until it is let go.

**When they go.** On `release`, last pressed first, one key-up a pump on a surface; when
the window is closed or the surface removed; at the end of a `sonde run`.

## Implementation notes

All in "Keep keys held down (0163)" (2026-12-27).

- **The reply's line** is `Keys still held: W, D (input_keys with release lets go).`
  rather than `Held: W, D`: the reply of a tool that held nothing itself has to say what
  the keys are and how to let them go. A Qt window's line names the window when keys are
  held in more than one.
- **A surface's replies are text,** as all of 0158's are, so they have no structured
  `held`; the line and `window_list` say it. Qt's replies have `held`.
- **Pressing a held key** (no `hold`) is a key-down and a key-up, and the key is no longer
  held afterwards, on both sides: the key-up is the press's. Neither marks the second
  key-down as auto-repeat.
- **A modifier a surface doesn't know** ("Hyper+A") is now sent as a key named Hyper,
  which `SDL_GetKeyFromName()` doesn't know, rather than refused: a chord's parts are
  modifiers or keys, and several keys are allowed. On a Qt window it is still an error,
  as `QKeySequence` doesn't parse it.
- **On a Qt window,** a press of one chord, with no key held, still goes through
  `QKeySequence` and its shortcut checks; a chord of several keys, a hold or a release
  sends key events only, and `dryRun` refuses them. `release` with no keys and no window
  lets go in every window, which is what `sonde run` calls for a hold that named none.
- **The tool list's budget:** the two arguments took 93 bytes over it, won back by
  shortening `input_keys`', `input_drag`'s and `state_wait`'s descriptions.

## References

- `src/gui/keyboardtools.cpp` (Qt's `input_keys`), `src/core/surfacetools.cpp`
  (`planChord`, `planKeys`, `Delivery::held`, `letGo`)
- `src/gui/inputtools_p.h`, the mouse tools (modifiers)
- `tests/gui/` and `tests/embedded/test_embedded.cpp`
- [tools.md](../guide/tools.md), [without-qt.md](../guide/without-qt.md)
