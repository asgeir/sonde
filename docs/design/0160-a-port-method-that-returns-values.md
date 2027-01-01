# 0160: A port method that returns values

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Let a port method return values (0160)" (2026-12-27) |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Updated by** | [0192](0192-what-a-ports-values-and-methods-can-say.md) (what a port's values and methods can say) |
| **Related** | [0102](0102-what-the-non-qt-api-lacks.md) (a port object's methods), [0068](0068-sonde-in-code-that-isnt-qt.md) (Sonde in code that isn't Qt), [rough edges](../rough-edges.md#open) (2026-12-27) |

## Summary

A `PortMethod` returns one `Value`: a bool, a number, a string or nothing. A method with a
result and a reason, such as "false, because main.lua has an error on line 45", can't
return both, so it throws, and the agent reads an error where there was an answer. This
design lets a method return `Values`, a map, as a property's `read` does, and shows it in
`object_invoke` as a Qt method's `QVariantMap` is shown.

## Motivation

Mote's design 0006 (D10) has `lua.reload` return false and the error. With one `Value`, a
failed reload throws instead, and the agent sees
`reload threw: reloading main.lua: main.lua:45: '=' expected near 'is'`
(Mote's rough edges, 2026-12-27). That works for a failure, but a method with a result
and something more can't say both: `spawn` with the body's id and a warning that it was
clamped to the world, `step` with the tick reached and the bodies that slept.

A Qt application has this already: a `Q_INVOKABLE` returning a `QVariantMap` shows in
`object_invoke` as `Invoked reload -> {"error": "…", "ok": false}`.

## Prior art

### The MCP specification

- [Tools, structured content, revision 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/server/tools#structured-content):
  a tool's result may carry `structuredContent`, a JSON object, described by the tool's
  `outputSchema`. *Not used* here: `object_invoke` answers in text for a Qt method too, and
  its result's shape depends on the method, which a schema of the tool can't say. Giving
  `object_invoke` structured content, for Qt and port methods alike, would be a design of
  its own.
- [Tools, error handling](https://modelcontextprotocol.io/specification/2025-11-25/server/tools#error-handling):
  an error in running a tool is a result with `isError`. *Used* as it is: a method that
  throws still fails the call. Values are for answers, such as "not reloaded, because",
  which aren't errors of the tool.
- The survey in `docs/research/mcp-seps-2026-12.md` lists no SEP on the shape of a tool's
  result beyond structured content. Nothing more to use.

### Sonde itself

- `PortObject::read` already returns `Values`, and `object_inspect` shows them.
- `object_invoke` shows a Qt method's `QVariantMap` result through `echoText()` as JSON,
  cut to the value budget (designs 0092, 0094). `Detail::toVariant()` turns a `Value`
  into a `QVariant`; a `Values` becomes a `QVariantMap` the same way.

## Decisions

### D1. How a method returns values

- **A (recommended): a second function beside `call`,** `std::function<Values(const Values
  &arguments)> callForValues`. A method sets one of them; if it sets both, Sonde calls
  `callForValues`. Nothing that compiles now changes meaning, as 1.x needs.
- B: let `Value` hold `Values`, so `call` can return a map. One function, but `Value` is
  a `std::variant` users may `std::visit`: a new alternative breaks a visitor without a
  catch-all, so it isn't source compatible. It also makes `Value` recursive everywhere,
  in properties and rows too.
- C: change `call` to return a new `Result` type, made from a `Value` or from `Values`.
  Most lambdas still compile, since `std::function` converts their result, but the
  member's type changes, which code that names it (`decltype`, a function stored first
  as `std::function<Value(const Values &)>` and compared) sees. 1.x adds and deprecates;
  it doesn't change a member's type.

*Decided (2026-12-27):* A, as recommended.

### D2. How `object_invoke` shows them

- **A (recommended): as a Qt method's `QVariantMap` is shown,** after the arrow:
  `Invoked reload -> {"error": "main.lua:45: '=' expected near 'is'", "ok": false}`. The
  same code, `echoText()`, with the same budget and note when it is cut. Nothing changes
  in the tool, its description or its cost.
- B: as A, and also as structured content, `{"returned": {...}}`, for a script that reads
  `sonde call --json`. Useful, but then a Qt method's result should have it too, and it
  changes `object_invoke`'s output for every caller: a design of its own, which this one
  needn't wait for.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

```cpp
port.addObject({ "LuaState", "lua", [&] { return lua.values(); }, nullptr, nullptr,
                 { { "reload", {}, nullptr, [&](const Sonde::Values &) {
                       if (auto error = lua.reload())
                           return Sonde::Values{ { "ok", false }, { "error", *error } };
                       return Sonde::Values{ { "ok", true } };
                   } } } });
```

- `PortMethod` gains `callForValues`, after `call`, with a default of `{ }`, so aggregate
  initialisation that names three members still compiles.
- `PortState::invokeObject()` calls `callForValues` if it is set, else `call`, and keeps
  what it returned in `Invoked`, as `std::optional<Values>` beside `result`.
- `invokedText()` shows `Values` as a `QVariantMap`, through `echoText()`, as it shows a
  Qt method's map.
- The guide on port objects ([extending.md](../guide/extending.md#removing-tables-and-methods))
  says when to return values and when to throw: values for an answer, a throw for a call
  that couldn't run.

### Tests

- A port method with `callForValues` returns `{ok, error}`: `object_invoke`'s text ends with
  the map, as a Qt method's does; a method with both functions calls `callForValues`; one
  that throws from `callForValues` fails the call as `call` does.
- The existing tests of `call` keep passing unchanged.

## Alternatives considered

D1 B and C, and D2 B, above.

## Implementation notes

All in "Let a port method return values (0160)" (2026-12-27).

- `echoText()` writes compact JSON, so the reply is `Invoked reload ->
  {"error":"…","ok":false}`, without the spaces the Motivation shows; a Qt method's map
  shows the same.
- plain-server's `drop(peer)` returned a bare `false` for a peer that wasn't connected,
  since the example builds without exceptions too. It now uses `callForValues`, and says
  `{"dropped":false,"why":"no client is connected from 10.0.0.1:1"}`: tried through
  `object_invoke` on the running example, and shown in without-qt.md.
- Checked by `ThreadPortTest.APortMethodCanReturnValues`: the map in the reply, a method
  with both functions calling `callForValues`, and a throw from it failing the call.

## Open questions

None yet.

## References

- Mote's rough edges, 2026-12-27:
  <https://github.com/asgeir/mote/blob/main/docs/rough-edges.md>
- [Sonde's rough edges](../rough-edges.md#open), 2026-12-27.
