<!-- Written by tools/skill_references.py from docs/guide/tools.md: edit those, then run it. -->

# Checking changes over steps and time

Read this for waiting for the application, what a step changed, whether a value changes smoothly, what a signal is connected to, whether it fired and what fired, and applications with worker threads. Sections of Sonde's guides, as of Sonde 1.34.0.

## Waiting for the application

Rather than sleeping, wait for what you need:

- `state_wait {"object": "saveButton", "property": "enabled"}`: until the
  property is true (true, non-zero, or non-empty).
- `state_wait {"object": "status", "property": "text", "contains": "Saved"}`,
  or `equals` / `notEquals` with any JSON value.
- `state_wait {"exists": "[windowTitle=Export]"}`: until a matching object
  exists, e.g. a dialog opening. `gone` waits until there is none.
- `state_wait {"still": true}`: until input sent from elsewhere has been
  handled. See below.

### After input from elsewhere: `sonde settle`

The input tools reply once the application is still, so nothing needs waiting
for after them. When another tool drives the application (xdotool, a test
script, a person), wait with `sonde settle` where you would sleep:

```bash
xdotool type Kiwi; xdotool key ctrl+a; sonde settle
```

It calls `state_wait {"still": true}`, which waits by the input tools' rule: no
input may reach the application's windows for 100 ms (`--ms`, or `settleMs`),
and each input that does starts that time again, so input still on its way
when the call arrives is waited for too. Then it waits until no view is still
scrolling, for up to 3 seconds. It says what arrived and which object it went
to first, which shows whether the input reached the application at all. On
the tour, with the name typed and selected while it waited:

```text
Still after 881 ms.
Received:
  text "Kiwi", key Ctrl+A: @0x9ab062d00 QLineEdit#nameEdit
```

A key that a shortcut takes reaches no window, since Qt tries shortcuts first;
the reply names the action it went to instead. On the tour, with Ctrl+N
pressed and a word typed while it waited:

```text
Still after 785 ms.
Received:
  key Ctrl+N: @0xc393d82e0 QAction#addAction
  text "Kiwi": @0xc37cb6be0 QLineEdit#filterEdit
```

With nothing sent, it says "No input arrived; still after 100 ms.". If input
keeps arriving until the timeout (`--timeout`, or `timeoutMs`; 5 seconds by
default), it says "Not still", and `sonde settle` exits with 4. Still means
quiet, not right: read the result you expect afterwards, with
`object_inspect` or a screenshot. For a change you can name, `state_wait` on
it is the stronger check ([design 0179](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0179-a-wait-as-easy-as-sleep.md)).

A spec that doesn't parse, or is empty, fails at once, rather than waiting
for an object it can never match
([0092](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0092-tools-that-do-what-they-say.md)).

The object is looked up again every 50 ms, so it may appear later. The
default timeout is 5 seconds (`timeoutMs`, at most 60). A timeout is not an
error: the result says `met: false` and what it saw last. For log lines and
signals, use `event_wait`.

An application that works in the background may refuse a command while it is
busy, often only in its status line. Read its status after each command, or
wait for its "busy" property to clear with `state_wait` before the next one;
commands sent back to back may otherwise do nothing.

## What did that change?

The input tools (`input_click`, `input_drag`, `input_keys`, `input_move`,
`input_scroll`, `input_text`), `object_invoke` and `object_set` end their
replies with what they changed in the window, compared after the settle time
(design [0130](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0130-what-an-input-changed.md)), and what was logged
meanwhile (design [0131](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0131-what-an-input-logged.md)). In the widgets
demo, with "Ada" typed and Shout checked, a click on Greet:

```
Clicked at (210, 189.5) in @0x16d9dd410 QMainWindow "Sonde Widgets Demo" on @0x8fce4dfb0 QPushButton#greetButton text="&Greet"
Delivered to (in order; each object before the last ignored it):
  press, release: @0x8fce4dfb0 QPushButton#greetButton
Changed:
  ~ @0x8fc094120 QStatusBar: currentMessage "Ready" -> "Greeted 1 time(s)"
  ~ @0x8fcf1a9d0 QLabel#greetingLabel: text "Nobody greeted yet." -> "HELLO, ADA!"
  ~ @0x8fc094000 QListWidget#historyList: count 0 -> 1
Sizes and positions changed in 1 object(s): state_diff {"from": "input"}
Logged:
  #8 23:39:44.773 info log[demo.ui]: Greeted "Ada" in "Red" (main.cpp:179)
```

