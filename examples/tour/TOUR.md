# The Sonde tour: instructions for the agent

The user asked you for a tour of Sonde, a demonstration, or what Sonde can do. These are
your instructions for giving it, in this application, which was built for it. If they
asked for something else, such as to change this application or try one tool, do that
instead, and leave this file aside.

## How to give the tour

- **Start the application** with `../../build/sonde start` in this folder. It builds the
  application if it needs to, starts it, and waits until Sonde listens. If `build/sonde`
  isn't there, Sonde isn't built yet: say so, and give the user the commands in
  [README.md](README.md).
- **Its window takes the keyboard when it opens,** as any new window does. Tell the user
  so, and to click the terminal before they type an answer: until then, what they type
  goes into the application. If the user says they can't see the window, ask them to bring
  it up: the window manager decides what is in front, and no tool can raise it.
- **Call the tools** through MCP if this session has them (`.mcp.json` connects them
  through `sonde bridge`), or else through `sonde`:
  `../../build/sonde object_tree '{"root": "tourWindow", "depth": 3}'`. `sonde describe
  TOOL` gives a tool's arguments. The MCP tools may appear only once the application runs:
  look for them again after starting it, and use them from then.
- **Offer the chapters once,** at the start, as a short list with their numbers, and let
  the user choose. Take a chapter by name or by number, or a tool or feature that isn't
  one: show that, and stop.
- **Keep each chapter short:** say in a sentence what it shows, make its calls, and point
  out in the answers what the chapter says to. Say it in your own words, about what you
  got; the answers differ from one platform, window size and version of Sonde to another,
  so don't promise exact output.
- **After each chapter,** ask once whether to go on, and to which. If the user says stop,
  or enough, or turns to something else, stop, and don't offer the tour again in this
  session.
- **Skip what the user says they know.** Don't explain it anyway.
- **The user's turns** are offers, not requests. Each comes with its question: ask that, and
  nothing about how it is done, such as a menu or what to click. A user who has the steps
  starts on them, and nothing is recorded until you hand over. If they say yes, call
  `app_handover` first, and only then tell them what to do. If they have already said that
  they want this turn, or every turn, don't ask: hand over when the chapter comes to it. If
  they don't want it, go on. If they do it before you hand over, nothing is recorded: say so
  in a sentence, say what changed from what you read, and go on; offer the hand-over again
  only if they want to see their steps. Once they hand it back, the panel stays, saying "Agent
  working": close it with `app_handover {"to": "close"}`.
- **Some of what the application shows lasts a moment:** the status bar's messages, three
  seconds, and the summary of chapter 6, until the number of items next changes. Don't tell
  the user to look at them; tell them what the answers say they showed.
- **Say what you will change before you change it:** the application is the user's while the
  tour lasts, above all what they set themselves in a turn. A sentence before the call is
  enough, in the same message, before the calls; if they have asked you to ask first, ask.
  Removing an item, even one of yours, needs its sentence: say which, and that it is yours.
  Chapters 8 and 9 press "Process all", which changes the state of every item, the user's
  too, and can't be undone: ask before it.
- **At each of the user's turns, remind them of the keyboard:** it stays with the
  application once they have clicked there, so they should click the terminal before they
  type to you again.
- **When the tour ends,** stop the application with `../../build/sonde stop`, unless the
  user wants to keep using it.

## The chapters

1. What is on screen
2. Driving it
3. Tables
4. What changed
5. Layout
6. The log and events
7. QML in the window
8. Over time
9. Freezes and threads
10. Repro scripts
11. Now you try: a bug to find

### 1. What is on screen

**Shows:** how an agent sees the application, without its source: the windows, the
object tree, an object's properties, and screenshots.

**Calls:**
- `window_list {}` and `app_info {}`
- `object_tree {"root": "tourWindow", "depth": 3}`
- `object_tree {"root": "levelView", "depth": 3}`
- `object_inspect {"object": "addButton"}`
- `window_screenshot {}`, then `window_screenshot {"object": "levelPanel"}`

