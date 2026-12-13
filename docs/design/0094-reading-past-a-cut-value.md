# 0094: Reading past a cut value

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Read a long value a part at a time (0094)" (2026-12-10) |
| **Created** | 2026-12-10 |
| **Updated** | 2026-12-13 |
| **Updates** | [0092](0092-tools-that-do-what-they-say.md) (the size budget, and how to read the rest) |
| **Updated by** | [0100](0100-reading-values.md) (one value a part at a time) |
| **Related** | [0071](0071-windows-for-a-process-without-any.md) (structured `object_inspect`), [0081](0081-tool-profiles.md) (profiles) |

## Summary

`object_inspect` cuts long values: a text reply shows the first 200 characters of each
property, and the size budget of 0092 cuts any value at 2,000 characters or 200
elements. The only way to read the rest is `qml_eval`, which an application without Qt
Quick doesn't have. This design gives `object_inspect` two arguments: `property`, which
names one property, or a path into one, and returns its value within the budget rather
than as a 200-character line; and `from`, which starts the part later. Each cut part says
where the next one starts. Return values, signal arguments and model cells stay as they
are, and their notes say so.

## Motivation

On the graphics-scene example, a dynamic property holding 1,000 numbers comes back from
`object_inspect` as its first 200 and `"… 800 more"`. The note says to read the rest
with `qml_eval` only where the server has it, so a widgets application has no way to read
it at all ([rough edges](../rough-edges.md), 2026-12-10).

Checking it showed the problem is wider than that. The text reply, which is what an agent
normally gets, prints each property on one line cut at 200 characters, ending in `...`,
with no note. So in any application a 300-character string can't be read without
`qml_eval`, and nothing in the reply says it was cut. The structured reply (0071) has the
whole budget, but only `sonde view` asks for it.

Where values are cut today (0092):

| Where | Can it be read again? |
|---|---|
| `object_inspect`: a property's value | Yes: read the property again |
| The echo of `object_set` | Yes: it's the property now |
| The return value of `object_invoke` | Only by calling the method again |
| The arguments `signal_watch` and `signal_trace` record | No: the emission has passed |
| `model_read`: one cell | Yes, but `rows` and `columns` don't split a cell |

Goals:
- Read the whole of any property's value, a part at a time, with the tools every
  application has.
- Say in every cut reply that it was cut, and how to read on.
- Keep the tool list within its token budget.

Non-goals:
- Keeping recorded signal arguments, or return values, whole to read later. They would
  cost memory for every emission, for a rare need.
- Splitting a single model cell. A cell longer than 2,000 characters is rare; the note
  says so, and `object_inspect` reads a model's own properties.
- A consistent snapshot across parts. Each part reads the property afresh.

## The MCP specification

Checked on 2026-12-10:

