<!-- Written by tools/skill_references.py from docs/guide/tools.md: edit those, then run it. -->

# Finding what to look at

Read this for an object spec that matches nothing or too much, rows and cells of views and models, Graphics View items, coordinates and screenshots. Sections of Sonde's guides, as of Sonde 1.34.0.

## Object specs

Tools that act on an object take an *object spec*:

| Spec | Finds |
|------|-------|
| `@0x7f8e4c00a0` | The object with that id. Ids appear in the output of `object_tree`, `object_at` and `window_list`. |
| `saveButton` | The first object whose `objectName` *or* class name is `saveButton` |
| `#saveButton` | The first object whose `objectName` is `saveButton` |
| `QPushButton` | The first object that inherits `QPushButton` |
| `ControlPanel` | The first object of a type written in QML (`ControlPanel.qml`). Qt names its class `ControlPanel_QMLTYPE_11`, with a number that changes from run to run; the QML name matches it. Built-in QML types go by their C++ class: `QQuickFlow` for `Flow`. |
| `s1.video.1.decode` | A bare name that isn't a C++ identifier, such as one with dots, is an objectName: the same as `#s1.video.1.decode` |
| `QPushButton#save` | Class and objectName together |
| `QPushButton[text=Save]` | Class plus a property value. `&` mnemonics are ignored, so `Save` matches `&Save`. |
| `[text=Save]` | Any object with that property value |
| `QLabel[text*=marked]` | Part of a value: the text contains `marked`, in any case, `&` ignored |
| `settingsDialog/QPushButton[text=OK]` | A path: each part is searched below the previous match |
| `[callsign=ICE123]/FreeTextEditor` | The editor inside the object whose `callsign` is ICE123 |
| `[coordinate]` | Any object that has a `coordinate` property, whose value isn't null |
| `#altitudeLabel/^[coordinate]` | Up instead of down: a part starting with `^` is the nearest ancestor of the previous match that fits it, here the nearest one with a `coordinate`. "Ancestor" means as `object_tree` shows it: a Qt Quick item's visual parent. (design [0050](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0050-the-nearest-ancestor-in-a-spec.md)) |
| `@0x7f8e4c00a0/^QDialog` | A path can start with an id: the dialog that object is in |

Searches go breadth-first from the top-level windows, so "first" means the
match closest to the top. A visible object comes before a hidden one: a
hidden object is used only when nothing visible matches, so a class name
finds the widget on screen, not one in a hidden find bar. Among several
actions (`QAction`), one that is on screen now, in an open menu, in a menu
bar or as a button, comes before one that isn't: an application may keep the
actions of a menu it has deleted, and `QAction[text=Copy]` then finds the entry
of the menu that is open. The note below says "the first one on screen" (design
[0145](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0145-the-action-that-is-on-screen.md)).

When a spec matches more than one object, the reply ends with a note that
says how many matched, which one was used, and the ids of up to three
others:

```
Note: 'QLineEdit' matched 3 objects (1 hidden); used @0x7f8e4c00a0, the first visible one. Others: @0x7f8e4c01b0 (hidden), @0x7f8e4c02c0. Give an id or a longer spec to pick another.
```

The note comes once a session for each spec: the same spec in the same
session says nothing more, unless it then means another object, when the
note comes again.

An action shown in a menu or tool bar but owned outside the object tree, as a
KDE application's `KActionCollection` owns its actions, is found by its
`objectName` too: `object_inspect {"object": "renamefile"}` finds the action
`action_list` lists as `renamefile`.

Giving your important widgets and QML items an `objectName` makes them
much easier to target.

An id is only accepted while that object still exists. Sonde checks that the
object is still in the tree before using it, so a stale id gives an error
rather than a crash. An id is the object's address, and the application may
later make another object at the same address. That object gets another id,
the address with a suffix (`@0x7f8e4c00a0~2`), and the old id still gives the
error "has been destroyed", so a kept id never acts on the wrong object.
An id needs its `@`: without it, `0x7f8e4c00a0` reads as a class name, and the
error says to add the `@`.