**Point out:**
- Each line of the tree is an object: its id (`@0x...`), class, `#objectName` and what it
  shows. The id and the `#name` both name it in other calls.
- The window is Qt Widgets, and `levelView` is a `QQuickWidget`: its QML items are in the
  tree below it, like the widgets.
- `object_inspect` gives the button's properties, and the signals and slots that the
  other chapters use.
- The screenshot is rendered by the application, at the size of the window's
  coordinates, so a point in the picture is a point the input tools take.

**Guide:** [Which tool answers my question?](../../docs/guide/tools.md#which-tool-answers-my-question)

### 2. Driving it

**Shows:** input as a user's: clicks, typing and shortcuts, where each one went, and
waiting for the result rather than sleeping.

**Calls:**
- `input_click {"object": "nameEdit"}`, `input_text {"text": "Tamarind"}`, then
  `input_click {"object": "addButton"}`
- `state_wait {"object": "nameEdit", "property": "text", "equals": "", "timeoutMs": 2000}`
- `input_text {"object": "nameEdit", "text": "Yuzu"}`, then `input_keys {"keys": "Ctrl+N"}`
- `action_list {}`
- `input_move {"object": "processButton"}`, and `input_scroll {"object": "itemsTable", "deltaY": 3}`

**Point out:**
- The click's answer says which object it reached ("Delivered to"). When a click
  doesn't do what it should, that line says where it went instead.
- `state_wait` returns as soon as the field is empty, which is when the item is added.
- `Ctrl+N` adds an item too: shortcuts go through Qt as a user's keys do. While the user
  types to you, the window isn't active, so Sonde makes it active inside Qt for the call,
  and the keyboard stays with the user's terminal; the answer says so the first time.
  `action_list` lists every command with its shortcut and menu, closed menus included.
- Hovering names the object under the pointer, and what reacted to it.
- New items go at the end of the table, out of sight. Tell the user, who will look for them.
- Tamarind and Yuzu are yours, added by these calls: say so, so that the user knows which
  items are theirs once they have added one, and don't call yours theirs later.

**User's turn:** ask "Do you want to add an item yourself?" Then `app_handover {"to":
"show", "message": "Add an item of your own, then press Hand to agent."}`, then `event_wait
{"sources": ["handover"], "timeoutMs": 600000}`. Their steps come back as tool calls; show them.
A step's `x` and `y` are in the window, not on the screen the user sees: name what was
clicked, rather than give a number they will compare with the screen.

**Guide:** [Driving the application](../../docs/guide/tools.md#driving-the-application)

### 3. Tables

**Shows:** reading the data behind a table, finding a row, and acting on it.

**Calls:** (if chapter 2 was skipped, first add Tamarind: `input_text {"object":
"nameEdit", "text": "Tamarind\n"}`)
- `model_read {"object": "itemsTable", "find": "Tamarind"}`
- `model_locate {"object": "itemsTable", "row": R, "column": 0, "scroll": true}`, with the
  row `model_read` gave
- `input_click` at the point `model_locate` gave, then `input_click {"object":
  "removeButton"}`: first say that this removes Tamarind, which is yours. If the user has
  asked only to see it, show it, and ask before removing it
- `model_read {"object": "itemsTable", "find": "Tamarind"}` again

**Point out:**
- `model_read` reads the model, not the pixels: every row, also those scrolled out of
  view, with the headers.
- `model_locate` says where a cell is on screen, scrolling to it first, and the input
  tools click it there.
- After Remove, the row is gone from the model. Qt selects the row next to it by itself,
  so the details panel shows another item: nobody clicked it.

**Guide:** [Tables, lists and trees](../../docs/guide/tools.md#tables-lists-and-trees)

### 4. What changed

**Shows:** what an action changed, without knowing where to look first.

**Calls:**
- `state_snapshot {"root": "detailsPanel"}`, click the first row of the table
  (`model_locate`, then `input_click`), then `state_diff {"from": "s1"}` (the name the
  snapshot gave)
- `signal_watch {"object": "items", "signal": "itemAdded"}`, `input_text {"object":
  "nameEdit", "text": "Kumquat\n"}` (or another fruit, if the user has added a Kumquat),
  then `event_wait {"sources": ["signals"],
  "sinceSequence": N, "timeoutMs": 2000}` with the `lastSequence` the watch gave
- `signal_trace_start {"object": "tourWindow", "durationMs": 10000}`, `input_click
  {"object": "addButton"}`, then `event_wait {"sources": ["signals"], "contains":
  "messageChanged(\"\")", "sinceSequence": N, "timeoutMs": 6000}`, with the
  `sinceSequence` the click's reply gave, not the trace's: Kumquat's own message may run
  out between the two, and the click's replaces it. It answers when the click's status
  message goes, three seconds on. Then `signal_trace_stop {"trace": T}`, so the message's timer is in the trace
- `signal_unwatch {"watch": W}`

**Point out:**
- The diff lists the properties that changed, with their old and new values: the details
  panel now shows the row clicked.
- The watched signal's event carries its arguments, the name and the quantity, and names the
  application's function that emitted it, `ItemsModel::addItem()`.
- The trace shows every signal that fired below the window, without naming any first:
  the click, and what it led to, in the order they began. Kumquat was added before the
  trace began, which emptied the name field, so this click adds nothing: tell the user
  that it is refused, and why. A signal emitted inside the
  click's handler is indented under `clicked`: the status bar's message, here. A `QTimer`'s
  `timeout()` and an empty `messageChanged` come later, not from the click: the timer
  that takes its message away after three seconds, which the wait waited for. If the
  wait timed out and they aren't in the trace, say so, rather than describe them.

**Guide:** [What did that change?](../../docs/guide/tools.md#what-did-that-change) and
[What fired?](../../docs/guide/tools.md#what-fired-signal_trace_start)

### 5. Layout

**Shows:** why something has its size, what doesn't fit, and the window at another size.

**Calls:**
- `layout_explain {"object": "tagsRow"}`
- `window_resize {"width": 640, "height": 560}`, then `layout_overflow {"object": "tagsRow"}`
  and `window_screenshot {"object": "detailsPanel"}`
- `object_at {"x": X, "y": Y}` at a point on the first tag (`tag-fresh`), from the screenshot's coordinates
- `window_resize {"width": 900, "height": 560}`, and `layout_overflow` again

**Point out:**
- `layout_explain` says what sets the row's size: its height is held at the minimum set
  on the widget itself (`setMinimumHeight(26)` in the source), not by the form layout. It
  has no size hint of its own, which Qt gives as -1.
- Narrow, the last tag is cut off: `layout_overflow` names it, says by how much, and
  which parent clips it. The tags are placed by hand, not by a layout, which is the
  cause.
- `object_at` gives what is at a point and its ancestors.
- Wide again, nothing overflows.

**Guide:** [Why is it that size?](../../docs/guide/tools.md#why-is-it-that-size) and
[What sticks out?](../../docs/guide/tools.md#what-sticks-out)

### 6. The log and events

**Shows:** the application's log, as events, waiting for one, and who closed a window.

**Calls:**
- `event_read {"limit": 0}`, for the `lastSequence`: no events, only where the buffer is
- Empty the name field, if it isn't already (`input_click {"object": "nameEdit"}`, `input_keys {"keys":
  "Ctrl+A"}`, `input_keys {"keys": "Backspace"}`; not `Delete`, which is also Remove's shortcut), then `input_click {"object": "addButton"}`
- `event_wait {"minLevel": "warning", "sinceSequence": N, "timeoutMs": 2000}`
- `event_read {"sources": ["log"], "sinceSequence": N}`
- `input_keys {"keys": "Ctrl+I"}`, which opens the summary, then `input_text {"object":
  "nameEdit", "text": "Medlar\n"}`, and `event_read {"sources": ["windows"],
  "sinceSequence": N}`

**Point out:**
- The status bar says "Type a name first" for three seconds, so the user may miss it. The
  click's answer has it, as the status bar's `currentMessage`.
- The warning was logged with `qCWarning`, and Sonde has it with its category
  (`tour.items`), level, and the file and line that logged it.
- `sinceSequence` makes `event_wait` wait for what comes after the action, not what came
  before.
- Without `sinceSequence`, `event_wait` waits for what comes after the call: too late for
  an action already made, hence the first call, made before the click.
- The summary closed by itself when the item was added, which a user sees as a window that
  vanished. The `windows` events say who did it: `; by TourWindow::closeOldSummary()`. They
  are always on, so an agent can ask afterwards. Each input's answer had them too. The
  summary was open only while the next call ran, too short for the user to see it.

**Guide:** [The application log and other events](../../docs/guide/tools.md#the-application-log-and-other-events)
and [Who closed that window?](../../docs/guide/tools.md#who-closed-that-window)

### 7. QML in the window

**Shows:** QML state, and a binding that an assignment broke.

**Calls:**
- `qml_eval {"object": "levelSlider", "expression": "Math.round(value)"}`
- `qml_binding {"object": "levelDial"}`
- `object_at` at the dial's middle (from `window_screenshot {"object": "levelDial"}`)
- `input_move {"object": "levelSlider"}`: its answer gives the slider's middle, X and Y
- `input_drag {"object": "levelSlider", "toX": X + 80, "toY": Y}`: from its middle, 80 to
  the right. `toX` and `toY` count from the window's corner, as X and Y do. Leave out `x` and
  `y`: with an `object`, they count from the object's corner
- The user's turn, below, if they want it: before Reset dial, as only a restart binds the
  dial again
- `input_click {"object": "resetDialButton"}`, then say that you will move the slider,
  `object_set {"object": "levelSlider", "property": "value", "value": 70}`, and `qml_binding {"object": "levelDial"}` again

**Point out:**
- `qml_eval` runs JavaScript in the item's own QML context. There an item is named by its QML
  id, not its objectName: the dial is `dial`, and `levelDial` only in the other tools.
- The dial's `value` is bound to the slider, so dragging the slider turns the dial.
- `object_at` finds the dial inside the `QQuickWidget`, and its ancestors go on through
  the widget to the window.
- "Reset dial" sets the dial to 0 and leaves the slider where it is. Say so before the user's
  turn, as they may expect it to reset both. It assigns the dial a value, which ends the binding: `qml_binding` no longer
  lists `value` as bound, and the dial stays where it is when the slider moves. A bug of
  this kind is hard to see in the source; Sonde shows it in the running application.

**User's turn:** ask "Do you want to try the slider and the dial yourself?" Then `app_handover
{"to": "show", "message": "Drag the slider, press Reset dial, drag again. Then press Hand
to agent."}` and wait on `handover` events, which bring what they did as tool calls. If they
pressed Reset dial, leave out that click, and if they moved the slider after it, leave out
`object_set` too: they have seen that the dial stays.

**Guide:** [QML state](../../docs/guide/tools.md#qml-state-qml_eval) and
[Is it still bound?](../../docs/guide/tools.md#is-it-still-bound-qml_binding)

### 8. Over time

**Shows:** values over time: a recording, and a live chart in a window of the agent's
own.

**Calls:**
- `ui_template_list {}`
- `ui_open {"template": "strip-chart", "objects": {"items": "items"}, "params": {"series":
  ["items.done", "items.count"]}}`
- End your turn here: tell the user that you will press "Process all" and that the chart
  then climbs. Give the number of items only as the chart or `model_read` says it, not as
  you counted along: items come and go in the earlier chapters. Their terminal or the tour's window may lie over the chart: ask them to move
  it to where they see all of it, and to say when they are watching it. Clicking the
  terminal to answer brings it to the front, so the chart has to be clear of it too. Nothing you write
  reaches them in time if you click in the same turn
- `input_click {"object": "processButton"}`, then `state_record {"objects": {"items":
  "items"}, "series": ["items.done"], "durationMs": 3000}`. The click answers only after
  the second-long freeze of chapter 9, while the worker has begun, so the recording starts
  a few items in: say where it starts, not that it shows the run from 0
- `window_screenshot {"window": W}`, to see the chart yourself: once the recording has
  answered, not alongside it, or it shows the chart before the climb. The run takes about
  ten seconds, so it has ended by the time the user reads you: say what the screenshot
  showed as a moment ("at 14 then, still rising"), and that it ends at the item count
- `ui_close {"window": W}`, with the window `ui_open` gave, in a later turn, once the user
  says that they saw it climb. If they didn't, offer to do it again, as below

If the user doesn't want "Process all", chart `items.count` instead: `ui_open` with
`"series": ["items.count"]`, end your turn to ask the user to watch it, as above, then add
three items of your own, one at a time (chapter 2), and say that the chart stepped up by
one for each, as `model_read` confirms. Remove them afterwards, saying that they are
yours.

If chapter 9 came first, every item is processed already, and the button says "Nothing new to
process": before the click, add some, by typing names with a line break after each into
`nameEdit`. The chart keeps the last ten seconds.

**Point out:**
- Sonde comes with instruments, windows in QML that an agent opens inside the application
  and binds to its objects. The chart draws the items done, as the worker thread does
  them, one every 300 ms.
- `state_record` returns the same as numbers, with any hitch (a change that came late) or
  jump.

**Guide:** [Instruments](../../docs/guide/qml-windows.md#instruments-windows-that-come-with-sonde)
and [Does it change smoothly?](../../docs/guide/tools.md#does-it-change-smoothly-state_record)

### 9. Freezes and threads

**Shows:** what the main thread was doing when the window froze, and objects that live on
another thread.

**Calls:**
- End your turn here: tell the user that the window will freeze for about a second, on
  purpose, which is too short to click in. Ask them to say when they are watching
- `app_stall_arm {}`, add an item (chapter 2), then `input_click {"object":
  "processButton"}`
- `event_wait {"sources": ["stalls"], "sinceSequence": N, "timeoutMs": 5000}`
- If the application's own frames in it are addresses (`sonde-tour+0x433f8`):
  `../../build/sonde symbolize --last` in this folder, a command, not a tool
- `object_inspect {"object": "processor"}`
- The user's turn, below, if they want it. They start this freeze themselves, so they know
  when to click
- If they don't want it: say that the window will freeze for four seconds, then
  `app_freeze {"ms": 4000}`, and `app_status {}` while it lasts

**Point out:**
- "Process all" blocks the main thread for about a second. The `stalls` event says for
  how long, with stack samples of the main thread taken while it was blocked: look for
  `prepareBatch` and `processAll` in them, the application's own functions. The event names
  them itself, unless the executable was stripped: then they are addresses until `sonde
  symbolize` names them, with file and line, from debug information kept apart. It checks
  first that this is the executable that ran. If it can't name them either, say so; the
  duration still shows.
- `processor` lives on the thread `tour-worker`. Sonde reads it on that thread, and says
  so.
- A stall that lasts gives two events: one after about two seconds with `"ongoing": true`,
  while the window is still frozen, and one when it ends. Calls that need the main thread
  wait between them.
- The clicks made during the freeze aren't lost: Qt handles them once it ends, and the last
  row clicked is the one selected.
- `app_freeze` blocks the main thread on purpose, as a hang would. `app_status` answers
  while it lasts, because this application runs Sonde's protocol on a thread of its own:
  blocked, for how long, that it was asked for, and where the main thread is. It is for
  checking what an application, or an agent's own plan, does about a hang.

**User's turn:** ask "Do you want to try a longer freeze yourself?" Then take the last sequence
number, N. `app_handover {"to": "show", "message": "Choose Freeze for 10 seconds in the
Tour menu, then click one row after another until the window answers. Then press Hand to
agent."}`, and tell them the same, and that nothing will seem to happen to their clicks
until the freeze ends: Qt keeps them, and the window answers them then. Then:
- `event_wait {"sources": ["stalls"], "sinceSequence": N, "timeoutMs": 600000}` answers while
  the window is still frozen, with `"ongoing": true`: `freezeOnPurpose` is what the main thread
  is in. `app_status {}` answers then too
- `event_wait {"sources": ["handover"], "sinceSequence": N, "timeoutMs": 600000}`, for what
  they did: with N, as they may have handed it back already
- `object_inspect {"object": "selectedName", "properties": ["text"]}`: the last row they clicked.
  If it isn't one of the rows they say they clicked, say so, and don't claim that it shows
  the clicks were kept. If they haven't said yet, read the rows their recorded steps
  clicked with `model_read`, and compare with those, saying that you did

**Guide:** [Stack samples](../../docs/guide/tools.md#where-the-main-thread-was-stack-samples),
[A stall on purpose](../../docs/guide/tools.md#a-stall-on-purpose-app_freeze) and
[Applications with worker threads](../../docs/guide/tools.md#applications-with-worker-threads)

### 10. Repro scripts

**Shows:** the same calls in a script, which checks the result and exits with a status:
for a bug report, CI, or `git bisect`.

**Calls:** say that you will write a short script in this folder, add Damson with it, and
remove the script afterwards; ask if the user hasn't agreed to changes. Say `add.js`:

```js
input_text({ object: "nameEdit", text: "Damson\n" });
check(model_read({ object: "items", find: "Damson" }).rows.length > 0,
      "the item is added");
```

and run it: `../../build/sonde run add.js`, then `echo $?`.

**Point out:**
- Each tool is a function of the same name. `check` fails the script, with exit status
  4, when what it is given is false. To show it, change the script in this folder to look
  for a name that isn't there, without the `input_text` line, so it adds nothing, and run it again: `sonde run` may not see a script outside
  this folder, as when it runs in a container.
- This script runs against the window as it is now. One for a bug report or CI begins
  with `start()`, which, as `sonde start` does, first stops the instance that is
  running: here, the one this tour uses. Don't add it to this script.
- It reads the source model, `items`, rather than the table, so a filter typed in the
  table doesn't hide the new item.
- `tour.js` in this folder is a longer one: this whole tour, which the tests run.

**Guide:** [Repro scripts](../../docs/guide/repro-scripts.md)

### 11. Now you try: a bug to find

**Shows:** the agent using what the tour showed, on a bug it doesn't know the cause of.

**Calls:** `object_invoke {"object": "plantBugAction", "method": "trigger"}` plants the bug
("Plant the bug" in the Tour menu, a switch: the code has both versions). Then tell the
user it is planted, in a sentence that doesn't give it away: removing an item no longer works as it should when the table is
filtered.

**The user's turn:** ask "Do you want to look for it yourself, or shall I?" If they do,
`app_handover {"to": "show", "message": "Type berry in the filter, select an item and remove
it. Then clear the filter, see which items are left, and press Hand to agent."}`. The filter
matters: with `Ap`, say, the bug doesn't show. Don't say why before the cause is found.
Then find the cause with the tools, as you would in any application, and say which tool
showed what.

**Point out,** once it is found: the planted bug is in `removeItem()` in `main.cpp`. With
a filter typed, the table's row numbers aren't the model's, and the bug skips the
mapping. Then `object_invoke` the same action again to take the bug out, and show that it
is gone: with a filter typed, select a row and remove it, and the item that goes is the one
selected. Remove an item you add for it, such as "Test berry", not one of the user's: say
so, and offer to add back what the bug removed. That shows something only where the row's number in the table isn't its number in
`items`: compare them with `model_read` first, and type another filter if they are the same.
Say that you turned a switch and changed no source; in an application of the user's, this is
where you would.

**Guide:** [What a typical agent session looks like](../../docs/guide/tools.md#what-a-typical-agent-session-looks-like)

## Tools the tour leaves out

Every tool is in a chapter, except these:

- `ui_template_save` and `ui_template_delete`: they write to the user's or the project's
  library of QML windows, which a tour shouldn't change.
