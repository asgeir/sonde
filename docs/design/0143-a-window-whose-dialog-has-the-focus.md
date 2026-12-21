# 0143: A window whose dialog has the focus

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Activate a window whose dialog has the focus before keys and drags (0143)" (2026-12-21) |
| **Created** | 2026-12-21 |
| **Updated** | 2026-12-21 |
| **Related** | [0079](0079-activating-a-window-inside-qt.md) (activating a window inside Qt), [0141](0141-a-drag-from-the-background.md) (a drag from the background), [0142](0142-when-the-platform-refuses-activation.md) (withdrawn: the refusal it answered was this) |

## Summary

Before the keyboard tools and `input_drag` act, Sonde checks whether their window is
active, and activates it if not (0079, 0141). It asks `QWindow::isActive()`, which is
also true when a **transient child** of the window has the focus: a dialog that isn't
modal, a tool window, or a window `ui_open` opened. So Sonde acts at once, while the
focus stays in the child. Keys miss the window's shortcuts, and a drag that parents its
QDrag to `QApplication::activeWindow()` starts nothing. A person would click the window
first, and the platform would activate it.

This design proposes that Sonde counts a window as active only when it is Qt's focus
window, so in this case it asks the platform to activate it, as it already does when
another of the application's windows has the focus.

## Motivation

**Dolphin** (2026-12-21, checking design 0142 in the KDE container on X11):
- A window opened with `ui_open`, which is a transient child of Dolphin's main window,
  had the focus, given by a click. `window_list` said the main window was
  `active: true`.
- `input_drag` in the main window went on without asking the platform. Dolphin's
  QDrag, parented to `QApplication::activeWindow()`, had no source, since the focus was
  in a Qt Quick window and `activeWindow()` names widget windows only. Qt ignored it.
- With a second window that had no transient parent, Sonde asked the platform, Openbox
  activated the main window, and the drag started and dropped.

**Widgets** (a spike on 2026-12-21, on the minimal platform): with a `QDialog` of the
test form shown and active, the form's window said `isActive()`. `input_keys` with the
form's `Ctrl+J` on its line edit didn't fire the shortcut, the focus stayed in the
dialog, and the reply didn't say that anything was wrong. An application with a Find
dialog open, and an agent pressing a shortcut of the main window, is this case.

0141's drag and 0142's withdrawn design both took this for something else: 0141's first
check used a `ui_open` window too.

### Goals

- Keys and drags in a window behave as after a person's click on it, when one of its
  dialogs has the focus.
- The reply says when Sonde moved the focus out of a dialog.

### Non-goals

- The mouse tools other than `input_drag` (0141, decision 1).
- Changing `ui_open`'s windows. They are transient children so that they never keep the
  application running after its own windows close.

## Prior art

### The MCP specification

- 0079 and 0141 checked the specification, its extensions and the SEPs for anything
  about the state of the server's own user interface, and found nothing; the survey of
  2026-12-08 ([docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md))
  lists nothing since that would apply.

*Nothing to use.* This happens inside the application.

### Qt

- **`QWindow::isActive()`** is documented as true for the focus window and for the
  windows in the same chain of parents or transient parents, so that a dialog's parent
  still draws as active.
  *Not suitable* as the test for "keys and drags behave as in an active window".
- **`QGuiApplication::focusWindow()`** is the window that receives keys; for widgets,
  `QApplication::activeWindow()` follows it. *Used.*

## Design

### 1. What counts as active

In `whenActive()` (`src/gui/keyboardtools.cpp`), "the window is active" becomes "the
window is Qt's focus window". The rest of `whenActive()` is unchanged:
- from the background, activation inside Qt (0079);
- when another of the application's windows has the focus, which now includes a
  transient child of the window, Sonde asks the platform to activate the window and
  waits up to 500 ms;
- when it is the focus window, Sonde acts at once.

### 2. Where it stays as now

