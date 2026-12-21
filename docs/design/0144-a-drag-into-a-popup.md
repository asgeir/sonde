# 0144: A drag into a popup it opens

| | |
|---|---|
| **Status** | Accepted |
| **Implemented in** | |
| **Created** | 2026-12-21 |
| **Updated** | 2026-12-21 |
| **Related** | [0134](0134-beliefs-at-the-point-of-choice.md) (`via` and its holds), [0130](0130-what-an-input-changed.md) (what an input changed, the drag loop's platforms), [0141](0141-a-drag-from-the-background.md) (a drag from the background) |

## Summary

`input_drag` resolves every point when the call starts: the start, each point in `via`,
and the end. Each must be in the start window. A drag that holds over a button until a
menu opens, then goes on to an entry in that menu, can't name the entry: the menu doesn't
exist yet when the call starts, and it is another window. The agent has to guess the
entry's coordinates in the start window from where the menu will appear.

This design proposes that a point Sonde can't find when the call starts is looked for
again when the drag reaches it, after the hold before it, and that a point may be in a
popup or other window whose transient parent is the start window. If it still isn't
there, the drag is cancelled rather than dropped somewhere else.

## Motivation

**0134's measurement** (2026-12-20, three runs on a KDE drag-and-drop bug, on X11): the
bug needed a drag held over a location bar's arrow until its folder menu opened, then
moved to an entry in the menu. All three runs tried `input_drag` with `via` and its
`holdMs`. The entry could only be given as coordinates, guessed from where the menu
would open; two of the three runs said so. An entry named by an object fails before
anything is pressed, with "Object not found", or, once the menu exists, "via[1] is in
another window than the start". `resolveVia()` in `src/gui/inputtools.cpp` does both
checks.

A person sees the menu open and moves to the entry. Sonde should let the agent name
what the person would aim at.

### Goals

- A point of `via`, or the end, can name an object in a popup, menu or other transient
  window of the start window, including one that opens during the drag.
- A drag whose point never appears does no harm: nothing is dropped where the agent
  didn't aim.
- A call that works today works the same way.

### Non-goals

- Drags between two top-level windows of the application, or into another process.
  Today's "Start and end are in different windows" stays for a window that isn't a
  transient child of the start window.
- Waiting for a point as a condition, such as `state_wait`'s. A hold still says how long
  to stay; the look again adds only a short grace period.
- The drag loop on Windows and macOS, which Sonde's input doesn't reach (0130).

## Prior art

### The MCP specification

- The [2025-11-25 revision](https://modelcontextprotocol.io/specification/2025-11-25)
  and its [changelog](https://modelcontextprotocol.io/specification/2025-11-25/changelog)
  have nothing on input, pointers or drag and drop. The survey of 2026-12-08
  ([docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)) lists no SEP
  on it. 0134 checked the same for `via`.

*Nothing to use.* This is how one tool's arguments are read.

### Elsewhere

- **[W3C WebDriver](https://www.w3.org/TR/webdriver2/), "dispatch a pointerMove
  action"**: a move whose origin is an element finds its coordinates when that move is
  dispatched, tick by tick, not when the sequence arrives. An element missing then
  fails the call with "no such element". The button stays pressed until the client calls
  Release Actions. *Used* for when a point is found. *Not suitable* for what happens on
  a failure: an agent that doesn't call a second tool would leave the button down, and
  the application's drag running.
- **[Playwright](https://playwright.dev/docs/input#drag-and-drop)**: for a drag its
  `dragTo` can't do, the guide gives `hover()`, `mouse.down()`, `hover()` on the target,
  then `mouse.up()`. The target is located only after the button is down. *The same idea*,
  spread over calls Sonde's single tool doesn't have.

## Design

### 1. When a point is found

At the start, `input_drag` checks its arguments as now: the form of each point, at most
ten points in `via`, `holdMs` within its limit. It then resolves each point:
- **Found in the start window, or in a transient window of it** (section 2): its position
  is fixed now, as today.
- **Not found** (no such object, or one not shown yet): it is resolved again when the
  drag reaches it, that is, after the moves and the hold before it.
- **Found in another window**: the call fails before the press, as today.

A deferred point that is then found is reached in the drag's `steps` moves, from where
the pointer is. The reply's "Held … at …" lines and "now over …" use where it was found.

### 2. Which windows

A point may be in the start window or in a window whose chain of transient parents leads
to it: a QMenu or Qt Quick popup, a combo box's list, a tooltip, a dialog the drag
opened. The drag's own pixmap window (`QShapedPixmapWindow`) is never a target.

### 3. How it is delivered

As now, every move and the release go to the start window, with the point's position
mapped there through global coordinates. While a button is held, a platform sends the
pointer's events to the window where it was pressed (X11's implicit grab), and Qt passes
them on: QApplication to the open popup, and a running QDrag to the window under the
pointer. A position outside the start window's bounds is allowed for such a point.

### 4. When it isn't there

If a deferred point still isn't found when the drag reaches it, Sonde looks again for up
to 500 ms. If it is still missing:
1. **Escape**, while the application's QDrag runs, so the drag ends without a drop.
2. **The release,** where the pointer already is, so the button isn't left down.
3. **The call fails** with what was delivered, which point was missing, and the popups
   open at that moment with their ids, so the agent can name the right one or hold
   longer.

### 5. Guides

`tools.md` and `references/driving.md`: a point may be in a popup the drag opens, with
the folder-menu example; the description of `via` gets a few words.

### Tests

- A drag holds over a button that opens a QMenu after a delay, then ends on an entry of
  the menu, named by its QAction. The entry's action receives the drop.
- The same with a Qt Quick popup window.
- A deferred point that never appears: the QDrag ends without a drop, the button is
  released, and the reply names the point and the open popup.
- A point in an unrelated top-level window still fails before the press.
- Each on offscreen, and on minimal for the QMenu one.

## Decisions

### D1. When a point is found

- **A (recommended): at the start if it can be, otherwise when the drag reaches it.** A
  call that works today is unchanged, and a misspelled name in a window that exists
  still fails before anything is pressed. Only a point that doesn't exist yet waits.
- B: every point when the drag reaches it, as WebDriver does. Positions follow anything
  that moved during the drag, but a typo is found only after the press, and every call
  changes.
- C: only points marked with a new `later: true`. Explicit, but one more argument to
  learn, and an agent that doesn't know it hits today's error.

*Decided (2026-12-21):* A, as recommended.

### D2. Which windows a point may be in

- **A (recommended): the start window and its transient windows** (section 2). That is
  what the drag can open: menus, popups, a combo's list, a dialog. The press's implicit
  grab reaches them.
- B: any window of the application. It would also allow drags between top-level
  windows, which need delivery to another window and a test of their own; a later
  design.
- C: only windows of type `Qt::Popup`. Leaves out tooltips and dialogs, for no gain.

*Decided (2026-12-21):* A, as recommended.

### D3. When a deferred point never appears

- **A (recommended): look again for 500 ms, then Escape, release where the pointer is,
  and fail with what was open.** Nothing is dropped where the agent didn't aim, and the
  button isn't left down. The grace period covers a menu that opens a little after the
  hold, as 0143's activation wait does.
- B: release where the pointer is, without Escape. Simpler, but a QDrag drops there,
  which in a file manager moves files.
- C: no grace period. The agent must guess the hold exactly; a slow menu fails the call.

*Decided (2026-12-21):* A, as recommended.

## Alternatives considered

- **Delivering the moves to the popup's own window.** No platform does that while a
  button is held, and the start window's QDrag or popup routing would see events out of
  order.
- **A separate tool per step** (press, move, release), as WebDriver and Playwright have.
  It would let an agent look between steps, but a drag's QDrag loop runs inside the
  press's call; 0134 chose one tool with holds instead.

## Open questions

- Whether `QBasicDrag` ends on Escape on every platform where Sonde delivers a drag
  (offscreen, minimal, xcb, Wayland): to check in the implementation.

## References

- `resolveVia()`, `resolveDrag()` and `deliverDragSteps()` in `src/gui/inputtools.cpp`.
- [docs/rough-edges.md](../rough-edges.md): "`input_drag`'s `via` and `toObject` can't
  name a popup the drag opens" (2026-12-20).
