# 0092: Tools that do what they say

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-10 |
| **Updated** | 2026-12-22 |
| **Implemented in** | "Tools that do what they say, phase 1 (0092)" (2026-12-10), "Answer while a modal dialog is open, and scroll through Qt (0092 phase 2)" (2026-12-10), "Aim at Graphics View items as drawn, a size budget for values, trust while saving (0092 phase 3)" (2026-12-10) |
| **Updated by** | [0094](0094-reading-past-a-cut-value.md) (reading past a cut value) |
| **Related** | [0008](0008-input-delivery-reports.md) (delivery reports), [0023](0023-qml-template-library.md) (trust), [0048](0048-handing-control-between-user-and-agent.md) (hand-over), [0052](0052-objects-that-arent-qobjects.md) (stand-ins) |

## Summary

The repository review of 2026-12-07 found 22 places where a tool does something other
than what it says. On 2026-12-10 each was checked against master by reading the code:
none is fixed, and two are only partly as reported. Most are fixed without changing
what a tool accepts or replies. Six change what an agent sees, and need decisions:

- an input tool whose click opens a modal dialog answers once the dialog is up, instead
  of when the dialog closes;
- `input_scroll` goes through Qt's input path, so a window behind a modal dialog is not
  scrolled;
- a click on a Graphics View item aims through a view that shows it, and a click that
  misses the item says so;
- values in replies have a size budget;
- a hand-over panel destroyed with its window sends the `handover` event;
- trust stays on while a template is saved, and the guide says what trust doesn't cover.

Three fixes turn a wrong success into an error. They are listed too, because a call that
worked before now fails.

## Motivation

These are the findings in the group "Tools behaving wrongly" of the review. Numbers are
the review's. Each was checked against `059beda` by reading the code; nothing was run.

**What an agent sees today.** The worst ones are:
- **A click that opens a modal dialog never answers** until someone closes the dialog
  (37). The click is delivered synchronously, so `QDialog::exec()` runs inside Sonde's
  call, and the reply is only prepared after it returns. The session doesn't hang:
  calls made meanwhile run inside the dialog's event loop and are answered. So an agent
  that guesses can click OK, and then gets the first reply, out of order, describing the
  window as it was before the dialog. One that doesn't guess waits for its client's
  timeout. Meanwhile a recording counts the person's clicks in the dialog as Sonde's own,
  and leaves them out.
- **`object_set geometry {"x": 10}` succeeds** and collapses the widget to `QRect(10,0,0,0)`
  (51): missing fields become 0.
- **`state_wait` with `gone` and a spec that doesn't parse** succeeds at once (46): a
  parse error and "nothing matches" are the same failure.
- **A Graphics View item in a zoomed view, or one shown in a second view,** is clicked
  in the wrong place (39, 40), and the reply never says the click missed it.
- **`object_inspect` of a property holding a large list,** or `model_read` of long
  texts, gives megabytes, and the application stalls while converting it (53).

## The MCP specification

Checked on 2026-12-10, from [the survey](../research/mcp-seps-2026-12.md) and the
specification revision 2026-07-28:

- **Tasks** ([SEP-2663](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2663),
  Final, Beta, for 2026-07-28 only). A tool call may answer with a handle that the client
  polls. That would fit a click whose effects take a while, but no client Sonde's users
  run polls tasks yet, and the survey keeps it on "watch". Not used: decision 1 answers
  early instead, and a call that later moves to Tasks can keep the same reply text.
- **Progress notifications** (`notifications/progress`, core). They report while a call
  runs; they don't end it. They don't help when the agent needs the reply to act on the
  dialog. Not used.
- **Resource links** (`resource_link` content, core). A large value could be given as a
  link the client reads when it wants. Each value would need a resource with a lifetime,
  and an agent that wants the value pays a second round trip. Not used: decision 4 cuts
  values and says how to read more.
- Nothing in MCP covers input, geometry or trust. Not applicable.

## Design

### Answering while a modal dialog is open (37)

Before it delivers a press, a key or a release, an input tool arms its settle timer, as
it does now after delivery. If the timer fires while the delivery hasn't returned, Qt is
running a nested event loop inside it: a dialog's `exec()`, a menu's, or a drag's. The
tool answers then, with:

