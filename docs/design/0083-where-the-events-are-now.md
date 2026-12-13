# 0083: Where the events are now: `event_read` with `limit` 0

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Implement five fixes from the tour's trial run (0082-0086)" (2026-12-09) |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-13 |
| **Related** | [0005](0005-events.md) (events), [0075](0075-the-events-extension.md) (the Events extension, cursors), [0076](0076-the-tour-with-an-agent-as-the-user.md) (the tour trial run), [0080](0080-what-a-stall-was.md) (stall events) |

## Summary

Before it acts, an agent notes the buffer's `lastSequence`, so that afterwards it can
wait for what its action caused (`event_wait` with `sinceSequence`). The guides tell it
to call `event_read` for that. But `event_read` returns at least one event, and the
newest one can be a stall of over 100 KB. This document lets `event_read` take `limit` 0:
no events, only `lastSequence` and the buffer's range. The guides then use that call.

## Motivation

- **The tour's trial run (0076)** found that TOUR.md's own advice, `event_read
  {"limit": 1}` for the `lastSequence`, returned a 131 KB stall event. `limit` is
  clamped to 1..2000, so 0 silently means 1.
- **The tour now uses `event_wait {"timeoutMs": 0}`.** It answers at once with the
  `lastSequence` and no events. It works, but it is a wait used to not wait. An agent
  reading the tool list wouldn't guess it, and `tools.md` still says `event_read`.
- **Every agent does this,** in the guide's "typical session" (`tools.md`, step 3), so
  the cheapest way should also be the obvious one.

Non-goals: a cursor for the agent. 0075's cursors are for MCP clients that speak the
Events extension. An agent calling tools uses sequence numbers.

## The MCP specification

- **The Events extension** ([SEP-3415](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3415),
  implemented in 0075): `events/poll` with a `null` cursor means "from now", and its result
  carries the cursor to resume from. That is the same idea at the protocol level.
  *Used as the model:* `limit` 0 is the tool's "from now". It isn't a substitute, since
  an agent can't send `events/poll`, only call tools.
- Nothing else in the specification covers a tool's paging arguments.

## Design

- **`event_read` accepts `limit` 0.** It returns `count` 0, no events, `more`, and
  `lastSequence`, the newest sequence in the buffer. With a filter, `lastSequence` is
  still the buffer's newest, so `sinceSequence` starts after everything already there.
  `more` says whether any buffered event matches the filter. The message is "the buffer
  holds #first..#last".
- **`limit` below 0** is an error, not clamped. A limit over 2000 is still clamped to 2000.
- **The description** of `limit` becomes "Most events to return; 0 for none, only
  `lastSequence`." That is about 6 more tokens in the tool list, inside the budget.
- **`event_wait {"timeoutMs": 0}`** keeps working as it does.
- **The guides:** `tools.md`'s typical session and TOUR.md chapter 6 use `event_read {"limit": 0}`. The
  `event_wait` description says "from `event_read` with `limit` 0, or another tool's
  reply". The tour's walkthrough output is run again, not edited.

### Compatibility

`limit` 0 used to mean 1. A caller that sent 0 and used the event it got back now gets
none. That is unlikely, since 0 isn't a sensible way to ask for one event, but it is a
change in a tool's argument. It goes in the changelog under "Changed". Negative values
used to mean 1 and are now an error. For the same reason, that is listed too.

### Tests

- `tests/core`: `limit` 0 with and without a filter, and on an empty buffer
  (`lastSequence` 0). `limit` -1 is an error.
- The smoke sweep calls `event_read {"limit": 0}`.
- `test_catalogue.cpp`'s budget still passes.

## Alternatives considered

- **Only document `event_wait {"timeoutMs": 0}`:** no code, but it reads as a mistake,
  and `event_read` stays the obvious call that costs 100 KB.
- **`lastSequence` in every reply** (`input_*`, `object_set`): the agent has it without
  asking. But the number it needs is the one *before* acting, and a reply comes after.
  Changing every reply is a bigger change than this.
- **A separate tool** (`event_cursor`): clear, but one more tool in the list, for one
  number.

## Decisions

Each with a recommendation first. All recommendations were accepted on 2026-12-09.

### 1. How to ask

- **Recommended: `event_read` with `limit` 0.** No new tool, a few tokens, and it is the
  tool the guides already name.
- *A new tool:* see Alternatives.
- *Documentation only:* see Alternatives.

### 2. `lastSequence` under a filter

- **Recommended: the buffer's newest, whatever the filter.** That is where the agent
  wants to start waiting from.
- *The newest matching event,* as `event_read` gives with a `limit` above 0: consistent
  with that, but the agent would then wait from an older point and see events that came
  before its action.

### 3. Negative limits

- **Recommended: an error.** Today -5 silently means 1.
- *Keep clamping to 0:* quieter, but it hides a mistake in the call.

## Implementation notes

Implemented on 2026-12-09, in `src/core/events.cpp` (`readLimitArgument()`, `eventsRead`).

- **The tool list's budget:** the longer `limit` and `event_wait` descriptions put the
  list 39 bytes over `test_catalogue.cpp`'s limit. `event_read`'s own description was
  shortened ("Read buffered events, newest last: ..."), with nothing it said left out.
- **The tour** (`examples/tour/tour.js` and `TOUR.md`, chapter 6) uses
  `event_read {"limit": 0}` where it used `event_wait {"timeoutMs": 0}`.

## References

- `src/core/events.cpp` (`limitArgument()`, `ServerPrivate::eventsRead()`)
- [tools.md](../guide/tools.md) (the typical session), `examples/tour/TOUR.md` (chapter 6)
