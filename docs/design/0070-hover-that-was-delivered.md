# 0070: Hover that was delivered

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-07 |
| **Updated** | 2026-12-07 |
| **Implemented in** | "Say what stopped hover, rather than claim it" (2026-12-07) |
| **Updates** | [0053](0053-focus-and-hover.md) (hover in the pointer tools' replies) |
| **Related** | [0052](0052-objects-that-arent-qobjects.md) (stand-ins) |

## Summary

The pointer tools' "Hover:" line (0053) says which items the pointer entered
and left. It works that out from geometry: the items under the pointer that
accept hover. It never asks whether Qt delivered a hover event. When something
stops Qt delivering hover, such as an item that has grabbed the mouse, the
reply says "entered" for an item that got no hover enter. When the hover
arrives later, on a move of a few pixels, the reply says nothing. This design
has the pointer tools check what stops hover before they claim it, and
remember what they last reported. It also keeps the cursor that
`QCursor::pos()` reads in step with the pointer on the offscreen platform,
where it otherwise stays put.

## Motivation

**What the report found** (a follow-up to the Graphics View report,
2026-12-07). An agent was finding out why an editor, embedded with a
`QGraphicsProxyWidget` in a custom item, jumped when the pointer went over
it. A single `input_move` into the item gave it no hover enter, so a whole
scripted scenario ran with no hover. Moving in small steps worked. The agent
asked for a note in the reply when an item that accepts hover got no enter,
or a `steps` argument on `input_move`. The application ran offscreen.

**What a reproduction showed** (a test scene: a hover item holding a proxied
`QTextEdit`, in a window with other widgets, driven by `input_move`):

- A single jump delivers the hover enter. This holds from another widget,
  from empty scene space, onto the proxy, as the first move, after a click
  into the editor, in a scaled and rotated view with an item that ignores
  transformations, and across an overlapping item that takes hover too.
  It holds offscreen, on macOS with Qt 6.12 and on Linux with Qt 6.8.2.
  In each case the "Hover:" line matched what the item counted.
- **While another item has grabbed the mouse,** the scene sends moves to
  that item and does no hover at all (`QGraphicsScene::mouseMoveEvent`).
  The jump delivers no hover enter, but the reply says
  `Hover: entered … HoverBox`. Once the grab ends, the next small move
  delivers the enter, and the reply says nothing about hover: by geometry,
  nothing changed. Both halves match the report.
- **Offscreen, `QCursor::pos()` doesn't follow the pointer.** Sonde moves
  the pointer with `qt_handleMouseEvent()`, as QTest does, so Qt's own record
  of it follows. The platform cursor that `QCursor::pos()` reads stays at
  (10, 10). `QGraphicsItem::isUnderMouse()` reads it, and so does any
  application code that asks where the cursor is, in a hover handler or a
  zero-delay timer, say. On the offscreen platform, that code sees the
  pointer somewhere else.

Whether the application in the report had a mouse grab, or code that read
`QCursor::pos()`, isn't known. Either would explain what it saw, and Sonde
said nothing about either.

**What can be observed.** An application-wide event filter sees the scene
receive each mouse move, and sees hover events sent to a `QGraphicsObject`
(a proxy, say). It doesn't see hover events sent to a plain `QGraphicsItem`,
which is what most custom items are. `isUnderMouse()` is geometry against
`QCursor::pos()`, so it can't tell either. The scene's list of hovered items
is private API, which Sonde doesn't use.

**Goals:**
- A "Hover:" line that never claims an enter that didn't happen, and that
  reports a hover that arrives on a later move.
- When something stops hover, say what.
- Offscreen, `QCursor::pos()` where the pointer is.

**Non-goals:**
- Simulating a real mouse's trail of tiny moves, or hover while the pointer
  stays still.
- Seeing inside what an item only draws (the report's other gap).

## Design

### What stops hover

Before the reply claims hover, the pointer tools check, at the pointer's
position after the settle time:

- **Graphics View:** `QGraphicsScene::mouseGrabberItem()` of the scene under
  the pointer. While an item holds the mouse, the scene does no hover.
- **Widgets:** `QWidget::mouseGrabber()`, and
  `QApplication::activePopupWidget()` when the pointer isn't in the popup.
  Either way, the move goes to that widget, not to what is under the pointer.
- **Qt Quick:** whatever stops hover there, if anything; the implementation
  finds out with a test, and adds it as a check if there is one.

When one of them holds, the reply names it instead of claiming an enter:

```
Hover: none delivered: @0x... Ruler has grabbed the mouse in @0x... QGraphicsScene; under the pointer and accepting hover: @0x... HoverBox
```

A new hook, `GuiIntegration::hoverBlocker()`, gives each toolkit's answer.

### What was last reported

The pointer tools keep the set of objects the last reply said were hovered,
and compare the next one with that, not with the geometry before the move.
A move that delivered nothing leaves the set as it was. The move a few
pixels on, once the grab has ended, then says `Hover: entered …`.

### The offscreen cursor

On the `offscreen` platform, each pointer tool also calls
`QCursor::setPos()` with the pointer's position, before it sends the move.
Then `QCursor::pos()` and `isUnderMouse()` agree with the pointer. On that
platform, `setPos()` also queues a mouse move of its own to the same point,
which Qt delivers on the next event-loop turn, within the settle time. A
second move to the same point changes nothing that a move doesn't already
change; the guide says it happens. On every other platform, Sonde leaves
the cursor alone: there, it is the user's.

### What the agent reads

- tools.md: what the "Hover:" line rests on, what "none delivered" means,
  and the offscreen cursor.
- No new arguments: nothing in the tool list changes.

### Tests

The test of 0053 checks only the reply, so it passes when hover isn't
delivered. Its items now count the hover events they get, and each test
compares the reply with the count:

- a jump into an item: the item gets one enter, and the reply says
  "entered";
- while another item has grabbed the mouse: no enter, and the reply names
  the grabber; then, after the grab ends, a small move: one enter, and the
  reply says "entered";
- a widget with the mouse grabbed, and an open popup;
- offscreen: after a move, `QCursor::pos()` is the pointer's position and
  the item's `isUnderMouse()` is true.

## Decisions as proposed

The options, with the recommendation first:

1. **What the "Hover:" line rests on:** geometry, as now, but checked
   against what stops hover, and compared with what the last reply
   reported.
   *Alternatives:*
   - Only hover events Sonde saw delivered. Exact where it can see them,
     but it can't see them for a plain `QGraphicsItem`: the case in the
     report.
   - A scene event filter (`installSceneEventFilter()`) on the items under
     the pointer. It sees every item's hover events, but needs a filter item
     added to the application's scene for each move, which shows in
     `items()`, the scene's index and the application's own walks.
   - The scene's private list of hovered items. Exact, but private API,
     which Sonde doesn't use anywhere and which can change with any release.
2. **The offscreen cursor:** move it with `QCursor::setPos()` on the
   offscreen platform, and accept its extra move to the same point.
   *Alternatives:*
   - Leave it, and say in the guide that `QCursor::pos()` doesn't follow
     offscreen. No extra event, but an application that reads the cursor
     still sees it in the wrong place, and the agent has no way to tell.
   - Move it on every platform. On a real display that moves the user's
     own pointer.
3. **A `steps` argument on `input_move`:** not now. With the line above, a
   jump says whether hover was delivered and why not, which is what the
   steps were for. 0053 turned down a `path` argument for the same reason.
   *Alternative:* add `steps`, as `input_drag` has: about 60 bytes of a
   tool list that is at its budget.

## Decisions

All three settled as recommended (2026-12-07). The second was changed while
implementing (2026-12-07): see the implementation notes.

1. **What the "Hover:" line rests on:** geometry, checked against what stops
   hover, and compared with what the last reply reported. Settled as
   recommended (2026-12-07).
2. **The offscreen cursor:** moved with `QCursor::setPos()` on the offscreen
   platform only, with its extra move to the same point. Settled as
   recommended (2026-12-07). Changed to the first alternative, leave it and
   say so in the guide, on the same day: moving it ends hover.
3. **A `steps` argument on `input_move`:** not now. Settled as recommended
   (2026-12-07).

## Implementation notes

Implemented in "Say what stopped hover, rather than claim it" (2026-12-07).

- **The offscreen cursor is left alone** (decision 2 changed). Offscreen,
  `QCursor::setPos()` doesn't only queue a move to the same point, as the
  design assumed. It sends the window a leave and then an enter, and its
  move is dropped, because the pointer is already there. The leave makes the
  scene end hover for every item, and nothing enters them again: one
  `input_move` into an item gave it an enter and then a leave, with the
  pointer still inside. Placing the cursor once per tool, after its last
  event, didn't help. So Sonde leaves the cursor alone, and tools.md says
  that offscreen, `QCursor::pos()` and `isUnderMouse()` don't follow the
  pointer tools. Seen on macOS with Qt 6.12.
- **Qt Quick has no check.** In Qt 6, an item's mouse grab holds only while
  a button is pressed: `QQuickItem::grabMouse()` with none pressed doesn't
  take, and hover is delivered.
- **When the line speaks.** It compares with what the last reply reported;
  it checks for a blocker only when that comparison shows a change, so a
  move that changes nothing still says nothing. A blocked move leaves what
  was reported as it was.
- **An open popup** does stop hover in other windows, as the design
  assumed: the test's item gets no enter while a `QMenu` is open. In a Qt
  Quick window too, so the Widgets integration names a popup or a widget
  that has grabbed the mouse whatever window the pointer is in; at first it
  looked only at windows of widgets, and the review before 1.12.0 found the
  reply claiming "entered" over a Qt Quick window behind a menu.
- **The hook** is `GuiIntegration::hoverBlocker()`, with `Gui::hoverBlocker()`
  asking each integration, as designed. It doesn't look into windows drawn
  inside others (a `QQuickWidget`'s scene): Qt Quick has nothing to report.
- **Tests:** the hover test's item counts the hover events it gets, so the
  test now checks the reply against what was delivered, not only the reply.
  New tests: an item that has grabbed the mouse (no enter, the grabber
  named, then "entered" on a move of one pixel once the grab ends), a widget
  that has grabbed it, and an open popup. Without the change, the three new
  tests fail.

## References

- [0053](0053-focus-and-hover.md): the "Hover:" line.
- `src/gui/inputtools.cpp` (`hoverNow()`, `hoverLine()`, `mouse()`),
  `src/widgets/graphicsitems.cpp` (`Graphics::hoverAt()`).
- `tests/gui/test_focushover.cpp`: the test that checks only the reply.
- The follow-up report (private, 2026-12-07): "What hindered", item 1, and
  "Real use", hover.
