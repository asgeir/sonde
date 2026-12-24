# 0151: Who closed that window

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-23 |
| **Updated** | 2026-12-23 |
| **Updates** | [0009](0009-signal-watches.md) (signal watches), [0131](0131-what-an-input-logged.md) (what an input's reply lists), [0150](0150-the-code-behind-an-event.md) (which events have a stack) |
| **Implemented in** | "Say which code shows, hides and deletes a window (0151)" (2026-12-23) |
| **Related** | [0053](0053-focus-and-hover.md) (the `focus` source), [0130](0130-what-an-input-changed.md) (what an input changed), [rough edges](../rough-edges.md#fixed) (2026-12-19) |

## Summary

"What closed this menu?" is a common question in a Qt application, and a debugger is the usual
way to answer it. Design 0150 names the code behind a focus change and a watched signal, but a
`QWidget` has no signal for being shown, hidden or deleted. This design records those moments
for windows (menus, dialogs, popups) without being asked, with the code behind each. A watch
does the same for the widgets inside a window, including those created after it starts. When
Qt's own code did it, the event names the Qt function that decided to, such as
`QMenu::keyPressEvent()` for Escape.

## Motivation

In design 0134's measurement (2026-12-20), two of three runs on a drag bug set a gdb breakpoint
on `QMenu::hideEvent` to learn what closed a menu. One asked for a watch on what hides or
destroys a widget, covering widgets created after it starts. 0150 (D1, option C) left that to a
design of its own.

Today's nearest answers fall short:

- `signal_watch` on a menu's `aboutToHide()` works only for a menu that exists already. Many are
  created when they open. A dialog, a popup of another class or a plain widget has no such
  signal.
- `state_diff` and an input's reply (0130) say that a widget has gone, not what did it.

**Goals**

- An agent that sees a window close unexpectedly learns what did it without a debugger, and
  without having had to ask beforehand.
- The same can be asked for any part of a window.
- An application that shows and hides widgets all the time doesn't fill the event log.

**Non-goals**

- Where `deleteLater()` was called. The deletion happens later, from the event loop, and Qt has
  no public hook where the event is posted. The event says that the widget was deleted from the
  event loop.
- A widget that is visible to Qt but covered, clipped or off the screen: `layout_explain` and
  `object_at` are for those.
- Stopping the application at that moment: that is a debugger's work.

## Prior art

### The MCP specification

Checked on 2026-12-23:

- **The [draft's changelog](https://modelcontextprotocol.io/specification/draft/changelog) and the
  [list of SEPs](https://modelcontextprotocol.io/seps):** nothing on watching an application's
  interface. *Nothing to use.*
- **The Events extension**
  ([SEP-3415](https://modelcontextprotocol.io/seps/3415-events-extension), final): an event type
  has a name, a schema for its payload and one for its arguments. *Used,* through Sonde's event
  sources (0075): a new source is a new event type, with no change to the protocol.

### Other prior art

- **Chrome's [DOM change breakpoints](https://developer.chrome.com/docs/devtools/javascript/breakpoints)**
  stop on the code that removes a node, changes its attributes, or changes anything below it.
  The [protocol](https://github.com/ChromeDevTools/devtools-protocol/blob/master/pdl/domains/DOMDebugger.pdl)
  has the same three: `subtree-modified`, `attribute-modified`, `node-removed`. *Used:* the idea
  of watching everything below a node, which covers nodes that don't exist yet. It stops the
  page, which Sonde doesn't do.
- **[`MutationObserver`](https://developer.mozilla.org/en-US/docs/Web/API/MutationObserver/observe)**
  reports changes below a node with `subtree`, without stopping, but not which code made them.
  *Used* in the same way.
- **Qt's [events](https://doc.qt.io/qt-6/qevent.html):** `Show` and `Hide`, and `ShowToParent` and
  `HideToParent`, which a child widget gets when it is itself shown or hidden. *Used;* see the
  spike.
- **Sonde's own** application event filter, stacks and names (0150). *Used.*

### What a spike found

A small program with an application event filter: Homebrew's Qt, macOS on arm64, the `offscreen`
platform. Linux and Windows weren't tried.

- **The stack is the right one.** Qt sends the event before `hide()`, `close()` or `delete`
  returns, so the caller is on the stack.
- **`HideToParent` marks the widget that was hidden.** Hiding a group box with 200 labels sent 202
  `Hide` events and one `HideToParent`, to the group box. Windows get it too. Hiding a hidden
  widget again sent nothing.
- **`ShowToParent` alone doesn't.** Showing a window with 200 labels for the first time sent 203
  of them, since Qt shows each new child in turn. Those children don't have
  `WA_WState_ExplicitShowHide`, which a widget gets when `show()` or `hide()` is called on it.
- **Minimising and restoring a window** sent `Hide` and `Show` to everything in it, all marked
  `spontaneous()`, and neither `HideToParent` nor `ShowToParent`.
- **Deleting a visible child sends no `Hide`,** only `Destroy`. By then the object is a plain
  `QWidget`: its name is still there and its class isn't. Deleting a window sent one `Destroy` for
  each of its 212 widgets.
- **Often no application code is on the stack at all.** For a menu closed by a click on an entry,
  by Escape and by a press outside it, the stack holds only Qt's functions. But the Qt
  functions tell the three apart:

  | What closed the menu | Qt's function that decided to |
  |---|---|
  | A click on an entry | `QMenu::mouseReleaseEvent()` |
  | Escape | `QMenu::keyPressEvent()` |
  | A press outside | `QMenu::mousePressEvent()` |

  They sit below about ten frames that only carry out the closing (`QMenuPrivate::hideMenu()`,
  `QWindow::close()`, `QWidget::setVisible()` and so on), some of them private functions, which
  have no names in a stripped Qt. The three above are exported and always have one.

## Decisions

### D1. What is recorded without being asked

- **A (recommended): windows.** A menu, dialog, popup or main window being shown, hidden or
  deleted is an event from a new source, `windows`, always on, as `focus` is. These are what the
  field tests asked about, they come at the pace of a person's actions, and the agent asks "what
  closed it?" after it has closed. Tooltips are left out: they come and go with the pointer.
- B: nothing; only a watch (D2). No cost to anyone who doesn't ask, but the agent has to know
  beforehand, or do its steps again. 0150 turned this down for focus for the same reason.
- C: every widget that is itself shown or hidden. It would answer for any widget, afterwards. But
  Qt's own widgets do this inside themselves (a tab bar's scroll buttons, in the spike), and an
  application that blinks an indicator would push everything else out of the log.

*Decided (2026-12-23):* A, as recommended.

### D2. The widgets inside a window

- **A (recommended): `signal_watch` takes `visibility` as a signal.** `{"object": "orderWindow",
  "signal": "visibility"}` records each widget at or below that object that is itself shown,
  hidden or deleted, until `signal_unwatch`. Widgets created later are covered, since what is
  watched is the place, not the widget. It needs no new tool or argument, only a few words in the
  tool list, which is at its limit. The cost is that `visibility` isn't really a signal. An object
  that has a signal of that name gets its own.
- B: a new tool, `visibility_watch`. Clearer by its name, but some 300 bytes of the tool list,
  each session, for a question that D1 answers most of the time.
- C: nothing: D1 only. The question for a widget inside a window stays with gdb.

*Decided (2026-12-23):* A, as recommended.

### D3. Deleted widgets

- **A (recommended): a deletion is reported if the widget was visible until then,** in both D1 and
  D2. That is when it disappears because of the deletion. A dialog that was closed first already
  has its event, and its deletion later, from the event loop, would say nothing new. When a
  window is deleted, only the window is reported, not what is in it. The class is remembered
  from when the widget was shown.
- B: every deletion. It would answer "who deletes this hidden widget?" too, but
  `signal_watch` on `destroyed` does that already, and most deletions would be repeats.
- C: none. Then a widget deleted while visible vanishes without an event.

*Decided (2026-12-23):* A, as recommended.

### D4. When Qt's own code did it

- **A (recommended): name Qt's function.** If the stack has no function of the application's, the
  message ends with the nearest function of Qt's that decided to, from the spike's table:

  ```text
  @0x... QMenu#contextMenu hidden; through QMenu::keyPressEvent()
  ```

  "through" tells it from 0150's "by", which stays for the application's code. It is the first
  exported function of Qt's below those that only carry out the closing or deliver an event,
  a list that Sonde keeps. If the list is behind a later Qt, the name is less useful but still
  true. Focus events and watched signals stay as they are.
- B: nothing, as 0150 does; the whole stack has it. But for menus this is the usual case, so the
  event would mostly give no reason, and the folding of library frames may hide the one that
  matters.
- C: words instead of a function: "closed with Escape". Easier to read, but a guess wherever a
  subclass handles the key differently.

*Decided (2026-12-23):* A, as recommended.

### D5. What an input's reply says

An input's reply lists what was logged meanwhile (0131), and leaves focus events out.

- **A (recommended): list a window event if the application's code did it.** That a menu closed
  when its entry was clicked is no news. That `MainWindow::onTimeout()` closed it is, and the
  agent reads it without asking.
- B: list them all. Every click on a menu entry gets a line more.
- C: list none, as for focus. The agent has to think of `event_read`.

*Decided (2026-12-23):* A, as recommended.

### D6. Qt Quick

A Qt Quick window is a `QWindow`, whose own show and hide events D1 covers. Qt Quick's menus and
dialogs are usually items inside the window, not windows.

- **A (recommended): leave those out for now.** They have what widgets lack: signals.
  `signal_watch` on a popup's `aboutToHide` or `visibleChanged` names the code since 0150, QML
  included. The gap is a popup created after the watch starts, and nobody has reported it. The
  guide says so.
- B: follow them too, by listening to each window's overlay. Not tried. A popup leaves the
  overlay after its closing animation, when the stack would no longer hold the cause.

*Decided (2026-12-23):* A, as recommended.

## Design

### The events

Source `windows`; categories `shown`, `hidden` and `deleted`. The message describes the window as
elsewhere, then what happened and which code did it:

```text
@0x... QMenu#contextMenu hidden; by MainWindow::onTimeout() (myapp)
```

`data` has the object, its class, title and window type, and `by` or `through`. `stacks` in
`event_read` gives the whole stack, as for the others. A `visibility` watch's events come from the
`signals` source, in the same words, with the watch's id, as every watch's do.

### Hearing of it

An application event filter on the GUI thread, as the `focus` source has:

- hidden: `HideToParent`;
- shown: `ShowToParent` on a window, or on a widget with `WA_WState_ExplicitShowHide`;
- deleted: `Destroy` on a widget that was visible, unless a parent is being deleted as well;
- a window that isn't a widget's: `Show` and `Hide` on a `QWindow`, unless they are spontaneous.

Being minimised isn't being hidden. Sonde's own windows, such as the handover's, are left out.

The filter first compares the event's type, so other events cost one comparison more. The stack
is taken and named as in 0150, once for each place it comes from.
`SONDE_STACK_SAMPLES=off` turns off the stacks, and the events stay.

### Tests

- Unit: each row of the spike's table; a menu created and closed after the server starts; a
  dialog accepted by a button; a window with 200 children gives one event when shown, hidden and
  deleted; a visible child deleted; minimised and restored gives none; a tooltip gives none.
- Unit, for the watch: a widget created after it starts; a tab switched; a hidden panel's child
  hidden; an object with a signal called `visibility`.
- Quick: a `Window` shown and closed from QML names the QML function.
- A ratio, not a limit: showing and hiding a widget that isn't watched, with the filter against
  without.
- Smoke: a menu in the widgets demo, opened and closed through `sonde`.

### Docs

`tools.md` ("Which code did it?", `signal_watch`, the list of event sources), `features.md`, the
skill's step on finding a cause, the changelog, and the rough edge of 2026-12-19, which this
closes.

## Alternatives considered

- **A stack on every `state_diff` entry.** The difference is found by comparing before with after,
  when the code that made it has long returned.
- **A breakpoint of Sonde's own** on `QWidget::hideEvent()`: 0150 turned down patching code at run
  time.

## Implementation notes

"Say which code shows, hides and deletes a window (0151)" (2026-12-23), on Homebrew's Qt and in
the Linux image; CI adds Windows:

- **Deleting a visible window hides it first.** The spike counted `Destroy` events only. A
  window's destructor, or `QDialog`'s, sends `HideToParent` before `Destroy`, when the object may
  still say that it is a `QDialog`. The stack tells: a hide whose nearest function that did more
  than carry it out is a destructor of Qt's is a deletion. With the stacks off, a changed class
  tells, so a plain `QDialog` or `QWidget` is then "hidden".
- **Deletions are reported once the event loop runs again.** Qt deletes children before their
  parent, so only then is the outermost known. Showing and hiding are reported at once.
- **An object's own destructor isn't who deleted it.** `ReportDialog::~ReportDialog()` is the
  application's function nearest the event, so its classes' destructors are passed over.
- **`deleteLater()` is told from its event,** `DeferredDelete`, not from the stack: "deleted from
  the event loop (deleteLater())".
- **Some of Qt's functions only hint.** Where the compiler turned a call into a jump, the one that
  decided is missing: Escape in a dialog leaves `QDialog::done()`. Such functions,
  `QMenu::popup()` and `closeEvent()` among them, are named if nothing better follows.
- **On Linux the stack often lacks the handler too.** Debian's Qt is stripped and built with
  more such jumps: a menu closed by a click had `QWindow::close()` as its only name. So the
  source notes the stack each time Qt is about to give a widget a mouse or keyboard event. If a
  window then goes while that delivery is still on the stack, with no event loop between, the
  widget's handler is named, such as `QMenu::mouseReleaseEvent()`. Such a `through` has no
  `module`. It costs one capture of a stack for each input event to a widget.
- **An input's reply leaves out what has a `through`** (D5), with two exceptions, which it lists:
  a timer of Qt's, which runs what the application connected to it, and a bare
  `QWidget::close()`, which the application may have queued. An event with neither `by` nor
  `through` is listed too, so with the stacks off, all are.
- **A watch covers tooltips,** which D1 leaves out: it was asked for.
- **What a watch says of a widget in something hidden** is new: "hidden (what it is in is
  hidden)", since nothing changed on the screen.
- **A window that is never on the screen** (`Qt::WA_DontShowOnScreen`), and the picture that
  follows a drag, are left out as well.

"Tell a deleted window from a hidden one on Windows (0151)" (2026-12-23), after CI's first run:

- **On Windows, Qt's destructors are told by their exports.** Qt comes without its PDBs, so its
  frames had no names there, and every deletion was reported as "hidden". The four that
  hide a visible window (`QWidget`'s, `QDialog`'s, `QWindow`'s and `QQuickWindow`'s) are now
  known as the event loop's functions already were: the frame's function, by the unwind
  tables, starts just where the export does. Whatever the platform, an object that is no longer
  of its own class is being deleted, too.

"Fix what the 1.24.0 review found in window events (0151)" (2026-12-23):

- **A window hidden by another's destruction isn't deleted.** With `destroyed` connected to
  `QWidget::hide()`, the nearest function that did more than carry it out is a destructor, the
  other object's. So a signal's emission above a destructor means that it isn't this window's.
  A stripped QtCore has no name for some of what emits signals, nor of what delivers events. So
  a function of its without a name counts only just above the destructor: deleting a visible
  window closes it, and that delivers an event further up ("Don't take an event's delivery for a
  signal on Windows (0151)", 2026-12-24). On Windows `QMetaObject::activate()` and
  `QObject::destroyed()` had no names either, and are now told by their exports, as the
  destructors are ("Name what emits signals on Windows (0151)", 2026-12-24).
- **An address isn't an object.** An allocator often gives a new dialog the address of the one
  just deleted. A watch whose object had gone, but which hadn't ended yet, reported the new one,
  and a window could be said to be deleted by the last one's `deleteLater()`. Both are now
  forgotten with their object.

## Open questions

- Whether Linux and Windows send the same events. They come from Qt's shared code, so they
  should; the tests run on all three.

## References

- `src/gui/focuseventsource.cpp` (the filter that hears of focus), `src/core/eventstack.cpp`
  (stacks and names), `src/core/signaltools.cpp` (`signal_watch`), `src/core/events.cpp`
  (`InputEvents`, what a reply lists)
- [docs/rough-edges.md](../rough-edges.md#open), 2026-12-19: no call stack behind an event
