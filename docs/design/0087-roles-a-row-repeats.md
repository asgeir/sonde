# 0087: Roles a row repeats in every cell

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Say when model_read should read display only (0087)" (2026-12-09) |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-13 |
| **Related** | [0013](0013-models-state-and-layout.md) (`model_read`), [0040](0040-what-the-model-sees.md) (what the model sees), [0039](0039-testing-the-tool-list.md) (the tool-list test), [0072](0072-instructions-that-point-to-tools.md) (where this was found) |

## Summary

By default `model_read` reads each cell's `display` role and every role the model
defines itself (from `Qt::UserRole` up). Many table models answer those roles with the
row's data whatever the column, so every cell repeats the whole row: parts-bin's ten rows
come to 5.7 KB as the agent sees them (14.6 KB as `sonde` prints them), each quantity
written six times. On that reply Haiku picks the wrong row
in 6 of 7 runs. A compact reply would leave the repeats out, but the cells' fields are
`structuredContent`, which 1.x may add to and never take from. This document proposes
to measure compatible forms first, with the tool-list test, and to change the
default only if one of them fixes the misreading; the form that drops the repeats is
kept for 2.0 if none does.

## Motivation

### What was seen

The tool-list task `lowest-stock` (0039) asks which part has the fewest pieces. On
2026-12-09, re-run for 0072, Haiku answered "the 10 µF capacitor, 3" in 6 of 7 runs; the
right answer is the 7805 regulator, 2. The data was in the reply each time: the 7805 row
says `"quantity": 2` in all five of its cells, and its Qty cell's `display` is `2`. It
failed as often without the server's instructions, and on a build from before 0082, whose
`model_read` output is the same byte for byte apart from object ids. So the reply's form is
the likely cause, not anything that changed that day. The 13 of 13 passes of 0039's first
run, on 2026-12-03, were on an earlier Haiku 5.5 and Claude Code.

### What the reply is

`ItemsModel` in parts-bin defines five roles (`name`, `price`, `quantity`, `sku`, `value`)
for QML, and answers them in every column. One row:

```json
{"row": 6, "cells": [
  {"display": "IC-7805", "name": "7805 regulator", "price": 0.6, "quantity": 2, "sku": "IC-7805", "value": 1.2},
  {"display": "7805 regulator", "name": "7805 regulator", "price": 0.6, "quantity": 2, "sku": "IC-7805", "value": 1.2},
  {"display": 2, "name": "7805 regulator", "price": 0.6, "quantity": 2, "sku": "IC-7805", "value": 1.2},
  ...]}
```

`model_read` already sees this (`repeatedRoles()`), and its `$message` says: "Every cell
repeats its row's name, price, quantity, sku and value: give "roles": ["display"] (or the
roles you want) to leave them out." No agent in the runs did.

### What 1.x allows

