# 0164: Arguments by name

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Take a method's arguments by name (0164)" (2026-12-27) |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Updates** | [0102](0102-what-the-non-qt-api-lacks.md) (port methods, called in order only) |
| **Updated by** | [0177](0177-a-port-methods-overloads.md) (a port method's overloads) |
| **Related** | [0160](0160-a-port-method-that-returns-values.md) (a port method's values), [0027](0027-tool-names-and-token-cost.md) (the tool list's cost), [0035](0035-repro-scripts.md) (repro scripts) |

## Summary

`object_invoke` takes a method's arguments only as a list, in order: `"args": [3, 4, 0.5,
"sand"]`. An agent has to know the order from somewhere else, and a list of four numbers
says nothing about which is which. This design lets `args` be an object of arguments by
name as well, `"args": {"x": 3, "y": 4, "radius": 0.5, "material": "sand"}`, as JSON-RPC
lets `params` be, for a port's methods and for Qt's alike. `object_inspect` shows each
method with its arguments' names, so the agent can find them.

## Motivation

Mote, a game sandbox that embeds Sonde, wrote in its rough edges (2026-12-27) that
`object_invoke` takes its arguments only by position: `spawn_circle(x, y, radius,
material)` has names, but `object_invoke`'s `args` is an array, and the agent has to know
the order from elsewhere.

Checked against plain-server's `ClientTable` (2026-12-27), the report is half right:

- **The call is by position only.** `object_invoke`'s schema gives `args` as an array.
  A port method declares its arguments' names (`PortMethod::arguments`), and
  `PortState::invokeObject()` maps the positions onto them, but the agent can't use them.
  A Qt method's names, which moc records, aren't used either.
- **`object_inspect` does show a port method's names,** `methods (object_invoke):
  drop(peer)`, but all the methods go on one line, parted by commas, as their arguments
  are: `spawn_circle(x, y, radius, material), step_once()` is easily misread.
- **A Qt method shows types, not names:** `void setRange(int,int)` doesn't say which `int`
  is the minimum.

0102 decided "by name or in order" for port methods; its implementation note took
"in order only", since a second form "would cost the tool list words for little". Mote's
agent shows the cost of not having it.

### Goals

- An agent can call a method with its arguments by name, in any order, for a port's
  methods and for a QObject's.
- It can find the names in `object_inspect` without guessing.
- Calls in order keep working as now (1.x is source compatible).

### Non-goals

- Optional arguments and defaults for a port method: `PortMethod` has none to declare.
- The other Mote rough edge about port objects, that `object_inspect` shows them with
  Qt's `objectName` and "(dynamic)" properties: a design of its own.
- Named arguments for `qml_eval`, which takes an expression.

## Prior art

### The MCP specification

- The [current specification](https://modelcontextprotocol.io/specification/2025-11-25/server/tools)
  passes a tool's arguments as an object by name, described by the tool's `inputSchema`;
  it has no positional form. *Used as a model:* an agent already gives every tool's
  arguments by name, so a method's are the same habit.
- The SEPs surveyed in `docs/research/mcp-seps-2026-12.md` have nothing for calling an
  application's own methods. *Not applicable.*

### Other prior art

- [JSON-RPC 2.0, Parameter Structures](https://www.jsonrpc.org/specification) (4.2):
  `params` is "either by-position through an Array or by-name through an Object"; names
  "MUST match exactly, including case", and a missing name "MAY" be an error. *Used:*
  `args` takes either, the names match exactly, and a missing one is an error (D3).
- [`QMetaMethod::parameterNames()`](https://doc.qt.io/qt-6/qmetamethod.html): moc
  records each parameter's name as declared. The documentation doesn't say what an
  unnamed parameter (`void f(int)`) gives; the implementation must check that it is
  empty, and treat such a method as having no names. *Used* for Qt's methods.
- Python's keyword arguments and C#'s named arguments: by name or by position, at the
  caller's choice. *Used as the model* for the choice being the caller's.
- D-Bus methods and the Chrome DevTools Protocol's `Runtime.callFunctionOn` take
  arguments in order only. *Not suitable:* both are called by programs that know the
  signature, not by an agent reading it.

## Decisions

### D1. How an agent gives arguments by name

- **A (recommended): `args` is an array or an object.** An array is in order, as now; an
  object is by name, as JSON-RPC's `params`. One argument, one more sentence in its
  description; the schema loses `args`' type (an array or an object), as `state_wait`'s
  `equals` has none.
- B: a second argument, `namedArgs`, an object. Keeps `args`' type, but two arguments
  for one thing, and an agent can give both.
- C: keep the list, and only show the names in `object_inspect`. Costs nothing in the
  tool list; the agent still has to put the values in order, which is where it goes
  wrong.

*Decided (2026-12-27):* A, as recommended.

### D2. Which methods take arguments by name

- **A (recommended): a port's methods and a QObject's.** A QObject's method uses the
  names moc recorded, and a QML function its parameters' names. A method declared
  without names (`void f(int)`) can be called in order only, and the error says so.
- B: a port's methods only. Simpler, but the same call works on one object and not on
  another, and a Qt method's `int, int` is just as unclear.

*Decided (2026-12-27):* A, as recommended.

### D3. Matching names to arguments

- **A (recommended): every argument by its exact name, no more, no fewer.** A missing,
  extra or misspelt name is an error that names the method's arguments:
  `spawn_circle takes x, y, radius, material: 'radius' is missing, 'raduis' isn't one`.
  Among a QObject's overloads (moc makes one for each default argument), the one whose
  names are exactly those given is called; there is at most one.
