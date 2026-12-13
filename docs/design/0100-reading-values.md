# 0100: Reading values

| | |
|---|---|
| **Status** | Implemented (released in 1.16.0) |
| **Implemented in** | "Read values in fewer calls (0100) (#77)" (2026-12-13) |
| **Created** | 2026-12-13 |
| **Updated** | 2026-12-13 |
| **Updates** | [0071](0071-windows-for-a-process-without-any.md) (object_inspect's structured content), [0094](0094-reading-past-a-cut-value.md) (one value a part at a time) |
| **Related** | [0098](0098-checking-through-sonde.md) (checking through Sonde), [0099](0099-what-input-did.md) (input feedback) |

## Summary

The `sonde` skill tells an agent to check a fix by reading values: a scroll bar's
`value` against its `maximum`, a tab bar's `count`, which pane has focus. In the KDE
field test and its reruns, agents who did that found reading values harder than it should
be, in six ways: one property per call, no word on getters, matches with no place, two
notes on every call, KDE actions not found by name, and values shown only as their type.
This document proposes a change for each. One adds an argument; the rest change what a
reply says.

## Motivation

Each is an open entry in [rough edges](../rough-edges.md).

| # | What happened | Cost |
|---|---|---|
| 1 | Reading a scroll bar's `value` and `maximum` took two calls, or `filter` that matched other properties too; one agent passed `filter: "a"` to get "most properties" | calls, and long replies |
| 2 | Agents asked for `viewPropertiesContext()` and `verticalScrollBar()->isVisible()`: C++ getters, not properties or invokables | the error says only "no property" |
| 3 | `object_tree {"className": "QScrollBar", "visibleOnly": true}` gave four bare ids in a split view, with nothing to say which pane each was in | one agent gave up and used screenshots |
| 4 | "Note: '…' matched 2 objects (1 hidden); used …" on every call with the same spec, though the visible one was meant; the "hidden subtree(s) omitted" list after a `visibleOnly` search | read as noise, and skipped |
| 5 | `object_inspect {"object": "renamefile"}`: "No object matches", though `action_list` lists `renamefile`; its id works | a detour through ids |
| 6 | A traced signal's `QList<std::pair<KFileItem,KFileItem>>` shown as just its type | the agent fell back to gdb |

Item 1 is the one the skill asks for most: "read the value after each step" means
several values after each step.

## The MCP specification

This relies on the survey in [docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)
and 0096's check of 2026-12-11, and was not checked again. MCP has nothing for reading an
application's state: tools are the means. [Resources](https://modelcontextprotocol.io/specification/2025-06-18/server/resources)
could expose an object's properties as a resource, but an agent reads them with a tool
call either way, and Sonde's resources are for fixed documents (the `Server` can't
register a resource template yet, a rough edge of its own). [Structured
content](https://modelcontextprotocol.io/specification/2025-06-18/server/tools#structured-content)
already carries `object_inspect`'s properties (0071). Verdict: arguments and text of
the existing tools, structured content as now.

## Design

### 1. Read a list of properties

`object_inspect` takes `properties`, a list of names, and replies with just those, one
line each, with the header (class, parent) left out:

```
@0x… QScrollBar
  value: int = 120
  maximum: int = 480
  visible: bool = true
```

The structured content has the same `properties` array as today, holding only those. A
name it doesn't have is a line "name: (no such property)", not an error, so one typo
doesn't lose the rest. `property` (one value, a part at a time, 0094) and `filter`
stay as they are; `properties` with either is an error.

**Decided: this.** (2026-12-13) Alternatives: several objects in one call too (`objects`: a
list of specs; a second shape of reply, for what parallel calls already do), or
`filter` as a regular expression (`^(value|maximum)$`: works, but agents would have to
think of it).

### 2. Say what to do about a getter

When `property` or `properties` names something that isn't a property, the reply says
why it can't be read and what usually works:

```
QScrollBar has no property "isVisible". Sonde reads what Qt's meta-object knows:
properties, and methods marked Q_INVOKABLE or slots (object_invoke). A plain C++ getter
isn't there; what it returns is often an object you can inspect (object_tree with root),
or a property of one ("visible").
```

The tools guide gets a short section, "When it isn't a property".

**Decided: this.** (2026-12-13) Nothing more general is possible without debug information,
which Sonde doesn't read for values.

### 3. Say where each match is

`object_tree` with `className` prints each match with its place: the nearest ancestor
that isn't one of Qt's `qt_` helpers or a plain `QWidget` or `QQuickItem` with no name:

```
@0x…a QScrollBar in @0x…1 KItemListContainer
@0x…b QScrollBar in @0x…2 KItemListContainer
```

The ancestor's id tells two panes apart even when their classes are the same.

**Decided: this.** (2026-12-13) Alternatives: the whole path to the window (long, and most
of it the same for every match), or only the parent (often a `qt_scrollarea_vcontainer`).

### 4. Quieter notes

- The several-matches note is given once per spec in a session, and again only if the
  spec then resolves to a different object.
- When `visibleOnly` was passed, the hidden-subtree note is one line: "(3 hidden
  subtrees left out.)" The full list stays when `visibleOnly` is the default, where the
  agent may not know it was on.

