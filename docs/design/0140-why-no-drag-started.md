# 0140: Saying why no drag started

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Say why no drag started (0140)" (2026-12-21) |
| **Created** | 2026-12-21 |
| **Updated** | 2026-12-21 |
| **Related** | [0078](0078-acting-on-an-inactive-window.md) (an inactive window), [0130](0130-what-an-input-changed.md) (what an input changed), [0134](0134-beliefs-at-the-point-of-choice.md) (the application's drag) |

## Summary

When `input_drag`'s press, moves and release start no QDrag, the reply says only "No
QDrag started: the application got a press, moves and a release." An agent that expected
a drag can't tell whether Sonde's events failed to do what a drag needs, or whether the
application chose not to start one. This design has the reply check what a drag needs
from Sonde's events (where the press went, where the moves went and with which buttons,
how far they went, whether the window was active), and name the first that failed, or
say that all of them held.

## Motivation

In design 0134's measurement (2026-12-20), one run sent the same `input_drag` four times:
a press on a file in Dolphin's view, then `via` to the location bar. The first and last
started a QDrag. The two between, after the run had driven the application with xdotool
and attached gdb to it, replied "No QDrag started: the application got a press, moves
and a release." The run guessed that the window wasn't active, and restarted the
application (the rough edge of 2026-12-20).

The reply gave it nothing to test that guess against. Sonde knew several facts the run
had to guess:

