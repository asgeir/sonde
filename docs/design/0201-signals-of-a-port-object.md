# 0201: Signals of a port object

| | |
|---|---|
| **Status** | Accepted |
| **Created** | 2027-01-02 |
| **Updated** | 2027-01-02 |
| **Updates** | [0062](0062-threads-without-an-event-loop.md) ("Signals of a thread without Qt: it has none"), [0174](0174-a-port-request-that-takes-its-time.md) (D3, the result of a request answered before it finished) |
| **Related** | [0102](0102-what-the-non-qt-api-lacks.md) (`Sonde::log`), [0192](0192-what-a-ports-values-and-methods-can-say.md) (kinds), [0005](0005-events.md) (events) |

## Summary

A port object has values and methods but can't say that something happened. An agent
waits for one by polling its values with `state_wait`, which sees them only as of the
thread's last pump, and misses a change that comes and goes between two. This design
gives a port object signals, as a QObject has: declared with the object, emitted by the
application's code from any thread, watched with `signal_watch` and waited for with
`event_wait`, as the agent already does for a QObject. A port method answered before it
finished also reports its result when it finishes, instead of dropping it.

## Motivation

- **A value is a poor stand-in for an event.** A port object's values are read on its
  thread, at each pump, and the object tree shows the last read ("As of the thread's last
  pump: read there, never here", `src/core/threadport.cpp`). A game's `levelLoaded`, a
  decoder's `keyFrame` or a gRPC service's `callFailed` is a moment, not a state: a
  counter stands in for it, and the agent compares counts. A state that flips and flips
  back between two pumps isn't seen at all.
- **The refusal tells the agent to poll.** `signal_watch` on a port object answers "…
  which has no signals: wait for one of its values with state_wait" (`standin.cpp`,
  checked by `ThreadPortTest`). 0062 said so on purpose: "Signals of a thread without Qt:
  it has none."
- **A late result is lost.** A port method that runs past `blockedCallTimeout` is answered
  that it goes on, and its result is dropped (0174, D3). 0174 left an event for it to "a
  later design … if a method's return value turns out to matter"; with signals there is a
  place for it.
- **`Sonde::log` is half of it.** Code that isn't Qt can already log a line from any
  thread into the `log` events (0102), which `event_wait` can wait for by category or
  text. It has no values and no object, and an agent can't tell the application's moments
  from its log.

No field report asks for this yet; it came from reviewing what port objects lack, on
2027-01-02, after the question of whether a port could give its own events.

## Prior art

### The MCP specification