- B: missing arguments are null, extra ones ignored. Forgiving, but a typo becomes a
  silent null, and for Qt, a default-constructed value.

*Decided (2026-12-27):* A, as recommended.

### D4. How `object_inspect` shows methods

- **A (recommended): with names, one per line.** A QObject's methods as
  `void setRange(int minimum, int maximum)`; a port object's under `methods
  (object_invoke):`, one per line, `spawn_circle(x, y, radius, material)`. A few more
  bytes per method; `"methods": false` leaves them out, as now.
- B: names for Qt methods, the port's line as it is. The port's names are already there;
  only the line is hard to read.
- C: as now. The names are missing for Qt, and the port's line stays ambiguous.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

**`object_invoke`'s `args`** is "Arguments: a list in order, or an object by name." With
an object, Sonde finds the method by name and the names given:

- **A port's method:** the names must be exactly `PortMethod::arguments`; the call gets
  them as `Values`, as it does now after mapping the positions. Nothing changes in the
  C++ API.
- **A QObject's method:** among the methods of that name, the one whose
  `parameterNames()` are exactly the names given, all of them non-empty; its arguments
  are put in its order and converted as now.
- **No match:** the error names each candidate with its names, as "No overload of ...
  accepts these arguments. Candidates: ..." does now with types.

**`object_inspect`** gives a QObject's slots, signals and invokables as `type
name(type name, ...)`, with a name where moc has one, and a port object's methods one per
line.

**`sonde types`** gives `args` as `unknown[] | Record<string, unknown>`, so a repro
script may use either.

**The tool list's budget:** the longer description of `args` costs about 30 bytes, and
the list was within 6 of its budget after 0163; the implementation shortens another
description to pay for it.

## Implementation notes

All in "Take a method's arguments by name (0164)" (2026-12-27).

- **A parameter without a name** gives an empty name from `parameterNames()`, as the
  tests confirm with a `Q_INVOKABLE` whose parameter's name is commented out. Qt's own
  methods have names where Qt's headers declare them: `setRange(int min, int max)`, but
  `setValue(int)`.
- **`args`' schema** is `"type": ["array", "object"]` rather than no type: the server's
  check already takes a list of types, so a string is refused before the call with
  "argument 'args' must be of type array or object", and `sonde types` writes
  `unknown[] | { [key: string]: unknown }`, having learnt to write a list of types as a
  union.
- **Candidates in an error** are now parted by "; ", as a signature with names has commas
  in it.
- **The budget:** `args`' type and description cost 19 bytes over; "converted" left
  `object_invoke`'s description, and `args`' description is "A list, or by name."

## References

- Mote's rough edges, "Sonde: `object_invoke` takes its arguments only by position"
  (2026-12-27).
- [0102](0102-what-the-non-qt-api-lacks.md): port methods, and the note that took
  "in order only".
