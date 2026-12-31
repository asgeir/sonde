# 0181: What an object is for

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Let a port object, method and surface say what they are for (0181)" (2026-12-31) |
| **Created** | 2026-12-31 |
| **Updated** | 2026-12-31 |
| **Related** | [0102](0102-what-the-non-qt-api-lacks.md) (port objects and methods), [0158](0158-input-for-an-application-without-qt-gui.md) (surfaces), [0177](0177-a-port-methods-overloads.md) (a port method's overloads), [0027](0027-tool-names-and-token-cost.md) (what replies cost) |

## Summary

An application that shows its own objects to Sonde through a port, and draws its own
window as a surface, can't say what any of them is for: an object has a class and a name,
a method its arguments' names, and a surface its size. Each gains an optional line of
text, `description`, that `object_inspect` shows for an object and its methods, and
`window_list` for a surface, where an agent looks before it writes a probe of its own or
works out what a pixel means.

## Motivation

From Mote's list (2026-12-31), two entries with one cause:

- **Objects and methods.** Mote's port objects (`characters`, `pixel_bodies`,
  `world_debug`, ...) already gave the positions and velocities that its designs' checks
  read with Lua probes, again and again: nothing at the moment of writing the probe said
  so. `PortObject` and `PortMethod` (`sonde/threadport.h`) have names and argument names,
  and nothing else. Mote's design 0059 puts descriptions in a skill meanwhile.
- **Surfaces.** Mote's `world` surface counts in cells: `input_move` at (60, 320) puts the
  pointer on cell (60.5, 320.5). `window_list` shows it as "'world' (thread game-loop):
  640 × 384 logical pixels, device pixel ratio 8", so an agent took the pixels for the
  screen's and worked out a cell's pixel by hand, from two moves.

A Qt application has more to go on: its classes are documented, its properties have
types, and `object_inspect` shows them. An application's own C++ objects shown through a
port have only what the application tells Sonde.

## Prior art

### The MCP specification

- The [current specification's tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools):
  a tool and each argument of its input schema carry a `description`, for the model.
  Resources and prompts carry one too. *Used as the model:* a line of text, written by
  whoever offers the thing, for the reader who picks it. Nothing in the specification
  describes what a tool's reply lists, such as an application's objects. (The revision is
  the one Sonde's servers announce; its page wasn't fetched again for this design.)
- [The SEP survey](../research/mcp-seps-2026-12.md) lists nothing on describing what a
  server's tools return. *Nothing to use.*

### Elsewhere

From memory, not fetched for this design:

- **Qt's `Q_CLASSINFO`:** a class carries name-value pairs in its meta-object, which
  `QMetaObject::classInfo()` reads. Per class, not per object. *Considered* for Qt objects
  (D3).
- **Unreal's `UPROPERTY(meta = (ToolTip = "..."))` and Godot's documentation comments on
  `@export`:** a field's description, shown to whoever edits it. *Used as the model:* the
  description sits beside the thing, where its author already is.

## Decisions

### D1. Where a description is given

- **A (recommended): a `std::string description = { };` at the end of `PortObject`,
  `PortMethod`, `Surface` and `SurfaceSpace`.** Optional, given where the thing is made:
  `{ "step", { "n" }, step, { }, "Advances the world n ticks; returns the tick." }`. At the
  end, with a default, so existing initialisers still compile without warnings (1.x
  stays source compatible). One line, as an application writes it; Sonde shows it whole.
- B: a separate call, `port.describe(id, "...")` and one per method and surface. Nothing
  added to the structs, but a second place to keep in step, and a method has no id.
- C: none in Sonde; an application writes a skill, as Mote does meanwhile. Works today,
  but an agent reads it only if it loads it, and it drifts from the code.

*Decided (2026-12-31):* A, as recommended.

### D2. Where it shows

- **A (recommended): `object_inspect`, for an object and each of its methods, and
  `window_list`, for a surface and its spaces.** Where an agent looks at one thing. An
  object's description is a line after its class and name; a method's follows its
  signature, `step(n): Advances the world n ticks; returns the tick.`; a surface's follows
  its size, `'world' (thread game-loop): 640 × 384 logical pixels, device pixel ratio 8:
  a logical pixel is a world cell`. As data, `description` beside the rest.
- B: also in `object_tree`, after each port object's line. An agent sees them while it
  looks for one, but a tree of hundreds of objects grows by a line's worth each, on every
  walk.
- C: only on request, an argument to `object_inspect`. Nothing grows unless asked, but an
  agent doesn't know to ask, which is the problem.

*Decided (2026-12-31):* A, as recommended.

### D3. Qt objects

- **A (recommended): not now.** A Qt class has its documentation, its properties' types
  and its methods' signatures, which `object_inspect` already shows; neither of Mote's
  cases is a Qt object. If an application asks, a class's `Q_CLASSINFO("sonde.description",
  "...")` is the place, in a design of its own.
- B: now, by `Q_CLASSINFO("sonde.description", "...")`. One more line in `object_inspect`
  for any class that declares it; a class's description, not an object's.

*Decided (2026-12-31):* A, as recommended.

## Design

Assuming the recommendations:

- `PortObject`, `PortMethod`, `Surface` and `SurfaceSpace` each end with `std::string
  description = { };`, documented as one line saying what it is for: what an object holds,
  what a method does and returns, what a surface's logical pixel stands for.
- `object_inspect` on a port object: its description as a line after the object's header;
  under "methods (object_invoke):", each method's after its signature, `  step(n): ...`.
  An overload's description is its own. As data, `description` on the object and on each
  method.
- `window_list`: a surface's after its size line, `: a logical pixel is a world cell`; a
  space's after its name, `'cells' (one cell of the world)`. As data, `description` on the
  surface and each space.
- An empty description shows nothing, so nothing changes for an application that gives
  none.
- `extending.md`, where ports and surfaces are explained, shows them, with Mote's cases; the changelog says it.

### Tests

A port object, a method and an overload with descriptions, and one without: `object_inspect`
shows each where it belongs, and nothing for the one without. A surface and a space with
descriptions: `window_list` shows them. An existing aggregate initialiser without the new
member still compiles with `-Wmissing-field-initializers` (the tests' own initialisers do).

## Alternatives considered

- **A description per value of a port object** (`Values` entries): an object's values are
  read anew each time, and a value's name usually says what it is; an object's description
  can name its values when one doesn't.
- **A longer text, with paragraphs:** the reply is read in one go; one line keeps it
  short, and a skill is the place for more.

## Implementation notes

"Let a port object, method and surface say what they are for (0181)" (2026-12-31):

- **As data, only the object's.** `object_inspect`'s data has an object's `description`,
  but no method's: its data leaves methods out for every object (design 0071), and adding
  them for port objects alone is a change of its own. `window_list` has no data form, so a
  surface's and a space's are in its text only.
- **An object's line comes after "children"**, with the other lines a port adds, as
  `description: ...`, rather than right after the header.
- **`object_invoke`'s errors** list the methods' signatures alone, without descriptions,
  as before.
- **The plain-server example** describes its `clients` table and `drop`, and the smoke test
  checks that `object_inspect` shows both; checked by hand there too.

## Open questions

## References

- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md),
  2026-12-31: "an object or method can't say what it is for" and "a surface can't say what
  its logical pixels stand for".
- [docs/rough-edges.md](../rough-edges.md), the same entries, brought here.
