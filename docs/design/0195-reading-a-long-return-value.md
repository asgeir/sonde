# 0195: Reading a long return value

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Keep a cut return value to read on (0195)" (2027-01-01) |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Related** | [0094](0094-reading-past-a-cut-value.md) (reading past a cut value), [0180](0180-a-methods-value-as-data.md) (a method's value as data), [0165](0165-a-stand-ins-own-values.md) (a stand-in's own values), [rough edges](../rough-edges.md#open) (2027-01-01) |

## Summary

`object_invoke` cuts a long return value to fit the reply, and then says that calling the
method again reads the rest. It doesn't: every call gives the same first part, so the
rest can't be read at all. This document keeps a cut return value for a while, as an
object of Sonde's own, so that `object_inspect` reads the rest a part at a time, as it
reads a long property. The note says so, with the call to make.

## Motivation

**The rough edge of 2027-01-01**, from Mote's list ([rough edges](../rough-edges.md#open)):
`lua.run` returned a string of 3,000 characters. It came back cut to its first 2,000
twice, byte for byte, each time with "Only calling the method again reads the rest".
The note comes from `cutValuesNote()` in `src/core/introspectiontools.cpp`, and design
0094 wrote it knowing a return value can't be read again; its wording suggests
otherwise. A second call runs the method again, which may do something twice, and gives
the same cut value.

Nothing else reads the rest either. `qml_eval` runs the method again too, and only with
Sonde::Quick. The structured `value` (0180) is cut by the same budget
(`ValueBudget::kMaxChars`, 2,000 characters; `kMaxElements`, 200 elements).

Goals:
- Read the whole of a cut return value, a part at a time, without calling the method
  again.
- Say in the reply that it was cut, and the exact call that reads on.
- Add nothing to the tool list if possible: it is within 6 bytes of its budget.