The most telling changes come first: the values people read (text, a
title, a count, the current item, whether something is shown or enabled, and
the class's user property, such as a check box's `checked`), then objects
that are new or gone, then other values. Ten are listed, and "(14 more:
state_diff {"from": "input"})" counts the rest. Objects of one class new or
gone under one parent share a line: `+ @0x… QToolButton and 3 more like it in
@0x… QTabBar (new)`. Sizes, positions and size hints aren't listed: a widget
that grows changes its geometry, size, rect and size hints at once, and so do
the widgets around it, which in a large application were most of the changes.
The reply counts the objects they changed in, "Sizes and positions changed in
3 object(s)", and `geometryChanges` has the number; `changes` counts every
change, those included (design
[0199](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0199-geometry-out-of-an-inputs-changes.md)). An input that
changed only sizes says "Only sizes and positions changed, in 3 object(s)".
`state_diff {"from": "input"}` lists them all. Focus
is left out, since the reply already says where it went, and so is a window
that Sonde made active inside Qt for the call, in the background: it is
inactive again afterwards, as it was before. Windows that open
or close are named, `+ window ... (opened)`, but not compared. An input that
changed nothing says "Nothing changed in the window." That is about the
window only: a click that placed an order may change nothing in it, and
write a log line, which the `Logged:` block shows.

The comparison reads the properties of Qt's own classes, a `QLabel`'s `text`
or a `Slider`'s `value`, and the properties declared in QML. It also reads a
status bar's message, as `currentMessage`, though that isn't a property. It
doesn't read the C++ properties of the application's own classes, or of a library such as
KDE Frameworks: reading a property runs its getter, and an application's
getter may expect to be called only the ways the application calls it
(design [0133](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0133-getters-an-input-reads.md)). A label or a
control that shows such a value still changes; `state_snapshot` and
`state_diff` read every property, when asked.

Nor does it go below a hidden widget or item: a closed menu, a hidden panel or
tool view is compared by its own values, so one the input showed or hid says
`visible false -> true`, but what is in it isn't compared, before or after the
input. QActions are left out too: what an action's state does shows in the
buttons and menu entries that show it. In a large application, those are
most of a window: of the 626 objects in a text editor's window, 164 are
compared (design
[0137](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0137-what-an-input-compares-in-a-large-window.md)).

The reply shows ten changes, and the structured content's `changes` says how
many there are. The window as it was before the input is kept as the
snapshot `input`, replaced by the next input: when there are more than ten,
the reply ends with `(N more: state_diff {"from": "input"})`. A window with
more than 500 objects to compare isn't compared, and the reply says so: use
`state_snapshot` and `state_diff`, with `root`, there. Nor is a window that
takes longer than 100 ms to read before the input, on a slow machine or in a
Debug build: the comparison runs on the application's GUI thread, and the
budget keeps it from freezing the application (design
[0138](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0138-how-long-an-input-may-compare.md)). `object_invoke` and
`object_set` compare the window of the object they act on; for an object in
no window, such as a model, they compare every visible window. On an object
of another thread they say nothing of what changed.

