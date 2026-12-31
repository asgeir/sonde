# 0180: A method's value as data

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Give an invoked method's value as data (0180)" (2026-12-31) |
| **Created** | 2026-12-31 |
| **Updated** | 2026-12-31 |
| **Related** | [0178](0178-how-long-a-call-took.md) (`timed`, the first structured field of `object_invoke`), [0040](0040-what-the-model-sees.md) (what the model sees: structured content and `$message`), [0035](0035-repro-scripts.md) (`sonde run`), [0102](0102-what-the-non-qt-api-lacks.md) (port methods), [0160](0160-a-port-method-that-returns-values.md) (a port method's record), [0092](0092-tools-that-do-what-they-say.md) (values cut to a budget) |

## Summary

`object_invoke` gives the method's value only inside its text, "Invoked step -> 238", so a
script that wants the number parses it off the text. The reply gains a structured field,
`value`, with the value as JSON, for a Qt method and a port method alike. The text stays
as it is for a short value, and points at the field for a long one.

## Motivation

From Mote's list (2026-12-31): trying a step-and-watch script with `sonde run`, each
`object_invoke` returned

```json
{"images":[],"text":"Invoked step -> 238"}
{"images":[],"text":"Invoked run -> \"38.0 332.9\""}
```

The method's value is only inside the text: the script cuts "Invoked NAME -> " off it,
and a string comes back quoted, as JSON in the text. A script's `call()` already returns
every field of a result's structured content beside `text` and `images`
(`tools/cli/script.cpp`), and a tool with structured content gives its data that way. For
`object_invoke`, 0178 made `durationMs` its first field, with `timed`; the value itself
never became one.

The same holds for any MCP client that reads `structuredContent` rather than the text.

## Prior art

### The MCP specification

- The [current specification's tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools):
  a `CallToolResult` has `structuredContent`, a JSON object, and a tool may declare an
  `outputSchema` it conforms to; for compatibility, a tool that returns structured content
  should also return it serialised in a text block. *Used:* `value` goes in the structured
  content, and Sonde already sends the structured content as the text block, after
  `$message` ([0040](0040-what-the-model-sees.md)). (The revision is the one Sonde's
  servers announce, as in 0178; its page wasn't fetched again for this design.)
- Nothing in the specification's extensions or SEPs in progress concerns a tool's return
  value beyond this ([the survey](../research/mcp-seps-2026-12.md)). *Nothing to use.*

### Elsewhere

- **Qt Test's and Squish's `invoke`:** a script gets the return value as a value, never as
  text. *Used as the model.*
- **Sonde's own tools with data:** `object_inspect`, `state_wait` and `event_read` put their
  data in fields, with `$message` for the reader. *Used:* `object_invoke` follows them.

## Decisions

### D1. Where the value goes

- **A (recommended): a field `value`, whenever the method returns one.** For a Qt method,
  its return value; for a port method, its value, or its record as an object (0160); the
  JSON a value already becomes in the text (`variantToJson`). A method that returns
  nothing has no field. Every client and every script gets it without asking; it costs
  the value's bytes once more in the text block, which D2 limits.
- B: only when asked, with an argument such as `"structured": true`. Nothing grows unless
  asked, but a script must know to ask, and the tool list grows by an argument.
- C: no change in the server; `sonde run`'s `call()` parses "Invoked NAME -> " off the text.
  Fixes Mote's case only, and any other client still parses.

*Decided (2026-12-31):* A, as recommended.

### D2. What the text says

- **A (recommended): the value in the text as now while it is short (up to 200
  characters, as a property's line); a longer one only in `value`, the text saying how
  long it is:** "Invoked rows -> 4,812 characters of JSON, in value". A short value is read
  as before, by a person and by `sonde`; a long one isn't sent twice. `sonde` leaves out
  `value` when the text gives it, as it leaves out `durationMs`.
- B: the text as now, always: the value twice in the text block, which for a value at the
  budget's limit is twice its bytes.
- C: never in the text: "Invoked step", with `value` beside it. One copy, but `sonde`'s
  output and every reply in a transcript then read as JSON, not as a line.

*Decided (2026-12-31):* A, as recommended.

## Design

Assuming the recommendations:

- `object_invoke`'s reply has structured content when the method returns a value, or when
  `timed`: `{"value": ..., "durationMs": ...}`, each where it applies, with `$message` the
  text.
- `value` is the JSON the value becomes now, within the same budget: a value cut in the
  text is cut the same way in the field, and the text's note says so.
- The text is "Invoked NAME -> VALUE" when VALUE's JSON is at most 200 characters,
  otherwise "Invoked NAME -> N characters of JSON, in value", then " in X ms" when timed.
- A method that returns nothing: no `value`, and the text as now.
- `object_invoke` declares its output schema: `value` (any JSON) and `durationMs`.
- `sonde` leaves out `value` when the text shows it, as it does `durationMs`; `--json`
  keeps it.
- `tools.md` says so, and `repro-scripts.md` shows `call("object_invoke", ...).value`; the
  changelog says it.

### Tests

A Qt method that returns a number, a string and a map: `value` holds each as JSON, and the
text as now. A port method that returns a value and one that returns a record: the same.
A method that returns a string of 300 characters: the text points at `value`, which holds
it. A void method: no structured content unless timed. `sonde`: `value` isn't printed when
the text shows it. A `sonde run` script reads `value`.

## Alternatives considered

- **Parse the text in `sonde run`** (D1 C): fixes one client.
- **The value as a second text block:** MCP clients join or drop text blocks as they
  please; a field is what the specification gives data.

## Implementation notes

"Give an invoked method's value as data (0180)" (2026-12-31):

- **No output schema.** No tool of Sonde's declares one yet, and one would count against
  the tool list's budget on every connection. `value` is described in `tools.md`.
- **The tests' `resultText`** prints a reply as `sonde` does, so it now leaves out `value`
  and `durationMs` where the message shows them, as `sonde` does.
- **A method that removes its own port object** is answered "the object is no longer in
  its thread's port", without its value, as before.
- **Checked by hand** on the widgets demo, with a script as Mote's: `object_invoke({ object:
  "QStandardItemModel", method: "rowCount" }).value` is the number 3. The smoke test now
  runs the same.

## Open questions

## References

- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md),
  2026-12-31: "a script gets `object_invoke`'s result only as text".
- [docs/rough-edges.md](../rough-edges.md), the same entry, brought here.
