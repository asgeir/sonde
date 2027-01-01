# How an agent designed Mote's port: a case study

Mote is a game engine in plain C++ that embeds `Sonde::Embedded`. An agent designed its
interface to Sonde by reading Sonde's guides, so the interface shows what those guides
teach, and what they leave out. This note reads that interface, judges it against the
practices Sonde should teach, and proposes changes to Sonde's guides and API.

In short: Mote's interface is good where Sonde's guides say something, and drifts where
they say nothing. The guides explain the mechanics of a thread port well. They never say
how to *design* one: what to make an object, what is a value and what a method, how to
name them, how to return more than one thing. Three limits of the API also shaped it:
a `Value` is a scalar, an object has one table, and a method's arguments have names but
no kinds.

## What was read

- **Mote** at commit `10a2373a` ("Design 0067: Changing a standard material",
  2027-01-01), cloned from [github.com/asgeir/mote](https://github.com/asgeir/mote):
  - `src/introspection/introspection.cpp`, the whole interface. Line numbers below are
    of this file unless another is named.
  - Its designs on Sonde: 0007 (input from Sonde), 0059 (tools for checking through
    Sonde), 0061 (pointing the sight from Sonde), 0065 (adopting Sonde 1.32).
  - `docs/rough-edges.md`, the Sonde entries, open and fixed.
  - `.claude/skills/checking-mote/SKILL.md` and its references.
- **Sonde** at `origin/master` (`36c57a3c`, "Hold mouse buttons down (0185)"):
  [extending.md](../guide/extending.md#threads-without-an-event-loop),
  [without-qt.md](../guide/without-qt.md#a-server-with-no-qt-sondeembedded),
  [for-agents.md](../guide/for-agents.md), `src/core/sonde/threadport.h`, and designs
  [0062](../design/0062-threads-without-an-event-loop.md),
  [0102](../design/0102-what-the-non-qt-api-lacks.md),
  [0158](../design/0158-input-for-an-application-without-qt-gui.md),
  [0160](../design/0160-a-port-method-that-returns-values.md),
  [0165](../design/0165-a-stand-ins-own-values.md),
  [0177](../design/0177-a-port-methods-overloads.md),
  [0181](../design/0181-what-an-object-is-for.md) and
  [0183](../design/0183-recording-a-surface.md). Design 0186 (taking control) was
  read on its branch, `mote-edges-jan`, before it reached `master` ("Let the user take
  control without Qt GUI (0186)"). Design 0187 (which port values can be set) was read in
  the working tree where it was being written, before it reached `master` ("Let a port
  object say which values can be set (0187)").

Nothing here was run. The judgements come from the code and the documents; where one
depends on behaviour not checked, it says so.

## What Mote shows

One `Sonde::ThreadPort`, `game-loop`, pumped once a frame before the frame's ticks. It
holds 15 objects, 11 surfaces and a hand-over window:

| Object | Values | Rows | Methods | Writes |
|---|---|---|---|---|
| `sim_stats` (163) | 21 counters and flags | | `step_once`, `step(ticks)` | `paused`, three overlays |
| `world_debug` (247) | size, seed, saves | materials | 18: cells, back layer, coatings, wind, specks, bodies, animation, `clear` twice | |
| `pixel_bodies` (500) | count, awake | a body each | | |
| `characters` (663) | count | a character each | | |
| `triggers` (534), `effects` (589), `backdrops` (1491) | counts | a row each | `effects`: `play`, `source`, `save` | |
| `sound` (722) | device, music, `<bus>.gain` and so on | a sound each | `play`, `stop`, `music` | |
| `input` (795) | actions, pads | an action each | `press`, `push` | |
| `saves` (853) | folder, `showing` | a file each | `write`, `read`, `remove`, `write_world`, `read_world` | `showing` |
| `lua` (963) | loaded, errors | | `reload`, `run(code)` | |
| `light` (1312) | ambient, counts, time | | `light_at` | `ambient_r`, `_g`, `_b` |
| `sight` (1370) | on, following, range... | | `reveal`, `forget`, `follow` | four of its values |
| `renderer` (1538) | backend, passes, the look's 15 fields | | | the look's fields |
| `camera` (1586) | centre, size, scale, following... | | `pan`, `zoom`, `follow`, `fit`, `snap`, `shake` | five of its values |

Surfaces (1776–1989): `window` in points, with one gamepad; `world` in cells, whose frame
is the whole world at a pixel a cell; and nine `render.*` passes for screenshots only.
The characters in view are places on both, as `character <id>`, and the one the camera
follows is also `camera`. Mote reports its user's input on `window` and draws Sonde's
hand-over in an ImGui window of its own (2025–2128).

## What Mote does well

Each of these is worth teaching. The last column says whether Sonde's guides teach it.

| Practice | In Mote | Sonde's guides |
|---|---|---|
| **Pump where the state is whole, and say when.** One port, named for the loop, pumped before the ticks; the instructions say so. | 1705, 1731–1741 | Taught: extending.md, "Threads without an event loop". |
| **Make time an argument.** `paused` can be set, and `step(ticks)` pauses, runs that many ticks and answers the tick. An agent gets the same state twice, and a screenshot at a known tick. | 193–230 | Not taught. Nothing says how a loop with a clock should let an agent hold it. |
| **Describe everything, with units and what comes back.** Every object, method and surface has a line: "in cells from the top left", "gives its id", "a pixel a cell". The server's instructions keep only what spans objects. | 0065 D1; e.g. 460–461, 1856 | Taught: 0181, and without-qt.md, "Telling the agent about the application". |
| **Refuse with the argument's name and its range.** `"ticks" must be from 1 to 216000`; `no material "snad"`; sizes an agent could get wrong by orders of magnitude are bounded. | 62–158, 222–224, 414–415 | Half taught: "throw a std::exception: its what() is the tool's error". Nothing on what a good refusal says. |
| **A method that makes something answers its id,** the id the rows show. `spawn_box` answers the id `pixel_bodies` lists; `effects.play` the id `effects` lists. | 430–448, 639–641 | Not taught. |
| **An answer that can be "no" is a record, not a throw.** `lua.reload` gives `{ok, error}`; a failed Lua run throws. | 981–1005 | Taught: 0160, extending.md's `drop` example. |
| **Aim in the game's terms.** Cells on `world`, refused when out of view rather than landing elsewhere; characters as places, named by the id the rows give. | 1815–1857, 1232–1289 | Taught: without-qt.md, "Aiming in the game's own terms". |
| **Leave the hand-over's own input out of a recording.** A click on "Hand back" isn't a step of what the user showed. | 2043–2046; 0065 D4 | Not taught. The guide says "report every event". |
| **A skill that routes a question to the object that answers it,** checked against the source by a script so it can't leave an object out. | `checking-mote` skill; 0059 D1–D2 | Taught for a Qt application only (for-agents.md, step 5). |

## Where it goes against good practice, and why

Each point says whose it is: **Mote's choice** (the guides said nothing, or the right
thing, and Mote chose otherwise), **the docs** (what the guides teach, or how they put it,
led there), or **the API** (Sonde gave no better way).

### 1. One object holds most verbs; the objects with rows hold none

`world_debug` has 18 methods, `clear` twice, from cells to bodies to a character's animation to
clearing the world (277–495). `pixel_bodies` and `characters` list the bodies and
characters, but have no methods: `spawn_box`, `push_body`, `move_body` and `animate(id)`
act on them from `world_debug`. Mote's skill has a table largely to route an agent
around this ("Make a body, push one: `world_debug`").

It grew: each Mote design added its method beside the last, following Lua's `world.*`.

*Whose:* **Mote's choice**, with **the docs silent**. Sonde's one example of a table
with a method puts `drop` on `clients`, the table it acts on (extending.md, "Removing,
tables and methods"), but never says that is the rule.

### 2. Names that say where the code came from, not what the object is

`sim_stats`, `world_debug` and `pixel_bodies` beside `light`, `sight` and `camera`. The
`_stats` and `_debug` tell an agent nothing, and `sim_stats` is where the clock is held,
not only read. Lua calls the same thing `world`, so `world.move_body` and
`world_debug.move_body` are one method under two names, a trap the skill lists.

*Whose:* **Mote's choice**, **the docs silent**. The guide's names (`stats`, `clients`,
`s1-video-decode.loop`) are examples, not advice.

### 3. Several values packed into one string

Method results: `wind_at` gives `"vx vy"` (393–404), `light_at` `"r g b from dx dy"`
(1353–1364), `back_at` `"brick, moss 3"`, `coating_at` `"moss 3"`. Values:
`camera.following` is `"body 7"` or `"point 120, 40"` (1292–1300), `world_debug.saved`
`"name (bytes, bodies)"` (235–245), `effects.defined` and `input.pads` are lists in one
string. Row cells: `characters.touching` is `"water 12, oil 3"`, `triggers.bodies` a list
of ids.

An agent must parse each, and each has its own format.

*Whose:* two causes.

- **Method results: Mote's choice, led by the docs.** `callForValues` returns a record,
  and Mote uses it for `saves.write` and `lua.reload`. But the guide introduces it for
  "a method with more to say, such as a result and a reason", so a vector didn't look like
  its case. Mote's own rough edges record the same slip for `saves.write` ("Not Sonde's:
  Mote's mistake", 2026-12-29).
- **Values and row cells: the API.** A `Value` is a scalar, and a `PortRow`'s cells are
  text. A list inside an object's values has nowhere to go but a string or an object of
  its own.

### 4. A vector or a colour is split into channels, and written one at a time

`light.ambient_r`, `_g`, `_b` (1317–1319); the look's `tint_r` and `memory_tint_r`
(1476–1486). Setting a colour is three `object_set` calls, and frames may be drawn between
them in colours nobody chose.

*Whose:* **the API**: a `Value` is a scalar, and `object_set` sets one property.

### 5. A second table becomes dotted names

`sound` has its playing sounds as rows, and each bus's gain, low-pass and peak as values
named `music.gain`, `sfx.peak` and so on (733–737). The buses are a table, but an object
has one.

*Whose:* **the API** (one `rows` per object), and **Mote's choice** not to make a second
object, `sound_buses`, which the guides never suggest. Not checked: whether a value name
with a dot reads badly in Sonde's own messages, which already write `object.property`
(0187's "sight.following is read-only").

### 6. Which values can be set is said in prose; a refusal says nothing

"all but following can be set" (1388–1390); "scale, lead, smoothing, trauma and whole can
be set" (1605–1606). Every write function returns `false` for any refusal, of a wrong
name, a wrong kind or a value out of range. `sight.follow` is a method, not a write,
"so a wrong id is refused with its reason" (1439–1456; Mote's design 0061, D1).

*Whose:* **the API**, until 0187: `write` returned only a bool, and `object_inspect`
marked every port value writable. 0187 adds `settable` and lets a write throw its
reason. Mote can now drop the prose and throw.

The prose is already wrong. `sight`'s description says "all but following can be set",
but its write function (1391–1419) takes only `darkvision`, `range`, `wall_clarity` and
`outside`; `on`, `viewpoints`, `seen_cells` and `remembered_cells` are refused. Nothing
checks a description against the write function. A `settable` list is checked, because
Sonde refuses a write to any value not in it. (Found by the Sonde session, confirmed by
Mote's.)

One inconsistency is **Mote's choice**: `camera.follow` takes an id no body has, silently
(1660–1671), where `sight.follow` refuses it.

### 7. Shared state as a parameter of the rows

`saves.showing` is a value that can be set, and chooses which folder the rows list
(855–890). It is a parameter held on the object, so two agents, or an agent and a script,
change each other's listing.

*Whose:* **the API**: `rows(first, count)` takes nothing else, and a method can't return a
list (point 3).

### 8. Methods that answer `true` for "done"

`spawn_circle`, `clear`, `pan`, `zoom`, `stop` and others answer `true` whatever happens.
The guide says a method returns "an empty one for nothing".

*Whose:* **Mote's choice**; minor.

### 9. The same fact in two places, and one of them stale

`light_ms` and `light_skipped` are in `sim_stats` and `light`; `bodies` in `sim_stats` and
`pixel_bodies.count`. `renderer.passes` (1544–1547) lists the render surfaces by hand,
which `window_list` already lists with their descriptions, and it has drifted: it leaves
out `render.cloud`.

*Whose:* **Mote's choice**, **the docs silent**.

### 10. Surfaces removed by a list kept by hand, which has a gap

`hide_surfaces()` (1992–2018) removes each surface by name. It leaves out `render.cloud`,
added at 1914, whose frame function keeps a reference to the renderer's readback. After
the window goes, `render.cloud` stays listed. Not checked: whether any pump runs after
that, which would call the function on a renderer that is gone.

*Whose:* **Mote's bug**, made easy by **the API**: `addObject()` answers an id, but
`addSurface()` answers nothing and surfaces are removed by name, so an application keeps
a second list. The same list is kept a third time in `renderer.passes` (point 9).

### 11. Two surfaces for one window

`window` takes input in points and `world` in cells, over the same window. Since then
Sonde has spaces: one surface, with `"space": "world"` to aim in cells. Two surfaces cost
Mote a decision on which one a recording names (0065, D3), places listed twice, and keys
sent to `world` forwarded to the window (1828–1829). `world`'s frame, the whole map at a
pixel a cell, is a fair reason for a screenshot-only surface; not for a second input
surface.

*Whose:* **history**: Mote's `world` surface ("Implement design 0007", 2026-12-27 15:39)
is half an hour older than Sonde's spaces ("Aim at a surface's spaces and places (0158)",
16:05 the same day). Mote's design 0059 later chose to keep it. **The docs** teach spaces,
but not when a space is right and when a second surface is.

### 12. Arguments without kinds

Sonde passes a method its arguments as `Values` by name. Mote checks each by hand
(`int_argument`, `float_argument`, `material_argument`, `string_argument`: 62–158,
710–717). An agent learns that `material` is a name such as `"sand"`, or that `ticks` is
whole, from the description if it says so, and from a refusal if not. `object_inspect`
shows `spawn_circle(x, y, radius, material)`.

*Whose:* **the API**: a `PortMethod`'s arguments are names only.

### 13. Verbs that change the game and verbs that only read look the same

`material_at` and `spawn_circle` sit side by side; so do `light_at` and `sight.reveal`,
which changes what the player remembers. An agent that means only to look can't tell
which is which without reading every description.

*Whose:* **the API** (nothing marks a port method as only reading), and **the docs
silent**. Minor.

### 14. The hand-over, rebuilt from Sonde's source

Mote took the hand-over's titles from Sonde's `src/gui/handover.cpp` (0065, Prior art),
ended the user's turn itself after "Hand back" (2113–2122), and couldn't let the user
take control back.

*Whose:* **the API** and **the docs**, both now fixed on `master`: "Tell the
application when its user hands back, and other rough edges from Mote" and design 0186's
`takeControl()`. What is still missing from the guide is what the panel should show, and
that its own input isn't reported (the good practice above).

### 15. The guide's SDL example fails on macOS

The example passes Sonde's `Left Alt` and `Left GUI` to `SDL_GetKeyFromName()`, which on
macOS knows them as `Left Option` and `Left Command`. Mote maps them itself (1028–1035).

*Whose:* **the docs**; fixed on `master` in "Tell the application when its user hands
back, and other rough edges from Mote".

### Lesser points

- `input.press` and `input.push` differ only in that `push` takes a value; the names
  don't say so.
- `saves.read` answers `true` before the read happens, at the end of the frame (912–919).
  Its description says so, which is the right thing to do; the guide could say it.
- `sim_stats.step` allows an hour of ticks (161). Sonde answers a call after
  `blockedCallTimeout` (30 s) and lets it run on; Mote hit this with 600 ticks in a debug
  build (its rough edge of 2026-12-29). The guide describes the timeout, but not that a
  method should be bounded to finish within it.
- Rows give numbers as `"%.2f"` text and booleans as `"yes"` and `"no"`. Cells are text,
  but nothing says which text; `data` could carry the typed value and is unused.

## Summary by cause

| | Mote's choice | The docs | The API |
|---|---|---|---|
| Verbs on one catch-all object (1) | yes | silent | |
| Names (2) | yes | silent | |
| Packed strings from methods (3) | yes | led it | |
| Packed strings in values and rows (3) | | | yes |
| Channels written one at a time (4) | | | yes |
| Dotted names for a second table (5) | partly | silent | yes |
| Settable values in prose, no reasons (6) | | | yes, fixed by 0187 |
| `camera.follow` unchecked (6) | yes | | |
| `saves.showing` (7) | | | yes |
| `true` for "done" (8) | yes | | |
| Duplicates, a stale list (9) | yes | silent | |
| Surface list kept by hand (10) | the bug | | made it easy |
| Two input surfaces (11) | history | partly silent | |
| Untyped arguments (12) | | | yes |
| Reading and changing verbs alike (13) | | silent | yes |
| Hand-over (14) | | partly | fixed on `master` |
| macOS key names (15) | | yes, fixed on `master` | |

The pattern: where a guide has an example, Mote follows it closely, down to copying
Sonde's source for the hand-over panel. Where the guides describe a mechanism but not its
use (`callForValues` for "a result and a reason", spaces), Mote uses it only in the case
named. Where they say nothing (granularity, names, duplicates, time), Mote's interface
grew one design at a time, and its skill grew a routing table to make up for it.

## Proposed changes to Sonde's guides

For discussion with the maintainer before any is made. All six are now written: the first
as [Designing what a port shows](../guide/extending.md#designing-what-a-port-shows),
whose last rule covers the third too, and the rest in extending.md, without-qt.md,
for-agents.md and `threadport.h`.

1. **A section on designing what a port shows,** in extending.md after "Removing, tables
   and methods", with a short example drawn from a game. What it would say:
   - An object is a thing the agent would name: the camera, the bodies, the saves. Put
     the verbs that act on a thing on its object, and the verbs on its items on the table
     that lists them, taking the item's id.
   - Name objects as the application's own API or scripts name them, without suffixes
     such as `_debug` or `_stats`.
   - Give each fact once. What Sonde already lists, such as the surfaces, don't list
     again.
   - A method that makes something answers its id, as the rows give it. A method with
     nothing to say answers nothing, not `true`.
   - Several values are a record: `callForValues` (see 2).
   - A list that matters is rows; a second list is a second object.
   - Bound the work a method does so that it answers within `blockedCallTimeout`; say in
     its description when its effect lands later.
   - Say which values can be set with `settable`, not in the description, and throw the
     reason from the write function (0187).
   - A refusal names the argument and what it takes.
2. **Reword `callForValues`** in extending.md and `threadport.h`: "for a method that gives
   more than one value, such as a point's x and y, or a result and a reason". Today's
   wording names only the second.
3. **A loop with a clock:** a paragraph in without-qt.md, "Showing the loop's state",
   on letting the agent hold time: a value that pauses, and a method that runs N steps and
   answers where it got to, as Mote's `sim_stats` does.
4. **A space or a surface:** in without-qt.md, "Aiming in the game's own terms": one input
   surface per window; another way to count on it is a space; another image is a surface
   without an input function.
5. **The hand-over panel without Qt:** in without-qt.md, "Recording what the user does,
   and taking turns": what the panel shows in each turn, as Sonde's own does, and that the
   panel's own input is left out of what is reported. The 0186 changes now on `master` say
   only what to show when the user takes control ("You took control back"), and nothing
   about the panel's own input.
6. **A path for agents adding Sonde::Embedded.** for-agents.md is about a Qt application
   from its first step. A short section or page for an application without Qt: the
   build, a port pumped in the loop, the objects (pointing to 1), descriptions,
   instructions, and a project skill that routes questions to objects, as step 5 does for
   Qt.

## Rough edges and candidate designs

Where the API is the cause. Each is now an entry in [rough-edges.md](../rough-edges.md)
(2027-01-01), and the ones marked *design* need a design document first, with the MCP
specification checked (AGENTS.md).

- **A `Value` can't hold a list or a record** (points 3, 4). *Design.* Adding
  alternatives to `Value::Variant` would break code that visits it exhaustively, which
  1.x can't; a new accessor, or `Values` for a value, is the likelier shape. Guidance (1,
  2) covers the method side today.
- **An object has one table** (point 5). A rough edge; guidance (1) may be enough.
- **A port object's rows take no parameter** (point 7). A rough edge; a design if a
  method is to return rows.
- **A port method's arguments have no kinds** (point 12). *Design*: optional kinds
  (integer, number, string, one of a list, an id of some rows) that `object_inspect` shows
  and Sonde checks before the call. Prior art to check: MCP's tool `inputSchema`, which is
  JSON Schema.
- **`addSurface()` answers no handle** (point 10): removal is by name, from a list the
  application keeps. A rough edge; `removeObject()` shows the shape.
- **A port method can't say it only reads** (point 13). A rough edge, low priority. MCP's
  `readOnlyHint` is per tool, not per method of an object.
- **`object_set` sets one value at a time** (point 4). Low priority; a record value would
  cover it.

## For Mote

Not Sonde's to do, and Mote wasn't changed. To pass to its session:

- `hide_surfaces()` leaves out `render.cloud`, and `renderer.passes` does too (points 9,
  10).
- `camera.follow` accepts an id no body has (point 6).
- `sight`'s description says more of its values can be set than its write function takes
  (point 6).
- With 0187, `settable` and throwing writes can replace the prose in six descriptions.
  `sight.follow` and `camera.follow` should refuse the same ids, whether they stay methods
  or become settable values.
- Vectors from methods (`wind_at`, `light_at`, `back_at`, `coating_at`) could use
  `callForValues`.