- what it delivered so far and where it landed, as today;
- a line naming what holds the loop: `QGuiApplication::modalWindow()`, else the active
  popup, else "a nested event loop";
- in the structured content, `"waiting": {"window": "<id>", "title": "..."}`.

For example: `Clicked at (120, 40) in mainWindow on QPushButton#save. A modal dialog
opened and is waiting for an answer: @0x6000... QMessageBox "Save changes?". Its
buttons are reachable with the input tools.`

When the delivery returns later, the tool doesn't answer again: a call answers once
(`ToolCall` already ignores a second answer). A release still due when the loop started
is delivered when it returns, as Qt would. The press that opened a menu on press leaves
the release for after the menu closes, at the press's position, as now.

While the loop runs, the recorder doesn't count the user's input as Sonde's own. The
`Injecting` mark is held per event-loop level, not for the whole call.

### `input_scroll` through Qt's input path (45)

`input_scroll` sends its `QWheelEvent` straight to the window, so a QML window behind a
modal dialog scrolls. It resolves Qt's `handleWheelEvent` the way `focusWindowChanged()`
already resolves its private functions. Where that isn't available, it checks
`QGuiApplication::modalWindow()` itself. A blocked window gets the delivery report's
"nothing received it" and a line naming the modal window, as a click does. It is marked
as injected, so a recording leaves it out.

### Graphics View items: a view that shows the item, and misses reported (39, 40)

- **The rectangle** comes from `item->deviceTransform(view->viewportTransform())`, which
  handles `ItemIgnoresTransformations`.
- **The view** is the first of the scene's views that is visible and whose viewport
  meets the item's rectangle; if none does, the first visible view; if none is visible,
  the first. Proxy widgets already work this way (`shownIn()`). The tree keeps items
  under the first view, so ids and specs don't change.
- **An item outside its view's viewport** fails the call: "SomeItem is outside the
  visible part of the view; scroll it into view first". No tool scrolls on its own.
- **A miss is reported.** The delivery note "the press did not reach …" is turned off
  for every Graphics View target today. It is turned on: the press missed when the item
  under the point is neither the target nor inside it.

### A size budget for values (53)

`variantToJson` gets a budget, passed by each tool, and stops converting when it runs
out, rather than converting everything and cutting the text:

- **A string, or a byte array's text,** longer than 2,000 characters is cut, and ends
  with `… (N characters)`.
- **A list or a map** with more than 200 elements keeps the first 200, and ends with an
  element `"… N more"`.
- **One reply** stops converting after 1 MB of text: later values read `"… not read:
  the reply is full"`.

The text replies keep their 200-character cut. The same cut now applies to dynamic
properties, which have none today. A cut value says how to read the rest: `qml_eval`
on a slice, or `model_read` over fewer `rows`. No tool gains an argument.

The budget applies to `object_inspect` (text and structured), the echoes of `object_set`
and `object_invoke`, `model_read` cells, and the arguments that `signal_watch` and
`signal_trace` record.

### The hand-over event when the panel dies (42)

When the hand-over panel is destroyed with its window, the turn goes back to the agent,
as now, and the `handover` event is sent: turn `agent`, the steps recorded so far, and
`"windowClosed": true`. An agent waiting on `event_wait` for it is woken.

### Trust while saving a template (57, 58)

- **57:** `ui_template_save` compiles the template to check it with the trust guard off.
  Compiling runs no QML, but resolving an import can load a C++ plugin that a `qmldir`
  names. A cloned project's library could therefore run native code when an agent saves
  a template that imports it. The guard stays on: an import that isn't trusted yet makes
  the save fail with the trust refusal, as opening it would.
- **58, the double read:** the guard hashes a file, and the engine reads it again. Only
  a writer active at that moment can use the gap, and 0023 excludes the one writer that
  could, the agent. It is written down in [qml-windows.md](../guide/qml-windows.md), not
  changed.
- **58, imports from outside the libraries** are never checked: a trusted template with
  `import "../shared"` runs whatever is there later. The trust refusal and `sonde trust`
  list those outside files, so the user sees what they are trusting. The guide says so.
  The guide's "only if you trust the content of each file it loads" overstates it today.

### Calls that used to succeed and now fail

- **44:** `x == width` or `y == height` is outside the window: the range is `[0, width)`.
- **46:** `state_wait` checks each spec's syntax when it starts, and fails on one that
  doesn't parse, or is empty.