- which object took the press (the reply's delivery line already says so);
- which object got the moves, and whether they carried the button: a widget starts a
  drag in its `mouseMoveEvent`, only if the button is held;
- how far the moves went from the press, against the platform's drag distance;
- whether the window was active (the reply's structured content says `windowActive:
  false`, but its text says nothing for a drag).

If every one of them held, the cause is in the application's state, not in Sonde's
events: the run would have looked there, not restarted.

"No QDrag started" is also the normal answer for a slider, a splitter or a selection,
where the agent expected no drag. Whatever the line adds must stay short there.

## Prior art

### The MCP specification

Checked on 2026-12-21:

- [2026-07-28/server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools),
  "Tool Result" and "Error Handling": a tool execution error should carry actionable
  feedback a model can use to correct itself. Nothing about a call that did what it was
  asked and whose effect the application didn't produce; such a reply isn't an error.
- The SEPs in `docs/research/mcp-seps-2026-12.md`: SEP-2145 (standard `tools/call`
  failures) is closed as dormant; nothing else concerns a result's diagnostics.

*Nothing to use.* The line stays in the reply's text, and its facts in the structured
content, as other input replies do.

### Other prior art

- **Playwright's [actionability checks](https://playwright.dev/docs/actionability):**
  before an action, it checks that the element is visible, stable and "receives events"
  (it is the hit target at the action's point), and a timeout names the check that
  failed. `dragTo` makes the first three. *Used* for the shape: a list of checks, and the
  reply names the one that failed. Playwright makes its checks before acting and waits;
  Sonde's are made on what happened, after the drag, since the application decides
  during it.
- **Qt's [drag and drop](https://doc.qt.io/qt-6/dnd.html) guide and
  [QStyleHints::startDragDistance](https://doc.qt.io/qt-6/qstylehints.html#startDragDistance-prop):**
  a widget stores the press's position in `mousePressEvent`, and in `mouseMoveEvent`
  starts the drag if the left button is held and the move's `manhattanLength()` from the
  press is at least `startDragDistance()`. *Used* for the distance check: Manhattan
  length, against `QStyleHints::startDragDistance()`. `startDragTime` is described there
  but used in no example; Sonde's check leaves it out.
- **Sonde's recorder** (`src/gui/recorder.cpp`) already tells a drag from a click by the
  press's travel against `startDragDistance()`, as a straight-line length. *Not used* as
  it is: the guide's check is the Manhattan length, which is what applications copy.

## Decisions

### D1. What the reply says when no QDrag started

- **A (recommended): the checks, and the first that failed; or that all held.** Sonde
  checks, in order, what a drag needs from its events (D2), and says the first that
  failed: "No QDrag started: the moves went 3 px from the press; a drag needs 10 (the
  platform's drag distance)." If all held: "No QDrag started, though the press and 10
  moves with the button held reached QListView#files, 140 px from the press, in an
  active window: whether to start one was the application's choice." The agent then
  knows to look at the application's state, not at Sonde. For a slider it reads as a
  confirmation, in one line.
- B: a fixed list of possible causes, as the rough edge first proposed ("the window
  inactive, the press not on what it hit, the moves too short"). The same every time,
  so it can't tell the agent which one it was; it would also be noise on every slider.
- C: the facts in the structured content only. The text is what an agent reads; 0078
  and 0130 put what matters in the text.

*Decided (2026-12-21):* A, as recommended.

### D2. Which checks, in which order

- **A (recommended): four, in the order a drag needs them.**
  1. *The press was taken:* something accepted it. The delivery line already says who;
     the check only names it as the cause when nothing took it.
  2. *The moves reached the object that took the press, with the button held:* the
     first object the moves were delivered to, and whether their buttons included the
     pressed one. A popup that opened, a grab taken elsewhere or a press ignored by
     every widget sends them somewhere else.
  3. *The moves went far enough:* the farthest Manhattan length from the press, against
     `QStyleHints::startDragDistance()`.
  4. *The window was active.* Qt's widgets don't need it, so it is never named as the
     first failure on its own: when the other three held, the all-held line says
     "in an inactive window" instead of "in an active window". Whether some
     applications or platforms do need it is for the implementation to find out (an
     open question).
- B: the first three only, leaving the window's activity to the structured content's
  `windowActive`. Shorter, but it was the run's own guess; saying it was active would
  have answered it.
- C: also the time the button was held, against `startDragTime`. Qt's guide doesn't
  use it, and `via`'s holds already make a drag long; a check that can't fail is noise.

*Decided (2026-12-21):* A, as recommended.

### D3. What the structured content gains

- **A (recommended): the checks' facts in `drag`, when no drag started.** `drag` keeps
  `started: false` and gains `pressTakenBy` (the id that took the press, if any),
  `movesTo` (the id the moves reached), `buttonHeld`, `distance` and `dragDistance`
  (pixels). `windowActive` stays where it is. A script or a repro step can test them;
  they add nothing to the tool list, which has no output schema for `input_drag`.
- B: text only. The facts are cheap to give, and a repro script reads the structured
  content, not the text.

*Decided (2026-12-21):* A, as recommended.

### D4. How it is checked

- **A (recommended): unit tests for each check, and Dolphin again.** In
  `tests/gui/test_input.cpp`, on `offscreen`: a short drag (too few pixels), a press no
  widget takes, moves that go to another object (a widget that grabs the mouse on press),
  and a widget that starts a QDrag past the drag distance only when told to, for the
  all-held line. Then the measurement's Dolphin, on this machine, in the image it ran
  in: the same `input_drag` in an active and an inactive window, to answer the open
  question, recorded in the implementation notes in general terms.
- B: unit tests only. The field case is the one that motivated this; checking it is
  cheap since the image exists.

*Decided (2026-12-21):* A, as recommended.

## Design

Assuming the recommendations.

`DragWatch` (in `src/gui/inputtools.cpp`), which already watches the drag for its QDrag
and its drop, also records, while no QDrag has started:

- the object the press was delivered to and accepted by (the delivery recorder already
  knows it; `DragWatch` takes it from there);
- for each move with the pressed button among its buttons, the first object it was
  delivered to; and whether any move carried the button;
- the farthest Manhattan length of a move from the press.

When no QDrag started, `line()` runs the checks in D2's order and returns the first
failure's sentence, or the all-held sentence, after "No QDrag started". `fields()` adds
D3's facts. Moves delivered in a nested loop (a popup's `exec()`) count as any others.

The reply's other lines don't change. The guide's `input_drag` paragraph in
`docs/guide/tools.md` gives an example of each sentence.

## Alternatives considered

- **Remembering the last drag that started, and saying what differs.** The case that
  motivated this had the same steps start a drag before. But Sonde can't tell that two
  calls are "the same steps", and the all-held line already says the difference isn't in
  Sonde's events.
- **Asking the widget whether it would drag** (`QAbstractItemView::dragEnabled()`, the
  item's `ItemIsDragEnabled`). It covers Qt's item views only; Dolphin's view is a
  `QGraphicsView` of its own. It may be worth a later line for item views.

## Open questions

- Whether a drag in an inactive window fails on X11 or Wayland, in Qt's xcb drag or in
  KDE's applications. If it does, the window's activity becomes a check of its own.
- Whether the press's receiver is the right object to compare the moves against when a
  view forwards its press to a child, as a scroll area's viewport does. The delivery
  report names a `qt_` viewport by its view; the check should treat the two as one.

## Implementation notes

From "Say why no drag started (0140)" (2026-12-21):

- **The open question on an inactive window is answered, for KDE.** In the measurement's
  Dolphin, with the keyboard focus in another window, `input_drag` on a file replied that
  every check held. gdb showed `KItemListController::startDragging()` calling
  `QDrag::exec()` on each of the 10 moves. Its QDrag is made with
  `QApplication::activeWindow()` as its parent, which is null when none of the
  application's widget windows is active; and Qt 6.8's `QDragManager::drag()` calls
  `deleteLater()` on a QDrag with no source and returns `IgnoreAction`. With the focus in
  the window, the same call started a drag. That is the likely cause of the run in the
  motivation, after xdotool and gdb had moved the focus.
- **Sonde didn't see such a QDrag:** it finds the QDrag among the children created during
  the drag, and one with no parent is nobody's child. It is now found by its
  `DeferredDelete` event, and the reply says "No drag started: the application made a
  QDrag with no source (no parent) 10 time(s), and Qt ignores such a drag", with where
  the keyboard focus was; `drag` has `sourceless`. The deletion comes when the event loop
  runs again, so the line is built after the settle time, and a call with `settleMs: 0`
  doesn't see it. This is beyond D1's checks: it reports what the application did, not
  what Sonde's events did.
- **The window's check is where the keyboard focus was** (`QGuiApplication::focusWindow()`),
  not `QWindow::isActive()`, which is also true when a transient child of the window has
  the focus: a window Sonde opened with `ui_open` made Dolphin's main window "active"
  though `QApplication::activeWindow()` was null. The all-held line says "in the window
  with the keyboard focus", or "while the keyboard focus was in …", or "while no window
  of the application had the keyboard focus", in place of D2's "in an (in)active window".
- **The press's object** is the last object the press was delivered to: the one that
  took it, or the last to ignore it. Sonde can't read whether the last accepted it, so
  the first check is that the press reached an object at all.
- **A follow-up** is in [rough-edges.md](../rough-edges.md): `input_drag` could make the
  window active inside Qt for the call, as the keyboard tools do
  ([0079](0079-activating-a-window-inside-qt.md)), so that a KDE file view in the
  background starts its drag.
- **Checked** with unit tests on `offscreen` (each failed check, the all-held line, and a
  QDrag with no source), in parts-bin's table through `build/sonde` (a selection drag:
  all held; a 3 px drag: too short), and in Dolphin in the measurement's image, with this
  branch's Sonde injected.

## References

- `src/gui/inputtools.cpp`: `DragWatch`, `mouseDrag()`, `mouse()`.
- `src/gui/inputtools_p.h`: `DeliveryRecorder`.
- `docs/rough-edges.md`: "No QDrag started" gives no reason (2026-12-20).
