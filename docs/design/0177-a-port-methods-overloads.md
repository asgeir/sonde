# 0177: A port method's overloads

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Make a port's methods of one name overloads (0177)" (2026-12-31) |
| **Created** | 2026-12-31 |
| **Updated** | 2026-12-31 |
| **Updates** | [0102](0102-what-the-non-qt-api-lacks.md) (port methods), [0164](0164-arguments-by-name.md) (arguments by name) |
| **Related** | [0160](0160-a-port-method-that-returns-values.md) (a port method's values), [0062](0062-threads-without-an-event-loop.md) (thread ports) |

## Summary

A `PortMethod`'s arguments must all be given, and of two methods of one name, only the
first is ever called: the second is silently out of reach. This design makes methods of
one name overloads, chosen as `object_invoke` already chooses among a QObject's: by the
names given, or by how many are given in order. An argument that may be left out is an
overload without it, as moc makes one for each default argument of a Qt method. Two
methods that can't be told apart are warned about when the object is added, and a call
that matches both is refused.

## Motivation

Mote, a game sandbox that embeds Sonde, wrote in its rough edges (2026-12-30) that it
wanted `world_debug.clear` to take an optional size. With the arguments `{"chunks_x",
"chunks_y"}`, a call with none answered:

```text
clear takes chunks_x, chunks_y: 'chunks_x' is missing, 'chunks_y' is missing
```

So it added a second `PortMethod` named `clear`, with no arguments. Then the sized call
answered "clear takes no arguments: 'chunks_x' isn't one, 'chunks_y' isn't one":
`PortState::invokeObject` takes the first method of the name, and nothing warned when the
object was added. Mote named the sized one `clear_to`.

A Qt application doesn't meet this: `void clear(int chunksX = 0, int chunksY = 0)` gives
moc an overload for each default, and `object_invoke` calls the one whose names, or count,
fit ([0164](0164-arguments-by-name.md), D3). A port's methods should behave the same.

### Goals

- A port method can leave out arguments, as a Qt method with defaults can.
- Methods of one name are each reachable, and chosen the same way as a QObject's.
- Two methods that can't be told apart are reported, not silently shadowed.

### Non-goals

- Overloads by argument type. A `Value` is untyped until the method reads it, and Qt's
  `object_invoke` matches by names or count first, too.
- Changing how a QObject's methods are chosen.

## Prior art

### The MCP specification

- The [current specification's tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)
  describe a tool's arguments with JSON Schema in `inputSchema`, where `required` lists
  those that must be given and the rest may be left out. *Not used here:* `object_invoke`
  is one tool, and an application's methods have no schema of their own in MCP; but it is
  the habit an agent brings, that some arguments are optional. (The revision is the one
  Sonde's servers announce, `2026-07-28`; its page wasn't fetched for this design.)
- The SEPs surveyed in `docs/research/mcp-seps-2026-12.md` have nothing for calling an
  application's own methods. *Not applicable.*

### Elsewhere

- **moc and default arguments:** for `void f(int a, int b = 0)`, moc emits `f(int,int)`
  and a clone `f(int)`, marked `QMetaMethod::Cloned`, and `QMetaObject::invokeMethod`
  picks by the arguments given. *Used* (D1 A): Sonde already handles Qt's clones this way.
- **C++ overloading,** of which default arguments are a shorthand. *Used as the model.*
- **[JSON-RPC 2.0](https://www.jsonrpc.org/specification), 4.2:** by-name parameters, where
  a missing one "MAY" be an error. *Used, as in 0164:* names match exactly.
- **Python's default arguments, and Protocol Buffers' fields,** which are all optional with
  a zero default. *Not suitable* (D1 C): a default the callback can't tell from a value
  given turns a left-out argument into a silent zero.

## Decisions

### D1. How a method's arguments are left out

- **A (recommended): methods of one name are overloads.** `object_invoke` calls the one
  whose argument names are exactly those given, or, in order, the one with as many. An
  optional argument is an overload without it, as moc makes one for a default argument.
  No new API: Mote's two `clear`s work as Mote first wrote them, and each callback knows
  what it was given by which one is called.
- B: `PortMethod` gains `optional`, the names that may be left out; the callback's `Values`
  lacks them. One method in the listing, but a second way to say what overloads say, and
  an addition to the public API.
- C: a default `Value` for each argument. The callback always gets every argument, so it
  can't tell "left out" from "given as the default"; an addition to the API too.

*Decided (2026-12-31):* A, as recommended.

### D2. Two methods that can't be told apart

Two methods of one name with the same argument names can't be told apart by name or by
count. Two with the same count and different names can be told apart by name, but not in
order.

- **A (recommended): warn when the object is added, and refuse an ambiguous call.**
  `addObject` writes `Sonde: port object 'world_debug' has two methods clear(chunks_x,
  chunks_y)`, a `qWarning` as Sonde's other warnings. A call that fits more than one
  answers with an error naming them, and, for a call in order, says to give the arguments
  by name.
- B: refuse the object in `addObject`. `addObject` has no way to fail but an exception, and
  dropping an object over one method hides the rest of it.
- C: the first wins, as now, with the warning only. A call still reaches the wrong method
  silently.

*Decided (2026-12-31):* A, as recommended.

## Design

Assuming the recommendations:

- `PortState::invokeObject` collects every method of the name. By name, it calls the one
  whose `arguments` are exactly the names given; in order, the one with as many arguments as
  given. If one fits, it is called as now; the rest is unchanged, `callForValues` included.
- None fits: the error names each overload, as for a QObject's: "No overload of 'clear'
  takes chunks_x. Candidates: clear(), clear(chunks_x, chunks_y)". With one method of the
  name, the error stays as it is now ("clear takes chunks_x, chunks_y: 'chunks_y' is
  missing"), which says more.
- More than one fits: "'move' is ambiguous: move(x, y) and move(dx, dy) both take 2
  arguments; give them by name". Two with the same names are ambiguous either way.
- `ThreadPort::addObject` warns about each pair of methods with one name and the same
  argument names. It is called on the port's thread, where `qWarning` is safe.
- `object_inspect` lists each overload already, one a line; no change.
- The header's comment on `PortMethod` and the extending guide say that methods of one
  name are overloads, with Mote's `clear` as the example.

### Tests

In `tests/core/test_threadports.cpp`: two `clear`s, called with no arguments, by name and in
order, each reaching its own callback; a call that fits neither, naming both; two methods
with the same count and different names, called in order (refused) and by name (called);
two with the same names, warned about at `addObject` (a message handler catches it) and
refused at the call.

## Alternatives considered

D1 B and C, and D2 B and C, above.

## Implementation notes

"Make a port's methods of one name overloads (0177)" (2026-12-31): as designed. The
warning is in `ThreadPort::addObject`, before the object is handed to the port's state; it
reads "Sonde: port object 'world_debug' has two methods same(a): object_invoke refuses
them". With one method of the name, the errors are those of 0164, which name the missing
argument.

## Open questions

None.

## References

- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md)
  (2026-12-30), and Sonde's [rough edges](../rough-edges.md).
- `PortState::invokeObject` and `wrongNames` in `src/core/threadport.cpp`;
  `PortMethod` in `src/core/sonde/threadport.h`.
- [Calling methods](../guide/tools.md) in the tools guide, and
  [extending.md](../guide/extending.md) on a port object's `methods`.
