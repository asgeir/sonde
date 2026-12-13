# 0037: Reading and targeting in big applications

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-03 |
| **Updated** | 2026-12-13 |
| **Updated by** | [0101](0101-item-views-without-a-model.md) (`model_read`) |
| **Implemented in** | "Implement design 0037: reading and targeting in big applications" (2026-12-03) |
| **Related** | [0027](0027-tool-names-and-token-cost.md) (the tool list's token budget), [0031](0031-public-api-for-1-0.md) (what 1.x promises), [0035](0035-repro-scripts.md) (recorded specs) |

## Summary

The [Wireshark field test](../field-tests/wireshark.md) was the first time
Sonde ran inside a big application that wasn't written for it. The tools
worked, and every call answered in about 0.1 s. The trouble was size and
aim: replies too big to read for one fact, and specs that hit the wrong
object or couldn't name the right one. This document changes five tools and
the object spec to fix that. Every change adds an optional argument or a line of output,
except one: a spec that matches several objects picks a visible one first.

| # | Change | Tool |
|---|---|---|
| 1 | Read only some columns | `model_read` |
| 2 | Say whether a tree row is expanded | `model_read` |
| 3 | Pass a cell to a method that takes a `QModelIndex` | `object_invoke` |
| 4 | Show only the properties and methods you ask for | `object_inspect` |
| 5 | Prefer a visible object when several match | every tool that takes a spec |
| 6 | Match part of a property's value | every tool that takes a spec |
| 7 | Locate a header section | `model_locate` |
| 8 | Fold a window's actions into one line | `object_tree` |
| 9 | Pay for it in the token budget | (the tool list) |

## Motivation

What the field test found, with the finding numbers of its notes:

- **`object_tree` was mostly actions (2).** Of 467 visible objects, 321 were
  `QAction` children of the main window, listed first: about 70% of a
  32 KB reply. `action_list` already lists them.
- **`model_read` can't pick columns (15).** One fixer spent 30,700
  characters a read to check one column of the packet list.
- **A tree has no expanded state (11).** One bug was about which rows of
  the packet details tree were expanded. `model_read` doesn't say, and
  `object_invoke` can't call `isExpanded(QModelIndex)`, so that fixer
  checked its fix with screenshots.
- **`object_inspect` has no filter (10).** About 3,000 characters, 70
  properties, for the one that was wanted.
- **A class name matched a hidden object (10).** `DisplayFilterEdit` found
  the find bar's hidden line edit before the main filter, because the
  search is breadth-first and the find bar is nearer the top.
- **No way to find a widget by its visible text (14).** `[text=...]`
  matches a whole value. One fixer walked the status bar's tree to find
  the label that said "Marked: 1" among other text.
- **Headers can't be targeted (10, 16).** `model_locate` gives cells, not
  header sections, so an agent can't click a column header to sort.

**Goals:** a reply about one thing is about that thing; a spec an agent
would naturally write finds what the agent means; nothing that works now
stops working.

**Non-goals:**
- `state_diff`'s noise from new popups (finding 3's rest). It needs its
  own look: what to summarise, and how.
- Screenshot size (12). The description now says to crop; a smaller
  default format is a separate question.
- Starting the bridge before the application (9): design 0038.

## Design

### 1. `model_read` reads only some columns

A new argument, `columns`: an array of column numbers or header texts.

```json
{"object": "PacketList", "columns": ["No.", "Info"], "rows": 20}
```

```
@0x... PacketListModel: 1670 row(s) x 7 column(s), shown by @0x... PacketList
columns: No. | Info
0: 1 | Standard query 0x1a2b A example.org
```

- A header text matches case-insensitively, `&` ignored; a number is a
  model column. An unknown name is an error that lists the headers.
- `find` still searches every column, so `find` and `columns` together
  answer "which rows mention X, and what is their Info".
- The JSON (`structuredContent`) gives only the chosen columns, and says
  which ones they are (`columns: [0, 6]`).

### 2. `model_read` says whether a tree row is expanded

A row with children in a view that shows a tree says so:

```
3: Internet Protocol Version 4  [+12 child rows, expanded]
4: Transmission Control Protocol  [+18 child rows, collapsed]
```

