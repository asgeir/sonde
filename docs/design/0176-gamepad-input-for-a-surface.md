# 0176: Gamepad input for a surface

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Give a surface a gamepad (0176)" (2026-12-30) |
| **Created** | 2026-12-30 |
| **Updated** | 2026-12-30 |
| **Updates** | [0158](0158-input-for-an-application-without-qt-gui.md) (input for a surface) |
| **Related** | [0163](0163-keys-held-down.md) (keys held down), [0169](0169-a-surface-for-screenshots-only.md) (a surface without input), [0168](0168-a-surface-input-that-threw-fails-its-call.md) (a surface input that threw) |

## Summary

A surface (0158) takes the mouse, keys and text, so an agent can play a game with a
keyboard, but not with a gamepad: `Sonde::InputEvent` has no kind for a gamepad's
buttons or sticks, or for one plugged in or out. This design adds them, for a surface that
says it takes gamepads, and an `input_gamepad` tool that presses buttons and moves sticks
and triggers, one event a pump, holding them across calls as `input_keys` holds keys. The
guide's SDL example turns them into a virtual gamepad of SDL's own, so the game sees real
gamepad events and state.

## Motivation

Mote's rough edges (2026-12-29), checking the roguelike's actions (Mote's design
[0045](https://github.com/asgeir/mote/blob/main/docs/design/0045-input-as-actions.md)):
its walk, jump and the rest bind gamepad buttons, sticks and triggers as well as keys.
`input_keys` and `input_click` reach the keyboard and mouse bindings, but nothing drives
`pad:south`, `pad:left_x`, or a gamepad being plugged in or out. Mote works around it with
methods of its own, `input.press` and `input.push`, which hold an action rather than a
control: they show what the game does with an action, but not that SDL's gamepad events
reach the actions, which is what a binding bug would break.

0158 left gamepads open "until an application asks"; Mote now asks.

### Goals

- An agent can connect a gamepad to a surface, press its buttons, move its sticks and
  triggers, hold them while it looks, and disconnect it.
- An SDL game sees what it would see from a real gamepad: `SDL_EVENT_GAMEPAD_ADDED`,
  button and axis events, and `SDL_GetGamepadButton()` and `SDL_GetGamepadAxis()` state.
- Nothing changes for an application that doesn't ask for gamepads.

### Non-goals

- Gamepads for a Qt window. Qt 6 has no gamepad module (Qt Gamepad was not ported from
  Qt 5), so there is no Qt entry point to send them through.
- Rumble, LEDs, gyroscopes, touchpads' surfaces and other sensors: output or rarer input,
  until an application asks.
- Joysticks without a gamepad mapping (flight sticks, wheels).

## Prior art

### The MCP specification

- The [current specification](https://modelcontextprotocol.io/specification/2025-11-25),
  its [changelog](https://modelcontextprotocol.io/specification/2025-11-25/changelog), the
  [draft changelog](https://modelcontextprotocol.io/specification/draft/changelog) and the
  [official extensions](https://modelcontextprotocol.io/extensions/overview) (checked
  2026-12-30) have nothing for synthesising device input, as 0158 found for the mouse and
  keys. MCP Apps is user interface a client renders, the other direction. *Not
  applicable*: the tool stays Sonde's own, beside its other input tools.

### Elsewhere

- **SDL3's virtual joysticks:**
  [`SDL_AttachVirtualJoystick`](https://wiki.libsdl.org/SDL3/SDL_AttachVirtualJoystick)
  makes a joystick that "looks like any other joystick that SDL can access", from any
  thread; [`SDL_SetJoystickVirtualAxis`](https://wiki.libsdl.org/SDL3/SDL_SetJoystickVirtualAxis)
  and `SDL_SetJoystickVirtualButton` set its controls, applied at the next
  `SDL_UpdateJoysticks()`, which `SDL_PollEvent()` calls. One of type
  `SDL_JOYSTICK_TYPE_GAMEPAD` gets a gamepad mapping from SDL itself
  (`src/joystick/virtual/SDL_virtualjoystick.c` in SDL 3.4, read for this design), so
  it is opened and reported as a gamepad. Unlike `SDL_PushEvent()`, which "doesn't modify
  the state of the device" (0158), this changes SDL's state too. *Used* in the guide's
  example (D7).
- **SDL3's gamepad names:** `SDL_GamepadButton` is positional (`SOUTH`, `EAST`, `WEST`,
  `NORTH`, then `BACK`, `GUIDE`, `START`, the sticks, shoulders and d-pad), and its strings,
  which `SDL_GetGamepadButtonFromString()` takes, are Xbox labels: `"a"` is south, `"b"`
  east. Axes are `leftx`, `lefty`, `rightx`, `righty`, `lefttrigger`, `righttrigger`.
  *Used* for D4.
- **Unity's [Input System tests](https://docs.unity3d.com/Packages/com.unity.inputsystem@1.11/manual/Testing.html):**
  a test adds a device with `InputSystem.AddDevice<Gamepad>()`, then
  `Press(gamepad.buttonSouth)`, `Release(...)` and `Set(gamepad.leftStick, new
  Vector2(...))`. *Used:* a gamepad that the test adds, positional button names, and a
  stick set to a value rather than pressed.
- **The W3C [Gamepad API](https://w3c.github.io/gamepad/):** axes from -1 to 1, buttons
  from 0 to 1, and a "standard" mapping by position; it defines no automation or WebDriver
  extension. *Used* for the ranges.
- **[AltTester](https://alttester.com/docs/sdk/latest/pages/commands.html):** its
  `KeyDown` and `PressKey` take a `power`, "used for joysticks to indicate how hard the
  button was pressed", and nothing for a stick's axes was found in what was read. *Not
  suitable:* a gamepad isn't a keyboard with strength.

## Decisions

### D1. Which tool

- **A (recommended): a new tool, `input_gamepad`, for surfaces only.** `{window, gamepad,
  buttons, axes, frames, hold, release, connect}`: `buttons` a chord such as `"south"` or
  `"south+east"`, `axes` an object such as `{"left_x": 0.8}`. An agent reads a tool named
  for the device it means; the arguments fit a stick's value without a syntax of their own.
  It is listed only where a surface takes gamepads (D2), so a Qt application's tool list,
  and its token budget, are unchanged.
- B: `input_keys` with gamepad names, `"keys": "pad:south+pad:left_x=0.8"`. No new tool, and
  `hold`, `release` and `frames` come with it, but a value inside a key name is a syntax of
  its own, and a Qt window would have to refuse half of what its `input_keys` describes.
- C: no tool: a convention for port-object methods, as Mote does now. Nothing to build, but
  nothing reaches SDL's gamepad events, which is what Mote needs to check.

*Decided (2026-12-30):* A, as recommended.

### D2. Which surfaces take gamepads

- **A (recommended): a surface says so: `Surface::gamepads`, how many it takes, 0 by
  default.** Sonde sends gamepad events only to such a surface, and adds `input_gamepad` at
  the first one. An application written before this design never gets a kind of event its
  input function doesn't know, so its `switch` over `InputEvent::Kind` stays correct and
  1.x stays compatible in behaviour as well as source. `window_list` says which surfaces
  take gamepads.
- B: every surface with input gets them, and one that doesn't know them returns false, so
  the reply says "not taken". No new member, but every existing input function meets kinds
  it never handled, and the tool is listed for applications with no gamepad at all.

*Decided (2026-12-30):* A, as recommended.

### D3. What reaches the application

- **A (recommended): five new kinds of `InputEvent`, one a control:** `GamepadAdded` and
  `GamepadRemoved`, `GamepadDown` and `GamepadUp` for a button, and `GamepadAxis` for a
  stick's or trigger's new value. Three new members: `gamepad`, which one (0 to
  `gamepads` − 1); `control`, the button's or axis's name (D4); and `value`, -1 to 1 for a
  stick (right and down positive, as SDL's), 0 to 1 for a trigger. Each maps to one SDL
  call: attach, detach, set a button, set an axis.
- B: one kind, `GamepadState`, the whole pad each pump: every button and axis. Simpler to
  hand to a virtual joystick, but the reply can't say which control changed, and a game
  that reads events, not state, would need the application to work out the changes.

*Decided (2026-12-30):* A, as recommended.

### D4. How the controls are named

- **A (recommended): by position, as SDL's enum names them, in Mote's style:** `south`,
  `east`, `west`, `north`, `back`, `guide`, `start`, `left_stick`, `right_stick`,
  `left_shoulder`, `right_shoulder`, `dpad_up`, `dpad_down`, `dpad_left`, `dpad_right`,
  `misc1`, the paddles and `touchpad`; axes `left_x`, `left_y`, `right_x`, `right_y`,
  `left_trigger`, `right_trigger`. The tool also takes SDL's strings (`a`, `leftx`), and
  the event carries SDL's string, which `SDL_GetGamepadButtonFromString()` and
  `SDL_GetGamepadAxisFromString()` take, as a key's name is what `SDL_GetKeyFromName()`
  takes. Position is what a binding means: `a` is south on an Xbox pad and east on a
  Nintendo one.
- B: SDL's strings only. One set of names, but `"a"` for the bottom button misleads on half
  the pads, and Mote's bindings say `south`.
- C: the W3C standard mapping's numbers. Toolkit-neutral, but a number says nothing to an
  agent reading a game's bindings.

*Decided (2026-12-30):* A, as recommended.

### D5. Holding, and a stick's value over time

- **A (recommended): as 0163's keys.** Without `hold`, the call presses the buttons and sets
  the axes, keeps them for `frames` pumps (default 1), then lets go: buttons up, axes back
  to 0, one event a pump. With `hold`, they stay until `release` (all, or the controls
  named), until the pad is disconnected, or until the surface goes. Every input tool's
  reply says what is held ("Gamepad 0 holds: south, left_x 0.80"), and `window_list` lists
  it. So walking right is `{"axes": {"left_x": 1}, "hold": true}`, a look, then
  `{"release": true}`.
- B: an axis keeps its value until it is set again, and only buttons are momentary. Closer
  to Unity's `Set()`, but a stick left over by a forgotten call walks the character into a
  wall, and buttons and axes would behave differently in one call.

*Decided (2026-12-30):* A, as recommended.

### D6. Connecting and disconnecting

- **A (recommended): the first input to a gamepad connects it, a pump before its first
  control; `connect: false` disconnects it, and `connect: true` alone connects it.** It
  stays connected across calls, as a real pad stays plugged in, until it is disconnected or
  the surface goes; disconnecting lets go of what it held, in that order. A repro script's
  run disconnects what it connected when it ends, as it lets go of held keys. The reply says
  when a call connected one.
- B: an explicit `connect: true` before any input; input to a pad not connected is an
  error. Nothing is plugged in by surprise, but one more call for every first use.
- C: the surface's gamepads are connected from its first pump. No calls at all, but a game
  that changes its prompts or its menus when a pad is present would behave differently just
  because Sonde is embedded.

*Decided (2026-12-30):* A, as recommended.

### D7. How the guide's SDL example delivers them

- **A (recommended): a virtual gamepad of SDL's own.** `GamepadAdded` attaches one with
  `SDL_AttachVirtualJoystick()`, type `SDL_JOYSTICK_TYPE_GAMEPAD`, and opens it; the
  control events call `SDL_SetJoystickVirtualButton()` and `SDL_SetJoystickVirtualAxis()`,
  scaled to SDL's range (a trigger at rest is `SDL_JOYSTICK_AXIS_MIN` on the joystick);
  `GamepadRemoved` detaches it. SDL then sends the gamepad events at its next
  `SDL_PollEvent()`, and its state is right: the game can't tell it from a real pad, and
  Mote's binding layer is checked as a player would reach it.
- B: `SDL_PushEvent()` of `SDL_EVENT_GAMEPAD_BUTTON_DOWN` and the rest, as the example does
  for keys. Shorter, but the events name a joystick id that `SDL_GetGamepadFromID()`
  doesn't know, and SDL's state never changes.

*Decided (2026-12-30):* A, as recommended.

## Design

Assuming the recommendations.

```cpp
Sonde::Surface surface;
surface.name = "main";
surface.gamepads = 1;                       // new: takes one gamepad
surface.input = [&](const Sonde::InputEvent &e) {
    switch (e.kind) {
    // ... the mouse and keys, as now ...
    case Sonde::InputEvent::Kind::GamepadAdded:   return attachVirtualPad(e.gamepad);
    case Sonde::InputEvent::Kind::GamepadRemoved: return detachVirtualPad(e.gamepad);
    case Sonde::InputEvent::Kind::GamepadDown:
    case Sonde::InputEvent::Kind::GamepadUp:
        return SDL_SetJoystickVirtualButton(pad(e.gamepad),
                                            SDL_GetGamepadButtonFromString(e.control.c_str()),
                                            e.kind == Sonde::InputEvent::Kind::GamepadDown);
    case Sonde::InputEvent::Kind::GamepadAxis:
        return SDL_SetJoystickVirtualAxis(pad(e.gamepad),
                                          SDL_GetGamepadAxisFromString(e.control.c_str()),
                                          toSdlAxis(e.control, e.value));
    }
    return false;
};
```

**`Sonde::InputEvent`** gains the kinds `GamepadAdded`, `GamepadRemoved`, `GamepadDown`,
`GamepadUp` and `GamepadAxis`, and the members `int gamepad`, `std::string control` and
`double value`. **`Sonde::Surface`** gains `int gamepads = 0`.

**`input_gamepad`**, added at the first surface with `gamepads` above 0:

| Argument | Meaning |
|---|---|
| `window` | The surface; may be left out if one takes gamepads. |
| `gamepad` | Which, from 0; default 0. |
| `buttons` | A chord: `"south"`, `"left_shoulder+south"`. |
| `axes` | Values by axis: `{"left_x": 0.8, "right_trigger": 1}`. |
| `frames` | Pumps they stay down or set; default 1. |
| `hold` | Keep them until a release. |
| `release` | Let go of the controls named, or of all without any. |
| `connect` | `true` plugs it in; `false` unplugs it, letting go first. |

- One event a pump, as for keys: a chord's buttons go down in order, then the axes are set,
  then, after `frames`, everything comes back in reverse order.
- A value outside its range (-1 to 1, a trigger 0 to 1), an unknown control, or a
  `gamepad` at or above the surface's `gamepads` is an error that says what is allowed.
- The reply says what the application took, on which frame (0158 D6), what it changed and
  logged, and what is still held, as the keyboard's does.
- `window_list` shows, for each surface that takes gamepads, which are connected and what
  they hold.

### Tests

- The embedded tests' recording surface with `gamepads = 2`: each call's events in order,
  one a pump; connecting at the first input; holding, releasing and disconnecting; a
  surface without `gamepads` gets no gamepad event and no tool; errors for a bad control,
  value or index.
- An SDL check outside the unit tests, as the guide's keyboard example was checked: Mote's
  roguelike, with the guide's code, walking by `left_x` and jumping by `south` through its
  actions.

## Alternatives considered

D1 B and C, D2 B, D3 B, D4 B and C, D5 B, D6 B and C, D7 B, above.

## Implementation notes

All in "Give a surface a gamepad (0176)" (2026-12-30).

- **The member is `gamepadControl`,** not `control`: `InputEvent` already has `control`,
  whether Ctrl is held.
- **The tool's errors** where the design left them open: `connect: true` for a gamepad
  already connected, and `release` when it holds nothing, fail and say so, rather than
  deliver nothing; `connect: false` takes no buttons, axes, `hold` or `release`.
- **A delivery given up** lets go of the buttons and axes it held, as for keys, but leaves
  its gamepad connected. The 1.31.0 review found that it could forget the gamepad was
  connected when the thread pumped again just as the delivery was given up, so that the
  next call plugged it in a second time; fixed in "Fix what the 1.31.0 review found"
  (2026-12-30).
- **A repro script** unplugs only the gamepads whose replies said they were plugged in by
  it, and forgets one it unplugged itself.
- **Checked in an SDL 3.4 program** with the guide's code: `SDL_EVENT_GAMEPAD_ADDED`, button
  and axis events and `SDL_GetGamepadButton()`/`SDL_GetGamepadAxis()` all followed the tool,
  a trigger at 1 read 32767, and its rest 0. A virtual gamepad's buttons and axes map one to
  one onto SDL's gamepad enums when `nbuttons` and `naxes` are the enums' counts. The check
  also showed that an input's "Changed in … port objects" is read before a game that polls
  after `pump()` has seen the last event ([rough edges](../rough-edges.md)).

## Open questions

- Several surfaces that take gamepads: each has its own pads, numbered from 0. A game with
  two windows and one pad is not served; none has asked.
- Whether `input_gamepad` needs `dryRun` or `space`: neither applies to a gamepad, so it
  has neither.

## References

- `src/core/sonde/threadport.h` (`InputEvent`, `Surface`), `src/core/surfacetools.cpp`
  (the surface tools, `planKeys`, held keys)
- `tests/embedded/test_embedded.cpp`
- [without-qt.md](../guide/without-qt.md) (the SDL example), [tools.md](../guide/tools.md)
- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md)
