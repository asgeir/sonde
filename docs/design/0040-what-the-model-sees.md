# 0040: What the model sees of a tool's result

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Implement design 0040: what the model sees of a tool's result" (2026-12-03) |
| **Created** | 2026-12-03 |
| **Updated** | 2026-12-03 |
| **Updated by** | [0106](0106-fields-that-repeat-the-message.md) (what `sonde TOOL` prints after the message) |
| **Related** | [0039](0039-testing-the-tool-list.md) (the test that found this), [0031](0031-public-api-for-1-0.md) (what 1.x promises), [0035](0035-repro-scripts.md) (repro scripts' results), [0037](0037-reading-big-applications.md) (the match notes) |

## Summary

A Sonde tool's result has two parts: text written for a model, and
`structuredContent` written for programs. Many tools write the two
separately, and put things in the text that the structured part doesn't
have. Claude Code gives the model only the structured part when there is
one, so with Claude Code an agent calling `event_read` sees how many events
there are but not what they say. This design makes the structured part the
one source: Sonde writes the text from it, as the MCP specification asks,
and what a tool has to say beyond its data goes into the structured part
as a field, `$message`. Every client then shows the model the same thing.

## Motivation

### What the tool-list test found

The first run of the tool-list test (design 0039, 2026-12-03: 13 tasks,
Haiku 5.5, versions A and B) used Claude Code 2.1.311. In every result that
had `structuredContent`, the transcript's `tool_result` was that object
serialized as JSON, and the text blocks were gone. 18 of the 29 tools the
agents called came back like that.

| Tool | What the agent saw | What the text says |
|---|---|---|
| `event_read`, `event_wait` | `{"count":3,"lastSequence":4,"more":false}` | the events |
| `state_diff` | `{"changes":3}` | what changed |
| `state_snapshot` | `{"snapshot":"s1"}` | its size, and "Compare with state_diff {"from": "s1"} after acting." |
| `model_locate` | the cell's coordinates | the same, and "Click it with input_click {"window": …, "x": …, "y": …}." |
| `model_read` | the rows as JSON, about 30% bigger | the rows as a table, and the shape notes |
| `action_list` (none found) | `{"actions":[]}` | why none, and what to try |

And no tool with a structured part showed the agent its match notes
(design 0037), which are added as an extra text block.

This caused most of the failures:
- **`warning`:** both agents read the log 7 to 11 times and never saw a
  message. One gave up: it said the tool returns "only counts and sequence
  numbers, with no message field".
- **`restock` (B):** the agent passed `model_locate`'s window coordinates as
  coordinates within the table, clicked the next row, and restocked the
  wrong part. The text says which call to make.
- **`lowest-stock`:** both versions misread the JSON table, in which this
  model repeats a row's fields in every cell.

It probably affected the Wireshark field test too: `model_read` was called
10 times there.

### Which is right

The MCP specification (2025-06-18 and 2025-11-25, "Structured Content")
says: "For backwards compatibility, a tool that returns structured content
SHOULD also return the serialized JSON in a TextContent block." So the two
are meant to carry the same thing. The specification doesn't say which one
a client gives the model, and Claude Code's documentation doesn't either.
Sonde's text is not the serialized JSON, so it is Sonde that departs from
the specification, and a client may reasonably pick either part.

**Goals:**
- Whatever part a client gives the model, the model gets everything the
  tool says.
- One component is responsible for turning a result into text: Sonde, not
  each tool. A tool gives data, and a message if it has one.
- It holds for every tool, including an application's own tools and tools
  added later.
- 1.x compatible: no `structuredContent` field is removed, and code written
  for 1.x builds and loses nothing (reference.md, "Stability").

**Non-goals:**
- `model_read`'s repeated roles. That is a separate, smaller question
  (decision 5).
- The nested shape, `{"$message": …, "data": {…}}`. It waits for 2.0
  ("In 2.0", below).

## Design

### 1. Sonde writes the text from the structured part

When a result has a structured part, Sonde writes its text block: the
structured part serialized as JSON. This happens in one place,
`ToolCallPrivate::complete()`, where the match notes are already added.
Image blocks are kept as they are. A result with no structured part (most
of `object_*`, `input_*`, `window_screenshot`) doesn't change: its text is
still the tool's own.

So the two parts always carry the same thing, as the specification asks
("a tool that returns structured content SHOULD also return the serialized
JSON in a TextContent block"), and it doesn't matter which one a client
gives the model.

### 2. What a tool says beyond its data is a field: `$message`

A new builder, `ToolResult::setMessage(const QString &)`, sets a string
field, `$message`, in the structured part. It is for what a tool has to say
that isn't data: a hint ("Click it with input_click {…}"), a note ("2 of 5
columns shown"), or a summary written for a model. The `$` marks it as
Sonde's field, not the tool's data, so it can't clash with a field of an
application's own tool.

```json
{"$message": "Cell (3, 1) \"Capacitor 10 µF\" is at (90, 148) 141x29. Click it with input_click {\"window\": \"@0xbd54ac300\", \"x\": 160.5, \"y\": 162.5}.",
 "centerX": 160.5, "centerY": 162.5, "height": 29, "width": 141,
 "window": "@0xbd54ac300", "x": 90, "y": 148}
```

Data stays data: `event_read`'s events become an `events` array in the
structured part, not lines in `$message`; `state_diff`'s changes a
`changeList`; `model_read`'s rows are already there, so its `$message`
holds only its notes, and the table isn't sent twice.

The match notes (design 0037) are added to `$message`, after the tool's own
message, so they are in the structured part too.

**`$message` comes first** in the text block, before every other key, so a
model reads the hint or note before the data, however long the data is.
JSON objects have no order, and Qt writes keys sorted, where `$` happens to
sort before letters; Sonde doesn't rely on that, but writes `$message`
first itself, and a test holds it there.

### 3. Old code keeps working

An application written for 1.x may build a result as
`ToolResult::text(prose).setStructuredContent(data)`. A rule that refused
that would break it, which 1.x doesn't allow. Instead, Sonde moves such
text into `$message` (after any message the tool set), and then writes the
text block from the structured part. Nothing is lost, and the model sees
the prose in every client. The combination is documented as deprecated:
"give the text with `setMessage()`". 2.0 may make it an error.

Text that is already the serialized structured part (what
`ToolResult::structured()` writes) isn't moved: it says nothing new.

### 4. Sonde's own tools move to the new form

Every Sonde tool that gives text and a structured part today (about 20
places, in 12 files) is changed to give data and, where it has something
to add, a message. The test is that nothing the old text said is lost: it
is either a field or in `$message`.

### 5. A declared output schema allows `$message`

A tool may declare an `outputSchema`, and clients should check structured
results against it. A schema with `"additionalProperties": false` would
reject `$message`. So when Sonde publishes the tool list, it adds
`$message` (a string) to the `properties` of each tool's `outputSchema`.
None of Sonde's tools declares one; an application's tool may.

### 6. Errors

Sonde's own errors (`ToolResult::error()`) have no structured part, so
rule 1 leaves them alone, and Claude Code gives the model an error's text
(its MCP documentation says so). An application's tool may set both a
structured part and the error flag; the rules apply to it as to any other
result.

### 7. Sonde's own clients

- **`sonde TOOL`** prints `$message` as plain text, then the other fields
  as indented JSON, if there are any. A person reading a terminal gets
  the prose first, as now. A new option, `--json`, beside `--image` on
  `sonde call` and `sonde TOOL`, prints the structured part as it is, for
  scripts (decision 3). A tool's arguments are one JSON string, so the
  option can't clash with one.
- **Repro scripts** get the structured part, so `result.$message` and the
  new fields. `text` stays, and is now the text block, which is the JSON
  (decision 4).

### 8. Saying so

- `ToolResult`'s documentation: the text is written from the structured
  part; give a message with `setMessage()`; text added beside a structured
  part goes into `$message` and is deprecated.
- extending.md (an application's own tools), tools.md and
  repro-scripts.md: a sentence each.
- reference.md, "Stability": `$message` is Sonde's, in any structured
  result that has a message.
- The changelog: the fix, the new field, the new builder, `sonde call
  --json`, the deprecation, and that the text output of these tools has
  changed.
- using.md and reference.md: `sonde call --json`.
- The walkthroughs whose output shows these tools (using.md,
  agent-loop.md, containers.md, qml-windows.md) are run again, not edited
  by hand.

### What it costs

- **Clients that give the model the text** now get JSON, with the prose in
  `$message`, instead of the prose alone. That is what Claude Code already
  shows, now with nothing missing.
- **Tokens:** data in JSON is a little bigger than the same data as prose
  (`model_read`'s 10 rows: 5,377 bytes of JSON against 4,203 of text), but
  nothing is sent twice. A tool that is mostly prose (`event_read`,
  `state_diff`) costs about what its text did, plus the field names.
- **The text output of about 18 tools changes.** Reference.md allows that:
  text output "may change in any release". A script that matched the old
  prose has to read the fields or `$message` instead.

### In 2.0

The cleaner shape is an envelope, the message beside the data rather than
mixed in with it: `{"$message": "…", "data": {…}}`. MCP's events extension
(SEP 3415) has a shape like it: an event's payload is in `data`, beside
fields about the event. Moving the data is a breaking change, so it waits
for 2.0; there, the combination in rule 3 can become an error as well. And
by the rule the maintainer set for 2.0, existing MCP extensions and
conventions are explored first, before Sonde makes a shape of its own.

## Alternatives considered

- **Copy the whole text into the structured part** (this document's first
  draft): one change in one place. But each tool would still write its
  text and its data separately, so the text would keep saying what the data
  doesn't; and where the text repeats the data (`model_read`'s table), the
  model would get it twice.
- **Nest the data now,** as `{message, data}`: moving the existing fields
  breaks every script and program that reads them, which 1.x doesn't
  allow. Copying them into `data` as well would send everything twice.
  Kept for 2.0.
- **Name it `text` or `message`:** plain names an application's own tool
  may already use for something else.
- **Make the combination an error now:** the cleanest rule, but it breaks
  applications written for 1.x. It waits for 2.0.
- **Stop sending `structuredContent` to MCP clients:** the model would get
  the prose alone, at the lowest cost. But removing it breaks 1.x's
  promise, and programs (repro scripts, `sonde --json`, other clients) use
  it.
- **Send different results to different clients,** by `clientInfo`: Sonde
  would have to know how each client and each version behaves, and would
  be wrong when one changes.
- **Ask Claude Code to show the text too:** worth reporting, but Sonde has
  to work with the clients as they are, and other clients may do the same.

## Implementation notes

All in "Implement design 0040: what the model sees of a tool's result"
(2026-12-03).

- **In `ToolResult`, not `ToolCallPrivate::complete()`.** The text is
  written from the structured content in `ToolResult::toJson()` and
  `content()`, so every result is the same however it is sent or read.
  `complete()` still adds the match notes as a text block, and rule 3 moves
  them into `$message` with any other text beside structured content.
- **`setMessage()` with no structured content** makes a structured result
  of `{"$message": ...}`. A text-only result (`ToolResult::text()`) doesn't
  change.
- **What became data:** `event_read` and `event_wait` have an `events`
  array (each event as in log notifications); `state_diff` a `changeList`
  of its lines; `state_snapshot` `objects`, `values` and `truncated`;
  `ui_template_list` with a name the file's `file` and `source`;
  `signal_trace_stop` each signal's `description`; `layout_explain` the
  object's `object`. The event in a matched `event_wait` gained `met` too.
- **What became messages:** hints (`model_locate`'s call, `state_snapshot`'s
  next step, the watch and trace instructions), notes (`model_read`'s
  paging, `event_read`'s buffer), summaries (`app_status`, `qml_binding`).
  `layout_explain`'s findings are its message as well as its `notes`, so a
  model reads them first, as the old text put them first.
- **`$message` first, on purpose** (added after the maintainer pointed out
  that the order agents read things in matters, 2026-12-03):
  `ToolResult`'s serializer writes it before the other keys itself, and
  `ToolResult.TheMessageComesFirstInTheText` checks it with keys that sort
  before `$`. In "Put a tool's message first in its text, on purpose"
  (2026-12-03).
- **`sonde run`'s `check()`** prints a result's `$message`, else its text:
  the text is now JSON.
- **Descriptions.** `action_list`, `event_read`, `model_read` and
  `layout_explain` described their old text lines; they now name the
  fields. The tool list stays within its budget. `sonde types` declares
  `$message` in `SondeResult`.
- **Walkthroughs.** The steps of invisible-overlay, commit-that-broke,
  widgets-to-qml and packet-lag that show these tools were run again; Step 9
  of invisible-overlay against a scratch copy with the walkthrough's fix,
  never the example itself.
- **Tests.** The tests' `resultText()` shows a result as `sonde TOOL` does,
  and, for the tests that looked for lines, rebuilds the old lines of events,
  trace rows, `state_diff` and `model_read` from the fields. Template lists
  are checked by their fields. New tests cover the rules
  (`ToolResult.*`, `ToolDefinition.AnOutputSchemaAllowsTheMessage`), a match
  note in a structured result, the roles hint, and `sonde call --json`.

## Decisions as proposed

1. **The field: `$message`,** flat, in 1.x only. Settled; see below.
2. **The approach: the structured part is the one source,** and Sonde
   writes the text from it. Settled; see below.
3. **What `sonde TOOL` prints:** `$message` as plain text, then the other
   fields as indented JSON, and a new `--json` for the structured part.
   Settled; see below.
4. **Repro scripts' `text`:** kept, as the text block, now the JSON.
   Settled; see below.
5. **`model_read`'s repeated roles:** a hint in `$message` that suggests
   the `roles` argument. Settled; see below.
6. **The text block's JSON:** compact. Settled; see below.
7. **Then run the tool-list test again:** the same 26 runs. Settled; see
   below.

## Decisions

Settled one at a time, in the order above, on 2026-12-03.


1. **The field:** `$message`, at the top level, beside the existing fields,
   and only in the flat layout of 1.x. A plain `message` or `text` could
   clash with an application tool's own fields; the `$` marks it as
   Sonde's. The envelope (`{$message, data}`), suggested by the maintainer
   for its likeness to SEP 3415, waits for 2.0, where existing MCP
   extensions are to be explored before Sonde makes its own shape
   (2026-12-03).
2. **The approach:** the structured part is the one source, and Sonde, not
   each tool, turns it into text. The maintainer: a caller of
   `setStructuredContent()` shouldn't also handle serialization, since one
   component should be responsible for one behaviour. Old code that gives
   both is handled by rule 3 and deprecated; 2.0 may make it an error
   (2026-12-03).
3. **What `sonde TOOL` prints:** `$message` as plain text, then the other
   fields as indented JSON, if there are any. A new option, `--json`, on
   `sonde call` and `sonde TOOL`, prints the structured part as it is, so
   a script still gets JSON. (The recommendation first said `--json`
   already existed; it exists only on `sonde symbolize`, so it is added
   here.) (2026-12-03).
4. **Repro scripts' `text`:** kept, and still the text block, which is now
   the JSON. Scripts read `$message` and the fields. Making `text` a copy
   of `$message` would keep more old scripts working, but `text` would then
   mean something different from the text block everywhere else
   (2026-12-03).
5. **`model_read`'s repeated roles:** when every cell of the rows read has
   the same value for a role, `model_read`'s `$message` names those roles
   and suggests `"roles": ["display"]`, or the roles wanted. The cells keep
   every field: leaving repeated roles out would remove fields a script may
   read, which 1.x doesn't allow. A small change after the main one
   (2026-12-03).
6. **The text block's JSON:** compact. It is read by models and programs;
   indenting costs tokens on every call (`window_list`: 314 bytes against
   about 626). `sonde TOOL` indents for people. `ToolResult::structured()`
   becomes compact too, so `window_list` and `app_info` change, which is
   text output (2026-12-03).
7. **The tool-list test, again:** the same 26 runs (13 tasks, A and B,
   Haiku 5.5) once this is implemented, not only the failed tasks: every
   run so far saw only part of what 18 tools say, the passes included. The
   first run's results stay as the "before" (2026-12-03).

## References

- `src/core/toolcall.cpp` (`ToolCallPrivate::complete()`, the match notes)
- `src/core/types.cpp`, `src/core/sonde/types.h` (`ToolResult`)
- `src/core/dispatch.cpp` (the tool list, where rule 5 goes)
- `tools/cli/client.cpp` (`sonde TOOL`'s output), `tools/cli/script.cpp`
  (repro scripts' results)
- `tests/tool-list/` and the private results of 2026-12-03
- MCP specification, "Tools", "Structured Content" (2025-06-18, 2025-11-25)
- MCP events extension, [SEP 3415](https://modelcontextprotocol.io/seps/3415-events-extension)