and the row's JSON gets `"expanded": true` or `false`. Read straight from a
model (no view), or in a view that isn't a tree, there is no such field.

The view knows, not the model, so this needs a new `GuiIntegration` hook,
which 1.x allows with a "not handled" default:

```cpp
/// @brief Whether row @p index of tree view @p view is expanded, or a failure
///        if @p view isn't a tree this integration knows.
virtual Expected<bool> isExpanded(QObject *view, const QModelIndex &index);
```

The Widgets integration answers for `QTreeView` (`isExpanded()`); the Quick
integration for `TreeView` (`isExpanded(row)`, with the row from
`cellAtIndex()`; both are `Q_INVOKABLE`, so no private header is needed).

### 3. `object_invoke` takes a cell for a `QModelIndex`

Where a method's parameter is a `QModelIndex` or `QPersistentModelIndex`,
the JSON argument may be a cell: `{"row": 3, "column": 0, "parent": [2]}`,
with `column` and `parent` optional, as in `model_read`. It is made into an
index of the model the object is or shows.

```json
{"object": "ProtoTree", "method": "expand", "args": [{"row": 3}]}
{"object": "ProtoTree", "method": "setCurrentIndex", "args": [{"row": 4}]}
```

- This makes the slots of the item views usable: `expand`, `collapse`,
  `edit`, `setCurrentIndex`, `setRootIndex`, and QML views'
  `Q_INVOKABLE` methods.
- `QTreeView::isExpanded()` isn't a slot, so it still can't be called;
  change 2 is how to read it.
- `object_invoke` is in Sonde::Core, which doesn't know views. The Gui
  library registers a converter for index types through a private hook, as
  it registers inspect providers now. No public API.
- A cell outside the model is an error naming the model's size, not an
  invalid index passed on.

### 4. `object_inspect` shows only what you ask for

A new argument, `filter`: only properties and methods whose names contain
it, case-insensitively. The header lines (class, parent, children) stay.

```json
{"object": "ProtoTree", "filter": "expand"}
```

```
@0x... ProtoTree
inherits: ProtoTree > QTreeView > QAbstractItemView > ...
parent: @0x... QSplitter
children: 4
properties:
  expandsOnDoubleClick: bool = true
  itemsExpandable: bool = true
signals:
  void expanded(QModelIndex)
slots:
  void expand(QModelIndex)
  void expandAll()
  void expandRecursively(QModelIndex,int)
  void expandToDepth(int)
```

A filter that matches nothing says so, with the number of properties and
methods it looked at.

### 5. A spec prefers a visible object

When a part of a spec matches several objects, the first **visible** one
in breadth-first order wins. A hidden one is chosen only when no visible
object matches. An `@0x` id is not affected.

- "Visible" is `QWidget::isVisible()` for a widget, `QQuickItem::isVisible()`
  for an item, the window's for a `QWindow`; any other object counts as
  visible, so actions, models and timers match as now.
- This is the only change in this document that changes what an existing
  input does. It is right to make within 1.x because a spec that matches a
  hidden widget while a visible one also matches is almost always a
  mistake: the tools that act (`input_click`, `input_text`,
  `window_screenshot` with `object`) fail on a hidden widget, and the agent
  meant the one on screen. A spec that matches only a hidden object still
  finds it.
- **When more than one object matched,** the reply ends with a note that
  says how many did, which one was used, and up to three others by id:

  ```
  Note: 'DisplayFilterEdit' matched 3 objects (1 hidden); used @0x7f..a0, the first visible one. Others: @0x7f..c8 (hidden), @0x7f..f0. Give an id or a longer spec to pick another.
  ```

  It is added centrally, where the result is sent, so no tool does
  anything itself. It is text only, not a `structuredContent` field, so the
  tool list and the script declarations don't change. A bare class name
  will often get the note; that is right, since such a spec is fragile.
- To count, the search no longer stops at the first match: it goes on to
  the end of the scope, within the same node limit.
- Recording (design 0035) is not affected: `uniqueSpecFor()` already
  writes only specs that match one object.
- The changelog says so under "Changed", and the spec table in tools.md
  says "the first visible match".

### 6. A spec matches part of a value