- **51:** a geometry value (`QRect`, `QPoint`, `QSize` and the rest) needs every field,
  as a number, and fails with the existing "Cannot convert" message otherwise.

Each turns a wrong success into an error that says what's wrong. 1.x keeps the tools'
arguments and replies; it doesn't promise to keep a bug.

### Fixes that change nothing an agent asked for

| # | What | Fix |
|---|---|---|
| 38 | A tool's modifiers stay in `keyboardModifiers()`; a window closed by ctrl+W skips the releases | A final event with no modifiers, after each action |
| 41 | A `BugRecorder` made before `installStandardTools` gives two Recorders | `installInputTools` uses the one there is |
| 43 | A window destroyed mid-press leaves the button pressed | Clear the button before the window check |
| 47 | `state_record` stops hearing a path once an object along it changes | Listen again when a step of the path changes |
| 48 | Retired trace handlers and signal watchers are kept until their object goes | Remove the filter at once; delete those whose sender is on the main thread |
| 49 | The stand-in owner's `destroyed` connection is added again each time | Connect once per owner |
| 50 | `uniqueSpecFor` names a stand-in by its C++ class, so a recording aims at the view | Use the stand-in's class |
| 52 | `object_tree` lists a hidden stand-in | Read its dynamic `visible` |
| 54 | A trust request's later round is ended by the first round's timer, and its grant is lost | One deadline per call |
| 55 | `qml_eval` runs an expression twice when it retries after a ReferenceError | Retry only if the missing name is defined in the other context, checked without side effects |
| 56 | The QML debug walk can take a sibling for the object | Compare type and source location too |

## Phases

1. **The fixes in the table, and the three calls that now fail.** Internal, one PR.
2. **Modal dialogs and `input_scroll`** (37, 45), and the hand-over event (42).
3. **Graphics View geometry, the size budget, and trust** (39, 40, 53, 57, 58).

Each phase has tests that fail before it: a dialog opened by a click, a zoomed view
with an item that ignores transformations, an item in a second view, a list of 10,000
elements, a template importing a plugin.

## Alternatives considered

- **Answer a click inside a dialog with Tasks.** The best fit later; no client polls
  tasks today.
- **Deliver clicks with a posted event, so the tool returns before the dialog opens.**
  The delivery report (0008) needs the delivery to happen inside the call. The reply
  would then describe nothing.
- **Scroll a Graphics View item into view before clicking it.** It changes the
  application's state behind the agent's back; failing with a reason lets the agent
  choose.
- **A `full` argument on `object_inspect`** for values past the budget. More tool-list
  tokens for a rare need that `qml_eval` and `model_read` already cover.
- **Refuse templates that import from outside the libraries.** It would break templates
  that share a project's components. Showing the files lets the user decide.

## Decisions

All accepted on 2026-12-10, as proposed:

1. **An input tool answers once a nested event loop has run for its settle time,**
   naming the modal window.
2. **`input_scroll` goes through Qt's input path,** and a blocked window reports that
   nothing received the wheel.
3. **Graphics View items are aimed through a view that shows them; outside the viewport
   fails, and misses are reported.**
4. **A size budget: 2,000 characters per string, 200 elements per container, 1 MB per
   reply, with no new argument.**
5. **Trust stays on while saving; outside imports are listed, not refused.**
6. **The three wrong successes become errors in 1.x.**

## Implementation notes

### Phase 1

Each fix has a test that fails on the code before it, apart from 43, 48, 54 and 56, below.

- **38, modifiers.** A final mouse move with no modifiers doesn't work: Qt drops a move to
  the point the pointer is already at, and `keyboardModifiers()` keeps the last event's.
  So each pointer tool ends with a key release for each modifier it held
  (`dropModifiers()` in `inputtools.cpp`), sent like the tool's other events; `input_keys`
  and `input_text` release theirs the same way. `GuiTest.ModifiersDoNotOutlastTheTool`.
- **43, a window destroyed mid-press.** The pressed button is cleared before the window is
  checked, and recorded as pressed only after the press was delivered. No test: a window
  can't be destroyed safely inside its own press event from a test.