The `Logged:` block lists the events, from every source but `focus`, between
the start of the input and the end of the settle time. A
[window's](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/tools.md#who-closed-that-window) is left out if Qt's own code showed or
closed it: that a menu closed when its entry was clicked is no news. It lists up to five, warnings
and errors first, a log line with the file and line it was written at. When that put a
warning before an event that came earlier, the block says so, `Logged, warnings first:`,
as their numbers are then out of order. It
counts, rather than lists, the events of a category that was already logging
steadily before the input (three times in the two seconds before), as a
poller or a frame counter does: `(and 12 from categories that were logging
before: log[decoder.stats])`. Warnings and errors are listed whatever their
category. A `stalls` event for a block that was over before the input began is
left out: it comes when the block ends, so it can arrive during the input. One
that the input caused is one line, without its
[stack samples](events.md#where-the-main-thread-was-stack-samples). A block that ends
during the input or its settle time gets its event a little later, on the stalls
source's next tick once its samples are named, so the reply waits for it, for
200 ms at most (design
[0189](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0189-a-stall-in-the-reply-of-the-input-that-caused-it.md)). A
reply without a stall doesn't wait. When the event still hasn't come, the block
says it is on its way, in words that don't claim a block, since the samples
decide that:
`Timers on the main thread came about 340 ms late during this call; its
`stalls` event is still being written: event_wait {"sources": ["stalls"],
"sinceSequence": 41}.` The arguments are ready to pass to `event_wait`. The
structured content's `logged` says how many
events there were, and `sinceSequence` where they start: the reply ends with
`(N more: event_read {"sinceSequence": S})` when there are more than five. A
reply with nothing logged has no block. Events logged after the settle time,
by a reply from a server say, are not in it: `event_wait` waits for those. With
`settleMs: 0` the block has no log lines from the main thread either, since
they reach Sonde through a queued call, and the reply doesn't wait for a
stall's event: it says the event is on its way instead.

`state_snapshot` records the readable properties of every object (or of
those under `root`), hidden ones included, the application's own included,
except those that change just because time passes (a running `QTimer`'s
`remainingTime`). After acting,
`state_diff` lists the differences. Use them for what an input's reply
doesn't cover: a change outside the window, or over several actions. In the
widgets demo, after typing a name and pressing Greet (some lines left out):

```
16 change(s) from s1 to now.
{
    "changeList": [
        "+ @0x883414230 QInputDevice (new)",
        "~ @0x882c41620 QLineEdit#nameEdit: text \"\" -> \"Ada\"",
        "~ @0x882fa1f80 QPushButton#greetButton: focus false -> true",
        "~ @0x882fa1fb0 QLabel#greetingLabel: text \"Nobody greeted yet.\" -> \"Hello, Ada!\"",
        "~ @0x882ce7960 QListWidget#historyList: count 0 -> 1",
        ...
    ],
    "changes": 16
}
```

`+` is an object that is new, `-` one that is gone, and `~` a changed value.
Pass `ignore: ["geometry"]` to leave out noisy properties, or `to` to
compare two snapshots. The server keeps the five most recent. A snapshot
stops at 2000 objects (`maxObjects`, at most 10 000); in a large
application, give `root`.

What the objects in an object share with it is counted on its line, not
listed one by one. A popup that opens is one line with its internals
counted, `+ @0x... QListView (new, with 10 more objects in it)`, and a
window that loses activation is one line for all its widgets, `~ @0x...
QWidget#form: isActiveWindow true -> false (the same in 12 objects in
it)`. `changes` still counts every change. To see what was folded, diff
again with `root` on that object. Qt's own `QTimer::singleShot()` timers,
which come and go by themselves, are left out of snapshots.

## Does it change smoothly? `state_record`

Stutter, a jerky animation or a value that jumps are a matter of time: each
moment looks right. `state_record` watches property paths for a while (5 s
by default, at most 60) and reports how they changed:

```json
{"objects": {"plane": "#marker"},
 "join": [["plane.coordinate.latitude", "plane.coordinate.longitude"]],
 "durationMs": 5000}
```

- A path is an object you name in `objects`, then a property, and further
  properties of what that holds (a gadget such as a coordinate, an object,
  a map), as the instruments' `series` take them.
- It records each change anywhere along the path (each step's change
  signal, as connected when it starts), else, where a step has none, it
  reads every 10 ms; `intervalMs` reads at an interval of your own instead.
- For each series it gives the number of changes, the median interval and
  step, and flags **hitches** (an interval over three times the median: the
  thing stood still) and **jumps** (a step over four times the median step:
  it moved too far at once). Its message says what it found first.
- `join` measures several paths as one distance: in metres for a latitude
  and longitude, a straight line otherwise. A diagonal jump can hide in two
  ordinary steps of x and y; joined, it can't. A joined series is named by
  what its paths share, once, then their ends
  (`plane.coordinate.latitude+longitude`), and its `paths` give them in
  full.
- The last 200 samples come with it, to look at the moment of a hitch or
  jump.

A stall (the main thread blocked) shows in `app_status` and the stack
samples; a hitch here can happen while the main thread runs fine, such as
when the application pauses its own clock.

## What is a signal connected to?

`object_inspect` with `"connections": true` lists, under each signal, what it
is connected to: the receiving object, the method or function it calls, and
the connection's type. With `filter`, only the signals you name, so it
answers "what does this button do?" without pressing it:

```text
signals:
  void clicked(bool checked)
    -> @0x16eed94a0 QMainWindow#mainWindow  MainWindow::MainWindow()::'lambda'()  auto
  void clicked()
```

- **The order** is the order Qt calls them in.
- **A method** is given by its signature; **a lambda, a function or a
  member-function pointer** by its function's name, as a trace names slots
  ([which slots ran](#which-slots-ran-slots)): where the binary has no symbols, by
  its module and offset.
- **A receiver of another thread** is "an object of another thread", with its
  id, and its name if Sonde keeps a copy of it
  ([worker threads](#applications-with-worker-threads)). Sonde reads nothing
  else of it: that thread may disconnect it, or destroy it, at any moment.
- **QML's handlers and bindings** aren't in Qt's lists: a signal says how many
  there are, "(2 from QML)". `qml_binding` says which bindings depend on what.
- **Sonde's own** connections, a watch's or a trace's, are counted, "(and 1 of
  Sonde's own)", not listed.
- **A clone,** `clicked()` beside `clicked(bool)`, has no connections of its
  own: Qt keeps them under the signal with every argument.

It reads Qt's private lists, through a copy of their layout that Sonde
checks against the running Qt before it relies on it. If the check fails, the
reply says that connections aren't listed, and why, and gives the rest (design
[0125](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0125-what-a-signal-is-connected-to.md)).

In structured content each signal is `{"signature", "connections": [...]}`,
with `fromQml` and `sondes` counts where there are any; each connection is
`{"receiver", "description", "slot", "type"}`, or `{"receiver",
"description", "otherThread": true}`.

## Did the signal fire?

`signal_watch` turns every emission of a signal into an event from the
`signals` source, with the arguments converted to JSON. Use it to check that
an action did what it should at the Qt level, not just on screen:

```bash
sonde signal_watch '{"object": "placeOrder", "signal": "clicked"}'
# Watch 1: @0x... QPushButton#placeOrder clicked(bool). ... sinceSequence=2 ...
sonde input_click '{"object": "placeOrder"}'
sonde event_wait '{"sources": ["signals"], "sinceSequence": 2, "timeoutMs": 1000}'
# "events": [{"category": "clicked", "data": {"arguments": [false], ...},
#             "message": "@0x... QPushButton#placeOrder clicked(false)", "sequence": 3, ...}]
```

- Give `signal` as a name to watch every overload, or as a signature such as
  `valueChanged(int)` to watch one. By name, the copies moc adds for default
  arguments are skipped: `clicked` watches `clicked(bool)` but not the
  `clicked()` that fires with it. `object_inspect` lists an object's
  signals.
- A watch lasts until `signal_unwatch` (with its `watch` id, or `all: true`),
  or until the object is destroyed, which is reported as an event too.
  Watches are not tied to a session. At most 64 are active at once.
- Only objects in the main thread can be watched. Their signals may still be
  emitted from a worker thread; such emissions are recorded too, and the event
  is made on the main thread.
- A signal that fires very often (a timer, a mouse-move handler) fills the
  event buffer quickly and pushes older events out. Unwatch it when you are
  done.

## What fired? `signal_trace_start`

When you don't know which signal to watch, trace them all: `signal_trace_start`
records every signal that an object and everything below it emit, for a few
seconds. Then `signal_trace_stop` summarizes what fired, in order:

```bash
sonde signal_trace_start '{"object": "orderWindow"}'
# Trace 1: 146 signal(s) of 25 object(s). Act now; ... It ends by itself after 5000 ms.
sonde input_click '{"object": "placeOrder"}'
sonde signal_trace_stop '{"trace": 1}'
# Trace 1 ended (stopped), after 170 ms: 3 emission(s) of 3 signal(s) from 1 object(s); ...
# "signals": [
#     {"count": 1, "description": "@0x... QPushButton#placeOrder", "first": 1, "last": 1, "signal": "pressed()", ...},
#     {"count": 1, "description": "@0x... QPushButton#placeOrder", "first": 2, "last": 2, "signal": "released()", ...},
#     {"count": 1, "description": "@0x... QPushButton#placeOrder", "first": 3, "last": 3, "signal": "clicked(bool)", ...}
# ]
```

- Each emission is also an event from the `signals` source (category
  `trace`), with its arguments, for the details; the first 500 of each trace
  are recorded, at most 100 of any one signal, and the rest only counted. A
  signal that reached its 100 is named in the summary; `exclude` leaves it
  out of the next trace.
- Objects created during the trace (dialogs, delegates) are followed.
- `object: "all"` traces every top-level object. That can be thousands of
  objects; prefer a window or a view, and narrow it with `depth`, or with
  `signals` and `exclude` (regular expressions on the signal name).
- A trace ends by itself after `durationMs` (5 s by default, 60 s at most),
  when its root is destroyed, or on `signal_trace_stop`. At most 4 run at
  once, each up to 2000 objects and 20 000 connections; the reply says what
  was left out.
- The summary names each object as it was when the trace started.
- **The order is the order in which signals began** (design
  [0086](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0086-traces-in-the-order-signals-began.md)). A signal
  emitted inside a slot is listed after the signal that called the slot, and
  indented under it; its event has `"in"`, the number of that emission. On
  the tour's Add button, with an empty name:

  ```text
  In the order they began:
    #1 @0x... QPushButton#addButton pressed()
    #2 @0x... QPushButton#addButton released()
    #3 @0x... QPushButton#addButton clicked(false)
      #4 @0x... QStatusBar messageChanged("Type a name first")
  ```

  The summary lists the first 40 emissions this way. `in` is on the same
  thread only. Sonde uses Qt's signal-spy callbacks for this, while a trace
  runs.
- **What QML does for a signal is inside it too** (design
  [0095](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0095-qml-inside-its-signal.md)): what an `onClicked:`
  handler emits, and the bindings that follow, are indented under `clicked`,
  before the slots connected in C++. A binding's `Changed` is under the change
  it follows. Clicking the QML demo's Greet button, traced from `mainWindow`
  with `"exclude": "^(after|before)|^frameSwapped$"` to leave out the
  window's frames:

  ```text
  In the order they began:
    ...
    #9 @0x89b152ca0 Button_QMLTYPE_2#greetButton clicked()
      #10 @0x89aca0900 Label_QMLTYPE_44#greetingLabel lineLaidOut("@0x89a5b32a0")
      ...
      #15 @0x89aca0900 Label_QMLTYPE_44#greetingLabel textChanged("Hello, world!")
      #16 @0x89aca0500 Main_QMLTYPE_0#mainWindow countChanged()
    #17 @0x89aca0600 QQuickColumnLayout implicitWidthChanged()
    #18 @0x89aca0900 Label_QMLTYPE_44#greetingLabel widthChanged()
  ```

  The layout's change comes after: Qt Quick lays out later, not in the handler.
- **When another tool holds Qt's signal-spy callbacks** (Qt Test's `-vs`,
  GammaRay), or the Qt doesn't export them, the trace hears each signal
  through a connection instead, after the slots the application connected
  first. Then an effect can come before its cause, and nothing is nested.
  `signal_trace_start`'s reply and the summary say which order the trace
  used, and the summary's `order` is `"began"` or `"heard"`.

### Which slots ran? `slots`

Give `"slots": true` to `signal_trace_start` or `signal_watch`, and Sonde
also records each *delivery* of the signal: the receiver, the slot where Qt
says which, the connection type, the thread it ran on, when it began and how
long it took (design [0103](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0103-slots-in-signal-traces.md)). Each
delivery names the emission that caused it, and what a slot emits is listed
under it, so the summary reads as a tree that crosses threads. On the stream
player, whose scaler hands each frame to the video buffer on the buffer's
own thread:

```bash
sonde signal_trace_start '{"object": "s1.video.3.scale", "slots": true}'
# Trace 1: 3 signal(s) of 1 object(s). ...
# Slots: recorded, each under the emission that caused it. Direct connections to
# member-function pointers and lambdas aren't seen; what they emit is.
sonde signal_trace_stop '{"trace": 1}'
```

```text
By cause, each under what caused it:
  #1 @0xb87101d80 Player::Stage#s1.video.3.scale output("<Player::Media: no text form>")  Thread (pooled)    1.928
    #2 -> @0xb86c3cf80 Player::VideoBuffer#s1.video.4.buffer (Player::Stage::input(Player::Media const&)) queued from #1  s1-video-buffer    3.401  0.00 ms
  #3 @0xb87101d80 Player::Stage#s1.video.3.scale output("<Player::Media: no text form>")  Thread (pooled)   45.051
    #4 -> @0xb86c3cf80 Player::VideoBuffer#s1.video.4.buffer (Player::Stage::input(Player::Media const&)) queued from #3  s1-video-buffer   45.082  0.00 ms
  ...
```

A line with `->` is a delivery: its receiver, its slot, the connection
(`direct`, `queued`, `blocking` or `qml`), and for a queued one the emission
it came from. Then the thread, the time in ms since the trace started, and
the time spent in the slot. The summary's `slots` lists each receiver and
slot with its count, and each signal's row says how many connections it had
(`connected`) and how many deliveries no hook saw (`unseen`).

- **What is seen.** Every queued delivery, of every kind, on the thread
  that runs it, and direct calls of slots and signals connected by name
  (`SIGNAL`/`SLOT`, `QMetaMethod`, Designer's `connectSlotsByName()`). A
  direct connection to a member-function pointer or a lambda calls nothing
  Sonde can hook: it is counted in `unseen`, and what it emits is still
  nested in its signal. A watch says the same when it ends: "10 not seen
  over 10 emission(s)". A `MetaCall` event of another class than Qt's queued
  calls, such as QtDBus's, isn't a delivery: Sonde lets it through unread.
- **What wasn't seen is named.** When a trace or watch ends with deliveries
  not seen, Sonde reads the signal's connections, as
  [`object_inspect` does](#what-is-a-signal-connected-to), and names those
  that no seen delivery matches: they are what ran unseen. On the widgets
  demo, a watch on the Greet button's `clicked` ends with

  ```text
  Ended watch 1 (@0xaad248f30 QPushButton#greetButton clicked(bool); slots: 0 deliveries recorded, 0 only counted, 1 not seen over 1 emission(s))
  Not seen, of the connections there at the end:
    @0xaad248f30 clicked(bool), 1 not seen:
      -> @0x16cf954a0 QMainWindow#mainWindow  MainWindow::MainWindow()::'lambda'()  auto
  ```

  These are the connections there at the end, not at each emission, and they
  are not calls: a list of 3 for 10 unseen deliveries says what could have
  run, not what did each time. A trace's summary puts the same note after its
  order lines, and each signal's row has `unseenConnections`. At most 5 are
  named a signal, then "and N more". The connections are read on the
  sender's thread; if it doesn't answer within the server's response limit,
  the note says so instead of naming them, and the stop or unwatch answers
  then. A signal followed across threads isn't named.
- **Naming.** A slot with a name in the meta-object is named
  (`onPoked()`). Otherwise the delivery has `function`: on macOS its
  demangled name, shortened ("lambda in MainWindow::setUp()"), and for a
  member-function pointer the member function's
  ("Player::Stage::input(Player::Media const&)"; a virtual one is "a virtual
  member function of Player::Stage", [0113](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0113-naming-a-member-function-slot.md));
  on Linux, where a function's name is often not exported, a module and an
  offset, as stack samples give.
- **Across threads.** What a queued slot emits is followed, even when its
  object isn't traced, up to 3 queued hops from a traced signal, and up to
  200 such records a trace; the rest are counted. A followed signal's row
  has no `connected` or `unseen`: Sonde counts a signal's connections only
  where it is connected to it itself, which is what makes counting safe
  while other threads connect and emit ([0107](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0107-counting-connections-safely.md)).
  What a nested event loop
  in a slot runs (a dialog's `exec()`) isn't counted as caused by that slot.
- **Which emission.** A queued delivery is tied to its emission by order,
  per connection. When that can be wrong, the delivery's event says so in
  `uncertain`: "emitted from 2 threads", or "connections changed" after a
  connection to the signal was made or removed during the trace. A delivery
  that waited from before the trace has a `note` and no `from`; one
  emitted just before the trace started is tied to its first emission, a
  blind spot.
- **Events.** A trace's deliveries are `trace` events with `delivery`,
  `from`, `connection`, `thread`, `at` and `ms`; a watch's are `delivery`
  events, and its emissions get `emission` numbers. A delivery's event comes
  when the slot returns, so they aren't in number order. At most 100 are
  recorded per slot, 500 a trace, as for emissions; a watch records 500 and
  then counts.
- **The cost.** While a trace or watch with `slots` runs, every emission,
  every slot called by name and every event in the application passes
  through Sonde's callbacks, so keep such traces short. Without one, Sonde's
  event callback stays registered and costs at most 3 ns an event (0103,
  section 10).
- **When it can't.** Slots need Qt's signal-spy callbacks, as the order
  does, and queued ones a check of a private Qt layout made when the server
  starts. When either is missing, the reply says `Slots: not recorded` or
  that queued deliveries aren't, and why; the trace runs without them.

## Applications with worker threads

Sonde reads and drives the application from its main thread. Objects that
live on other threads are seen when the application names them (design
[0059](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0059-objects-on-worker-threads.md)):

- **Finding them:** Sonde finds only objects that hang off the main thread's
  tree. An application hands it its worker objects with a roots provider
  ([extending.md](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/extending.md#objects-on-worker-threads)). `object_tree`
  then shows each with its thread, and doesn't list what is below it:

  ```text
  @0x6000038a1200 Player::AudioQueue#s1.audio.3.queue  (thread s1-audio-queue; its children aren't listed)
  ```

  A spec finds such an object by its class and `objectName`; a
  `[property=value]` part doesn't match it, since that would read it from the
  main thread. Sonde reads the name on the object's own thread, the first time
  it sees the object, and follows it when it changes there (design
  [0119](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0119-names-of-other-threads-objects.md)): the first call
  after such an object appears waits for that, usually a few milliseconds. A
  thread that runs no event loop and pumps no port never answers: its objects
  show their class with "name unknown", and a spec by name says why it
  doesn't find them. Name them by class or id instead.
- **Reading and changing them:** `object_inspect`, `object_set` and
  `object_invoke` do their work on the object's own thread, through its event
  loop, and say which thread that is. If the thread runs no event loop (a
  `QThread` whose `run()` doesn't call `exec()`), or is busy for more than
  5 s, the call fails and says so. `object_set` can rename such an object:
  the name is written on its thread, and the next call finds it by the new
  name.
- **What changed:** `state_snapshot` and `state_diff` list such an object
  without its properties. `state_wait` and `state_record` refuse it: they
  read from the main thread. Watch one of its signals instead.
- **QML:** `qml_eval` refuses such an object, and `ui_open` won't give one to
  a window: their scripts run on the main thread.
- **Signals:** `signal_watch` records an emission of an object of another
  thread on the thread that emits it, even while the main thread is blocked.
  It connects there too, through the thread's event loop, so that a new
  watch and an emission can't cross; on a thread without one it fails, as
  the object tools do.
  `signal_trace_start` leaves such objects out, and says how many.
- **Log messages** from any thread arrive as events (`event_read`,
  `event_wait`).
- **Threads without an event loop:** a thread that pumps a
  `Sonde::ThreadPort` is reached through it, and one that publishes a
  `Sonde::Snapshot` shows its values with their age
  ([extending.md](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/extending.md#threads-without-an-event-loop)). Without
  either, it shows only through its stack in a long stall.
- **Freezes:** `stalls` events are about the main thread. A stall that
  lasts 2 s is reported while it lasts, with every other thread's stack, so
  a worker the main thread waits on, or that waits on it, shows
  ([A stall that lasts](events.md#a-stall-that-lasts-and-every-thread)). A worker
  stuck on its own shows only through what it stops doing.

For a thread with no event loop, or a plain `std::thread`, give a
main-thread object properties that read its state safely, such as counters
kept in atomics, and log what it does. The
[stream-player example](https://github.com/asgeir/sonde/blob/v1.34.0/examples/stream-player/README.md), a media
pipeline on several kinds of worker thread, does all of this. Design
[0057](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0057-a-pipeline-with-worker-threads.md) used it in
[a field test](https://github.com/asgeir/sonde/blob/v1.34.0/docs/field-tests/stream-player.md) of what agents need from
Sonde in such applications.
