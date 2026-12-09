# 0087: Roles a row repeats in every cell

| | |
|---|---|
| **Status** | Accepted |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-09 |
| **Related** | [0013](0013-models-state-and-layout.md) (`model_read`), [0040](0040-what-the-model-sees.md) (what the model sees), [0039](0039-testing-the-tool-list.md) (the tool-list test), [0072](0072-instructions-that-point-to-tools.md) (where this was found) |

## Summary

By default `model_read` reads each cell's `display` role and every role the model
defines itself (from `Qt::UserRole` up). Many table models answer those roles with the
row's data whatever the column, so every cell repeats the whole row: parts-bin's ten rows
come to 14.6 KB, each quantity written six times. On that reply Haiku picks the wrong row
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

## References

- `src/gui/modeltools.cpp`: `rolesFor()`, `repeatedRoles()`, `modelRead()`.
- `examples/parts-bin`: `ItemsModel`, whose low-stock rule stays in its widgets
  (AGENTS.md).
- The runs: [the tool-list report](../field-tests/tool-list.md#the-tools-no-task-covered-design-0072),
  [rough edges](../rough-edges.md).