- **44.** `checkTarget()` takes `[0, width)`. `GuiTest.APointOnTheFarEdgeIsOutside`.
- **46.** A new `specError()`, beside `parseSegment()`, says why a spec doesn't parse;
  `state_wait` calls it for every condition's spec when it starts. A missing object is
  still a wait: `#noSuchObject` with `gone` is met. `StateTest.ASpecThatDoesNotParseFails`.
- **47.** The listener connects each intermediate step of the path to a slot that listens
  again along the whole path (and starts polling if a step can't be heard).
  `StateTest.RecordFollowsAPathWhoseObjectChanges` replaces the object along the path 50
  times in one burst and expects 51 changes; the old code heard 12.
- **48, retired handlers.** A trace's handler removes its event filter when it retires, if
  its object is on this thread. The second half of the fix, deleting retired handlers and
  signal watchers whose object is on the main thread, isn't done: a worker thread may emit
  a main-thread object's signal, and Qt's disconnect doesn't wait for an emission already
  under way, so the object's thread doesn't make deleting safe. They are kept until their
  object goes, as before. No test: Qt has no public way to list an object's event filters.
  Later, in "Take a trace's filter off an object as it moves threads" (2026-12-10): the
  object's thread when traced wasn't enough. The chaos test, under ThreadSanitizer, moved a
  traced object to a worker thread, and `retire()` then wrote its filter list from the
  main thread while the worker read it. The handler now takes the filter off on the
  object's `ThreadChange` event, which Qt sends on the old thread just before the move.
  `TraceTest.AnObjectThatMovesThreadsTakesTheFilterOffAsItGoes` counts Qt's warnings about
  a filter of another thread: 29,960 before, none now.
  The chaos job crashed twice in CI after this change, in Qt's `doActivate()` as a timer
  fired on a worker thread, and it was reverted for a while; but the race came back on
  seed 3, and about 50 local runs with the change, under ThreadSanitizer and as x86_64,
  neither raced nor crashed. It came back with "Print a backtrace when the chaos test
  crashes" (2026-12-10), so another crash shows where. The 1.15.0 review found the likely
  cause, not this change: Sonde put Qt's signal-spy callback set back to null when its
  last trace ended, and Qt reads the set twice per emission, using the second read
  without a null check (design 0086's implementation notes).
- **49.** A set of owners whose `destroyed()` is connected, emptied as each goes.
  `GraphicsViewTest.AnOwnersStandInsComingBackDoNotConnectAgain` (6 connections before, 1
  now).
- **50.** `specClassOf()` gives a stand-in's item class; `uniqueSpecFor()` and
  `describeBrief()` use it. `GraphicsViewTest.ASpecForAnItemNamesItsClass`.
- **51.** `numberField()` requires each field and checks it is a number; a value that
  isn't an object gets "Cannot convert ... give an object with x and y".
  `JsonToVariant.GeometryNeedsEveryField`.
- **52.** `isHidden()` reads `visible` with `QObject::property()`, which finds a stand-in's
  dynamic property. `GraphicsViewTest.AHiddenItemIsLeftOutOfTheTree`.
- **54.** Each round has its own `QTimer`, stopped when the round is answered. No test: it
  needs a two-minute wait, and the deadline is a constant.
- **55.** The missing name is read from the ReferenceError, and the expression runs again
  only if `typeof name !== "undefined"` in the type's own file.
  `GuiTest.QmlEvalSeesTheImportsOfATypesOwnFile` (an expression that adds 1 and then
  names nothing either file has added 2 before).
- **56.** Qt has no public API for an object's QML type or the place it is declared, so the
  walk can't compare those with what the service says. It compares the siblings instead,
  up to and including the object: the same object names, in the same order. Qt's service
  lists every child but contexts, as `serviceChildIndex()` counts them. A sibling added or
  removed before the object between the question and the answer fails the lookup ("try
  again") rather than naming the wrong object. Comparing the whole list failed the tour: a
  Rectangle makes its `border` pen the first time it is read, after the service answered,
  and a child added at the end doesn't move the object. No test for the race; the binding
  tests and the tour check the walk still finds the object.

### Phase 2

- **37, the early answer.** `NestedLoopAnswer` arms a timer before an input tool delivers
  (`input_click`, `input_drag`, `input_keys`, `input_text`) and disarms it after; only a
  nested event loop can run it in between. The interval is the settle time, at least
  100 ms, so a short `processEvents()` in a handler doesn't count. The answer finishes the
  call; `finishAfterSettle()` then skips it, and the keyboard tools release their in-Qt
  activation (design 0079) themselves, since its summary, which would, never runs.
  `GuiTest.AClickThatOpensAModalDialogIsAnsweredWhileItIsOpen` clicks a button whose slot
  runs `QDialog::exec()`, reads the answer from inside the dialog's loop, and clicks the
  dialog's OK button through Sonde. Before, the call never answered while the dialog was
  open.
- **A dialog opened after delivery.** Checking with `build/sonde` found a case the design
  missed: a menu runs its action, or a handler queues the dialog, after the click's
  delivery has returned, so the dialog's loop runs during the settle wait and the reply
  came back as if nothing happened. Each input tool now notes `modalWindow()` when it
  starts; a different one when it replies is named, with `waiting`. This also covers
  `QDialog::open()`, which runs no loop (`GuiTest.AClickThatOpensADialogWithOpenNamesIt`).
  The check found that `QMessageBox::about()` is modeless on macOS, so there was nothing
  to name.
- **`waiting.window`** is the id the tree and `window_list` give the window (design 0056):
  the `QDialog`, not its `QWindow`.
- **Who did what in the dialog.** `Injecting` and the `DeliveryRecorder` remember the
  event-loop level (`QThread::loopLevel()`) they began at, and ignore events at a deeper
  one. Only `exec()` raises the level, not `processEvents()`. No test: a recording counts
  only spontaneous events, which a test can't make.
- **45, `input_scroll`.** QtGui exports `qt_handleWheelEvent()` for tests, as it does
  `qt_handleMouseEvent()`, but it queues the event, where the mouse one delivers at once.
  So the tool looks up both it and `QWindowSystemInterface::flushWindowSystemEvents()` by
  symbol name, as `handleFocusWindowChanged()` is looked up (design 0079), and flushes
  after sending. Without both, it sends the event to the window as before, unless a modal
  window blocks it. Flushing also delivers anything else the window system has queued,
  as Qt's next loop iteration would. The Windows names are unchecked until CI's Windows
  job runs the tests. `GuiTest.AWindowBehindAModalDialogDoesNotScroll` (the list behind the
  dialog scrolled to 9 before).
- **The note on a blocked window.** The design said a click already names the modal
  window; it didn't, it only said the press missed its target. `blockedNote()` follows
  Qt's rule (an application-modal window blocks every other window, a window-modal one the
  windows below it) and is added to `input_click`'s and `input_scroll`'s replies.
- **The pointer's position** is now recorded before an event is delivered: a dialog the
  event opens may take further clicks meanwhile, and recording it after would undo them.
- **42.** The panel's `destroyed` handler sends the `handover` event if it was the user's
  turn, with `windowClosed` and what a "show me" turn recorded until then; the event's
  schema has the new field. `GuiTest.HandoverPanelGoesWithItsWindow`.

### Phase 3

- **39, 40, aiming.** `Graphics::viewportGeometry()` maps the item's bounding rectangle
  through `deviceTransform(viewportTransform())`, and picks the view as the design says.
  The tree still puts items under the first view, so ids and specs are unchanged. Tests,
  each failing before: `GraphicsViewTest.AnItemThatIgnoresTransformationsIsClickedWhereItIsDrawn`
  (a rectangle with its corner at its position, in a view zoomed three times),
  `AnItemIsClickedThroughAViewThatShowsIt` and `AnItemOutsideTheViewportFails`.
- **40, the miss.** `resolveTarget()` asks `Gui::objectsAt()` what is on top at the
  point, before delivery, for a target in a Graphics View (a `QGraphicsObject`, or an
  object with a `QGraphicsView` above it in the tree), and the note follows from that
  instead of the delivery report. Asking after delivery would call a click that deletes
  or moves the item a miss. A stand-in of another integration keeps the old rule: no
  note, since nothing tells. `GraphicsViewTest.AClickOnACoveredItemSaysItMissed`. On the
  graphics-scene example through `build/sonde`, clicks on boats, a label's field and the
  lighthouse reach them with no note.
- **53, the budget.** The public `variantToJson()` is unchanged: an application may call
  it, and cutting its values would change what they get. The tools use a private overload
  that takes a `ValueBudget` (`valuebudget_p.h`). A byte array is cut by characters but
  says its length in bytes, and only its first 8,000 bytes are decoded. A map keeps its
  first 200 keys in order and ends with the key `"…"`. One budget is shared by
  `object_inspect`'s properties, by `model_read`'s cells, and by one emission's arguments
  in `signal_watch` and `signal_trace`; an echo of `object_set` or `object_invoke` has its
  own. `VariantToJson.ABudgetCutsLongValues`, `AFullReplyReadsNoMore`,
  `IntrospectionTest.InspectCutsLargeValues`, `ModelTest.ALongCellIsCut`.
- **The note on a cut value.** The design said the note names `qml_eval` on a slice. On
  the graphics-scene example that tool doesn't exist: it comes with the Quick library. The
  note now says what was cut, and suggests `qml_eval` only where the server has it
  (`Server::hasTool()`). An application without it has no way to read the rest; that is
  in [rough-edges.md](../rough-edges.md). `model_read`'s note says to read fewer rows.
- **57.** `compiles()` keeps the guard on, and fails with `untrustedReply()` when the
  guard refused a file. The file being saved is passed (`LibraryGuard::allow()`): the
  engine compiles the new text, not what is on disk, which with `replace` may be an
  untrusted older version. `QmlTemplateTest.ASaveWhoseImportIsNotTrustedIsRefused`.
  `ALinkInTheLibraryIsNotTrustedForWhereItLeads` saved a template importing linked
  components that weren't trusted, then checked that opening it failed; the save now
  fails instead, and the test checks that.
- **58.** `Trust::outsideImports()` reads a file's `import "path"` lines, resolves each
  from the file's directory, and keeps those outside every library. The part of the path
  that exists is made canonical, so a file not there yet compares with canonical library
  directories (`/var` and `/private/var` on macOS; `Trust.OutsideImportsAreThoseThatLeaveTheLibraries`
  found it). `untrustedReply()` lists them, and `sonde trust` prints a line under each file
  (the smoke test's `check_trust`). The double read is written down in
  [qml-windows.md](../guide/qml-windows.md#trusting-templates), as decided.
  `QmlTemplateTest.TheRefusalNamesImportsFromOutsideTheLibraries`.

### The review of 1.15.0

The release review found four gaps in what phase 2 built, each with a test that fails on
the code before it:
- **A drag the application starts.** `input_drag` pressed, and the application's
  `mouseMoveEvent` called `QDrag::exec()`, whose loop `NestedLoopAnswer` answered: the
  call ended with the drag held, and the rest of the moves never came. Now the moves and
  the release are sent one at a time (`deliverDragSteps()`), each delivery arming a 30 ms
  timer that carries on from inside a nested loop, unless a modal window opened. Qt's own
  drag loop (`QSimpleDrag`, `QXcbDrag`) reads Qt's input, so the drop happens; Windows'
  and macOS's read the real mouse and still can't be driven. The test runs on the
  `minimal` platform, whose drag is `QSimpleDrag`, as a second ctest entry: offscreen's
  drag ends at once.
- **Input the user made while `input_scroll` ran** was delivered by its flush inside the
  `Injecting` mark, so a recording left the user's wheel out. The queue is delivered first
  (`deliverQueuedInput()`), then the tool's wheel alone.
- **A window-modal dialog** blocks its window's parents and their other children, as
  `QGuiApplicationPrivate::isWindowBlocked()` decides, but `blockedBy()` named it only for
  the window it was on. It now walks up from the target as Qt does.
- **Calls without a session** (2026-07-28 over HTTP) shared the empty session id, so after
  one got the full inactive-window note every other client got the short line. Such calls
  are never remembered.

## References

- The review's findings 37 to 58, checked against `059beda` on 2026-12-10.
- `src/gui/inputtools.cpp`, `src/gui/keyboardtools.cpp`, `src/gui/handover.cpp`,
  `src/widgets/graphicsitems.cpp`, `src/core/objecttree.cpp`, `src/core/statetools.cpp`,
  `src/core/staterecord.cpp`, `src/core/signaltrace.cpp`, `src/core/signaltools.cpp`,
  `src/core/standin.cpp`, `src/quick/qmlwindowtools.cpp`, `src/quick/qmltools.cpp`,
  `src/quick/qmldebugclient.cpp`, `src/quick/qmltemplates.cpp`
