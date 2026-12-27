# 0165: A stand-in's own values

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Show a stand-in's own values (0165)" (2026-12-27) |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Updates** | [0052](0052-objects-that-arent-qobjects.md) (stand-ins' properties are dynamic properties), [0062](0062-threads-without-an-event-loop.md) (a port's objects show the values of the last pump) |
| **Related** | [0102](0102-what-the-non-qt-api-lacks.md) (port objects), [0130](0130-what-an-input-changed.md) (what an input changed), [0158](0158-input-for-an-application-without-qt-gui.md) (a surface's changes) |

## Summary

A stand-in is how Sonde shows something that isn't a QObject: a port object of an
application without Qt, a `QGraphicsItem` that isn't a `QGraphicsObject`, or an
integration's own `StandInFacts`. Underneath, it is a QObject with the thing's values as
dynamic properties, and that shows: `object_inspect` lists `objectName: QString` and marks
every value "(dynamic)", `signal_watch` takes Qt's `objectNameChanged`, and
`state_snapshot` doesn't see the values at all. This design shows a stand-in as what it
stands for: its values, without Qt's, and compared by `state_diff` like any property.

## Motivation

Mote, a game sandbox that embeds Sonde, wrote in its rough edges (2026-12-27) that
`object_inspect` on a `PortObject` lists `objectName: QString` and the port's own values
as "(dynamic)" properties: "Mote has no Qt in its API, so this is noise to an agent."

Checked on plain-server's port objects (2026-12-27):

- **`object_inspect`** gives `objectName: QString = "settings"`, then `mode (dynamic) =
  "idle"` and `speed (dynamic) = "0"`. With `"property": "mode"`, it says `mode: QString,
  4 characters`.
- **`signal_watch`** on `#settings` with `objectNameChanged` sets a watch: a signal the
  agent can't cause and that means nothing for the object.
- **`state_snapshot` and `state_diff` miss every value.** A snapshot of `#settings`, then
  `object_set` of `mode` from "busy" to "idle", then `state_diff`: "No changes". The
  snapshot reads only the meta-object's properties (`propertyValues()` in
  `statetools.cpp`), and a stand-in's values are dynamic ones. This one is a bug, not
  noise: an agent that compares before and after is told nothing changed.
- **`object_set` of `objectName`** says it "couldn't set 'objectName'", without naming the
  values that can be set.

### Goals

- A stand-in shows its own values, as values, and nothing of the QObject underneath.
- `state_snapshot` and `state_diff` compare them, with values as fresh as
  `object_inspect`'s.
- Qt applications see no change for their QObjects: "(dynamic)" stays for a real
  QObject's dynamic properties.

### Non-goals

- Types for a port's values beyond JSON's: `Sonde::Value` is a bool, number or string.
- Signals of a port object's own: a port has no way to declare them. `state_wait` waits
  for a value.
- Changing `StandInFacts` or `PortObject`: what they declare is already enough.

## Prior art

### The MCP specification

- The [current specification](https://modelcontextprotocol.io/specification/2025-11-25)
  and the SEPs surveyed in `docs/research/mcp-seps-2026-12.md` have nothing for how a
  tool describes an application's objects. *Not applicable:* the tools stay Sonde's own.

### Other prior art

- The Chrome DevTools Protocol's
  [`Runtime.getProperties`](https://github.com/ChromeDevTools/devtools-protocol/blob/master/json/js_protocol.json)
  returns an object's own properties in `result`, and the engine's internal ones apart,
  in `internalProperties`; `ownProperties` leaves out the prototype chain. *Used as the
  model:* what the thing is, apart from how the tool holds it.
- Sonde's own stand-ins ([0052](0052-objects-that-arent-qobjects.md)) chose dynamic
  properties so that the tools that read properties need no change. *Kept underneath:*
  this design changes how they are shown and compared, not how they are held.

## Decisions

### D1. Which objects

- **A (recommended): every stand-in.** A port object, a `QGraphicsItem` stand-in and an
  integration's own stand-in are all things that aren't QObjects; an agent gains nothing
  from Qt's `objectName` on any of them, and one rule is simpler to say.
- B: port objects only. Graphics items and integrations keep Qt's view; the rule then
  depends on where the stand-in came from.

*Decided (2026-12-27):* A, as recommended.

### D2. How `object_inspect` shows a stand-in's values

- **A (recommended): `name = value`, under "properties:", without `objectName` or
  "(dynamic)".** The heading matches `object_set`'s and `state_wait`'s `property`
  argument. With `"property"`, the value's kind in JSON's words: `mode: string, 4
  characters`. `object_set` of a name it doesn't have names the ones it has.
- B: the same, under "values:", the word `PortObject::read` uses. Closer to a port's API,
  but the tools still call them properties.
- C: only leave out `objectName`. The "(dynamic)" marks stay, which say how Sonde holds
  them, not what they are.

*Decided (2026-12-27):* A, as recommended.

### D3. Comparing a stand-in's values

- **A (recommended): `state_snapshot` and `state_diff` compare them; an input's report
  compares those of the main thread.** A port object's values are read on its thread
  before the snapshot is taken, as `object_inspect` waits for a read (0062), so a snapshot
  waits for each port with objects in it to pump, up to the server's response timeout; a
  port that doesn't pump in time is compared with its values as last read, and the reply
  says so. An input's "Changed:" lines (0130) add a graphics item's values, read on the
  main thread, and leave port objects to the surface's own comparison (0158), as now.
- B: compare the values as last read, without waiting. Simple and quick, but a port's
  cache can be older than the action, which then seems to have changed nothing, or to
  have changed what it didn't.
- C: leave them out, as now, and say so in `state_snapshot`'s reply. Honest, but an
  agent that compares before and after a port method learns nothing.

*Decided (2026-12-27):* A, as recommended.

### D4. Qt's signals on a stand-in

- **A (recommended): `signal_watch` and `signal_trace_start` refuse a stand-in,** saying
  it has no signals of its own and to wait for a value with `state_wait`.
  `object_inspect` lists no signals for it, as now.
- B: leave them. Harmless, but a watch that can never fire looks like one that is
  waiting for something.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

**A stand-in's values** are its dynamic properties, as now; what changes is how they are
shown. Everywhere a tool lists a stand-in's properties, it lists the dynamic ones without
"(dynamic)", and none of the meta-object's: `objectName` is already in the object's
description (`Settings#settings`).

**`object_inspect`:**

```text
@0xb0ecf81c0 Settings#settings
inherits: Settings
stands below: @0xb0ecf80e0 Sonde::Thread#server-loop
children: 0

properties:
  mode = "idle"
  speed = "0"
```

With `"property": "mode"`: `mode: string, 4 characters`, then the value. The kinds are
JSON's: string, number, bool, list, object, null; a graphics item's `QPointF` is shown as
it is now, as an object.

**`object_set`** of a property a stand-in hasn't got: "Settings#settings has no property
'objectName': its properties are mode, speed".

**`state_snapshot` and `state_diff`** record a stand-in's values as properties, by name.
Before walking, the snapshot asks each port whose objects it will walk to read them at its
next pump, and waits for those reads; then it walks. A port that doesn't pump within the
server's response timeout is recorded as last read, and the reply says which.

**An input's "Changed:"** compares main-thread stand-ins' values, as it compares a
widget's properties; port objects stay with 0158's comparison on the surface's thread.

**`signal_watch` and `signal_trace_start`** refuse a stand-in: "Settings#settings stands
for something that isn't a QObject and has no signals: wait for a value with state_wait".

## Implementation notes

All of it is in "Show a stand-in's own values (0165)" (2026-12-27).

- **`object_set` refuses only QObject's own properties,** such as `objectName`, on a
  stand-in. The design had it refuse any name the stand-in doesn't show, but a port
  object whose read threw shows only `readError`, and its write function may still take
  a value: the thing decides. When its write fails and the name isn't one it shows, the
  error names those it has.
- **The values are read after the walk,** not before. A snapshot notes each port object
  it meets, has every port read them on its thread, then reads their stand-ins again. A
  diff with no `to` has the port objects of its `from` snapshot read first, then walks:
  one that is new since shows as new, with no values to compare.
- **`signal_trace_start` refuses a stand-in as its root;** a trace of a subtree with
  stand-ins in it still runs, and finds nothing on them.
- **`Detail::readPortObjects()`** (`introspectiontools.cpp`) does the reading: one
  request a port, all waited for together, given up together at `guiResponseTimeout`,
  as `object_inspect`'s are (0062).

## References

- Mote's rough edges, "Sonde: Qt shows through in an application without Qt"
  (2026-12-27).
- [0052](0052-objects-that-arent-qobjects.md): stand-ins, with dynamic properties.
- [0062](0062-threads-without-an-event-loop.md): a port's objects show the values of the
  last pump.