A new operator in a spec's property part, `*=`, from CSS: the value
contains the text, case-insensitively, `&` ignored.

```
QLabel[text*=Marked]
[toolTip*=display filter]
```

- `=` keeps its meaning (the whole value, case-sensitive).
- Works for any property, as `=` does, though in practice it is `text`,
  `title`, `toolTip`, `placeholderText` and `accessibleName`.
- The object-spec text in the server's instructions and in tools.md gains
  one example.
- `*` isn't legal in a property name, so no spec that works now changes
  meaning.

### 7. `model_locate` finds header sections

A new argument, `header`: `"horizontal"` locates the column header of
`column`, `"vertical"` the row header of `row`. `row` stops being
required (it is still required without `header`).

```json
{"object": "PacketList", "header": "horizontal", "column": 6}
```

```
Header section 6 "Info" is at (612, 88) 480x24 in @0x... QMainWindow "Wireshark". Click it with input_click {...}.
```

- It scrolls the section into view unless `scroll` is false, as for cells.
- Widgets only, through the view's `QHeaderView`. A Qt Quick
  `HorizontalHeaderView` is an ordinary item with its own delegates; an
  agent targets those by spec.
- The other half of finding 16, the click report naming the section it
  hit ("section 6 "Info" of QHeaderView#..."), is a fix rather than a
  design question, and comes with this.

### 8. `object_tree` folds actions

Below each object, its `QAction` children are left out and counted in one
line, placed after its other children:

```
@0x... MainWindow#MainWindow "Wireshark"
  @0x... QWidget#centralwidget
  ...
  321 QAction children: list them with action_list
```

- Not folded when `className` is given (`"className": "QAction"` lists
  them, as now) or when `root` is an action.
- Counted, not hidden: the line says how many and where to look, so an
  agent doesn't think they're missing.
- Only actions, because a tool lists them already. A generic "N more of
  the same class" fold would also hide list items and buttons an agent is
  looking for.
- On Wireshark this cuts the 32 KB reply to about 10 KB.

### 9. The token budget

The tool list is a few bytes under its budget of 29,000 bytes
(test_catalogue). Changes 1, 4, 6 and 7 add about 450 bytes of
descriptions; 2, 3, 5 and 8 add none, since they need no new argument.

**Recommendation:** raise the budget to 29,500. The list costs every
session about 110 more tokens; change 8 alone saves thousands on the first
`object_tree` of a big application, and changes 1 and 4 save more than
they cost the first time they're used. Cut words where the new text allows
it (the `object_tree` description no longer needs to say what it skips, for
instance).

## Alternatives considered

- **New tools** (`model_expand`, `header_click`, `object_find_text`).
  Rejected: each costs a whole entry in the tool list, and an agent has to
  find it. An argument on the tool it already uses costs a sentence.
- **For 2, `isExpanded` through `object_invoke`.** It isn't a slot or
  invokable in `QTreeView`, so this can't work for widgets.
- **For 4, a list of exact names** (`properties: ["text"]`). Rejected as
  the only form: an agent often knows a word, not the name ("expand", not
  "itemsExpandable"). A substring finds exact names too.
- **For 5, an error when a spec is ambiguous.** Rejected: it would break
  specs that work now, like `QPushButton[text=OK]` in a window with two
  dialogs. **A `:visible` qualifier**: additive, but agents won't know to
  write it, and the field test's agent didn't need hidden objects at all.
- **For 6, a regular expression** (`~=`). Rejected for now: the field test
  wanted "contains", and a regex in a spec needs escaping rules for `]`
  and `/`. It can be added later as another operator.
- **For 7, a spec for header sections.** Sections aren't QObjects, so a
  spec can't find them; `model_locate` already turns non-objects into
  rectangles.
- **For 8, folding only with an argument.** Rejected: the agent that needs
  it is the one that doesn't know to ask, on its first look.
- **For 9, cutting 450 bytes elsewhere.** Possible, but the last two
  trims already took the easy words; more would cut explanations agents
  use.

## Implementation notes

All in "Implement design 0037: reading and targeting in big applications"
(2026-12-03).

