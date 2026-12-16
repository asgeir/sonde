# 0108: Delegates a view let go

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-14 |
| **Updated** | 2026-12-14 |
| **Implemented in** | "Tell the rows a Qt Quick view let go from live ones (0108)" (2026-12-14) |
| **Updates** | [0003](0003-object-tree.md) (what `object_tree` lists) |
| **Related** | [0100](0100-reading-values.md) (`visibleOnly` and the hidden-subtree note), [0092](0092-tools-that-do-what-they-say.md) (input that does what it says) |

## Summary

A Qt Quick `ListView`, `GridView` or `TableView` doesn't always destroy a delegate it no
longer shows. A delegate whose row was removed stays while its remove transition runs,
and with `reuseItems` a delegate goes into a pool, where it waits, still a child of the
view and still `visible`, until the view reuses or drains it. Qt hides it by culling it,
a private flag no tool of Sonde's reads, so `object_tree` lists it like a live row,
`object_inspect` says nothing is wrong with it, and `input_click` on it clicks whatever
row is now at its place. This design has Sonde ask the view whether the delegate is still
one of its items, through the view's public `itemAtIndex()` or `itemAtCell()`, and treat
one that isn't as hidden: left out of the tree by default and named in its
hidden-subtree note, marked when listed, and refused as a target for input.

## Motivation

In a KDE field test on KClock (2026-12-11), a deleted alarm's delegate lingered in
`object_tree` as "(disabled)" until it was destroyed: the delegate's own `enabled`
followed its alarm, which was gone. Nothing in the line said it was no longer a row.

Reproduced on the quick demo through `ui_open`, with three lists of three rows, each
losing its first row:

| List | After `remove(0)` |
|---|---|
| Plain `ListView` | the delegate is gone at once |
| With a 20 s remove transition | `a0` listed like `a1` and `a2`, its `index` -1, its `opacity` falling |
| With `reuseItems: true` | `r0` listed like `r1` and `r2`, its `index` -1, `visible` true, at `y` 0, where `r1` now is |

`input_click {"object": "reuse-r0"}` then said "Clicked ... on ... text=\"r1\"": the
agent asked for one row and clicked another. Its delivery note said the press didn't
reach `r0`, but not why, and the click had happened.

A second case doesn't involve removal at all. A 50-row list with `reuseItems`, scrolled
by 400 pixels, kept `row-0` in its pool: listed first, named `row-0`, its `index` still 0,
while `itemAtIndex(0)` is no item at all. So `index` -1 alone doesn't find every
lingering delegate.

Qt 6.8's source says why they look alive. `QQuickItemViewPrivate::releaseItem()`
(qquickitemview.cpp) calls `FxViewItem::setVisible(false)` on a pooled item, which sets
`QQuickItemPrivate::culled` and clears `isAccessible`, and leaves `visible` alone; an item
released without the pool, but not destroyed, is culled the same way. A removed row's
model item gets `setModelIndex(-1, ...)` (qqmldelegatemodel.cpp). `TableView` releases its
pooled items through the same `setVisible(false)` (qquicktableview.cpp).

## Prior art

### The MCP specification