A class name is the full one, with its namespace: `Konsole::TerminalDisplay`,
not `TerminalDisplay`. When `object_tree`'s `className` matches nothing, it says
so, and names the classes it passed that have the name in a namespace.

`object_tree` with `className` says where each match is: its nearest ancestor
that isn't one of Qt's `qt_` helpers or a plain `QWidget` or `QQuickItem` with no
name. In parts-bin:

```text
@0xa032d1410 QScrollBar (hidden) in @0xa02ed5d10 QHeaderView
@0xa03048c60 QScrollBar (hidden) in @0xa03048c00 QTableView#partsTable
@0xa03048cc0 QScrollBar in @0xa03048c00 QTableView#partsTable
```

Two panes of the same class are told apart by the ancestor's id. With
`visibleOnly` passed, the hidden subtrees it left out are only counted,
`(6 hidden subtree(s) left out.)`; when `visibleOnly` is on by default, they
are listed, since you may not know they were left out.

### Rows a view let go

A Qt Quick `ListView`, `GridView` or `TableView` keeps some delegates it no
longer shows. With `reuseItems`, a delegate whose row was removed, or that
scrolled out of view, waits in a pool, still visible to Qt but not drawn; a
removed row's delegate stays while its remove transition runs. `object_tree`
treats each as hidden: it is left out, and named in the note with
"(released by its view)" (design
[0108](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0108-delegates-a-view-let-go.md)):

```text
(1 hidden subtree(s) omitted: @0x814b28e00 ItemDelegate_QMLTYPE_49#reuse-r0 text="r0" (released by its view): 3 object(s). Pass visibleOnly=false, or root=<id>, to include them)
```

The input tools refuse such a delegate, and anything inside it, and
`object_at` passes over it to the row now in its place:

```text
@0x814b28e00 ItemDelegate_QMLTYPE_49#reuse-r0 was released by its view (pooled for reuse, or being removed): it isn't one of the view's rows now
```

`object_inspect` says so on its first line, and `layout_explain` in its notes.
Sonde asks the view whether it still holds the delegate, through its
`itemAtIndex()` or `itemAtCell()`.

## Tables, lists and trees

The data in a `QTableView`, `QListWidget`, `QTreeView`, `QComboBox` or a Qt
Quick `ListView` / `TableView` lives in an item model. That is not in
`object_inspect`, and its items are not QObjects, so read it with
`model_read`, giving the view. It reads a `QAbstractItemModel`, or a view or
combo box that shows one; a model of another kind, such as a KDE
`KItemModelBase`, can't be read this way. In the parts-bin example, with `rows: 2` and
`roles: ["display"]`, `sonde model_read` prints:

```
@0x1059cfea0 QSortFilterProxyModel#inventoryFilter, 10 row(s) x 5 column(s), shown by @0x849400a20 QTableView#partsTable. More rows: use 'row' and 'rows' to page, or 'find'.
{
    "columnCount": 5,
    "headers": ["SKU", "Part", "Qty", "Unit price", "Value"],
    "model": "@0x1059cfea0",
    "more": true,
    "rowCount": 10,
    "rows": [
        {"cells": [{"display": "R-10K"}, {"display": "Resistor 10 kΩ"}, {"display": 240},
                   {"display": "$0.02"}, {"display": "$4.80"}], "row": 0},
        ...
    ]
}
```

(Shown here with the arrays on one line; `sonde` prints one item per line.)

- Each cell gives its display text, plus the model's own roles (those at
  `Qt::UserRole` and above, as models written for QML have). Ask for others
  with `roles`: `display`, `edit`, `toolTip`, `statusTip`, `whatsThis`,
  `checkState`, `decoration`, `textAlignment`, or any of the model's role
  names. A model that answers its row's roles in every cell, as parts-bin's
  does, repeats them in each one; the message then names them and
  suggests `roles`. For such a table, give `roles: ["display"]` to read
  only what each cell shows: the description of `roles` says so, because
  agents misread the long form
  ([0087](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0087-roles-a-row-repeats.md)).