- **The Events extension**
  ([survey](../research/mcp-seps-2026-12.md#the-events-extension)), which Sonde serves
  ([0075](0075-the-events-extension.md)): named event types, a cursor, push or poll. *Used:* a port object's signals go
  into Sonde's event buffer as a QObject's do, so the extension delivers them with nothing
  added; no event type of their own.
- **Resource subscriptions** (`resources/subscribe`, `notifications/resources/updated`).
  A port object could be a resource that changes. *Not suitable:* it says that something
  changed, not what happened, and the agent would read the object again to find out.
- **Logging notifications.** Deprecated (SEP-2577), and not given to modern clients
  (0073). *Not suitable.*
- **Tasks** (SEP-2663, beta). A late result is what a task's result is for. *Watched,* as
  in 0174: D3 below is what a task would replace, once a client Sonde's users run polls
  tasks.

### Elsewhere

- **Qt's signals**, and Sonde's `signal_watch` of them: nothing is recorded until an
  agent watches one, and a watched emission is an event with its arguments. *Used:* the
  same model, tools and event, so an agent needs to learn nothing new.
- **Static tracepoints** (LTTng-UST, USDT probes, Perfetto's track events): declared in
  the program, nearly free while nobody listens. *Used:* a declared signal, and a check
  of one flag when it isn't watched.
- **Sonde's own `Sonde::log` and `Sonde::mark`** (0102, 0068). *Used:* `log`'s bounded
  queue from any thread, with a count of what was dropped. `mark` stays the one for a
  real-time thread.

## Decisions

### D1. What the application's code gives

- **A (recommended): signals of a port object.** The object declares them, with their
  arguments' names, as it declares methods; the code emits one by name with its values.
  `object_inspect` lists them, `signal_watch` watches one, and each emission while it is
  watched is an event in `signals`, as a QObject's. What an agent does with a QObject, it
  does with a port object.
- B: a free-standing event, `Sonde::event(category, message, values)`, into a source of
  its own, from any code, with no object. Simpler to call, but always recorded, tied to
  nothing the agent can inspect, and a second way to wait beside `signal_watch`.
- C: values on `Sonde::log` lines. The least new API, but the application's moments are
  then mixed with its log.

*Decided (2027-01-02):* A, as recommended.

### D2. Which thread may emit

- **A (recommended): any thread, in order per thread.** While the signal isn't watched,
  emitting costs a check of one flag. While it is, a short lock and a copy into a bounded
  queue, as `Sonde::log` does: at most 1000 wait to be read, and the next that gets
  through says how many were dropped. The event names the thread that emitted it. A
  real-time thread keeps to `Sonde::mark`.
- B: only the port's own thread. Matches where the object's functions run, but the code
  that knows a thing happened is often another thread's, such as a gRPC service's
  handler.

*Decided (2027-01-02):* A, as recommended.

### D3. How a signal is declared

- **A (recommended): a list on `PortObject`, as `methods`: each with its name, its
  arguments' names, and optionally their kinds (0192).** `signal_watch` refuses a name
  that isn't declared, and lists those that are; emitting an undeclared name is ignored,
  with one warning in the `log` events. The member can't be called `signals` or the
  function `emit`, which Qt defines as macros: `portSignals` and
  `ThreadPort::emitSignal()`.
- B: undeclared: any name may be emitted and watched. Less to write, but `object_inspect`
  can't show them and a misspelt watch waits for ever.

*Decided (2027-01-02):* A, as recommended.

### D4. The result of a method answered before it finished

0174 D3 dropped it. With D1 there is somewhere to put it.

- **A (recommended): a `finished` signal of the port object, always watched for that
  request.** When a request that was answered "still running" finishes, its result, or
  its error, is an event in `signals`: "sim_stats finished(step, 600 ticks) after 41.2
  s: …". The answer that it goes on names the `event_wait` call that waits for it.
- B: keep dropping it, as 0174 decided. A method's effect is in the object's values.
- C: a source of its own for late results. One more source for a rare case.

*Decided (2027-01-02):* A, as recommended.

## Design

```cpp
Sonde::PortObject level;
level.className = "Level";
level.name = "level";
level.read = [&] { return Sonde::Values{ { "name", current.name } }; };
level.portSignals = { { "loaded", { "name", "ms" } } };
const Sonde::PortObjectId id = port.addObject(std::move(level));
// ... on any thread, when it happens:
port.emitSignal(id, "loaded", { { "name", "caves" }, { "ms", 412 } });
```

- **`PortSignal`:** `name`, `arguments` (names, in order), `kinds` (optional, as a
  method's). `PortObject::portSignals` is a new member with a default, so code that fills
  a `PortObject` by name still compiles.
- **`ThreadPort::emitSignal(id, name, values)`:** from any thread. Unwatched: one atomic
  load. Watched: the values are copied into the port's queue and read into events as
  `Sonde::log`'s lines are. An unknown id is ignored, as a removed object's.
- **The tools.** `object_inspect` lists a port object's signals as `loaded(name, ms)`.
  `signal_watch` on one answers as for a QObject, with a watch id; `signal_unwatch` ends
  it. Its events are as a watched QObject signal's: category the signal's name; data
  `watch`, `object`, `signal`, `arguments` (in the declared order), and `thread`. The
  refusal "which has no signals" stays for a port object with none.
- **D4.** A request answered before it finished keeps its result until it finishes, then
  emits `finished` with `method`, `result` or `error`, and `ms`. The answer says: "… it
  goes on; event_wait {"sources": ["signals"], "contains": "finished(step"} waits for its
  result."
- **Not the signal tracer.** `signal_trace_start` traces a QObject's signals as Qt emits
  them; a port object's aren't in it.

### Documentation

extending.md's section on threads without an event loop: signals, with the example.
tools.md, "Which signals fired": a port object's. without-qt.md: a line beside
`Sonde::log`. The changelog, under Added.

### Tests

- A watched port signal emitted from the port's thread and from another comes as an
  event with its arguments in order, and the thread.
- An unwatched one records nothing; an undeclared one is ignored with one warning.
- More than 1000 waiting: the next says how many were dropped.
- `signal_watch` of an undeclared name lists the declared ones.
- A request answered "still running" emits `finished` with its result when it finishes.
- stream-player or the showcase emits one, and the smoke test waits for it.

## Alternatives considered

- **A QObject for each port object,** living on the main thread, with real signals,
  emitted by queued call. The application's code isn't Qt, and the object would be
  emitted from the wrong thread; the tools would need the same special case.
- **Values that record their changes,** a history of each read. Still as of each pump,
  and no names for what happened.

## Open questions

- Whether a `Snapshot`, for a thread that must never wait, needs signals: it can't take
  the lock. `Sonde::mark` serves it today.

## References

- `src/core/sonde/threadport.h` (`PortObject`, `ThreadPort`), `src/core/threadport.cpp`,
  `src/core/standin.cpp` (`hasNoSignals`), `src/core/signaltools.cpp` (the watched
  signal's event), `src/core/log.cpp` (the bounded queue), `src/core/introspectiontools.cpp`
  (the answer for a request that goes on)
