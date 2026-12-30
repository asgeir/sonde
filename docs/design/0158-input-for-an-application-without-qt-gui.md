# 0158: Input for an application without Qt GUI

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Implemented in** | "Give a surface the mouse tools (0158)", "Give a surface the keyboard tools (0158)", "Aim at a surface's spaces and places (0158)", "Give a surface's frames and clock (0158)" and "Say what a surface's input changed and logged (0158)" (2026-12-27) |
| **Updated by** | [0163](0163-keys-held-down.md) (keys held down), [0168](0168-a-surface-input-that-threw-fails-its-call.md) (an input that threw fails), [0169](0169-a-surface-for-screenshots-only.md) (a surface for screenshots only), [0176](0176-gamepad-input-for-a-surface.md) (gamepads) |
| **Related** | [0068](0068-sonde-in-code-that-isnt-qt.md) (Sonde::Embedded), [0062](0062-threads-without-an-event-loop.md) (thread ports), [0004](0004-gui-integrations-and-input.md) (how input reaches a Qt application), [0099](0099-what-input-did.md) and [0130](0130-what-an-input-changed.md) (what an input's reply says), [0071](0071-windows-for-a-process-without-any.md) (`sonde view`), [0156](0156-app-info-without-a-gui.md) (`app_info` without a GUI) |

## Summary

Sonde's input tools (`input_click`, `input_move`, `input_drag`, `input_scroll`,
`input_keys`, `input_text`) and its window tools (`window_list`, `window_screenshot`) work
only through Qt GUI: they find windows and objects in Qt, and send events through Qt's
own entry points. An application that draws its own windows, such as a game engine with
SDL, has Sonde::Embedded or Sonde::Core and none of those tools. Its agent can read its
state through thread ports, but can't click in it or see it.

This design lets such an application hand Sonde its windows: their size, a way to take
input events, and, if it can, a way to read a frame and to name places in it. Sonde then
offers the same input and window tools, with the same names and arguments where they make
sense, and delivers each event on the application's own thread, through the thread port it
already pumps.

## Motivation

A session embedding Sonde in Mote, a game engine in plain C++ with SDL3, on 2026-12-27:
the engine has no Qt GUI, but an agent working on it would gain from clicking and typing
into the running game, as it does in a Qt application, instead of only reading port
objects. The maintainer asked for "some sort of hooks so that they can use standard Sonde
tools but integrate it with their input handling".

What the application can do today, and why it isn't enough:

- **A port object with methods** (`object_invoke` on, say, `click(x, y)`) works now, with
  no change to Sonde. But each application invents its own names; the agent can't find
  them from the tools it knows; there is no screenshot to aim with; and the reply says
  only what the method returned.
- **Synthesising events outside Sonde** (xdotool, `cliclick`) reaches the real window
  through the operating system: it needs the window in front, moves the user's own pointer,
  and the agent waits with `sleep` instead of knowing when the game took the event
  ([rough edges](../rough-edges.md), 2026-12-19).