When the focus window is a **popup** (a menu, a completer, a combo box's list), or a
**modal window** that blocks the target, Sonde acts at once, as now. Keys to an open
menu go to the menu, and activating the window behind it would close it. A modal
dialog blocks the window's input whatever is activated.

### 3. What the reply says

When Sonde moved the focus out of a transient child, the reply says so, in one line:

> Activated @0x... QWidget "Form Window": the focus was in its @0x... QDialog "Find".

When the platform refused, the reply has 0078's inactive-window note, as now.

### 4. Guides

- **[tools.md](../guide/tools.md)**, "When the window isn't active": a sentence on a
  dialog that has the focus.
- **The changelog**, in "Fixed", linking tools.md.
- **[rough-edges.md](../rough-edges.md):** the entry moves to "Fixed".

### Tests

- **Unit tests,** offscreen and on minimal:
  - The spike: with the form's `QDialog` active, `input_keys` fires the form's shortcut,
    and the reply names the dialog.
  - A drag in a widget window, while a Qt Quick window transient to it has the focus,
    starts (0141's drag source).
  - With a `QMenu` open, `input_keys` `Down` goes to the menu, which stays open.
- **Dolphin** in the KDE container: the drag of the motivation, with the `ui_open`
  window focused, starts and drops.

## Decisions

### D1. What counts as active

- **A (recommended): the window is Qt's focus window.** It is the window keys go to and,
  for widgets, `QApplication::activeWindow()`, which is what shortcuts and the QDrag
  depend on.
- B: `isActive()`, as now, and only the drag checks `QApplication::activeWindow()`. It
  fixes Dolphin's drag but not the shortcut in the spike.
- C: leave it, and say in the reply that a dialog has the focus. The agent can't
  activate the window itself.

*Decided (2026-12-21):* A, as recommended.

### D2. Popups and modal windows

- **A (recommended): act at once, as now, when the focus window is a popup or a modal
  window.** Activating the window would close an open menu, which the agent may be
  driving, and a modal dialog blocks the window's input anyway.
- B: no exception. Simpler, but `input_keys` `Down` in an open menu, given the menu's
  window as target, is fine, while given the main window it would close the menu.

*Decided (2026-12-21):* A, as recommended.

### D3. The reply

- **A (recommended): one line naming the window activated and the child that had the
  focus.** The person sees their dialog go behind the window; the agent learns where the
  focus went before its next keys.
- B: nothing, as when another of the application's windows had the focus today.
  Shorter, but a dialog the agent may be working in silently loses the focus.

*Decided (2026-12-21):* A, as recommended.

## Alternatives considered

- **Activating inside Qt instead of asking the platform.** It would leave the dialog in
  front for the person, but Qt and the platform would disagree for the call where the
  platform would grant the request. 0141's rule asks the platform between the
  application's own windows; this keeps it.

## Implementation notes

Implemented on 2026-12-21, in `src/gui/keyboardtools.cpp` and `inputtools.cpp`.

- **`actsAsActive()`** is the new test in `whenActive()`: Qt's focus window is the
  window, or the window is active and the focus window is a popup, a tool tip or a
  modal window. The reply's line is made when the wait ends, only if the window is then
  the focus window; `whenActive()`'s callback takes it as a second argument.
- **The tests fail without the change:** the dialog's shortcut and the drag with a Qt
  Quick window focused, checked by putting back `isActive()`. The open menu's test
  passes either way; it guards the exception.
- **Dolphin on X11** (Openbox, in the KDE container), with a `ui_open` window that
  accepts focus, focused by a click: the drag started and dropped, `Ctrl+L` reached
  Dolphin's `replace_location` action, and both replies named the window. Afterwards
  Openbox's active window and Qt's focus window were both Dolphin's main window.
- **When the platform doesn't activate the window,** Qt still calls it active, so 0078's
  note, which asks `isActive()`, said nothing. The reply now says "the platform didn't
  activate … within 500 ms, so the focus stayed in its …". Windows CI's first run found
  it: on Windows, the minimal plugin's event dispatcher (`QEventDispatcherWin32`) never
  delivers the focus change `requestActivate()` queues, so no activation lands there, and
  the drag test is skipped on it. No unit test makes the platform refuse elsewhere; the
  line is untested.
- **The tests' own wait raced:** `QTest::qWaitForWindowActive()` on the dialog or Qt
  Quick window returned at once, since a transient window is active while its parent
  is, before the focus had moved. On Windows' worker run the focus moved after Sonde
  had acted. The tests now wait until Qt's focus window is the child.

## Open questions

- **A transient child of a transient child,** such as a dialog of a dialog: the same
  rule applies, since only the focus window counts.

## References

- `whenActive()` in `src/gui/keyboardtools.cpp`.
- [QWindow::isActive()](https://doc.qt.io/qt-6/qwindow.html#isActive).
- The rough edge of 2026-12-21 in [rough-edges.md](../rough-edges.md), "when another of
  the application's windows has the focus, the window manager may refuse Sonde's
  activation", which this corrects.
