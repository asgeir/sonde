# 0169: A surface for screenshots only

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Let a surface be for screenshots only (0169)" (2026-12-28) |
| **Created** | 2026-12-28 |
| **Updated** | 2026-12-28 |
| **Updates** | [0158](0158-input-for-an-application-without-qt-gui.md) (the `Surface` struct, `window_list`) |
| **Related** | [0168](0168-a-surface-input-that-threw-fails-its-call.md) (a surface input that threw) |

## Summary

A `Sonde::Surface` may leave its `input` function empty, for an image an agent should see
but not click on, such as a renderer's buffer. The input tools refuse such a surface with
Sonde's own message, before they deliver anything. `window_list` says it takes no input.
With no `window` named, the input tools pick the only surface that takes input. Nothing in
the API changes: an empty `std::function` gets a meaning.

## Motivation

Mote shows its renderer's cell image as a surface, `render.cells` (Mote's design 0019), so
that `window_screenshot` can take it. Nothing should click on it, but the header calls
`input` required, so Mote gives one that throws "render.cells is for screenshots only"
([rough edges](../rough-edges.md), 2026-12-28, from Mote's list). Since 0168, a click on it
fails with that reason, which is right, but each such application writes the refusal
itself, and `window_list` offers the surface to the input tools like any other:

```
'render.cells' (thread game-loop): 321 × 193 logical pixels, device pixel ratio 1
```

A surface whose `input` is empty is taken today. The input tools then claim it, plan their
events and give the first to `PortState::deliver()`, which finds no function and answers as
for a surface that is gone: the call fails with "The surface was removed", which is wrong.

### Goals

- A surface without input is written by leaving `input` out.
- An input tool aimed at one fails at once, saying so, and names the surfaces that do take
  input.
- `window_list` says which surfaces take input.

### Non-goals

- A surface without a size. `window_list` and the aims count in it, and a screenshot is
  scaled to it.
- Refusing a surface with neither input nor frames. It is useless but harmless; it lists
  as taking no input and giving no screenshot, which already fails with its own message.

## Prior art

### The MCP specification

- **Tools**, revision 2025-11-25
  ([tools](https://modelcontextprotocol.io/specification/2025-11-25/server/tools)): *not
  suitable.* A tool's annotations describe the tool as a whole, not the targets an argument
  names, and nothing there lets a server say that one value of `window` takes no input.
  Refusing it is a tool execution error, `isError: true` with its reason, as 0168 uses.

### Other prior art

- **Sonde's own `frame`** (0158): *used.* It is optional: a surface without one makes
  `window_screenshot` fail with "The surface gives no frames: it has no frame function".
  An empty `input` becomes optional the same way, with a refusal of its own.
- **Qt's `Qt::WindowTransparentForInput`**: *not suitable* as a model for the API. It is a
  window flag that makes input pass through to what is below; a surface has nothing below
  it, so refusing is the only honest answer.

## Decisions

### D1. How a surface says it takes no input

- **A (recommended): `input` left empty.** The struct is unchanged, and so is code that
  sets `input`. A `std::function` that is empty already means "none" for `frame`,
  `places` and `now`; `input` joins them, and the header says so. Today an empty `input`
  fails late with the wrong message, so no working code relies on it.
- B: a flag, `bool takesInput = true`. Explicit, but it can disagree with `input`: a flag
  that is true with no function, or false with one.
- C: a separate `addScreenshotSurface()`. A second way to add a surface, for one missing
  function.

*Decided (2026-12-28):* A, as recommended.

### D2. What an input tool does with one

- **A (recommended): fails before claiming the surface or delivering anything:** "Surface
  'render.cells' takes no input: it is for window_screenshot only. The surfaces that take
  input are 'window', 'world'." The check is on the server's thread: whether `input` is
  empty is fixed when the surface is added, so it reads under the port's lock, without a
  pump.
- B: plan and deliver as now, and fail at the first event. That needs a pump to say what a
  lock can say at once, and the message would come from the delivery's machinery, as
  "removed" does now.

*Decided (2026-12-28):* A, as recommended.

### D3. Which surface, when the call names none

- **A (recommended): the only surface that takes input.** A game with one window and a
  surface for screenshots is still "one window" to drive, as it is to a user. If none takes
  input, the error says so; if several do, it names them, as now.
- B: as now, the only surface of all. An application that adds a screenshot surface makes
  every input call name its window.

*Decided (2026-12-28):* A, as recommended.

### D4. What `window_list` says

- **A (recommended): after the size, "takes no input: for window_screenshot only".** For
  example: `'render.cells' (thread game-loop): 321 × 193 logical pixels, device pixel
  ratio 1; takes no input: for window_screenshot only`. A surface without frames says
  nothing new: `window_screenshot` explains that when asked.
- B: list such surfaces apart, under a heading of their own. Clearer when there are many,
  but the list is short, and one heading keeps the threads' order.

*Decided (2026-12-28):* A, as recommended.

## Design

As decided.

```cpp
Sonde::Surface cells;
cells.name = "render.cells";
cells.size = [&] { return Sonde::SurfaceSize{ grid.width, grid.height, 1 }; };
cells.frame = [&](Sonde::SurfaceFrame &f) { return renderer.copyCells(f); };
// No input: window_screenshot only.
port.addSurface(std::move(cells));
```

- `sonde/threadport.h`: `input` is "Optional", with what an empty one means.
- `PortState` gets `surfaceTakesInput(name)`, read under its lock.
- `findSurface()` takes whether the tool needs input. The input tools ask for a surface
  that takes input: one without fails with D2's message, and with no `window` named the
  choice is among those that take input (D3). `window_screenshot` asks for any surface,
  as now.
- `surfaceText()` adds D4's clause.
- `docs/guide/without-qt.md` ("Input for a window you draw") shows a screenshot-only
  surface; the changelog's "Added" says it.

### Compatibility

No type, function or tool changes. An empty `input` failed every input with "The surface
was removed"; it now fails with its own message, or isn't chosen. A call that names no
window, in an application with one surface that takes input and others that don't, now
succeeds where it failed with "Name a window".

## Implementation notes

- "Let a surface be for screenshots only (0169)" (2026-12-28): as designed.
  `PortState::surfaceInputs()` gives each surface's name with whether it has an input
  function, in one lock per port, rather than a call per surface. With no surface that
  takes input and no `window` named, the error is "No surface takes input; the surfaces are
  for window_screenshot only: 'cells'". A surface replaced by one without input between the
  lookup and the first event still fails with "The surface was removed", as one removed
  then does.

## References

- [0158](0158-input-for-an-application-without-qt-gui.md), the surfaces.
- `src/core/surfacetools.cpp`: `findSurface()`, `inputHandler()`, `surfaceText()`;
  `src/core/threadport.cpp`: `PortState::deliver()`.
- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md),
  2026-12-28.