[Stability](../guide/reference.md#stability): "New tools, optional arguments and
`structuredContent` fields may be added", text output may change. Claude Code shows the
model the structured part, not the text (0040), so the text alone can't make the reply
smaller, and leaving fields out of cells by default takes away what a repro script or
another program reading `cells[i].quantity` gets today.

## The MCP specification

Checked the current revision's tool results (`structuredContent`, `outputSchema`) and the
survey in [docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md). Nothing in
MCP targets the size or shape of a result's data:
[SEP-2106](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2106)
(full JSON Schema in `outputSchema`) lets a schema describe either form, and is not
relevant beyond that. 0074's limits on a response's size are unchanged.

## Design

### Phase 1: measure

Three forms, each behind a switch in the application's environment that only the
tool-list runner sets (`VERSIONS` in `run.py`, as version B of 0039 was), run on Haiku
with `lowest-stock`, five runs each, against today's form:

| Form | What changes | 1.x |
|---|---|---|
| **R, row roles** | Each row gains `"roles": {...}`, the roles every cell of it repeats, before `cells`; the cells stay as they are | Compatible: a field added |
| **D, description** | `roles`' description says the default reads every model role in every cell, and to give `["display"]` for a table | Compatible: descriptions may change |
| **C, compact** | The repeated roles are in `roles` on the row and not in the cells | Not compatible: fields leave the cells |

C is measured to know what 2.0 would gain, not to ship in 1.x.

### Phase 2: the default

- If R or D fixes the misreading (4 of 5 or better), it becomes the default in 1.x; with
  both, the smaller.
- If only C does, 1.x gains an optional argument for it (`"repeats": "row"`) and the 2.0
  plan records C as the default; the `$message` hint stays.
- If none does, the task is left as it is, and the finding goes in the tool-list report.

The switches are removed once phase 2 is decided; they are never documented for
applications.

## Alternatives considered

- **C now, as a fix.** Smallest, and likely the best for agents, but it breaks what 1.x
  promises about `structuredContent`.
- **Only display by default for tables with model roles.** Also takes fields away, and a
  QML table whose `display` is empty would lose its data.
- **A stronger `$message`.** It is already there and was ignored; it costs nothing to try
  inside D.
- **Nothing.** Haiku is the cheapest model; Sonnet may read the reply right. But Haiku did
  in 0039's first run, so the form has become harder to read, or the model has changed,
  and the reply is still six times larger than its data.

## Decisions as proposed

1. **Measure before changing,** with forms R, D and C on `lowest-stock`, five runs each.
   *Alternative:* change to R now.
2. **In 1.x, only compatible forms become the default;** C at most as an optional
   argument, and recorded for 2.0. *Alternative:* treat the cells' repeats as not part of
   the promise, since they carry nothing new, and ship C.
3. **The switches are for the runner only,** and removed after phase 2. *Alternative:*
   keep them as documented environment variables.

## Decisions

1. **Accepted (2026-12-09): measure before changing.** Forms R, D and C on
   `lowest-stock`, five runs each on Haiku, against today's form.
2. **Accepted (2026-12-09): in 1.x, only compatible forms become the default.** R or D
   may; C at most as an optional argument, and recorded as the default for 2.0.
3. **Accepted (2026-12-09): the switches are for the runner only,** undocumented, and
   removed once phase 2 has decided the default.

## Implementation notes

### Phase 1 (2026-12-09)

The switch is `SONDE_MODEL_READ_FORM` (`R`, `D` or `C`), read in `modeltools.cpp` and set
by versions R, D and C in `tests/tool-list/run.py`; `check_coverage.py` exempts it from the
guides. `QJsonObject` sorts its keys, so a row's `roles` comes after `cells`, not before
as the table above says.

`lowest-stock` on Haiku (claude-haiku-5-5), five rounds of A, R, D and C, about 220 k
tokens. Each agent called `window_list`, `object_tree` and `model_read`, so the runs differ
only in the reply and the description:

| Form | Passed | `model_read` reply the agent saw |
|---|---|---|
| A, today's | 1 of 5 | 5.7 KB |
| R, row roles | 0 of 5 | 6.6 KB |
| D, description | **5 of 5** | 1.5 KB: every agent gave `"roles": ["display"]` |
| C, compact | 0 of 5 | 2.4 KB |

Every failure gave the same answer: the 10 µF capacitor's 3, not the 7805's 2.

What this shows:

- **The size is not the cause.** C's reply is a third of A's, with each quantity twice
  (the Qty cell and the row's `roles`), and failed as often.
- **The custom roles mostly are.** The forms where Haiku sees `quantity` beside `display`
  passed 1 of 15; with `display` only, 9 of 10 (phase 2's check below included). Why the
  roles mislead it is not known: the 7805's row says 2 in each of them. It is not the
  whole story either: one agent misread the display-only reply too.
- **D works by changing what the agent asks for,** not what Sonde returns. The `$message`
  hint gives the same advice after the call and is ignored; the description gives it
  before.

So, by decision 1's rule, D becomes the default in phase 2: the `roles` description of
form D replaces today's. R and C gain nothing on this task, so nothing is recorded for
2.0. The `$message` hint stays, for agents that read it.

### Phase 2 (2026-12-09)

Form D's description of `roles` is now the default, word for word, as measured:
"Roles to read. By default each cell's display and every role the model defines, which
many tables repeat in every cell: give ["display"] to read what each cell shows." The
switch, its exemption in `check_coverage.py` and the runner's versions R, D and C are
gone. The description is 166 bytes longer, so the tool list's budget in
`test_catalogue.cpp` went from 23,400 to 23,600 bytes; the wording was kept rather than
cut, since a shorter one would be unmeasured.

Five runs of `lowest-stock` on the build as it ships: 4 of 5 passed. All five agents gave
`"roles": ["display"]`; the one that failed read the display-only reply and still
answered the capacitor's 3.

## References

- `src/gui/modeltools.cpp`: `rolesFor()`, `repeatedRoles()`, `modelRead()`.
- `examples/parts-bin`: `ItemsModel`, whose low-stock rule stays in its widgets
  (AGENTS.md).
- The runs: [the tool-list report](../field-tests/tool-list.md#the-tools-no-task-covered-design-0072),
  [rough edges](../rough-edges.md).
