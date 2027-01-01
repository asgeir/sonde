# 0187: Which port values can be set

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Updated by** | [0192](0192-what-a-ports-values-and-methods-can-say.md) (what a port's values and methods can say) |
| **Implemented in** | "Let a port object say which values can be set (0187)" (2027-01-01) |
| **Related** | [0062](0062-threads-without-an-event-loop.md) (thread ports), [0102](0102-what-the-non-qt-api-lacks.md) (port objects and methods), [0165](0165-a-stand-ins-own-values.md) (a stand-in's own values), [0181](0181-what-an-object-is-for.md) (what an object is for) |

## Summary

A port object's values all look settable: `object_inspect` lists them alike, and when its
write function returns false, `object_set` can only guess why, "so it may be read-only
there, or not take this value". A port object gains an optional list of the values that
can be set, `settable`: `object_inspect` marks the others "(read-only)", as it marks a Qt
property, and `object_set` refuses a write to one of them itself, naming those that can
be set. A write function that throws gives its reason, which `object_set` words as a
refusal rather than as a fault.

## Motivation

From Mote's list (2026-12-31): `sonde --app roguelike call object_set
'{"object":"sight","property":"following","value":0}'` said that the port refused it, "so
it may be read-only there, or not take this value". `sight.following` is read-only, and
nothing said so: `object_inspect` lists it beside `darkvision` and `range`, which can be
set, with nothing to tell them apart. Mote works around it in the object's description,
"all but following can be set" (0181), and its write function returns false, with no way
to say why, for a value of the wrong kind or out of range, too.

`Sonde::PortObject` (`sonde/threadport.h`) has `read`, which gives the values, and
`write`, which returns whether it set one. Sonde shows the values as the stand-in's
dynamic properties (0165), and `object_inspect` reports every dynamic property as
`writable: true`, even of an object with no write function at all.

## Prior art

### The MCP specification

Checked against the current revision (2026-07-28) and the survey in
`docs/research/mcp-seps-2026-12.md`:

- [Tool annotations](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)
  (`readOnlyHint`) say whether a *tool* changes anything, not which of an object's values
  it may change: *not suitable*. Sonde already sets them; `object_set` is not read-only.
- JSON Schema's [`readOnly`](https://json-schema.org/draft/2020-12/json-schema-validation#section-9.4)
  annotation, in the schemas MCP tools use, marks a property of a *schema*. Sonde's
  structured results already have `writable` for each property: *not suitable*, as a
  second word for the same thing.
- No SEP in the survey, accepted or in a working group, touches an application's object
  model.

### Elsewhere

- **Qt's own properties** (`QMetaProperty::isWritable()`): `object_inspect` marks one
  without a setter "(read-only)" in its text and `writable: false` in its data, and
  `object_set` refuses it with "Property 'x' is read-only", without trying. *Used*: a port
  value gets the same marks and the same refusal.
- **A port method** (`PortMethod::call`, 0102) fails by throwing a `std::exception`, whose
  `what()` is the tool's error; a write function's throw already fails its request, worded
  "Its write function threw: ...". *Used*: a throw is how a write gives its reason.

## Decisions

### D1. How a port object says which values can be set

- **A (recommended): a list of the names that can be set,** `std::vector<std::string>
  settable = { }`. Left empty, nothing changes: with a write function, every value may be
  set, as now; without one, none (which Sonde marks in any case, below). A value added to
  `read` later is read-only until it is named, the safer default; and the list is where an
  agent's refusal names what it can set instead.
- B: a list of the names that can't, `readOnly`. Shorter for Mote, one name, but a value
  added later is settable by default, and a refusal can't name the alternatives without
  subtracting from what `read` gave at that moment.
- C: a flag beside each value, in what `read` returns. The most exact, but `Values` is a
  plain map that `read` builds at every pump; a flag there changes its type, which 1.x
  can't, or doubles every read to say something that doesn't change.

*Decided (2027-01-01):* A, as recommended.

### D2. How a write gives its reason

- **A (recommended): it throws, as a method does,** and `object_set` says "sight couldn't
  set 'range': it takes a number from 0 to 20", with the `what()`, in place of "Its write
  function threw: ...". No new API: a throw already fails the request, and the guide says
  so beside the write function; a `false` keeps meaning "refused, for no reason given".
- B: a second function, `std::function<std::string(const std::string &, const Value &)>
  set`, returning the reason or an empty string, called in place of `write` when both are
  set, as `callForValues` is for a method (0160). It works where Sonde is built without
  exceptions, where A can't; but a port object has then two ways to write, and the case is
  rare: a game engine built with `-fno-exceptions` can give `settable` (D1), which says
  most of what an agent needs.
- C: change `write` to return the reason. Clearest, but 1.x can't change a member's type.

*Decided (2027-01-01):* A, as recommended.

### D3. A write to a value that isn't settable

- **A (recommended): Sonde refuses it,** without calling the write function, as it refuses
  a Qt property without a setter: "sight.following is read-only: sight can set darkvision,
  range, wall_clarity and outside". The write function then sees only names it offered,
  and every application is spared the same check.
- B: Sonde still calls it, and the list only marks `object_inspect`. An application whose
  list and write function disagree would then be told by neither: the agent sees
  "(read-only)" and a write that works, or the reverse.

*Decided (2027-01-01):* A, as recommended.

## Design

Assuming the recommendations.

```cpp
Sonde::PortObject sight{ "Sight", "sight", [&] { return sightValues(); } };
sight.write = [&](const std::string &name, const Sonde::Value &v) {
    if (name == "range" && !inRange(v, 0, 20))
        throw std::invalid_argument("it takes a number from 0 to 20");
    return setSight(name, v);
};
sight.settable = { "darkvision", "range", "wall_clarity", "outside" };
```

- `object_inspect` of a port object marks a value "(read-only)" in its text, `following =
  3 (read-only)`, and gives `writable: false` in its data, when the object has no write
  function, or has a `settable` list without that value. Without a list, a write function
  keeps every value `writable: true`, as now. The viewer's mirrors, which read `writable`,
  follow.
- `object_set` of a value that isn't settable is refused on the server's thread, without
  a pump: "sight.following is read-only: sight can set darkvision, range, wall_clarity and
  outside", or "sight has no write function: its values are read-only" without one.
- A write function that throws: "sight couldn't set 'range': it takes a number from 0 to
  20". One that returns false: "sight couldn't set 'range': its port refused it (its write
  function returned false); throw from it to say why". The old guess, "so it may be
  read-only there", goes: with a list, Sonde knows.
- A name in `settable` that `read` doesn't give is ignored: `object_set` refuses it as a
  value the object doesn't have, as now.
- The guide's paragraph on the write function (`extending.md`) says how to give a reason,
  and the list; `without-qt.md`'s example gains a list.

### Tests

- Core: a port object with a write function and `settable` naming one of its two values:
  `object_inspect` marks the other "(read-only)" and `writable: false`; `object_set` of it
  is refused, naming the settable one, and the write function isn't called; `object_set`
  of the settable one whose write function throws gives the reason; one that returns
  false says so.
- An object without a write function: every value read-only, and `object_set` says it has
  none.
- An object with a write function and no list: as now, every value `writable: true`.

## Alternatives considered

The options under each decision. Also: marking values read-only from the object's
`description` (Mote's workaround) can't be read by a program, and the viewer's mirrors
would still offer to edit them.

## Implementation notes

"Let a port object say which values can be set (0187)" (2027-01-01):

- The refusals name the object as Sonde's other messages do, by its id, class and name:
  "@0x... Sight#sight.following is read-only: it can set range", and "@0x... Sight#sight
  couldn't set 'range': it takes a number from 0 to 20".
- `without-qt.md`'s example keeps its brace-initialised object, which would need every
  member before `settable` to give one; a sentence after it points to the list instead.
- The core test's throw is checked only where the tests are built with exceptions, as the
  method tests' are.

## Open questions

- None.

## References

- Mote's rough edges, 2026-12-31: "an object can't say which properties can be set, nor
  why a write was refused".
