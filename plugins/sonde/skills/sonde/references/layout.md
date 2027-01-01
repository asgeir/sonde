<!-- Written by tools/skill_references.py from docs/guide/tools.md: edit those, then run it. -->

# Layout

Read this for why something is the size it is, and what sticks out of its parent or the window. Sections of Sonde's guides, as of Sonde 1.33.0.

## Why is it that size?

`layout_explain` explains a widget's or item's size and place. Its findings
come first, as its message, and again in `notes`:

- smaller than its `minimumSizeHint`, or held at its minimum or maximum
  size, and what set that limit: the widget's own layout, by its
  `sizeConstraint`, or the widget itself, by `setMinimumHeight()` and the like
  or in a `.ui` file;
- clipped by an ancestor, or extends outside its parent;
- overlapped by what is drawn over it, from anywhere in the window, which
  gets the clicks there (`itemsAbove` for Qt Quick, `siblingsAbove` for
  widgets);
- fully transparent, but still taking input;
- without a size hint, which Qt gives as -1: a plain `QWidget` with no layout.

The rest is the data:
- For a widget: size hints, minimum and maximum sizes, size policy, the
  layout it is in, even one nested in its parent's layout (or that no
  layout manages it), and its own layout.
- For a Qt Quick item: its implicit size, anchors, `z` and the clipping
  ancestor.

## What sticks out?

`layout_overflow` answers the same question for a whole panel or window:
which widgets or items below it stick out of it. It lists only the items
that cause the overflow, not the descendants they carry with them:

```
2 item(s) overflow @0x... Pane#panel (380x280 at 10,10):
  @0x... QQuickFlow#flow: bottom +152 px (height 432 > parent 280), drawn outside (+5 descendant(s))
  @0x... QQuickText#caption: right +140 px (width 200 > parent 60), clipped by @0x... QQuickRectangle#clipper (30% visible)
Outside their parent only:
  @0x... QQuickRectangle#shadow: bottom +4 px of @0x... QQuickItem#card (anchors.bottomMargin: -4; height 44 > parent 40) (decoration?)
Open popups:
  @0x... QQuickPopup#tipPopup (from @0x... QQuickItem#opener): bottom +60 px outside the window
```

- **The cause** in brackets is what placed the item: a negative position or
  anchor margin, or a size larger than its parent's. Whether it is intended
  is for you to judge; only a control's background within its negative
  insets (a style's shadow or focus ring) is left out.
- **"drawn outside"** means nothing clips it, so it is drawn over whatever is
  beside the panel (in Qt Quick, `clip` is false by default). **"clipped by"**
  names the ancestor that cuts it off. The line's own numbers are how far it
  goes past the object you asked about; when the ancestor that clips it is
  nearer, how far past that one comes after its name
  (`clipped by ... QWidget#tagsRow, right +42 px past it`).
- **"(decoration?)"** marks items with no children, text or input, such as
  shadows and badges. They are listed last.
- **Scrolling views:** content larger than its `Flickable`, `ListView` or
  `QScrollArea` is what scrolling is for, so it is listed only with
  `scrollable: true`, under "Reachable by scrolling".
- **Popups** (menus, drop-downs, tooltips) opened from the panel are checked
  against their window, or the screen for Qt Widgets and separate-window
  popups.

- **Texts drawn over each other:** with `overlaps: true`, it also lists the
  pairs of visible texts under the root that overlap, such as two labels
  colliding on a map, with the overlapping rectangle and its share of the
  smaller text. A background under its own text isn't listed, nor is a text
  clipped away.

With `window_resize`, you can check it at several window sizes.