Checked against revision 2026-07-28
([specification](https://modelcontextprotocol.io/specification/2026-07-28)): nothing
targets how a server describes its own application's objects. *Not applicable;* no
message or field of the protocol changes.

### Other prior art

- **Qt's item views**
  ([qquickitemview_p.h, 6.8](https://github.com/qt/qtdeclarative/blob/6.8/src/quick/items/qquickitemview_p.h),
  [qquicktableview_p.h](https://github.com/qt/qtdeclarative/blob/6.8/src/quick/items/qquicktableview_p.h)):
  `itemAtIndex(int)` (since 5.13) and `itemAtCell(int column, int row)` are
  `Q_INVOKABLE`, so callable through the meta-object without Qt's private headers, and
  return only the items the view holds as its own. *Used* (D1).
- **`QQuickItemPrivate::culled`**
  ([qquickitemviewfxitem.cpp](https://github.com/qt/qtdeclarative/blob/6.8/src/quick/items/qquickitemviewfxitem.cpp)):
  what Qt itself uses. *Not suitable:* private API, which Sonde doesn't use
  ([signalspy.cpp](../../src/core/signalspy.cpp) says why).
- **GammaRay's Qt Quick inspector**
  ([quickitemmodel.cpp](https://github.com/KDAB/GammaRay/blob/master/plugins/quickinspector/quickitemmodel.cpp)):
  flags an item invisible when `isVisible()` is false or its opacity is 0, and out of
  view by its geometry. *Not suitable:* a pooled delegate passes both, so GammaRay lists
  it as a live one too.

## Decisions

### D1. How Sonde tells that a view let a delegate go

- **A (recommended): ask the view.** For an item whose parent is a view's
  `contentItem`, and whose QML context object is a delegate model item (it has an `index`
  property, or `row` and `column` for a table), call the view's `itemAtIndex(index)`, or
  `itemAtCell(column, row)`, through `QMetaObject::invokeMethod`. If the answer isn't the
  item, the view has let it go. It finds all three cases above, with public API only,
  and costs one call per delegate listed.
- B: read `QQuickItemPrivate::culled`. Exact, and it would find culled items outside
  views too; but it needs `Qt::QuickPrivate`, whose layout can change in any Qt release.
- C: `index` is -1. Public and cheap, but misses a delegate pooled by scrolling, which
  keeps its old index.

*Decided (2026-12-14):* A, as recommended.

### D2. What `object_tree` does with one

- **A (recommended): treat it as hidden.** It is left out like a hidden subtree: named in
  the note at the end, with "(released by its view)" in place of "(hidden)", and listed
  with that mark when `visibleOnly` is false or `root` names it. The agent sees the rows
  a user sees, and can still find the others when it is looking for them, as KClock's
  scorer was.
- B: list it, marked. Nothing is left out, but the list still reads as more rows than
  there are, and a mark is easy to miss among many lines.
- C: leave it out entirely, through Quick's children provider. Simplest, but then nothing
  can find it, though it exists and may be what an agent's earlier id names.

Either A or B needs a way for Sonde::Quick to tell core's `object_tree` why an object
isn't shown. That is a new public hook in `sonde/objecttree.h`, beside the children and
inspect providers: `addHiddenProvider(key, provider)`, the provider returning a reason or
an empty string. Adding is allowed in 1.x.

*Decided (2026-12-14):* A, as recommended.

### D3. What input and `object_inspect` do with one

- **A (recommended): refuse it, and say why.** The Quick integration's `objectGeometry()`
  fails with "... was released by its view (pooled for reuse, or being removed): it
  isn't one of the view's rows now", as it fails for a hidden item, so every tool that
  aims at an object refuses it; `object_at` passes over it, as over a hidden item; and
  `object_inspect` adds the same reason to its notes.
- B: only `object_inspect`'s note. Input would go on clicking whichever row is under the
  released one.

*Decided (2026-12-14):* A, as recommended.

## Design

Assuming the recommendations.

A function in Sonde::Quick, `releasedByView(const QQuickItem *)`, returns true when the
item's parent item is the `contentItem` of a `QQuickItemView` or `QQuickTableView`
(checked with `inherits()`, since neither class is public), its QML context's context
object has an `index` property (or `row` and `column`), and the view's `itemAtIndex()` (or
`itemAtCell()`) returns another item or none. The view's own items, its header, footer,
highlight and section delegates are never released: they are found by the view, or have
no such context object.

Core gains `ObjectTree::addHiddenProvider()` and `removeHiddenProvider()`. The hidden test
in `object_tree` (now `visible` false) asks the providers too, and the note names the
reason each gives. `describe()` adds the reason instead of "(hidden)" when a provider
gives one. Sonde::Quick registers a provider that gives "released by its view" for such
items.

`objectGeometry()` refuses a released item, and `object_at`'s hit test (`deepestItemAt()`)
skips one, as it does a hidden item. `itemNotes()` adds the reason.

Tests, in `tests/gui`: a `ListView` with a remove transition, and one with `reuseItems`
both removed from and scrolled; a `TableView` with `reuseItems` scrolled. For each,
`object_tree` leaves the released delegate out and names it, lists it marked with
`visibleOnly` false, `input_click` on it fails with the reason, and the live delegates
are untouched.

## Open questions

- A `PathView` or a `Repeater` destroys what it removes, so neither needs this; a view
  of another kind that pools items would need its own lookup.

## Implementation notes

- **A delegate with required properties has no model item in its context.** Qt clears
  the context object when it sets a delegate's required properties
  (qqmldelegatemodel.cpp), so the index D1 reads from the model item isn't there. The
  index comes from the model item when the context has one, else from the delegate's
  own `index` (or `row` and `column`) properties, which a required-property delegate
  declares; with neither, Sonde asks the view what it holds at the delegate's centre
  (`itemAt()`, or `cellAtPosition()` and `itemAtCell()`), and leaves an item with no
  size alone, since it can't be told from a neighbour there.
- **Which children of the content item are delegates.** A ListView's header, footer
  and highlight, and its section delegates, are children of its content item too, with
  no index. Sonde leaves out the view's `headerItem`, `footerItem` and `highlightItem`,
  an item made in a context with a `section` property, and anything without the view's
  attached object (`ListView.view`, found through `qmlAttachedPropertiesFunction()`,
  none created). A TableView makes its attached object only when the delegate uses it,
  so for a table its absence rules nothing out.
- **The note is `layout_explain`'s, not `object_inspect`'s.** `itemNotes()` belongs to
  `layout_explain`; `object_inspect` shows the reason on its first line, through
  `describe()`, as it shows "(hidden)".
- **The motivation said `input_click` gave no sign.** It did: its delivery note said the
  press didn't reach `r0`; the output had been cut short when it was read. The
  sentence is corrected; the click still happened, which is what D3 changes.
- **`isShown()` in spec matching uses the providers too,** so a spec matching a pooled
  delegate and a live one picks the live one, and the several-matches note marks the
  other with its reason.

## References

- [docs/rough-edges.md](../rough-edges.md): "a deleted delegate lingers in `object_tree`"
  (2026-12-11).
