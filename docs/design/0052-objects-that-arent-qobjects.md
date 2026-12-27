# 0052: Objects that aren't QObjects

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Show Graphics View items, and things that aren't QObjects, as stand-ins" (2026-12-04) |
| **Created** | 2026-12-04 |
| **Updated** | 2026-12-04 |
| **Updated by** | [0165](0165-a-stand-ins-own-values.md) (a stand-in's own values) |
| **Related** | [0050](0050-the-nearest-ancestor-in-a-spec.md) (specs), [0048](0048-handing-control-between-user-and-agent.md) (the Graphics View report) |

## Summary

Sonde sees what is a QObject. A Graphics View scene is mostly not: its
items are `QGraphicsItem`s, and an application's own items often paint
several parts of their own, which aren't objects at all. This design lets
such things appear in the tree as **stand-ins**: small QObjects that Sonde
keeps, one for each item or part, carrying its class, its name, its
properties read live, and where it is drawn. Because a stand-in is a
QObject, every tool works on it unchanged: `object_tree`, specs,
`object_inspect`, `object_set`, `object_at`, the input tools, screenshots.
Sonde provides the stand-ins for Graphics View; an application can provide
its own, for custom-painted parts or another reflection system, through one
public API.

## Motivation

**What the report found** (the Graphics View report, 2026-12-04). The
application's map is a `QGraphicsView`. Its aircraft labels are
`QGraphicsItem`s, so `object_tree` with `className` never found one, and
`object_at` stopped at the view's viewport. The agent couldn't inspect an
item's position, visibility or flags, couldn't hit-test, and clicked by
coordinates it worked out from screenshots. Asked what it needed most, in
order:
1. the item tree under its view, with class, position, visibility, flags
   and which item has focus;
2. a proxy item's embedded widget (fixed for clicking in "Find a widget in
   a graphics scene in its view's window", 2026-12-04);
3. which items are under a point;
4. clicking or hovering an item by spec.

It added: most map content isn't a QObject, so plain `QGraphicsItem`s
matter; a scene may hold thousands; and the fields of a label are painted
inside one item, so even a full item tree wouldn't show them without help
from the application.

**The same gap elsewhere.** An application may keep its state in objects
Sonde can't see: protobuf messages, an entity system, a model of its own.
The question was raised whether Sonde should support other reflection
mechanisms (2026-12-04). One extension point, used first by Graphics View,
answers it without a built-in adapter for each.

**Goals:**
- Graphics View items in the tree, in specs, in `object_at` and
  `object_inspect`, and as targets for the input tools and screenshots,
  plain `QGraphicsItem`s included.
- One public API for an application to show things that aren't QObjects,
  with no new tool.
- Nothing renamed or removed; the tool list doesn't grow.

**Non-goals:**
- Focus and hover: design 0053.
- Signals, methods and `object_invoke` on stand-ins: items have none.
- A built-in adapter for any particular reflection library.

## Design

### Stand-ins

A **stand-in** is a QObject that Sonde creates for something that isn't
one, through a children provider (the existing hook that tells the tree an
object's children). It has:
- **a class name**, what `describe()` prints and `isOfClass()` matches,
  with the names of its bases (`FlightLabel`, then `QGraphicsItem`);
- **an `objectName`**, if the thing has a name;
- **properties**, read when asked, so they are never out of date, and
  written through to the thing when it allows (`object_set`);
- **where it is drawn**: a rectangle in its parent's coordinates, so the Gui
  library can place it in a window, as it places a widget.

Sonde keeps one stand-in per thing, so its id stays the same while the
thing lives. When a walk of the tree no longer finds the thing, its
stand-in goes, and its id gives "no live object", as any other.

### The API

In Sonde::Core, `<sonde/standin.h>`:

```cpp
struct StandInFacts {
    QString className;                         // "FlightLabel"
    QStringList bases;                         // {"QGraphicsItem"}
    QString objectName;
    std::function<QVariantMap()> properties;   // read on demand
    std::function<bool(const QString &, const QVariant &)> setProperty; // optional
    std::function<QRectF()> rect;              // in the parent's coordinates; optional
};

// The stand-in for the thing @p key below @p parent: the same object each call while it
// lives, with @p facts.
QObject *ObjectTree::standIn(QObject *parent, quintptr key, const StandInFacts &facts);
```

An application adds stand-ins from its own children provider:

```cpp
ObjectTree::addChildrenProvider("flightLabelFields", [](QObject *o) -> std::optional<QObjectList> {
    auto *label = labelFor(o);              // the application knows its stand-ins
    if (!label) return std::nullopt;
    QObjectList fields;
    for (const Field &f : label->fields())
        fields << ObjectTree::standIn(o, f.id, { "LabelField", {}, f.name,
                                                 [&f] { return QVariantMap{{"text", f.text}}; },
                                                 {}, [&f] { return f.rect; } });
    return fields;
});
```

### Graphics View, built in

The Widgets integration provides stand-ins for every `QGraphicsItem` that
isn't a `QGraphicsObject` (those are QObjects already, and are shown as
they are):
- **Where:** a view's items appear under the view, top-level items first,
  then their children, in stacking order. A scene shown by several views
  appears under the first.
- **Class:** see "Assuming little about the application", below: the
  class the application registered for the item's `type()`, else its C++
  class from RTTI when the application has RTTI (`FlightLabel`), else the
  Qt item class its `type()` names (`QGraphicsRectItem`), else
  `QGraphicsItem`; always with the Qt item classes it derives from as
  bases.
- **Properties:** `pos`, `scenePos`, `zValue`, `visible`, `enabled`,
  `opacity`, `selected`, `hasFocus`, `flags`, `toolTip`, `boundingRect`,
  `sceneBoundingRect`, and `data` (the item's `data()` keys); the text of
  text items. Writable: `pos`, `zValue`, `visible`, `enabled`, `opacity`,
  `selected`, `toolTip`.
- **Where it is drawn:** its scene bounding rectangle, through the view
  (as "Find a widget in a graphics scene" does for proxied widgets).
- **`object_at`:** in a view, the topmost item under the point, then the
  application's stand-ins inside it whose rectangle holds the point. The
  reply also names up to five other items under the point.
- **A proxy item** has its embedded widget as its child.

### Assuming little about the application

Sonde is built inside other people's applications, which may turn off
what most code takes for granted. Stand-ins assume nothing they can't do
without, and say what they fell back to:
- **No RTTI** (`-fno-rtti`, `/GR-`): an item's class comes from a name the
  application registers for its `type()`,
  `ObjectTree::nameItemType(QGraphicsItem::UserType + 3, "FlightLabel")`,
  else from the Qt classes `type()` identifies, else `QGraphicsItem`, with
  the `type()` number as a property, so the agent can still tell kinds
  apart and the application can be told what to register. RTTI, where it
  is on, is used only when nothing is registered.
- **No exceptions** (`-fno-exceptions`): nothing in stand-ins throws or
  catches; a property that can't be read is left out.
- **What the application's Qt has:** Graphics View support is in Sonde's
  Widgets integration and needs nothing beyond Qt Widgets.

Whether Sonde as a whole builds and works in an application built
without RTTI or exceptions is checked separately (see References).

### What doesn't change

- No tool and no argument is added. `object_tree`'s `className`,
  `visibleOnly`, `depth` and `root` narrow a large scene, as they do a
  large widget tree, and its object limit applies.
- QObjects are found and described as before.

### Example and tests

A new example, `examples/graphics-scene`: a small chart of a harbour with
boats as plain `QGraphicsItem`s, labels painted in parts (exposed through
the API, as an application would), a `QGraphicsObject`, a text item, and a
proxied line edit. Tests:
- the tree under the view, with plain items, classes and properties;
- a spec by class and by `[property=value]`, and `^` to an item's view;
- `object_at` at an item and at a painted part, and the other items listed;
- `input_click` and a screenshot by spec on an item, through a scaled and
  scrolled view;
- `object_set` on `pos`, and an id that goes when the item is deleted;
- an application's stand-ins with the API;
- a scene of 5,000 items: `object_tree` with a `className` stays within its
  limits and answers in under a second.

## Implementation notes

- **`nameGraphicsItemType()`** is in Sonde::Widgets (`<sonde/widgetsintegration.h>`),
  not `ObjectTree`: the core knows nothing of Graphics View.
- **A stand-in's properties** are dynamic properties, refreshed on each walk
  of the tree; `object_set` writes one, and the stand-in passes it on and
  reads the thing again. `isOfClass()`, `describe()`, the "shown first"
  rule, `^` (through `treeParent()`), `object_inspect`'s class line and
  `object_at`'s parents all know stand-ins.
- **Children, taken together:** for a stand-in, every children provider's
  answer is used, so an application can add its painted parts below
  Sonde's stand-in for an item. Other objects keep the first answer.
- **No pointer from a number:** an item's stand-in is keyed by the item's
  address, which is turned back into a pointer only once the scene is known
  to hold an item there. To make that check cheap for thousands of items,
  each scene's set of items is kept while `Detail::applicationTick()`
  stays the same: it changes on every event the application gets (except
  Sonde's own, to stand-ins) and when `object_set`, `object_invoke` or
  `qml_eval` call the application's code, the only times an item can be
  deleted. 5,000 items: `object_tree` in about 0.35 s here.
- **`object_at`** asks a new hook, `GuiIntegration::objectsAt()`, for what
  else is under the point. An application's painted parts are found one
  level below their item.
- **The input tools' delivery report** no longer says a press "did not
  reach" an item: items get events from the scene, which the report can't
  follow.
- **No RTTI:** classes come from a registered name first; RTTI is used only
  where the compiler says it is on (`__cpp_rtti`, `__GXX_RTTI`,
  `_CPPRTTI`); text items are told by `type()`, proxies with
  `toGraphicsObject()` and `qobject_cast`. Building all of Sonde without
  RTTI is a task of its own (References).

## Decisions as proposed

1. **How non-QObjects appear.** Settled; see below.
2. **A public API.** Settled; see below.
3. **Where items appear.** Settled; see below.
4. **An item's class.** Settled, with a change; see below.
5. **Writes.** Settled; see below.
6. **A large scene.** Settled; see below.

The options as proposed, with the recommendation first:

1. **How non-QObjects appear:** as stand-in QObjects, so every tool works
   on them. *Alternatives:* a node type beside QObject in the core, taken
   by every tool (a rewrite of every tool and of the public ObjectTree API,
   which 1.x can't break); or tools of their own for items (`item_tree`,
   `item_at`: bytes in the tool list, at its budget, and the agent has two
   ways to do everything).
2. **A public API:** `ObjectTree::standIn()` with `StandInFacts`, for
   applications too, through the existing children providers.
   *Alternative:* Graphics View only, inside Sonde (the painted fields in
   the report, and other reflection systems, would stay out of reach).
3. **Where items appear:** under the view that shows them. *Alternative:*
   under the scene (the scene is often not in the tree at all, and an agent
   looks at the view).
4. **An item's class:** its C++ class from RTTI, with the Qt item class as
   a base. *Alternatives:* `QGraphicsItem` and its `type()` number (true but
   useless in a spec); or only items an application registers (nothing
   would show by default).
5. **Writes:** `object_set` on the item's own state (`pos`, `visible`,
   ...), and on an application's stand-in when it gives a setter.
   *Alternative:* read-only stand-ins (the agent can't move or hide an
   item to test a fix).
6. **A large scene:** the existing filters and limits, no new argument.
   *Alternative:* a `region` argument on `object_tree` (useful on a map,
   but bytes in the tool list; `object_at` and `root` cover most of it).

## Decisions

All six settled as recommended (2026-12-04), decision 4 with a change.

1. **How non-QObjects appear:** as stand-in QObjects, so every tool works
   on them.
2. **A public API:** `ObjectTree::standIn()` with `StandInFacts`, for
   applications too, through the existing children providers.
3. **Where items appear:** under the view that shows them.
4. **An item's class:** a name the application registers for its
   `type()`, else its C++ class from RTTI where the application has RTTI,
   else the Qt class its `type()` names, else `QGraphicsItem`; with the Qt
   item classes as bases. The change: assume as little as possible about
   how the application is built, and have a fallback ready for each thing
   it may have turned off (no RTTI, no exceptions), as "Assuming little
   about the application" says.
5. **Writes:** `object_set` on the item's own state, and on an
   application's stand-in when it gives a setter.
6. **A large scene:** the existing filters and limits, no new argument.

## Alternatives considered

- **Adapters for reflection libraries** (RTTR, Boost.Describe, protobuf
  descriptors): each a dependency or a build option, for few users. The
  API lets an application write the few lines its own system needs.
- **Wrap every item in a QGraphicsObject in the application.** Changes
  the application, costs memory per item, and still leaves painted parts.

## References

- The Graphics View report and its follow-up answers (private, 2026-12-04),
  items 1 to 3 of "what hindered".
- The question of other reflection mechanisms (2026-12-04). A pattern
  language for binary layouts (ImHex's) was considered for objects that
  aren't Qt's, and left to a plugin of its own: reading C++ objects in
  memory by layout is unsafe and depends on the compiler, and stand-ins get
  the same data from the application, which knows its types.
- Building Sonde in an application without RTTI or exceptions: to be
  checked, and made to work where it doesn't, as a task of its own
  (2026-12-04).