- `compact: true` gives each cell as its display text alone, `"cells": ["Pump 3", "42"]`,
  rather than `{"display": "Pump 3"}`, for a table whose other roles you don't need: a
  third to half of a row's JSON is the wrapping
  ([0161](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0161-a-compact-model-read.md)). The row keeps its `row`, `centre`,
  `selected` and the rest. It reads display only, so it doesn't go with `roles`. Each
  cell is a string: a number as it reads, `"42"`.
- 50 rows by default. Page with `row` and `rows` (at most 500; `rows: 0` gives only
  the count and the headers), or use
  `find: "text"` to get only the rows that contain it in some column.
- `columns: ["Info", 0]` reads only those columns, by header text or
  number. `find` still looks in every column.
- For trees, `parent: [2, 0]` reads the children of the first child of row 2.
  A row with children has `children: N`, and, read through a tree view,
  `expanded: true` or `false`.
- In Qt Quick only C++ models (derived from `QAbstractItemModel`) can be
  read; a JavaScript array or a number as `model` can't.

To click a cell, ask where it is first. `model_locate` scrolls it into view
(unless `scroll: false`) and returns its rectangle and centre in window
coordinates:

```
Cell (3, 1) "Capacitor 10 µF" is in @0x84969a940 QMainWindow "Parts Bin", in window coordinates. Click it with input_click {"window": "@0x84969a940", "x": 160.5, "y": 162.5}.
{
    "centerX": 160.5,
    "centerY": 162.5,
    "height": 29,
    "width": 141,
    "window": "@0x84969a940",
    "x": 90,
    "y": 148
}
```

A Qt Quick view only creates delegates for the rows on screen, so there
`model_locate` scrolls (`positionViewAtIndex`) and then asks the view for
the delegate.

To click a column header, to sort say, ask for the section with `header`:
`{"object": "packetList", "header": "horizontal", "column": 6}`, or
`"vertical"` with `row` for a row header. This works for widget views; in
Qt Quick a `HorizontalHeaderView` is an ordinary item, found by spec. A
click on a header says which section it hit in its delivery report.

A view's own methods take cells too. Where a method wants a `QModelIndex`,
`object_invoke` takes a cell of the view's model, with `column` and
`parent` as in `model_read`:

```json
{"object": "treeView", "method": "expand", "args": [{"row": 3}]}
{"object": "treeView", "method": "setCurrentIndex", "args": [{"row": 1, "parent": [3]}]}
```

The other way round, a `QModelIndex` in anything Sonde reports, such as a signal's
arguments, a property or a method's return value, is written as the same cell, with the
model it belongs to: `{"row": 1, "column": 0, "parent": [3], "model": "@0x6000…"}`. It can
be passed back to `object_invoke` as it is. With a proxy model, `model` says whose row it
is. A signal's cell is the one at the time the signal came, even if rows have moved
since. An invalid index is `null`, and a `QItemSelection` (from `selectionChanged`) is a
list of ranges, `{"top", "left", "bottom", "right", "parent", "model"}`, at most 50.

### Views without a model

Some views paint their items from data of their own, with no
`QAbstractItemModel`: Dolphin's file view, timelines, chat logs. `model_read`
reads their rows too (design
[0101](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0101-item-views-without-a-model.md)), from the first of:

