# 0106: Fields that repeat the message

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-13 |
| **Updated** | 2026-12-14 |
| **Implemented in** | "Leave out fields that repeat the message (0106)" (2026-12-13) |
| **Updates** | [0040](0040-what-the-model-sees.md) (decision 7: what `sonde TOOL` prints) |
| **Related** | [0099](0099-what-input-did.md) (the focus report and `scrolled`) |

## Summary

`sonde TOOL` prints a structured result's `$message`, then its other fields as indented
JSON. Since [0099](0099-what-input-did.md), the input tools' results end with a JSON
block that only repeats their message. This design leaves out a field that says nothing
the message doesn't: an empty one, or a string the message already contains. `--json`
is unchanged.

## Motivation

Checking 0099, `sonde call input_keys` on acme-orders printed:

```text
Pressed Tab in @0x16dd41948 QMainWindow "Acme Orders". Focus: @0x885011230 QSpinBox#quantity -> @0x885340f60 QLineEdit#couponEdit placeholderText="Coupon code"
Delivered to (in order; each object before the last ignored it):
  key: @0x885011230 QSpinBox#quantity
{
    "focusAfter": "@0x885340f60",
    "focusBefore": "@0x885011230"
}
```

and `input_scroll` that moved nothing:

```text
Nothing scrolled: no scroll bar, slider or Flickable in the window moved.
{
    "scrolled": [
    ]
}
```

The fields are there for a script or a model to compare without reading prose (0099,
decision 1); a person at a terminal has read them already. `input_text` and every
keyboard tool do the same. Elsewhere the fields carry what the message doesn't:
`app_info` has no message at all, and `input_scroll` lists at most five moves in its
message and all of them in `scrolled`.

## Prior art

### The MCP specification

Checked against revision 2026-07-28:

- **Structured content**
  ([server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools#structured-content)):
  a tool returning structured content should also return it serialized as text. How a
  client shows a result to a person is the client's own. *Not applicable;* the server's
  result doesn't change.
- **Content annotations** (`audience`, `priority`, in the same page's content types):
  mark a whole content block as for the user or the assistant. *Not suitable:* they
  apply to content blocks, not to fields of the structured content, and Sonde's text
  block is the whole object by 0040's decision 1.

### Other prior art

- **0040, decision 7:** the message, then the other fields "if there are any". This
  design narrows "any".
- **[Stability](../guide/reference.md#stability):** `sonde`'s text output may change;
  scripts use `--json`. So this is not a 1.x compatibility change.

## Decisions

### D1. Which fields `sonde TOOL` leaves out after the message

- **A (recommended): those that only repeat it.** A field is left out when its value is
  empty (`[]`, `{}`, `""` or `null`), or is a string that the message contains word for
  word. The others print as now. Both examples above lose their JSON block; nothing the
  message doesn't say is hidden, and it needs no knowledge of any tool, so an
  application's own tools get it too. Cost: a heuristic. A short string, `"on"` say,
  could appear in the message by chance and be left out, though it says something else;
  only for strings, which a message usually quotes whole when it gives them at all.
- B: with a message, print no fields; a last line names them ("also focusAfter,
  focusBefore: --json prints them"). Simple and exact, but `input_scroll`'s sixth move,
  and any tool's data that isn't in its message, needs a second call.
- C: a list, in the CLI, of the fields each Sonde tool repeats in its message. Exact for
  Sonde's tools, but the CLI has to keep up with them, and an application's tools get
  nothing.
- D: print the fields as `name: value` lines instead of JSON. Easier to read, but still
  says everything twice.

*Decided (2026-12-13):* A, as recommended.

## Design

`printStructured()` in `tools/cli/client.cpp` removes, after taking `$message`, each
field whose value is empty or a string contained in the message, then prints the rest
as indented JSON if any are left. With no message, every field prints, as now. `--json`
prints the structured content as it is. Repro scripts are unchanged.

The tools guide's sentence on `sonde TOOL` says the fields the message already gives
are left out.

## Open questions

None.

## Implementation notes

Implemented in "Leave out fields that repeat the message (0106)" (2026-12-13), as designed: `fieldsToPrint()` in
`tools/cli/client.cpp`, tested by `Cli.FieldsThatRepeatTheMessageAreLeftOut`. The
[invisible-overlay walkthrough](../examples/invisible-overlay.md) was run again, since its
`input_text` and `input_keys` output had the JSON block; its screenshots came out the same.
The same commit fixes the walkthrough's step 8, whose diff showed two places in
`main.cpp` as one, the other leftover of 0099.

- **A list of strings the message has.** `layout_explain` gives its notes both as its
  message's lines and as `notes`, so `sonde layout_explain` printed them twice. In
  "Reach a project's socket when it has no URL (0109)" (2026-12-14), `fieldsToPrint()`
  also leaves out a non-empty list whose every item is a string the message contains; a
  list with one other item is kept whole.

## References

- [0040](0040-what-the-model-sees.md), decision 7
- [0099](0099-what-input-did.md), decision 1
- [`tools/cli/client.cpp`](../../tools/cli/client.cpp), `printStructured()`
