# 0166: Marks lost and marks overwritten

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Tell marks lost from marks overwritten (0166)" (2026-12-27) |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Updates** | [0068](0068-sonde-in-code-that-isnt-qt.md) (timing marks: what the reader calls lost) |
| **Related** | [0062](0062-threads-without-an-event-loop.md) (thread ports) |

## Summary

Each thread keeps its latest timing marks in a ring, 8192 by default. `mark_read` says how
many marks were "lost: overwritten before they were read", and `sonde marks` tells the user
to "raise Sonde::setMarkCapacity()". But it counts every mark overwritten since the
application started, including those overwritten long before anyone began to read. A
reader that starts reading, as `sonde marks --for` does, is told of thousands of losses
that never happened. This design counts as lost only marks that went while a reader was
reading, says plainly that the rings keep the latest marks, and lets the capacity be set
without a rebuild.

## Motivation

Mote, a game sandbox that embeds Sonde, wrote in its rough edges (2026-12-27): `sonde
marks --legs tick.start,tick.grid_done --for 3 local:mote-sandbox-<instance>` reported
"lost 13136 marks before they were read: raise Sonde::setMarkCapacity()", with two marks a
tick and two a frame at 120 Hz. It asked for a larger default, or a capacity in
`.sonde/config.json`.

At those rates a thread takes about 500 marks a second. `--for` reads every 200 ms, about
100 marks a read, far under 8192, so nothing should be lost. Reproduced on stream-player
(2026-12-27), whose decoder threads take about 140 marks a second each:

- After its rings had wrapped, `sonde marks local:marks-loss --legs decode.start,decode.done
  --for 1` matched 166 pairs, and said "local:marks-loss lost 1841 marks before they were
  read". None was lost while it read.
- `mark_read {"names": [""]}`, a first read that reads nothing, said "2058 were lost:
  overwritten before they were read".

The cause is in `markRead()` (`src/core/marktools.cpp`): `lost = next - after - read`.
With `after` 0, a first read, everything before the oldest mark still kept counts as lost.
`sonde marks --for` begins with such a read (`skipExisting()` in `tools/cli/marks.cpp`), to
move its cursor past the marks taken before it, and adds what it says to the losses.

So the advice was wrong: raising the capacity only delays the report, and Mote would have
been told the same after a longer run.

### Goals

- "Lost" means a mark that went between two reads of one reader: data a measurement lacks.
- A read from the start says that the rings keep only the latest marks, without calling the
  older ones lost.
- The capacity can be set without changing the application's code.

### Non-goals

- A different ring, or a ring that grows: 0068 chose fixed rings that never wait.
- Losses counted for each thread apart: the numbering is global.

## Prior art

### The MCP specification

- The [current specification](https://modelcontextprotocol.io/specification/2025-11-25)
  and the SEPs in `docs/research/mcp-seps-2026-12.md`: the events work describes a
  buffer with a cursor, and `truncated` when the cursor has fallen out of it. *Used:* that
  is this design's "lost", a cursor that fell behind; a first read has no cursor to fall
  behind.

### Other prior art

- [LTTng](https://github.com/lttng/lttng-docs/blob/master/2.13/lttng-docs-2.13.txt)'s
  channels have a discard mode, which drops new records and counts them, and an overwrite
  mode, "flight recorder mode", which keeps "a fixed amount of the latest data". *Used:*
  Sonde's rings are flight recorders; what they overwrote before a reader came is their
  design, not a loss.
- [Perfetto](https://perfetto.dev/docs/concepts/buffers) records overwrites in a ring
  buffer as `chunks_overwritten`, with severity "info", and treats an overwrite as data
  loss only when streaming a long trace, where the reader fell behind. *Used:* the same
  split, overwritten as information, lost when a reader fell behind.

## Decisions

### D1. What `mark_read` calls lost

- **A (recommended): only marks after a cursor the reader had.** With `after` above 0, and
  not from an earlier run, marks between `after` and the oldest kept are `lost`. A read with
  `after` 0 reports them as `overwritten` instead, with "the rings keep each thread's latest
  marks; N older ones were overwritten". `sonde marks` says nothing of the overwritten ones
  with `--for`, whose first read only moves the cursor, and says without `--for` that the
  older ones were overwritten.
- B: keep `lost` as it is, and have `sonde marks` ignore what its first read reports.
  Fixes the command, but an agent calling `mark_read` is still told to raise the capacity.
- C: drop the count. Simplest, but a reader that fell behind could no longer tell.

*Decided (2026-12-27):* A, as recommended.

### D2. The default capacity

- **A (recommended): keep 8192 a thread.** Once D1 counts only real losses, `--for` loses
  marks only above about 40,000 a second on one thread. A slot is 104 bytes, so a ring is
  about 830 KB, and an application with 30 marking threads already keeps 25 MB.
- B: 65,536, as 0068 first proposed for one ring. About 6.6 MB a thread: a reader without
  `--for` sees eight times further back, at a cost every application pays.

*Decided (2026-12-27):* A, as recommended.

### D3. Setting the capacity without a rebuild

- **A (recommended): `SONDE_MARK_CAPACITY`,** an environment variable read at the first
  mark, used unless the application called `setMarkCapacity()`. `.sonde/config.json`'s
  `env` then sets it for `sonde start`, with no key of its own, as it does `SONDE_LOCAL`.
- B: a key in `.sonde/config.json`. Only the `sonde` command reads that file, so it would
  pass the value on as the variable anyway, and an application started otherwise couldn't
  use it.
- C: none: `setMarkCapacity()` only. Mote would need a rebuild to see further back.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

**`mark_read`** counts `lost` as now, but only when `after` is above 0 and the read didn't
start over (`restarted`). A read with `after` 0 puts the same count in `overwritten`, and
its message ends "The rings keep each thread's latest marks (8192 by default); N older
ones were overwritten." A later read that falls behind says, as now, "N were lost:
overwritten before they were read", and adds "read more often, or raise
SONDE_MARK_CAPACITY".

**`sonde marks`:**

- With `--for`, the first read moves the cursor and reports nothing; marks lost after it
  are reported as now: "lost N marks while reading: raise SONDE_MARK_CAPACITY".
- Without `--for`, it reads what the rings keep, and says "N older marks were overwritten:
  the rings keep each thread's latest; use --for to read every mark from now on" when there
  were some.

**`SONDE_MARK_CAPACITY`**, a whole number of marks for each thread, at least 64, is read
once, at the process's first mark, when the first ring is made. A call to
`setMarkCapacity()` overrides it, before or after. A value that isn't a number, or is
below 64, is ignored, with a warning on stderr.

The guide for marks (extending.md) and `sonde marks --help` say both: that the rings keep
the latest marks, and how to keep more.

## Implementation notes

All of it is in "Tell marks lost from marks overwritten (0166)" (2026-12-27).

- **`marks.cpp` stays without Qt.** It reads `SONDE_MARK_CAPACITY` with `std::getenv`, and
  warns on stderr, not through `qWarning()`: Qt's `slots` macro breaks the ring's `slots`
  member, and the file is compiled for code without Qt in mind. The value is parsed by
  `Detail::markCapacityFrom()`, which the unit tests check; the variable itself, read once
  at the process's first ring, was checked on stream-player, since a unit test's process
  may have marked before.
- **A read that started over** (`restarted`, a cursor from an earlier run) reads from the
  start, and so reports `overwritten`, not `lost`.

## References

- Mote's rough edges, "Sonde: the mark buffer overflows within seconds in a game"
  (2026-12-27).
- [0068](0068-sonde-in-code-that-isnt-qt.md): timing marks and their rings.
