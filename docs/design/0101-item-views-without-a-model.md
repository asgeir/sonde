# 0101: Item views without a model

| | |
|---|---|
| **Status** | Implemented (released in 1.16.0) |
| **Implemented in** | "Read views without a model (0101) (#79)" (2026-12-13) |
| **Created** | 2026-12-13 |
| **Updated** | 2026-12-13 |
| **Updates** | [0037](0037-reading-big-applications.md) (`model_read`) |
| **Updated by** | [0102](0102-what-the-non-qt-api-lacks.md) (rows providers) |
| **Related** | [0099](0099-what-input-did.md) (tabs listed with where each is), [0100](0100-reading-values.md) (reading values) |

## Summary

`model_read` reads what a view shows through its `QAbstractItemModel`. Some views have
none: they paint their items themselves, from data of their own. Dolphin's file view is
one, and in the KDE field test "what order are the files in?" had no answer for it but a
screenshot. This document proposes that `model_read` read such a view's rows from the
application, when it gives them through a new provider API, and otherwise from what the
view tells screen readers through `QAccessible`, which a spike shows Sonde can read with
no screen reader running.

## Motivation

The rough edge, from the KDE field test: Dolphin draws its items in a `KItemListView`,
with no `QAbstractItemModel` and no names on the item widgets. `model_read` said it is
not a model nor a view showing one, `object_tree` showed widgets with no text, and the
agents in every run on one bug took screenshots to read the order of the files. A
screenshot is what the `sonde` skill tells them not to trust for a check.

Views like this are common outside Qt's own classes: file managers, timelines, charts
with legends, chat logs, anything that paints rows for speed. They are what
`model_read` can't reach, and the agent has nothing else.

## The MCP specification

