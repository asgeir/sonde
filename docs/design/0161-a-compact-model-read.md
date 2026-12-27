# 0161: A compact model_read

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Read a table compactly with model_read (0161)" (2026-12-27) |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Related** | [0040](0040-what-the-model-sees.md) (what the model sees of a structured result), [0087](0087-roles-a-row-repeats.md) (roles a row repeats), [0101](0101-item-views-without-a-model.md) (rows without a model), [0027](0027-tool-names-and-token-cost.md) (the tool list's cost), [rough edges](../rough-edges.md#open) (2026-12-27) |

## Summary

`model_read` gives each cell as an object of its roles, `{"display": "…"}`, even when only
the display text was read, which is every row of a port object, a row provider or an
accessible view, and any read with `"roles": ["display"]`. This design adds `"compact":
true`, which gives each cell as its display text alone: `"cells": ["Pump 3", "42"]`.

## Motivation

From Mote's rough edges (2026-12-27): reading `pixel_bodies`, a port object's table, from
the command line, each cell came back as `{"display": "…"}` inside each row's `"cells"`,
and it took a Python one-liner to make a table of it. `sonde call --json` already prints
only the JSON (the guide now shows it with `jq`), but the cells stay verbose.

It isn't only scripts that pay. The structured result is what the agent reads, as JSON
text ([0040](0040-what-the-model-sees.md)), so each cell's `{"display": }` costs the
agent tokens. A row of plain-server's `clients`, 2 columns, is 66 characters of compact
JSON, and 42 without the wrapping: 36% of it is the wrapping. A row of 10 short numbers,
as in Mote's `pixel_bodies`, is 203 characters, and 83 without: 59%.

## Prior art

### The MCP specification

- [Tools, structured content, revision 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/server/tools#structured-content):
  a tool that returns `structuredContent` should also return it serialized in a text
  block, which Sonde does with its `$message` first (0040). The shape of the content is
  the tool's. *Used* as it is: a compact cell is a different shape of the same content.
  `model_read` declares no `outputSchema`, so nothing there changes.
- [SEP-2106](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2106),
  full JSON Schema 2020-12 in tool schemas (Final, in the survey): any JSON in
  `structuredContent`. *Not relevant*: nothing here needs a schema keyword.
- The survey in `docs/research/mcp-seps-2026-12.md` lists no SEP on tabular results or on
  a client asking for a smaller result. Nothing more to use.

### Other tools

- CSV and TSV, and `jq -c '.rows[].cells'`: a row is a list of values, with the headers
  once. *Used* for the shape: the headers stay in `"headers"`, once.
- Sonde's own `mark_read` gives each mark as an array, `[ns, name, id, thread]`, for the
  same reason: there are many, and the keys would repeat in each.

## Decisions

### D1. What a compact row is

- **A (recommended): its cells as strings, the rest of the row as now:**
  `{"row": 3, "cells": ["Pump 3", "42"], "selected": true}`. A row keeps its number,
  which `find` needs since the rows it gives aren't consecutive, and what a click needs:
  `centre`, `rect`, `selected`, `current`, `children`, `expanded`, and a port row's `data`.
  Only the wrapping of each cell goes.
- B: each row a bare array, `["Pump 3", "42"]`, with the first row's number once. The
  smallest, but it loses the row numbers of a `find`, and where to click; an agent would
  read the table twice, compact for the values and in full for the rest.

*Decided (2026-12-27):* A, as recommended.

### D2. When cells are compact

- **A (recommended): when asked, with `"compact": true`.** It reads the display text
  only, as `"roles": ["display"]` does, so `compact` with another role fails, saying so.
  Without it, the output is as now, so every script, walkthrough and test that reads
  `cells[i].display` keeps working: 1.x doesn't change a tool's output under its callers.
  The property's description costs a few tokens in the tool list, within its budget
  (`test_catalogue.cpp`).
- B: compact whenever only the display text is read: a port object's or provider's rows,
  an accessible view's, and `"roles": ["display"]`. No argument, and the agent saves the
  tokens without asking, but a script that reads `cells[0].display` from a port object's
  table today breaks, and a cell's shape would depend on where its rows came from.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

```text
$ sonde --local ps-server model_read '{"object":"clients","compact":true}' --json
{"$message":"…: 1 row(s) x 2 column(s).","columnCount":2,"headers":["Peer","Commands"],
 "rows":[{"cells":["127.0.0.1:55749","81"],"row":0}],…}
```

- `model_read` gains `compact` (boolean): "Each cell as its display text." Both
  implementations take it: `src/gui/modeltools.cpp` for item models, and
  `src/core/tablerows.cpp` for port objects, providers and accessible views.
- With `compact`, `rowCells()` and `rowJson()` append each cell's display text, a string,
  instead of an object; the repeated-roles note (0087) has nothing to say. The value
  budget (0092) cuts a long cell as it cuts a long display text now.
- `compact` with `roles` other than `["display"]` fails: "compact reads only the display
  text: leave out roles, or compact".
- [without-qt.md](../guide/without-qt.md) shows it on a port object's table, its `jq`
  example becoming `.rows[].cells`, without `map(.display)`; `model_read`'s row in
  [tools.md](../guide/tools.md) names it.

### Tests

- A port object's table, a Qt item model, and an accessible view, each read with
  `compact`: cells are strings, rows keep `row`, `selected` and `centre`.
- `compact` with `"roles": ["toolTip"]` fails, saying why.
- Without `compact`, the existing tests pass unchanged.
- `test_catalogue.cpp`'s token budget, with the new property.

## Alternatives considered

D1 B and D2 B, above. A `sonde` option that prints a table as TSV was also considered: it
helps a script, but not the agent, which reads the tool's result, not `sonde`'s output.

## Implementation notes

All in "Read a table compactly with model_read (0161)" (2026-12-27).

- **The tool list grew past its budget.** D2 expected `compact` to fit within it. With
  the description cut to "Each cell as its display text.", the list was 23,970 bytes, 70
  over its 23,900: the property's name, type and description alone are about that. Rather
  than reword descriptions earlier designs measured, `test_catalogue.cpp`'s limit is
  24,000, with the reason beside it, as 0134 raised it.
- An item model's cell with no display text is `""` when compact, where the full form
  leaves the role out of the cell's object.
- Tried on plain-server, running: `model_read '{"object":"clients","compact":true}'
  --json | jq -c '.rows[].cells'` gives `["127.0.0.1:51968","83"]`, as without-qt.md now
  shows; with `"roles": ["toolTip"]` it fails, saying why.
- Checked by `ModelTest.CompactCellsAreTheirDisplayText` (an item model, with `find`, and
  the error with `roles`), `ItemViewTest.AViewWithoutAModelIsReadThroughAccessibility` (a
  row keeps `centre` and `selected`) and `ThreadPortTest`'s rows test (a port row keeps
  its `data`).
- **An item model's cells were not always strings,** as D1 says: a number in the display
  role came out as a number. They are now its text, `"42"`, and a list or a map its JSON
  ("Fix what the 1.28.0 review found" (2026-12-27)).

## Open questions

None yet.

## References

- Mote's rough edges, 2026-12-27:
  <https://github.com/asgeir/mote/blob/main/docs/rough-edges.md>
- [Sonde's rough edges](../rough-edges.md#open), 2026-12-27.