The answers of the Mote session, on which inputs it needs and how it aims, are in
[Mote's needs](#motes-needs).

## Prior art

### The MCP specification

- The [current specification](https://modelcontextprotocol.io/specification/2025-11-25)
  and the SEPs surveyed in `docs/research/mcp-seps-2026-12.md` have nothing for
  synthesising input or for a server's windows. *Not applicable*: the tools stay
  Sonde's own.
- [MCP Apps, SEP-1865](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/1865):
  user interface that a client renders, the other direction. *Not suitable.*

### Elsewhere

- **SDL3's [`SDL_PushEvent`](https://wiki.libsdl.org/SDL3/SDL_PushEvent)**: "safe to
  call this function from any thread"; pushed events pass through the event filter; and
  "pushing device input events onto the queue doesn't modify the state of the device
  within SDL". So a game that reads `SDL_GetMouseState()` or `SDL_GetKeyboardState()`
  won't see a pushed event in that state. A mouse button event has `windowID`, `button`,
  `down`, `clicks` and `x`, `y` as floats relative to the window
  ([`SDL_MouseButtonEvent`](https://wiki.libsdl.org/SDL3/SDL_MouseButtonEvent)).
  *Used* as the model of what an event carries, and as the likely way into an SDL game;
  the state caveat goes in the guide.
- **[AltTester](https://alttester.com/docs/sdk/latest/pages/overview.html)**, UI test
  automation for Unity and Unreal games: a test finds objects in the game and reads "their
  (public) properties: coordinates, text, values", and can "simulate any kind of device
  input"; its commands include `FindObjectAtCoordinates`, `Click`, `Tap`, `PressKey` and
  `GetScreenPosition`. *Used* for the idea that the game names its places and reports
  where they are on screen (D4).
- **Unity's [Input System tests](https://docs.unity3d.com/Packages/com.unity.inputsystem@1.11/manual/Testing.html)**:
  `Press`, `Release` and `Set` queue state events, which the game sees at the next
  `InputSystem.Update()`. *Used* for D3: an event lands at a frame boundary, not in the
  middle of one.
- **Anthropic's [computer-use tool](https://platform.claude.com/docs/en/agents-and-tools/tool-use/computer-use-tool)**:
  clicks, drags, moves, scrolls, keys and text, with "coordinates in screenshot pixels".
  *Used* as a check that the input tools' set covers what an agent expects, aimed from a
  screenshot.

## Decisions

### D1. Which tools an application without Qt GUI gets

- **A (recommended): the same tools, by the same names, when the application registers a
  surface.** `window_list`, `window_screenshot` (if the surface can give a frame), and the
  six input tools, with the arguments that make sense without Qt: `window`, `x`, `y`,
  `button`, `modifiers`, the drag's end, the scroll's deltas, `keys`, `text`; `object`
  only as a place the application names (D4). Sonde::Core registers them; with Sonde::Gui
  in the process, Gui's own tools stay as they are. An agent uses what it already knows,
  and the skill and guides need a paragraph, not a chapter. Adding tools to a Core server
  is allowed in 1.x, and the tool list grows only where a surface is registered.
- B: new tools, say `surface_click` and `surface_keys`. Nothing in the existing tools
  changes, but an agent learns a second set that does the same.
- C: no new tools: a convention for port-object methods (`click(x, y)`), documented in the
  guide. Nothing to build, but no screenshot, no standard reply, and nothing the agent
  finds by itself.

*Decided (2026-12-27):* A, as recommended.

### D2. What the application registers

- **A (recommended): a surface on a thread port: `Sonde::Surface`, in
  `<sonde/threadport.h>`, with no Qt types.** It has a name, a size function (logical
  pixels and the device pixel ratio), an input function that takes one `Sonde::InputEvent`
  and says whether the application took it, and optionally a frame function (D5) and a
  places function (D4). Sonde calls each on the port's thread, in `pump()`, as it does
  port objects' functions, so the application handles input where its own input handling
  runs, with no locks. An SDL game turns the event into `SDL_PushEvent`, or calls its own
  input layer.
- B: a surface without a port, called on Sonde's thread. The application must then make its
  input handling thread-safe, which a game loop rarely is.
- C: Sonde pushes SDL events itself. One toolkit only, and Sonde would link SDL.

*Decided (2026-12-27):* A, as recommended.

### D3. When each event reaches the application

A click is a press and a release; a drag is a press, moves and a release.

- **A (recommended): one event per `pump()`, so a game that pumps once a frame sees a
  click's press and release in different frames**, as from a real mouse. A tool's reply
  waits until the last event has been handled. A drag's moves are spread over frames the
  same way. A hold counts in pumps: `input_click` and `input_drag` take `frames`, how many
  pumps the button stays down (Mote paints with a held button). A game that pumps more
  often than once a frame can say so in the surface (events per pump), at the cost of
  seeing several events in one frame.
- B: the whole sequence in one `pump()`. Fast, but a game that reads input state once a
  frame misses a press released in the same frame.
- C: a duration per event, in milliseconds, as a real user would take. Closer to a person,
  but frames are the game's unit, and time would make the tools slower for no gain.

*Decided (2026-12-27):* A, as recommended.

### D4. How an agent aims

- **A (recommended): coordinates in the surface's logical pixels, as in a screenshot of
  it; in a space the application names, such as `"world"`; and, when it gives a places
  function, named places as `object`.** A space is a name and a function from a point in
  it to the surface's pixels: Mote's world cells, through its offset and scale, so that
  `input_click {"x": 120, "y": 40, "space": "world"}` clicks cell (120, 40) wherever the
  view has scrolled. A place is a name and a rectangle (a button in the game's own UI, an
  entity on screen); `input_click {"object": "start-button"}` clicks its middle, and
  `object_at` says which place is at a point, as AltTester's games do. `space` is a new
  argument, so Qt's input tools refuse it.
- B: pixels and places only. Simple, but the agent converts world cells to pixels by hand
  from a port object's offset and scale, and gets it wrong when the view moves.
- C: pixels only. Every click needs a screenshot first, and a moved button breaks a
  recorded script.

*Decided (2026-12-27):* A, as recommended.

### D5. Seeing it: `window_screenshot`

- **A (recommended): an optional frame function that fills a buffer of 8-bit RGBA pixels,
  called on the port's thread.** The application reads back its last frame (Mote:
  `glReadPixels` of the back buffer before it swaps) and Sonde encodes it as
  `window_screenshot` does. A second surface without input can show another picture, such
  as Mote's world at a pixel a cell. Without a frame function, `window_screenshot` says the
  application gives no frames, and the agent aims by spaces and places.
- B: Sonde captures the window through the operating system (ScreenCaptureKit, X11, Windows
  Graphics Capture). No work for the application, but a permission prompt on macOS, a
  different path on each system, and nothing for a window off screen.
- C: no screenshots.

*Decided (2026-12-27):* A, as recommended.

### D6. What an input's reply says

- **A (recommended): which surface took each event, on which frame, whether the
  application said it took it, and what changed and what was logged meanwhile, as 0130 and
  0131 do, from the port's objects and `Sonde::log()`.** The frame is the application's own
  count, from an optional function of the surface (Mote: its frame and tick), so the agent
  can read state as of that tick, or step a paused game from it. The reply says plainly
  that Sonde can't see where in the application the event went: there is no Qt object tree
  to walk. An application that returns which place or entity took the event from its input
  function gets that named in the reply.
- B: only that the event was handed over. Honest but thin: 0099 found agents misread
  thin replies.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

```cpp
#include <sonde/threadport.h>

Sonde::ThreadPort port("game-loop");          // pumped once a frame, as now
Sonde::Surface surface;
surface.name = "main";
surface.size = [&] { return Sonde::SurfaceSize{ 1280, 720, 2.0 }; };
surface.input = [&](const Sonde::InputEvent &e) {
    return pushAsSdlEvent(window, e);          // or the game's own input layer
};
surface.frame = [&](Sonde::Frame &f) { return readBackLastFrame(f); };   // optional
surface.spaces = { { "world", [&](double x, double y) { return cellToPoint(x, y); } } };
surface.places = [&] { return uiButtonsAndEntitiesOnScreen(); };         // optional
surface.now = [&] { return Sonde::Values{ { "frame", frame }, { "tick", tick } }; };
port.addSurface(std::move(surface));
```

- `Sonde::InputEvent`: a kind (move, press, release, wheel, key down, key up, text), the
  position in logical pixels, the button, the wheel's deltas, the key (a name, as
  `input_keys` writes it, and a Unicode value), the text, and the modifiers.
- Sonde::Core registers the window and input tools when the first surface is registered
  and none are there (no Sonde::Gui), and removes them with the last surface.
- Each tool turns its call into events, as Gui's tools do for Qt, and queues them on the
  surface's port one per `pump()`. The reply waits for the last one, with the tool's usual
  time limit; a port that isn't pumped makes it fail, saying so.
- `sonde view` ([0071](0071-windows-for-a-process-without-any.md)) is unaffected.

### Tests

- A Sonde::Embedded test with a surface that records events: each tool's events, in order,
  one per pump; places as `object`; a frame as a screenshot.
- The `plain-server` example gains no surface (it has no window). A small example with an
  SDL window would show it, but would add SDL to the build; the test may be enough.

## Mote's needs

Asked of the Mote session on 2026-12-27, and answered from Mote's code:

- **Inputs:** first the mouse: moves, press and release, and drags, as its sandbox paints
  with a held button. Then keys (SDL's key names, such as "Space"). Then the wheel and
  text, which only its Dear ImGui panels use. No gamepad or touch.
- **The way in:** the game thread calls `SDL_PollEvent` once a frame. Each event goes to
  ImGui first, then to the game, which turns window points into world cells. So
  `SDL_PushEvent` on the game thread is "the only way in that reaches both ImGui and the
  game unchanged". Mote already pumps its port at the start of each frame, just before it
  polls events.
- **Aiming:** one window, events in logical points. Agents want world cells: "click at cell
  (120, 40)". The world is drawn at an integer scale with an offset, which Mote can
  report. Screenshot coordinates suit the ImGui widgets. Named things come later.
- **Seeing:** OpenGL 3.3; Mote can `glReadPixels` the back buffer before it swaps. It also
  has the world's colours on the CPU each frame: a cheaper picture of the world alone, a
  pixel a cell.
- **Timing:** a fixed 60 Hz step with an accumulator, which Sonde can pause and step. Input
  is per frame; a held button across frames matters ("press, N frames, release"); and an
  input landing on a known frame or tick matters more than wall-clock time.
- **Afterwards:** the effect shows in port objects (`sim_stats`, `world_debug`) and marks.
  "The useful report is the frame and tick the input was delivered on."
- Hooks at the SDL level, not Mote's own lossy event type.

## Alternatives considered

D1 B and C, D2 B and C, D3 B and C, D4 B and C, D5 B and C, D6 B, above.

## Implementation notes

- **The mouse tools and `window_list` came first,** in "Give a surface the mouse tools
  (0158)" (2026-12-27): `Sonde::Surface` with a name, size and input function;
  `input_click`, `input_move`, `input_drag`, `input_scroll` and `window_list` in
  `src/core/surfacetools.cpp`; one event a pump, and `frames` for a held button.
- **`input_keys` and `input_text` came next,** in "Give a surface the keyboard tools
  (0158)" (2026-12-27). A chord presses its modifiers first and releases them last, one
  key event a pump, each event with the chord's modifiers set; `frames` holds each key.
  Keys are named as `SDL_GetKeyFromName()` takes them: Qt's `Esc`, `PgUp`, `PgDown`, `Del`,
  `Ins` and `Enter` become `Escape`, `PageUp`, `PageDown`, `Delete`, `Insert` and `Return`.
  Text goes as one `Text` event a run, with Return and Tab pressed for `\n` and `\t`.
  `object` (a widget to focus) and `dryRun` are refused.
- **Spaces and places came third,** in "Aim at a surface's spaces and places (0158)"
  (2026-12-27): `Sonde::SurfaceSpace`, a name and `toSurface(x, y)`, and
  `Sonde::SurfacePlace`, a name and a rectangle, from an optional `places()`. Both are
  called in the first pump of a call, so they read the view as it is then, and the mouse
  tools' steps are made on a line from the aim to a drag's end and put where those are
  found. `space` applies to `x`, `y` and to a drag's `toX`, `toY`; a place is in pixels,
  and `x`, `y` with `object` count from its top-left corner, as Qt's tools count from an
  object's. A drag's end must be on the surface too.
- **No `object_at`:** `window_list` lists the places, with their rectangles (at most 50),
  read on the surface's thread with its size and spaces; a thread that doesn't pump in time
  has its surfaces listed by name. That was enough to aim; `object_at` can come if an
  application asks.
- **Modifiers are named as SDL names them,** `Left Ctrl`, `Left Shift`, `Left Alt` and
  `Left GUI`, in the same commit: Mote, the first application with a surface, found that
  `SDL_GetKeyFromName("Ctrl")` knows no such key, and that Dear ImGui reads a chord's
  modifiers from the key event's `mod`, which the guide's example now sets
  ([rough edges](../rough-edges.md)).
- **`window_screenshot` and the clock came fourth,** in "Give a surface's frames and clock
  (0158)" (2026-12-27). `Surface::frame` fills a `SurfaceFrame`, RGBA in device pixels with
  `bottomUp` for `glReadPixels()`. Sonde calls it in a pump, which in a game is usually
  before it draws, so it may return false: Sonde asks again in each of the next pumps, up to
  10, and the game reads its back buffer before the next swap and gives it then. Sonde::Core
  has no Qt GUI, so `src/core/pngwriter.cpp` scales the frame to the surface's logical
  pixels with a box filter and writes the PNG itself, through `qCompress()`; it leaves the
  alpha out, which a back buffer often has at 0. `object` and `format: jpeg` are refused.
  `Surface::now` gives the application's clock as `Values`, which a reply gives at the first
  event and the last.
- **What changed and what was logged came last,** in "Say what a surface's input changed
  and logged (0158)" (2026-12-27). 0130's `InputChanges` compares Qt stand-ins, whose values
  a port refreshes only now and then, so it could blame a stale value on the input.
  Instead, the surface's thread reads its port's objects itself, in the first pump before
  the first event and in the last pump after the last, and the reply lists what differs,
  at most ten lines, as "Changed in thread T's port objects:". A port without objects says
  nothing. Objects of other ports, on other threads, aren't compared. What was logged is
  0131's `InputEvents`, unchanged. With this, every decision is built.
- **The tools stay once added.** The design removed them with the last surface; they stay,
  as `model_read` does after the first port object with rows, since a tool list that
  changes as a game opens and closes its window makes clients read it again. With no
  surface they say the application shows none.
- **A click starts with a move to its point.** Dear ImGui takes the pointer's position
  only from motion events, so a press alone lands wherever the pointer was. A drag goes
  straight from its start to its end: there is no `via` or `toObject`, and `object` is
  refused until places (D4).
- **The first event checks the point against the surface's size,** in the same pump, so a
  point outside it delivers nothing.
- **A thread that stops pumping fails the call when a whole time limit passes with no event
  started,** so between one and two limits after it stopped, and drops the rest.
- **The 1.28.0 review** found three things, fixed in "Fix what the 1.28.0 review found"
  (2026-12-27). A delivery given up after the time limit left a pressed key or button down
  in the application: the presses and key downs not yet released are now let up, all in
  the loop's next pump. Two tools called at once on one surface mixed their events, two a
  pump: a surface now takes one tool's events at a time, and a second call fails at once,
  naming the first. And `input_keys` had no limit on a sequence's length: a call now
  delivers at most 100,000 events and pumps.

- **What changed is read a pump after the last event,** in "Read a surface input's changes a
  pump later" (2026-12-30). Read in the same pump, it missed the last event's effect in a
  game that pumps just before it polls, as the guide says to: SDL queues a pushed event for
  the next `SDL_PollEvent()` ([rough edges](../rough-edges.md)). The extra pump counts as a
  step, so a thread that stops before it fails the call as before.
- **A late read is no failure,** in "Fix what the 1.31.0 review found" (2026-12-30). The
  release review found that the extra pump made a thread that stops just after the last
  event fail the call, saying events were dropped, and let go of a key it held, though
  every event had been delivered. Now, when only the read is late, the call is answered
  without it, saying so, and what it holds stays held.

## Open questions

- Gamepads and touch: not covered until an application asks; Mote needs neither.
- Pushed SDL events don't change SDL's device state (`SDL_GetMouseState()`), as SDL's
  documentation says: a game that reads that state instead of events won't see them. The
  guide says so; Mote reads events.
- Several windows: a surface each; whether one port may have several.

## References

- `src/gui/inputtools.cpp`, `src/gui/keyboardtools.cpp`: the input tools for Qt.
- `src/core/sonde/threadport.h`: `ThreadPort`, `PortObject`.
- `src/core/inputchanges_p.h`: what an input changed and logged.
