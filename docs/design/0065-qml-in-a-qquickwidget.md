# 0065: QML in a QQuickWidget

| | |
|---|---|
| **Status** | Accepted |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-06 |
| **Related** | [0064](0064-a-guided-tour.md) (the tour, which found this), [0004](0004-gui-integrations-and-input.md) (GUI integrations and input) |

## Summary

QML shown in a `QQuickWidget`, inside a Qt Widgets window, can be found by name and read,
but not driven: input goes to the widget's hidden offscreen window and fails, and the
object tree and `object_at` stop at the widget. This design makes such QML work like QML
in a window of its own. The Qt Quick integration learns where a `QQuickWidget`'s scene is
drawn, from Qt Quick's own `QQuickRenderControl::renderWindowFor()`, so Sonde::Quick
doesn't link Qt Quick Widgets.

## Motivation

Building the tour (0064), whose Qt Quick panel is a `QQuickWidget` in a Qt Widgets window,
with `installQuickIntegration()` and `installQmlTools()`:

| Tool | What it did |
|---|---|
| `object_inspect`, `qml_eval`, `qml_binding` on `levelSlider` | Worked: the spec finds the item by name |
| `input_click` on `resetDialButton` | "QQuickWidgetOffscreenWindow "Offscreen" is not visible" |
| `object_tree` below the `QQuickWidget` | Its `QQmlEngine` and `QQmlComponent`, no items |
| `object_at` on the panel | The `QQuickWidget`, not the item under the point |

Mixing the two is common: an application in Qt Widgets that adds QML for one panel, or one
moving from one to the other (the parts-bin walkthrough ends with the QML window
separate). Such an application today gets half of Sonde in that panel, and the error says
nothing useful.

**Why it fails:** a `QQuickWidget` renders its scene in a `QQuickWindow` that is never
shown, through a `QQuickRenderControl`, and paints the result in the widget. The Quick
integration places an item in `item->window()`, which is that hidden window, so input is
sent there; and the widget's QObject children don't include its items.

**Goals:**
- Every tool that works on QML in a window works on QML in a `QQuickWidget`: the tree,
  specs, input, `object_at`, hover, focus, screenshots of an item, `layout_explain` and
  `layout_overflow`.
- An application needs nothing new: `installQuickIntegration()` covers it.

**Non-goals:**
- **`QQuickWindow`s rendered elsewhere by an application's own `QQuickRenderControl`,**
  into a texture of a 3D scene, say. Those whose render control says where they are
  drawn (`renderWindow()`) work too, for free; others stay as they are.

## Design

### Where the scene is drawn

`QQuickRenderControl::renderWindowFor(window, &offset)` returns the real window that a
`QQuickWindow` is drawn into, and where in it. A `QQuickWidget`'s render control answers
with the widget's top-level window and the widget's position in it. For any other window
it returns null. So, in the Quick integration:
- **An item's geometry** (`objectGeometry()`) is its scene rectangle moved by the offset,
  in the real window. Every tool that places an object, input first, then uses the real
  window.
- **Input goes to the real window,** at that point. Qt Widgets delivers it to the
  `QQuickWidget`, which passes it to its scene, as it does a user's: focus, the widget's
  own handling and event filters on the way all behave as they would.
- **A screenshot of an item** is cut from the real window's.

### The tree

- **A `QQuickWidget`'s children** in the tree are its root item, then its QObject
  children. The integration finds the widget's hidden window among the application's
  `QQuickWindow`s by asking each where it is drawn: the one drawn into the widget's window
  at the widget's position.
- **The hidden window itself isn't shown,** in the tree or in `window_list`, which lists
  only visible windows already.
- **An item's parents** in `object_at`'s "in ..." lines go up through its items to the
  `QQuickWidget`, then through the widgets.

### Finding what is at a point

`object_at`, the hover and "delivered to" lines of input, and `layout_overflow`'s checks
ask the integrations what is at a point of a window. When the Widgets integration finds a
`QQuickWidget` there, the point is moved into its scene and the Quick integration finds the
item, as it does in a window. The Widgets integration knows the widget only by class name
(`inherits("QQuickWidget")`), so Sonde::Widgets doesn't depend on Qt Quick either.

### The tour, tests and guides

- **Unit tests,** in `tests/gui`, built when Qt Quick Widgets is found: a `QQuickWidget`
  in a widgets window; its items in the tree below it; a click on a QML button by spec
  triggers it; `object_at` names the item; an item's screenshot is the right part of the
  window; focus into a `TextField` and typing.
- **The tour** (0064) uses a `QQuickWidget` as decided; its `tour.js` runs in the smoke
  test.
- **Guides:** `using.md` says that an application mixing the two installs both
  integrations; `features.md` a line; the changelog an entry.

## Alternatives considered

- **Link Qt Quick Widgets,** and use `QQuickWidget::quickWindow()` and `rootObject()`.
  Simpler to read, but either Sonde::Quick would pull in Qt Widgets for every QML
  application, or a third library, `Sonde::QuickWidgets`, would need installing.
  `renderWindowFor()` is public Qt Quick API since Qt 5.4, and covers other render-control
  hosts too.
- **Send input to the hidden window directly,** at the item's scene point. It would skip
  the widget: its focus, its handling of the event, and any event filter the application
  installed on it. A user's input doesn't.
- **Show the hidden window in the tree,** between the widget and its root item. More
  literal, but it is an implementation detail of `QQuickWidget`, and an agent would try to
  screenshot or click it.
- **Leave it, and use a QML window in the tour.** The tour would avoid the gap and every
  application with a `QQuickWidget` would keep it.

## Decisions as proposed

1. **Support QML in a `QQuickWidget`** in the Quick integration, through
   `QQuickRenderControl::renderWindowFor()`, without linking Qt Quick Widgets.
   *Alternatives:* link it, in Sonde::Quick or a new `Sonde::QuickWidgets`.
2. **Input goes to the real window,** through the widget, as a user's does.
   *Alternative:* to the hidden window.
3. **In the tree, a `QQuickWidget`'s root item is its child;** the hidden window isn't
   shown. *Alternative:* show the hidden window between them.
4. **Hit-testing descends into the widget's items:** `object_at`, hover, delivery lines
   and `layout_overflow`. *Alternative:* input and the tree only, for now.
5. **The release:** 1.11.0, with the tour. *Alternative:* a release of its own.

## Decisions

All five settled as recommended (2026-12-06).

1. **Support QML in a `QQuickWidget`** in the Quick integration, through
   `QQuickRenderControl::renderWindowFor()`, without linking Qt Quick Widgets.
2. **Input goes to the real window,** through the widget, as a user's does.
3. **In the tree, a `QQuickWidget`'s root item is its child;** the hidden window isn't
   shown.
4. **Hit-testing descends into the widget's items:** `object_at`, hover, delivery lines
   and `layout_overflow`.
5. **The release:** 1.11.0, with the tour.

## References

- `QQuickRenderControl::renderWindowFor()` and `renderWindow()` in Qt Quick's
  documentation.
- The Quick integration: [quickintegration.cpp](../../src/quick/quickintegration.cpp); the
  hooks: [guiintegration.h](../../src/gui/sonde/guiintegration.h).