1. **A rows provider** the application registered for the view
   ([extending](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/extending.md#rows-of-a-view-without-a-model)), even if the view
   also has a model.
2. **The item model** the view shows, as above.
3. **What the view tells screen readers,** through `QAccessible`. Sonde reads
   it without turning accessibility on, and with no screen reader running.

The first line says which. In the widgets example, whose colour swatches are
painted, with a provider:

```text
@0xac54e8640 QWidget#swatchStrip: read from the application's rows provider: 3 row(s) x 2 column(s).
```

and each row has its cells, its `centre` and `rect` in window coordinates for
`input_click`, and `selected` or `current` when it is:

```json
{"row": 1, "cells": [{"display": "Teal"}, {"display": "#008080"}],
 "centre": {"x": 236, "y": 103}, "rect": {"x": 178, "y": 87, "width": 116, "height": 32}}
```

Through accessibility, a row has the item's name as its one cell, and its
description, `checked` and `expanded` when it gives them. `row`, `rows`,
`find` and `columns` work as for a model; the rows are a flat list, so
`parent` doesn't apply, and of a tree only the first level is read. The rows
are what the application tells screen readers, not what it paints: when that
matters, check with a screenshot. A view with neither says so, and how the
application can give its rows.

## Graphics View, and things that aren't QObjects

Most of a Graphics View scene isn't QObjects: its items are
`QGraphicsItem`s. Sonde shows each as a **stand-in**, a QObject it keeps
for the item, under the view that shows it (design
[0052](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0052-objects-that-arent-qobjects.md)):

- **In the tree and in specs,** by class: the name the application
  registered for the item's `type()`, else its C++ class where the
  application has RTTI, else the Qt item class (`QGraphicsRectItem`), and
  always `QGraphicsItem` as a base. `Boat[toolTip=Skadi]`, `QGraphicsItem`,
  and `^QGraphicsView` up from an item, all work. `QGraphicsObject`s are
  QObjects already and appear as they are; a proxy item shows its widget.
- **Properties,** read live: `pos`, `scenePos`, `zValue`, `visible`,
  `enabled`, `opacity`, `selected`, `hasFocus`, `flags`, `toolTip`,
  `boundingRect`, `sceneBoundingRect`, `type`, `data` and a text item's
  `text`. `object_set` writes `pos` (`{"x": .., "y": ..}`), `zValue`,
  `visible`, `enabled`, `opacity`, `selected` and `toolTip`. They are the
  item's own, without QObject's `objectName`, and `state_diff` compares them
  (design [0165](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0165-a-stand-ins-own-values.md)).
- **`object_at`** in a view gives the topmost item under the point, and
  names up to five others: `also under it: ...`.
- **The input tools and screenshots** take an item by spec, through the
  view's scale and scroll, and through its own transformation: an item that
  ignores the view's zoom (`ItemIgnoresTransformations`) is aimed at where
  it is drawn. A scene in several views is aimed through the first visible
  view that shows the item. An item outside every view's visible part is an
  error, "... is outside the visible part of the view; scroll it into view
  first": no tool scrolls on its own (design
  [0092](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0092-tools-that-do-what-they-say.md)).
- **A missed item is reported.** An item gets its events from the scene, not
  as a QObject, so the delivery report shows the view's viewport. Instead,
  the tool looks at what is on top at the point before it delivers: if that
  is neither the item nor inside it, such as another item covering it, the
  reply ends with "the press did not reach ...".
- **Parts an application paints itself,** such as the fields of a label,
  appear below their item when the application gives them stand-ins
  ([extending.md](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/extending.md#showing-things-that-arent-qobjects)).

A large scene is narrowed as a large widget tree is: `object_tree` with
`root`, `className`, `visibleOnly` and `depth`.

## Coordinates and screenshots

- Mouse tools take **window coordinates** in logical pixels, measured from the
  top-left corner of the window's content area, which is the same coordinate
  system as `QWidget::mapTo(window(), ...)`. Pass `object` instead of `x`/`y`
  to target the centre of an object; pass both to target a point relative to
  the object's top-left corner. A `QCheckBox` or `QRadioButton` wider than its
  label ignores a click past the label's end, so for those, `object` alone
  clicks the box and label instead of the centre.
- A window `width` wide holds `x` from 0 to `width - 1`: `x` equal to `width`
  (or `y` to `height`) is outside it, and refused
  ([0092](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0092-tools-that-do-what-they-say.md)). The error says
  where the window is on the screen, so a point from `xdotool` or a
  screenshot of the whole screen can be converted: subtract the window's
  position ([0099](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0099-what-input-did.md)).
- **A tab of a `QTabBar`** isn't an object. `object_inspect` of the tab bar
  lists each tab with its text, centre and rectangle in window coordinates;
  click the centre with `input_click {"window": ..., "x": ..., "y": ...}`:

  ```
  tabs (window coordinates): 3
  tab 0: "Home", centre (33, 455), rect (0, 440, 67x31), current
  tab 1: "tmp", centre (94, 455), rect (67, 440, 55x31)
  tab 2: "usr", centre (147, 455), rect (122, 440, 51x31)
  ```
- **A section of a `QHeaderView`** isn't an object either. `object_inspect` of
  the header lists its sections in the order shown, each with its column (or
  row), text, centre and rectangle, and which one the view is sorted by; a
  click at a centre sorts or selects as a person's would. In parts-bin:

  ```
  sections (in the order shown, window coordinates): 5
  section 0 (column 0): "SKU", centre (49, 48), rect (10, 39, 80x19)
  section 1 (column 1): "Part", centre (160, 48), rect (90, 39, 142x19)
  ```
- `object_at` passes over Qt Quick Controls' overlay where no popup is: while
  a toast or another popup is open, the overlay covers the window, but a click
  outside the popup reaches what is below, so `object_at` names that. While a
  modal popup is open, the overlay takes the click, and `object_at` names it.
- A widget embedded in a Graphics View scene with a `QGraphicsProxyWidget` is
  in the window of the view that shows it: `object` targets it there, scaled
  and scrolled as the view shows it. Other scene items are stand-ins
  ([Graphics View](#graphics-view-and-things-that-arent-qobjects)).
- `window_screenshot` returns the image at logical resolution, so on a high-DPI
  screen a pixel in the image is a pixel in window coordinates. If the window
  is larger than `maxSize` (default 1024 pixels on the long edge), the image is
  scaled down, and the text that comes with it says how to convert image
  pixels back to window coordinates. It also says how much it was scaled, and
  how to get more detail: pass `maxSize` up to 1568, the most a model like
  Claude sees without scaling the image down itself, or pass `object` to crop
  to one object at full size. A smaller image costs the model fewer tokens.
- **A region** of a window: `x`, `y`, `width` and `height` in window coordinates, or
  `object` with `margin`, logical pixels around it. A region is taken at the window's
  device pixels, so a small one shows its detail, scaled down only to `maxSize`; past the
  window's edge, it is cut to it, and the reply says so
  ([design 0182](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0182-a-screenshot-of-a-region.md)). On the widgets demo, on a
  screen with 2 device pixels to a logical one:

  ```bash
  sonde window_screenshot '{"object":"greetButton","margin":6}'
  ```

  ```text
  @0x79f3336f0 QPushButton#greetButton text="&Greet" and 6 px around it, 816x88 px. Window coordinate = (6 + px / 2, 170 + py / 2) for image pixel (px, py).
  ```
- A screenshot of an object shows the part of it you can see. When a parent
  that clips cuts it off, or the window's edge does, the reply says how much is
  visible, what cuts it off, and where the whole object is; the coordinates are
  those of the visible part. An object none of which is visible is refused.
  `object_at` refuses a point outside the window, as `input_click` does
  ([0066](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0066-clipped-objects-and-points-outside.md)).
- Screenshots are rendered by the application itself (`QWidget::grab()`,
  `QQuickWindow::grabWindow()`), so they work for windows that are covered by
  other windows, and need no screen-recording permission.
- A screenshot shows one window. Popups in a window of their own, such as a
  Qt Widgets combo box's list or menu, aren't in it; the reply names their
  windows so you can capture them too.