Checked the survey in [docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)
and the current [tools](https://modelcontextprotocol.io/specification/2025-06-18/server/tools)
section: MCP has nothing about reading a user interface; tools are the means, and
`model_read`'s structured content (design 0071) carries rows already. Verdict: an
existing tool's behaviour, its structured content as now, with a field saying where the
rows came from.

## The spike

A small Qt 6.8 program, offscreen, with no screen reader and `QAccessible::isActive()`
false throughout, queried `QAccessible::queryAccessibleInterface()` for three views:

| View | What it gave |
|---|---|
| A widget that paints three items, with an accessible interface of its own (as Dolphin's view has) | role List, three ListItem children with their names, rectangles and selected state |
| A `QListWidget` | role List with a table interface, its two items |
| A Qt Quick `ListView` whose delegates set `Accessible.name` | the window's interface, with the two items, names and rectangles |

So reading needs no screen reader, and doesn't turn accessibility on for the rest of
the application.

**Checked on Dolphin** (2026-12-13), in the KDE field-test environment, offscreen, with a
library preloaded to print the accessible tree of its file view, on a folder of four
files: accessibility stayed inactive, and the view gave the four files in the order
shown, each with its name, its type in the description, its rectangle, and focus on the
current one. The list is not the scroll area's own interface but its one child, with the
List role and a table interface: the reader looks below an interface with no rows of its
own for one that has them.

## Design

### 1. The application's rows first, then what the view tells screen readers

`model_read` reads a view's rows from the first of:

1. **A rows provider** the application registered for the view (decision 5). The
   application knows its rows best, and registered the provider on purpose, so it comes
   before a model the view may also have.
2. **The item model** the view shows, as today.
3. **The view's accessible interface:** its rows are the interface's children (a table
   interface's rows and columns when it has one), each with its accessible name, the
   state a person would see (selected, current, checked, expanded) and its rectangle.

A provider covers views that tell screen readers nothing, and gives what accessibility
can't (several columns' text, data that isn't shown); accessibility covers applications
that have no provider, such as Dolphin.

**Decided: both, the provider's rows preferred** (2026-12-13; the maintainer's change
to the proposal, which was accessibility alone, with a provider as the alternative).

### 2. In `model_read`, not a new tool

The agent asks `model_read` for rows already, and gets an error for these views today.
The fallback uses the same arguments (`row`, `count`, `columns`), and the reply says
where the rows came from on its first line:

```
@0x… KItemListContainer: no item model; read through accessibility, as a screen
reader would: 3 rows
row 0: "b.txt", centre (100, 12), rect (2, 2, 200x20)
row 1: "a.txt", centre (100, 32), rect (2, 22, 200x20), selected
row 2: "c.txt", centre (100, 52), rect (2, 42, 200x20)
```

Rectangles are in window coordinates, as the input tools take them (0099's tabs). The
structured content is `model_read`'s, with `"source"`: `"provider"`, `"model"` or
`"accessibility"`. Rows from a provider say "read from the application's rows provider"
on the first line instead.

**Decided: this** (2026-12-13). Alternatives: a new tool (`view_read`, or a general
accessibility-tree reader; useful beyond views, but a new tool costs the token budget
and the agent must think of it), or lines in `object_inspect` (as for tabs; but a view
can have thousands of rows, and `model_read` already reads a range).

### 3. Only lists and tables

A tree's children are read as the first level, with a note; reading deeper levels,
`parent` and `expanded` for an accessible tree, `model_locate`, `object_invoke` on an
item, and roles other than the name are not in this design.

**Decided: this** (2026-12-13). They can follow if agents need them; the case seen is
a flat list. A provider's rows are flat too.

### 4. Say so when there is nothing to read

When the object has no provider, no model and no accessible children, the error says
so, and names both ways the application can make its rows readable: a rows provider,
or names for screen readers (which help its users too).

**Decided: this** (2026-12-13).

### 5. The rows provider API

In `Sonde::Gui`, a new public header `<sonde/itemviews.h>`, in the style of
`ObjectTree::addChildrenProvider`:

```cpp
namespace Sonde::ItemViews {

/// One row as the view shows it.
struct Row
{
    QStringList cells;   ///< Each column's text, as shown.
    QRectF rect;         ///< Where it is, in the view's own coordinates; empty if not shown.
    bool selected = false;
    bool current = false;
    QJsonObject data;    ///< Anything else worth reading, as JSON.
};

/// The rows asked for, and what model_read says about the whole view.
struct Rows
{
    int total = 0;          ///< How many rows the view has.
    QStringList headers;    ///< Column headers, if it has any.
    QList<Row> rows;        ///< Rows first to first + count - 1, or fewer at the end.
};

/// Rows of @p view from @p first, at most @p count; std::nullopt if this provider
/// doesn't know the view. Called on the main thread.
using RowsProvider =
        std::function<std::optional<Rows>(QObject *view, int first, int count)>;

/// Adds a provider under @p key; a second one with the same key replaces it.
SONDE_GUI_EXPORT void addRowsProvider(const QString &key, RowsProvider provider);

} // namespace Sonde::ItemViews
```

Sonde maps `rect` from the view's coordinates (a widget's or a Qt Quick item's) to the
window's. Asking for a range lets a view with a million rows give only those read.

**Decided: this** (2026-12-13). Considered: the application wraps its data in a read-only
`QAbstractItemModel` and tells Sonde the view shows it (no new types, but much more code
for the application, and no rectangles), or each item as a stand-in object (design 0052;
every row in the object tree, too heavy for long views).

## Costs and limits

- Qt creates an interface for each object and item queried, and keeps it until the
  object goes. Reading a range creates interfaces for that range only.
- An application's accessibility can be wrong or partial: rows are what it tells screen
  readers, not what it paints. The reply says where they came from, so an agent can
  check with a screenshot when it matters.
- Main thread only, as for models (design 0059).
- One new public header (decision 5); no new tool or argument.

## Testing

A unit test with a painted view and an accessible interface of its own, as in the
spike; the same view with a rows provider too, which wins; a provider for a view with a
model, which wins over the model; a Qt Quick `ListView` with `Accessible.name`; the
error for a view with none of them. An example gets a provider, so the guide shows
real output.
Checked on Dolphin in the field-test environment (only that it works is recorded here).

## Implementation notes

Implemented in "Read views without a model (0101)" (2026-12-13).

- **Which interface holds the rows:** the view's own, or the first below it, breadth
  first and at most three levels down, that is a List, Tree or Table with children: its
  children are the rows. Dolphin's list is its scroll area's one child.
- **A view that is no list to screen readers,** such as a Qt Quick `ListView` whose
  delegates are list items: its rows are the list and tree items below it whose centres
  are inside it, in the tree's order. On Qt 6.8 a Qt Quick item without an accessible
  role has no interface at all, so the items are looked for below its window's
  interface; on Qt 6.12 every item has one. The GCC build on Debian's Qt 6.8 found this,
  and the test's delegates wrap their accessible item in a plain `Item`, which a first
  version, taking the first interface with items as the list, read as one row on 6.12.
- **Lists are read by their children,** even with a table interface: in grid view,
  Dolphin's table interface counted the grid's three columns and no rows, while its
  children were right (checked in the field-test environment). Only the Table role is
  read by rows and columns.
- **A row's state:** `selected`, and `current` from the focused state (Dolphin marks its
  current item so); the description, `checked` and `expanded` are added when given.
- **`find`** searches a page of 500 rows at a time, up to `model_read`'s limit for a
  model; `columns` takes numbers or the provider's headers; `roles` gives a note, and
  `parent` an error.
- **The order** is provider, model, accessibility: `model_read` asks the providers
  before it looks for a model.
- **The description** of `model_read` now says it reads a view's rows without a model;
  it was shortened to stay within the tool list's budget.
- **The example:** the widgets example's colour swatches are painted, with a provider;
  the tools guide shows its real output. It checks the view by objectName, since Sonde
  builds without RTTI too.
- **Tests:** `ItemViewTest` in `tests/gui/test_itemviews.cpp`: a painted view through
  accessibility (order, centres, selection, `find`, paging), a provider before
  accessibility and before a model, a Qt Quick `ListView`, and the error. Checked
  through Sonde on the widgets example: a click at a row's centre selects it. Not yet
  run through `model_read` on Dolphin itself; the Dolphin check above read its
  `QAccessible` interface directly.

## Not in this design

- Reading any widget's accessibility tree, for custom controls that aren't views.
- Acting on a provider's row (selecting or opening it) other than by clicking its
  rectangle.