- **A second hook, `headerGeometry()`.** Change 7 said "through the view's
  `QHeaderView`", but `model_locate` is in the Gui library, which doesn't
  know widgets. So `GuiIntegration` gained `headerGeometry()` beside
  `isExpanded()`, with the same "not handled" default, and `Gui::` functions
  for both. The click report uses it too: for a click on a header's
  viewport, it asks for each section's rectangle (at most 1,000 per
  orientation) until one holds the click. The report reads
  `... of QHeaderView#tableHeader, section 1 "Qty"`.
- **"Visible"** is the object's `visible` property, as `describe()` already
  reads it to print `(hidden)`. For widgets, items and windows that is
  whether they are on screen; an object without the property counts as
  visible. A `QAction` has one, so a hidden action loses to a visible one.
- **The note** is a separate text block at the end of the result, added in
  `ToolCallPrivate::complete()`. `ObjectTree::MatchNotes` (private,
  `objectspec_p.h`) is a thread-local sink that `startToolCall()` sets
  around each handler; `find()` reports to it. Lookups after the handler
  returns, such as `state_wait`'s polling, add no note. The same note is
  given once per call.
- **Cells for `object_invoke`** are converted in `modelargs.cpp`
  (`ModelArgs::cellArgument()`, private); the Gui library sets the
  resolver to `Gui::modelFor()` when it installs the model tools.
- **Qt Quick's `TreeView`** is asked through its `Q_INVOKABLE` methods
  `rowAtIndex()` and `isExpanded()`. A row under a collapsed one has no
  view row, and counts as collapsed.
- **An `object_inspect` filter that matches nothing** says so, but without
  the numbers of properties and methods the design mentioned: they added
  nothing an agent would act on.
- **The budget:** the list came to 29,357 bytes, with the new descriptions
  and the `object_invoke` sentence about cells; the limit is 29,500.

## Decisions

Settled one at a time, in the order above, on 2026-12-03.

1. **`model_read` reads only some columns:** accepted as proposed, with
   `columns` taking column numbers or header texts (2026-12-03).
2. **`model_read` says whether a tree row is expanded:** accepted, through a
   new public `GuiIntegration::isExpanded()` hook with a "not handled"
   default, so other integrations' tree views can answer too (2026-12-03).
3. **`object_invoke` takes a cell for a `QModelIndex`:** accepted as
   proposed, through a private converter hook that Gui registers
   (2026-12-03).
4. **`object_inspect` shows only what you ask for:** accepted as proposed,
   with `filter` a case-insensitive substring of property and method names
   (2026-12-03).
5. **A spec prefers a visible object:** accepted, with a note added to the
   reply whenever more than one object matched, naming the one used and up
   to three others. Choosing silently would hide a guess, and two visible
   matches, the first not the one meant, is a mistake visible-first alone
   doesn't catch. A note only when a hidden object was skipped was the
   alternative (2026-12-03).
6. **A spec matches part of a value:** accepted, `*=` alone (contains,
   ignoring case and `&`). A regular expression, `~=`, waits until someone
   needs it (2026-12-03).
7. **`model_locate` finds header sections:** accepted as proposed, for
   widget views only; the click report names the section it hit
   (2026-12-03).
8. **`object_tree` folds actions:** accepted as proposed, by default, actions
   only (2026-12-03).
9. **The token budget:** raised to 29,500 bytes. The list goes with every
   request, and a longer one may confuse less capable models, while we
   don't know how many of the tools are really used. So a separate task is
   to test how well the tool list and its descriptions work, and the
   budget may come down again with what it finds (2026-12-03).

## References

- `src/gui/modeltools.cpp` (`model_read`, `model_locate`)
- `src/core/introspectiontools.cpp` (`object_tree`, `object_inspect`,
  `object_invoke`)
- `src/core/objecttree.cpp` (spec matching, `walk()`)
- `src/gui/sonde/guiintegration.h` (`GuiIntegration`)
- `src/gui/inputtools_p.h` (the delivery report)
- `tests/gui/test_catalogue.cpp` (the budget)
- [docs/guide/tools.md](../guide/tools.md), "Object specs" and "Tables,
  lists and trees"
- [docs/field-tests/wireshark.md](../field-tests/wireshark.md)