- **Tool results, revision 2026-07-28**
  ([schema.ts](https://github.com/modelcontextprotocol/modelcontextprotocol/blob/main/schema/2026-07-28/schema.ts)):
  `CallToolResult` has `content`, `structuredContent` and `isError`, and nothing for
  parts. Not applicable.
- **Pagination**
  ([utilities/pagination](https://modelcontextprotocol.io/specification/2026-07-28/server/utilities/pagination)):
  an opaque `nextCursor` on the four list results only (`tools/list`, `resources/list`,
  `resources/templates/list`, `prompts/list`). Not suitable: tool results don't have
  cursors. The idea is used, though: each cut part says where the next starts. It does so
  as a number the agent can read and pass back, not an opaque token.
- **Resources, and `resource_link` in tool results:** a value could be a resource, linked
  from the reply. Not suitable: `resources/read` has no range, so it returns the whole
  value, whatever its size. Many clients don't let the model read a resource on its own.
  Sonde has no resource templates either (a gap logged in rough-edges.md).
- **Discussion [#799](https://github.com/modelcontextprotocol/modelcontextprotocol/discussions/799),
  "Add Pagination Support to Tool Request/Response"** (2025-06): a `paginationHint`
  annotation and a `nextCursor` in tool results. Closed without a SEP. Not available.
- **[SEP-2998](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2998),
  partial tool results** (streaming chunks during a call): closed on 2026-09-22, to go
  through a working group. It streams a result, but doesn't let the agent ask for a part of
  it. Not suitable.
- **[SEP-3635](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3635),
  the file uploads and downloads extension** (open, 2026-12-08): moves files between client
  and server, not into the model's context. Not suitable; watched.

Verdict: MCP has nothing that reads part of a tool's result, so this stays in a tool's
arguments.

## Design

### Two arguments on `object_inspect`

- **`property`** (string): one property, or a path into its value. The reply is that
  value alone, converted within the budget of 0092 (2,000 characters, 200 elements),
  instead of the listing of properties and methods. `filter` and `methods` are ignored.
- **`from`** (integer, at least 0, default 0): where in the value at `property` the part
  starts: the first character of a string, byte of a byte array, element of a list, or
  key of a map, in the order the reply lists them.

The part's size is the budget's. There is no `count`: a smaller part saves nothing worth
an argument, and a larger one is what the budget prevents.

### The path

A path is the property's name, then keys and list indices, separated by `/`:
`samples/250`, `config/servers/0/host`. It goes into lists, maps, and gadget values
(`geometry/width`). A key that contains `/` or `~` is written as in JSON Pointer
([RFC 6901](https://www.rfc-editor.org/rfc/rfc6901)): `~1` for `/`, `~0` for `~`.

A path also reads past the nesting limit of `variantToJson`, which shows deeper values as
a placeholder. A path can't go into another object: a `QObject *` value is shown as its
object spec, which `object_inspect` reads in its own call.

### The reply

The text reply names what it read, then the part as JSON:

```
samples: QVariantList, elements 200-399 of 1000
[0.81, 0.79, ...]
Read on with "from": 400.
```

- A part that reaches the end says nothing more.
- A part with a cut value inside it (a long string in element 250) says so, and gives
  the path to it: `Element 250 is cut: read it with "property": "samples/250".`
- A scalar (a number, a bool) is shown whole, with `from` ignored.

The structured reply (0071) is one object: `property`, `type`, `size` (characters,
elements or keys), `from`, `to` and `value`.

Errors are tool errors that say what exists:
- an unknown property names the object's properties that contain it, as `filter` would;
- a path through something that isn't a list, map or gadget says what it reached;
- an index out of range, or `from` past the end, gives the size.

### Every cut reply says so, and how to read on

- **The `object_inspect` listing:** a line cut at 200 characters now ends `... (cut)`.
  The note after the listing says how to read on: `Read a whole value with "property",
  a part at a time.` It no longer suggests `qml_eval` for properties.
- **The echo of `object_set`:** the same note, since the value is now the property's.
- **The return value of `object_invoke`:** the note says the value was cut, and that the
  rest can be read only by calling the method again. If the value came from a property, it
  points to `object_inspect`.
- **Signal arguments:** the note says recorded arguments are kept only up to the budget.
- **`model_read`:** the note on a cut cell says a single cell isn't split.

### Profiles

A part is a cheap read of one property, so `object_inspect` stays in `monitor` (0081).

### The tool list's budget

The tool list is at 23,550 of its 23,600 bytes on master. The two arguments cost about
250 bytes. Words are cut from other descriptions first, the longest first (`qml_eval` is
613 bytes, `object_inspect` 489). The budget is raised only by what can't be cut, with a
line in `test_catalogue.cpp` saying why, as for `model_read`'s roles ([0087](0087-roles-a-row-repeats.md)).

### What it changes elsewhere

- `sonde view` (0071): the mirrors keep reading through the structured reply, unchanged.
  Reading a part from the viewer is left to 0071 phase 2, which adds `sonde.model()`.
- The smoke sweep calls `object_inspect` with a `property` and a `from`.
- The guides: `tools.md` (`object_inspect`), and `for-agents.md` on long values.

## Alternatives considered

- **A new tool, `object_read`.** Clearer on its own, but a tool costs more of the token
  budget than two arguments (a name, a title, a description, a schema), and another row in
  the tool tables and the sweep. `object_inspect` is already where values are read.
- **A resource per value, linked from the reply.** `resources/read` has no range, so a
  1 MB value would come back whole. Clients differ in whether the model may read a
  resource, and Sonde has no resource templates.
- **An opaque cursor instead of `from`.** It could pin a snapshot, but it would have to be
  kept on the server, for a size that only the agent knows when to stop reading. A number
  costs nothing to keep and is easy to explain.
- **Show an exact `filter` match whole.** No new argument, but `filter` would mean two
  things, and the description would need the words anyway.
- **The `full` argument 0092 rejected.** A whole value of any size could fill the context
  in one reply; a part at a time can't.
- **Drop the 200-character line cut.** One long property would then crowd out the others
  in the listing. The listing is for an overview; `property` is for one value.

## Implementation notes

In "Read a long value a part at a time (0094)" (2026-12-10):

- **Where the code is.** `valuePart()` and `valueChild()` sit beside the budget's
  `variantToJson()` in `objecttree.cpp` (declared in `valuebudget_p.h`), so a part is
  classified exactly as a whole value is converted: a gadget before a map, a JavaScript
  value as what it holds, geometry and model indexes as the JSON they show as. A path
  goes into those through that JSON, and the reply names such a value's type by its JSON
  kind (`area/width: number`), not `QJsonValue`. `object_inspect`'s `inspectPart()` reads
  on the object's thread, or through a thread's port, as the rest of the tool does.
- **A part stops early when the reply is full.** A part of large elements can reach the
  megabyte before its 200th element. It then ends at the last element converted, and
  "Read on" starts the next part there, rather than filling the rest with "not read".
- **A string read whole still says its length** (`notes/0: QString, 5 characters`): a
  string always has a unit, so the agent can tell it was read to the end.
- **`from` that isn't an integer** is refused by the server's schema check before the
  tool runs ("Invalid arguments: argument 'from' ..."); a negative one by the tool.
- **The listing's line cut:** `propertyLines()` now marks a line `... (cut)` when its
  text is longer than 200 characters or the budget cut the value, and one note follows
  the listing. The `qml_eval` suggestion is gone from `object_inspect` and `object_set`;
  `object_invoke`'s note keeps it where the server has the tool.
- **Signal arguments get no note.** The design said their note would say they are kept
  only to the budget. Their replies list many events, and a cut value already ends with
  `… (N characters)` or `"… N more"`; the guide says so instead.
- **The token budget** stayed at 23,600 bytes. The two arguments cost 185 bytes; words
  were cut from `object_inspect`, `object_tree` (its description and `className`),
  `input_drag`, `layout_overflow`, `event_wait`, `state_wait`'s `property` and
  `ui_open`'s `acceptFocus`, none of them wording an agent trial measured. The list is
  23,560 bytes, leaving room for `ui_template_list`'s `readOnlyHint` from 0081.
- **Tests:** `IntrospectionTest.AValueIsReadAPartAtATime`, `APathReadsInsideAValue`,
  `APartDoesntSplitACharacter`, `AWrongPathSaysWhatThereIs`, `ACutEchoSaysHowToReadOn`,
  and `InspectCutsLargeValues` changed for the new note. The smoke sweep reads a part on
  each kind of object (a worker's, the main thread's, a port's, a snapshot's).

## Decisions

All accepted on 2026-12-10, as proposed:

1. **Where:** two arguments on `object_inspect`, `property` and `from`; no new tool.
2. **The path:** a path into the value, with JSON Pointer escapes.
3. **The part's size:** the budget's, with no `count`.
4. **The 200-character line:** kept, marked `(cut)`, with a note on how to read on.
5. **The token budget:** words cut elsewhere first; the budget raised only by the rest.
6. **Scope:** properties only; the notes on return values, signal arguments and model
   cells say why they can't be read on.
7. **When:** one phase, in 1.15.0, before 0071 phase 2.

## References

- `src/core/introspectiontools.cpp`: `object_inspect`, `propertyLines()`,
  `inspectStructure()`, `cutValuesNote()`.
- `src/core/valuebudget_p.h`, `src/core/objecttree.cpp`: `ValueBudget`, and the budget's
  `variantToJson()`.
- `src/gui/modeltools.cpp`, `src/core/signaltools.cpp`: the other cut values.
- `tests/core/test_introspection.cpp`, `tests/gui/test_catalogue.cpp`,
  `tests/smoke/sweep.py`.
- `docs/guide/tools.md`, `docs/guide/for-agents.md`.
