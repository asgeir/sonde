# The built-in tools

Every tool Sonde comes with: which one answers which question, how to name
objects and points, and what each reply means. Each tool's description and
schema also reach the agent when it connects; this page is the same material
for people, with examples. The `ui_*` tools have a page of their own,
[QML windows and instruments](qml-windows.md).

- [Groups, and what they cost](#groups-and-what-they-cost)
- [Profiles: an endpoint that only watches](#profiles-an-endpoint-that-only-watches)
- [Source first, or the running application?](#source-first-or-the-running-application)
- [Which tool answers my question?](#which-tool-answers-my-question)
- [Object specs](#object-specs), [Coordinates and screenshots](#coordinates-and-screenshots)
- [What a typical agent session looks like](#what-a-typical-agent-session-looks-like)
- Questions, one section each: [tables](#tables-lists-and-trees),
  [waiting](#waiting-for-the-application), [what changed](#what-did-that-change),
  [changing smoothly](#does-it-change-smoothly-state_record),
  [sizes](#why-is-it-that-size), [what sticks out](#what-sticks-out),
  [QML state](#qml-state-qml_eval), [bindings](#is-it-still-bound-qml_binding),
  [taking turns with the user](#taking-turns-with-the-user),
  [Graphics View](#graphics-view-and-things-that-arent-qobjects),
  [native dialogs](#native-dialogs), [where input went](#where-did-the-input-go),
  [where focus is](#where-is-focus),
  [signals](#did-the-signal-fire), [what fired](#what-fired-signal_trace_start),
  [menus and shortcuts](#menus-toolbars-and-shortcuts)
- [The application log and other events](#the-application-log-and-other-events),
  and [where the main thread was](#where-the-main-thread-was-stack-samples)

## Groups, and what they cost

Tool names are `<group>_<verb>`. The client sends every tool's description and
schema to the model in each session, so each group costs tokens whether the
agent uses it or not. Instead of `installStandardTools()`, an application can
call only the install functions it wants. About 6,000 tokens in all
(measured for 1.16, as the list's compact JSON at about 4 bytes a token), and about 700
more for the server's instructions:

| Group | Tools | Install function | About (tokens) |
|-------|------:|------------------|------:|
| `input` | 6 | `installInputTools()` | 1,050 |
| `ui` | 5 | `installQmlTools()` (Sonde::Quick) | 700 |
| `object` | 5 | `installIntrospectionTools()`, `installWindowTools()` (`object_at`) | 650 |
| `state` | 4 | `installStateTools()` | 700 |
| `event` | 2 | added by the server with its first event source | 450 |
| `signal` | 4 | `installSignalTools()` | 450 |
| `model` | 2 | `installModelTools()` | 400 |
| `window` | 3 | `installWindowTools()` | 350 |
| `app` | 5 | `installWindowTools()`, `installStateTools()` | 500 |
| `layout` | 2 | `installWindowTools()` | 300 |
| `qml` | 2 | `installQmlEvalTool()`, `installQmlBindingTool()` (Sonde::Quick) | 250 |
| `action` | 1 | `installActionTools()` | 150 |
| `mark` | 1 | `installStateTools()`; listed only once the application has taken a [timing mark](without-qt.md#timing-marks) | 100 |

`installStandardTools()` calls all of these except the Sonde::Quick ones.
For those, call `installQmlTools(server)` from `<sonde/qmltools.h>`; it works
in Qt Widgets applications too. `installIntrospectionTools()` includes the
signal and state tools.

Ideas several tools share, such as object specs, how input targets an
object, and the one log of events that `event_read`, `event_wait` and the signal
tools share, are explained once, in the server's MCP instructions (about 700
tokens), not in every tool. A unit test (`tests/gui/test_catalogue.cpp`) keeps
the whole list within a budget. The list starts with the application's own
tools, then Sonde's in the order of a typical session, below (design
[0041](../design/0041-the-order-of-the-tool-list.md)); Claude Code shows the
model a server's tools sorted by name instead. The descriptions are
short on purpose: a
[test with agents](../field-tests/tool-list.md) found that the first sentence
of each did as well as the full text. Tools were renamed in 0.5 (the
[changelog](../../CHANGELOG.md#upgrading-from-04) has the old names). See
[design 0027](../design/0027-tool-names-and-token-cost.md).

## Profiles: an endpoint that only watches

The groups above are chosen once, for every client. A *profile* limits what one
endpoint's clients may do, so an application can give a developer's agent every
tool and a dashboard or a second agent a view that never acts (design
[0081](../design/0081-tool-profiles.md)). There are three, each with the tools of
the one before:

| Profile | Its tools | What it is for |
|---------|-----------|----------------|
| `monitor` | `app_info`, `app_status`, `event_read`, `event_wait`, `mark_read`, `object_inspect` | Cheap reads of what the application publishes: events, marks, its status, an object's properties |
| `observe` | and `window_list`, `window_screenshot`, `object_tree`, `object_at`, `model_read`, `action_list`, `state_wait`, `state_snapshot`, `state_diff`, `state_record`, `layout_explain`, `layout_overflow`, `qml_binding`, the `signal_*` tools, `app_stall_arm`, `ui_template_list` | Reads that change nothing, though they may cost the application work: a screenshot renders a frame, `signal_watch` hooks every emission |
| `full` | every tool; the default | Acting on the application |

**Setting it.** A listener has a profile, and its sessions get it. There is one
listener per transport and profile, so an application can open several:

```cpp
server.listenLocal(QStringLiteral("myapp-mcp"));  // full, as before
server.listenHttp(QHostAddress::LocalHost, 8766, Sonde::ToolProfile::Monitor);
server.setHttpAuthToken(QStringLiteral("dashboard-token"), Sonde::ToolProfile::Monitor);
```

An HTTP listener with a token of its own takes only that token, so a monitoring
client never holds the full one; without one, it takes the full listener's.
`listenFromEnvironment()` reads `SONDE_PROFILE` (`full`, `observe` or `monitor`)
for the listeners it starts, and opens none if the name is wrong. With `sonde
start`, put it in the configuration's `"env"`: `sonde status` then says
`profile monitor`, and `.sonde/state/endpoint.json` has `"profile"`.

An [approval handler](reference.md#security) can lower a client's profile, never
raise it: `request.approve(Sonde::ToolProfile::Observe)` lets the client in to
watch. `SessionRequest::profile()` is the listener's, and `SessionInfo::profile`
what each session got. A session keeps its profile while it lasts.

**What the agent sees.** `tools/list` has only its profile's tools. Below `full`,
the server's instructions start with "This endpoint is for monitoring: it reads
the application and never changes it.", and keep only the paragraphs about
groups it has. `app_info` reports `"profile"`. A call to a tool the profile
doesn't list fails as a tool error that says why, such as
`input_click isn't available: this endpoint is for monitoring.`, and `sonde
call` prints the same. Every event source can be read in every profile.

**Your own tools.** Set `ToolDefinition::profile`. Without it, a tool whose
`readOnlyHint` annotation is true is `observe`, and any other is `full`: only you
can say a tool is cheap enough for `monitor`. A handler learns the calling
session's profile from `ToolCall::profile()`.

**Narrowing a client.** `sonde bridge --profile monitor` (and `sonde-bridge
--profile`, `sonde view --profile`) lists only that profile's tools and refuses
the rest without asking the application. It is for the agent's sake, a shorter
list or a session that should only watch; the limit is the application's. It
asks the application for each tool's profile with `_meta: {"sonde/profiles":
true}` on its `tools/list`, which other clients don't pay for; until that list
has come, it refuses every call and says to ask for the list first. In `sonde view`,
below `full`, a window can't write the application's objects: the inspector's
`describe()` reports every property as not writable, and an assignment fails
with the same message.

## Source first, or the running application?

Sonde answers "what is the application doing?", not "what does the code
say?". For many bugs, reading the code is faster; for others, the running
application tells you in a minute what reading would take an hour to work
out. A rule of thumb: use Sonde when you can't tell from the code what the
screen is doing.

**Reach for the running application for:**
- **State that comes from a sequence of actions,** or from outside: "after A
  and then B, C is wrong", data from a server, a mode several steps deep.
  The code says what *could* happen; the application shows what did.
  `state_snapshot` and `state_diff` show what one action changed, and
  `event_read` the log it wrote.
- **Layout and looks:** clipped, overlapping or wrongly sized widgets, a
  style that doesn't apply. `layout_explain`, `layout_overflow` and a
  screenshot answer these directly.
- **Which code path is live,** in heavy signal and slot wiring:
  `signal_trace_start` shows what actually fires.
- **Values you can't see in the code:** what a model holds, whether a
  widget is enabled, which object has focus.
- **Freezes and hangs:** the `stalls` events say how long the main thread
  was blocked, and their [stack samples](#where-the-main-thread-was-stack-samples)
  where; `app_status` says it during the freeze (in [WorkerThread mode](reference.md#if-the-main-thread-blocks-workerthread-mode)). Before
  an action you expect to freeze, `app_stall_arm` samples it closely. A
  call that freezes the main thread for good, such as `object_invoke` of a
  method that deadlocks, is answered after 30 s with where the thread is.
- **Checking a fix:** repeat the steps that showed the bug, and look.
- **Anything you would otherwise describe with screenshots.**

**Start with the source for:**
- **Logic with a clear place in the code and its own tests,** such as a
  parser or a calculation: the tests are a faster loop than a GUI.
- **A small bug in a widget or model the report names:** reading it is
  cheaper than reproducing it.
- **Crashes and memory errors:** use the debugger and the sanitizers. Sonde
  can't pause the application or read local variables.

**Costs to keep in mind:**
- **Reproducing a bug that is already fixed** means building the old
  commit. A second checkout (a git worktree) gets its own endpoint, so the
  old build and the current one can run side by side.
- **Getting to the right state** may take many steps each time. Write them
  down once as a [repro script](repro-scripts.md) (`sonde run`), and run it
  again after each change.
- **The offscreen platform** renders as the real one does for most bugs,
  but not for those that depend on the display (scaling, the compositor).
  Sonde works the same on the real display. One difference shows in hover
  code: offscreen, the cursor that `QCursor::pos()` reads doesn't follow
  the pointer tools, so `QGraphicsItem::isUnderMouse()`, and any code of the
  application that asks where the cursor is, sees it elsewhere. The events
  the tools send carry the right position; Sonde leaves the cursor alone,
  because moving it offscreen makes Qt send the window a leave and an enter,
  which ends hover for everything under the pointer (design
  [0070](../design/0070-hover-that-was-delivered.md)).

**On someone else's running copy,** such as the one a developer started
from their IDE: look before you act, with read-only tools (`app_info`,
`object_tree`, `window_screenshot`, `object_inspect`), and change nothing
until they say so. When a screenshot and a property disagree, trust the
property, and take the screenshot again.

## Which tool answers my question?

| Question | Tool |
|----------|------|
| What is on screen? | `window_list`, `window_screenshot` |
| What objects are there, and what are they called? | `object_tree` (closed menus and dialogs are listed at the end) |
| What is this object's state? | `object_inspect` |
| What does this button do, without pressing it? | `object_inspect` with `connections` ([what a signal is connected to](#what-is-a-signal-connected-to)) |
| What commands does the application have? | `action_list` |
| What is in this table, list, tree or combo box? | `model_read` |
| Where is that row on screen? | `model_locate`, then `input_click` |
| What is at this point? | `object_at` |
| Why is it that size, cut off, or covered? | `layout_explain` |
| What sticks out of this panel, and why? | `layout_overflow` (open popups that run off the window or screen too) |
| How does it look at another window size? | `window_resize`, then `layout_overflow`, `window_screenshot` or `layout_explain` |
| Did anything move or resize when I did that? | `state_snapshot` before, `state_diff` after: look for changed `x`, `y`, `width`, `height` |
| Which action does this shortcut trigger, or why none? | `input_keys` with `"dryRun": true` |
| Where did my click or key press go? | The reply of `input_click`, `input_keys`, ... (its "Delivered to" lines) |
| Does an event filter take this object's events? | `object_inspect` (its `event filters` line); the application's in `app_info` |
| Where is keyboard focus, and did it ever leave? | `app_info` (`focus`), `event_read {"sources": ["focus"]}` |
| Did the signal fire, and with what? | `signal_watch` before acting, then `event_wait` |
| Which code moved the focus, or emitted the signal? | The event's `by`; `event_read` with `"stacks": true` for the whole call stack ([which code did it](#which-code-did-it)) |
| What closed that window, menu or dialog? | `event_read {"sources": ["windows"]}`, afterwards ([who closed that window](#who-closed-that-window)) |
| What hides or deletes this widget? | `signal_watch` with `"signal": "visibility"` on it, or on what it is in |
| What fired when I did that? | `signal_trace_start` before acting, `signal_trace_stop` after |
| Is the application frozen, or did it freeze, and for how long? | `app_status` (in WorkerThread mode it answers during the freeze), `event_read {"sources": ["stalls"]}` afterwards |
| Has the application finished doing it? | `state_wait` (state), `event_wait` (log lines, signals) |
| What did that action change? | The reply of the input tool, `object_invoke` or `object_set`; `state_snapshot` before and `state_diff` after for anything else |
| Does it move smoothly, or does it stutter? | `state_record` on its position: hitches and jumps are flagged |
| Is it the same for every row, label or window? | A repro script (`sonde run`) that loops, not one command each |
| What is the state in QML? | `qml_eval` |
| Is this property still bound, or did an assignment break its binding? | `qml_binding`; `event_read` with `contains: "qt.qml.binding.removal"` for where it broke |
| I need the user to do something in the application, or to look | `app_handover {"to": "user", "message": ...}`, then `event_wait` on `handover` |
| Where was the main thread stuck? | The stack samples in the `stalls` event; `app_stall_arm` before an action you expect to freeze |
| What happens when the window hangs, or one thread falls behind? | `app_freeze`, then act while it lasts |
| How can I watch something live? | An [instrument](qml-windows.md#instruments-windows-that-come-with-sonde) (`strip-chart`, `timeline`, `inspector`, `model-table`), or `ui_open` with a window of your own |
| Is there a debugging window for this already? | `ui_template_list`, then `ui_open {"template": ...}` |

Every tool, in one line each:

| Tool | Purpose |
|------|---------|
| `app_info` | Application name and version, process id, Qt version, and the application object's event filters (`eventFilters`, with a count of Sonde's own in `sondeEventFilters`); with Sonde::Gui, also platform, screens, focused window and object, where focus really is (`focus`), and the modal window waiting for an answer, if one is (`modalWindow`: its id, title and modality); the session's `profile`, and whether keys from the background act inside Qt (`activateInsideQt`); which build it is (executable, working directory, instance key, endpoints); `sondeVersion`, and `toolCatalogue`, which says which tool names to expect (2 since the 0.5 renames) |
| `window_list` | Top-level windows with id, class, title, geometry, visibility and focus |
| `window_resize` | Resize a window, wait until its layouts have settled, and say why if it got another size (minimum size, maximized, screen) |
| `window_screenshot` | An image of a window, or of one widget or Qt Quick item: PNG, or JPEG (`format`, `quality`) for photographs and gradients |
| `object_at` | What object is at a window coordinate |
| `object_tree` | The tree of objects (widgets, items, windows), one per line. Hidden subtrees (closed menus, dialogs) are named at the end, and each object's actions are counted on one line |
| `action_list` | The application's commands: every `QAction` (and Qt Quick Controls `Action`), with menu path, shortcut and state, including those in closed menus |
| `object_inspect` | An object's properties and their values, plus its signals, slots and invokable methods, or only those whose names contain `filter`. `BINDABLE` properties set by a binding are marked `(bound)`. Its event filters, in the order they run ([more](#where-did-the-input-go)). With `property`, one value, or a path into it, a part at a time from `from` ([long values](#reading-a-long-value-a-part-at-a-time)). With `connections`, what each signal is connected to ([more](#what-is-a-signal-connected-to)) |
| `layout_explain` | Why a widget or item has the size and place it has: size hints, policies, layouts, anchors, clipping, what is stacked above it |
| `layout_overflow` | Which widgets or items below an object stick out of it: side, amount, cause, clipping; and open popups that leave their window or screen |
| `object_set` | Change a property |
| `object_invoke` | Call a slot, signal or `Q_INVOKABLE` method. A `QModelIndex` argument is given as a cell, `{"row": 2}` |
| `model_read` | The data in an item model (tables, lists, trees, combo boxes), through its view, all columns or those you name |
| `model_locate` | Where a cell or header section is on screen, scrolling it into view, for the mouse tools |
| `app_status` | Whether the main thread is responding; in WorkerThread mode, also how long it has been blocked, which calls wait for it, and where it is now; the last few stalls; whether stack samples are on; how busy the global thread pool is (`threadPool`: the threads at work, where `QtConcurrent::run` sends work, and the most there may be) |
| `app_stall_arm` | Before an action you expect to freeze the main thread: sample its stack often, and from short stalls, for the next few seconds |
| `app_freeze` | Block the main thread, or an object's thread, for a given time, as a hang would; it answers first ([A stall on purpose](#a-stall-on-purpose-app_freeze)) |
| `app_handover` | Take turns with the user: a panel in the window shows who has control and your message, and the user hands control back with its button ([Taking turns with the user](#taking-turns-with-the-user)) |
| `state_wait` | Wait until a property has a value, or an object appears or goes |
| `state_snapshot` | Record every object's properties |
| `state_diff` | What changed since a snapshot: new and destroyed objects, changed values |
| `state_record` | How properties changed over a while, with hitches and jumps flagged: stutter, animations |
| `qml_eval` | Evaluate a JavaScript expression in a QML object's context (Sonde::Quick) |
| `qml_binding` | Which properties of an object are bound now, and where it is declared (Sonde::Quick) |
| `signal_watch` | Record every emission of an object's signal, with its arguments, as an event; or, with `visibility`, each widget in it that is shown, hidden or deleted |
| `signal_unwatch` | Stop a watch, or all of them |
| `signal_trace_start` | Record every signal an object and the objects below it emit, for a few seconds, without naming them |
| `signal_trace_stop` | End a trace, and get a summary of what fired, by object and signal, in order |
| `input_click` | Click, double-click or triple-click, with any button and modifiers. Reports which objects received the press |
| `input_move` | Move the pointer (hover) |
| `input_drag` | Press, move and release, e.g. for sliders and splitters |
| `input_scroll` | Turn the mouse wheel |
| `input_keys` | Press keys or shortcuts, e.g. `Return`, `Ctrl+S`, `Ctrl+K, Ctrl+C`; hold keys down with `hold` |
| `input_text` | Type a string |
| `input_gamepad` | Press a gamepad's buttons and move its sticks and triggers; only on a [surface](without-qt.md#a-gamepad) that takes gamepads, listed once one does |
| `ui_open` | Open a window of the agent's own, written in QML and bound to live application objects (Sonde::Quick; see [QML windows](qml-windows.md)) |
| `ui_close` | Close such a window |
| `ui_template_list` | List the saved QML windows and components, or read one (see [templates](qml-windows.md#saved-windows-templates)) |
| `ui_template_save` | Save a QML window as a named template, or a component templates share |
| `ui_template_delete` | Delete a saved template or component |
| `event_read` | Read the buffered event log (the Qt log, signal watches, plus your own events); with `stacks`, the call stack of each focus change, window and watched signal, and with `"stacks": "full"`, every frame of it |
| `event_wait` | Wait until a matching event happens |
| `mark_read` | Timing marks (`Sonde::mark`) after a cursor; listed once the application has taken a mark ([timing marks](without-qt.md#timing-marks)) |

## Object specs

Tools that act on an object take an *object spec*:

| Spec | Finds |
|------|-------|
| `@0x7f8e4c00a0` | The object with that id. Ids appear in the output of `object_tree`, `object_at` and `window_list`. |
| `saveButton` | The first object whose `objectName` *or* class name is `saveButton` |
| `#saveButton` | The first object whose `objectName` is `saveButton` |
| `QPushButton` | The first object that inherits `QPushButton` |
| `ControlPanel` | The first object of a type written in QML (`ControlPanel.qml`). Qt names its class `ControlPanel_QMLTYPE_11`, with a number that changes from run to run; the QML name matches it. Built-in QML types go by their C++ class: `QQuickFlow` for `Flow`. |
| `s1.video.1.decode` | A bare name that isn't a C++ identifier, such as one with dots, is an objectName: the same as `#s1.video.1.decode` |
| `QPushButton#save` | Class and objectName together |
| `QPushButton[text=Save]` | Class plus a property value. `&` mnemonics are ignored, so `Save` matches `&Save`. |
| `[text=Save]` | Any object with that property value |
| `QLabel[text*=marked]` | Part of a value: the text contains `marked`, in any case, `&` ignored |
| `settingsDialog/QPushButton[text=OK]` | A path: each part is searched below the previous match |
| `[callsign=ICE123]/FreeTextEditor` | The editor inside the object whose `callsign` is ICE123 |
| `[coordinate]` | Any object that has a `coordinate` property, whose value isn't null |
| `#altitudeLabel/^[coordinate]` | Up instead of down: a part starting with `^` is the nearest ancestor of the previous match that fits it, here the nearest one with a `coordinate`. "Ancestor" means as `object_tree` shows it: a Qt Quick item's visual parent. (design [0050](../design/0050-the-nearest-ancestor-in-a-spec.md)) |
| `@0x7f8e4c00a0/^QDialog` | A path can start with an id: the dialog that object is in |

Searches go breadth-first from the top-level windows, so "first" means the
match closest to the top. A visible object comes before a hidden one: a
hidden object is used only when nothing visible matches, so a class name
finds the widget on screen, not one in a hidden find bar. Among several
actions (`QAction`), one that is on screen now, in an open menu, in a menu
bar or as a button, comes before one that isn't: an application may keep the
actions of a menu it has deleted, and `QAction[text=Copy]` then finds the entry
of the menu that is open. The note below says "the first one on screen" (design
[0145](../design/0145-the-action-that-is-on-screen.md)).

When a spec matches more than one object, the reply ends with a note that
says how many matched, which one was used, and the ids of up to three
others:

```
Note: 'QLineEdit' matched 3 objects (1 hidden); used @0x7f8e4c00a0, the first visible one. Others: @0x7f8e4c01b0 (hidden), @0x7f8e4c02c0. Give an id or a longer spec to pick another.
```

The note comes once a session for each spec: the same spec in the same
session says nothing more, unless it then means another object, when the
note comes again.

An action shown in a menu or tool bar but owned outside the object tree, as a
KDE application's `KActionCollection` owns its actions, is found by its
`objectName` too: `object_inspect {"object": "renamefile"}` finds the action
`action_list` lists as `renamefile`.

Giving your important widgets and QML items an `objectName` makes them
much easier to target.

An id is only accepted while that object still exists. Sonde checks that the
object is still in the tree before using it, so a stale id gives an error
rather than a crash. An id is the object's address, and the application may
later make another object at the same address. That object gets another id,
the address with a suffix (`@0x7f8e4c00a0~2`), and the old id still gives the
error "has been destroyed", so a kept id never acts on the wrong object.
An id needs its `@`: without it, `0x7f8e4c00a0` reads as a class name, and the
error says to add the `@`.

A class name is the full one, with its namespace: `Konsole::TerminalDisplay`,
not `TerminalDisplay`. When `object_tree`'s `className` matches nothing, it says
so, and names the classes it passed that have the name in a namespace.

`object_tree` with `className` says where each match is: its nearest ancestor
that isn't one of Qt's `qt_` helpers or a plain `QWidget` or `QQuickItem` with no
name. In parts-bin:

```text
@0xa032d1410 QScrollBar (hidden) in @0xa02ed5d10 QHeaderView
@0xa03048c60 QScrollBar (hidden) in @0xa03048c00 QTableView#partsTable
@0xa03048cc0 QScrollBar in @0xa03048c00 QTableView#partsTable
```

Two panes of the same class are told apart by the ancestor's id. With
`visibleOnly` passed, the hidden subtrees it left out are only counted,
`(6 hidden subtree(s) left out.)`; when `visibleOnly` is on by default, they
are listed, since you may not know they were left out.

### Rows a view let go

A Qt Quick `ListView`, `GridView` or `TableView` keeps some delegates it no
longer shows. With `reuseItems`, a delegate whose row was removed, or that
scrolled out of view, waits in a pool, still visible to Qt but not drawn; a
removed row's delegate stays while its remove transition runs. `object_tree`
treats each as hidden: it is left out, and named in the note with
"(released by its view)" (design
[0108](../design/0108-delegates-a-view-let-go.md)):

```text
(1 hidden subtree(s) omitted: @0x814b28e00 ItemDelegate_QMLTYPE_49#reuse-r0 text="r0" (released by its view): 3 object(s). Pass visibleOnly=false, or root=<id>, to include them)
```

The input tools refuse such a delegate, and anything inside it, and
`object_at` passes over it to the row now in its place:

```text
@0x814b28e00 ItemDelegate_QMLTYPE_49#reuse-r0 was released by its view (pooled for reuse, or being removed): it isn't one of the view's rows now
```

`object_inspect` says so on its first line, and `layout_explain` in its notes.
Sonde asks the view whether it still holds the delegate, through its
`itemAtIndex()` or `itemAtCell()`.

## Coordinates and screenshots

- Mouse tools take **window coordinates** in logical pixels, measured from the
  top-left corner of the window's content area, which is the same coordinate
  system as `QWidget::mapTo(window(), ...)`. Pass `object` instead of `x`/`y`
  to target the centre of an object; pass both to target a point relative to
  the object's top-left corner. A `QCheckBox` or `QRadioButton` wider than its
  label ignores a click past the label's end, so for those, `object` alone
  clicks the box and label instead of the centre.
- A window `width` wide holds `x` from 0 to `width - 1`: `x` equal to `width`
  (or `y` to `height`) is outside it, and refused
  ([0092](../design/0092-tools-that-do-what-they-say.md)). The error says
  where the window is on the screen, so a point from `xdotool` or a
  screenshot of the whole screen can be converted: subtract the window's
  position ([0099](../design/0099-what-input-did.md)).
- **A tab of a `QTabBar`** isn't an object. `object_inspect` of the tab bar
  lists each tab with its text, centre and rectangle in window coordinates;
  click the centre with `input_click {"window": ..., "x": ..., "y": ...}`:

  ```
  tabs (window coordinates): 3
  tab 0: "Home", centre (33, 455), rect (0, 440, 67x31), current
  tab 1: "tmp", centre (94, 455), rect (67, 440, 55x31)
  tab 2: "usr", centre (147, 455), rect (122, 440, 51x31)
  ```
- **A section of a `QHeaderView`** isn't an object either. `object_inspect` of
  the header lists its sections in the order shown, each with its column (or
  row), text, centre and rectangle, and which one the view is sorted by; a
  click at a centre sorts or selects as a person's would. In parts-bin:

  ```
  sections (in the order shown, window coordinates): 5
  section 0 (column 0): "SKU", centre (49, 48), rect (10, 39, 80x19)
  section 1 (column 1): "Part", centre (160, 48), rect (90, 39, 142x19)
  ```
- `object_at` passes over Qt Quick Controls' overlay where no popup is: while
  a toast or another popup is open, the overlay covers the window, but a click
  outside the popup reaches what is below, so `object_at` names that. While a
  modal popup is open, the overlay takes the click, and `object_at` names it.
- A widget embedded in a Graphics View scene with a `QGraphicsProxyWidget` is
  in the window of the view that shows it: `object` targets it there, scaled
  and scrolled as the view shows it. Other scene items are stand-ins
  ([Graphics View](#graphics-view-and-things-that-arent-qobjects)).
- `window_screenshot` returns the image at logical resolution, so on a high-DPI
  screen a pixel in the image is a pixel in window coordinates. If the window
  is larger than `maxSize` (default 1024 pixels on the long edge), the image is
  scaled down, and the text that comes with it says how to convert image
  pixels back to window coordinates. It also says how much it was scaled, and
  how to get more detail: pass `maxSize` up to 1568, the most a model like
  Claude sees without scaling the image down itself, or pass `object` to crop
  to one object at full size. A smaller image costs the model fewer tokens.
- **A region** of a window: `x`, `y`, `width` and `height` in window coordinates, or
  `object` with `margin`, logical pixels around it. A region is taken at the window's
  device pixels, so a small one shows its detail, scaled down only to `maxSize`; past the
  window's edge, it is cut to it, and the reply says so
  ([design 0182](../design/0182-a-screenshot-of-a-region.md)). On the widgets demo, on a
  screen with 2 device pixels to a logical one:

  ```bash
  sonde window_screenshot '{"object":"greetButton","margin":6}'
  ```

  ```text
  @0x79f3336f0 QPushButton#greetButton text="&Greet" and 6 px around it, 816x88 px. Window coordinate = (6 + px / 2, 170 + py / 2) for image pixel (px, py).
  ```
- A screenshot of an object shows the part of it you can see. When a parent
  that clips cuts it off, or the window's edge does, the reply says how much is
  visible, what cuts it off, and where the whole object is; the coordinates are
  those of the visible part. An object none of which is visible is refused.
  `object_at` refuses a point outside the window, as `input_click` does
  ([0066](../design/0066-clipped-objects-and-points-outside.md)).
- Screenshots are rendered by the application itself (`QWidget::grab()`,
  `QQuickWindow::grabWindow()`), so they work for windows that are covered by
  other windows, and need no screen-recording permission.
- A screenshot shows one window. Popups in a window of their own, such as a
  Qt Widgets combo box's list or menu, aren't in it; the reply names their
  windows so you can capture them too.

## What a result looks like

Most tools answer in text. The tools that return data (`event_read`,
`model_read`, `state_diff` and the others with lists or numbers) answer with
a JSON object, its **structured content**. What the tool has to say beyond
the data, such as a hint for the next call, is its `$message` field. The
text the client gets is the same object as JSON, so the model sees the same
thing whichever part its client shows it (design
[0040](../design/0040-what-the-model-sees.md)). `sonde TOOL` prints the
message first, then the other fields, leaving out those that are empty or that the
message already gives, such as an input tool's `focusBefore` and `focusAfter`, or
`layout_explain`'s `notes`, each of which the message has
([0106](../design/0106-fields-that-repeat-the-message.md)); `sonde call TOOL --json`
prints the object as it is ([more](using.md#trying-it-by-hand)).

### `object_inspect` as data

A program that reads objects, rather than a model, can ask `object_inspect`
for structured content: it puts `"sonde/structured": true` in the request's
`_meta`, MCP's place for such extensions. `sonde view` does this to keep its
windows' values current (design
[0071](../design/0071-windows-for-a-process-without-any.md)). The answer is
the object, without its methods:

```json
{"spec": "@0x6000...", "class": "Counter", "name": "counter",
 "properties": [
   {"name": "objectName", "type": "QString", "class": "QObject",
    "value": "counter", "writable": true, "dynamic": false},
   {"name": "count", "type": "int", "class": "Counter",
    "value": 7, "writable": true, "dynamic": false}]}
```

`class` in a property is the class that declares it. Values are JSON in the
form `object_set` takes back: numbers, strings and booleans as themselves,
enums by name, points, sizes and rects as objects, objects by their id.
`filter` keeps only the properties whose names contain it. Without the
flag, `object_inspect` answers in text as before.

### Long values

A property can hold a list of ten thousand elements, or a cell a long text.
Converting all of it would stall the application and fill the agent's
context, so values have a size budget (design
[0092](../design/0092-tools-that-do-what-they-say.md)):

- **A string,** or a byte array's text, is cut after 2,000 characters and
  ends with `… (N characters)` (`… (N bytes)` for a byte array).
- **A list or a map** keeps its first 200 elements. A list ends with the
  element `"… N more"`; a map with the key `"…"`, whose value is `"N more"`.
- **One reply** stops converting after a megabyte of values: later ones read
  `"… not read: the reply is full"`.

The budget applies to `object_inspect` (text and structured), the values
`object_set` and `object_invoke` echo, `model_read`'s cells, and the
arguments `signal_watch` and `signal_trace` record. A line of
`object_inspect`'s text shows only the first 200 characters of its value,
and ends `... (cut)` if there is more. On the graphics-scene example, with a
list of 1,000 numbers in a dynamic property:

```text
@0x7bd3739c0 Lighthouse#lighthouse
inherits: Lighthouse > QGraphicsObject > QObject
children: 0

properties:
  readings (dynamic) = [0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68... (cut)

Note: a value marked (cut) is longer than its line. Read it whole, a part at a time, with "property": its name, and "from".
```

### Reading several properties

`properties` reads just the ones named, one line each, without the class,
parent and children (design [0100](../design/0100-reading-values.md)). An
object of [another thread](#applications-with-worker-threads) has a line with
that thread's name too:

```json
{"object": "partsTable/QScrollBar", "properties": ["value", "maximum", "visible"]}
```

```text
@0xa03048cc0 QScrollBar
  value: int = 0
  maximum: int = 2
  visible: bool = true
```

A name that isn't a property gets its own line, `isVisible: (no such
property)`, and the others are still read. As data, the reply has the shape
of [`object_inspect` as data](#object_inspect-as-data), with only those
properties, and `missing` listing the names that aren't. `properties` goes
alone: not with `property` or `filter`.

### Arguments by name

`object_invoke` takes a method's arguments as a list, in order, or as an object, by name,
in any order:

```json
{"object": "volumeSlider", "method": "setRange", "args": [0, 11]}
{"object": "volumeSlider", "method": "setRange", "args": {"min": 0, "max": 11}}
```

`object_inspect` shows each method with its parameters' names, `void setRange(int min,
int max)`, where the method's declaration names them; one that doesn't,
`void setValue(int)`, takes its arguments in order only. By name, every argument must be
given, by its exact name, and no other: the error lists the names the method takes. Of a
method's overloads, the one whose names are exactly those given is called
([design 0164](../design/0164-arguments-by-name.md)).

### A method's value as data

A method's value is in the reply's structured content as `value`, as JSON, for a Qt
method and a port's alike; a port method's record is an object. The text shows it too
while it is short, up to 200 characters; a longer one is only in `value`, and the text
says how long it is: "Invoked rows -> 4,812 characters of JSON, in value". A method that
returns nothing has no `value`
([design 0180](../design/0180-a-methods-value-as-data.md)). On the widgets demo:

```bash
sonde object_invoke '{"object":"QStandardItemModel","method":"rowCount"}' --json
```

```json
{"$message":"Invoked rowCount() -> 3\nNothing changed in the window.","changes":0,"value":3}
```

A repro script reads it as a value, `object_invoke({...}).value`, with no text to parse.
`sonde` doesn't print `value` when the text shows it.

### How long a method took

With `"timed": true`, `object_invoke` says how long the method ran, measured in the
application around the call, on the thread it runs on. A port's wait for its thread to
pump, or a thread's for its event loop, is left out. The reply ends "in ... ms", and its
structured content has `durationMs`, to a tenth
([design 0178](../design/0178-how-long-a-call-took.md)). On the tour:

```bash
sonde object_invoke '{"object":"nameEdit","method":"setText","args":["Kumquat"],"timed":true}'
```

```text
Invoked setText(QString) in 0.0 ms
Changed:
  ~ @0x88e45dad0 QLineEdit#nameEdit: text "Kiwi" -> "Kumquat"
  ~ @0x88e45dad0 QLineEdit#nameEdit: cursorPosition 4 -> 7
  ~ @0x88e45dad0 QLineEdit#nameEdit: displayText "Kiwi" -> "Kumquat"
```

That is a reading of the method alone, where timing `sonde call` from outside adds `sonde`'s
own start, about 100 ms. `sonde call --json` and a repro script read `durationMs` as a
number. A method that threw says how long it ran first: "run threw: ... (after 3.1 ms)".

### When it isn't a property

Sonde reads what Qt's meta-object knows: properties, and the slots and
`Q_INVOKABLE` methods `object_invoke` calls. A plain C++ getter, such as
`QAbstractScrollArea::verticalScrollBar()` or `QWidget::isVisible()`, isn't
there, and the error says so. What a getter returns is often an object of its
own, which `object_tree` with `root` finds, or a property of one: a scroll
area's scroll bar is a child `QScrollBar`, and its `visible` is a property.
When the name is a slot or invokable, the error names it and says to call it
with `object_invoke`.

A value of a type with no conversion to JSON or text, a custom struct or
`QList<std::pair<KFileItem, KFileItem>>`, is shown as Qt's `qDebug()` would
print it, when the type has a `QDebug` operator; this holds for properties,
`state_*` and signal arguments alike. A type with neither shows as
`<TypeName: no text form>`.

### Reading a long value a part at a time

`object_inspect` with `property` reads one value within the budget
(design [0094](../design/0094-reading-past-a-cut-value.md)): its first 2,000
characters, bytes or 200 elements, and where the next part starts. `from`
starts a part later. The same property, from 200:

```json
{"object": "lighthouse", "property": "readings", "from": 200}
```

answers `readings: QVariantList, elements 200-399 of 1000`, then the part,
then `Read on with "from": 400.` The last part says nothing more:

```text
readings: QVariantList, elements 990-999 of 1000
[990,991,992,993,994,995,996,997,998,999]
```

- **A path** reads inside a value: a list's index, a map's key or a gadget's
  property, after the property's name: `samples/250`,
  `config/servers/0/host`, `geometry/width`. A key with `/` or `~` in it is
  written as in JSON Pointer: `~1` for `/`, `~0` for `~`.
- **A cut element** inside a part is named, with its path: `Cut inside this
  part: notes/1. Read each with "property": its path.`
- **A part never splits a character,** in a string or in a byte array's UTF-8:
  it starts and ends on one.
- **Each part is read afresh,** so a value that changes between parts can
  give parts that don't fit together; the size in each reply shows it.
- **What can't be read** is a tool error that says what there is: the
  properties whose names contain the one asked for, a map's keys, a list's
  size.
- **As data,** with `_meta: {"sonde/structured": true}`, the reply is
  `{"property", "type", "unit", "size", "from", "to", "value"}`, with `cut`
  listing the paths of cut elements.

A cut return value of `object_invoke` is kept, so that `object_inspect`
reads the rest without calling the method again
([0195](../design/0195-reading-a-long-return-value.md)). The note names the
kept value, an object of Sonde's, and the call that reads on:

```text
Invoked numbers(int) -> 704 characters of JSON, in value
Note: long values are cut to fit the reply: a string after 2000 characters, a list or map after 200 elements. The whole value is kept as @0x106daa6c0 SondeValue#numbers: read on with object_inspect {"object": "@0x106daa6c0", "property": "value", "from": 200}.
```

Its one value is `value`, read like a property: a part at a time, or by path
(`value/450`). With `_meta: {"sonde/structured": true}`, the reply has the
kept value's id in `kept`. Sonde keeps the last 32 cut values, whichever
session asked, so a later `sonde` command reads on too; an older one's id
says it is no longer kept. A kept value isn't listed
by `object_tree`. Signal arguments are kept only up to the budget. `model_read` reads fewer `rows` at a time, but
doesn't split one cell.

## What a typical agent session looks like

1. `window_list` and `window_screenshot` to see what is on screen.
2. `object_tree` (perhaps with `root` set to a window) to learn the object
   names, and `action_list` to learn the application's commands.
3. `state_snapshot`, and `event_read {"limit": 0}` to note the current
   `lastSequence` without reading any events.
4. `input_click` with `object: "QPushButton[text=Save]"`. The reply says what
   was under the pointer and which objects received the press. (Use
   `signal_watch` before this step to also check that `clicked()` fired.)
5. `state_wait` for the state the action should produce (`{"object":
   "status", "property": "text", "contains": "Saved"}`), or `event_wait`
   with `sinceSequence` from step 3 for the log line.
6. `state_diff` to see everything that changed, and `model_read`,
   `object_inspect` or `window_screenshot` for the details.

## Tables, lists and trees

The data in a `QTableView`, `QListWidget`, `QTreeView`, `QComboBox` or a Qt
Quick `ListView` / `TableView` lives in an item model. That is not in
`object_inspect`, and its items are not QObjects, so read it with
`model_read`, giving the view. It reads a `QAbstractItemModel`, or a view or
combo box that shows one; a model of another kind, such as a KDE
`KItemModelBase`, can't be read this way. In the parts-bin example, with `rows: 2` and
`roles: ["display"]`, `sonde model_read` prints:

```
@0x1059cfea0 QSortFilterProxyModel#inventoryFilter, 10 row(s) x 5 column(s), shown by @0x849400a20 QTableView#partsTable. More rows: use 'row' and 'rows' to page, or 'find'.
{
    "columnCount": 5,
    "headers": ["SKU", "Part", "Qty", "Unit price", "Value"],
    "model": "@0x1059cfea0",
    "more": true,
    "rowCount": 10,
    "rows": [
        {"cells": [{"display": "R-10K"}, {"display": "Resistor 10 kΩ"}, {"display": 240},
                   {"display": "$0.02"}, {"display": "$4.80"}], "row": 0},
        ...
    ]
}
```

(Shown here with the arrays on one line; `sonde` prints one item per line.)

- Each cell gives its display text, plus the model's own roles (those at
  `Qt::UserRole` and above, as models written for QML have). Ask for others
  with `roles`: `display`, `edit`, `toolTip`, `statusTip`, `whatsThis`,
  `checkState`, `decoration`, `textAlignment`, or any of the model's role
  names. A model that answers its row's roles in every cell, as parts-bin's
  does, repeats them in each one; the message then names them and
  suggests `roles`. For such a table, give `roles: ["display"]` to read
  only what each cell shows: the description of `roles` says so, because
  agents misread the long form
  ([0087](../design/0087-roles-a-row-repeats.md)).
- `compact: true` gives each cell as its display text alone, `"cells": ["Pump 3", "42"]`,
  rather than `{"display": "Pump 3"}`, for a table whose other roles you don't need: a
  third to half of a row's JSON is the wrapping
  ([0161](../design/0161-a-compact-model-read.md)). The row keeps its `row`, `centre`,
  `selected` and the rest. It reads display only, so it doesn't go with `roles`. Each
  cell is a string: a number as it reads, `"42"`.
- 50 rows by default. Page with `row` and `rows` (at most 500; `rows: 0` gives only
  the count and the headers), or use
  `find: "text"` to get only the rows that contain it in some column.
- `columns: ["Info", 0]` reads only those columns, by header text or
  number. `find` still looks in every column.
- For trees, `parent: [2, 0]` reads the children of the first child of row 2.
  A row with children has `children: N`, and, read through a tree view,
  `expanded: true` or `false`.
- In Qt Quick only C++ models (derived from `QAbstractItemModel`) can be
  read; a JavaScript array or a number as `model` can't.

To click a cell, ask where it is first. `model_locate` scrolls it into view
(unless `scroll: false`) and returns its rectangle and centre in window
coordinates:

```
Cell (3, 1) "Capacitor 10 µF" is in @0x84969a940 QMainWindow "Parts Bin", in window coordinates. Click it with input_click {"window": "@0x84969a940", "x": 160.5, "y": 162.5}.
{
    "centerX": 160.5,
    "centerY": 162.5,
    "height": 29,
    "width": 141,
    "window": "@0x84969a940",
    "x": 90,
    "y": 148
}
```

A Qt Quick view only creates delegates for the rows on screen, so there
`model_locate` scrolls (`positionViewAtIndex`) and then asks the view for
the delegate.

To click a column header, to sort say, ask for the section with `header`:
`{"object": "packetList", "header": "horizontal", "column": 6}`, or
`"vertical"` with `row` for a row header. This works for widget views; in
Qt Quick a `HorizontalHeaderView` is an ordinary item, found by spec. A
click on a header says which section it hit in its delivery report.

A view's own methods take cells too. Where a method wants a `QModelIndex`,
`object_invoke` takes a cell of the view's model, with `column` and
`parent` as in `model_read`:

```json
{"object": "treeView", "method": "expand", "args": [{"row": 3}]}
{"object": "treeView", "method": "setCurrentIndex", "args": [{"row": 1, "parent": [3]}]}
```

The other way round, a `QModelIndex` in anything Sonde reports, such as a signal's
arguments, a property or a method's return value, is written as the same cell, with the
model it belongs to: `{"row": 1, "column": 0, "parent": [3], "model": "@0x6000…"}`. It can
be passed back to `object_invoke` as it is. With a proxy model, `model` says whose row it
is. A signal's cell is the one at the time the signal came, even if rows have moved
since. An invalid index is `null`, and a `QItemSelection` (from `selectionChanged`) is a
list of ranges, `{"top", "left", "bottom", "right", "parent", "model"}`, at most 50.

### Views without a model

Some views paint their items from data of their own, with no
`QAbstractItemModel`: Dolphin's file view, timelines, chat logs. `model_read`
reads their rows too (design
[0101](../design/0101-item-views-without-a-model.md)), from the first of:

1. **A rows provider** the application registered for the view
   ([extending](extending.md#rows-of-a-view-without-a-model)), even if the view
   also has a model.
2. **The item model** the view shows, as above.
3. **What the view tells screen readers,** through `QAccessible`. Sonde reads
   it without turning accessibility on, and with no screen reader running.

The first line says which. In the widgets example, whose colour swatches are
painted, with a provider:

```text
@0xac54e8640 QWidget#swatchStrip: read from the application's rows provider: 3 row(s) x 2 column(s).
```

and each row has its cells, its `centre` and `rect` in window coordinates for
`input_click`, and `selected` or `current` when it is:

```json
{"row": 1, "cells": [{"display": "Teal"}, {"display": "#008080"}],
 "centre": {"x": 236, "y": 103}, "rect": {"x": 178, "y": 87, "width": 116, "height": 32}}
```

Through accessibility, a row has the item's name as its one cell, and its
description, `checked` and `expanded` when it gives them. `row`, `rows`,
`find` and `columns` work as for a model; the rows are a flat list, so
`parent` doesn't apply, and of a tree only the first level is read. The rows
are what the application tells screen readers, not what it paints: when that
matters, check with a screenshot. A view with neither says so, and how the
application can give its rows.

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
it is the stronger check ([design 0179](../design/0179-a-wait-as-easy-as-sleep.md)).

A spec that doesn't parse, or is empty, fails at once, rather than waiting
for an object it can never match
([0092](../design/0092-tools-that-do-what-they-say.md)).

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
(design [0130](../design/0130-what-an-input-changed.md)), and what was logged
meanwhile (design [0131](../design/0131-what-an-input-logged.md)). In the widgets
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
[0199](../design/0199-geometry-out-of-an-inputs-changes.md)). An input that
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
(design [0133](../design/0133-getters-an-input-reads.md)). A label or a
control that shows such a value still changes; `state_snapshot` and
`state_diff` read every property, when asked.

Nor does it go below a hidden widget or item: a closed menu, a hidden panel or
tool view is compared by its own values, so one the input showed or hid says
`visible false -> true`, but what is in it isn't compared, before or after the
input. QActions are left out too: what an action's state does shows in the
buttons and menu entries that show it. In a large application, those are
most of a window: of the 626 objects in a text editor's window, 164 are
compared (design
[0137](../design/0137-what-an-input-compares-in-a-large-window.md)).

The reply shows ten changes, and the structured content's `changes` says how
many there are. The window as it was before the input is kept as the
snapshot `input`, replaced by the next input: when there are more than ten,
the reply ends with `(N more: state_diff {"from": "input"})`. A window with
more than 500 objects to compare isn't compared, and the reply says so: use
`state_snapshot` and `state_diff`, with `root`, there. Nor is a window that
takes longer than 100 ms to read before the input, on a slow machine or in a
Debug build: the comparison runs on the application's GUI thread, and the
budget keeps it from freezing the application (design
[0138](../design/0138-how-long-an-input-may-compare.md)). `object_invoke` and
`object_set` compare the window of the object they act on; for an object in
no window, such as a model, they compare every visible window. On an object
of another thread they say nothing of what changed.

The `Logged:` block lists the events, from every source but `focus`, between
the start of the input and the end of the settle time. A
[window's](#who-closed-that-window) is left out if Qt's own code showed or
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
[stack samples](#where-the-main-thread-was-stack-samples). A block that ends
during the input or its settle time gets its event a little later, on the stalls
source's next tick once its samples are named, so the reply waits for it, for
200 ms at most (design
[0189](../design/0189-a-stall-in-the-reply-of-the-input-that-caused-it.md)). A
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

## Why is it that size?

`layout_explain` explains a widget's or item's size and place. Its findings
come first, as its message, and again in `notes`:

- smaller than its `minimumSizeHint`, or held at its minimum or maximum
  size, and what set that limit: the widget's own layout, by its
  `sizeConstraint`, or the widget itself, by `setMinimumHeight()` and the like
  or in a `.ui` file;
- clipped by an ancestor, or extends outside its parent;
- overlapped by what is drawn over it, from anywhere in the window, which
  gets the clicks there (`itemsAbove` for Qt Quick, `siblingsAbove` for
  widgets);
- fully transparent, but still taking input;
- without a size hint, which Qt gives as -1: a plain `QWidget` with no layout.

The rest is the data:
- For a widget: size hints, minimum and maximum sizes, size policy, the
  layout it is in, even one nested in its parent's layout (or that no
  layout manages it), and its own layout.
- For a Qt Quick item: its implicit size, anchors, `z` and the clipping
  ancestor.

## What sticks out?

`layout_overflow` answers the same question for a whole panel or window:
which widgets or items below it stick out of it. It lists only the items
that cause the overflow, not the descendants they carry with them:

```
2 item(s) overflow @0x... Pane#panel (380x280 at 10,10):
  @0x... QQuickFlow#flow: bottom +152 px (height 432 > parent 280), drawn outside (+5 descendant(s))
  @0x... QQuickText#caption: right +140 px (width 200 > parent 60), clipped by @0x... QQuickRectangle#clipper (30% visible)
Outside their parent only:
  @0x... QQuickRectangle#shadow: bottom +4 px of @0x... QQuickItem#card (anchors.bottomMargin: -4; height 44 > parent 40) (decoration?)
Open popups:
  @0x... QQuickPopup#tipPopup (from @0x... QQuickItem#opener): bottom +60 px outside the window
```

- **The cause** in brackets is what placed the item: a negative position or
  anchor margin, or a size larger than its parent's. Whether it is intended
  is for you to judge; only a control's background within its negative
  insets (a style's shadow or focus ring) is left out.
- **"drawn outside"** means nothing clips it, so it is drawn over whatever is
  beside the panel (in Qt Quick, `clip` is false by default). **"clipped by"**
  names the ancestor that cuts it off. The line's own numbers are how far it
  goes past the object you asked about; when the ancestor that clips it is
  nearer, how far past that one comes after its name
  (`clipped by ... QWidget#tagsRow, right +42 px past it`).
- **"(decoration?)"** marks items with no children, text or input, such as
  shadows and badges. They are listed last.
- **Scrolling views:** content larger than its `Flickable`, `ListView` or
  `QScrollArea` is what scrolling is for, so it is listed only with
  `scrollable: true`, under "Reachable by scrolling".
- **Popups** (menus, drop-downs, tooltips) opened from the panel are checked
  against their window, or the screen for Qt Widgets and separate-window
  popups.

- **Texts drawn over each other:** with `overlaps: true`, it also lists the
  pairs of visible texts under the root that overlap, such as two labels
  colliding on a map, with the overlapping rectangle and its share of the
  smaller text. A background under its own text isn't listed, nor is a text
  clipped away.

With `window_resize`, you can check it at several window sizes.

## QML state: `qml_eval`

In a Qt Quick application, much of the state lives in QML: ids, JavaScript
properties, models. `qml_eval` evaluates an expression in an object's own
QML context, as a binding on it would:

```json
{"object": "mainWindow", "expression": "({count: count, title: title})"}
```

```
{
    "undefined": false,
    "value": {
        "count": 0,
        "title": "Sonde Quick Demo"
    }
}
```

A JavaScript array or object in a `property var` reads as what it holds,
in `qml_eval` and `object_inspect` alike. Assignments work too, and change
the application. A name in the expression is an id, not an `objectName`: if
you give an object's `objectName`, the error says which id it has. An expression that runs
longer than `timeoutMs` (2 s by default) is interrupted, so a runaway loop
can't freeze the application. For objects declared in QML, `object_inspect`
shows where: `qml: qrc:/qt/qml/MyApp/Main.qml, id: inner`.

The object's context is that of the file that declares it. For the root of a
type written in QML (a `Panel` declared in `Main.qml`), a name from the
type's own file (its ids, or a singleton it imports) is looked up there too,
when the first try doesn't find it. A `ui_open` window has an engine of its
own: pass the application's objects to it in `objects`.

## Is it still bound? `qml_binding`

A common QML bug: `enabled: form.valid` works until some JavaScript does
`button.enabled = false`. The assignment replaces the binding, and from then
on the button ignores `form.valid`. The value looks plausible; only the
missing binding is wrong. `qml_binding` says which properties of an object
are bound now:

```json
{"object": "greetingLabel"}
```

```
@0x736867600 Label_QMLTYPE_44#greetingLabel text="Nobody greeted yet."
declared at qrc:/SondeDemo/Main.qml:55:9 (id: greeting)
Bound now (2 of 90 properties):
  color: QColor = "#000000"
  linkColor: QColor = "#0000ff"
Bindings broken by an assignment are reported as they happen: ...
{
    "bound": ["color", "linkColor"],
    "declaredAt": "qrc:/SondeDemo/Main.qml:55:9",
    "object": "@0x736867600"
}
```

Give `property` to ask about one. And when a binding is broken, Qt says so,
with where the binding was declared and where it was assigned. Sonde
captures that, so read it with `event_read`:

```json
{"sources": ["log"], "contains": "qt.qml.binding.removal"}
```

In the Quick demo, after `qml_eval` set `greetingLabel`'s `color`:

```
1 event(s); the buffer holds #1..#4
{
    "count": 1,
    "events": [
        {
            "category": "qt.qml.binding.removal",
            "level": "info",
            "message": "Overwriting binding on Label_QMLTYPE_3::color at sonde:qml_eval:1 that was initially bound at qrc:/qt-project.org/imports/QtQuick/Controls/Basic/Label.qml:12:5",
            "sequence": 4,
            "source": "log",
            "timestamp": "2026-12-10T21:56:22.152"
        }
    ],
    ...
}
```

An assignment from JavaScript in the application's own files names its file
and line after "at"; one made by `qml_eval` is at `sonde:qml_eval`.

How it works, and what it needs:

- Properties declared in QML, and C++ properties that aren't `BINDABLE`,
  are covered through Qt's QML debugging: `installQuickIntegration()` turns
  it on with only the engine debug service, connected to a local socket
  Sonde opens itself. It costs nothing measurable (it doesn't switch off the
  JavaScript JIT, as Qt's JavaScript debugger does), and it needs no change
  to the application, but it needs Qt's `qmldbg_server`, `qmldbg_local` and
  `qmldbg_debugger` plugins, which a normal Qt installation has. Qt prints
  `QML Debugger: Connecting to socket ...` once at startup.
- It only sees engines created after `installQuickIntegration()`, so call
  that first.
- Before Qt 6.12, Qt's debug service lists only components created in an
  engine's root context. Objects it can't reach from those, such as the
  delegates of a `Repeater` (which have no QObject parent), are covered for
  `BINDABLE` properties only, and the reply says why.
- It is off when `SONDE_QML_DEBUG=0` is set, and when the application was
  started with `-qmljsdebugger` (Qt Creator's QML debugger: a process can
  have only one QML debug connector). Then only `BINDABLE` C++ properties
  are covered (`QBindable`), and `app_info` says why in
  `qmlBindingInspection`.
- Qt keeps no binding's source text, so `qml_binding` can't show the
  expression: read it in the file, at the line it gives. The log message
  above gives the binding's own line.
- Sonde turns the `qt.qml.binding.removal` logging category on for itself
  only (`LogEventSource::captureCategory()`): its messages become events,
  but don't appear in your console unless your logging rules turn it on.

## Taking turns with the user

Some bugs need a person: a drag only they know how to make, a look at
whether something "looks right", a sequence the agent can't guess. And
focus behaves as in real use only while the application's window is active,
so the application is in front, and the agent's own window, with everything
it says, is behind it. `app_handover` shows a small panel in the
application's window for taking turns (design
[0048](../design/0048-handing-control-between-user-and-agent.md)):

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
  [0084](../design/0084-a-take-back-button-out-of-the-way.md)). A press leaves
  the keyboard with the application: the buttons take focus only by Tab, and
  when a change hides the panel's reply box or a button that has the focus, it
  goes back to the application's widget, so what the user types next doesn't
  land in the panel ([0171](../design/0171-the-hand-over-panel-and-the-keyboard.md)).
- `to` is `"user"` to hand over, `"question"` to hand over with a question,
  `"show"` to hand over and record what the user does (below), `"agent"` to
  say what the agent is doing (the user can take control back with the
  button), and `"close"` to remove the panel. `message` is what the
  panel shows, and `window` which window it is in.
- If the panel's window closes during the user's turn, control goes back to
  the agent, and the `handover` event says so, with `"windowClosed": true`
  and what a "show me" turn recorded until then
  ([0092](../design/0092-tools-that-do-what-they-say.md)).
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
  [0049](../design/0049-show-me-recording-the-users-turn.md)): with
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
  [repro script](repro-scripts.md) with a check. "Hand back without it"
  ends the turn and throws the recording away. While `sonde record`
  records, `"show"` is refused, and the other way round.
- **A window the application draws itself** (a `Sonde::Surface`, without Qt
  GUI) has no panel: `app_handover` is there when the application shows the
  turns in its own UI, and the user hands back through it. See
  [Recording what the user does, and taking turns](without-qt.md#recording-what-the-user-does-and-taking-turns)
  (design [0183](../design/0183-recording-a-surface.md)).
- The panel is Sonde's, not the application's: `object_tree`, `object_at`,
  snapshots, the layout tools and the recorder leave it out. It is in
  screenshots, because the user sees it. The user can drag it to another
  corner, and fold it to its light by clicking the light.

## Graphics View, and things that aren't QObjects

Most of a Graphics View scene isn't QObjects: its items are
`QGraphicsItem`s. Sonde shows each as a **stand-in**, a QObject it keeps
for the item, under the view that shows it (design
[0052](../design/0052-objects-that-arent-qobjects.md)):

- **In the tree and in specs,** by class: the name the application
  registered for the item's `type()`, else its C++ class where the
  application has RTTI, else the Qt item class (`QGraphicsRectItem`), and
  always `QGraphicsItem` as a base. `Boat[toolTip=Skadi]`, `QGraphicsItem`,
  and `^QGraphicsView` up from an item, all work. `QGraphicsObject`s are
  QObjects already and appear as they are; a proxy item shows its widget.
- **Properties,** read live: `pos`, `scenePos`, `zValue`, `visible`,
  `enabled`, `opacity`, `selected`, `hasFocus`, `flags`, `toolTip`,
  `boundingRect`, `sceneBoundingRect`, `type`, `data` and a text item's
  `text`. `object_set` writes `pos` (`{"x": .., "y": ..}`), `zValue`,
  `visible`, `enabled`, `opacity`, `selected` and `toolTip`. They are the
  item's own, without QObject's `objectName`, and `state_diff` compares them
  (design [0165](../design/0165-a-stand-ins-own-values.md)).
- **`object_at`** in a view gives the topmost item under the point, and
  names up to five others: `also under it: ...`.
- **The input tools and screenshots** take an item by spec, through the
  view's scale and scroll, and through its own transformation: an item that
  ignores the view's zoom (`ItemIgnoresTransformations`) is aimed at where
  it is drawn. A scene in several views is aimed through the first visible
  view that shows the item. An item outside every view's visible part is an
  error, "... is outside the visible part of the view; scroll it into view
  first": no tool scrolls on its own (design
  [0092](../design/0092-tools-that-do-what-they-say.md)).
- **A missed item is reported.** An item gets its events from the scene, not
  as a QObject, so the delivery report shows the view's viewport. Instead,
  the tool looks at what is on top at the point before it delivers: if that
  is neither the item nor inside it, such as another item covering it, the
  reply ends with "the press did not reach ...".
- **Parts an application paints itself,** such as the fields of a label,
  appear below their item when the application gives them stand-ins
  ([extending.md](extending.md#showing-things-that-arent-qobjects)).

A large scene is narrowed as a large widget tree is: `object_tree` with
`root`, `className`, `visibleOnly` and `depth`.

## Native dialogs

File and colour dialogs normally come from the platform. They are outside
Qt, so the tools can't see or drive them, and an agent that opens one is
stuck. Set `SONDE_NON_NATIVE_DIALOGS=1` in the environment (debug builds),
and `installStandardTools()` makes them Qt's own widget dialogs instead.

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
its centre); see [Coordinates and screenshots](#coordinates-and-screenshots).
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
  the drag loop itself, as on X11, but not on Windows or macOS ([Limitations](reference.md#limitations)). The reply says which
  it was: "No QDrag started" for a slider or a selection, or "The
  application started a drag (QDrag); dropped on …", with whether the
  target accepted it and as which action (`copy`, `move`, `link`), and the
  same in `drag` in the structured content.
- On Windows a drag the application starts can't be dropped, and Sonde ends it, so
  that the application doesn't freeze ([Limitations](reference.md#limitations)).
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
  (design [0144](../design/0144-a-drag-into-a-popup.md)). A point without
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
([design 0163](../design/0163-keys-held-down.md)).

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
([design 0185](../design/0185-mouse-buttons-held-down.md)).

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
([0092](../design/0092-tools-that-do-what-they-say.md)):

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
([0194](../design/0194-an-objects-event-filters.md)). Sonde's own filters are counted,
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
is in the way ([0193](../design/0193-a-modal-window-app-info-doesnt-mention.md)).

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
  changed, or that nothing did ([0099](../design/0099-what-input-did.md)).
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
  ([0099](../design/0099-what-input-did.md)).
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
to where it really is (design [0053](../design/0053-focus-and-hover.md)):

- **`app_info`** keeps `focusObject` as Qt reports it, and adds `focus`: the
  chain from the deepest object up, each with how it holds focus ("the
  scene's focus item", "the focus widget of the proxy's widget").
- **The keyboard tools' replies** name the deepest object, with the chain
  in brackets when it is longer than one. They say whether the keys moved
  it, and give `focusBefore` and `focusAfter` (object ids, null for none)
  in the structured content (design [0099](../design/0099-what-input-did.md)):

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
  ([which code did it](#which-code-did-it)).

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
(design [0070](../design/0070-hover-that-was-delivered.md)):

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
only** (designs [0079](../design/0079-activating-a-window-inside-qt.md) and
[0141](../design/0141-a-drag-from-the-background.md)). When the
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
([reference.md](reference.md#environment-variables)).

**Sonde doesn't ask the platform to activate the application.** On X11 that
would take the keyboard from the terminal, and on macOS, Wayland and Windows
it is usually refused (design
[0078](../design/0078-acting-on-an-inactive-window.md)). The keyboard tools
and `input_drag` ask it only when another of the application's windows is
active, as a click in the application would.

**A window whose dialog has the focus** counts as inactive too, though Qt
calls it active while one of its dialogs, or another window shown in front
of it (a transient window), has the focus: its shortcuts don't match, and
`QApplication::activeWindow()` is the dialog, or none for a Qt Quick
window. The keyboard tools and `input_drag` ask the platform to activate it
first, and the reply names where the focus was, or says that the platform
didn't activate the window within half a second (design
[0143](../design/0143-a-window-whose-dialog-has-the-focus.md)):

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
([0099](../design/0099-what-input-did.md)); the first in a session ends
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
[0125](../design/0125-what-a-signal-is-connected-to.md)).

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

## Which code did it?

A change of focus and a watched signal's emission say which function of the
application's caused them (design
[0150](../design/0150-the-code-behind-an-event.md)), so you needn't attach a
debugger and set a breakpoint to learn it:

```
@0x... Inventory#inventory totalsChanged(); by Inventory::addPart(…) (parts-bin)
```

It is the application's function nearest the event, in C++ or in QML. A QML
function comes with its file and line: `; by steal() (Main.qml:6)`. The event's
`data` has it as `by`, with the full name.

For the calls that led there, ask for the whole stack. It was taken when the
event happened, so there is nothing to repeat:

```bash
sonde event_read '{"sources": ["focus", "signals"], "stacks": true}'
```

Each event then has its stack in the message, and in its `data` as
`samples` and `modules`, as a stall has them. Runs of Qt's and Sonde's frames
are folded into one line, as in a stall. When those frames are what you need,
the first folded line gives the call that reads that one event with every
frame ([0196](../design/0196-an-events-whole-stack.md)):

```text
@0xc0f039bf0 QLineEdit#nameEdit placeholderText="Your name" (ActiveWindowFocusReason), from none; the stack:
  QApplicationPrivate::setFocusWidget(…)  (QtWidgets)
  QWidget::setFocus(…)  (QtWidgets)
  QApplicationPrivate::setActiveWindow(…)  (QtWidgets)
  QApplicationPrivate::notifyActiveWindowChange(…)  (QtWidgets)
  QGuiApplicationPrivate::processFocusWindowEvent(…)  (QtGui)
  ... 8 frames in QtGui, libglib-2.0.0.dylib, QtCore; event_read {"sinceSequence": 4, "limit": 1, "stacks": "full"} shows them
  main  (sonde-widgets-demo)
```

`"stacks": "full"` gives every event it reads all its frames, so read few
events with it. QML's functions are where QML
called into C++. The names follow the same rules as
[a stall's](#where-the-main-thread-was-stack-samples), and `sonde symbolize`
names the rest: save the reply with `--json`, and give it the file.

**No `by`** means that no function of the application's was involved: the
user clicked or pressed Tab, or one of Sonde's tools did it. It also happens
when the code asked for it to be done later. A queued call, a timer or
`QMetaObject::invokeMethod()` with a queued connection runs from the event
loop, and the stack ends there: the function that queued it is gone. To follow
such a call, trace the signals with their slots
([which slots ran](#which-slots-ran-slots)).

What to know:
- A signal emitted on a worker thread has that thread's stack.
- When focus moves twice in one go, because a handler passes it on, there is
  one event, and its stack is of the last move.
- An emission recorded by `signal_trace_start` has no stack; watch the signal
  to get one.
- QML's stack is left out while a JavaScript exception is on its way to its
  `catch`, since asking for it then would swallow the exception.
- It costs a few microseconds for each event, and some hundred the first time an
  event comes from a new place. `SONDE_STACK_SAMPLES=off`, or
  `server.setStackSampling(Sonde::StackSampling::Off)`, turns it off, with the
  stalls' samples.
- Platforms: Linux, macOS, and Windows on x64.

## Who closed that window?

Each window that is shown, hidden or deleted is an event from the `windows`
source, with the code that did it (design
[0151](../design/0151-who-closed-that-window.md)). It is always on, so you can
ask after the menu has gone:

```bash
sonde event_read '{"sources": ["windows"]}'
```

The messages of its events in the widgets example, once its File menu was opened with
a click and closed with Escape:

```
@0x... QMainWindow#mainWindow "Sonde Widgets Demo" shown; by main (sonde-widgets-demo)
@0x... QMenu shown; through QMenuBar::mousePressEvent()
@0x... QMenu hidden; through QMenu::keyPressEvent()
```

- **`; by`** names the application's function, as for
  [other events](#which-code-did-it).
- **`; through`** names a function of Qt's, when none of the application's was
  involved. For a menu it tells Escape (`QMenu::keyPressEvent()`) from a click on
  an entry (`mouseReleaseEvent()`) and a press outside (`mousePressEvent()`).
  On Windows, Qt's functions have no names here. You still get the handler of a click or a
  key press, but nothing for, say, a timer of Qt's.
- Neither means that nothing on the stack says why: a queued call from the event
  loop, say.

`"stacks": true` gives the whole call stack here too. Menus, dialogs, popups and
main windows are covered, of Qt Widgets and Qt Quick. Tooltips aren't, nor is a
window that is minimised.

**For the widgets inside a window,** watch `visibility`. It isn't a signal,
but `signal_watch` takes it for a widget or a window, and records each widget at
or below it that is itself shown, hidden or deleted, until `signal_unwatch`.
Widgets that are created later are covered too:

```bash
sonde signal_watch '{"object": "mainWindow", "signal": "visibility"}'
```

What to know:
- Hiding a panel is one event, for the panel, not one for each widget in it.
- A deletion is reported if the widget was visible until then, and only for the
  outermost one: a window goes with everything in it. One that was hidden first
  has its event already. For any other deletion, watch the signal `destroyed`.
- After `deleteLater()`, the event says "deleted from the event loop". The code
  that called `deleteLater()` isn't on the stack any more.
- A widget in something hidden says so: "hidden (what it is in is hidden)".
- An object with a real signal called `visibility` has that one watched.
- Qt Quick's own menus, dialogs and popups are usually items inside their window,
  not windows, so they have no such events. Watch their signals instead:
  `signal_watch` on a popup's `aboutToHide` or `visibleChanged` names the code,
  QML's too.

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
  [0086](../design/0086-traces-in-the-order-signals-began.md)). A signal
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
  [0095](../design/0095-qml-inside-its-signal.md)): what an `onClicked:`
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
long it took (design [0103](../design/0103-slots-in-signal-traces.md)). Each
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
  member function of Player::Stage", [0113](../design/0113-naming-a-member-function-slot.md));
  on Linux, where a function's name is often not exported, a module and an
  offset, as stack samples give.
- **Across threads.** What a queued slot emits is followed, even when its
  object isn't traced, up to 3 queued hops from a traced signal, and up to
  200 such records a trace; the rest are counted. A followed signal's row
  has no `connected` or `unseen`: Sonde counts a signal's connections only
  where it is connected to it itself, which is what makes counting safe
  while other threads connect and emit ([0107](../design/0107-counting-connections-safely.md)).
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
([0154](../design/0154-which-action-a-shortcut-triggers.md)). In an editor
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

## The application log and other events

`installStandardTools()` adds a `LogEventSource`, which captures everything
written with `qDebug()`, `qInfo()`, `qWarning()`, `qCritical()` and the
categorized versions (`qCDebug(lcNetwork)` and so on). Your console output is
not affected: messages are still passed to the previous handler.

Each message's level is its Qt type: `qDebug()` is "debug", `qInfo()`
"info", `qWarning()` "warning", `qCritical()` "error" and `qFatal()`
"critical". So filter on "error" to see `qCritical()` messages.

Each event has the file, line and function that logged it, when Qt keeps them.
Qt drops them where `QT_NO_DEBUG` is defined, and its CMake package defines that
for every configuration but `Debug`, a build without a `CMAKE_BUILD_TYPE`
included. To keep them there, define `QT_MESSAGELOGCONTEXT`:
`target_compile_definitions(myapp PRIVATE QT_MESSAGELOGCONTEXT)`.

Which messages are captured follows the normal Qt logging rules. If a category
is disabled, for example with `QT_LOGGING_RULES="myapp.net.debug=false"`, its
messages never reach Sonde either.

The exception is a category Sonde turns on for itself, with
`LogEventSource::captureCategory("some.category", QtInfoMsg)`: its messages
become events, but reach your console only at the levels your own rules
enable. `installQuickIntegration()` does this for `qt.qml.binding.removal`
(bindings broken by assignments; see `qml_binding`).

Every event is stored in a buffer (the newest 5000 by default; change this
with `setEventBufferCapacity()`) and made available in four ways:

- the `event_read` and `event_wait` tools, which are what agents normally use.
  Before acting, `event_read {"limit": 0}` gives the buffer's `lastSequence` and no
  events; after acting, `event_wait` with that as `sinceSequence` waits for what the
  action caused. What a call logged on the main thread before it returned is in the
  buffer by the time its reply arrives, with a server thread too, so an `event_read`
  straight after finds it ([0110](../design/0110-a-calls-log-before-its-reply.md)).
- MCP log notifications (`notifications/message`), which clients may show.
  Clients that never set a level receive `info` and above. MCP 2026-07-28
  deprecates them, so its clients get none.
- MCP's Events extension (`events/list`, `events/poll`, `events/stream`), for
  MCP 2026-07-28 clients ([the Events extension](reference.md#the-events-extension)).
- a resource per source, e.g. `events://log`, which clients can subscribe to

`installStandardTools()` also adds a `stalls` source. It reports each time
the main thread was blocked for more than 250 ms, once it is running again,
for example "The main thread was blocked for about 1840 ms". While it is
blocked, Sonde can't answer either, so these events are the record that the
UI froze, and for how long. A process paused in a debugger, or a laptop that
went to sleep, shows up as a stall too.

**Blocked, or only delayed.** The system may also hold back the timers of
an application that is waiting for events, on purpose: App Nap on macOS,
timer coalescing elsewhere, mostly while it is in the background. Then
nothing blocked the main thread. The stack samples (below) tell the two
apart (design [0080](../design/0080-what-a-stall-was.md)):
- A sample in the application's code, or Qt's, means a block: `warning`,
  "The main thread was blocked for about 1840 ms", in the background too.
- If every sample shows the thread waiting in its event loop, it was a
  delay: `info`, "The main thread waited about 1840 ms for its timers ...
  nothing blocked it", with `"delayed": true`. A sample taken in the
  stall's last 100 ms doesn't count as waiting, since a block that ends
  goes back to the event loop just before the stall is seen to end.
- With no sample to go by (sampling off, a stall too short for one, or
  frames without names), a stall in the background is `info`, with a note
  that it may not be a real block, and in the foreground `warning`.

The data has `"background": true` when the application was in the
background, whichever it was. Use `StallEventSource` from
`<sonde/stalleventsource.h>` on its own for another threshold, and
`setBackgroundCheck()` to decide what "background" means; it decides only
when the samples can't.

A stall's event comes once it is over, so it can come after actions that
started later. Its data says when it began, `beganAt`, in the same clock and
format as the event's `timestamp`: to count only the stalls during your own
actions, compare that with when they started, as
[stress.js](../../examples/repro-scripts/stress.js) does.

### A stall inside Sonde's own call

When the main thread was blocked inside one of Sonde's own calls, the
event names it (design [0116](../design/0116-the-call-a-stall-was-in.md)).
Its data has `insideCalls`, and its message a line for each:

```
The main thread was blocked for about 13600 ms; ...
Inside Sonde's `state_snapshot` call (started 20 ms into it, ran 13.7 s).
```

- **Each entry** has `call` (the tool's name, or "reading" and a resource's
  URI), `startedMs` (from the stall's start; negative if the call started
  first) and `ranMs` (how long its handler ran).
- **Every call the thread was in** is named, outermost first: an input tool
  that waits in a nested event loop, and a call that loop ran.
- **While it lasts,** the ongoing event names the calls running then,
  without `ranMs` ("still running").
- **It doesn't say whose code blocked.** A call such as `ui_click` runs the
  application's slots: the stack samples say where the time went.
- **`calls`** is something else: calls Sonde answered early, after 30 s,
  that finished afterwards (design
  [0058](../design/0058-a-call-that-blocks-the-main-thread.md)).

### Where the main thread was: stack samples

A stall event also says *where* the main thread was, not only that it was
blocked (design [0016](../design/0016-main-thread-stack-samples.md)). While
the server listens, a small thread of Sonde's watches the `stalls` source's
tick. Once the main thread has been blocked past the threshold, it takes a
sample of the main thread's call stack, then one a second while the block
lasts, up to 10. A block that starts soon after another, in the second
before that one's next sample, is sampled at its own threshold too (design
[0190](../design/0190-a-stall-soon-after-another-is-sampled.md)). The event
carries them:

```
warning stalls: The main thread was blocked for about 1840 ms; 3 stack sample(s):
  at 310-1610 ms (3 samples):
    QBasicMutex::lockInternal()  (QtCore)
    Exporter::waitForLock(…)  (myapp)
    ExportDialog::accept()  (myapp)
    ... 14 more frame(s), down to start  (dyld)
```

Samples in a row with the same frames are one entry: the thread was stuck
there. In the JSON that entry has `"repeats": 3` and `"lastAtMs"`, the time of
the last of them (design [0085](../design/0085-folding-qt-and-sonde-frames.md)).
A sample of the thread waiting in its event loop is one line, `at 310 ms:
waiting in the event loop`, and has `"idle": "event loop"` in the JSON.
Samples that differ mean it was busy, and show where the time went. They often
differ only at the top, so the frames that a sample has in common with the one
before are one entry, `... 56 frames as before` in the text and `{"folded": 56,
"asBefore": true}` in the JSON; an earlier sample has them (design
[0149](../design/0149-smaller-stall-replies.md)). The text
shows the top 20 frames of each sample with their parameter lists elided;
the event's JSON (`toJson()`, the `events://` resources) has the full names, and for each module its path, load
address and build ID.

**Short, where you didn't ask for the stacks.** An input that caused a stall
lists it as one line, with the `event_read` call that gives its stacks.
`app_status` has the stacks of one stall (design
[0152](../design/0152-a-stall-in-fewer-frames.md)), in its data only: the one
in progress, in `currentStall`, where its text gives the main thread's place
in a line, or else the newest in `recentStalls`. Each
other entry has the stall's number, time, length and calls, and its message the
`event_read` call that gives its stacks.

**Library frames are folded** (design
[0047](../design/0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md)).
Of those above the application's own function, two are kept: the top frame,
which is where the thread was, and the one that the application called, such
as `QString::toLower()`. If the application's function isn't among the top 16
frames, as in a `QWidget::grab()` of a large widget, the top 5 are kept beside
the one it called. If Qt does the work by itself, such as painting, there is
no such function, and the top 5 are kept. Of the others, each run of two or
more frames in Qt, in the system's libraries or in the C++ standard library
(such as the `std::_Bind` wrappers that a `std::function` adds) becomes one
line, `... 8 frames in libQt6Core.so.6, libc.so.6`. So does Qt's own code
compiled into the application, such as `QtPrivate::` functions and members of
Qt's class templates (`QList<QString>::`) and of classes such as `QString`,
and Sonde's own frames, from the tool call that caused the stall, for example
(design [0085](../design/0085-folding-qt-and-sonde-frames.md)). In the JSON it
is one entry, `{"folded": 8, "modules": [...]}`, in place of the frames. The
application's own frames, and the bottom frame, are all kept.

A library that you built and installed among the system's, such as a framework
in `/usr/lib64`, isn't folded: on Linux, one that still has its symbol table is
taken for yours, since distributions strip theirs, and has `"own": true` in
`modules`. Strip it, and its frames are folded as the system's are.

**Names.** A frame is named only when the name can't be wrong; otherwise it
shows as module and offset, such as `myapp+0x3d40`:
- **macOS** names every function, the application's own static ones
  included. Where the linker merged identical functions into one, the name
  is one of them.
- **Linux** names exported functions, and those in the symbol table of the
  module's own file, which any build that isn't stripped has, with or without
  debug information. The file must be the one that was loaded: after a rebuild,
  or in a stripped binary, the application's frames that aren't exported are
  module and offset.
- **Windows** names frames from the PDBs it finds beside the modules, with
  file and line; a module without one is module and offset. Samples are
  taken on x64 only, not on arm64. Qt's PDBs come
  with its debug information, which the installer leaves out by default.

`sonde symbolize` names the rest, with `addr2line` (or `llvm-symbolizer`) on
Linux and `atos` on macOS, with file and line. With no argument it takes the
stall in progress and the last three stalls, or with `--last` only the stall in
progress, or else the newest; given a file (or
`-` for standard input), it reads stall events as JSON, or the record a crash
left beside the local socket
([the application crashed](agent-loop.md#the-application-crashed)). It first checks each
module's build ID against the file: if the application was rebuilt since,
it says so and leaves those frames unnamed rather than guess. It also leaves
unnamed the frames of a stripped library (one without a full symbol table,
such as most Linux distributions' Qt) that it can't name with a source line:
the only name it could give is the nearest exported function, often the
wrong one. Install the library's debug symbols to name them. The library frames
that it could name are then folded like the others; `--json` has every one.

**A closer look at an expected freeze.** Before an action you expect to
freeze the application, call `app_stall_arm`. For the next 10 seconds
(`forMs`), every stall from 100 ms on is sampled every 100 ms, up to 50
samples each; then the defaults apply again. Then act, and `event_wait` on
`stalls`. Short stalls on the way, such as the click's own, are reported
too, so look for the longest stall reported.

```bash
sonde app_stall_arm
sonde input_click '{"object": "exportButton"}'
sonde event_wait '{"sources": ["stalls"]}'
```

### A stall that lasts, and every thread

A stall's event comes when it ends, so one that never ends would give none.
Once a stall has lasted 2 s, the `stalls` source also reports it while it
lasts, with the main thread's samples so far and one stack of **every
other thread** (design
[0061](../design/0061-stalls-while-they-last-and-every-thread.md)): what the
other half of a deadlock is waiting on.

```text
warning stalls: The main thread has been blocked for 2.0 s, and still is; 2 stack sample(s) so far:
  at 272 ms:
    QSemaphore::tryAcquire(…)  (QtCore)
    Player::Supervisor::stallWithPool(…)  (stream-player)
    ...
Other threads, at 2.0 s:
  Thread (pooled) (thread 26547725):
    QBasicMutex::lockInternal()  (QtCore)
    Player::Supervisor::stallWithPool(int)::$_0::operator()() const  (stream-player)
    ...
  3 thread(s) idle in their event loop: sonde-io, s1-audio-queue, s1-video-buffer
  2 thread(s) of the system's own: thread 26544187, thread 26544188
```

- **Threads are named** as the system knows them; a `QThread` gets its
  `objectName`. A thread idle in its event loop or in a thread pool, or with
  only the system's own frames, is folded into a line. So is one waiting with
  none of the application's code on its stack, "waiting in Qt's or the
  system's code": a thread pool's thread waiting for a task where Qt's release
  build doesn't name `QThreadPoolThread::run`, or Qt's thread reading the X
  server. A thread with a frame of the application's is listed in full, even
  when it waits: it may be what the main thread waits for.
- **The event's data** has every thread (`data.threads`), and `ongoing: true`.
  A thread folded as idle has its `id`, `name` and `idle` but not its frames,
  which are the same each time; `event_read` with `"stacks": "full"` gives
  them (design
  [0200](../design/0200-the-other-threads-of-a-stall-in-fewer-bytes.md)).
- **Reading it while it lasts** needs WorkerThread mode (`SONDE_THREADED=1`),
  since only then does Sonde answer while the main thread is blocked: wait on
  it with `event_wait` on `stalls`. `app_status` has the same threads in
  `currentStall`, and its text says in a line where the main thread is. The
  answer to a call that has blocked the main thread for 30 s shows them as text. In
  ServerThread mode the event comes once the thread runs again, before the
  one that ends the stall.
- **The event that ends it** follows as before, with `reportedAt`: when the
  stall was reported while it lasted.
- **Its time is the moment the threads were captured.** Naming their frames
  comes after, and can take longer than the rest of the stall; the event still
  comes, before the one that ends it, and its `blockedMs` and "and still is"
  are of the capture (design
  [0172](../design/0172-an-ongoing-stall-decided-when-sampled.md)).
- **A delay that lasts** (every sample so far waiting in the event loop) is
  reported at `info`, "The main thread has waited 2.0 s for its timers, and
  still does", with `"delayed": true`.
- **Sooner or later:** `app_stall_arm`'s `ongoingAfterMs`, or
  `StallEventSource::setOngoingAfter()` (0 never).
- **Limits:** at most 64 threads, 64 frames each, 50 ms each. A thread that
  doesn't answer in time is listed as not sampled, in a line for each reason.
  On Linux, a thread that blocks Sonde's signal is listed at once, "as it
  blocks the signal", without the wait: Mesa's threads do, so an application
  that draws with Mesa has a dozen or more (design
  [0173](../design/0173-threads-that-block-the-signal.md)). So, under ThreadSanitizer on Linux, is a thread waiting on a
  lock: TSan holds the signal back until the thread wakes. A thread TSan gives
  the signal late has a sample from that later moment, with TSan's own frames
  at its top.
- **Folding needs names:** a thread is folded as idle when its event
  dispatcher's frame is named. On Windows that takes Qt's PDBs; without them
  an idle thread is listed in full.

**What it costs, and turning it off.** Nothing is sampled while the main
thread responds, nor while the server isn't listening. On macOS and Windows
the main thread is suspended for a few microseconds, and can't tell. On
Linux a sample is taken by a signal, `SIGURG`, which a debugger such as gdb
passes through without stopping (design
[0135](../design/0135-stack-samples-a-debugger-lets-through.md)): a blocking
call that the kernel doesn't restart, such as `poll()` or `nanosleep()`,
returns early with `EINTR`. Qt's own waits retry; code that doesn't would see
an error. If the application handles `SIGURG` itself, Sonde leaves it alone
and uses `SIGRTMIN + 3`, which gdb stops on until told
`handle SIG37 nostop noprint pass` (37 is the usual number; `app_status` says
which it is). If the application handles both, Sonde samples nothing.
`SONDE_STACK_SAMPLES_SIGNAL` names another signal, and then only that one is
tried. To turn samples
off, set `SONDE_STACK_SAMPLES=off`, or call
`server.setStackSampling(Sonde::StackSampling::Off)` in the application.
`app_status` says whether samples are on, and why not if they're off.

On Linux, on x86_64 and arm64, the signal handler only copies the thread's
registers and its stack, at most 1 MiB of it, and Sonde unwinds the copy once
the thread runs again, with the unwind tables of each module. The handler calls
no unwinder, so it is safe even while the thread registers unwind information
at run time, as Mesa's software OpenGL (llvmpipe) does for each shader it
compiles. Code with no unwind tables, such as what Qt's QML JIT compiles, is
followed by its frame pointer, so a sample goes on past JavaScript into the C++
that called it.

The copy is made with the `process_vm_readv()` system call. Where a sandbox
forbids it, and on other processors, the handler reads the stack with
`backtrace()`, which isn't guaranteed to be safe there: it can get stuck if
the signal comes while the thread registers unwind information.
If a handler ever gets stuck, Sonde stops waiting for it a tenth of a second
after its usual timeout, and takes no more samples until the application
restarts. `app_status` then says so.

On Windows the sampler suspends the thread only long enough to copy its
registers and stack, at most 1 MiB of it, and unwinds the copy once the
thread runs again. A stack deeper than that gives the frames that fit, which
are almost always more than the 64 a sample keeps. Sonde names frames with a
DbgHelp session of its own, apart from any the application has. DbgHelp's
functions aren't thread-safe, though, so an application that calls DbgHelp on
another thread while Sonde names frames can still clash with it. Crash
reporters usually do so only while the process crashes.

The stacks of the other threads are taken once per stall that lasts 2 s:
each is suspended for a moment on macOS and Windows, and on Linux gets the
signal once, with the same effect on its blocking calls, in threads that
weren't stalled at all. To keep sampling to the main thread, set
`SONDE_STACK_SAMPLES=main`, or call
`server.setStackSampling(Sonde::StackSampling::MainThread)`.

### A stall on purpose: `app_freeze`

To see what the application does while its window hangs, `app_freeze` blocks
the main thread for a given time (design
[0063](../design/0063-a-stall-on-purpose.md)). It answers first, then blocks,
so the agent can act during the freeze: click, type, or watch what piles up.
From stream-player, in the default threading mode:

```text
$ sonde app_freeze '{"ms": 2500}'
Freezing the main thread for 2500 ms, from now. Calls that need it wait for it; in ServerThread mode, nothing answers meanwhile. The stalls event that follows says cause app_freeze.
```

The messages of the `stalls` events that follow:

```text
app_freeze: The main thread has been blocked for 2.0 s, and still is; 2 stack sample(s) so far:
  ...
app_freeze: The main thread was blocked for about 2416 ms (reported while it lasted, at 2.0 s); 2 stack sample(s):
  at 857 ms:
    __semwait_signal  (libsystem_kernel.dylib)
    nanosleep  (libsystem_c.dylib)
    std::__1::this_thread::sleep_for(…)  (libc++.1.dylib)
    ...
```

- **`ms`** is from 1 to 60,000. The thread waits, as on a lock; it doesn't use
  a CPU. There is no way to end it early.
- **The `stalls` events it causes** start with "app_freeze:" and have
  `"cause": "app_freeze"` in their data; so does `app_status` while it lasts.
  The stack samples show Sonde's own frames, which the cause explains.
- **With `object`,** it freezes that object's thread instead: a thread with
  an event loop, from when the loop takes the request, or a thread that pumps
  a [port](extending.md#threads-without-an-event-loop), from its next
  `pump()`. Sonde watches only the main thread for stalls, so look for the
  effect instead: a queue that fills, a count that stops. From stream-player,
  freezing one decoder:

  ```text
  $ sonde app_freeze '{"ms": 1500, "object": "s1-video-decode.loop"}'
  Freezing thread s1-video-decode for 1500 ms, from its next pump() of its port.
  ```

  A thread that only publishes a snapshot can't be frozen: Sonde runs nothing
  there.
- **A real deadlock** needs the application's own code: `app_freeze` blocks
  one thread, and nothing else waits on it. stream-player's
  `stallWithPool(ms)` makes one with a pool thread.

## Applications with worker threads

Sonde reads and drives the application from its main thread. Objects that
live on other threads are seen when the application names them (design
[0059](../design/0059-objects-on-worker-threads.md)):

- **Finding them:** Sonde finds only objects that hang off the main thread's
  tree. An application hands it its worker objects with a roots provider
  ([extending.md](extending.md#objects-on-worker-threads)). `object_tree`
  then shows each with its thread, and doesn't list what is below it:

  ```text
  @0x6000038a1200 Player::AudioQueue#s1.audio.3.queue  (thread s1-audio-queue; its children aren't listed)
  ```

  A spec finds such an object by its class and `objectName`; a
  `[property=value]` part doesn't match it, since that would read it from the
  main thread. Sonde reads the name on the object's own thread, the first time
  it sees the object, and follows it when it changes there (design
  [0119](../design/0119-names-of-other-threads-objects.md)): the first call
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
  ([extending.md](extending.md#threads-without-an-event-loop)). Without
  either, it shows only through its stack in a long stall.
- **Freezes:** `stalls` events are about the main thread. A stall that
  lasts 2 s is reported while it lasts, with every other thread's stack, so
  a worker the main thread waits on, or that waits on it, shows
  ([A stall that lasts](#a-stall-that-lasts-and-every-thread)). A worker
  stuck on its own shows only through what it stops doing.

For a thread with no event loop, or a plain `std::thread`, give a
main-thread object properties that read its state safely, such as counters
kept in atomics, and log what it does. The
[stream-player example](../../examples/stream-player/README.md), a media
pipeline on several kinds of worker thread, does all of this. Design
[0057](../design/0057-a-pipeline-with-worker-threads.md) used it in
[a field test](../field-tests/stream-player.md) of what agents need from
Sonde in such applications.
