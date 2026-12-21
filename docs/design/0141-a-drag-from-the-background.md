# 0141: A drag from the background

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Make input_drag's window active inside Qt from the background (0141)" (2026-12-21) |
| **Created** | 2026-12-21 |
| **Updated** | 2026-12-21 |
| **Related** | [0079](0079-activating-a-window-inside-qt.md) (activating a window inside Qt; this design revisits its decision 1), [0078](0078-acting-on-an-inactive-window.md) (an inactive window), [0134](0134-beliefs-at-the-point-of-choice.md) (the application's drag), [0140](0140-why-no-drag-started.md) (why no drag started) |

## Summary

When the application is in the background, `input_drag` can't start a drag in a KDE
file view. The view makes its QDrag with `QApplication::activeWindow()` as its parent.
That is null while no window of the application is active, so Qt ignores the drag. A
person's press activates the window first; Sonde's press doesn't. Since design 0140,
the reply at least says why no drag started.

The keyboard tools already handle the same situation. They make the window active
**inside Qt only** for the length of the call (0079). Qt then behaves as for an active
window, and the platform keeps the keyboard where the person has it. This design
proposes that `input_drag` does the same.

## Motivation

**Dolphin** (2026-12-21, checking 0140 in a container on X11): with the keyboard focus
in another window, `input_drag` from a file to a folder started no drag. Every move
past the drag distance went to `KItemListController::startDragging()`, which does
`new QDrag(QApplication::activeWindow())`. Ten moves made ten QDrags. Qt 6.8's
`QDragManager::drag()` ignored each one, because it had no source, and called
`deleteLater()` on it. The reply now says "No drag started: the application made a QDrag
with no source (no parent) 10 time(s)…". With the focus in Dolphin's window, the same
call started the drag and dropped it.

This is not peculiar to Dolphin. `QApplication::activeWindow()` is a common parent for a
QDrag, a dialog or a menu in widget code, and every KDE item view uses the same
controller. An agent's input always arrives in the background, because the person types
to the agent in another window (0079's motivation). So without a fix, every drag in a
KDE item view fails for an agent.

0079's decision 1 left the mouse tools out "until a run finds a need". This is that run.

### Goals

- `input_drag` starts the application's drag from the background wherever a person's
  drag would.
- The person keeps the keyboard, as with the keyboard tools.
- The reply says what Sonde did, as for the keyboard tools.

### Non-goals

- **Activating for the other mouse tools.** No run has needed it yet (decision 1).
- **Dropping a QDrag on macOS and Windows.** There, the platform runs the drag loop, and
  synthetic events don't reach it (0134). Activation lets the drag start there, but not
  drop. The reply already says so.

## Prior art

### The MCP specification

- 0079 checked the specification, its extensions and the SEPs for anything about the
  state of the server's own user interface, and found nothing. The survey of 2026-12-08
  ([docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)) lists nothing
  since that would apply. **Elicitation** could ask the person to click the window, but
  0079 found a click doesn't last, and Sonde asks the client nothing (0073).
- 0140 checked
  [2026-07-28/server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)
  today for how a reply reports an effect that didn't happen. It says nothing that
  applies here.

*Nothing to use.* The activation happens inside the application.

### Elsewhere

- **0079's probe and implementation**: `QWindowSystemInterface::handleFocusWindowChanged`,
  found at run time, makes `QGuiApplication::focusWindow()` and, for widgets,
  `QApplication::activeWindow()` follow. Shortcuts fired on macOS and X11 with this
  mechanism. *Used*, as it is.
- **Qt's test library**: `QTest::mousePress` doesn't activate a window either. Qt's own
  tests call `QApplicationPrivate::setActiveWindow()` or `QWidget::activateWindow()` and
  wait first. *Not suitable:* the first is private, and the second asks the platform,
  which takes the keyboard from the person (0078).

## Design

### 1. When

`input_drag` uses the keyboard tools' rule (`whenActive()` in `keyboardtools.cpp`):
- **The application is in the background**, the window isn't active, and activation
  inside Qt is on: Sonde makes the window active inside Qt for the call.
- **Another of the application's own windows is active:** Sonde asks the platform to
  activate the window, and waits for that up to 500 ms, as the keyboard tools do. Within
  one application the platform allows this, and it is what a person's press would do.
- **Otherwise** (already active, or activation off or unavailable): as now.

The press, the moves and the release are all delivered while the window is active, so a
QDrag made on any of them has a source.

### 2. For how long

For the call, as 0079 does. Sonde makes the window active before the press. It gives
the focus back when the reply's text has been made, after the settle time. That covers
a nested QDrag loop and a menu the drop opens with `exec()`. As in 0079, Sonde gives the
focus back only if the window is still Qt's focus window, so a click by the person
during the call wins.

### 3. The switch

`SONDE_ACTIVATE_INSIDE_QT=0` turns it off for the drag too. `app_info` already reports
the switch's state (`on`, `off` or `unavailable`). The variable is documented in
tools.md, where the drag gains a line.

### 4. What the reply says

The drag's reply adds the note 0079 gives the keyboard tools: in full once per session,
then "(Active inside Qt for this call.)". The structured content has
`windowActive: false` and `activatedInQt: true`. The full note's wording is made
generic, since it no longer comes from the keyboard only:

> Note: the application is in the background, so Sonde made @0x... QWidgetWindow
> "Dolphin" active inside Qt for this call: Qt acted as for an active window, and the
> keyboard stayed with the other application. The application saw its window gain and
> lose focus.

0078's inactive-window note still applies when activation is off or unavailable. When
0140's sourceless line appears and activation was off, the line adds "Sonde's activation
inside Qt is off (SONDE_ACTIVATE_INSIDE_QT=0)", so the reply names the way out.

### 5. Guides

- **[tools.md](../guide/tools.md)**, "When the window isn't active": the drag joins the
  keyboard tools; the 0140 bullet on a sourceless QDrag says activation fixes it.
- **The skill's `driving.md`**, regenerated from tools.md.
- **0079** gets a line under its decision 1 pointing here.
- **The changelog**, in "Changed", linking tools.md.
- **[rough-edges.md](../rough-edges.md):** the entry moves to "Fixed".

### Tests

- **Unit tests,** offscreen with the application made inactive, as 0079's tests do:
  - A widget that makes `new QDrag(QApplication::activeWindow())` on a move starts a
    drag from the background, and the window is inactive again after the call.
  - With `SONDE_ACTIVATE_INSIDE_QT=0`, 0140's sourceless line, with the switch named.
  - The note in full, then the short line.
- **Dolphin** in the KDE container, with the focus in another window: the drag from a
  file to a folder starts and drops, and the focus is back where it was afterwards.
- **By hand on macOS**, with parts-bin in the background: the drag's reply, and the
  terminal keeps the keyboard.

## Decisions

### D1. Which tools activate

- **A (recommended): `input_drag` only.** It is the one with a measured need, and the
  one where the failure is total: no drag at all. A click from the background works as
  a person's would in every run so far, apart from a Qt Quick item that takes the focus
  on a click (0079), and no run has needed that.
- B: every mouse tool that presses (`input_click`, `input_drag`). It is closer to what a
  person does, since every press of theirs activates. But every background click would
  then make the application see its window gain and lose focus, with `editingFinished`
  and, on X11, an application state change, to fix nothing measured.
- C: no tool; the reply tells the agent to ask the person to click. 0079 showed that a
  click doesn't last while the person types to the agent.

*Decided (2026-12-21):* A, as recommended.

### D2. Within the application

When another of the application's windows is active:

- **A (recommended): the keyboard tools' rule.** Ask the platform to activate the
  window, and wait up to 500 ms. A person's press would do the same, and one rule for
  every tool that activates is easier to explain.
- B: only from the background; leave the drag as now when another window of the
  application is active. Then `QApplication::activeWindow()` is that other window, so
  the QDrag has a source and starts. But a drop that depends on the active window (a
  dialog parented to it, a check of `isActiveWindow()`) sees the wrong one.

*Decided (2026-12-21):* A, as recommended.

### D3. The switch

- **A (recommended): the same `SONDE_ACTIVATE_INSIDE_QT`.** An application that
  misbehaves when its window gains and loses focus does so for keys and drags alike, and
  `app_info` already reports the one switch.
- B: a variable of its own for the drag. It allows finer control, but nobody has asked
  for it, and it is one more variable to document and report.

*Decided (2026-12-21):* A, as recommended.

### D4. The note

- **A (recommended): 0079's note, its wording made generic,** and told once per session
  across the keyboard tools and the drag. An agent learns it once, and the fact is the
  same for both.
- B: a note of the drag's own, naming `QApplication::activeWindow()` and the QDrag. It
  is more specific, but it is a second note for one mechanism, and the agent doesn't
  need the reason when the drag worked.

*Decided (2026-12-21):* A, as recommended.

## Alternatives considered

- **Activate only when a sourceless QDrag is seen, then repeat the drag.** Sonde would
  activate only when it is needed. But the press and moves would then reach the
  application twice, and the first QDrag's moves have already gone to the view.
- **Give the sourceless QDrag a source.** Sonde would set its parent before Qt sees it.
  But `QDragManager::drag()` runs inside `QDrag::exec()`, called by the application;
  Sonde would have to catch the QDrag between `new` and `exec()`, and the application's
  other uses of the active window would still find none.

## Implementation notes

Implemented on 2026-12-21, in `src/gui/inputtools.cpp` and `keyboardtools.cpp`.

- **`whenActive()`** moved from the keyboard tools' anonymous namespace to
  `inputtools_p.h`, and `input_drag` delivers its press, moves and release from its
  callback (`startDrag()`). The activation is held by the drag's state and released when
  the reply's text is made, or at once if a nested loop answered the call first.
- **The drag's pixmap window took Qt's focus** on the minimal platform, which focuses a
  window when it is shown, `WindowDoesNotAcceptFocus` or not. The focus was then on that
  window, hidden, when Sonde came to give it back, so it wasn't given back. `release()`
  now also gives it back from a window no click could have focused: one that doesn't
  accept focus, or a hidden one. The unit test runs on minimal too.
- **Dolphin on X11** (Openbox, in the KDE container), with the focus in another
  process's window: the drag from a file started and dropped, the keyboard stayed with
  that window, and the reply had the note. The drop opened Dolphin's drop menu, which
  then had Qt's focus; after it closed, Qt had no focus window, as the platform says, but
  `applicationState` stayed Active until the platform's next change.
- **Within the application (D2), Openbox refused the activation:** see the rough edge of
  2026-12-21, "when another of the application's windows has the focus, the window
  manager may refuse Sonde's activation". The keyboard tools have the same.

## Open questions

- **Wayland:** the same as for 0079, not yet probed there.

## References

- `KItemListController::startDragging()`, in KDE's kitemviews (Dolphin), which parents
  its QDrag to `QApplication::activeWindow()`.
- Qt 6.8's `QDragManager::drag()`, `src/gui/kernel/qdnd.cpp`, which ignores a QDrag with
  no source.
- `whenActive()` in `src/gui/keyboardtools.cpp`, and `InsideQtActivation` in
  `src/gui/inputtools.cpp`.