**Decided: this.** (2026-12-13)

### 5. Find a KDE action by its name

When a name finds no object in the tree, the object spec looks through the actions that
`action_list` finds (those of a `KActionCollection`, which isn't in the tree). An action
found that way resolves as if it were in the tree.

**Decided: this.** (2026-12-13) Alternative: put `KActionCollection` in the object tree
(a children provider; it changes every tree dump of a KDE application).

### 6. Show a value as Qt would print it

A value with no JSON conversion and no conversion to a string is shown as its `QDebug`
output, when its type has a registered debug stream operator, cut to the value budget
like any string. Otherwise it is "<TypeName: no text form>", and the guide says why.
This applies everywhere values are shown: `object_inspect`, `state_*`, and signal
arguments.

**Decided: this.** (2026-12-13) Alternative: only for signal arguments (the case seen; but
the same type in a property shows the same placeholder).

## Testing

Unit tests for each: `properties` with three names and one wrong; a getter named in
`property`; `object_tree` by class in two scroll areas; the several-matches note given
once; the short hidden note; a `QAction` in a collection that isn't in the tree (a
stand-in `KActionCollection` in the test, as `action_list`'s tests do); a property of a
type with only a debug operator. Checked through Sonde on an example. The walkthroughs
whose output changes are rerun.

## Implementation notes

Implemented in "Read values in fewer calls (0100)" (2026-12-13).

- **Decision 1:** the structured reply has `object_inspect`'s shape (`spec`, `class`,
  `name`, `properties`), with `missing` for the names that aren't properties. The id
  and class are worked out on the server's thread, the values on the object's, as for
  the other ways of reading.
- **Decision 2:** the hint is given whenever a name isn't a property, after the names
  that come close: `verticalScrollBar` comes close to `verticalScrollBarPolicy`, and is
  still a getter. A slot or invokable of that name is named instead, with
  `object_invoke`. A `properties` reply gives the hint once, after its lines.
- **Decision 3:** "in" is added to a match printed on its own line; a match listed
  under another match is already placed by its indent. A Qt Quick item's visual parent
  counts as its parent. The walk up stops at the application object.
- **Decision 4:** the server remembers, per session, which object each spec part chose
  when its note was last given; a note is given again when the choice changes. A call
  with no session gets every note. The memory is bounded at 1,000 sessions, and
  cleared, not expired, past that. `MatchNotes`' sink, a private API, now gets the spec
  part and the chosen object's id with the note.
- **Decision 5:** only a spec's first part falls back, and only when nothing in the
  tree matched it. The actions come from the same `ShownActions` resolvers
  `action_list` uses, so an action no menu or tool bar shows is still found only by
  its id.
- **Decision 6:** `QMetaType::hasRegisteredDebugStreamOperator()` and `debugStream()`;
  Qt registers the operator for any type that has one where it is declared as a
  metatype. A value cut off by depth keeps the plain `<TypeName>` placeholder.
- **Budget:** the tool list was 93 bytes over; `window_resize`'s and `state_snapshot`'s
  descriptions lost their pointers to `state_diff`, which the tools guide gives.
- **Tests:** `InspectReadsAListOfProperties`, `ANameThatIsntAPropertySaysWhatToDo`,
  `AClassSearchSaysWhereEachMatchIs`, `ASeveralMatchesNoteIsGivenOnceASession`,
  `HiddenSubtreesAreCountedWhenVisibleOnlyWasAsked`,
  `AnActionOwnedOutsideTheTreeIsFoundByName`, and `VariantToJson`'s opaque and
  printable values. Checked through Sonde on parts-bin.

## Not in this design

- A custom item view read as text (Dolphin's `KItemListView`): needs `QAccessible` or a
  hook, a design of its own.
- A deleted delegate lingering in `object_tree`, and `object_tree`'s `depth` with
  `className`: small fixes.
- `Server::addResourceTemplate`: a design of its own.
