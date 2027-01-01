# 0192: What a port's values and methods can say

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Lists, records, kinds and rows in a port (0192)" (2027-01-01) |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Updates** | [0102](0102-what-the-non-qt-api-lacks.md) (the non-Qt API), [0160](0160-a-port-method-that-returns-values.md) (a method that returns values), [0187](0187-which-port-values-can-be-set.md) (which values can be set) |
| **Related** | [0177](0177-a-port-methods-overloads.md) (overloads), [0181](0181-what-an-object-is-for.md) (descriptions), [0158](0158-input-for-an-application-without-qt-gui.md) (surfaces), [the Mote case study](../research/mote-port-interface-2027-01.md), [rough edges](../rough-edges.md#open) (2027-01-01) |

## Summary

An agent designed Mote's port, a game's, from Sonde's guides, and where it went against
good practice the case study found seven causes in the port API itself: a value can't be
a list or a record; a method's arguments have no kinds; an object has one table; its rows
take no parameter; a surface has no handle; a method can't say it only reads; and
`object_set` sets one value at a time. This document settles each. In short: a `Value`
may hold a list or a record, beside what it holds now; a method may give its arguments
kinds, which `object_inspect` shows and Sonde checks; a method may return rows;
`addSurface()` returns an id; and a method may say it only reads. A second table stays a
second object, and several values are set at once as one record.

## Motivation

**The case study** ([mote-port-interface-2027-01.md](../research/mote-port-interface-2027-01.md)),
which read Mote's `src/introspection/introspection.cpp` at `10a2373a`, the whole of its
port, written by an agent from Sonde's guides. Its guide proposals are done. Its seven
API causes are [rough edges](../rough-edges.md#open) of 2027-01-01; line numbers are
of that file:

1. **A `Value` can't hold a list or a record** (points 3 and 4). `camera.following` is
   `"body 7"` or `"point 120, 40"` (1292–1300), `effects.defined` and `input.pads` are
   lists in one string, `characters.touching` is `"water 12, oil 3"` in a cell, and a
   colour is `ambient_r`, `_g` and `_b` (1317–1319). The agent parses strings Sonde could
   have given it as JSON.
2. **A method's arguments have names but no kinds** (point 12). Mote checks each by hand
   (`int_argument`, `float_argument`, `material_argument`: 62–158), and an agent learns
   that `material` is a name such as `"sand"` from the description or from a refusal.
3. **An object has one table** (point 5). `sound`'s buses became values named
   `music.gain`, `sfx.peak` (733–737), beside its rows of playing sounds.
4. **An object's rows take no parameter** (point 7). `saves` lists one folder, chosen by
   a value an agent sets, `showing` (855–890): state on the object, so two agents, or an
   agent and a script, change each other's listing.
5. **`addSurface()` returns no handle** (point 10). `hide_surfaces()` (1992–2018) removes
   surfaces by a list of names kept by hand, and leaves out `render.cloud`, added at 1914,
   whose frame function keeps a reference to the renderer after the window goes.
6. **A method can't say it only reads** (point 13). `material_at` sits beside
   `spawn_circle`, and `light_at` beside `sight.reveal`, which changes what the player
   remembers.
7. **`object_set` sets one value at a time** (point 4). A colour split into channels is
   set with three calls, and frames may be drawn between them in colours nobody chose.

**What a Qt application has.** A `Q_PROPERTY` of type `QVariantList` or `QVariantMap` is
shown by `object_inspect` as a JSON array or object (`QJsonValue::fromVariant()` in
`objecttree.cpp`), and `object_set` takes one. A `Q_INVOKABLE`'s arguments have C++
types, which `object_inspect` shows and Sonde converts to. A port object is the same
thing for a thread without an event loop (0062, 0102); here it has less.

## Prior art

### The MCP specification

Checked on 2027-01-01, the 2026-07-28 revision's
[server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools) and
its [schema](https://modelcontextprotocol.io/specification/2026-07-28/schema):

- **`inputSchema`** is a JSON Schema object (2020-12 unless `$schema` says otherwise), with
  per-property `type`, `enum` and `description`; servers "MUST" validate tool inputs, and
  an invalid argument is a tool error (`isError`), not a protocol error. *Used* as the
  model for D2: kinds that map one to one to JSON Schema types and `enum`, checked by Sonde
  before the call, refused as a tool error naming the argument. *Not used* as the API:
  JSON Schema in a C++ struct is more than a method's four arguments need, and Sonde would
  need a validator.
- **`structuredContent`** may be any JSON value, arrays and nested objects included. *Used*
  for D1: a list or record value is a JSON array or object in the tools' structured
  content, as a Qt property's `QVariantList` is now.
- **`ToolAnnotations.readOnlyHint`**: "If true, the tool does not modify its environment",
  a hint that clients must not trust from untrusted servers. It is per tool;
  `object_invoke` is one tool for every method. *Used* as the meaning and the name of D6's
  flag, one level down, and in the same spirit: shown, not enforced.

Nothing in the specification or the SEP survey (`docs/research/mcp-seps-2026-12.md`)
describes the methods of an object inside one tool.

### Elsewhere

- **Qt's meta-object system**: `QMetaMethod::parameterTypes()` and `QVariantList` /
  `QVariantMap` properties, as above. *Used* as the standard a port object is measured
  against: what a Qt object can say, a port object should be able to.
- **`PortObjectId`** (0102): `addObject()` returns an opaque id for `removeObject()`.
  *Used* as D5's shape.
- **`callForValues`** (0160): a method that returns a record, beside `call`. *Used* as D4's
  shape: a method that returns rows is a third function beside those two.
- **`settable`** (0187): an optional member that `object_inspect` shows and Sonde checks
  before calling the application. *Used* as the shape of D2 and D6.

## Decisions

### D1. How a `Value` holds a list or a record

- **A (recommended): beside its variant.** `Value` gets constructors from
  `std::vector<Value>` and `Values`, and accessors `list()` and `record()` that return a
  pointer, or nullptr when it holds something else. `variant()` is unchanged: for a list
  or a record it holds `std::monostate`, as for nothing, so code that visits it
  exhaustively still builds and still handles every case it knew. `isList()` and
  `isRecord()` tell them from nothing. Sonde shows them as a JSON array or object,
  wherever a value is shown: `object_inspect`, a row's `data`, a method's result, a
  published snapshot. Sonde passes one to the application only where it asked for one:
  an argument of D2's list or record kind, or a value whose last read was a list or a
  record (D7).
- B: new alternatives in `Value::Variant`. The natural shape, but a `std::visit` with one
  lambda per alternative stops building, which 1.x can't allow
  ([Stability](../guide/reference.md#stability)).
- C: no change; the guide says to use `callForValues` for a method and several values
  for an object. It is what Mote did, and what the case study found wanting.

*Decided (2027-01-01):* A, as recommended.

### D2. Kinds for a method's arguments

- **A (recommended): an optional `kinds` member on `PortMethod`,** by argument name:
  `PortKind::whole()`, `number()`, `text()`, `flag()`, `oneOf({"sand", "water", ...})`,
  `list()` and `record()`, each with an optional one-line description. An argument left
  out of `kinds` takes anything, as now. `object_inspect` shows them in the signature:
  `spawn_circle(x: number, y: number, radius: whole, material: "sand" | "water" | "oil")`.
  Sonde checks them before the pump: a whole number given as `3.0` is taken as 3, a
  number given as a string is refused, and the refusal names the argument and its kind,
  without calling the application. The kinds are JSON Schema's `integer`, `number`,
  `string`, `boolean`, `enum`, `array` and `object`, so they could be given as a schema
  later.
- B: a JSON Schema string per method, as MCP's `inputSchema`. Complete, but a lot to write
  in C++ for four arguments, and Sonde would need a validator.
- C: no change; the guide says to describe each argument. An agent learns the kinds from
  prose and refusals, as now.

*Decided (2027-01-01):* A, as recommended.

### D3. A second table on one object

- **A (recommended): no change.** [Designing what a port
  shows](../guide/extending.md#designing-what-a-port-shows) says a second list is a second
  object: `sound` and `sound.buses`, each with its rows, each named as the agent would name
  it. `model_read` takes one object, and a second table on it would need a new argument to
  pick it, for little gain. The rough edge moves to Fixed, by that guidance.
- B: named tables, `rows` becoming one of several, with a `table` argument on
  `model_read`.

*Decided (2027-01-01):* A, as recommended.

### D4. Rows chosen by an argument

- **A (recommended): a method may return rows.** `PortMethod` gets `callForRows`, beside
  `call` and `callForValues`, returning `PortRows`. `object_invoke` shows them as
  `model_read` shows a table (headers, cells, `data`), in text and in structured content,
  up to `model_read`'s default page of 50; past it, the reply says how many there are, and the
  method can take its own `first` and `count` arguments if it pages. `saves.list(folder)`
  then needs no state on the object. It answers the case study's other half too: a method
  that returns a list of records.
- B: `model_read`'s `find` text passed to a new `rowsMatching(first, count, find)`. It
  filters rows, but doesn't choose which rows exist, as a folder does.
- C: no change; state on the object, with the guide saying what it costs.

*Decided (2027-01-01):* A, as recommended.

### D5. A handle for a surface

- **A (recommended): `addSurface()` returns a `SurfaceId`,** opaque as `PortObjectId` is,
  and `removeSurface(SurfaceId)` is added beside `removeSurface(name)`. The return type was
  `void`, so every call that compiles now still does; only a pointer to the member
  function would not, which no known code takes. A surface replaced by one of the same
  name keeps no id: the old one then names nothing.
- B: `addSurfaceWithId()` beside it, leaving `addSurface()` as it is. Safe in every case,
  but two functions where one will do.

*Decided (2027-01-01):* A, as recommended.

### D6. A method that only reads

- **A (recommended): an optional `readOnly` flag on `PortMethod`,** shown by
  `object_inspect` after the signature, "(reads only)", and in the method's entry in
  structured content. It is the application's word, as `readOnlyHint` is a server's:
  Sonde doesn't check it, and `object_invoke` stays out of the `observe` profile.
- B: as A, and the `observe` profile may call a method marked so. Useful for a monitoring
  client, but it trusts a flag to keep a profile's promise, and the profile's promise is
  Sonde's, not the application's.
- C: no change: the description says so.

*Decided (2027-01-01):* A, as recommended.

### D7. Several values at once

- **A (recommended): as one record.** With D1, a colour is one value, `ambient: {"r": 0.2,
  "g": 0.2, "b": 0.3}`, set by one `object_set` and written in one call of `write()`. An
  object whose values belong together shows them as a record. `object_set` passes a list
  or a record to `write()` only for a value whose last read was a list or a record, so an
  application that doesn't use them never sees one.
- B: also an `object_set` that takes several values by name, written in one pump. For
  values that don't belong together, which is rarely when it matters.

*Decided (2027-01-01):* A, as recommended.

## Design

As decided: every decision went as recommended.

### The API (`sonde/threadport.h`)

```cpp
class Value {
public:
    // ... as now, and:
    Value(std::vector<Value> list);       // a list
    Value(Values record);                 // a record
    bool isList() const;
    bool isRecord() const;
    const std::vector<Value> *list() const;   // nullptr unless a list
    const Values *record() const;             // nullptr unless a record
};

struct PortKind {
    static PortKind whole(std::string description = { });
    static PortKind number(std::string description = { });
    static PortKind text(std::string description = { });
    static PortKind flag(std::string description = { });
    static PortKind oneOf(std::vector<std::string> names, std::string description = { });
    static PortKind list(std::string description = { });
    static PortKind record(std::string description = { });
    // its kind, names and description
};

struct PortMethod {
    // ... as now, and at the end:
    std::map<std::string, PortKind> kinds = { };                     // D2
    std::function<PortRows(const Values &arguments)> callForRows = { }; // D4
    bool readOnly = false;                                           // D6
};

class SurfaceId { /* as PortObjectId */ };
SurfaceId ThreadPort::addSurface(Surface surface);                   // D5
void ThreadPort::removeSurface(SurfaceId id);                        // D5
```

A list or record is held behind a `std::shared_ptr` to const, so a `Value` stays cheap to
copy and `Values` can hold itself. The layout of `Value` changes, which a minor release
may do ([Stability](../guide/reference.md#stability)); its source doesn't.

### What the tools show

- `toVariant()` gives a list as `QVariantList` and a record as `QVariantMap`, so every
  place that shows a value shows them as JSON, as a Qt property of those types.
- `fromVariant()` takes them back, for `object_set` and `object_invoke`; where the
  application didn't ask for one (D1, D7), the refusal says what it takes, as now.
- `object_inspect` shows kinds in the signature (D2) and "(reads only)" (D6), in text
  and in the methods' structured content.
- `object_invoke` on a method with `callForRows` answers with the rows, as `model_read`
  would (D4).

### Tests

In `tests/core/test_threadports.cpp`: a list and a record value, read through
`object_inspect` as JSON and set through `object_set`; each kind, taken and refused,
with the refusal naming the argument and no call made; `oneOf` shown in the signature; a
method's rows through `object_invoke`, over a page; a surface removed by id, and an id
of a replaced surface naming nothing; `readOnly` shown. A source-compatibility test: an
exhaustive `std::visit` over `Value::variant()` still builds. The plain-server example
gets a record value and a method with kinds, so the smoke test's sweep covers them.

### Documentation

[extending.md](../guide/extending.md#threads-without-an-event-loop) and
[without-qt.md](../guide/without-qt.md): lists and records, kinds, rows from a method,
`readOnly`, and surface ids; [Designing what a port
shows](../guide/extending.md#designing-what-a-port-shows): a record instead of channels,
kinds instead of argument prose. The changelog, features.md, and the seven rough edges,
moved to Fixed.

## Implementation notes

In "Lists, records, kinds and rows in a port (0192)" (2027-01-01):

- **Kinds are checked on the port's thread,** in the pump, before the method is called,
  not before the request is queued: the method's kinds are read where its other details
  are, under the port's lock. The call still never reaches the application.
- **`object_inspect` shows methods as text only,** as before: there is no structured list
  of a port object's methods for the kinds and "(reads only)" to go in. Argument
  descriptions follow the method's own, in brackets.
- **A method's rows are shown as `model_read` shows them,** structured content included
  (`view`, `source: "port"`, `rowCount`, `headers`, `rows`, `more`), with its own message:
  "Invoked busiest: 1 row(s) x 2 column(s)."
- **`object_invoke`'s refusal of an argument it can't convert** now lists lists and
  records among what a port method takes; which argument takes which is then the kinds'
  refusal.
- **The plain-server example** shows each: `peers`, a list value; `drop(peer: text)`; and
  `busiest(count: whole) (reads only)`, which answers with rows. The smoke test checks
  the signatures, the rows and a refusal.

## Alternatives considered

- **`QVariant` in the port API.** It has lists and maps already, but the port API is for
  code without Qt (`Sonde::Embedded`), and keeps Qt types out of it (0102).
- **JSON text as a value** (a string Sonde parses). Cheap, but every application would
  build JSON by hand, and a string that happens to look like JSON would change meaning.

## Open questions

- Should `PortObject` get kinds for its settable values too, as D2 gives arguments? Left
  out: `settable` (0187) and a throwing `write()` cover it today; a later document if
  agents set values of the wrong kind.

## References

- [The Mote case study](../research/mote-port-interface-2027-01.md): points 3–5, 7, 10,
  12, 13.
- [0102](0102-what-the-non-qt-api-lacks.md), [0160](0160-a-port-method-that-returns-values.md),
  [0187](0187-which-port-values-can-be-set.md).
