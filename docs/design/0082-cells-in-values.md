# 0082: Cells in values: `QModelIndex` as a cell

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Implement five fixes from the tour's trial run (0082-0086)" (2026-12-09) |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-13 |
| **Related** | [0037](0037-reading-big-applications.md) (`object_invoke` takes a cell), [0021](0021-signal-traces.md) (signal traces), [0059](0059-objects-on-worker-threads.md) (reading on the object's thread), [0076](0076-the-tour-with-an-agent-as-the-user.md) (the tour trial run) |

## Summary

A `QModelIndex` in a value Sonde reports reads `"<QModelIndex>"`. This happens in a
signal's arguments, a property and a method's return value. The agent learns that a cell
was involved, but not which one. This document writes an index as the cell that
`object_invoke` already accepts (0037): `{"row": 3, "column": 0, "parent": [2]}`, plus the
model it belongs to. An agent can then read the cell with `model_read`, or pass it back
to a method. A `QItemSelection` becomes a list of such ranges.

## Motivation

The tour's trial run (0076) found it: in a signal trace of a view,
`clicked(<QModelIndex>)` doesn't say what was clicked. Model and view signals are full
of indexes: `clicked`, `activated`, `currentChanged`, `dataChanged`,
`rowsInserted(parent, first, last)`. So are properties such as a QML view's `rootIndex`
or a selection model's `currentIndex`. In all of them the index is the information.

Goals:

- An index reads as a cell an agent can use with `model_read` or `object_invoke` as it
  is.
- It is safe: an index converted after its model changed must not crash the
  application.

Non-goals:

- **The cell's text.** That would call `data()` during every emission. Ask `model_read`
  for the row (decision 3).
- **Reading JSON back into an index** anywhere but `object_invoke`, which already does
  it.

## The MCP specification

Not relevant: this is the value inside `structuredContent`, which may be any JSON
([SEP-2106](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2106)).
Nothing in MCP describes how a tool encodes an application's values.

## Design

### 1. An index is a cell

`variantToJson()` writes a valid `QModelIndex` or `QPersistentModelIndex` as:

```json
{"row": 3, "column": 0, "parent": [2], "model": "@0x6000012a4c0 PartsModel#parts"}
```

- **`row` and `column`** are always given.
- **`parent`** is the row path from the top level, as `model_read` and `object_invoke`
  take it. It is left out for a top-level cell.
- **`model`** is the model's id, as an object is written anywhere else. With a proxy
  model, it says whether the row is the proxy's or the source's, which is a common
  confusion. `object_invoke` ignores the key, so the whole object can be passed back.
- **An invalid index** is `null`: no cell.

A `QItemSelection` (from `selectionChanged`) is a list of ranges:

```json
[{"top": 2, "left": 0, "bottom": 5, "right": 3, "parent": [1], "model": "@0x..."}]
```

A selection has at most 50 ranges. A longer one gives the first 50 and
`{"more": <count>}`. A single `QItemSelectionRange` is written as one range.

### 2. Converted when it is captured

A `QModelIndex` holds a pointer into its model. Computing its parent path calls the
model. A stale index, from before rows were removed, can make that call read freed
memory.

- **Signal arguments** are copied when the signal is emitted and turned into JSON later
  (`SignalCapture::arguments()`). An index argument is converted at the copy, on the
  emitting thread, while the model is as the signal describes it. This is the same as the
  QObject pointer arguments, which are already guarded there. The copy keeps the JSON
  (as a `QVariant` holding a `QJsonValue`), and its later conversion passes it through.
- **Properties and return values** are already converted at once, on the object's
  thread (0059).
- **A `QPersistentModelIndex`** is safe to keep, but it is converted at capture too, so
  it shows the cell at the time of the emission.

The path walks up `parent()` at most 64 levels, so a model whose `parent()` loops
still ends. A deeper index gives the path up to there and
`"truncated": true`.

### 3. Where it shows

Everywhere `variantToJson()` is used: `signal_watch` and `signal_trace_*` arguments,
`object_inspect` properties, `object_invoke` return values, `state_snapshot`,
`state_record`, `qml_eval` results, and the `signals` events. The text form is the same
JSON, compact.

### 4. Compatibility

`variantToJson()` is public (`<sonde/objecttree.h>`). An index used to be the string
`"<QModelIndex>"`, and is now an object. Nothing could have relied on the old string
except to notice it. Its documentation names the new form. It goes in the changelog
under "Changed".

### Tests

- `tests/core`: a flat model, a tree model (`parent` path), a proxy model (`model` is the
  proxy's), an invalid index, a selection of three ranges, one of 60.
- A signal argument captured, the rows removed, then the trace read: the cell is the one
  at emission, and nothing crashes (run under ASan in the sanitizer job).
- `object_invoke` with the JSON an index was written as, passed back as it is.
- The tour's chapter that traces a view shows a cell in its walkthrough output.

## Alternatives considered

- **Keep `"<QModelIndex>"` and tell the agent to look up `currentIndex`:** an extra call
  each time, and it doesn't work for `dataChanged` or `rowsInserted`.
- **Add the cell's display text:** the most readable, but it calls `data()` on every
  emission, and can re-enter a model during its own signal (decision 3).
- **Convert later, using `QPersistentModelIndex` copies:** safe, but the cell would be
  where the row is when the trace is read, not where it was when the signal came. That
  is wrong for a trace.

## Decisions

Each with a recommendation first. All recommendations were accepted on 2026-12-09.

### 1. The shape

- **Recommended: the cell `object_invoke` takes, plus `model`.** One shape to learn, and
  it works in both directions.
- *A string* (`"(3, 0) in [2]"`): shorter in a trace line, but the agent has to rewrite
  it before using it.

### 2. Including the model

- **Recommended: always.** It costs about 40 characters, and the proxy-versus-source
  confusion is common.
- *Only when it differs from the signal's sender:* shorter, but the agent can't tell
  "same model" from "left out".

### 3. Display text

- **Recommended: no.** It costs a `data()` call in every emission and can re-enter a
  model during its own signal. `model_read` gives the row's text on demand.
- *Yes, for the display role only:* readable traces, at that cost.

### 4. Selections

- **Recommended: yes, as ranges, at most 50.** `selectionChanged` is the other signal
  every view emits.
- *Indexes only:* a selection stays `"<QItemSelection>"`.

## Implementation notes

Implemented on 2026-12-09, in `src/core/objecttree.cpp` (`modelValueToJson()` and the
cell and range helpers) and `src/core/signaltools.cpp` (`SignalCapture::arguments()`).

- **`model` is the bare id** (`"@0x6000012a4c0"`), as `object` is in an event's data,
  not the brief description the example above shows. `object_inspect` describes it.
- **A signal's cells are converted as it is captured,** on the emitting thread, and kept
  as a JSON value in the captured arguments. `variantToJson()` passes a `QJsonValue`
  through, so the conversion isn't done twice.
- **Tested** in `tests/gui/test_models.cpp`: an index and a proxy's index, 60 ranges
  (50 written, then `{"more": 10}`), and a `rowsInserted` parent that still names the
  row of the emission after those rows were removed.

## References

- `src/core/objecttree.cpp` (`placeholderFor()`, `toJson()`), `src/core/modelargs.cpp`
  (the cell form)
- `src/core/signaltools.cpp` (`SignalCapture::arguments()`)
- `src/core/sonde/objecttree.h` (`variantToJson()`)
- [tools.md](../guide/tools.md) (signals, `object_invoke`)