Non-goals:
- Keeping signal arguments whole (0094's reason holds: memory for every emission).
- Values that weren't cut: they are whole in the reply already.

## Prior art

### The MCP specification

Checked on 2027-01-01, revision 2026-07-28, after 0094's check of 2026-12-10:

- **Tool results**
  ([schema.ts](https://github.com/modelcontextprotocol/modelcontextprotocol/blob/main/schema/2026-07-28/schema.ts)):
  `CallToolResult` has `content`, `structuredContent` and `isError`; the content blocks
  (`TextContent`, `ImageContent`, `AudioContent`, `ResourceLink`, `EmbeddedResource`) have
  no range, offset or cursor. `ResourceLink`'s `size` is the whole size. Not applicable.
- **`resources/read`**: `ReadResourceRequest` has only `uri`, and the result only
  `contents`: no range. A cut value as a resource, linked with `resource_link`, would be
  read whole, whatever its size, and many clients don't let the model read a resource on
  its own (0094's verdict). Not suitable.
- **Pagination** (`cursor`, `nextCursor`): on list requests only. Not suitable for a tool
  result; the idea, a number to pass back, is what `from` already does (0094).
- **[SEP-3635](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3635),
  file uploads and downloads** (open, draft): moves files between client and server, not
  into the model's context. Not suitable; watched.
- **Pull requests on pagination or truncation of results:** none open, and none since
  2026-10. The closest, SEP-2433 "Transfer Descriptors" (closed 2026-06-15), is out-of-band
  transfer. Not available.

The schema's content types were read through a summary of the raw file, which the fetch
cut; the field names match 0094's reading of the same revision.

Verdict: MCP has nothing that reads part of a tool's result, so, as in 0094, this stays in
a tool's arguments.

### Elsewhere

- **Debuggers keep a result to read later.** gdb numbers each value it prints (`$1`, `$2`)
  and lets later expressions read into it; LLDB does the same (`$0`). This design is that,
  with Sonde's ids.
- **0094's `from`** reads a long property a part at a time, with paths into lists, maps and
  gadgets, cut elements named, and structured parts. Reusing it gives a return value all of
  that for nothing.

## Decisions

### D1. How the rest is read

- **A (recommended): keep the cut value as an object of Sonde's, and read it with
  `object_inspect`.** The reply names a kept object, say `@0x…`, a stand-in (0165) whose
  one value is `value`; `object_inspect {"object": "@0x…", "property": "value", "from":
  2000}` reads on, with paths (`value/250`) and everything else 0094 gave properties. No
  new tool or argument, and the method runs once.
- B: `from` on `object_invoke`, calling the method again and answering from `from`. The
  method runs once a part, a side effect each time, and a value that changes between calls
  gives parts that don't fit. A new argument in the budget.
- C: a new tool, `value_read`, on kept values. The same keeping as A, and a tool's cost
  in the budget (about 300 bytes), to do what `object_inspect` already does.
- D: a resource, linked from the reply. No range in `resources/read`, and many clients
  can't read it (see Prior art).
- E: only correct the note: "The rest can't be read; have the method return less." Honest,
  cheap, and leaves Mote where it was.

*Decided (2027-01-01):* A, as recommended.

### D2. What is kept, and for how long

- **A (recommended): only cut values, the last 8 of each session, until the session
  ends.** A value that fit needs no keeping. A QVariant shares its data, so keeping a string
  or a list costs what the application already allocated, and no copy. Eight lets an agent
  call a few methods, then read each. A value pushed out, or of an ended session, is a
  tool error that says so: "That value is no longer kept: Sonde keeps the last 8 cut
  values. Call the method again."
- B: the last one of each session. Simplest, but a second call loses the first value.
- C: every cut value until the session ends. Memory grows with a long session, for values
  nobody reads.

*Decided (2027-01-01):* A, as recommended.

### D3. Where a kept value shows

- **A (recommended): found by its id only.** It isn't under the application's objects, so
  `object_tree` (its `className` search too) and `state_snapshot` don't list it, and
  `object_inspect` of its id works, as it does for an object a property holds (0042). Its
  class is `SondeValue`, and its name the method's, `run`, so a reply names it as `@0x…
  SondeValue#run`.
- B: under a root of Sonde's own in `object_tree`, "kept values". Visible, but every tree
  and snapshot then shows Sonde's bookkeeping.

*Decided (2027-01-01):* A, as recommended.

### D4. What `sonde` prints

- **A (recommended): what the tool gives.** `sonde object_invoke` prints the reply, with
  the note and the call that reads on; with `--json`, the structured reply has `kept`, the
  object's id, beside the cut `value`, so a script can read on. Nothing new in `sonde`.
- B: `sonde` reads every part itself and prints the whole value. Convenient for scripts,
  but a value of megabytes then floods a terminal or an agent's context, which the budget
  is there to prevent. A later design can add it, as an option, if scripts need it.

*Decided (2027-01-01):* A, as recommended.

## Design

### The reply

When `object_invoke`'s value was cut, Sonde keeps it, and the reply's note ends with how to
read on:

```text
Invoked run -> 3,002 characters of JSON, in value
Note: long values are cut to fit the reply: a string after 2000 characters, a list or map
after 200 elements. The whole value is kept as @0x6000012a4e40 SondeValue#run: read on with
object_inspect {"object": "@0x6000012a4e40", "property": "value", "from": 2000}.
```

For a list or map, `from` is the first element left out (200). As data, the structured
reply has `kept: "@0x…"` beside `value`. A value that wasn't cut is not kept, and its reply
is as now.

`object_set`'s echo (`Echoed::Property`) keeps its note: the property can be read again.
The note for a return value no longer says that calling the method again reads the rest.

### Keeping

- `Detail::KeptValues`, per session: the last 8 kept objects, a stand-in each
  (`standIn()`, 0165), made on the server's thread with a `StandInFacts` whose
  `properties` returns `{"value": v}` and whose class is `SondeValue`. The oldest is
  deleted when a ninth comes, and all of them when the session ends.
- The value comes from the object's thread (0059) as a QVariant, which is then read only on
  the server's thread. Objects inside it stay ids, as in any reply.
- `ObjectTree::find()` resolves a kept object's id through a hidden roots provider, so
  `object_tree` doesn't list it (D3).
- A kept object's id that no longer resolves gives D2's error, from `object_inspect`,
  because the id was once a kept value's: Sonde remembers the last 64 ids it let go.

### To check while implementing

- That `object_inspect`'s `property` and `from` read a stand-in's value: 0094's part
  reader starts from a QMetaProperty or a dynamic property, and a stand-in's values come
  from `StandInFacts::properties`. If it doesn't, the part reader takes a QVariant, which
  both give it.

### Tests

- A method returning 3,000 characters: the reply names a kept object; `object_inspect`
  from 2000 reads the last 1,000, and the method ran once.
- A list of 500 elements: read on from 200 and 400, and by path (`value/450`).
- A ninth cut value pushes out the first, whose id then gives the error; a second session
  doesn't see the first's values.
- An object on a worker thread: the value is kept and read on the server's thread.
- A value that fit is not kept, and its reply has no `kept`.
- `sonde object_invoke --json` has `kept`.

### Documentation

- `tools.md`: "Reading a long value a part at a time" covers return values; its last
  paragraph changes.
- The changelog's Fixed section, linking to it; the rough edge to Fixed.
- The skill references, regenerated.

## Implementation notes

In "Keep a cut return value to read on (0195)" (2027-01-01):

- **`object_inspect` needed no change.** Its part reader already reads a stand-in's own
  values, so `property`, `from` and paths work on a kept value as they are.
- **A kept value is made on the thread that ran the method,** which is where the reply is
  built, and pushed to the tools' thread with `moveToThread()`. The store is guarded by a
  mutex; a value let go is deleted with `deleteLater()` on the tools' thread, so one that
  `findById()` finds there is alive.
- **`findById()` looks among kept values first,** by address, before the tree and what
  properties hold, and names a value let go: the store remembers the last 64 ids it let go.
- **D2 changed: the last 32 of the server, not 8 of each session.** Checking through Sonde
  showed that each `sonde` command is an MCP session of its own, which ends when the command
  does: a value kept for its session was gone before the next command could read on, and
  its id then blamed the limit. Decided with the maintainer (2027-01-01): keep the last 32
  cut values of the server, whichever session asked, until they are pushed out or the
  server goes. The store is keyed by server, and lets go of a server's values when it is
  destroyed. The test of a second session became one that calls in a session that ends
  and reads on in another.
- **`from` in the note** is where the top level was cut (2000 for a string, 200 for a
  list). When only elements inside were cut, the note leaves `from` out, and the first
  part names the cut elements.
- **Without a home** (an invalid call), nothing is kept, and the note says the rest can't
  be read from there.
- **A kept value is plain data,** found in the 1.33.0 review and fixed in "Fix what the
  1.33.0 review found" (2027-01-01). It was the value as the method returned it, so a
  list of objects kept their pointers, and reading on after one had gone read freed
  memory. It is now kept as `variantToJson()` makes it, with each object as its id, made
  while the object is alive.

## Alternatives considered

D1's B to E, D2's B and C, D3's B and D4's B, each with why not in its decision.
