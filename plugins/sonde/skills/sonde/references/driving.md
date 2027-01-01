<!-- Written by tools/skill_references.py from docs/guide/tools.md: edit those, then run it. -->

# Driving the application

Read this for input that doesn't land, focus, menus and shortcuts, native dialogs, a window in the background, or a user using the application while you work. Sections of Sonde's guides, as of Sonde 1.32.0.

## Driving the application

**Changing state.** `object_set` writes a property as the application's
own code would, so its change signal is emitted and bindings update. The
value is JSON, converted to the property's type: an enum or flag by its
name (`"AlignLeft"`, or `"AlignLeft|AlignTop"` for flags), a geometry as
`{"x": 10, "y": 20, "width": 200, "height": 30}` (every field, as a number:
a missing one is an error, not 0), a colour as `"#ff8000"`,
an object pointer as an object spec (or `null`), and a gadget (a
`Q_GADGET` value) as an object of its properties. `object_invoke` calls a slot or `Q_INVOKABLE`.

**Pointer input.** Each pointer tool takes a point in the window
(`window`, `x`, `y`), or an object (`object`, and `x`, `y` within it, or
its centre); see [Coordinates and screenshots](finding.md#coordinates-and-screenshots).
- `input_click`: `button` (`left`, the default, `right`, `middle`, `back`,
  `forward`), and `count` 2 or 3 for a double or triple click.
- `input_move` moves the pointer there, for hover and tooltips.
- `input_drag` presses at the start, moves to the end (`toX`, `toY`, or
  `toObject`'s centre) in `steps` moves (10 by default), and releases: for
  sliders, scroll bars, splitters, selections and dragging items within the
  application. `toX` and `toY` count from the top-left corner of `toObject`, or of
  the window without one, even when `x` and `y` are within `object`: to end at a point in
  the same object, name it in both. A drag the application starts with `QDrag::exec()` is
  carried to the end and released there, as a person's is, where Qt runs
  the drag loop itself, as on X11, but not on Windows or macOS ([Limitations](troubleshooting.md#limitations)). The reply says which
  it was: "No QDrag started" for a slider or a selection, or "The
  application started a drag (QDrag); dropped on …", with whether the
  target accepted it and as which action (`copy`, `move`, `link`), and the
  same in `drag` in the structured content.
- On Windows a drag the application starts can't be dropped, and Sonde ends it, so
  that the application doesn't freeze ([Limitations](troubleshooting.md#limitations)).
  `input_drag` then fails: "The application started a drag (QDrag); it ended without
  a drop: on Windows Qt waits for the real mouse before it begins one", and
  `drag` has `"ended": "platform"`. `input_click` on something that starts its drag on
  the press has the same line, and doesn't fail: the click was delivered.
- When no drag started, the reply says whether Sonde's events gave the
  application what a drag needs, and if not, the first thing missing: "the
  press reached no object, only the window"; "the moves with the button held
  went to …, not to …, which got the press" (a popup or a grab took them);
  or "the moves went 3 px from the press; a drag needs 10 (the platform's
  drag distance)". If they gave it all, it says so: "No QDrag started,
  though the press and 10 move(s) with the button held reached …, up to
  199 px from the press (a drag needs 10), in the window with the keyboard
  focus: whether to start one was the application's choice." Then look at
  the application's state, such as whether the item can be dragged, not at
  the input. If the keyboard focus was in another window, the line says
  where.
- An application that made a QDrag with no source (no parent) gets no drag:
  Qt ignores it. The reply says so: "No drag started: the application made
  a QDrag with no source (no parent) 10 time(s), and Qt ignores such a
  drag." KDE's file views parent their QDrag to
  `QApplication::activeWindow()`, which is null when none of the
  application's widget windows is active, so the line adds where the
  keyboard focus was. `input_drag` makes the window active inside Qt for
  the call when the application is in the background
  ([when the window isn't active](#when-the-window-isnt-active)), so this
  happens only when that is off (`SONDE_ACTIVATE_INSIDE_QT=0`), which the
  line then names, or unavailable in the application's Qt.
- `drag` in the structured content has the same: `pressTakenBy`,
  `movesTo`, `buttonHeld`, `distance`, `dragDistance`, and `sourceless` (the
  number of QDrags Qt ignored). The QDrags with no source are counted once
  the call's settle time has passed, so not with `settleMs: 0` (design 0140).
- `input_drag`'s `via` is a list of up to 10 points to pass through on the
  way, each an `object` or `x`, `y`, with `holdMs` (up to 10,000) to stay
  there. While it holds, the application keeps running, inside its own drag
  loop too, so a hover can open a menu or a folder, and the drag goes on
  into what appeared.
- A point after a hold, or the end, may name an object that isn't there
  when the call starts, such as an entry of the menu the hold opens. Sonde
  looks for it when the drag reaches it, for up to half a second, in the
  drag's window or one of its menus, popups or dialogs. If it never
  appears, Sonde cancels the drag rather than drop it somewhere else:
  Escape ends the application's drag, the button is released where the
  pointer is, and the call fails, naming the menus and popups open then
  (design [0144](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0144-a-drag-into-a-popup.md)). A point without
  a hold before it must be there when the call starts, so a misspelt name
  fails before anything is pressed.
- If a modal dialog opens while the drag holds, the call is answered at once,
  naming it, and the rest of the drag goes on when it closes. Cancelling the
  call ends the drag where the pointer is, with Escape for the application's
  own. The other pointer tools, and another `input_drag`, are refused while
  a drag that isn't answered yet holds the button.

  Dragging a file in Dolphin, held over the location bar's arrow until its
  folder menu opened, onto an entry of that menu:

  ```json
  {"object": "@0x407c0ca0", "via": [{"object": "@0x407472f0", "x": 64, "y": 12,
   "holdMs": 1500}], "toObject": "QAction[text=target2]"}
  ```

  ```text
  Dragged from (221.5, 137.5) to (60, 37.5) in @0x409946d0 KDEPrivate::KUrlNavigatorMenu (closed since); now over …
  Held 1500 ms at (283, 18) in @0x402e0ce0 DolphinMainWindow "target1"
  The application started a drag (QDrag); dropped on @0x409946d0 KDEPrivate::KUrlNavigatorMenu, accepted (copy).
  ```

  The menu closed on the drop, so the reply names it as it was.
- `input_scroll` turns the wheel `deltaY` (and `deltaX`) notches: positive
  scrolls down (or right), towards the end, as on a page. It goes through
  Qt's input path, as a person's wheel does, so a window behind a modal
  dialog doesn't scroll.
- All of them take `modifiers` held during it (`shift`, `ctrl`, `alt`,
  `meta`), and release them when it ends, so the application doesn't see
  them held afterwards.
- The events enter Qt where the platform's would, after the platform's own
  handling. So `input_scroll` with `shift` is a vertical wheel event with
  Shift set: whatever the platform itself does with Shift and the wheel
  (some turn it into a sideways scroll) doesn't happen. Give `deltaX` for a
  sideways scroll.

**Keys.** `input_keys` takes a `QKeySequence` (`"Ctrl+S"`, `"Down Down
Return"`), so shortcuts fire, with the application in the background too
([below](#when-the-window-isnt-active)); `input_text` types text. Both go
to the focused object of the window, or focus `object` first.

**Keys held down.** A chord may have several keys, `"W+D"`, which go down
together and come up last first. With `"hold": true`, `input_keys` presses
the keys and leaves them down after it replies, to steer a game: hold `W+D`,
then press Space or click while they are down. `"release": true` lets go of
the keys given, or of every held key without `keys`; letting go of a key
that isn't held is an error that names the ones that are. While keys are
held, every input tool's reply ends with `Keys still held: W, D`, its
structured result has `held`, and `window_list` gives `held` for the window.
A held `Shift`, `Ctrl`, `Alt` or `Meta` is in the modifiers of every later
key, mouse and wheel event to that window. Held keys don't repeat, and they
are let go when the window goes, and at the end of a `sonde run` script
([design 0163](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0163-keys-held-down.md)).

**Mouse buttons held down.** With `"hold": true`, `input_click` moves to its
point, presses the button and leaves it down after it replies: to hold a
game's fire button while it aims, or to press, look, and let go.
`"release": true` lets go of the button, where the pointer is, or with a
point, moves there with it down first. While a button is held, a move
carries it, so `input_move` drags; other keys, clicks and the wheel carry
it in their state; and a click or drag of the same button is refused. In
a Qt window, the window it was pressed in keeps the pointer, as a real
mouse's does: a move over another window, and the release, go to it. Every
input tool's reply ends with `Buttons still held: left`, its structured
result has `heldButtons`, and `window_list` gives `heldButtons` for the
window. Letting go of a button that isn't held answers at once and sends
nothing. A held button is let go when its window goes, and at the end of a
`sonde run` script
([design 0185](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0185-mouse-buttons-held-down.md)).

**The window's size.** `window_resize` resizes a top-level window, waits
for its layouts to settle, and replies with the size before and after: to
check the application at other sizes, then with `layout_overflow`,
`window_screenshot` or `layout_explain`.

## Where did the input go?

Input tools wait 100 ms by default (`settleMs`) before replying, so the
application has time to react and repaint. Then they wait for views that are
still scrolling, such as a Qt Quick `Flickable` after `input_scroll`, to stop:
a press on a moving view only stops it. `settleMs: 0` replies at once.

**Input that quits the application.** When a key or click quits it (Ctrl+Q, a
Quit button), the reply says that the application quit before the tool
finished. It isn't an error: the quit was probably what you asked for.

**A dialog the input opened.** When a click or a key opens a modal dialog,
the reply names it, and its structured content has `waiting` with the
dialog's `window` and `title`; answer it with the input tools. A dialog
opened with `exec()` runs an event loop of its own inside the click, which
doesn't return until the dialog closes; the tool answers anyway, once that
loop has run for the settle time (at least 100 ms), and the rest of its
events are delivered when the dialog closes
([0092](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0092-tools-that-do-what-they-say.md)):

```
Clicked at (160, 52.5) in @0x... QWidget "Form Window" on @0x... QPushButton#button text="&Press"
Delivered to (in order; each object before the last ignored it):
  press: @0x... QPushButton#button
A modal window opened and is waiting for an answer: @0x... QDialog "Save changes?". Its controls are reachable with the input tools; the rest of this call's events are delivered when it closes.
```

Input aimed at a window a modal dialog blocks reaches nothing, and the reply
says which dialog holds the input.

An event filter sees an object's events before the object does, and can take them: an
event that reached nothing may have been taken by one. `object_inspect` lists an object's
filters, in the order they run, the last installed first, and `app_info` the application
object's, which see every event of the main thread
([0194](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0194-an-objects-event-filters.md)). Sonde's own filters are counted,
not listed. Qt's widgets install some of their own, such as a scroll area's on its
viewport:

```text
@0x99936e280 QWidget#qt_scrollarea_viewport
event filters (run first to last): @0x998e81f60 QAbstractScrollAreaFilter#qt_abstractscrollarea_filter
```

Sonde reads them from Qt's private data, and checks it can once; where it can't, the line
says "event filters: unknown" and why. While a modal window is open, `app_info` names it too,
in `modalWindow`, and `sonde status` says "waiting for an answer in a modal window", so an
agent that reconnects, or restarts an application that asked whether to save, sees what
is in the way ([0193](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0193-a-modal-window-app-info-doesnt-mention.md)).

The input tools report which objects actually *received* each press,
release, wheel turn or key, in the order Qt offered the event to them:

```
Clicked at (180, 249) in @0x16f941908 QMainWindow "Acme Orders" on @0x8692d5bf0 QLabel#toast
Delivered to (in order; each object before the last ignored it):
  press, release: @0x8692d5bf0 QLabel#toast -> @0x8692d6250 QWidget -> @0x16f941908 QMainWindow#orderWindow
Note: the press did not reach @0x868fbb6f0 QPushButton#placeOrder text="Place order" or anything inside it; something else is receiving input at that point.
Nothing changed in the window.
```

How to read it:

- Qt offers an event to one object, and only passes it on to the next if the
  first **ignores** it. Qt Widgets passes it to the parent widget; Qt Quick
  passes it to the next item under the point. So in each chain, every object
  but the last ignored the event. The last one either accepted it or was the
  last candidate: Qt doesn't say which, so neither does the report. For a
  wheel event, `input_scroll` says instead what moved, which is certain: every
  scroll bar, slider and Qt Quick `Flickable` in the window whose position
  changed, or that nothing did ([0099](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0099-what-input-did.md)).
  In parts-bin, the table at its top, one notch up, then two down:

  ```
  Scrolled (0, -1) notches at (280, 171.5) in @0x16bb65900 QMainWindow "Parts Bin" over @0x8c3041410 QWidget#qt_scrollarea_viewport
  Delivered to (in order; each object before the last ignored it):
    wheel: @0x8c3041410 QWidget#qt_scrollarea_viewport of @0x8c30413e0 QTableView#partsTable -> (sent on, not passed up) @0x8c3041470 QScrollBar -> @0x8c30413e0 QTableView#partsTable -> @0x8c3890960 QWidget -> @0x16bb65900 QMainWindow#binWindow
  Nothing scrolled: no scroll bar, slider or Flickable in the window moved.
  Nothing changed in the window.

  Scrolled (0, 2) notches at (280, 171.5) in @0x16bb65900 QMainWindow "Parts Bin" over @0x8c3041410 QWidget#qt_scrollarea_viewport
  Delivered to (in order; each object before the last ignored it):
    wheel: @0x8c3041410 QWidget#qt_scrollarea_viewport of @0x8c30413e0 QTableView#partsTable -> (sent on, not passed up) @0x8c3041470 QScrollBar
  Scrolled:
    @0x8c3041470 QScrollBar in @0x8c30413e0 QTableView#partsTable: value 0 -> 2
  Nothing else changed in the window.
  ```

  "Nothing scrolled" after a chain that runs up to the window usually means a
  scroll bar at its limit, not a broken chain. The same is in the structured
  content as `scrolled`: the `object`, `property`, `from` and `to` of each.
- **A press and its release** share a line when they went to the same
  objects. When they didn't, each has its own: a widget that acts on the
  release, such as `QTabBar` closing a tab on a middle click, may ignore the
  press, which goes on to its parents, and take the release
  ([0099](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0099-what-input-did.md)).
- **"(sent on, not passed up)"** before a widget means it didn't get the
  event from Qt passing it to the parent: the application sent it on, usually
  from the previous widget's handler (a smooth scroller forwarding a wheel
  event to its scroll bar), or Qt did, outside its passing up: a scroll area
  sends a wheel event from its viewport to its scroll bar, as above, and a
  press outside a popup is replayed.
- The **Note** appears when you targeted an object (`"object": "placeOrder"`)
  and the press never reached it or anything inside it. That almost always
  means something is in the way: an overlay, a transparent widget, a popup
  or a parent that filters events.
- For keys, `key x6: ...QLineEdit#couponEdit` means six key presses all went
  to that line edit. A key that triggered a shortcut shows as
  `(shortcut) ... QShortcut` (or the `QAction`), and one that two or more
  share as `(ambiguous shortcut, nothing triggered)`, with all of them named
  ([below](#which-action-does-a-shortcut-trigger)). Modifier keys on their own
  are left out.
- Keys typed into a field with a completer can go to the completer's popup
  (a `QListView`) while it is open: a Return after `input_text` may show as
  delivered there. The popup usually passes it on, so check the result (the
  field's text, the filter applied) before deciding the key was lost.
- **When the window wasn't active,** a keyboard tool's reply says so, and
  what it changed; a pointer tool's has only `windowActive: false` in its
  structured content: see
  [When the window isn't active](#when-the-window-isnt-active).
- The report lists receivers, not event filters. If an object's own event
  filter swallowed an event, the chain just ends at that object.
- One of Qt's own helper widgets is named with the widget it belongs to:
  `QWidget#qt_scrollarea_viewport of QHeaderView...`, not the viewport
  alone. A plain `QWidget` or `QQuickItem` with no name is named with its
  nearest ancestor that has a name or a class of its own:
  `QWidget in ...DolphinView`.

## Where is focus?

Qt's focus object is often not where the keys go. In a Graphics View it is
the view, while the keys go to the scene's focus item, and, if that is a
proxied widget, to that widget's own focus widget. Sonde follows focus down
to where it really is (design [0053](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0053-focus-and-hover.md)):

- **`app_info`** keeps `focusObject` as Qt reports it, and adds `focus`: the
  chain from the deepest object up, each with how it holds focus ("the
  scene's focus item", "the focus widget of the proxy's widget").
- **The keyboard tools' replies** name the deepest object, with the chain
  in brackets when it is longer than one. They say whether the keys moved
  it, and give `focusBefore` and `focusAfter` (object ids, null for none)
  in the structured content (design [0099](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0099-what-input-did.md)):

  ```
  Focus: unchanged, @0x... QLineEdit#firstEditor (the focus widget of the proxy's widget, in @0x... QGraphicsProxyWidget; the scene's focus item, in @0x... QGraphicsView#focusView)
  Focus: @0x... QLineEdit#firstEditor -> @0x... QLineEdit#secondEditor
  ```

- **The `focus` event source,** always on, has an event for each change of
  where focus is, with Qt's reason and the old and new chains in `data`:

  ```
  @0x... QLineEdit#secondEditor (MouseFocusReason), from @0x... QLineEdit#firstEditor (the focus widget of the proxy's widget)
  ```

  Focus leaving with the window's activation is an event too
  (`ActiveWindowFocusReason`), so an editor that "never got a focus-out"
  shows as an event that is missing.

  After a key sent from outside Sonde (xdotool, a real keyboard), read this
  source with `event_read {"sources": ["focus"]}`: it says whether focus moved,
  and where.

  When a function of the application's moved the focus, the message ends with
  it, `; by MainWindow::showResults(…) (myapp)`
  ([which code did it](https://github.com/asgeir/sonde/blob/v1.32.0/docs/guide/tools.md#which-code-did-it)).

`input_keys` enters Qt where a key from the platform does, so its keys go
through Qt's shortcut handling as a real key's do: a `QAction`'s or a
`QShortcut`'s shortcut fires (with the window active).

**Hover.** The pointer tools (`input_click`, `input_move`, `input_drag`,
`input_scroll`) compare what reacts to hover under the pointer before and
after, once the settle time is over, and add a line when it changed:

```
Hover: entered @0x... QGraphicsItem; left @0x... QGraphicsProxyWidget
```

What reacts to hover is a Graphics View item that accepts hover events, or a
Qt Quick item that does or has a `HoverHandler`. Plain widgets all get enter
and leave; `object_at` says what is under the pointer.

The line is worked out from what is under the pointer, so before it says
"entered", the tool checks what would stop hover being delivered: an item
that has grabbed the mouse in its scene, a widget that has grabbed it, or an
open popup. Then the line names it instead
(design [0070](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0070-hover-that-was-delivered.md)):

```
Hover: none delivered: @0x... Ruler has grabbed the mouse in @0x... QGraphicsScene; under the pointer and accepting hover: @0x... QGraphicsItem
```

Each reply compares with what the last one reported, so when the grab ends,
the next move, even of a pixel, says "entered".

## When the window isn't active

While the user types to you in a terminal, the application's window is
usually not active, and Qt treats an inactive window differently: it
matches no shortcuts, and a Qt Quick item gets no key focus.

**The keyboard tools and `input_drag` make the window active inside Qt
only** (designs [0079](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0079-activating-a-window-inside-qt.md) and
[0141](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0141-a-drag-from-the-background.md)). When the
application is in the background, `input_keys`, `input_text` and
`input_drag` tell Qt that the target window is active for the length of the
call, and give the focus back afterwards. The platform isn't told, so the
keyboard stays with the terminal. Shortcuts fire, and keys reach the focus
widget or item, as in an active window. A drag starts as it would after a
person's press, which activates the window first: KDE's file views, for
one, give their drag to `QApplication::activeWindow()`, and Qt ignores a
drag given to no window. The first time in a session, the reply says so:

```
Note: the application is in the background, so Sonde made @0x... QWidgetWindow "Sonde tour" active inside Qt for this call: Qt acted as for an active window (shortcuts, focus, QApplication::activeWindow()), and the keyboard stayed with the other application. The application saw its window gain and lose focus.
```

After that, the reply says "(Active inside Qt for this call.)", and its
structured content has `windowActive: false` and `activatedInQt: true`.

The application sees what it would see if the user clicked its window
and went back:

| | macOS | X11 |
|---|---|---|
| `focusWindowChanged`, and focus in and out of the focus widget (`editingFinished` on a line edit) | each call | each call |
| `applicationStateChanged`, Active then Inactive | no | each call |
| The keyboard leaves the user's application | no | no |

Windows and Wayland aren't checked yet. Offscreen, windows are always
active. `app_info` says whether it is on (`activateInsideQt`: `on`, `off`,
or `unavailable` in a Qt that doesn't export the function Sonde uses), and
`SONDE_ACTIVATE_INSIDE_QT=0` turns it off
([reference.md](troubleshooting.md#environment-variables)).

**Sonde doesn't ask the platform to activate the application.** On X11 that
would take the keyboard from the terminal, and on macOS, Wayland and Windows
it is usually refused (design
[0078](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0078-acting-on-an-inactive-window.md)). The keyboard tools
and `input_drag` ask it only when another of the application's windows is
active, as a click in the application would.

**A window whose dialog has the focus** counts as inactive too, though Qt
calls it active while one of its dialogs, or another window shown in front
of it (a transient window), has the focus: its shortcuts don't match, and
`QApplication::activeWindow()` is the dialog, or none for a Qt Quick
window. The keyboard tools and `input_drag` ask the platform to activate it
first, and the reply names where the focus was, or says that the platform
didn't activate the window within half a second (design
[0143](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0143-a-window-whose-dialog-has-the-focus.md)):

```
Activated @0x... DolphinMainWindow "dragsrc": the focus was in its @0x... QQuickWindowQmlImpl "Tools".
```

While a menu or a modal dialog has the focus, they act at once: activating
the window would close the menu, and a modal dialog blocks the window
anyway.

**The other mouse tools, and the keyboard tools and `input_drag` when
activation inside Qt is off or unavailable,** act on the inactive window.
Clicks, moves, drags and scrolls arrive as usual, but a click doesn't
activate the window, as a person's would. Their structured content has `windowActive: false`. Only the
keyboard tools add a note, since focus is what it is about
([0099](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0099-what-input-did.md)); the first in a session ends
with it in full:

```
Note: @0x... QWidgetWindow "Sonde tour" wasn't active (the application is in the background). Ctrl+N is the shortcut of @0x... QAction#addAction, but it didn't fire: shortcuts need an active window. Keyboard focus and the text caret may differ from real use; pointer events were delivered as usual. To act as with an active window, ask the user to click the window once, or hand it over with app_handover.
```

- A missed shortcut is in the structured content too: `missedShortcut`,
  with the `keys` and the `action`.
- The keyboard tools name where the keys go: "Focus: none while the window
  is inactive; its keys go to QLineEdit#nameEdit".
- After the first note, the reply says only "(Window inactive.)". The full
  note comes again when a shortcut is missed, and the first time after the
  window was active again.

## Menus, toolbars and shortcuts

An application's commands are usually `QAction`s, in menus, tool bars and
shortcuts. They are easy to miss: a closed menu is a hidden widget, and
`object_tree` skips hidden subtrees by default. A main window can also have
hundreds of them as children, so `object_tree` counts each object's actions
on one line (`321 QAction children: action_list lists them`) instead of
listing them. `action_list` lists them all:

```
@0x8551dbfa0 QAction#clearAction "Clear history"  Ctrl+L  [File]
@0x8551dbf90 QAction "About"  [File]
```

Each line gives the id, the text (without `&`), the shortcut, and where the
action appears (`[Edit > Recent, toolbar mainBar]`), plus `(checked)`,
`(disabled)` or `(hidden)` when they apply. Filter with `text` or `window`.
Separators, the entries that open menus, and actions with neither text nor a
shortcut are left out. Actions are found through their owner, if it is in the
tree, as `QMenu::addAction()` and friends make it, and through the menus, menu
bars and tool bars that show them, whoever owns them. A KDE application keeps
its menus' actions in a `KActionCollection`, which has no parent and so isn't
in the tree; they are found through its menus, and their ids work like any
other. An object spec by name, such as `file_quit`, doesn't find them: use the
id.

To run a command there are two ways, which test different things:

- `object_invoke {"object": "<id>", "method": "trigger"}` runs the command
  directly. It doesn't open the menu, and does nothing if the action is
  disabled.
- `input_keys` with its shortcut goes through Qt's shortcut handling, as a
  user's key press would. [To ask what it would
  trigger](#which-action-does-a-shortcut-trigger), add `"dryRun": true`.
- `input_click` on the action clicks its entry in an open menu or in the
  menu bar, or its button, such as on a tool bar. An action only in a closed
  menu is shown nowhere, and the error says to use `trigger`, or names the
  entries to click to open its menu, from the menu bar down, each by its id:
  `input_click {"object": "@0x…"} ("Tour"), then input_click {"object":
  "freezeAction"}`.

To test the menus themselves, click through them: `input_click` on a menu's
own entry (its `menuAction()`, such as `QAction[text=&File]`) opens it, and
then on the action inside. Into a menu, `input_click` moves the pointer in a
few steps before it presses, as a hand does: with Qt 6.8, a menu closes on a
press that comes before the pointer has moved in it several times.

`object_tree` helps here too. Its note about hidden subtrees names them,
closed menus with actions first, for example:
`@0x... QMenu title="&File" (hidden): 3 object(s), 3 QAction`. A `className`
search such as `{"className": "QAction"}` looks inside hidden subtrees
unless you pass `visibleOnly: true`. In such a search, `depth` counts only
the matching objects, so it finds a match however deep it is, as QML items
often are.

### Which action does a shortcut trigger?

`input_keys` with `"dryRun": true` asks Qt which action or shortcut some keys
would trigger now, and presses nothing
([0154](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0154-which-action-a-shortcut-triggers.md)). In an editor
with two views, each with its own Ctrl+F:

```
Ctrl+F would trigger @0x... QAction#findLeft. Nothing was pressed.
Not now: @0x... QAction#findRight (only with the focus in @0x... QPlainTextEdit#right)
```

"Not now" lists up to five others with the same shortcut, with the facts that
decide: whether each is enabled, which widgets it was added to, and where it
applies (Qt calls that its shortcut context). An action "added to no widget"
never answers to its shortcut.

When several match at once, Qt triggers none of them:

```
Ctrl+G is ambiguous and would trigger nothing: @0x... QAction#amb2, @0x... QAction#amb3, @0x... QAction#amb1 all match now. Nothing was pressed.
```

Pressing such a shortcut says so too, in the "Delivered to" lines and as
`ambiguousShortcut` (the `keys` and the `objects`) in the structured content:

```
  key: (ambiguous shortcut, nothing triggered) @0x... QAction#amb1; also @0x... QAction#amb2, @0x... QAction#amb3
```

The structured content of a dry run has `keys`, `objects` (the ids that match),
`others` ("Not now"), and `result`:

| `result` | What the keys would do |
|---|---|
| `triggers` | Trigger the one object |
| `ambiguous` | Nothing: several objects match |
| `kept` | The focused object takes the key itself, as a text field does Ctrl+Z, before Qt looks for a shortcut |
| `begins` | Nothing yet: they begin a longer shortcut, such as `Ctrl+K, Ctrl+C` |
| `ends` | Nothing: the last key isn't the next one of the longer shortcut, and is lost |
| `none` | No shortcut matches: the key goes to the focused object |

- **What it touches.** The window is made active, as for a real press. The
  focused object is asked whether it wants the key (a `ShortcutOverride`
  event), as Qt asks it about every key. Nothing else reaches the application.
- **Where the focus is decides,** so give the focus to the right object first,
  by a click, say. `object` isn't accepted, since it would move the focus.
- **Several keys** are tried up to the first that does something: what that
  does may change what the rest would do.

## Native dialogs

File and colour dialogs normally come from the platform. They are outside
Qt, so the tools can't see or drive them, and an agent that opens one is
stuck. Set `SONDE_NON_NATIVE_DIALOGS=1` in the environment (debug builds),
and `installStandardTools()` makes them Qt's own widget dialogs instead.

## Taking turns with the user

Some bugs need a person: a drag only they know how to make, a look at
whether something "looks right", a sequence the agent can't guess. And
focus behaves as in real use only while the application's window is active,
so the application is in front, and the agent's own window, with everything
it says, is behind it. `app_handover` shows a small panel in the
application's window for taking turns (design
[0048](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0048-handing-control-between-user-and-agent.md)):

```
app_handover {"to": "user", "message": "Fixed the caret. Type in the editor and tell me if it blinks."}
event_wait {"sources": ["handover"], "timeoutMs": 600000}
```

- The panel has a light (green: the agent is working; red: the user's turn;
  amber: a question for the user), the agent's latest message and its time,
  a box for the user's reply, and a "Hand to agent" button at the bottom. While
  the agent works, the bottom row shows only the message, and a smaller "Take
  back" button is at the top, away from where the user just pressed. A press
  in the half second after the panel changed is ignored, so a double-click
  doesn't hand control straight back (design
  [0084](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0084-a-take-back-button-out-of-the-way.md)). A press leaves
  the keyboard with the application: the buttons take focus only by Tab, and
  when a change hides the panel's reply box or a button that has the focus, it
  goes back to the application's widget, so what the user types next doesn't
  land in the panel ([0171](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0171-the-hand-over-panel-and-the-keyboard.md)).
- `to` is `"user"` to hand over, `"question"` to hand over with a question,
  `"show"` to hand over and record what the user does (below), `"agent"` to
  say what the agent is doing (the user can take control back with the
  button), and `"close"` to remove the panel. `message` is what the
  panel shows, and `window` which window it is in.
- If the panel's window closes during the user's turn, control goes back to
  the agent, and the `handover` event says so, with `"windowClosed": true`
  and what a "show me" turn recorded until then
  ([0092](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0092-tools-that-do-what-they-say.md)).
- When the user presses "Hand to agent", the `handover` source has an event
  with their reply: `The user handed control to the agent: "done, it
  blinks"`. Pressing the button is a click in the application's window, so
  the window is active again, as it is in real use. A press handled after the
  user went to another application, such as one made while the application
  was frozen, still hands control over, but leaves the keyboard where the user
  put it.
- **While the user has control, the tools that act are refused:** the input
  tools, `object_set`, `object_invoke`, `qml_eval` and `window_resize`. The
  tools that read work as usual. The refusal says how the user came to have
  control, and when: "you handed it to them at 14:02 with app_handover",
  "they took it back at 14:05 with the hand-over panel's button", or "they
  started recording a bug". Only the user hands control back; the agent
  closes the panel only on its own turn.
- **"Show me"** (design
  [0049](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0049-show-me-recording-the-users-turn.md)): with
  `"to": "show"`, the user's turn is recorded, with the recorder `sonde
  record` uses. The panel says so for the whole turn, with a red light
  and a line under the message, and that passwords aren't recorded. When the user presses
  "Hand to agent", the `handover` event has what they did, one tool call
  per line in its message, and as the recorder's steps in its data (at
  most 200):

  ```
  The user handed control to the agent, and showed you 3 step(s):
    input_click({"object":"#couponEdit"})
    input_text({"object":"#couponEdit","text":"SAVE10"})
    input_click({"object":"#applyCoupon"})
  ```

  A click on a table's cell is a line that finds the cell, then clicks it,
  since a cell has no name: `{ const cell = model_locate({ object:
  "#itemsTable", row: 2 }); input_click({ window: cell.window, x: … }); }`.
  In the data, that step's `call` is `cell_click`, the recorder's name for it
  and not a tool, and its `script` is this line.
  Call the same tools to reproduce it, or put them in a
  [repro script](https://github.com/asgeir/sonde/blob/v1.32.0/docs/guide/repro-scripts.md) with a check. "Hand back without it"
  ends the turn and throws the recording away. While `sonde record`
  records, `"show"` is refused, and the other way round.
- **A window the application draws itself** (a `Sonde::Surface`, without Qt
  GUI) has no panel: `app_handover` is there when the application shows the
  turns in its own UI, and the user hands back through it. See
  [Recording what the user does, and taking turns](https://github.com/asgeir/sonde/blob/v1.32.0/docs/guide/without-qt.md#recording-what-the-user-does-and-taking-turns)
  (design [0183](https://github.com/asgeir/sonde/blob/v1.32.0/docs/design/0183-recording-a-surface.md)).
- The panel is Sonde's, not the application's: `object_tree`, `object_at`,
  snapshots, the layout tools and the recorder leave it out. It is in
  screenshots, because the user sees it. The user can drag it to another
  corner, and fold it to its light by clicking the light.
