# Changelog

What changed in each release of Sonde (called QtMcp before 0.5). The design
documents in [docs/design/](docs/design/README.md) say why.

## Unreleased

### Changed

- **A stall's other threads take fewer bytes.** In a tour run, a stall that lasted gave 38
  threads in 6.8 kB, nearly all waiting for work, and `app_status` gave them again. A
  thread waiting with none of the application's code on its stack, such as a thread
  pool's, is now folded into a line as idle, and an idle thread comes without its frames
  unless `event_read` asks with `"stacks": "full"`. `app_status` gives the stall it is in
  as a line, with its stacks in `currentStall` as before
  ([every thread](docs/guide/tools.md#a-stall-that-lasts-and-every-thread)).

- **An input's "Logged:" block says when it put a warning first.** It lists warnings and
  errors before the rest, so their numbers can be out of order, and a tour run's agent
  read that as a muddle. It now begins `Logged, warnings first:` when it moved one
  ([tools.md](docs/guide/tools.md#what-did-that-change)).
- **`model_read {"rows": 0}` gives only the count and the headers.** It read one row, with
  nothing to say so, where a tour run's agent asked for none to count them
  ([tools.md](docs/guide/tools.md#tables-lists-and-trees)).
- **The tour asks before it changes the user's items,** in the chapters that remove one
  or press "Process all", and chapter 8 has a way without "Process all". Chapter 4 waits
  for the click's own status message to go, not one left from before it
  ([the tour](examples/tour/README.md)).

## 1.34.0 (2027-01-02)

### Added

- **`sonde` names the application it reached on the default port.** With no `--url`,
  `SONDE_URL`, `SONDE_LOCAL` or `.sonde/config.json`, it calls
  `http://127.0.0.1:8765/mcp`, where another agent's application may be listening; it now
  says on standard error which application answered, with its executable and process id,
  once a session ([agent-loop.md](docs/guide/agent-loop.md#3-choose-how-the-agent-connects),
  design 0197).

### Changed

- **An input's reply counts sizes and positions rather than listing them.** A widget
  that grows changes its geometry, size, rect and size hints at once, and so do the
  widgets around it: in a large application, four in five of an input's changes, and
  "(111 more)" after most inputs. The input tools, `object_invoke` and `object_set` now
  end their list with "Sizes and positions changed in N object(s)", with the number in
  `geometryChanges`; new and gone objects of one class under one parent share a line;
  `changes` still counts every change, and `state_diff {"from": "input"}` lists them all
  ([tools.md](docs/guide/tools.md#what-did-that-change), design 0199).

### Fixed

- **`app_handover` called just after an application without Qt GUI starts runs, rather
  than being an unknown tool.** Such an application gets the tool once its thread sets up
  its turns, which may be after `sonde start` says ready; a call before then now waits up
  to 5 seconds for it, and is refused, saying why, if it doesn't come
  ([without-qt.md](docs/guide/without-qt.md#input-for-a-window-you-draw-sondesurface), design 0198).

- **The stream-player example plays on after its network thread stalls.** Its simulated
  sender stamped each packet by counting timer ticks, and a `QTimer` doesn't fire the ticks
  it missed while its thread was busy, so each stall moved every later capture time back
  for good. Once stalls added up to more than the stages allow a packet to be late, as on
  a loaded machine under ThreadSanitizer, it dropped every frame from then on. Each tick now
  sends what has been captured by then ([examples/stream-player](examples/stream-player/README.md)).

## 1.33.0 (2027-01-01)

### Added

- **`event_read` with `"stacks": "full"` gives an event's whole call stack,** Qt's frames
  included. A folded stack's first folded line gives the call that reads that one event
  unfolded ([tools.md](docs/guide/tools.md#which-code-did-it)).

- **`object_inspect` lists an object's event filters, and `app_info` the application's,**
  in the order they run, so an event that reached nothing can be traced to a filter
  that took it; Sonde's own filters are counted, not listed
  ([tools.md](docs/guide/tools.md#where-did-the-input-go)).

- **`app_info` and `sonde status` say when a modal window is waiting for an answer:**
  `modalWindow`, with the window's id, title and modality, while one is open, so an agent
  that reconnects, or restarts an application that asked whether to save, sees what is in
  the way ([tools.md](docs/guide/tools.md#where-did-the-input-go)).

- **A thread port's values may be lists and records, its methods' arguments have kinds,
  and a method may answer with rows.** A `Sonde::Value` holds a list or a record beside its
  variant, shown as JSON and set whole with `object_set`; `PortMethod::kinds` says what
  each argument takes, shown by `object_inspect` and checked before the call;
  `callForRows` answers with a table; `readOnly` marks a method that changes nothing; and
  `addSurface()` returns a `SurfaceId` for `removeSurface()`
  ([extending.md](docs/guide/extending.md#removing-tables-and-methods)).

- **`sonde start` and `sonde endpoint` warn of a local name too long for some
  checkouts.** A `"local"` name with `{instance}` that fits with this checkout's key but
  would be too long for a socket's path with the longest gets a warning on stderr, with
  how many characters to cut
  ([agent-loop.md](docs/guide/agent-loop.md#several-checkouts)).

- **`input_click` holds a mouse button down across calls** with `"hold": true`, and lets
  go of it with `"release": true`, where the pointer is or at a point, in a Qt window and
  on a surface. While it is held, moves carry it, and in a Qt window go to the window it
  was pressed in, as with a real mouse; replies end with `Buttons still held`,
  `window_list` lists it, and a click of the same button is refused; `sonde run` lets go
  of it at the end of a script. A recording of a surface makes a press held still for
  250 ms or more a hold and a release
  ([tools.md](docs/guide/tools.md#driving-the-application),
  [without-qt.md](docs/guide/without-qt.md#recording-what-the-user-does-and-taking-turns),
  design 0185).

- **`ThreadPort::takeControl()`** lets the user of an application that draws its own
  window take control in the agent's turn, with a button of the application's own, as
  the Qt hand-over panel's "Take back" does. The agent's acting tools wait until
  `handBack()`, the handover function is called with `PortHandover::tookControl` set, and
  the `handover` event says the user took control back
  ([without-qt.md](docs/guide/without-qt.md#recording-what-the-user-does-and-taking-turns),
  design 0186). From Mote's list.

- **A port object names the values that can be set,** in `PortObject::settable`:
  `object_inspect` marks the others "(read-only)", and `object_set` refuses them, naming
  those it can set. A write function that throws gives its reason, which `object_set`
  says as the reason it couldn't set the value
  ([extending.md](docs/guide/extending.md#threads-without-an-event-loop), design 0187).
  From Mote's list.

- **`sonde marks` takes the name of one of the project's applications,** as `--app`
  names it: `sonde marks sandbox roguelike --legs ...` reads both, labelled by their names
  ([without-qt.md](docs/guide/without-qt.md#timing-a-round-trip-sonde-marks),
  design 0188). From Mote's list.

### Fixed

- **`object_invoke` shows the value a method returns as a `QVariant`,** such as
  `inputMethodQuery()`'s, rather than the variant's debug text,
  `"QVariant(QString, \"…\")"` ([tools.md](docs/guide/tools.md)).

- **A cut return value of `object_invoke` can be read whole.** Its note said calling the
  method again read the rest, which it didn't: each call gave the same first part. The
  value is now kept, the last 32 of the application, and the note gives the `object_inspect` call
  that reads on, a part at a time
  ([tools.md](docs/guide/tools.md#reading-a-long-value-a-part-at-a-time)).

- **A port method's progress always increases.** A request that ran near
  `blockedCallTimeout` could send the same progress twice on Windows, where a timer may
  fire a millisecond early; MCP requires each progress notification to be larger than the
  last ([extending.md](docs/guide/extending.md#threads-without-an-event-loop)).

- **`input_click` on an action in a closed menu says which entries open it.** Its error
  said "or click through its menu" and no more; it now names each entry to click, from the
  menu bar down, by id
  ([tools.md](docs/guide/tools.md#menus-toolbars-and-shortcuts)).

- **A stall soon after another has its stack samples.** Once the sampler had sampled a
  stall, it slept a second until its next sample was due, and a stall that began and
  ended in that second had none, so its event couldn't say whether something blocked the
  main thread: the second click on a slow button, say. The sampler now notices a new
  stall within a tick, and samples it at its threshold
  ([tools.md](docs/guide/tools.md#where-the-main-thread-was-stack-samples), design 0190).

- **A stall an input caused is in that input's reply.** A stall's event comes on the
  stalls source's next tick once its stack samples are named, which was often after the
  reply, and the next input's reply left it out as over before it began: in a Debug build
  on macOS, a click that blocked for 400 ms had no stall in its `Logged:` block 35 times
  in 40. The input tools, the surface inputs, `object_set` and `object_invoke` now wait
  for such an event, 200 ms at most, and when it still hasn't come say that it is on its
  way, with the `event_wait` arguments that find it
  ([tools.md](docs/guide/tools.md#what-did-that-change), design 0189).

- **An application that draws its own window is told when its user hands back:** the
  function `setHandover()` gave is called with the agent's turn, as the guide said it
  was at each change of turn
  ([without-qt.md](docs/guide/without-qt.md#recording-what-the-user-does-and-taking-turns)).
  From Mote's list.

- **The hand-over panel's heading says whose turn it is** while it records, "Your turn",
  rather than "Show me (recording)"; its light and a line under the message say that it
  records ([tools.md](docs/guide/tools.md#taking-turns-with-the-user)). From Mote's list.

- **The guide's SDL example maps `Left Alt` and `Left GUI` itself,** as SDL names them
  `Left Option` and `Left Command` on macOS, so `Alt` and `Meta` chords reach a game
  there ([without-qt.md](docs/guide/without-qt.md#input-for-a-window-you-draw-sondesurface)).
  From Mote's list.

- **The stress-test example no longer mistakes a busy machine for a slowdown:**
  `stress.js repeat` compares the fastest round of the last fifth with the first, not the
  median, so other work on the machine doesn't fail it, and a list that grows still does
  ([repro-scripts.md](docs/guide/repro-scripts.md#stress-testing-the-ui)).

### Documentation

- **For an application without Qt:** for-agents.md has the steps for `Sonde::Embedded`
  and a skill of the application's own; without-qt.md says when a window wants a space
  rather than a second surface, and what a hand-over of the application's own shows and
  leaves out of a recording; `callForValues` is for any method that gives more than one
  value ([for-agents.md](docs/guide/for-agents.md#an-application-without-qt),
  [without-qt.md](docs/guide/without-qt.md#recording-what-the-user-does-and-taking-turns)).

- **How to design what a port shows:** which objects to make, what is a value and what a
  method, names, records, ids, refusals, which values can be set, and holding a loop's
  clock, from a case study of
  an agent-designed game engine's interface
  ([extending.md](docs/guide/extending.md#designing-what-a-port-shows),
  [docs/research/mote-port-interface-2027-01.md](docs/research/mote-port-interface-2027-01.md)).

## 1.32.0 (2026-12-31)

### Added

- **`sonde record`, "show me" and `app_handover` work in a window the application draws
  itself,** without Qt GUI: the application reports its user's input with
  `ThreadPort::reportInput()`, and the steps are the surface's input tools' calls, on its
  places or at its pixels; `setHandover()` gives the application `app_handover`, which it
  shows in its own UI, `handBack()` ends the user's turn, and `setHandover({})` stops
  showing turns. A key or gamepad button held is a hold and a release, with the wait
  between kept, and a stick's movement is its turns and rests (design 0184)
  ([without-qt.md](docs/guide/without-qt.md#recording-what-the-user-does-and-taking-turns),
  design 0183). From Mote's list.

- **`window_screenshot` takes a region:** `x`, `y`, `width` and `height`, or `object` with a
  `margin` around it, in a Qt application and on a surface, where the rectangle may be in a
  `space` and the object is a place. A region is taken at the device pixels, so a small one
  shows its detail ([tools.md](docs/guide/tools.md#coordinates-and-screenshots),
  [without-qt.md](docs/guide/without-qt.md#seeing-it-and-when-it-happened), design 0182).
  From Mote's list.

- **A port object, a method, a surface and a space can say what they are for,** in an
  optional `description`: `object_inspect` shows an object's and its methods', and
  `window_list` a surface's and its spaces', so an agent knows what an object holds or what
  a logical pixel stands for ([extending.md](docs/guide/extending.md#removing-tables-and-methods),
  [without-qt.md](docs/guide/without-qt.md#aiming-in-the-games-own-terms), design 0181).
  From Mote's list.

- **`object_invoke` gives the method's value as data,** `value` in its structured content, so
  a repro script reads `object_invoke({...}).value` rather than parsing the text; a value
  longer than 200 characters is only there, and the text says how long it is
  ([tools.md](docs/guide/tools.md#a-methods-value-as-data), design 0180). From Mote's list.

- **`sonde settle`, and `state_wait`'s `"still": true`, wait in place of `sleep` after input
  sent from elsewhere** (xdotool, a test script): until the application has handled it and
  nothing scrolls, by the input tools' rule, and say what input arrived and which object it
  went to ([tools.md](docs/guide/tools.md#after-input-from-elsewhere-sonde-settle), design
  0179). The skill and the server's instructions name it. Agents that drove an application
  with xdotool slept before every look, as no wait they had needed nothing to name. The
  tool list's budget rises by 200 bytes, to 24,200, for the two arguments.

- **`object_invoke` with `"timed": true` says how long the method ran,** measured in the
  application around the call, without the wait for its thread: "Invoked run -> "1" in
  48.2 ms", and `durationMs` in the structured content
  ([tools.md](docs/guide/tools.md#how-long-a-method-took), design 0178). From Mote, which
  had to time its Lua from outside, with `sonde`'s own start in each number. The tool's
  description is shorter, to keep the tool list within its budget.

- **A port's methods of one name are overloads,** chosen by the names given, or by how
  many are given in order, as a Qt method's are, so an argument can be left out: Mote's
  `clear()` and `clear(chunks_x, chunks_y)`. Two that can't be told apart are warned about
  when the object is added, and refused at the call; before, the second was silently
  never called
  ([extending.md](docs/guide/extending.md#removing-tables-and-methods), design 0177).

### Fixed

- **A surface's `input_keys` or `input_gamepad` with nothing to send, such as a release with
  nothing held, answers at once,** where it took 10 seconds; so did the end of every
  `sonde run` script that held keys on a surface and let them go
  ([without-qt.md](docs/guide/without-qt.md#input-for-a-window-you-draw-sondesurface)).

- **`sonde-bridge` says nothing listens yet at a socket file an application left behind,**
  "a socket file is there, but nothing accepts on it", rather than Qt's "Connection
  refused", which read as if something were broken. It waited either way, until the
  application came back ([containers.md](docs/guide/containers.md)).

- **`sonde run` in a build without scripting says why it isn't there,** that the CMake option
  `SONDE_BUILD_SCRIPTING` was off, rather than that there is no such command; `sonde types`
  warns of it too ([repro-scripts.md](docs/guide/repro-scripts.md)). From Mote's list.

- **An input to a window in the background no longer lists `isActiveWindow true ->
  false`.** The keyboard tools make such a window active inside Qt for the call, and the
  reply read what changed after giving that back, so almost every reply said the window
  went inactive, in each object of it. It is now read before
  ([tools.md](docs/guide/tools.md#what-did-that-change)). Found in tour run 15.
- **`window_list` says that the input tools take a surface as `window`.** It listed
  "Surfaces, which input_* aim at", so Mote tried `"surface": "window"`, which no input
  tool takes ([without-qt.md](docs/guide/without-qt.md#aiming-in-the-games-own-terms)).
- **The SDL gamepad example lets presses through while the game is in the background.**
  SDL drops a gamepad's presses while none of the program's windows has the keyboard, so
  the example now sets `SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS` while Sonde's gamepad
  is plugged in ([without-qt.md](docs/guide/without-qt.md#a-gamepad)). Found by Mote.

## 1.31.0 (2026-12-30)

### Added

- **`sonde start -- ARGS` gives the application arguments for one start.** They go after
  `"run"`'s, for that start only; `restart` takes them too, and a repro script's
  `start({ args, build })`. `sonde start` prints the command it started, and `sonde status`
  says what the running copy was started with
  ([agent-loop.md](docs/guide/agent-loop.md#2-describe-the-application-to-sonde)).
- **A gamepad for a surface: `input_gamepad`.** A `Sonde::Surface` that sets `gamepads`
  gets five new kinds of `InputEvent` (a gamepad added and removed, a button down and up,
  an axis's value), and the tool that sends them: buttons by position (`south`,
  `left_shoulder`), sticks and triggers by value, one event a pump, held across calls with
  `hold` as `input_keys` holds keys, and plugged in at the first use. The guide's SDL
  example turns them into a virtual gamepad of SDL's own, so the game sees real gamepad
  events and state ([without-qt.md](docs/guide/without-qt.md#a-gamepad)).

### Fixed

- **A surface input's "Changed" now includes the last event's effect.** What an input
  changed in the port's objects was read in the same pump as its last event, before a game
  that polls its events after `pump()` had handled it, so a release or an axis's new value
  was missing. It is now read in the next pump, or left out if the thread doesn't pump
  again within the time limit
  ([without-qt.md](docs/guide/without-qt.md#seeing-it-and-when-it-happened)).

- **A slow port method is no longer reported as failed after 5 s.** A request that a
  thread port had started, such as `object_invoke` of a method that steps a simulation
  600 ticks, failed after 5 s though it went on and finished. Now the 5 s
  (`guiResponseTimeout`) are only for the thread to start the request; once started, it
  may run for `blockedCallTimeout` (30 s), with a progress notification every 5 s to a
  client that asked for progress. Past that, the call is answered with an error that says
  the request goes on and is not to be repeated. A call that waits behind a running
  request names it
  ([extending.md](docs/guide/extending.md#threads-without-an-event-loop)).

## 1.30.2 (2026-12-29)

### Fixed

- **The guide shows how Sonde's clicks reach Dear ImGui.** ImGui's SDL3 backend puts the
  real cursor's place in each frame while the real mouse is outside the window, so a click
  from Sonde landed there. The guide gives ImGui Sonde's pointer again after the backend's
  frame starts
  ([without-qt.md](docs/guide/without-qt.md#input-for-a-window-you-draw-sondesurface)).

- **`object_set` says when a thread's port refused a value.** It answered only "couldn't
  set 'name'", which didn't say whether Sonde or the application had refused it
  ([extending.md](docs/guide/extending.md#threads-without-an-event-loop)).

- **The guide shows an SDL application taking `input_text`.** Its SDL example had no case
  for text, so an application built from it refused Sonde's text. It now pushes
  `SDL_EVENT_TEXT_INPUT`, and keeps each string as long as SDL needs it
  ([without-qt.md](docs/guide/without-qt.md#input-for-a-window-you-draw-sondesurface)).

- **`sonde marks` no longer gives negative times when a mark's id repeats.** An id with one
  of the `--legs` names more than once paired one pass's start with another's end; it is now
  left out, on a line that says so. A leg that ends before it starts is left out the same
  way ([without-qt.md](docs/guide/without-qt.md#timing-a-round-trip-sonde-marks)).

## 1.30.1 (2026-12-29)

### Fixed

- **An input's `minimumSizeHint` changes come last,** with the other size hints, sizes and
  positions. A case-sensitive match left them among the values people read, ahead of a
  scroll bar's or a selection's change
  ([tools.md](docs/guide/tools.md#what-did-that-change)).

- **`layout_explain` says what set a limit a widget is held at:** its own layout, by its
  `sizeConstraint`, or the widget itself, by `setMinimumHeight()` and the like or in a `.ui`
  file ([tools.md](docs/guide/tools.md#why-is-it-that-size)).

- **A stall's other threads are sampled without waiting for those that block the signal,**
  on Linux. Each such thread cost 50 ms, and Mesa starts all of its threads that way, so in
  an application drawing with Mesa the event while a stall lasts came 1.3 s late, and a
  shorter stall got none. Such a thread is now listed at once, "as it blocks the signal"
  ([tools.md](docs/guide/tools.md#a-stall-that-lasts-and-every-thread)).

- **A stall that lasts is no longer left unreported while it lasts** when naming the other
  threads' frames takes longer than the rest of the stall, as it did twice for a 3 s deadlock
  under ThreadSanitizer. Whether it still lasts is decided when the threads are captured,
  and the event's `blockedMs` is of that moment
  ([tools.md](docs/guide/tools.md#a-stall-that-lasts-and-every-thread)).

- **A space typed after "Hand to agent" no longer takes control back.** In a Widgets
  window, the hidden button's keyboard focus went to "Take back", so the user's next space
  pressed it; Return in the reply box did the same on every platform. The panel's buttons
  now take focus only by Tab, and the focus goes back to the application's widget. A press
  handled after the user went to another application, such as one queued while the
  application was frozen, no longer takes the keyboard back from it
  ([tools.md](docs/guide/tools.md#taking-turns-with-the-user)).

## 1.30.0 (2026-12-28)

### Added

- **A `Sonde::Surface` can be for screenshots only,** such as a renderer's buffer, by
  leaving its `input` empty: `window_list` says it takes no input, the input tools refuse
  it at once, naming the surfaces that take input, and a call that names no window takes
  the one surface that does. Before, an empty `input` failed each input with "The surface
  was removed"
  ([without-qt.md](docs/guide/without-qt.md#seeing-it-and-when-it-happened)).

### Changed

- **Without `--app`, a command that uses a running copy takes the one running,** in a
  project with several applications: the default if it runs, else the only one that does,
  said on standard error. `sonde log` with none running reads the newest log. Before, they
  took the default always, so `sonde log` showed an old log of an application that wasn't
  running, and `sonde call` reached an endpoint with nothing behind it. `sonde start`, the
  bridge and the others that start one keep the default, and so do `--docker`,
  `SONDE_LOCAL` and a default run from your IDE that answers on its endpoint
  ([agent-loop.md](docs/guide/agent-loop.md#several-applications)).

### Fixed

- **An input to a `Sonde::Surface` whose input function threw fails the call,** as the
  header said it would: the error starts with the first event that threw and its reason.
  Before, the reply began "Clicked" and the call succeeded, so `sonde` exited 0. An event
  the function returns `false` for still succeeds
  ([without-qt.md](docs/guide/without-qt.md#input-for-a-window-you-draw-sondesurface)).

## 1.29.0 (2026-12-28)

### Added

- **`object_invoke` takes arguments by name,** `"args": {"min": 0, "max": 11}`, as well as
  in order, for a Qt method and a port object's, and `object_inspect` shows each method's
  parameters with their names, a port object's methods one a line
  ([tools.md](docs/guide/tools.md#arguments-by-name)).

- **`input_keys` holds keys down,** with `"hold": true`, until a later call lets go with
  `"release": true`, and a chord may have several keys, `"W+D"`: to steer a player
  character, in a Qt window or a `Sonde::Surface`. Every input tool's reply says which keys
  are still held, a held modifier is in later mouse and key events, and `sonde run` lets go
  of a script's held keys at its end
  ([tools.md](docs/guide/tools.md#driving-the-application)).

### Changed

- **A stand-in shows its own values,** a port object's, a Graphics View item's or one of
  the application's own: `object_inspect` lists them as `name = value`, without QObject's
  `objectName` or "(dynamic)", and gives a value's type in JSON's words. `state_snapshot`
  and `state_diff` compare them, reading a port's objects on its thread first: before, a
  diff missed every change to them. `object_set` doesn't write `objectName` on one, and
  `signal_watch` and `signal_trace_start` refuse one, which has no signals
  ([extending.md](docs/guide/extending.md#showing-things-that-arent-qobjects)).
- **`mark_read` and `sonde marks` no longer call marks lost that went before reading
  began,** and so no longer tell you to raise the capacity when nothing was lost. A read
  from the start says how many older marks the rings had `overwritten`; `lost` counts only
  marks that went between two reads. `SONDE_MARK_CAPACITY`, from 64 to 1048576, sets how many
  marks each thread keeps without a rebuild
  ([without-qt.md](docs/guide/without-qt.md#timing-marks)).
- **`sonde marks` and `sonde types` take `--local`, `--url` and `--docker` after their
  name,** as `sonde call` does: `sonde marks --legs a,b --local NAME` was refused. A test
  checks every command that talks to an application
  ([using.md](docs/guide/using.md#trying-it-by-hand)).

- `input_keys` no longer requires `keys` (`release` without keys lets go of all), and the
  descriptions of `input_keys`, `input_drag` and `state_wait` are shorter, to keep the tool
  list within its budget.

### Fixed

- **On macOS, `kill -SEGV` ends a busy application.** When the main thread was running its
  own code after a page fault, Sonde took the signal for a fault, wrote the crash record and
  waited for the fault to happen again, so the application ran on and the call it cut off
  was never answered. Sonde now sends the signal again on macOS, after a fault as well,
  which ends the application as it did before
  ([agent-loop.md](docs/guide/agent-loop.md#the-application-crashed)).

- **`examples/docker/Dockerfile` builds only `sonde-bridge` and two demos** by default,
  in a few minutes rather than a quarter of an hour; `--build-arg TARGETS=all
  --build-arg TESTS=ON` builds all of Sonde and runs the unit tests, as before
  ([containers.md](docs/guide/containers.md#1-build-the-container-image-with-what-sonde-needs)).

## 1.28.0 (2026-12-27)

### Added

- **`model_read` takes `"compact": true`,** which gives each cell as its display text,
  `"cells": ["Pump 3", "42"]`, rather than `{"display": "Pump 3"}`: a third to half of a
  row's JSON was the wrapping ([tools.md](docs/guide/tools.md#tables-lists-and-trees)).

- **A port method can return values,** such as a result and a reason, rather than one
  value: `PortMethod::callForValues`, beside `call`, returns `Values`, which `object_invoke`
  shows as it shows a Qt method's `QVariantMap`
  ([extending.md](docs/guide/extending.md#removing-tables-and-methods)).

- **Several applications in a project.** `.sonde/config.json` can name them under
  `"apps"`, sharing its other keys; each keeps its state in `.sonde/state/NAME/`, so they
  run side by side. `--app NAME` picks one for every command and for `sonde bridge`, and
  `sonde status` lists them all. A configuration without `"apps"` works as before
  `sonde start` refuses two applications that would listen on the same socket or port
  ([agent-loop.md](docs/guide/agent-loop.md#several-applications)).

- **The input tools for a window that an application draws without Qt GUI,** such as a
  game's SDL window. The application gives its thread port a `Sonde::Surface`: a name, a
  size, and a function that takes each event into its own input handling. `input_click`,
  `input_move`, `input_drag`, `input_scroll`, `input_keys`, `input_text` and `window_list`
  then work as in a Qt application, one event a pump of the thread, so a click's press and
  release land in different frames; `frames` holds a button or key down longer. A surface
  can name spaces to aim in, such as a game's world cells (`"space": "world"`), and places
  to aim at (`object`), which `window_list` lists. It can give its frames to
  `window_screenshot`, and its own clock, such as its frame and tick, which an input's
  reply gives at the first event and the last, with what changed in the port's objects and
  what the application logged meanwhile. A surface takes one tool's events at a time, and a
  key or button left down when a loop stops pumping is let up at its next pump
  ([Sonde::Surface](docs/guide/without-qt.md#input-for-a-window-you-draw-sondesurface),
  design 0158).

### Fixed

- **`model_read` says when a port object's rows don't match its headers** in number, such
  as "1 of the 2 rows read has 3 cell(s) for 2 headers.", rather than give an extra column
  an empty header without a word
  ([extending.md](docs/guide/extending.md#removing-tables-and-methods)).
- **`sonde start` and `sonde status` work with an application that has Sonde::Embedded or
  Sonde::Core without Sonde::Gui.** `app_info` is now in Sonde::Core, without the GUI's
  fields, so `sonde start` learns which port of `{instance}` it took, and writes the
  endpoint file that the other commands read. Before, it waited out its `readyTimeout` and
  said the application wasn't listening, and `sonde status` said it didn't answer. With an
  application built with an older Sonde, `sonde` says it has no `app_info`
  ([Sonde::Embedded](docs/guide/without-qt.md#a-server-with-no-qt-sondeembedded),
  design 0156).

## 1.27.0 (2026-12-26)

### Changed

- **A crash while the application starts is recorded,** from the moment Sonde listens: before,
  only from the event loop's first turn. The call in progress, `sonde status` and the
  application's log then say that it crashed, and where. The handlers that the application has
  of its own are called as before
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed), design 0155).

### Fixed

- **`input_drag` says what its end counts from:** `toX` and `toY` from `toObject`, or from the
  window without one, also when `x` and `y` are within `object`
  ([driving the application](docs/guide/tools.md#driving-the-application)).
- **A crash that an application's handler passes back to an earlier one is recorded.** With two
  handlers from before Sonde's, where the later puts the earlier back, as Breakpad's and Qt
  Test's do, Sonde took the fault for repaired and removed the record
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed), design 0155).

## 1.26.0 (2026-12-26)

### Added

- **Which action a shortcut would trigger now, without pressing it.** `input_keys` with
  `"dryRun": true` names the action, or the several that clash, and says of the others with
  the same shortcut whether they are enabled and where they apply
  ([which action](docs/guide/tools.md#which-action-does-a-shortcut-trigger), design 0154).

### Changed

- **A stall names the threads it couldn't sample in one line for each reason,** with numbered
  names folded ("llvmpipe-0 to llvmpipe-11"). It repeated the reason for every thread
  ([stack samples](docs/guide/tools.md#where-the-main-thread-was-stack-samples)).
- **The tour lets the user start its long freeze,** from its Tour menu, and see what became of
  their clicks. The agent hands the window over before it says what to do there, and says
  what it will change before it does ([the tour](examples/tour/README.md)).

### Fixed

- **A shortcut that several actions share isn't shown as triggered.** Qt triggers none of
  them. `input_keys` named the first as if it had been; it now says that nothing was, and names
  them all ([which action](docs/guide/tools.md#which-action-does-a-shortcut-trigger), design
  0154).
- **A crash message doesn't name `_start` as the application's function.** On Linux it did when
  the application was idle in its event loop, with only library code on its stack
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed), design 0153).

## 1.25.0 (2026-12-25)

### Added

- **The application's log says that it crashed.** Sonde writes a line on standard error, with
  the signal and the file that has the stack. `SONDE_CRASH_RECORD=0` turns it off
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed), design 0153).

### Changed

- **The call that crashes the application says so, and where.** Through `sonde-bridge` and
  from `sonde`, on Linux and macOS, its answer was only that the connection had closed. On Linux
  it names the functions, the application's own among them
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed), design 0153).
- **Stalls take less to read.** Above the application's own function, a stack sample keeps
  two library frames: where the thread was, and what the application had called. It kept the
  top five, which in a debug build are often templates of Qt's; it still does when the
  application's function is more than 16 frames down, beside the one that it called.
  `app_status` has the stacks of one stall, the one in progress or else the newest, and for
  each other recent one the `event_read` call that gives them. `sonde symbolize` still names
  them all; one older than the application's Sonde names that one stall ([stack
  samples](docs/guide/tools.md#where-the-main-thread-was-stack-samples), design 0152).
- **`sonde run` uses QuickJS 0.19.0,** which has security fixes. An installed QuickJS must be
  a 0.19 too ([repro scripts](docs/guide/repro-scripts.md)).

### Fixed

- **A crashed application whose parent hasn't collected it isn't taken for a running one,** so a
  later call says at once that it crashed
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed)).
- **`sonde symbolize` names the right functions of a crash in a library linked with lld,** on
  Linux. In a small one, whose code starts in the file's first page, it named the functions a
  page before
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed)).
- **Sonde builds with GCC 16 when optimising.** A false warning stopped the build
  ([the compilers](docs/guide/developing.md#before-you-ask-for-review)).
- **`kill -SEGV` ends the application on a Mac** with Apple silicon. With Sonde's crash record
  on, an application that was sent a fault's signal went on running, with a crash record
  beside its socket, until a second one
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed)).
- **A library of your own isn't taken for the system's on Linux.** The stack of a stall or an
  event folded the frames of every library in `/usr/lib` or `/lib64`, also one that you had
  built and installed there, such as your own framework. One that isn't stripped now has its
  functions named and kept, and an event's "by" can name one of them ([stack samples](docs/guide/tools.md#where-the-main-thread-was-stack-samples)).
- **A recorded drag starts where it began.** In `sonde record`, a bug recording and a
  "Show me" turn, a drag of something that moves with the mouse, such as a Qt Quick slider's
  handle, was recorded as starting outside it. A click on a Qt Quick button's text is
  recorded as the button's, not as `#label`, Qt's own name for the text
  ([recording a script](docs/guide/repro-scripts.md#recording-a-script-sonde-record)).

## 1.24.0 (2026-12-23)

### Added

- **Who closed that window.** Each menu, dialog, popup and main window that is shown, hidden
  or deleted is an event from the new source `windows`, always on, that names the
  application's function behind it. If only Qt's code was involved, it names what of Qt's
  decided to, such as `; through QMenu::keyPressEvent()` for Escape. An input's reply lists
  those that the application's code caused
  ([who closed that window](docs/guide/tools.md#who-closed-that-window), design 0151).
- **`signal_watch` takes `visibility`** for a widget or a window: each widget in it that is
  shown, hidden or deleted is an event, with the code behind it, including widgets created
  later ([who closed that window](docs/guide/tools.md#who-closed-that-window), design 0151).

## 1.23.0 (2026-12-23)

### Added

- **Which code did it.** A change of focus, and the emission of a watched signal, name the
  application's function that caused them, in C++ or in QML with its file and line: `; by
  Inventory::addPart(…) (parts-bin)`. `event_read` with `"stacks": true` gives the whole
  call stack, taken when the event happened, and `sonde symbolize` reads it too
  ([which code did it](docs/guide/tools.md#which-code-did-it), design 0150).

### Changed

- **On Linux, stack samples name the application's own functions** where its binary isn't
  stripped, from the file's symbol table, once its build ID is checked
  ([stack samples](docs/guide/tools.md#where-the-main-thread-was-stack-samples),
  design 0150).
- **`SONDE_STACK_SAMPLES=off` and `StackSampling::Off`** also turn off the stacks of events
  ([which code did it](docs/guide/tools.md#which-code-did-it)).

### Fixed

- **On x86-64 Linux, an application built with Clang can give whole stacks again.** Sonde's
  copy of a stack could fail there: a stall's samples then ended at code that QML's JIT had
  compiled, and a crash's record could lack its stack
  ([stack samples](docs/guide/tools.md#where-the-main-thread-was-stack-samples)).
- **`input_drag` waits for an application that is slow to start its drag.** It answered that
  a nested event loop was running, although the drop had just been made
  ([where did the input go](docs/guide/tools.md#where-did-the-input-go)).

## 1.22.0 (2026-12-23)

### Changed

- **On Linux, a crash's stack is unwound afterwards, not in the crashed application.** It
  now goes on through JavaScript that Qt's QML engine compiled, where it used to stop, and
  a call of a null function shows the caller. The signal handler only writes addresses
  down, so nothing in it can hang or fault. The record keeps no other data from the
  stack. `sonde` or `sonde-bridge` works out the frames when it first reads the record, and
  says so if a file it needs was replaced
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed),
  design 0147).
- **A stall's replies are much smaller.** The frames that a stack sample shares with the
  one before are one entry, `... 56 frames as before`. An input that caused a stall lists
  it as one line, with how to get its stacks, and `app_status` gives the recent stalls'
  stacks once, not twice
  ([stack samples](docs/guide/tools.md#where-the-main-thread-was-stack-samples),
  design 0149).
- **`sonde symbolize --last`** names the frames of the newest stall only, and the text
  folds the library frames that it could name
  ([stack samples](docs/guide/tools.md#where-the-main-thread-was-stack-samples)).
- **The guided tour** works better as a conversation: chapter 3 stands on its own,
  the user gets the slider before its binding is broken, chapter 8 waits until the user
  is watching the chart, and the last chapter checks on screen that the bug is gone
  ([the tour](examples/tour/README.md)).

### Fixed

- **Sonde no longer makes Qt log "fontInfo: item has no JS engine".** Snapshots, and the
  comparison after an input, read that property of the text inside a Qt Quick control, so
  the warning was in the application's log and in most replies
  ([driving the application](docs/guide/tools.md#driving-the-application)).
- **A point outside the window, given with an `object`, says what it counts from:** the
  object's corner. The pointer tools' descriptions say so too
  ([driving the application](docs/guide/tools.md#driving-the-application)).
- **`qml_eval` gives the id** when an expression uses an object's `objectName` in its place
  ([QML state](docs/guide/tools.md#qml-state-qml_eval)).
- **An input that changes only a status bar's message says so,** as `currentMessage`,
  where it said "Nothing changed in the window". `state_diff` and `object_inspect` give
  the message too ([driving the application](docs/guide/tools.md#driving-the-application)).
- **A click on a table's cell in a "show me" turn is listed as calls of tools,** not as
  `cell_click`, which is none. In the event's data, that step has the calls as `script`
  ([taking turns](docs/guide/tools.md#taking-turns-with-the-user)).
- **`object_inspect` with `properties` names the thread** of an object that lives on
  another one, as it does without `properties`
  ([reading several properties](docs/guide/tools.md#reading-several-properties)).
- **`layout_explain` says when a widget has no size hint,** which Qt gives as -1
  ([why is it that size?](docs/guide/tools.md#why-is-it-that-size)).

## 1.21.0 (2026-12-22)

### Added

- **`input_drag` goes on into a menu it opens.** A point of `via` after a hold, or
  the end, may name an object that isn't there yet, such as an entry of the menu the
  hold opens: Sonde looks for it when the drag reaches it, in the drag's window or one
  of its menus, popups or dialogs. If it never appears, the drag is cancelled with
  Escape rather than dropped elsewhere, and the call fails. Cancelling the
  call ends the drag too, and other pointer tools are refused while it holds
  ([driving the application](docs/guide/tools.md#driving-the-application), design 0144).
- **When the application crashed, Sonde says so.** On Linux and macOS, a fatal signal
  is written down beside the local socket, and `sonde`, `sonde status` and
  `sonde-bridge` say "The application (pid 4711) crashed: SIGSEGV, a bad memory
  access, at 10:12:39 UTC", with the crashed thread's top frames, instead of only that
  nothing listens. `sonde symbolize NAME.crash` names its frames. `sonde status` also
  shows the end of the log of a copy `sonde start` started. An application killed, or
  one that exited without closing Sonde's server, is told from one that shut down;
  `SONDE_CRASH_RECORD=0` turns the record off
  ([the application crashed](docs/guide/agent-loop.md#the-application-crashed),
  design 0139).
- **`input_drag` says whether the application started a drag, and where it was
  dropped.** The reply has "No QDrag started" for a slider or a selection, or "The
  application started a drag (QDrag); dropped on …", with whether the target accepted
  it and as which action; the structured content has `drag`. When none started, it
  says why, if Sonde's events are the reason: the press reached no object, the moves
  went to another object than the press, or not as far as the platform's drag distance;
  or else that they met all of these, so the application chose not to start one.
  A QDrag the application made with no source, which Qt ignores, is reported as one,
  with where the keyboard focus was: KDE's file views make one when their window
  isn't active (design 0140). Its description now says that such a drag is carried to the end
  and released there, except on Windows and macOS
  ([driving the application](docs/guide/tools.md#driving-the-application), design 0134).
- **`input_drag` takes `via`:** up to 10 points to pass through on the way, each with
  `holdMs` to stay there while the application reacts, inside its own drag loop too,
  so a drag can wait for a hover to open a menu and go on into it
  ([driving the application](docs/guide/tools.md#driving-the-application)).

### Changed

- **`input_drag` makes the window active inside Qt from the background,** as the
  keyboard tools do, for the length of the call, so a drag starts as after a person's
  press: KDE's file views, whose drag Qt ignored while their window wasn't active, now
  start one. The keyboard stays with the user's application; `SONDE_ACTIVATE_INSIDE_QT=0`
  turns it off, and the reply then names it when that is why no drag started
  ([when the window isn't active](docs/guide/tools.md#when-the-window-isnt-active),
  design 0141).
- **The server's instructions say an input replies once the application is still,**
  and the sonde skill's new "Drive it" step says what Sonde's input shares with the
  platform's and what it skips, and to wait with `sonde state_wait` in a script that
  drives the application with another tool
  ([driving the application](docs/guide/tools.md#driving-the-application), design 0134).
- **On Linux, stack samples are taken with `SIGURG`,** which gdb passes through, so a
  debugger attached to the application no longer stops on every sample, and stalls are
  still sampled while it is attached. An application that handles `SIGURG` itself is
  sampled with `SIGRTMIN + 3`, as before, and `app_status` says so
  ([stack samples](docs/guide/tools.md#where-the-main-thread-was-stack-samples), design
  0135).
- **When `sonde` finds no server, it names the local sockets Sonde listens on,** each
  with the process that holds it and the `--local` that reaches it, after saying where
  it looked (`--url`, `SONDE_URL`, `SONDE_LOCAL`, `.sonde/config.json`); project
  commands such as `sonde status` name them too when there is no project. Sonde's
  server marks its socket with a record beside it, `NAME.sonde`, so other programs'
  aren't named
  ([the agent loop](docs/guide/agent-loop.md#3-choose-how-the-agent-connects), design
  0136).

### Fixed

- **On Windows, `input_drag` and `input_click` no longer freeze an application that
  starts a `QDrag`.** Before it begins a drag there, Qt waits for the real mouse to move
  and does nothing else, so the application hung, and Sonde with it, until someone
  touched the mouse. Sonde now ends that wait after about 100 ms: the drag ends without a
  drop, the reply says so, and `input_drag` fails
  ([driving the application](docs/guide/tools.md#driving-the-application), design 0146).
- **`input_drag` notices a drag that a timer starts between two of its moves,** instead
  of saying "No QDrag started"
  ([driving the application](docs/guide/tools.md#driving-the-application), design 0146).
- **An input's walk of the window after it has a time limit too,** twice the one before
  it, so a click that builds a large page doesn't hold the application up
  ([what did that change?](docs/guide/tools.md#what-did-that-change)).
- **`state_diff` refuses to compare the snapshot `input` with one `state_snapshot`
  took:** the first leaves out what the second reads, which all showed as changed
  ([what did that change?](docs/guide/tools.md#what-did-that-change)).
- **A spec that matches several actions finds the one on screen.** When an application
  keeps the actions of a menu it has deleted, as Dolphin's location bar does,
  `QAction[text=…]` meant the oldest, which no menu shows, so a click or a drag to the
  open menu's entry failed. An action in an open menu, in a menu bar or shown as a button
  now comes first, and the note says "the first one on screen"
  ([object specs](docs/guide/tools.md#object-specs), design 0145).
- **The keyboard tools and `input_drag` activate a window whose dialog has the focus.**
  Qt calls a window active while one of its dialogs or other transient windows has the
  focus, so Sonde sent keys and drags to it at once: its shortcuts didn't fire, and a
  drag in a KDE file view started nothing. Sonde now asks the platform to activate the
  window first, as a person's click would, except while a menu or a modal dialog has
  the focus, and the reply names the window the focus was in
  ([when the window isn't active](docs/guide/tools.md#when-the-window-isnt-active),
  design 0143).
- **An input no longer freezes a slow application while it compares the window.**
  On Windows CI, the two walks of acme-orders' window around an input blocked its GUI
  thread for 277 ms, and Sonde reported a stall. Each walk now compares values as read
  and turns only the changes into text, which takes about a third less time, and a
  window that takes longer than 100 ms to read before the input isn't compared: the
  reply says so
  ([what did that change?](docs/guide/tools.md#what-did-that-change), design 0138).
- **An input's reply compares a large application's window again.** Every input in Kate
  and Dolphin ended "Not compared": their windows have more than 500 objects, most of
  them in closed menus, hidden panels and QActions. The comparison no longer goes below
  a hidden widget or item, which is compared by its own values, so one the input shows
  is still a change, and leaves out QActions; Kate's window goes from 626 objects to 164
  ([tools.md](docs/guide/tools.md#what-did-that-change), design 0137).
- **A stack sample under ThreadSanitizer on Linux no longer stops short.** TSan gives a
  thread the sampling signal late, with the registers from when it arrived, and the
  sample unwound the stack as it was later from them: it could end before the
  application's frames. It now starts where the handler runs, with TSan's frames at its
  top ([tools.md](docs/guide/tools.md#a-stall-that-lasts-and-every-thread)).
- **An input's `Logged:` block no longer lists a stall that was over before the input
  began.** A stall's event comes once the block ends, at the stall sampler's next tick,
  so a freeze that ended just before a click was reported during it, and listed first as
  a warning, as if the click had frozen the application
  ([what an input logged](docs/guide/tools.md#what-did-that-change)).

## 1.20.1 (2026-12-19)

### Fixed

- **An input no longer runs the application's own property getters,** which could crash
  it: since 1.20.0 every input read every property in the window to say what changed,
  and a getter that assumed it was set up (KDE's `KCodecAction::codecName`) made Konsole
  crash on any click or key. The comparison now reads the properties of Qt's own classes
  and those declared in QML; `state_snapshot` still reads them all
  ([what changed](docs/guide/tools.md#what-did-that-change),
  design [0133](docs/design/0133-getters-an-input-reads.md)).
- **`libsonde-inject-quick.so` builds with a compiler that doesn't default to PIE,**
  such as Fedora's GCC on aarch64. The object library holding Sonde::Quick's compiled-in
  instruments wasn't built position-independent, and the linker refused it in the
  shared library; `-DCMAKE_POSITION_INDEPENDENT_CODE=ON` was the workaround
  ([without changing the application](docs/guide/using.md#without-changing-the-application),
  design [0117](docs/design/0117-sonde-in-an-application-that-doesnt-embed-it.md)).

## 1.20.0 (2026-12-18)

### Added

- **The input tools, `object_invoke` and `object_set` say what they changed** in the
  window, the most telling changes first: a label's new text, a list's count, a check
  box checked, then objects new or gone, and sizes last
  ([what changed](docs/guide/tools.md#what-did-that-change),
  design [0130](docs/design/0130-what-an-input-changed.md)). The rest are a
  `state_diff {"from": "input"}` away.
- **They say what was logged meanwhile, too:** up to five events, warnings and errors
  first, each log line with its file and line, and categories that were already logging
  steadily counted rather than listed, except for their warnings and errors
  ([what changed](docs/guide/tools.md#what-did-that-change),
  design [0131](docs/design/0131-what-an-input-logged.md)). The rest are an
  `event_read {"sinceSequence": S}` away.

### Changed

- **The `sonde` skill tells an agent to compare the application's executable with its
  build directory folder by folder** before it acts: agents read a second worktree's
  path, which differs in one folder's name, as their own, and drove the wrong copy
  ([several checkouts](docs/guide/agent-loop.md#several-checkouts),
  design [0132](docs/design/0132-whose-copy-the-agent-drives.md)).
- **`sonde start` gives the application a pipe, not `app.log`,** read by a small
  process of `sonde`'s own that writes the file, so the application never waits on a
  slow disk to log a line, and Sonde doesn't report that wait as a freeze of the
  application's ([agent-loop.md](docs/guide/agent-loop.md#2-describe-the-application-to-sonde),
  design [0128](docs/design/0128-the-application-log-without-waiting-on-the-disk.md)).
  The application's last lines, written as it is stopped, are still in the log.

### Fixed

- **An agent's session that starts while the application is stopped in a debugger keeps
  Sonde:** a bridge that waits (`--wait`, `--reconnect`, `sonde bridge`) now answers
  `initialize` itself when the application doesn't answer in 5 s, saying which process
  holds the socket, and gives the client the tools once the application is continued. It
  used to answer with an error, and the client gave up on the server
  (1.17.0's known issues; [agent-loop.md](docs/guide/agent-loop.md#3-choose-how-the-agent-connects),
  design [0129](docs/design/0129-an-application-stopped-in-a-debugger.md)).
- **A `slots` trace or watch reads only Qt's queued calls as queued calls:** another
  `QEvent::MetaCall` event, such as QtDBus's, sent to a traced object is let through
  unread, where Sonde could have misread it (1.17.0's known issues;
  [signal traces](docs/guide/tools.md#which-slots-ran-slots),
  design [0103](docs/design/0103-slots-in-signal-traces.md)).
- **`sonde` says when `SONDE_LOCAL` named the socket that nothing listens at,** and, in a
  project, that the variable comes before the project's own endpoint. Set in the
  environment, it sent calls to another socket than the one `sonde restart` had just
  reported, with nothing to say why
  ([agent-loop.md](docs/guide/agent-loop.md#3-choose-how-the-agent-connects)).
- **The guides add Sonde inside the build option that links it.** As they were, a release
  build still downloaded Sonde and QuickJS and compiled Sonde, and failed to configure on
  a build machine without internet access
  ([adding Sonde](docs/guide/for-agents.md#1-add-it-to-the-build),
  [only in debug builds](docs/guide/using.md#only-in-debug-builds)).

## 1.19.1 (2026-12-18)

### Fixed

- **An application that adds Sonde with FetchContent or `add_subdirectory` no longer gets
  a CMake warning** that the target `Qt6::Network` doesn't exist: the Qt targets Sonde
  finds are visible to the application too, as Qt's finalizer needs, also to import a
  static Qt's plugins ([adding Sonde to your build](docs/guide/using.md#step-1-add-sonde-to-your-build)).
- **Building Sonde itself with GCC no longer prints 20 warnings** about C++-only options
  given to QuickJS's C files ([developing](docs/guide/developing.md)). The README's
  "Try the tour" now says how to build it.

## 1.19.0 (2026-12-17)

### Added

- **What a signal is connected to,** without emitting it: `object_inspect` with
  `"connections": true` lists under each signal its receivers, the method or function
  each calls, and the connection's type
  ([what a signal is connected to](docs/guide/tools.md#what-is-a-signal-connected-to),
  design [0125](docs/design/0125-what-a-signal-is-connected-to.md)). An agent asked
  what a button does had to press it to find out. QML's handlers and bindings, and
  Sonde's own connections, are counted rather than listed; a receiver of another
  thread is given only by its id, and its name where Sonde keeps a copy. Sonde reads
  Qt's private connection lists through a copy of their layout, which it checks
  against the running Qt first.

- **A trace or watch with `slots` names the connections it didn't see,** when it
  ends: the lambdas and member-function pointers called directly, which Qt gives
  Sonde no hook for, are listed by receiver and function after the summary, and in
  each signal's `unseenConnections`
  ([which slots ran](docs/guide/tools.md#which-slots-ran-slots), design
  [0126](docs/design/0126-naming-the-unseen-slots.md)). Before, the end said only
  how many deliveries weren't seen. `signal_trace_stop` and `signal_unwatch` now wait
  for the sender's thread to read them, up to the server's response limit.

### Fixed

- **`layout_explain` finds a widget in a nested layout**
  ([why is it that size?](docs/guide/tools.md#why-is-it-that-size)). A widget in a
  layout inside its parent's layout, such as a form row, was said to be "not managed by
  its parent's layout", with the outer layout and index -1. Now `inLayout` is the
  layout that holds it, at any depth, with its index.
- **A socket path too long for a Unix socket is said to be,** by `sonde-bridge`, `sonde`
  and the application ([containers](docs/guide/containers.md#troubleshooting)). Qt
  reports it as a name nothing listens on, so the bridge waited, saying "nothing listens
  there yet", and the application said only "Name error". Now each gives the path, its
  length and the limit, and the bridge and `sonde` don't wait for it.
- **A thread's name is no longer read from the main thread when another thread owns
  it** ([worker threads](docs/guide/tools.md#applications-with-worker-threads), design
  [0119](docs/design/0119-names-of-other-threads-objects.md#implementation-notes)). A
  `QThread` object made by a worker belongs to that worker, which may rename it while
  Sonde reads, the race 0119 removed for objects' names. Its name is now read from a
  copy, as an object's is.
- **A main-thread object called from a worker thread is named again** in traces and
  watches with `slots` ([which slots ran](docs/guide/tools.md#which-slots-ran-slots)). Since
  0119, a worker couldn't read its name, so "@0x… QLabel" lost its "#statusLabel". The
  worker now asks the main thread for a copy: the first delivery to an object is still
  unnamed, the later ones are named.

## 1.18.0 (2026-12-17)

### Changed

- **The `sonde` skill has reference files,** sections of the guides in `references/`
  beside `SKILL.md`, which it names with when to read each
  ([for agents](docs/guide/for-agents.md#5-tell-the-next-agent-how-to-use-it), design
  [0123](docs/design/0123-guidance-agents-reach.md)). Agents using Sonde read the skill
  every time but almost never found the guides, so what the skill didn't say, they didn't
  know. Both ways of installing the skill copy its folder whole. The skill also starts
  with three checks before acting: whether the application is this checkout's, whether
  the user is running it, and whether it is a crash.

- **A waiting bridge holds a tool call until the application answers it,** instead of
  refusing it once it has answered `initialize` itself
  ([the agent loop](docs/guide/agent-loop.md#3-choose-how-the-agent-connects), design
  [0121](docs/design/0121-requests-before-the-application.md)). A script that sent
  `initialize` and its calls together to `sonde-bridge --wait-timeout 20` had its calls
  refused when the application took more than 2 s to start. They are now held for
  `--hold` (15 s), or, with `--wait-timeout` and no `--hold`, for as long as the bridge
  waits, and when the wait gives up, the call is answered with why: nothing listens on
  the name. `initialize` is still answered after 2 s, so an MCP client's connection
  doesn't time out. The bridge's waiting line says "nothing listens there yet" instead of Qt's
  "Invalid name".

- **`object_set` renames a worker thread's object**
  ([applications with worker threads](docs/guide/tools.md#applications-with-worker-threads),
  design [0119](docs/design/0119-names-of-other-threads-objects.md)). It refused since
  1.10.0, because Sonde read the name from the main thread; now that it reads it on the
  object's own thread, the new name is written there, and the next call finds the object by it.

### Fixed

- **A deeply recursive script no longer crashes `sonde run` on Windows**
  ([repro scripts](docs/guide/repro-scripts.md), design
  [0115](docs/design/0115-building-quickjs-ourselves.md#implementation-notes)). QuickJS lets
  a script's recursion use 1 MB of stack before it throws `RangeError`, which is all the
  stack a Windows program's main thread has, so `sonde.exe` crashed first. It is now linked
  with an 8 MB stack, as QuickJS's own programs are.
- **Making the server after worker threads are running no longer races with them**
  ([creating the server](docs/guide/using.md#step-2-create-the-server-in-your-code), design
  [0120](docs/design/0120-registering-the-event-callback-early.md)). Sonde registers a
  callback with Qt for `slots` traces, in a table Qt reads on every thread without a
  lock; it did so when the tools were installed, and a worker delivering an event
  meanwhile could read a list as it was freed. With `SONDE_LOCAL` or `SONDE_HTTP` set,
  Sonde now registers it as its library loads, before `main()` and any thread.

- **A worker thread's object no longer has its name read from the main thread**
  ([applications with worker threads](docs/guide/tools.md#applications-with-worker-threads),
  design [0119](docs/design/0119-names-of-other-threads-objects.md)). Qt 6's
  `objectName()` is a bindable property, which no other thread may read: Sonde's read
  raced with the object's moves between worker threads, and could register itself in a
  binding that the worker was evaluating. Sonde now reads the name on the object's own
  thread and follows `objectNameChanged`; the calls made as such an object appears wait
  for it together, usually a few milliseconds, and never so long that the wait alone
  makes a call time out. On a thread that runs no event loop and pumps
  no port, objects are found by class or id, and a spec by name says why. This was
  1.17.0's known issue.

## 1.17.0 (2026-12-16)

### Added

- **The calls a stall was in** ([a stall inside Sonde's own call](docs/guide/tools.md#a-stall-inside-sondes-own-call),
  design [0116](docs/design/0116-the-call-a-stall-was-in.md)): a `stalls` event names the
  tool calls and resource reads whose handlers ran on the main thread during the stall,
  in `insideCalls` and a line of its message, so a stall that Sonde's own call caused says
  so without reading its stack samples. An ongoing stall names the calls still running.
- **Sonde in an application that doesn't embed it** ([without changing the application](docs/guide/using.md#without-changing-the-application),
  design [0117](docs/design/0117-sonde-in-an-application-that-doesnt-embed-it.md)): on
  Linux and macOS, `libsonde-inject`, put in by `LD_PRELOAD` or
  `DYLD_INSERT_LIBRARIES`, starts a server with the standard tools and the integrations of
  the toolkits the application has. `"inject": true` in `.sonde/config.json` has
  `sonde start` do it, and `sonde status` says so. It starts nothing in an application
  that embeds Sonde, or one built with another Qt, and removes itself from the
  environment its children get. The CMake option `SONDE_BUILD_INJECT` builds it, in a
  static build: with `BUILD_SHARED_LIBS` it isn't built.
- **`sonde resources` and `sonde read URI`** ([trying it by hand](docs/guide/using.md#trying-it-by-hand),
  design [0112](docs/design/0112-resources-from-the-command-line.md)): list an
  application's resources and resource templates, and read one, from the shell, as
  `sonde tools` and `sonde call` do for tools. Text is printed; binary contents are
  saved as images are, with the extension of their type. Both take `--json`, and bash
  and zsh complete `sonde read`'s URI. The two words are no longer passed on to a
  `sonde-resources` or `sonde-read` program on `PATH`.
- **The slots each signal ran** ([which slots ran?](docs/guide/tools.md#which-slots-ran-slots),
  design [0103](docs/design/0103-slots-in-signal-traces.md)): `signal_trace_start` and
  `signal_watch` take `slots`. With it, each delivery of a traced or watched signal is
  recorded too: the receiver, the slot, the connection type, the thread, when it began
  and how long it took, and the emission that caused it. Queued deliveries are all seen,
  and what their slots emit is followed across up to 3 hops, so a trace's summary reads
  as a tree by cause across threads. Each signal says how many of its connections no
  hook saw. Without `slots`, nothing changes.
- **Who holds the socket name** ([things that go wrong](docs/guide/agent-loop.md#things-that-go-wrong),
  design [0105](docs/design/0105-a-name-another-copy-holds.md)): when a copy of the
  application can't listen on its local socket because another process holds it, its
  warning names that process, and it leaves a record beside the socket. A bridge that
  reaches a holder that doesn't answer, such as an old copy stopped in a debugger, says
  within 5 s who it is and which copy couldn't listen, instead of waiting and then
  saying the application isn't running; so does `sonde bridge --docker`. `sonde status`
  says who holds the name and whether it answers. Once the holder answers again, its
  first answer to a tool call notes that a newer copy couldn't listen.

- **Hidden providers** ([teaching the tools a toolkit](docs/guide/extending.md#teaching-the-tools-a-toolkit-of-your-own),
  design [0108](docs/design/0108-delegates-a-view-let-go.md)):
  `ObjectTree::addHiddenProvider()` says why an object isn't shown though its
  `visible` property says it is, and `ObjectTree::hiddenReason()` gives the reason
  the tools see.
- **Resource templates** ([resource templates](docs/guide/extending.md#resource-templates),
  design [0111](docs/design/0111-resource-templates.md)): `Server::addResourceTemplate()`
  offers many resources under one URI template, such as `app://orders/{id}`, listed in
  `resources/templates/list`. The reader gets the values from the URI read, and an
  error it returns reaches the client as "Resource not found" with its message. Templates
  use `{name}` and `{+name}`.

### Changed

- **QuickJS is built without its compiler checks** ([build](docs/guide/developing.md#build),
  design [0115](docs/design/0115-building-quickjs-ourselves.md)): the fetched release's
  four sources are built from Sonde's own target, with the flags its Meson build uses,
  rather than through its CMake project, which probed the compiler for each of about 45
  flags. A fresh configure on Windows is about 20 s shorter. With MSVC, QuickJS's `char`
  is now unsigned, as on every other platform. An installed QuickJS is used as before.
- **A queued delivery to a member-function pointer names the member function**
  ([which slots ran](docs/guide/tools.md#which-slots-ran-slots), design
  [0113](docs/design/0113-naming-a-member-function-slot.md)): with `slots`, a delivery to
  `&Stage::input` says "Player::Stage::input(Player::Media const&)", not "a member function of
  Player::Stage". A virtual one says "a virtual member function of Player::Stage". Sonde reads the
  pointer from Qt's slot object only after a check at start-up has read one back. On Linux,
  where these functions have no name, nothing changes.
- **`sonde TOOL` no longer repeats the message as JSON** ([what a result looks like](docs/guide/tools.md#what-a-result-looks-like),
  design [0106](docs/design/0106-fields-that-repeat-the-message.md)): after a result's
  message, it leaves out the fields that are empty or that the message already gives,
  such as the input tools' `focusBefore` and `focusAfter`. `--json` prints them all, as
  before.
- **Shorter wording in the signal tools,** to make room for `slots` in the tool list's
  budget: `signal_trace_start`'s `signals` and `exclude` say "regex", `signal_watch`'s
  description no longer gives an example, and `signal_unwatch`'s and
  `signal_trace_stop`'s ids say "From signal_watch." and "From signal_trace_start.".

### Fixed

- **Progress over HTTP arrives before its call's answer** ([protocol](docs/guide/reference.md#protocol),
  design [0118](docs/design/0118-progress-on-the-calls-own-stream.md)): in a session
  (2025-11-25 and earlier), a call's progress went to the GET stream and its answer to the
  POST, so the last progress could arrive after the answer, and a client with no GET stream
  got none. A POST's answer now becomes a server-sent-event stream when its call reports
  progress, with the progress first; a call that reports none is answered with JSON, as
  before. MCP's conformance suite found it, in `tools-call-with-progress`.
- **A data race in stall sampling** ([a stall that lasts](docs/guide/tools.md#a-stall-that-lasts-and-every-thread)):
  the samples of a stall, handed to the main thread while the sampler thread was still
  adding to them, shared their storage with it, which ThreadSanitizer reported as a race.
  They are now copied whole.
- **`sonde view`'s windows can be listed and captured beside an application's own**
  ([watching a daemon](docs/guide/without-qt.md#watching-a-daemon-sonde-view), design
  [0114](docs/design/0114-the-viewers-windows-beside-the-applications.md)): on a widgets
  application without Qt Quick, `ui_open` opened a window that `window_list` didn't list and
  `window_screenshot` couldn't find, since both went to the application. The viewer now
  answers both for its own windows and the application's. `ui_open`'s reply no longer says
  `object_tree` works on its window.
- **A watch of a worker thread's object no longer crashes the application as the server
  goes** ([applications with worker threads](docs/guide/tools.md#applications-with-worker-threads)).
  When a `signal_watch` of an object on another thread was still waiting for that thread
  as the server was destroyed, its call was already answered (the main thread had been
  blocked), and its time limit ran out after, the watch's watchers were deleted twice.
- **Rows a Qt Quick view let go no longer pass for live ones**
  ([rows a view let go](docs/guide/tools.md#rows-a-view-let-go), design
  [0108](docs/design/0108-delegates-a-view-let-go.md)). A `ListView`, `GridView` or
  `TableView` delegate waiting in the reuse pool, or in its remove transition, was
  listed by `object_tree` like a row, and `input_click` on it clicked the row now in its
  place. `object_tree` now leaves it out and names it "(released by its view)", and the
  input tools refuse it.
- **`sonde` reaches a project that has only a socket**
  ([choose how the agent connects](docs/guide/agent-loop.md#3-choose-how-the-agent-connects),
  design [0109](docs/design/0109-a-project-with-only-a-socket.md)). In a project whose
  configuration names only `"local"`, `sonde tools`, `describe`, `call` and `sonde TOOL`
  tried `http://127.0.0.1:8765/mcp`, where nothing listens. They now reach the project's
  socket, check that the copy there is this checkout's build, as they do for its URL, and
  say where the socket's name came from when nothing listens at it.
- **`sonde layout_explain` no longer prints its notes twice**
  ([what a result looks like](docs/guide/tools.md#what-a-result-looks-like)): `sonde TOOL`
  leaves out a list of strings the message already has, as it leaves out one.
- **`event_read` finds what the last call logged, with a server thread too**
  ([the application log and other events](docs/guide/tools.md#the-application-log-and-other-events),
  design [0110](docs/design/0110-a-calls-log-before-its-reply.md)). With
  `ServerThreading::WorkerThread` or `SONDE_THREADED=1`, a line a tool call or resource
  read logged on the main thread could reach the buffer after the reply, so an
  `event_read` straight after missed it. The main thread now records those lines before
  it sends the reply.

- **A resource whose reader replaces it no longer reads freed memory.** A reader that
  added its own URI again, or ran an event loop while another part of the application
  did, ran from an entry that `addResource()` had destroyed. The reader is copied out
  first; so is a resource template's
  ([resource templates](docs/guide/extending.md#resource-templates)).

### For contributors

- **The TSan image runs on Apple silicon**
  ([ThreadSanitizer on every pull request](docs/guide/developing.md#threadsanitizer-on-every-pull-request)):
  `ghcr.io/asgeir/sonde-tsan-qt:6.8.5` is built for arm64 as well as amd64, so
  `python3 tests/tsan/run.py` works on an M-series Mac. Where the image has no build for
  the machine, `run.py` says how to build one.

- **[How Sonde is made](docs/guide/how-sonde-is-made.md):** a page on how Sonde is
  built with coding agents, and why: design decisions settled one at a time, rules that
  say how they are enforced, using Sonde on Sonde, field tests, and what isn't known yet.
- **The hooks check the workflow too** ([developing.md](docs/guide/developing.md#code-style-and-git-hooks),
  design [0104](docs/design/0104-adopting-the-project-workflow.md)): the pre-commit hook
  refuses a commit on `master`, and checks the design documents when one is staged; the
  pre-push hook and CI's lint job check the design documents, and that a branch that
  changes what ships changes this changelog, unless each commit that changes it has the
  trailer `Changelog: none`. `tools/check.py design`, `changelog` and `branch` run them
  by hand.
- **Secrets are checked** ([developing.md](docs/guide/developing.md#code-style-and-git-hooks)):
  gitleaks checks what is staged at each commit, and the whole history at the push and in
  CI's lint job, with [.gitleaks.toml](.gitleaks.toml) for what isn't a secret. Install
  it with `mise install`; `tools/check.py secrets` runs it by hand.
  `tools/workflow_checks.py` is the project-workflow plugin's version 0.2.0, which says
  its version (`python3 tools/workflow_checks.py`).
- **Rules that say how they are enforced** ([AGENTS.md](AGENTS.md#rules), design
  [0104](docs/design/0104-adopting-the-project-workflow.md)): each rule ends with the check
  that enforces it, or *Review*; rules that were only in an agent's notes are in the
  guides now: GCC and clang 23 before pushing C++, with an image for clang 23 and
  clang-tidy 23 ([tests/lint/Dockerfile](tests/lint/Dockerfile)), SSH keepalives for a
  push, loads that can't outlive a command, and [running a field
  test](docs/field-tests/running.md). The plan is in [docs/roadmap.md](docs/roadmap.md),
  and new design documents have "Prior art" and "Decisions" sections
  ([0001](docs/design/0001-design-documents.md)).

### Known issues

- **libsonde-inject in a Linux application linked to a shared Sonde:** the library holds
  Sonde itself and exports it, and the loader binds the application's own calls to it
  before it can step aside. Inject only into applications without Sonde, or build them
  against the same Sonde.
- **libsonde-inject doesn't see a Sonde linked into one of the application's own
  libraries,** rather than its executable, nor one built with hidden symbols on macOS: two
  servers then start.
- **While `slots` records queued deliveries, every `MetaCall` event is read as a
  `QMetaCallEvent`** before anything checks that it is one. Another kind sent to a traced
  object's signal, such as QtDBus's, could be misread; not seen so far.
- **A followed object's first queued deliveries** in a `slots` trace can be tied to an
  emission from before it was followed, without the "uncertain" mark.
- **An object made at a just-destroyed object's address,** before the event loop runs
  again, can have its `slots` counts one off.
- **Receivers that build their own meta-object,** such as `QSignalSpy`, count as
  Sonde's own in a `slots` trace, and their deliveries as not seen.
- **In a `DelegateModel` that filters its items into a group,** a visible delegate can be
  taken for one its view let go.
- **`sonde-bridge` answers `initialize` with an error** when the application's socket
  accepts but the application doesn't answer, as when it is stopped in a debugger.
- **Reading a worker-thread object's name can race with its moves.** Qt 6's
  `objectName()` reads the object's binding state, which `moveToThread()` rewrites, so
  Sonde finding or describing an object while the application moves it between two worker
  threads is a data race (design
  [0059](docs/design/0059-objects-on-worker-threads.md)). An object that stays on its
  thread is safe. Found by ThreadSanitizer in the chaos test.
- **1.16.0's two remain:** a 32-bit build's thread-port ids, and a failed bridge's answer
  to a batch.

## 1.16.0 (2026-12-13)

### Added

- **Views without a model** ([views without a model](docs/guide/tools.md#views-without-a-model),
  design [0101](docs/design/0101-item-views-without-a-model.md)): `model_read` reads the
  rows of a view that paints its items itself, such as Dolphin's file view, from a rows
  provider the application registers (`Sonde::ItemViews::addRowsProvider()` in
  `<sonde/itemviews.h>`), or else from what the view tells screen readers, with each
  row's place in window coordinates. The widgets example has a provider.
- **What the API for code that isn't Qt lacked** (design
  [0102](docs/design/0102-what-the-non-qt-api-lacks.md)):
  - `ThreadPort::removeObject()`: `addObject()` returns a `PortObjectId`, which names
    that object only ([removing, tables and methods](docs/guide/extending.md#removing-tables-and-methods)).
  - A port object's `rows`, a table that `model_read` reads on the thread, with paging,
    `find` and `columns`; in a process without a Qt user interface, `model_read`
    appears once a port object has rows.
  - A port object's `methods`, which `object_invoke` calls on the thread.
  - `Sonde::log()` in `<sonde/log.h>`, with no Qt types: a line as a `log` event, from
    any thread, before Sonde starts too
    ([logging](docs/guide/without-qt.md#logging-sondelog)).
  - `EmbeddedServer::setInstructions()`, the application's own words to every client.
  - `removeRootsProvider()`, `removeChildrenProvider()`, `removeInspectProvider()` and
    `ItemViews::removeRowsProvider()`; an empty function given to an `add…Provider()`
    removes too.
  - `Sonde::Value` is made from every integer type, `size_t` and `uint64_t` among them,
    and from `std::string_view`.
  - The plain-server example has a table of its clients, a `drop` method and log lines.

### Changed

- **What a port object's functions throw fails that one request**, and says what, instead
  of reaching the thread's loop through `pump()`. `PortObject` has new members: code
  built against an earlier Sonde must be rebuilt (source compatible, not binary).
- **`LogLevel` moved to `<sonde/log.h>`,** which `<sonde/types.h>` includes, so code that
  names it compiles as before.

- **Reading values takes fewer calls** ([several properties](docs/guide/tools.md#reading-several-properties),
  design [0100](docs/design/0100-reading-values.md)):
  - `object_inspect` takes `properties`, a list of names, and reads just those, one
    line each; a name that isn't a property gets a line of its own.
  - A name that isn't a property says why a C++ getter can't be read and what to try,
    or, for a slot or invokable, to call it with `object_invoke`.
  - `object_tree` with `className` says where each match is: its nearest named
    ancestor.
  - The note on a spec that matched several objects comes once a session for each
    spec, and again only when the spec means another object.
  - With `visibleOnly` passed, `object_tree` counts the hidden subtrees it left out,
    rather than listing them.
  - An action owned outside the object tree, as KDE's `KActionCollection` owns them,
    is found by its `objectName`.
  - A value with no conversion to JSON or text is shown as `qDebug()` prints it, or as
    `<TypeName: no text form>`.

- **The input tools say more plainly what an input did** (design
  [0099](docs/design/0099-what-input-did.md)):
  - The keyboard tools say whether focus moved: "Focus: unchanged, ..." or
    "Focus: A -> B", with `focusBefore` and `focusAfter` in the structured content
    ([where is focus?](docs/guide/tools.md#where-is-focus)).
  - The delivery report has the release too: a widget that acts on the release, such
    as `QTabBar` on a middle click, no longer looks as if it ignored the click. An
    event the application sent on itself is marked "(sent on, not passed up)", and a
    plain `QWidget` or `QQuickItem` with no name is named with its nearest named
    ancestor ([where did the input go?](docs/guide/tools.md#where-did-the-input-go)).
  - `input_scroll` says what the wheel moved: each scroll bar, slider or `Flickable`
    whose position changed, or "Nothing scrolled", with `scrolled` in the structured
    content. Qt doesn't say whether anything accepted the event, so the report can't.
  - `object_inspect` of a `QTabBar` lists its tabs, with where each is in window
    coordinates.
  - The pointer tools no longer print the "wasn't active" note, which agents read as
    the reason input failed; their structured content still has `windowActive: false`.
    The keyboard tools keep it.
  - "Outside the window" errors say where the window is on the screen, for a point
    from `xdotool` ([coordinates](docs/guide/tools.md#coordinates-and-screenshots)).
  - `input_keys`' description says its keys fire shortcuts as a real key's do.

- **An agent that starts before the application now gets its instructions.** The
  bridge answers the client's `initialize` itself while the application isn't running,
  and a client reads instructions only then, so the application's own never reached
  the agent: in the KDE field test, none of 36 agents saw them. The bridge now adds them
  to the first tool result shown as text, once. Its own waiting text says what Sonde is for and to load
  the `sonde` skill, and the skill, the agent-instructions template and the agent guide
  say to load it before the first call to a Sonde tool (design
  [0096](docs/design/0096-guidance-that-reaches-the-agent.md);
  [the agent loop](docs/guide/agent-loop.md)).

- **The `sonde` skill says how to make a check you can trust:** measure across a
  sequence of steps rather than once, compare a value with a second, independent
  source, try each condition the code depends on, compare before and after under the
  same conditions, and look for side effects, each with the tools that do it. It also
  says to use the project's own way of building and starting the application when its
  instructions give one
  ([for agents](docs/guide/for-agents.md#5-tell-the-next-agent-how-to-use-it)).

- **The skill's trigger names the screenshot.** In a rerun of the KDE field test, the
  agents that never called a Sonde tool took a screenshot as enough to call a fix done.
  The skill's description, the agent-instructions template, the agent guide and the
  bridge's waiting text now ask for the skill before saying a change works "even when a
  screenshot seems to show it", and say what a screenshot misses. The block with the
  application's late instructions now starts by saying the text above it is the tool's
  result, or that the tool returned no text (design
  [0098](docs/design/0098-checking-through-sonde.md);
  [for agents](docs/guide/for-agents.md#5-tell-the-next-agent-how-to-use-it)).

### Fixed

- **A waiting bridge that fails before the client speaks tells it why**
  ([containers](docs/guide/containers.md)). `sonde bridge --docker` and
  `sonde-bridge --wait` answer the client's requests with the reason when they fail for
  good, as with an old `sonde-bridge` in the container. If the failure came before the
  client's first request, from a slow client or a failure as quick as that one, the bridge
  exited without a word. It now waits up to 10 s for the first request and answers it.
  A bridge in the container that refuses the socket ("permission denied") is a failure
  too, not a connection.

- **A request a thread port didn't pump in time is dropped**
  ([threads without an event loop](docs/guide/extending.md#threads-without-an-event-loop)).
  When `object_set`, `object_invoke` or `model_read` timed out waiting for a thread's
  `pump()`, the request still ran at the next one: a retried call set the value, or ran
  the method, twice. Now the call that gives up drops it, and says so.

- **A modal popup made without a parent stops `object_at` passing over the overlay**
  ([coordinates](docs/guide/tools.md#coordinates-and-screenshots)). A Qt Quick Controls popup created from code with
  no QObject parent wasn't seen, so `object_at` named what was under its overlay, which
  takes the input.

- **Five small rough edges from the KDE field test**
  ([coordinates and screenshots](docs/guide/tools.md#coordinates-and-screenshots)):
  - `input_text` and `input_keys` with `object` said "Focus: unchanged" though they
    had just moved focus to the object; they now say where it was before.
  - `object_at` under a Qt Quick toast named the overlay that covers the window; it
    now names what a click there reaches, as `input_click` does.
  - `object_inspect` of a `QHeaderView` lists its sections, with where each is, as
    it lists a tab bar's tabs.
  - `input_scroll` says which way is down, and that its events have the modifiers
    set without going through the platform's handling of them.
  - `sonde TOOL --help` prints what `sonde describe TOOL` prints, and the error for
    arguments that aren't JSON names the command typed.

- **An application whose server it owns exits with a worker thread.** A server made a
  child of the application (`new Sonde::Server(&app)`), with its worker thread
  (`SONDE_THREADED=1` or `ServerThreading::WorkerThread`), hung the application's exit:
  it is destroyed after the application stops delivering events, and it waited for its
  worker to run a job that never arrived. It now closes as the application object
  starts to go ([step 2: create the server](docs/guide/using.md#step-2-create-the-server-in-your-code)).

- **A call the application quits during says so.** `input_keys {"keys": "Ctrl+Q"}`
  quit Kate, as asked, and the reply was "Internal error: the tool handler ... did not
  produce a result"; with the server on `main()`'s stack there was no answer at all.
  Such a call is now answered "The application quit before 'input_keys' finished; the
  call may have been what made it quit.", not as an error
  ([where did the input go?](docs/guide/tools.md#where-did-the-input-go)).

- **Clearer errors for an id without its `@` and a class without its namespace.** An
  object spec `0x7f8e4c00a0` says the id needs its `@`. `object_tree` with a
  `className` that matches nothing says so, rather than giving an empty reply, and
  names the classes of that name in a namespace: `Konsole::TerminalDisplay` for
  `TerminalDisplay` ([object specs](docs/guide/tools.md#object-specs)).

- **`model_read` gives Qt Quick advice only for a Qt Quick view.** On an object that
  isn't a model, such as Dolphin's `KFileItemModel`, it said what a Qt Quick view's
  model must be and pointed to `qml_eval`; it now says it reads only a
  `QAbstractItemModel`, or a view or combo box that shows one
  ([tables, lists and trees](docs/guide/tools.md#tables-lists-and-trees)).

- **A false "did not reach" note when aiming at a Graphics View.** Input aimed at a
  `QGraphicsView`'s viewport, over one of its items, said the event "did not reach" the
  viewport, though it had: the item on top was taken for something covering it. Only a
  scene item is now checked by what was on top; the view and its viewport go by where
  the event went, as other widgets do (design
  [0092](docs/design/0092-tools-that-do-what-they-say.md);
  [where did the input go?](docs/guide/tools.md#where-did-the-input-go)).

- **`action_list` finds a KDE application's menu commands.** KDE keeps a window's
  actions in a `KActionCollection` with no parent, outside the object tree, so
  `action_list` listed none of File > Open, Save or Quit in Kate. It now also finds the
  actions that menus, menu bars and tool bars show, and their ids work with
  `object_invoke`
  ([menus, toolbars and shortcuts](docs/guide/tools.md#menus-toolbars-and-shortcuts)).

### For contributors

- **Faster checks** (design [0097](docs/design/0097-faster-checks.md)): a commit that
  touches code runs the build and unit tests, about 45 s instead of 2 minutes; the push
  runs the smoke test with and without `SONDE_THREADED=1` side by side, and skips the unit
  tests for a tree a commit already tested. In CI, a pull request that changes only
  documentation runs lint alone, master only builds (to keep the caches fresh) when its
  tree is one a pull request passed on, and Windows compiles through sccache, with its
  Release and shared builds in a job of their own. `master` requires one check, ci-ok,
  which passes when every job passed or was skipped
  ([developing.md](docs/guide/developing.md#continuous-integration)). The smoke test takes
  about 63 s instead of 82: the test's stdio client no longer polls for answers, and the
  tour's worker, a bridge's hold and the timing windows are shorter. CI runs it with and
  without `SONDE_THREADED=1` side by side too, and each run has a block of ports of its own.

### Documentation

- [docs/field-tests/kde.md](docs/field-tests/kde.md): a field test of Sonde on nine real
  bugs in Dolphin, Konsole and KClock, fixed by KDE after the model's training, with 54
  agent runs with and without Sonde: every run fixed its bug, Sonde mattered for driving
  the application and for measuring a fix over many steps, and its guidance never
  reached the agents.

### Known issues

- **On a 32-bit build, a thread port's objects have 16-bit slots and generations** in
  their ids: with more than 65,536 objects in one port, or one slot reused 65,536 times,
  two objects can get the same id.
- **A failed bridge answers a JSON-RPC batch one request at a time,** on a line each,
  rather than as one array.

## 1.15.0 (2026-12-10)

### Added

- **Models in `sonde view`'s windows:** `sonde.model()` gives a window a copy of the
  application's model, read with `model_read` at the window's rate, so the `model-table`
  instrument works over a daemon's models (design
  [0071](docs/design/0071-windows-for-a-process-without-any.md), phase 2;
  [watching a daemon](docs/guide/without-qt.md#watching-a-daemon-sonde-view)).
  `sonde-viewer` has a man page of its own
  ([man pages](docs/guide/reference.md#the-sonde-command-man-pages-and-completions)).
- **Read a long value a part at a time:** `object_inspect` takes `property`, a property's
  name or a path into its value (`samples/250`, `geometry/width`), and `from`, where the
  part starts (design [0094](docs/design/0094-reading-past-a-cut-value.md)). Each part
  says where the next starts, so an application without Qt Quick can read a whole value.
  A line of `object_inspect`'s text that is cut at 200 characters now ends `... (cut)`,
  and the note says how to read it
  ([tools.md](docs/guide/tools.md#reading-a-long-value-a-part-at-a-time)).

- **Tool profiles** (design [0081](docs/design/0081-tool-profiles.md)): `monitor`,
  `observe` and `full`, nested levels of what a client may do. A listener has one
  (`listenLocal(name, profile)`, `listenHttp(address, port, profile)`, `SONDE_PROFILE`),
  an HTTP listener may have a token of its own, and the approval handler can lower a
  client's with `approve(ToolProfile)`. A session lists only its profile's tools, its
  instructions say it only reads, `app_info` reports the profile, and any other tool is
  refused with a tool error that says why. `ToolDefinition::profile` sets an
  application tool's; without it, `readOnlyHint` makes it `observe`. `sonde bridge
  --profile` and `sonde view --profile` narrow a client further, and `sonde view` doesn't
  write the application's objects below `full`. `ui_template_list` is now marked
  read-only ([tools.md](docs/guide/tools.md#profiles-an-endpoint-that-only-watches)).
- **MCP's conformance suite** runs in CI against a fixture application, for 2025-11-25
  and 2026-07-28 (design [0089](docs/design/0089-the-conformance-suite.md)). Sonde passes
  every scenario either revision requires, apart from what it doesn't offer (prompts,
  completions, sampling, elicitation, multi round-trip requests), resource templates, and
  one check that assumes a server without `initialize`
  ([developing.md](docs/guide/developing.md#mcps-conformance-suite)).
- **The `sonde` skill** (design [0088](docs/design/0088-a-skill-for-checking-work.md)):
  how to run the application and check work in it, as an Agent Skill, which an agent
  loads when it needs it rather than keeping it in context in every session. Installed
  with Sonde in `share/sonde/templates/skills/sonde/`, and as a Claude Code plugin from
  this repository's marketplace (`claude plugin install sonde@sonde`)
  ([for agents](docs/guide/for-agents.md#5-tell-the-next-agent-how-to-use-it)).
- **MCP 2026-07-28** on the local socket and through the bridge (design
  [0073](docs/design/0073-mcp-without-a-handshake.md), phase 1): requests without a
  handshake, `server/discover`, `subscriptions/listen`, approval per connection, and the
  new error codes. Clients of the earlier versions work as before. `SessionInfo` gains
  `protocolVersion` ([reference.md](docs/guide/reference.md#mcp-2026-07-28)).
- **MCP's Events extension** for 2026-07-28 clients on the local socket and through the
  bridge (design [0075](docs/design/0075-the-events-extension.md), phase 1): each event
  source is an event type, with `events/list`, `events/poll` and `events/stream`, cursors
  that resume after a reconnection or a restart of the application, and a schema for the
  data of Sonde's own sources. While the extension is Beta its wire shape follows it
  ([reference.md](docs/guide/reference.md#the-events-extension)).
- **MCP 2026-07-28 over HTTP**, with the Events extension (designs
  [0073](docs/design/0073-mcp-without-a-handshake.md) and
  [0075](docs/design/0075-the-events-extension.md), phase 2): a `POST` without a session,
  its headers checked against its body, and an answer streamed as server-sent events when
  it has progress, a `subscriptions/listen` or an `events/stream` to send; closing the
  connection cancels it. These clients aren't shown to the application, and share one
  `maxConcurrentToolCalls`. With an approval handler set, they must use a session
  ([reference.md](docs/guide/reference.md#over-http)).
- **`ServerLimits::maxPendingWriteBytes`** (design
  [0074](docs/design/0074-protocol-limits.md)): a client that stops reading is held back
  once that much sent to it waits unread, 64 MiB by default. Sonde reads no more of its
  requests and drops the notifications to it, then says how many were dropped once it
  catches up ([reference.md](docs/guide/reference.md#security)).

- **Cells in values** (design [0082](docs/design/0082-cells-in-values.md)): a
  `QModelIndex`, `QPersistentModelIndex`, `QItemSelection` or `QItemSelectionRange` in a
  signal's arguments, a property or a result is written as a cell or a range with its row,
  column, parent path and model, instead of `null`. A signal's cells are taken as it is
  emitted, so they name the rows of that moment; a selection lists at most 50 ranges
  ([tools.md](docs/guide/tools.md#tables-lists-and-trees)).

### Changed

- **What QML does for a signal is inside it in a trace:** a QML handler's emissions, and
  the bindings that follow, are listed after the signal and indented under it, as a C++
  slot's are. They came first before, and a binding's `Changed` even came before the change
  it follows (design [0095](docs/design/0095-qml-inside-its-signal.md);
  [what fired](docs/guide/tools.md#what-fired-signal_trace_start)).

- **`templates/agent-instructions.md` is a few lines,** where the project's file says
  where `sonde` is and to check work in the running application, and points to the
  `sonde` skill, which has the rest (design
  [0088](docs/design/0088-a-skill-for-checking-work.md)). On the tool-list tasks, the
  short part with the skill passed as many as the full template, and keeps about 160
  tokens in every session's context, not 1,300. A project that pasted the old template
  can keep it; it stops changing with Sonde
  ([for agents](docs/guide/for-agents.md#5-tell-the-next-agent-how-to-use-it)).
- **`model_read`'s `roles` says when to give `["display"]`** (design
  [0087](docs/design/0087-roles-a-row-repeats.md)): by default each cell has every role
  the model defines, which many tables repeat in every cell, and agents misread that. With
  the new description, Haiku asked for `["display"]` in each of ten runs of the tool-list
  task that failed 6 times in 7, and answered right in nine
  ([tools.md](docs/guide/tools.md#tables-lists-and-trees)).
- **The server's instructions explain events** (design
  [0072](docs/design/0072-instructions-that-point-to-tools.md)): a paragraph on the one
  numbered log that `event_read` and `event_wait` read, and on taking `lastSequence` before
  an action; `installSignalTools()` adds a sentence on the `signals` source. The
  instructions grow from about 600 tokens to about 700
  ([tools.md](docs/guide/tools.md#groups-and-what-they-cost)). Agents found the other
  tools without help, so nothing else was added
  ([the runs](docs/field-tests/tool-list.md#the-tools-no-task-covered-design-0072)).

- **Input to a window that isn't active** (design
  [0078](docs/design/0078-acting-on-an-inactive-window.md)): `input_keys` and `input_text`
  no longer make the window active while another application has the keyboard, so they
  don't take it from the user. A key that is the shortcut of an action, and didn't fire
  because the window wasn't active, is named in the reply and in `missedShortcut`. The
  full note comes once per session and window state, then a short "(Window inactive.)"
  ([tools.md](docs/guide/tools.md#when-the-window-isnt-active)).
- **Clearer replies** (from the tour's trial run): `sonde start`, `restart` and a script's
  `start()` say when they stopped a copy that was already running ("stopped pid N, the copy
  started earlier"; [repro-scripts.md](docs/guide/repro-scripts.md)). A tool refused while
  the user has control says how they came to have it, and when
  ([tools.md](docs/guide/tools.md#taking-turns-with-the-user)). The missed-shortcut note
  no longer names the receiving object twice.
- **Keys from the background act as in an active window** (design
  [0079](docs/design/0079-activating-a-window-inside-qt.md)): when the application is in
  the background, `input_keys` and `input_text` make the window active inside Qt only, for
  the call, so shortcuts fire and Qt Quick items get key focus, and the keyboard stays with
  the user's application. The application sees its window gain and lose focus. `app_info`
  says whether it is on (`activateInsideQt`), and `SONDE_ACTIVATE_INSIDE_QT=0` turns it
  off ([tools.md](docs/guide/tools.md#when-the-window-isnt-active)).
- **A stall's level comes from its stack samples** (design
  [0080](docs/design/0080-what-a-stall-was.md)): a stall whose samples show the main
  thread in code is a block, at `warning`, in the background too, without the "may not be
  a real block" note. One whose samples all show it waiting in its event loop is a delay,
  at `info`, with `"delayed": true`, in the foreground too. Only a stall with no sample to
  go by is judged by whether the application was in the background, as before. Such a
  sample says `"idle": "event loop"`, and on macOS a GUI application's main thread now
  counts as idle in its event loop
  ([tools.md](docs/guide/tools.md#the-application-log-and-other-events)).
- **Signal traces in the order signals began** (design
  [0086](docs/design/0086-traces-in-the-order-signals-began.md)): a trace uses Qt's
  signal-spy callbacks while it runs, so a signal emitted inside a slot is listed after
  the signal that called the slot, and indented under it. Its event has `"in"`, and the
  summary lists the first 40 emissions in that order, with `"order": "began"`. When
  another tool holds the callbacks, the trace hears signals through connections as before,
  with `"order": "heard"`, and says why
  ([tools.md](docs/guide/tools.md#what-fired-signal_trace_start)).
- **Stack samples are shorter** (design
  [0085](docs/design/0085-folding-qt-and-sonde-frames.md)): below the top five frames,
  Qt's code compiled into the application (`QtPrivate::`, members of Qt's class
  templates) and Sonde's own frames are folded like library frames, and identical samples
  in a row are one entry, with `"repeats"` and `"lastAtMs"`. A stall's event on the
  tour went from 50 KB of samples to 11 KB
  ([tools.md](docs/guide/tools.md#where-the-main-thread-was-stack-samples)).
- **"Take back" moved out of the way** (design
  [0084](docs/design/0084-a-take-back-button-out-of-the-way.md)): on the hand-over
  panel, "Take back" is a small button in the heading row, not the bottom button the user
  just pressed, and a press in the half second after the panel changed is ignored, so a
  double-click no longer hands control straight back. The message's time is beside the
  message ([tools.md](docs/guide/tools.md#taking-turns-with-the-user)).
- **`event_read` with `limit` 0** (design
  [0083](docs/design/0083-where-the-events-are-now.md)) returns no events, only
  `lastSequence` and whether any match: where the buffer is now, to wait from
  ([tools.md](docs/guide/tools.md#the-application-log-and-other-events)).

### Fixed

- **Ending a signal trace could crash the application:** Sonde put Qt's signal-spy
  callbacks back to none, which Qt may read again without checking, so a trace that ended
  inside a QML handler (during a dialog it opened, say), or while a worker thread emitted
  a signal, could crash Qt. The last trace now leaves an empty set
  ([what fired](docs/guide/tools.md#what-fired-signal_trace_start); design
  [0086](docs/design/0086-traces-in-the-order-signals-began.md)).

- **A data race when a traced object moves to another thread:** ending the trace wrote
  the object's event-filter list from the main thread while the object's new thread read
  it, and that thread warned "event filter cannot be in a different thread" on every
  event. A trace now takes its filter off as the object moves (design
  [0092](docs/design/0092-tools-that-do-what-they-say.md), finding 48;
  [tools.md](docs/guide/tools.md)).
- **`sonde call` with `key=value` words** said only that the arguments are not JSON. The
  error now gives the JSON object they mean, ready to paste, and other text that isn't
  JSON says the command takes one object, with an example
  ([using.md](docs/guide/using.md)).
- **Stack samples on Linux can no longer hang or crash a thread** that registers
  unwind information at run time, as Mesa's software OpenGL (llvmpipe) does for each
  shader (design [0093](docs/design/0093-unwinding-a-copy-on-linux.md)). On x86_64 and
  arm64 the signal handler copies the registers and the stack, and Sonde unwinds the
  copy afterwards, with its own reader of the unwind tables. Samples also go on past
  code Qt's QML JIT compiled, where they used to stop
  ([tools.md](docs/guide/tools.md#where-the-main-thread-was-stack-samples)).

- **Tools that did something other than they said** (design
  [0092](docs/design/0092-tools-that-do-what-they-say.md), phase 1). Three calls that
  used to succeed now fail, saying what's wrong: a point with `x` equal to the window's
  width (or `y` to its height), which is outside it
  ([tools.md](docs/guide/tools.md#coordinates-and-screenshots)); `state_wait` with a spec
  that doesn't parse, or is empty ([tools.md](docs/guide/tools.md#waiting-for-the-application));
  and a geometry value for `object_set` with a field missing or not a number, which
  was taken as 0. And without changing what an agent asks for: the pointer tools and
  `input_keys` and `input_text` no longer leave their modifiers in
  `QGuiApplication::keyboardModifiers()`; a window destroyed during a press no longer
  leaves its button held for the next one; a `BugRecorder` made before the standard
  tools no longer gives two recorders; `state_record` keeps hearing a path after an
  object along it changes; a trace's handlers no longer leave event filters on their
  objects; a Graphics View item's spec names the item's class, so a recording aims at
  it and not at the view; `object_tree` leaves out a hidden item; an item's view
  connects its `destroyed()` once, not once per time its items come back; a trust
  request's second round gets its own two minutes; `qml_eval` runs an expression in the
  type's own file only if that file has the name that was missing, so it doesn't run
  twice; and the QML debug lookup checks the siblings before an object, so it doesn't take
  a sibling for it.
- **A click that opened a modal dialog** with `exec()` didn't answer until the dialog
  closed, which only the agent could do (design
  [0092](docs/design/0092-tools-that-do-what-they-say.md), phase 2). An input tool now
  answers once the dialog's event loop has run for the settle time, naming the dialog, with
  `waiting` in its structured content; a dialog opened during the settle time is named
  too. While it is open, what the person does in it is no longer taken for Sonde's input
  by a recording. `input_scroll` goes through Qt's input path, so a window behind a modal
  dialog no longer scrolls, and a click or scroll into such a window says which dialog
  holds the input. When the hand-over panel's window closes during the user's turn, the
  `handover` event says so (`windowClosed`)
  ([tools.md](docs/guide/tools.md#where-did-the-input-go)). `input_drag` finishes a drag
  the application starts with `QDrag::exec()` where Qt runs the drag loop, as on X11,
  instead of answering with the drag still held
  ([tools.md](docs/guide/tools.md#driving-the-application)).
- **A Graphics View item in a zoomed view, or in a second view,** was clicked in the
  wrong place, and the reply never said the click missed (design
  [0092](docs/design/0092-tools-that-do-what-they-say.md), phase 3). An item is now aimed
  where it is drawn, through a view that shows it; one outside every view's visible part
  is an error; and a click whose point another item covers says it missed
  ([tools.md](docs/guide/tools.md#graphics-view-and-things-that-arent-qobjects)).
- **A property holding a large list,** or a long text in a cell, gave megabytes and
  stalled the application while it was converted. Values now have a size budget: 2,000
  characters of a string, 200 elements of a list or map, and a megabyte per reply, with a
  note saying the value was cut. It applies to `object_inspect`, the values `object_set`
  and `object_invoke` echo, `model_read`, `signal_watch` and `signal_trace`; a dynamic
  property's line in `object_inspect` is cut at 200 characters, as the others are
  ([tools.md](docs/guide/tools.md#long-values)).
- **`ui_template_save` compiled a template with trust off,** so a component it imported
  that wasn't trusted, which could name a C++ plugin in its `qmldir`, was loaded. Trust now
  stays on, and such an import refuses the save as it would refuse opening. The trust
  refusal and `sonde trust` name what a template imports from outside the libraries, which
  trust doesn't check
  ([qml-windows.md](docs/guide/qml-windows.md#imports-from-outside-the-libraries)).
- **A script's second `restart()` didn't start the application.** `sonde run`
  reused the process object of the copy before, which hadn't noticed that `stop` ended
  it; the script failed with that copy's exit status. Each start now has its own
  ([repro-scripts.md](docs/guide/repro-scripts.md)).
- **`sonde` could lose track of the copy it started** on Linux and macOS: it recorded
  the process's start time as local time, so `sonde stop` and `sonde status` run with
  another `TZ`, or on Linux after the clock was set, took it for someone else's process.
  It now records the start in a form neither changes (the boot's id and the ticks after
  boot on Linux, the kernel's start time on macOS), and still reads the old form
  ([agent-loop.md](docs/guide/agent-loop.md#things-that-go-wrong)).
- **`sonde-bridge` exited with status 0 when the application closed the connection**
  with requests unanswered, and without `--reconnect` the client never heard about
  them. Each now gets an error, and the status is 1
  ([reference.md](docs/guide/reference.md#piping-a-script-into-sonde-bridge)).
- **`input_click` couldn't click an action in an open menu** or in the menu bar: it said
  the action wasn't shown as a button. It now clicks the action's entry there, so
  `input_click` on `QAction[text=&File]` opens the File menu and on an action inside it
  runs it, with no note that the press missed. And with Qt 6.8, a click in a menu opened
  from the keyboard or by `object_invoke` closed it without choosing anything: Qt's
  menus wait for the pointer to move several times first. `input_click` now brings the
  pointer into a menu in a few steps, as a hand does
  ([tools.md](docs/guide/tools.md#menus-toolbars-and-shortcuts)).
- **`event_read` could skip an event** in WorkerThread mode. A read that found nothing
  said it had read up to the newest event, taken after the search; one added on another
  thread in between was never returned, and the next read, from that point, passed it by.
  `sonde view` lost the first of an application's events this way, which CI's Windows
  job showed as a failing viewer test
  ([tools.md](docs/guide/tools.md#the-application-log-and-other-events)).
- **`sonde view` could show another object's values** once the object a window showed
  was deleted and another was made at the same address. It now says the object went, as
  it does for any it can't read
  ([without-qt.md](docs/guide/without-qt.md#watching-a-daemon-sonde-view)).
- **Stack samples are safer** (design
  [0090](docs/design/0090-a-sampler-that-cant-hang.md)). On Linux:
  - a signal that arrived late could put one thread's stack under another thread's name;
  - a step of the wall clock could stretch or cut the wait for a sample;
  - a signal handler that never finished hung the sampler. Now sampling stops instead,
    and `app_status` says why.

  On macOS, naming a frame could read an image that had just been unloaded.

  On Windows (phase 2), the sampler unwound a thread's stack while the thread was
  suspended. If that thread held a lock the unwinder takes, neither ever ran again. It now
  copies the stack while the thread is suspended and unwinds the copy after resuming it.
  Modules are held while they are read, and frames are named in a DbgHelp session of
  Sonde's own ([tools.md](docs/guide/tools.md#where-the-main-thread-was-stack-samples)).
- **A kept object id could name another object.** An id is the object's address, so
  once the object was deleted, another made at the same address answered to its id,
  and `object_set`, `object_invoke` or a click acted on it. Sonde now refuses an id of
  an object that has gone, and gives a later object at a used address an id with a
  suffix, `@0x…~2` (design 0091,
  [tools.md](docs/guide/tools.md#object-specs)).
- **A client was told of list changes made before it connected,** in WorkerThread mode:
  tools and resources added before `listen*()` are announced on the server's thread's next
  turn, and a client that had connected by then was told of them, though its list already
  had them. A session or a `subscriptions/listen` is now told only of changes after it
  began ([reference.md](docs/guide/reference.md#if-the-main-thread-blocks-workerthread-mode)).
- **`input_click` on a tool bar's action** clicks its button there; before, it failed with
  "No integration knows where ... is on screen". An action only in a menu has no button,
  and the error now says to run it with `object_invoke` and `trigger`
  ([tools.md](docs/guide/tools.md#menus-toolbars-and-shortcuts)).
- **`layout_overflow` says how far past the ancestor that clips an item,** when that is
  nearer than the object asked about: the line's numbers are past the object asked about,
  which read as how much was cut off
  ([tools.md](docs/guide/tools.md#what-sticks-out)).
- **`app_status` right after a long call** said the main thread had not responded, in
  WorkerThread mode: a call that kept it busy also kept its heartbeat timer from firing.
  Starting a call, and finishing a tool added with `addTool()`, now count as a heartbeat
  ([reference.md](docs/guide/reference.md#if-the-main-thread-blocks-workerthread-mode)).
- **`--json` everywhere it is offered:** `sonde tools --json` prints the tools as the
  server lists them, and `sonde call TOOL --json` prints `{"text": ..., "images": [...]}`
  for a result without structured content, such as a screenshot; both printed text
  before. When a tool refuses an argument such as `path`, `sonde` says that it saves
  images itself, with `--image`. A failed smoke test in `tools/check.py` shows the checks
  that failed, not only its last lines
  ([using.md](docs/guide/using.md#trying-it-by-hand)).
- **`SONDE_TRACE` keeps what came before a restart:** the trace was started afresh each
  time the application started, so a run that restarted it lost everything before. It is
  now added to, after a `start` line with the process id and the time, and images saved
  beside it are numbered on from the last
  ([reference.md](docs/guide/reference.md#environment-variables)).
- An object that another thread had just moved to the main thread, returned by a roots
  provider, was read by Sonde with nothing ordering the read after the move: a data race,
  which ThreadSanitizer found in the chaos test. Sonde now orders itself after a finished
  move of each provider object before it uses it (design
  [0077](docs/design/0077-objects-that-move-to-the-main-thread.md),
  [extending.md](docs/guide/extending.md#objects-on-worker-threads)).

From a trial run of the tour, 2026-12-08:
- The tour's chapter 10 script called `start()`, which stopped the instance the tour was
  using, and left none running for chapter 11. It now runs against the window as it is,
  and the repro-scripts guide says that `start()` replaces a running instance
  ([repro-scripts.md](docs/guide/repro-scripts.md)).
- The tour's log events had no file or line when it was built without
  `CMAKE_BUILD_TYPE`: it now defines `QT_MESSAGELOGCONTEXT`, and the tools guide says how
  to keep them in a release build
  ([tools.md](docs/guide/tools.md#the-application-log-and-other-events)).
- `layout_explain` said "held at its minimumSize" for a widget held in one dimension
  only; it now says which, and the size ("held at its minimum height (26)").
- A binding made by `qml_eval` was reported later as bound at `:0`; its code is now named
  `sonde:qml_eval`.
- The tools guide says that a signal trace lists each signal when its slots have run, so an
  effect can come before its cause
  ([tools.md](docs/guide/tools.md#what-fired-signal_trace_start)).
- The tour gets `lastSequence` from `event_wait {"timeoutMs": 0}`, which sends no events,
  and its README says to build before starting the agent.

Limits in the protocol layer, from the full review of 2026-12-07 (design
[0074](docs/design/0074-protocol-limits.md)):
- A request cancelled with `notifications/cancelled` left its HTTP POST unanswered and its
  connection busy for ever, and lost the answers of every other request in its batch, over
  HTTP and on the local socket. A cancelled request is now left out of a batch's answer,
  and alone in a POST it gets error `-31004`
  ([reference.md](docs/guide/reference.md#a-cancelled-http-request-is-answered-with-error--31004)).
- HTTP input was kept without limit while a connection waited for an answer or streamed
  notifications. A busy connection is now left unread, and input on a stream closes it.
- A chunked HTTP body was decoded from its start on every read, which cost quadratic time
  for a body sent in many small chunks. Each part is now decoded once.
- An `initialize` sent as a notification over HTTP started a session that no client
  could use, holding one of the session slots for 30 minutes. It now gets `400`.
- `resources/read` and Sonde's own methods had no concurrency limit. They now count with
  tool calls against `maxConcurrentToolCalls`, and Sonde's own methods fail after
  `guiResponseTimeout` when the main thread doesn't start them, as reads do.
- Changing `sessionIdleTimeout` with `setLimits()` after `listenHttp()` took up to a
  minute to have effect. A timeout of 0 ended sessions at once; it now means they never
  expire.

### Development

- CI's lint job installs LLVM from apt.llvm.org's repository, with the signing key's
  fingerprint checked, instead of running the site's `llvm.sh` as root
  ([developing.md](docs/guide/developing.md#tests)).

- The tour with an agent as the user (design
  [0076](docs/design/0076-the-tour-with-an-agent-as-the-user.md), phase 1,
  `tests/tour-run/`): two headless Claude Code sessions take the guided tour with no
  person. One is the guide; the other is the user, who sees only screenshots and acts
  through X, in a container with a window manager. Run by hand; not part of `check.py`
  or CI ([developing.md](docs/guide/developing.md#tests)).

## 1.14.0 (2026-12-08)

Windows for a process without any: `sonde view` relays an agent to a daemon as
`sonde bridge` does, and opens the windows the agent asks for in a viewer of its own,
over copies of the daemon's objects (design
[0071](docs/design/0071-windows-for-a-process-without-any.md), phase 1).

### Added

- **`sonde view`** (design [0071](docs/design/0071-windows-for-a-process-without-any.md)):
  `sonde bridge` that can draw. For an application without windows, such as a daemon, it
  adds `ui_open`, `ui_close`, the `ui_template` tools, `window_list` and
  `window_screenshot`; their windows open in `sonde-viewer`, over copies of the
  application's objects that it reads with `object_inspect` and writes with `object_set`,
  and with the application's events. Its windows outlive a restart of the application:
  the viewer finds their objects again, and says on its event source `sonde-viewer` when
  it can't. New CMake option `SONDE_BUILD_VIEWER`
  ([without-qt.md](docs/guide/without-qt.md#watching-a-daemon-sonde-view)).
- **`sonde --local NAME bridge`** relays to that socket, with no project; it used to ignore
  `--local` ([agent-loop.md](docs/guide/agent-loop.md#3-choose-how-the-agent-connects)).
  So does `sonde --docker CONTAINER [SOCKET] [--user USER] bridge`, which ignored
  `--docker` before the command.
- **`object_inspect` as data** (design
  [0071](docs/design/0071-windows-for-a-process-without-any.md)): a request whose `_meta`
  has `"sonde/structured": true` gets the object's properties as structured content, the
  values in the form `object_set` takes back. Without it nothing changes
  ([tools.md](docs/guide/tools.md#object_inspect-as-data)).

## 1.13.0 (2026-12-08)

A gRPC server's loop: Sonde reaches a thread that waits in a gRPC completion queue's
`Next()`, by waking it through the queue itself (design
[0068](docs/design/0068-sonde-in-code-that-isnt-qt.md), phase 2).

### Added

- **A gRPC server's loop** (design [0068](docs/design/0068-sonde-in-code-that-isnt-qt.md),
  phase 2): `Sonde::CompletionQueuePort` (`<sonde/grpc.h>`, header-only) is a thread port
  for a loop that waits in a gRPC completion queue's `Next()`. Sonde wakes it with an alarm
  on the same queue, one at a time however many requests come in. New example
  `examples/grpc-server`, built with the new CMake option `SONDE_BUILD_GRPC_EXAMPLE`, and
  CI builds and tests it on Linux against Ubuntu's gRPC
  ([without-qt.md](docs/guide/without-qt.md#a-grpc-servers-completion-queue)).

## 1.12.0 (2026-12-07)

Timing marks, and Sonde in a process with no Qt of its own (design
[0068](docs/design/0068-sonde-in-code-that-isnt-qt.md)). The pointer tools say what stopped
hover rather than claim it was delivered (design
[0070](docs/design/0070-hover-that-was-delivered.md)), and `sonde` trusts
`.sonde/state/endpoint.json` less (design
[0069](docs/design/0069-trusting-the-endpoint-file.md)). The rest comes from a full review of the
repository: crashes and undefined behaviour, flaky tests, packaging on Windows and inside an
application's build, and security fixes in the bug recorder, repro scripts, bash completion
and `sonde`'s handling of links.

### Added

- **Timing marks** (design [0068](docs/design/0068-sonde-in-code-that-isnt-qt.md)):
  `Sonde::mark(name, id)` (`<sonde/marks.h>`, no Qt types) records a point in time from
  any thread, without waiting. The new tool `mark_read` reads them; an application lists
  it only once it has taken a mark. `sonde marks` matches marks by id across applications
  and times each leg of a round trip, refusing marks from different clocks
  ([without-qt.md](docs/guide/without-qt.md#timing-marks)).
- **Sonde::Embedded** (design [0068](docs/design/0068-sonde-in-code-that-isnt-qt.md)):
  Sonde in a process with no Qt of its own. `Sonde::EmbeddedServer` runs Qt and Sonde's
  server on a thread of their own, behind headers with no Qt types; the application shows
  its state through thread ports. New CMake option `SONDE_BUILD_EMBEDDED`, package
  component `Embedded`, and the example `examples/plain-server`
  ([without-qt.md](docs/guide/without-qt.md#a-server-with-no-qt-sondeembedded)).

### Changed

- **The CMake package finds any newer 1.x:** `find_package(Sonde 1.8)` finds 1.12, so an
  application no longer has to raise that line for every minor release. A program already
  built still needs the minor version it was built with: a shared library's version stays
  `major.minor` (design [0031](docs/design/0031-public-api-for-1-0.md),
  [reference.md](docs/guide/reference.md#stability)).
- **CI runs on pull requests and on `master`,** no longer on every push to every branch,
  and `master` takes changes only through a pull request whose checks pass, with a linear
  history ([developing.md](docs/guide/developing.md#continuous-integration)).
- **A `ThreadPort` looks up its thread only once Qt has started,** so a process without
  Qt can make one before Sonde::Embedded starts. In a Qt application nothing changes.
- **stream-player** marks each packet its decoders decode (`decode.start`,
  `decode.done`).
- **The pre-push hook** checks nothing for a push that only deletes branches
  ([developing.md](docs/guide/developing.md)).
- **`sonde` trusts `.sonde/state/endpoint.json` less** (design
  [0069](docs/design/0069-trusting-the-endpoint-file.md)): it reads the file only in its
  project (the one `--config` names, or the nearest `.sonde/config.json`), not from any
  directory above, and refuses one that names a URL on another machine, or that another
  user owns. A cloned checkout could commit one that sent `SONDE_TOKEN` elsewhere, a
  checkout nested in another drove the outer one's application, and `--config` was
  ignored. What `sonde` writes there keeps working
  ([agent-loop.md](docs/guide/agent-loop.md#3-choose-how-the-agent-connects)).

### Fixed

- **The pointer tools no longer claim hover that wasn't delivered** (design
  [0070](docs/design/0070-hover-that-was-delivered.md)). While an item in a scene or a
  widget has grabbed the mouse, or a popup is open, Qt delivers no hover; the "Hover:"
  line said "entered" anyway, then nothing once the hover did arrive. It now names what
  stopped hover, and compares each reply with what the last one reported. A new
  `GuiIntegration::hoverBlocker()` hook says what stops hover, and tools.md says why
  `QCursor::pos()` doesn't follow the pointer offscreen
  ([tools.md](docs/guide/tools.md#where-is-focus)).

From the review before 1.12.0 (see "Making a release" in
[developing.md](docs/guide/developing.md#making-a-release)):

- **Marks** are read whole on processors that reorder stores (ARM): a slot's writer now
  orders its "being written" flag before the mark. A mark taken as its thread ends, after
  the thread's ring was given back, is dropped instead of written to a ring another thread
  may have. `mark_read` costs less: it copies only the marks it was asked for. A thread
  stalled half-way through a mark no longer holds back the marks after ones already lost.
  Threads still running keep their names however many have come and gone.
- **`mark_read` with a cursor from an earlier run** of the application reads from the start
  of this run and says `"restarted": true`, instead of reporting a huge number of marks
  lost; `sonde marks` notes it ([without-qt.md](docs/guide/without-qt.md#reading-marks-mark_read)).
- **Sonde::Embedded** sets the HTTP token before it listens, as `listenFromEnvironment()`
  now does with `SONDE_TOKEN`: neither answers a moment without it. A second `start()`
  after `stop()` says that Sonde starts once per process, instead of blaming another use
  of Qt ([without-qt.md](docs/guide/without-qt.md#a-server-with-no-qt-sondeembedded)).
- **A thread port on another thread** learns that Qt has started without reading Qt's
  application pointer as Qt writes it.
- **`sonde` makes `.sonde/state/images/` only for an image:** in a read-only project,
  tool calls without images work again.
- **`window_screenshot` of an object with no area** says so, instead of blaming a clipping
  ancestor; `object_at` refuses a point on the window's right or bottom edge, which is
  outside its pixels.
- **The plain-server example** no longer dies of SIGPIPE when a client goes while it sends.

From the full review of 2026-12-07, crashes and undefined behaviour:

- **A request on the local socket while a tool runs an event loop** (a modal dialog, say)
  is answered in that loop. Before, on Unix, it waited for the client's next message, and
  where the socket did read it, the line being handled could be handled again.
- **A thread port ends only once a wake call running on another thread has returned,**
  and a setWake() waits for the old wake function in the same way (not for the new one,
  which a request may already be calling). Sonde no longer calls a wake function, or keeps
  a copy of it, after the port that set it has gone.
- **A thread port's object read whose call ended meanwhile** (the time limit) no longer
  reaches the call's deleted context.
- **A server with a worker thread** drops posts to that thread once it has ended, instead
  of sending them to its deleted context during `~Server`.
- **Log capture and the thread port registry** are never destroyed, so a message logged
  or a port ended while the process exits no longer uses freed state.
- **A signal watch ending with its server:** an emission still on its way, from a worker
  thread or queued, is dropped instead of reaching the deleted `signals` source.
- **The hand-over panel** goes with its server, instead of reading the state it shows after
  the server has gone.
- **A window's `sonde` object** (design [0034](docs/design/0034-instruments.md)):
  `sonde.model()` no longer hands a model without a parent to QML's garbage collector,
  and an object of `sonde.objects` deleted while the window is open becomes `null`.
- **`qml_eval` refuses an object of another thread,** as `ui_open` does, instead of
  evaluating on it from the main thread.
- **`object_invoke` passes a `QVariant` parameter** the variant itself, not the value in it.

From the full review of 2026-12-07, tests:

- **An HTTP keep-alive connection** whose call took longer than `requestTimeout` is no
  longer closed the moment its answer is sent, when the idle sweep ran before the
  connection's timer was restarted.

From the full review of 2026-12-07, packaging:

- **`add_subdirectory(sonde)`** stops with a message saying what to do, instead of failing
  to link: Sonde's build directory would be `build/sonde`, where the `sonde` program goes.
  The README now shows `add_subdirectory(third_party/sonde)`, as
  [using.md](docs/guide/using.md) does.
- **Sonde inside an application's build** no longer adds its `docs`, `clang-tidy` and
  `coverage` targets, which clashed with an application's own.
- **An installed QuickJS** is used only if it has the pinned release's minor version;
  another one stops the configure with a message, instead of building `sonde run` against
  an API it wasn't written for ([developing.md](docs/guide/developing.md#build)).
- **clang-cl** gets no strict warning set, as MSVC: its `-Wall` is `-Weverything`.
- **`tools/check.py`'s smoke-test time limit** ends the applications the smoke test
  started too, not only the test.
- **A shared Sonde::Gui links on Windows:** it called four functions of
  Sonde::Core's that the DLL didn't export.
- **CI builds Sonde shared on Windows,** the only build with its DLL exports and
  Sonde::Embedded, and installs it for the package test. Linux's shared build hides
  what isn't exported, so a missing export fails there too.

### Security

From the full review of the repository (2026-12-07):

- **bash completion** no longer runs commands hidden in a name. It used to hand the
  application's tool names and the library's template names to `compgen -W`, which
  expands them, so a template named `$(…).qml` in a cloned checkout ran when you pressed
  Tab. `sonde __complete` now offers only plain names.
- **`sonde migrate` and `sonde start`** remove a link to a directory, never what it points
  at: a checkout holding `.qtmcp-run` or `.sonde/state/images` as a link to another
  directory used to have that directory emptied. `sonde` refuses a `.sonde/state` that is
  a link, which would have it write and delete wherever the link leads.
- **A link in a QML library** needs trust for what it leads to, as any other library file
  does. A template or a `components` directory linked to somewhere else used to open
  without asking ([qml-windows.md](docs/guide/qml-windows.md#trusting-templates)).
  `sonde trust --all` leaves links out, so a link back to its own directory no longer
  makes it crash.
- **The bug recorder** keeps every character typed into a password field out of the
  recording. A character typed with AltGr (Windows) or Option (macOS) used to be recorded
  as a key. A shortcut there, such as Command+V, is still a step.
- **A repro script's notes** stay in their comments: a line break in a note, in the
  tester's "What went wrong" or in what the application logged used to put the rest of
  it into the script as code. A recorded step whose call isn't a tool's name stays a
  comment too.
- **`sonde stop`** stops only a process whose start time it recorded: a `pid` file without
  one could have named anyone's process.
- **`sonde --url https://…`** is refused, instead of being sent as plain HTTP with the
  token ([using.md](docs/guide/using.md#trying-it-by-hand)).
- **CI:** the docs workflow gives its Pages permissions to the deploy job alone, the chaos
  workflow checks its inputs before using them, and third-party actions are pinned to a
  commit.

## 1.11.1 (2026-12-06)

Fixes from the tour's run on Windows: `object_at` no longer answers a point outside the
window as if it were on it, and a screenshot of a partly clipped object shows the part that
can be seen. `sonde` keeps its screenshots in the project's `.sonde/state/images/` instead
of the working directory, and reads its options after the command too. For contributors,
Doxygen 1.17.0, as 1.18.0 crashes on Apple silicon.

### Changed

- **Where `sonde` saves images** (design
  [0067](docs/design/0067-where-sonde-saves-images.md)): in a project, `sonde call` and
  `sonde run` save a tool's images in `.sonde/state/images/`, which git leaves out, not
  the working directory; `sonde start` and `restart` empty it. Outside a project they go
  to the working directory, as before. The new option `--image-dir DIR` puts them
  elsewhere: `--image-dir .` keeps the old place. The options may now follow the command
  (`sonde call window_screenshot '{}' --image shot.png`), and `sonde call` refuses a word
  it doesn't expect, which it used to drop without a word
  ([using.md](docs/guide/using.md#trying-it-by-hand)).

### Fixed

- **A screenshot of a clipped object** (design
  [0066](docs/design/0066-clipped-objects-and-points-outside.md)): `window_screenshot`
  with `object` cropped to the object's whole rectangle, even where a parent or the
  window's edge cut it off, and stretched the image when it passed the window's edge. It
  now shows the visible part, and says how much is visible, what cuts it off and where the
  whole object is; an object none of which is visible is refused
  ([tools.md](docs/guide/tools.md#coordinates-and-screenshots)).
- **`object_at` at a point outside the window** answered the window itself, as if the
  point were on it. It now fails, as `input_click` does.

### For contributors

- **Doxygen 1.17.0:** `mise.toml` installs it and CI checks with it. Doxygen 1.18.0
  crashes in most runs on Apple silicon, which stopped pushes at random (fixed for
  Doxygen 1.19.0, not yet released); CMake now warns
  when it finds that version there, and the hooks no longer retry Doxygen
  ([developing.md](docs/guide/developing.md#documentation-comments)).
- The chaos test keeps an HTTP client that ended its session until its DELETE has
  finished. Destroying it earlier raced with Qt's HTTP thread, which ThreadSanitizer
  found.

## 1.11.0 (2026-12-06)

Threads that loop on work of their own, without an event loop, can let Sonde in at safe
points, or publish snapshots for threads that must never wait (design
[0062](docs/design/0062-threads-without-an-event-loop.md)). `app_freeze` blocks a thread on
purpose, to check what an application, or an agent's plan, does about a hang (design
[0063](docs/design/0063-a-stall-on-purpose.md)). QML in a `QQuickWidget` can now be driven
like QML in a window of its own (design [0065](docs/design/0065-qml-in-a-qquickwidget.md)).
And there is a tour: start your agent in `examples/tour` and ask it for one (design
[0064](docs/design/0064-a-guided-tour.md)).

### Added

- **Threads without an event loop** (design
  [0062](docs/design/0062-threads-without-an-event-loop.md)), in `<sonde/threadport.h>`, a
  header with no Qt types. A thread that loops on work of its own makes a
  `Sonde::ThreadPort` and calls `pump()` between pieces of work: `object_inspect`,
  `object_set`, `object_invoke` and `signal_watch` then reach its objects, and its QObjects,
  on that thread. A thread that must never wait publishes a `Sonde::Snapshot`, which Sonde
  shows with its age. stream-player's decoders and audio device use them
  ([extending.md](docs/guide/extending.md#threads-without-an-event-loop)).
- **`app_freeze`: a stall on purpose** (design
  [0063](docs/design/0063-a-stall-on-purpose.md)). It blocks the main thread, or the thread
  of a given object (with an event loop, or a port), for up to 60 s. It answers first, so the
  agent can act while the thread hangs. The `stalls` events it causes, and `app_status`, say
  `"cause": "app_freeze"` ([tools.md](docs/guide/tools.md#a-stall-on-purpose-app_freeze)).
- **QML in a `QQuickWidget`** (design
  [0065](docs/design/0065-qml-in-a-qquickwidget.md)) works as QML in a window of its own:
  its items are below the widget in the object tree, input, hover and focus reach them
  through the widget, and `object_at`, screenshots and `layout_overflow` place them in the
  widget's window. Before, input to them failed, saying a hidden window wasn't visible. An
  application installs both integrations
  ([using.md](docs/guide/using.md#step-2-create-the-server-in-your-code)); a new hook,
  `GuiIntegration::embeddedWindow()`, lets a toolkit of your own do the same
  ([extending.md](docs/guide/extending.md#teaching-the-tools-a-toolkit-of-your-own)).
- **The tour** (design [0064](docs/design/0064-a-guided-tour.md)): start your agent in
  `examples/tour` and ask it for the tour. It follows `TOUR.md` there, in an application
  built for it, and shows each part of Sonde working, in eleven short chapters that you
  choose from; it follows them only when asked. `tour.js` makes every chapter's calls in
  the smoke test, and a unit test checks that every tool is in a chapter
  ([using.md](docs/guide/using.md#the-tour)).

### Changed

- **The local and HTTP transports flush each answer as they write it,** rather than when
  the event loop next runs: in ServerThread mode an answer is out before the main thread
  blocks again, as after `app_freeze`'s.
- **Shorter descriptions** of `app_status`, and of `sinceSequence` and `ongoingAfterMs`, to
  keep the tool list within its budget, now 23,400 bytes.

### Fixed

- **`sonde restart` on Windows** could refuse to start, saying something else was
  listening on the application's local socket: it took the copy it had just stopped for
  gone when its exit code was set, before Windows had closed its named pipe. It now waits
  until the process has ended.

## 1.10.0 (2026-12-06)

A stall that lasts is reported while it lasts, with the stack of every thread, so both
halves of a deadlock show, and an agent waiting on `stalls` hears about a freeze that never
ends (design [0061](docs/design/0061-stalls-while-they-last-and-every-thread.md)). It also
fixes a regression of 1.9.1 in the `sonde` command, where a call made while another ran was
refused, and races that a new sweep of every tool against worker threads found (design
[0060](docs/design/0060-every-tool-on-worker-threads.md)).

### Added

- **A stall that lasts is reported while it lasts, with every thread's stack** (design
  [0061](docs/design/0061-stalls-while-they-last-and-every-thread.md)). Once the main thread
  has been blocked for 2 s, the `stalls` source says so, with its samples so far and one
  stack of each other thread, named, with idle ones folded: both halves of a deadlock show.
  `app_status` and the answer to a call that blocked the main thread show the threads too.
  `StackSampling::MainThread` and `SONDE_STACK_SAMPLES=main` keep sampling to the main
  thread; `app_stall_arm`'s `ongoingAfterMs` and `StallEventSource::setOngoingAfter()` set
  when ([tools.md](docs/guide/tools.md#a-stall-that-lasts-and-every-thread)).
- **The stream-player example's `stallWithPool(ms)`** deadlocks its main thread with a
  pool thread for a while, to see how Sonde shows it
  ([tools.md](docs/guide/tools.md#a-stall-that-lasts-and-every-thread)).

### Fixed

- `object_set` could rename an object of a worker thread, on that thread, while Sonde read
  its name from the main thread: a race the chaos test found. It now refuses
  ([tools.md](docs/guide/tools.md#applications-with-worker-threads)).
- `signal_watch` on an object of a worker thread connected from the main thread while that
  thread could be emitting: its first emission could reach the watcher before the watcher
  was fully visible to that thread (ThreadSanitizer, in the smoke test's tool sweep). It now
  connects on the object's thread
  ([tools.md](docs/guide/tools.md#applications-with-worker-threads)).
- Since 1.9.1, a `sonde` call made while another was still running, such as `app_status`
  while a call hangs, was refused with "A call with this id is still in progress": every
  call `sonde` makes shares the checkout's session, and they all used the same id. Each
  now has its own.
- `qml_binding`, `ui_open` (an object it is given) and the model tools read an object of a
  worker thread from the main thread; they now refuse it, as the state tools do since
  1.9.1 ([tools.md](docs/guide/tools.md#applications-with-worker-threads)). The new tool
  sweep found them.
- Ending a signal watch or trace no longer touches the watched object: on another thread
  it could be being destroyed at that moment. It is disconnected through the connection
  itself, which Qt makes safe from any thread. When the server goes, watchers and trace
  handlers go with their objects, not while a worker thread may still emit into them.

### For contributors

- **Every tool against worker threads** (design
  [0060](docs/design/0060-every-tool-on-worker-threads.md)): the smoke test calls every
  tool against the stream-player example, on the whole application, an object of a worker
  thread and a main-thread object, and fails if a tool has no entry in
  `tests/smoke/sweep.py`. The chaos test's application has worker threads, one without an
  event loop. ThreadSanitizer runs on every push, the chaos test included, against the Qt
  built with it ([developing.md](docs/guide/developing.md#threadsanitizer-on-every-pull-request)).

## 1.9.1 (2026-12-06)

Fixes from a review of the whole repository: chiefly, the state tools no longer read the
worker objects 1.9.0 made reachable from the main thread. A stalls event says when the
stall began. Also a code of conduct, and the agent-instructions template's advice from the
stream-player field test.

### Fixed

- A `stalls` event now says when the stall began (`beganAt`), as it comes only once the
  stall is over: a script can tell a block from before its actions, such as the
  application's start. The repro-scripts example's `stress.js` counted one as a freeze
  during its orders ([tools.md](docs/guide/tools.md#the-application-log-and-other-events)).

From a review of the whole repository:

- `state_snapshot` and `state_diff` read the properties of worker objects a roots provider
  hands Sonde from the main thread, racing with their threads; `state_wait` and
  `state_record` did for one they named, and `action_list` and the bug recorder read
  their children. They now list such an object without its properties, or refuse it
  ([tools.md](docs/guide/tools.md#applications-with-worker-threads)).
- Ending a signal watch or a signal trace could free it while a worker thread was emitting
  into it. It is now disconnected at once and freed when its object is destroyed.
- On the local socket, a message over `maxRequestBytes` that arrived whole in one read was
  accepted; it now closes the connection, as the limit says.
- While the main thread was blocked in ServerThread mode, events from other threads
  waiting to be sent as notifications grew without limit; they are now kept to the event
  buffer's size.
- An empty batch on the local socket got no answer, and an entry that isn't an object was
  dropped; both are now answered with an error, as over HTTP.
- A tool call with the id of one still in progress is refused, instead of taking its
  place.
- An HTTP `DELETE` could end a session of the local socket.
- `qml_eval` could say an expression that finished just as its time ran out was
  interrupted.
- `sonde start` took any number as `readyTimeout`, and an infinite or huge one was
  undefined behaviour; it must now be from 0 to 86400 seconds
  ([agent-loop.md](docs/guide/agent-loop.md)).

### Documentation

- The [agent-instructions template](templates/agent-instructions.md) says what happens to a
  call that blocks the main thread, and points at `state_record` for values that change
  over time, as the [stream-player field test](docs/field-tests/stream-player.md) asked.
- A [code of conduct](CODE_OF_CONDUCT.md), the Contributor Covenant 2.1, with reports made
  privately through GitHub. Questions and ideas go to
  [Discussions](https://github.com/asgeir/sonde/discussions).
- The README starts with a real exchange from a walkthrough, and says how Sonde is made.

## 1.9.0 (2026-12-06)

Sonde reaches into applications that do their work on worker threads. An application
hands Sonde its worker objects, and the object tools read, write and call them on their
own thread, and watch their signals (design
[0059](docs/design/0059-objects-on-worker-threads.md)). In WorkerThread mode, a call that
blocks the main thread, such as a method that deadlocks, now gets an answer after 30 s,
with where the main thread is, instead of waiting for ever (design
[0058](docs/design/0058-a-call-that-blocks-the-main-thread.md)). Both come from a field
test on a new example, a media pipeline on worker threads.

### Added

- **Objects on worker threads** (design
  [0059](docs/design/0059-objects-on-worker-threads.md)): an application hands Sonde its
  worker objects with a roots provider. `object_tree` shows each with its thread;
  `object_inspect`, `object_set` and `object_invoke` do their work on the object's own
  thread, through its event loop, and say clearly when it has none; `signal_watch` records
  their emissions on the emitting thread. Until now Sonde couldn't reach them, and reading
  one from the main thread would have raced with it
  ([tools.md](docs/guide/tools.md#applications-with-worker-threads)).
- **A bare object name with dots is a spec** (`s1.video.1.decode`), the same as
  `#s1.video.1.decode` ([tools.md](docs/guide/tools.md#object-specs)).

- **A call that blocks the main thread gets an answer** (design
  [0058](docs/design/0058-a-call-that-blocks-the-main-thread.md)): in WorkerThread mode,
  when the main thread has been blocked for 30 s while a call it started is in flight,
  such as `object_invoke` of a method that deadlocks, Sonde answers the call itself, with
  where the main thread is. Until now such a call waited until the main thread came back,
  which might be never. `ServerLimits::blockedCallTimeout` sets the time; if the call
  finishes later, the `stalls` event that ends the block says how
  ([reference.md](docs/guide/reference.md#if-the-main-thread-blocks-workerthread-mode)).

- **A media pipeline on worker threads,** `examples/stream-player` (design
  [0057](docs/design/0057-a-pipeline-with-worker-threads.md)): network sessions, decoders,
  an audio queue, an audio device on a thread without Qt, a thread pool, and stages that can
  be inserted while it runs, all simulated. It is the subject of a field test of what Sonde
  should do for such applications. [tools.md](docs/guide/tools.md#applications-with-worker-threads)
  says what Sonde sees of worker threads today.

### Fixed

- `sonde bridge` could use the bridge after destroying it: when it ended for another
  reason than stdin closing, its stdin reader, which can't be stopped, could still hand
  it a line. ThreadSanitizer found it. The reader now stops handing lines once the bridge
  has ended.
- The stream-player example played nothing, for ever, when its network started more than
  about 0.2 s after the session opened, as it can on a busy machine: the packets were
  stamped from the network's start but played by the session's clock, so they all came
  late and were dropped. They are now stamped on the session's clock.
- In WorkerThread mode, `signal_unwatch` could answer before the watch had ended, so an
  emission just after it was still recorded. The watch is now disconnected before the
  answer.

### Documentation

- [docs/field-tests/stream-player.md](docs/field-tests/stream-player.md): a field test of
  Sonde on the stream-player example, with eight agent runs fixing planted bugs on worker
  threads: what they reached for and couldn't get, and what Sonde should change.

## 1.8.0 (2026-12-05)

Testers can record a bug in a QA build: the application offers "Record a bug", and what
the tester did becomes a repro script, saved with their note, the build, a screenshot and
the application's own context (design
[0055](docs/design/0055-recording-a-bug-in-a-qa-build.md)). The documentation moves to a
new website, with search, light and dark, every design document, and a player that
replays a real session on the home page (design
[0056](docs/design/0056-a-website-for-people-and-agents.md)). A new example shows how to
stress-test a UI with a repro script.

One change in what tools say: a window now has one id in every reply. The `QWindow`'s id
still finds it.

### Added

- **Testers record bugs in QA builds** (design
  [0055](docs/design/0055-recording-a-bug-in-a-qa-build.md)): `BugRecorder`
  (`<sonde/bugrecorder.h>`) lets an application offer "Record a bug". The hand-over panel
  says it records; "Stop and save" writes a folder with the repro script, what the tester
  said went wrong, the build, a screenshot of the end, and the application's own context
  (values and files, from a provider called at the start and the stop), or gives it to the
  application's own bug reporter. The server never listens and has no tools beyond the
  event tools every server has ([release.md](docs/guide/release.md#recording-bugs-in-qa-builds),
  [replaying](docs/guide/repro-scripts.md#recordings-from-testers)).
- **A new website** (design [0056](docs/design/0056-a-website-for-people-and-agents.md)),
  built with Astro Starlight: a home page that shows Sonde working, a sidebar that reaches
  every guide, walkthrough, field test and design document, search, and light or dark as
  the reader chooses. Its session player replays the invisible-overlay walkthrough, tool
  call by tool call, with the screenshots. The guides stay Markdown in `docs/`; old
  addresses redirect ([developing.md](docs/guide/developing.md#the-website)).
- **`SONDE_TRACE`:** a server writes every request and reply to a file, one JSON line
  each, with the images from replies saved beside it, for walkthroughs and demonstrations
  ([reference.md](docs/guide/reference.md#environment-variables)).
- **A stress test as a repro script:** `examples/repro-scripts/stress.js` places 300
  orders in acme-orders, checking for freezes, warnings and rounds that get slower, or
  takes random actions from a seed, checking the form's rules after each; a failure says
  how to replay it ([repro-scripts.md](docs/guide/repro-scripts.md#stress-testing-the-ui)).
- `Sonde::reproScript()` (`<sonde/reproscript.h>`, Sonde::Core): the script writer of
  `sonde record`, now in the library, which both use
  ([release.md](docs/guide/release.md#recording-bugs-in-qa-builds)).

### Changed

- **One window, one id:** window lines (`Clicked at ... in @0x... QMainWindow "Acme
  Orders"`), `window_list`'s `id` and `model_locate`'s `window` give the id of the object
  the tree shows for the window, not the `QWindow`'s, so a window has the same id in every
  reply. The `QWindow`'s id still finds it.
- The invisible-overlay walkthrough was run again as one session, so its ids, times and
  columns agree.
- The documentation's landing page speaks to readers; its file tree and the rules for
  changing the documentation moved to CONTRIBUTING.md.
- The API reference has a light and dark switch.
- The hand-over panel's texts come from its state, so the bug recorder's panel and the
  agent's are drawn by the same code in Qt Widgets and Qt Quick.

### Fixed

- A recording stopped right after a step now has the application's log lines from that
  step: the log source queues them, and they were gathered before they arrived.

## 1.7.1 (2026-12-05)

1.7.0 with a fix found while releasing it: walking a large Graphics View scene grew
faster than the scene. 1.7.0 was tagged but not published; use 1.7.1, and see 1.7.0
below for what is new since 1.6.

### Fixed

- **`object_tree` over a large Graphics View scene grew faster than the scene:** each
  item's stand-in was looked for in a list of all of them, so 16,000 items took three
  times as long as they should (1.7 s, now 0.5 s), and more as the scene grew. Since 1.6.0.
  The test that should have caught it compared sizes too close together to tell linear
  from worse on a fast machine; it now compares 2,000 items with 16,000.

## 1.7.0 (2026-12-05)

Tagged but not published: release CI found the bug fixed in 1.7.1.

A documentation and maintenance release. Every feature is now explained in a guide, not
only in the changelog, and listed on one page, with a short version in the README; the
guide text that 1.4 to 1.6 had made wrong is corrected (design
[0054](docs/design/0054-every-feature-in-a-guide.md)). For agents, the website has the
user guides in one Markdown file, most needed first, for when only one page can be
fetched; for people, the design documents are on the website. New checks keep it so: a
public header, `sonde` command, environment variable or CMake option that no guide
names, or a new feature whose changelog entry links to no guide, fails CI.

Nothing in the libraries, the tools or the `sonde` command changed.

### Added

- **Every feature in one list** (design
  [0054](docs/design/0054-every-feature-in-a-guide.md)): [features.md](docs/guide/features.md)
  lists everything Sonde can do, grouped, each with a link to where it is explained, and
  the README has a short version. Features that were only in the changelog are now
  explained in the guides: Sonde's helpers and writing a toolkit integration of your own
  ([extending.md](docs/guide/extending.md#using-sondes-helpers-and-toolkits-of-your-own)),
  approving and listing clients, `sonde --version` and commands of your own, the build
  options, and the pointer tools' and `object_set`'s arguments
  ([tools.md](docs/guide/tools.md#driving-the-application)).
- **The documentation in one file for agents** (design
  [0054](docs/design/0054-every-feature-in-a-guide.md)): the website has `llms-full.txt`,
  the user guides in one Markdown file, most needed first, for an agent that can fetch
  only one page ([for-agents.md](docs/guide/for-agents.md#where-to-read-more)). The design
  documents are on the website too.

### Changed

- The README's tool table names each group's tools; what they do is in the new Features
  section and in [tools.md](docs/guide/tools.md).
- New checks, run before every push and in CI: every public header, `sonde` command,
  environment variable and CMake option is named in a user guide, each new changelog
  entry under "Added" links to one, and the website's agent file is whole
  ([developing.md](docs/guide/developing.md)).

### Fixed

- Guide text that 1.4 to 1.6 had made wrong: containers.md said the bridge ends when
  the container restarts, tools.md that scene items aren't objects Sonde sees, and
  reference.md that a check box must be clicked near its left edge.

## 1.6.0 (2026-12-05)

What an agent's report from a Graphics View application asked for. Graphics View items,
which aren't QObjects, appear under their view as stand-ins that every tool works on, and
an application can give stand-ins to anything else it draws (design
[0052](docs/design/0052-objects-that-arent-qobjects.md)). Focus is followed to where it
really is, through scenes and proxied widgets, each change of focus is an event, and the
pointer tools say what hover entered and left (design
[0053](docs/design/0053-focus-and-hover.md)). Sonde makes fewer assumptions about the
application: it builds and works without RTTI or exceptions. And `sonde bridge --docker`
stays connected while the container or the application restarts (design
[0051](docs/design/0051-a-docker-bridge-that-stays.md)).

Nothing is removed or renamed. What behaves differently: `sonde bridge --docker` relays
to `sonde-bridge` in the container (1.4 or newer) instead of handing over to
`docker exec`, and its `--timeout` applies to the first wait only; the pointer tools'
replies may end with a "Hover:" line; and the event tools have a `focus` source.

### Added

- **Graphics View items, and things that aren't QObjects** (design
  [0052](docs/design/0052-objects-that-arent-qobjects.md)): items of a `QGraphicsView`
  appear under it as *stand-ins*, QObjects Sonde keeps for them, so `object_tree`, specs,
  `object_inspect`, `object_set`, `object_at` (which also names the other items under the
  point), the input tools and screenshots all work on them, plain `QGraphicsItem`s
  included. An application gives stand-ins to anything else, such as the parts an item
  paints, with `ObjectTree::standIn()` (`<sonde/standin.h>`), and names its item classes
  with `nameGraphicsItemType()`, which works without RTTI. A new hook,
  `GuiIntegration::objectsAt()`. A new example, `examples/graphics-scene`.
- **Focus followed to where it is, and hover** (design
  [0053](docs/design/0053-focus-and-hover.md)): `app_info` adds `focus`, the chain from
  the deepest object with focus up (a scene's focus item, a proxied widget's own focus
  widget), and the keyboard tools' "Focus:" line names the deepest. A new `focus` event
  source, always on, has an event for each change, with Qt's reason and both chains, so
  a missing focus-out shows. The pointer tools add a "Hover:" line saying which items
  that react to hover the pointer entered and left. New hooks,
  `GuiIntegration::focusBelow()` and `GuiIntegration::hoverAt()`.

### Changed

- **`sonde bridge --docker` stays** (design
  [0051](docs/design/0051-a-docker-bridge-that-stays.md)): instead of handing over to
  `docker exec`, it relays the client to `sonde-bridge --reconnect` in the container. A
  client started before the container is answered, and told its tool list changed when the
  container and the application are up; a container that restarts is found again. The
  container needs `sonde-bridge` 1.4 or newer, and says so if it is older. `--timeout`
  now applies to the first wait only.

### Fixed

- **An application built without RTTI or exceptions can use Sonde:** the libraries no
  longer use `dynamic_cast`, so they build and work with `-fno-rtti -fno-exceptions`
  (MSVC: `/GR-`, no `/EHsc`), as does `sonde-bridge`. The `sonde` command, which uses
  exceptions inside, turns them back on for its own sources, so the application's flags
  don't break its build. A new CI job builds and tests everything this way.
- **A bridge that gives up says why to the client:** requests outstanding when
  `sonde-bridge` can't connect, for a reason waiting won't change (permission, a fatal
  error), are answered with that reason, not left unanswered.

## 1.5.0 (2026-12-04)

What an agent's report from a Graphics View application, a usability review of the website
and our own use showed. An agent and its user can now take turns in the application: a
panel in the window says who has control and what the agent is doing, and the user can
show the agent what they mean, recorded as steps (designs
[0048](docs/design/0048-handing-control-between-user-and-agent.md) and
[0049](docs/design/0049-show-me-recording-the-users-turn.md)). Replies cost less:
screenshots are smaller by default (design
[0045](docs/design/0045-smaller-screenshots-by-default.md)), stack samples fold library
frames, and `state_diff` folds what a popup or a window shares with its contents. The
`sonde` command reaches a local socket or a container (design
[0047](docs/design/0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md)), a
spec can name the nearest ancestor (design
[0050](docs/design/0050-the-nearest-ancestor-in-a-spec.md)), and an agent asked for
feedback knows what to answer (design [0046](docs/design/0046-feedback-when-asked.md)).
CI also tests weekly against Qt's next release (design
[0043](docs/design/0043-testing-against-the-next-qt.md)).

Nothing is removed or renamed. What behaves differently (see "Changed"): screenshots are
at most 1024 pixels by default; an `app_stall_arm` arming covers every stall for 10 s;
stack samples' `frames` have folded entries; input replies say when the window wasn't
active; `state_diff` and `state_record` name things more briefly; and while the user has
control through the panel, the tools that act are refused.

### Added

- **"Show me": recording the user's turn** (design
  [0049](docs/design/0049-show-me-recording-the-users-turn.md)): `app_handover` with
  `"to": "show"` hands control to the user and records what they do, with the recorder
  `sonde record` uses. The panel says so for the whole turn. When the user hands control
  back, the `handover` event has the steps as tool calls, at most 200; "Hand back without
  it" throws them away. One recording at a time: `"show"` and `sonde record` refuse while
  the other records.

- **Taking turns with the user: `app_handover`** (design
  [0048](docs/design/0048-handing-control-between-user-and-agent.md)): a panel in the
  application's window, drawn by the Widgets and Quick integrations, shows who has control
  (a light), the agent's latest message, a box for the user's reply and one button. The
  agent hands control over with `app_handover` and waits with `event_wait` on the new
  `handover` source; while the user has control, the tools that act are refused. The
  panel is left out of the object tree, `object_at`, snapshots, the layout tools and the
  recorder. A new hook, `GuiIntegration::createHandoverPanel()`, draws it; an integration
  of your own may implement it. The tool list's budget is 23,100 bytes (from 22,800):
  `input_drag`, `state_wait` and `event_wait` say the same in fewer words.

- **Feedback when asked** (design [0046](docs/design/0046-feedback-when-asked.md)): a
  guide, [feedback.md](docs/guide/feedback.md), of questions an agent answers when its
  user asks it for feedback on Sonde, about the session it just had. It leaves out the
  application's code, names and data unless the user agrees, and gives the report to the
  user, who decides whether to send it. The agent instructions template points to it, only
  for when the user asks: an agent never brings it up on its own.

- **The `sonde` command reaches a local socket or a container** (design
  [0047](docs/design/0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md)):
  `sonde tools`, `describe`, `call`, `sonde TOOL` and `session --reset` take
  `--local NAME`, or `--docker CONTAINER [SOCKET]` with `--user`, instead of `--url`, and
  `--wait SECONDS` for the server (and the container) to be there. `SONDE_LOCAL` is used
  when no URL is given. Over a socket each command is a session of its own. For agents
  whose MCP servers are fixed when their session starts.

- **The nearest ancestor in a spec** (design
  [0050](docs/design/0050-the-nearest-ancestor-in-a-spec.md)): in an object spec's path, a
  part starting with `^` is the nearest ancestor of the previous match that fits it, as
  `object_tree` shows ancestors, and `[property]` matches an object that has that property
  with a value that isn't null: `#altitudeLabel/^[coordinate]`. A path can now start with
  an id, `@0x.../^QDialog`. Every tool that takes a spec takes them.

### Changed

- **`app_stall_arm` lasts** (design [0044](docs/design/0044-an-arming-that-lasts.md)): an
  arming covers every stall until it runs out, not only the next one, and runs out after
  10 s by default (`forMs`, at most 60 s as before). Before, anything between arming and
  the freeze could take the arming: a short stall on the way, such as the click's own, or
  a timer tick a few tens of milliseconds late, common on a busy Windows machine. The
  freeze was then sampled at the default pace. Short stalls on the way are now reported
  too, closely sampled; the freeze is the longest.
- **Smaller screenshots by default** (design
  [0045](docs/design/0045-smaller-screenshots-by-default.md)): `window_screenshot`
  scales the image down to 1024 logical pixels on its long edge unless `maxSize` says
  otherwise; it was 1568, the most a model sees. A large window costs a model about half
  as many tokens, and a window under 1024 pixels doesn't change. When the image was
  scaled down, the reply says by how much and how to get detail: `maxSize` up to 1568, or
  `object` to crop.

- **Input to an inactive window says so** (design
  [0047](docs/design/0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md)):
  when the window an input tool sent to wasn't active, its reply ends with a note that
  keyboard focus and the text caret may differ from real use, and its structured content
  has `windowActive: false`. Pointer events arrive as before.
- **Stack samples fold library frames** (design 0047): below the top 5 frames, each run of
  two or more frames in Qt, the system's libraries or the C++ standard library becomes
  one line in the text and one entry, `{"folded": n, "modules": [...]}`, in the JSON.
  The application's own frames and the bottom frame are kept. A stall's samples were
  mostly template wrappers, about 25 KB in one reply. A program that reads `frames` meets
  entries with `folded` and no `name`.

- **`state_diff` folds what objects share with the object they are in:** a popup that
  opens is one line with its internals counted, and a change every widget of a window
  shares with it (such as `isActiveWindow`) is one line on the window. `changes` still
  counts every change. Qt's own single-shot timers are left out of snapshots. On a large
  application, one filter applied had given 1,810 lines (18.8 KB); a completer popup in
  the tests goes from 29 lines to 5.

- **`state_record` names a joined series shortly:** by what its paths share, once, then
  their ends, as in `plane.coordinate.latitude+longitude`, instead of every path in full.
  Each series now also has `paths`, the paths in full.

### Fixed

- **Docs a reader follows step by step,** from a usability review of the website:
  for-agents.md's CMake block no longer swallows step 2 and `main()`; for-agents.md and
  using.md say to build `sonde-cli` (and `sonde-bridge`) once, since building the
  application's target doesn't; one account of where `sonde-bridge` is built, which the
  README and agent-loop.md point to; one token figure (about 6,300 a session); for-agents.md
  says a Qt Quick application also calls `installQmlTools()`; reference.md's troubleshooting
  entries are headings, so links to them work; the widgets-to-qml page renders its QML; the
  agent instructions template uses `build/sonde` throughout; the website's API reference
  lists the library alone, not the tests and examples.

- **A widget in a graphics scene can be clicked and captured by `object`.** A widget
  embedded with a `QGraphicsProxyWidget` is shown in the scene's view, but the input tools,
  `window_screenshot` and the others that find an object's window looked for the widget's
  own window. They answered "is not visible", naming that window. They now map the widget
  through its proxy and the scene to the view that shows it, with the view's scale and
  scroll, and the same for a model's cells and a header's sections in such a widget.

### Development

- The link check reads `docs/` again: since "Rename notes/ to docs/", it had checked the
  README, templates and examples, but none of the guides.
- A weekly test against Qt's next release (design
  [0043](docs/design/0043-testing-against-the-next-qt.md), `qt-next.yml`): builds Qt's
  `dev` branch from source on Linux, then builds Sonde against it and runs the unit tests
  and both smoke tests, so a change in Qt shows up months before the release that brings
  it. Not part of CI. Locally: `python3 tests/qt-next/run.py --work <dir>`. Making a
  release now reads its latest run.
- The stack-sample tests test what they say: the tool's test arms through the tool and
  nothing else, a new test checks that an arming covers every stall until it runs out, and
  the test of the sampler's pace arms the sampler directly, right before its block. A late
  tick on a busy Windows runner had taken the tool's arming before the block (design
  0044).

## 1.4.0 (2026-12-04)

What a field test on Wireshark, a test of the tool list with agents, and a private test on a
multithreaded Qt Quick application showed. Agents now see all of a tool's answer: Claude
Code shows the model a result's structured content, which now carries everything, with
what a tool says beyond its data in `$message` (design
[0040](docs/design/0040-what-the-model-sees.md)). The tool list is a quarter smaller
([the report](docs/field-tests/tool-list.md)) and in a useful order (designs
[0039](docs/design/0039-testing-the-tool-list.md) and
[0041](docs/design/0041-the-order-of-the-tool-list.md)). New: reading and targeting in big
applications (design [0037](docs/design/0037-reading-big-applications.md)), a bridge
started before the application (design
[0038](docs/design/0038-bridge-before-the-application.md)), `state_record` for stutter and
animations, overlapping texts and background work (design
[0042](docs/design/0042-a-focused-set-of-tool-changes.md)).

Nothing is removed or renamed. What behaves differently: a spec that matches several
objects picks a visible one first; a tool with structured content sends it as its text,
with its prose in `$message`; the tool descriptions are shorter; and the tool list is in
the order of a typical session (see "Changed").

### Added

- `layout_overflow` with `overlaps: true` lists the texts under the root drawn over each
  other, with the overlapping rectangle (design 0042).
- `app_status` says how busy the global thread pool is (`threadPool`), where work started
  with `QtConcurrent::run` goes: the first step towards seeing background work (design 0042).
- `state_record` (design [0042](docs/design/0042-a-focused-set-of-tool-changes.md)):
  watch property paths for a while and get back how they changed, with the hitches (a
  change much later than usual) and jumps (a step much larger than usual) flagged; `join`
  measures a latitude and longitude, or x and y, as one distance. For stutter, animations
  and values that should change smoothly. The tool list's budget is 22,800 bytes.
- **An agent can start before the application** (design 0038). A bridge that waits
  (`sonde-bridge --wait` or `--reconnect`, `sonde bridge`) answers the client's
  `initialize` itself when the application isn't there after 2 seconds
  (`--answer-after SECONDS`), with no tools, and sends `tools/list_changed` when the
  application starts. Before, it held `initialize` until the client gave up: Claude Code
  then marked the server failed and didn't try again.
- `model_read` reads only the `columns` you name, by number or header text, and says
  whether each row of a tree view is expanded (`expanded` in each row).
- `ToolResult::setMessage()` and the `$message` field (design 0040): what a tool says
  beyond its data, inside its structured content. `ToolResult::structuredContent()`
  returns the structured content as it is sent.
- `sonde call TOOL --json` (and `sonde TOOL --json`) prints a tool's structured content
  as one line of JSON.
- `model_read` names the roles that every cell of a row repeats, as a model answering its
  row's roles in every column does, and suggests `roles`.
- `event_read` and `event_wait` return the events in `events`, `state_diff` its changes
  in `changeList`, `state_snapshot` its size, `ui_template_list` a template's `source`,
  and `signal_trace_stop` each signal's object `description`.
- `object_invoke` takes a cell, `{"row": 3, "column": 0, "parent": [2]}`, for a
  `QModelIndex` or `QPersistentModelIndex` argument, so a view's `expand`, `collapse`,
  `setCurrentIndex` and `edit` can be called.
- `object_inspect` has a `filter`: only the properties and methods whose names contain it.
- Object specs match part of a value with `*=`: `QLabel[text*=marked]` (any case, `&`
  ignored).
- `model_locate` finds header sections, with `header: "horizontal"` and a `column` (or
  `"vertical"` and a `row`), for clicking a column header. A click on a header names the
  section it hit in its delivery report.
- `GuiIntegration::isExpanded()` and `GuiIntegration::headerGeometry()`, with
  `Gui::isExpanded()` and `Gui::headerGeometry()`: new hooks, answered by the Widgets
  integration (`QTreeView`, and the headers of `QTreeView` and `QTableView`) and, for
  `isExpanded()`, by the Quick integration (`TreeView`).

### Fixed

- `layout_explain` lists what is drawn over an item or widget from anywhere in the window,
  not only its later siblings: text drawn over text in another delegate or map item was
  missed (design 0042).
- An object held only by another's property (a parentless model, say) can be named by its
  id: before, every tool answered "No live object" for the id `object_inspect` showed.
- A JavaScript array or object in a QML `property var` reads as what it holds, not `{}`.
- `qml_eval` on the root of a type written in QML finds the names of the type's own file
  (its ids, and singletons it imports), not only those of the file that declares it.
- `ui_open`'s errors say to pass the application's objects in `objects`: its windows have
  an engine of their own, so the application's singletons aren't there.
- A signal trace records at most 100 emissions of any one signal, of its 500, so a signal
  firing at frame rate no longer crowds out the rare ones; the summary names the capped
  signals.
- `state_wait`'s `contains` argument is described again; the short descriptions had cut it
  to "Until the property."
- **A short stall could lose its stack sample** when naming the sample's frames took
  longer than the rest of the stall: on Windows, the first names load DbgHelp and the
  PDBs, which can take longer than the 100 ms a 500 ms block leaves. The stall's event
  now comes when its last sample is named (if one was still being named, a tick or more
  later), and stall events keep their order; the application never waits for the sampler. Found by
  `StackSamplesTest.TheApplicationTurnsSamplesOff`, which failed once on Windows.
- `input_click` (and the other pointer tools) given only a `QCheckBox` or `QRadioButton`
  clicks its box and label, not its centre. A box wider than its label ignores a click past
  the label's end, so the click did nothing; in the tool-list test both agents greeting with
  the Shout box fell into it.
- **An agent using Claude Code saw only part of many tools' answers** (design 0040,
  found by the tool-list test). Claude Code shows the model a result's structured content
  instead of its text, and 18 tools put the answer only in the text: `event_read` showed
  how many events there were, but not what they said; `model_locate` lost the call to
  make. The structured content is now the one source: Sonde writes the text from it, and
  each tool says what isn't data in `$message`. Match notes go there too.
- `sonde record` records menu items added after recording started, as in a menu that
  builds its items when it opens. Before, choosing one was left out of the script without
  a word.
- `model_read` no longer reports children on every row of a flat model that ignores the
  parent it is asked about (Wireshark's packet list showed "[+1670 child rows]" on each).
- `state_snapshot` and `state_diff` leave out properties that change just because time
  passes (a running `QTimer`'s `remainingTime`), which filled diffs on a big application.
- `sonde symbolize` leaves the frames of a stripped library as offsets when it can't name
  them with a source line, instead of the nearest exported function, which was often wrong.
- The delivery report of the input tools names the widget that one of Qt's helper children
  belongs to: a click on a header shows `QWidget#qt_scrollarea_viewport of
  QHeaderView...`, not the viewport alone.

### Changed

- **The tool list is in a useful order** (design
  [0041](docs/design/0041-the-order-of-the-tool-list.md)): an application's own tools
  first, in the order it adds them, then Sonde's as a typical session goes (look, act,
  wait and check, then diagnose). Before, it was alphabetical. `sonde tools`, `sonde
  describe` and `sonde types` show this order. Claude Code sorts a server's tools by name
  before the model sees them, so there it changes nothing.
- **Shorter tool descriptions** (design 0039): each of Sonde's tools now has the first
  sentence of its old description, each argument a few words, and the tool list is a
  quarter smaller (21,785 bytes, about 5,450 tokens, from 29,357). In the tool-list test
  this list did as well as the full one ([the report](docs/field-tests/tool-list.md)).
  Four sentences that are rules stay: what to read before triggering an action, when to
  save a template and whom it is trusted for, and when to use `app_status`. An
  application's own tools are unchanged.
- A tool with structured content sends it as its text too, as compact JSON, with what it
  says beyond the data in `$message`; text output may change in any release, and the
  fields are unchanged. `sonde TOOL` prints the message first, then the other fields as
  indented JSON. Text given beside structured content
  (`ToolResult::text(...).setStructuredContent(...)`) is deprecated: Sonde moves it into
  `$message`. A declared `outputSchema` gets `$message` added to its properties.
  `layout_explain`'s findings are its message. In repro scripts, a result's `text` is the
  JSON too; read `$message` and the fields, and `check()` prints the message.
- When a part of an object spec matches several objects, the first **visible** one is
  used; a hidden one only when nothing visible matches. Before, it was the first one found,
  so `DisplayFilterEdit` in Wireshark found the find bar's hidden field. The reply then ends
  with a note naming how many matched and the ids of up to three others.
- `object_tree` counts each object's `QAction` children on one line instead of listing
  them (Wireshark's main window has 321, 70% of the reply). `action_list` lists them, and
  `className: "QAction"` still does.
- Clearer descriptions: `window_screenshot` suggests cropping to an object (a whole window
  was most of an agent's output), and `state_wait`'s `equals` takes a plain JSON value, not
  JSON text in a string.

### Documentation

- tools.md: keys typed into a field with a completer can be delivered to its popup.
- using.md: set the application's version, or Sonde reports `0.0.0`.
- [docs/field-tests/tool-list.md](docs/field-tests/tool-list.md): the tool-list test's
  two runs, what they found, and why Sonde's descriptions are short now.
- The widgets-to-qml walkthrough selects a row and types into the filter by object: the
  row's coordinates depended on the platform's fonts and selected the wrong part, and
  typing with only `window` went nowhere once a click had moved the focus.
- tools.md: what a result looks like; the examples show the new output. extending.md:
  data and a message in an application's own tools. repro-scripts.md, for-agents.md and
  reference.md: `$message`, `--json`.

- [docs/field-tests/wireshark.md](docs/field-tests/wireshark.md): a field test of Sonde on
  Wireshark, with eight agent runs fixing planted bugs with and without Sonde, what it
  showed and didn't, and what Sonde should change.
- tools.md: the new arguments, the spec rules and the note, and clicking headers.
- agent-loop.md, containers.md, using.md: a client started before the application; start
  a container before the agent's session.
- reference.md: who Sonde protects you from, and who not. It keeps other people's programs
  out; nothing in it, template trust and approval dialogs included, is a boundary against
  the agent you connect. In a release build, a client's name and peer information prove
  nothing. release.md and the README say so too.

### Development

- A notebook test no longer races its server's worker thread: it waits for `clientsChanged`
  and for the client to leave the list, instead of checking the moment the list changes.
- The tool list's budget is 22,000 bytes, down from 29,000 (design 0037 had raised it to
  29,500).
- The tool-list test (design [0039](docs/design/0039-testing-the-tool-list.md),
  `tests/tool-list/`): 13 tasks on the example applications for agents that have only
  Sonde's tools, run by hand with `claude -p`. Not part of `check.py` or CI.

## 1.3.0 (2026-12-03)

Recording repro scripts: `sonde record` writes what a person does in the
application as a script for `sonde run`. Nothing is removed or renamed:
code that builds with 1.2 builds with 1.3.

### Upgrading from 1.2

The package finds only the minor version asked for, because the binary
interface may change between minor versions: change
`find_package(Sonde 1.2 ...)` to `find_package(Sonde 1.3 ...)` and rebuild.

### Added

- **`sonde record`** (design [0035](docs/design/0035-repro-scripts.md),
  phase 2) records what a person does in the application as a repro
  script: clicks, typing, keys, drags, the wheel, menu items, window sizes
  and table cells, each as the call that does the same, naming objects by
  their shortest unique spec. A new object is waited for; a pause of a
  second or more is a commented-out `sleep()`; passwords become script
  arguments and are never written. The script ends with a `TODO` for the
  check. Closing the application ends a recording without losing it.
  [repro-scripts.md](docs/guide/repro-scripts.md#recording-a-script-sonde-record)
  says how.

### Development

- **clang-tidy skips a file whose last check was clean** and whose input
  hasn't changed (`tools/tidy_cache.py`; `SONDE_CLANG_TIDY_CACHE`, on by
  default), and CI compiles through ccache: the lint job went from 11 to 15
  minutes to about 1.5 when few files change, and about 4 when widely
  included headers do.

## 1.2.0 (2026-12-03)

Repro scripts: a bug report as a JavaScript script that checks itself, run
by `sonde run`, for a regression test or `git bisect run`. Pages for coding
agents, and the guides reorganised and read through. Nothing is removed or
renamed: code that builds with 1.1 builds with 1.2.

### Upgrading from 1.1

The package finds only the minor version asked for, because the binary
interface may change between minor versions: change
`find_package(Sonde 1.1 ...)` to `find_package(Sonde 1.2 ...)` and rebuild.
`sonde TOOL` now exits with 4, not 0, when `state_wait` or `event_wait`
times out; a script that treated that as success needs to accept 4.

### Added

- **Repro scripts: `sonde run`** (design
  [0035](docs/design/0035-repro-scripts.md), phase 1). A bug report as a
  script that checks itself: JavaScript, in which each tool is a function
  taking its arguments as an object and returning its result, and
  `check()` fails the script with exit status 4 when a wait's condition
  wasn't met. `start()`, `restart()` and `stop()` run the application;
  `sonde run --bisect` exits as `git bisect run` expects, so
  `git bisect run sonde run --bisect repro.js` finds the commit that broke
  something. QuickJS (quickjs-ng) is built into `sonde`, fetched and pinned
  unless an installed one is found; `SONDE_BUILD_SCRIPTING=OFF` leaves it
  out. [using.md](docs/guide/repro-scripts.md#repro-scripts-sonde-run) has the
  details.
- **`sonde types`** writes TypeScript declarations of the running
  application's tools and the script helpers, so an editor completes and
  checks a plain `.js` script.
- **`event_wait`'s result has `met`,** the same as `matched`, as
  `state_wait`'s has.
- **[docs/guide/for-agents.md](docs/guide/for-agents.md)**, one page for a
  coding agent asked to add Sonde to an application, linked from the
  README; **[AGENTS.md](AGENTS.md)** for agents working on Sonde; and an
  `llms.txt` on the website.
- **The example [repro-scripts](examples/repro-scripts/)** and the
  walkthrough [The commit that broke Place
  order](docs/examples/commit-that-broke.md): a repro script for
  acme-orders' bug, and `git bisect run` finding the commit, in a throwaway
  history. No agent.

### Changed

- **`sonde describe` starts with what the server tells every client** when
  it connects: how to name objects, wait, and check a result. An agent
  calling tools through `sonde`, before its client has loaded the MCP
  connection, read only the tools' descriptions before, and guessed the
  rest. A usability test with a fresh agent showed it.
- **The instructions a client gets on connecting are shorter** (2,356 bytes,
  from 2,782), leaving out what the tool descriptions and replies already
  say, and they point to the instruments that come with Sonde before an
  agent writes a window of its own.
- **`sonde TOOL` exits with 4 when a result says a condition was not met**
  (`state_wait` or `event_wait` that timed out). It exited 0 before, printing
  "Timed out"; a shell script can now check with them.

### Documentation

- **The guides moved from `notes/` to [docs/](docs/README.md).** The
  website's old `notes/…` pages redirect to the new ones.
- **`using.md` is now getting started only**, with the rest in pages of its
  own: [the tools](docs/guide/tools.md),
  [QML windows and instruments](docs/guide/qml-windows.md),
  [repro scripts](docs/guide/repro-scripts.md),
  [extending Sonde](docs/guide/extending.md) and the
  [reference](docs/guide/reference.md). The README is shorter, and ends with
  where to read on.
- **Every guide and walkthrough was read through** for order, clarity and
  stale facts, and [The button that stopped
  working](docs/examples/invisible-overlay.md) was recorded again with
  today's tools.

## 1.1.0 (2026-12-02)

Where the main thread was stuck when the application froze, instruments that
come with Sonde, and man pages and shell completions for `sonde`. Nothing is
removed or renamed: code that builds with 1.0 builds with 1.1.

### Upgrading from 1.0

The package finds only the minor version asked for, because the binary
interface may change between minor versions: change
`find_package(Sonde 1.0 ...)` to `find_package(Sonde 1.1 ...)` and rebuild.

### Added

- **Where the main thread was stuck** (design
  [0016](docs/design/0016-main-thread-stack-samples.md), phase 1). While the
  server listens, a `stalls` event carries samples of the main thread's call
  stack, taken during the stall: once the threshold has passed, then once a
  second, up to 10. Identical samples are folded, so "stuck here" and "busy
  there" read differently. Frames are named only where the name can't be
  wrong, otherwise given as module and offset; the event's JSON has every
  frame and each module's build ID. It works in both threading modes, on
  Linux, macOS and x64 Windows. [using.md](docs/guide/tools.md#where-the-main-thread-was-stack-samples)
  explains it, and what it costs on Linux.
- **`app_stall_arm`:** before an action you expect to freeze the
  application, samples the next stall closely: from 100 ms, every 100 ms, up
  to 50 samples.
- **`app_status`** shows where the main thread is during a block (in
  WorkerThread mode), and whether stack samples are on.
- **`sonde symbolize`** names the frames the application couldn't, with
  `addr2line`, `llvm-symbolizer` or `atos`, with file and line, after
  checking each module's build ID against its file.
- **`Server::setStackSampling()`** and `StackSampling` let an application
  turn samples off; `SONDE_STACK_SAMPLES=off` lets the user.
  `SONDE_STACK_SAMPLES_SIGNAL` chooses the signal used on Linux.
- **Instruments** (design [0034](docs/design/0034-instruments.md)): four
  windows that come with Sonde, opened with `ui_open {"template": ...}`:
  `strip-chart` (values over time), `timeline` (events on lanes, starting
  with the recent past), `inspector` (every property of an object, flashing
  on change) and `model-table` (a model, live). They are compiled into
  `Sonde::Quick`, so every project has them, and need no trust.
  [using.md](docs/guide/qml-windows.md#instruments-windows-that-come-with-sonde)
  shows them.
- **Settings for templates:** `param:` lines in a template's header, and
  `ui_open`'s `params`. Each window's `sonde` object has `params`,
  `objects`, `recentEvents()`, `describe()`, `read()`, `describeValue()`,
  `model()` and `visualiser()`.
- **Value visualisers:** `components/values/<Type>.qml` in any library draws
  values of that type in the instruments; Sonde's own cover colours, bools,
  rectangles, sizes and images. Save one with
  `ui_template_save {"component": true, "name": "values/<Type>"}`.
- **`addTemplateLibrary()`** registers a library of templates compiled into
  the application: read-only, needing no trust, and found wherever the
  debug build runs.

- **Man pages and shell completions** (design
  [0036](docs/design/0036-man-pages-and-completions.md)). The package
  installs `man sonde` and `man sonde-bridge`, and completions for bash and
  zsh: commands, options, files, the running application's tool names,
  templates to trust, and containers for `sonde bridge --docker`. Each waits
  at most a second for what it asks. `sonde completion bash|zsh` prints the
  script, for a `sonde` that isn't installed. `SONDE_INSTALL_SHELL_FILES=OFF`
  leaves them out. None on Windows or when cross-compiling.
  [using.md](docs/guide/using.md#trying-it-by-hand) says how to use them
  from a custom prefix.

### Changed

- **`sonde --help`** is written from the same catalogue of commands as the
  man page and the completions, so they can't disagree. Its layout is the
  same; a few summaries are worded differently.
- **`ui_template_list`** lists the compiled-in libraries too, with each
  template's settings, and says "hidden by an earlier library's" for a
  template a nearer library hides.
- **`Event::toLine()`** summarises lists of objects in an event's data as
  "(N items)", so `event_read` doesn't print every frame of every sample;
  `toJson()` still has them.
- **`sonde` saves each image under a new name.** Without `--image`, a
  screenshot is saved as `sonde-N.png` with the lowest N not taken, instead
  of `sonde-1.png` each time: an agent whose viewer caches files by name
  read an old screenshot as new. The line that says where it was saved also
  says when: `[image saved to sonde-3.png at 15:02:11.482]`.
- **`sonde bridge --docker` finds containers more ways:** any `docker ps`
  filter, such as `ancestor=IMAGE` for containers started from your image,
  and `auto`, the one running container where the application's socket
  exists. Both help where an IDE gives containers random names and no labels.
- **`sonde`'s own output leaves out Qt's notes about its logging set-up**,
  which `QT_LOGGING_DEBUG` turned on. The application it starts still gets
  the variable.

### Documentation

- **"Source first, or the running application?"** in
  [using.md](docs/guide/tools.md#source-first-or-the-running-application):
  which bugs Sonde helps with and which it doesn't, what it costs, and how to
  behave on a developer's own running copy. The agent-instructions template
  has a short version, so an agent set up from it knows when to use Sonde.

## 1.0.0 (2026-12-02)

0.9.0 without the one deprecated name it kept for old code, so that 1.0
starts with nothing deprecated (design
[0031](docs/design/0031-public-api-for-1-0.md)). From 1.0 on, code that
builds with one 1.x release builds with every later one; what else stays the
same is in [Stability](docs/guide/reference.md#stability).

### Upgrading from 0.9

Code that builds with 0.9 without deprecation warnings builds with 1.0
unchanged. Otherwise:

| What | 0.9 | 1.0 |
|------|-----|-----|
| The default threading | `ServerThreading::GuiThread` (deprecated) | `ServerThreading::ServerThread` |

The package finds only the minor version asked for, so change
`find_package(Sonde 0.9 ...)` to `find_package(Sonde 1.0 ...)`.

### Removed

- **`ServerThreading::GuiThread`,** deprecated in 0.9. Use
  `ServerThreading::ServerThread`, the same value.

## 0.9.0 (2026-12-02)

The C++ API as 1.0 will have it (design
[0031](docs/design/0031-public-api-for-1-0.md)). Code that uses Sonde beyond
`Server`, the tool installers and `ToolResult` needs changes: the table says
what each was and is. 1.0 follows straight after, without the one name 0.9
keeps for old code (`ServerThreading::GuiThread`). From 1.0 on, the API stays
source compatible within a major version ([Stability](docs/guide/reference.md#stability)).

### Upgrading from 0.8

| What | 0.8 | 0.9 |
|------|-----|-----|
| Finding an object | `QObject *o = ObjectTree::find(spec, &error); if (!o) ...` | `const auto o = ObjectTree::find(spec); if (!o) ... o.error().message; *o` |
| Converting JSON | `QVariant v; if (!ObjectTree::jsonToVariant(json, type, &v, &error)) ...` | `const auto v = ObjectTree::jsonToVariant(json, type); if (!v) ... v.error().message; *v` |
| Finding a window | `QWindow *w = Gui::findWindow(spec, &error);` | `const auto w = Gui::findWindow(spec);` (an `Expected<QWindow *>`) |
| Grabbing a window | `QImage i = Gui::grabWindow(w, &error); if (i.isNull()) ...` | `const auto i = Gui::grabWindow(w); if (!i) ... i.error().message` |
| Where an object is | `QWindow *w; QRectF r; if (Gui::objectGeometry(o, &w, &r)) ...` | `if (const auto where = Gui::objectGeometry(o)) { const auto [w, r] = *where; ... }` |
| Where a cell is | `Gui::cellGeometry(view, index, true, &w, &r)` | `Gui::cellGeometry(view, index, ScrollToCell::Yes)`, an `Expected<ScreenRect>` |
| Layout and overflow facts | `Gui::layoutInfo()` returned `std::optional`; `Gui::overflowFacts()` an empty struct if none | Both return `Expected`, with why there are none |
| The object for a window | `Gui::objectForWindow(w)` could be `nullptr`, meaning the window itself | Never `nullptr`: the window itself then |
| Your own `GuiIntegration` | Hooks returned `bool`, `nullptr` or `std::nullopt` for "not handled", with out-parameters | Hooks return `Expected<T>`: `notHandled()` if the object isn't yours, `failure("why")` if it is but you can't answer, or the value. `cellGeometry` takes a `ScrollToCell` |
| Schema types | `Schema::property("string", ...)` | `Schema::property(JsonType::String, ...)` |
| Event source descriptions | `auto *s = new EventSource("net"); s->setDescription("...");` | `new EventSource("net", "...")` (the setter is gone) |
| Choosing the threading | `Server mcp; mcp.setThreading(ServerThreading::WorkerThread);` | `Server mcp(ServerThreading::WorkerThread);` (the setter is gone) |
| The default threading | `ServerThreading::GuiThread` | `ServerThreading::ServerThread` (`GuiThread` is deprecated, and goes in 1.0) |
| Timeouts | `limits.requestTimeoutMs = 10000;`, `sessionIdleTimeoutMs`, `guiResponseTimeoutMs` | `limits.requestTimeout = 10s;`, `sessionIdleTimeout`, `guiResponseTimeout`, as `std::chrono::milliseconds` |
| Stall threshold | `new StallEventSource(250)`; `threshold()` an `int` | `new StallEventSource(250ms)`; `threshold()` a `std::chrono::milliseconds` |
| `app_status`'s `threading` field | `"GuiThread"` | `"ServerThread"` |
| Asking the user to trust a template | `connect(trust, &QmlTemplateTrust::trustRequested, ...)`; `hasHandler()` | `trust->setTrustApproval(...)`; `hasApproval()` (the signal is gone) |
| Requests before `initialize`, on the local socket | Answered | Refused with JSON-RPC error -32002, as MCP requires; `sonde` and `sonde-bridge` always send `initialize` first |

### Added

- **`<sonde/version.h>`:** `SONDE_VERSION_STR`, `SONDE_VERSION` and
  `SONDE_VERSION_CHECK()` for `#if`, and `Sonde::version()` for the version
  linked.
- **Deprecation:** `SONDE_DEPRECATED()`, `SONDE_DEPRECATED_SINCE()` and
  `SONDE_DISABLE_DEPRECATED_BEFORE`, as Qt's macros of the same names.
- **`Sonde::Expected`, `Unexpected` and `Error`** (`<sonde/expected.h>`):
  results that are a value or an error, with the part of C++23's
  `std::expected` interface code is likely to use, so that code written for
  them also compiles with `std::expected`.
- **Stability:** what 1.x will keep the same, in
  [using.md](docs/guide/reference.md#stability).
- **Approving clients** (design
  [0033](docs/design/0033-approving-clients.md)):
  `Server::setSessionApproval()` asks the application before each new client
  gets in, with what the client says it is and, on the local socket, which
  process it runs in (`SessionPeer`, with its parent, for a client behind
  `sonde-bridge`). Until it answers, the client gets only `ping` answered; with
  no answer within `ServerLimits::approvalTimeout` (2 minutes), it is refused.
- **`Server::sessions()` and `endSession()`:** the connected clients, and a
  way to disconnect one.
- **[examples/notebook/](examples/notebook/):** an automation interface done
  the way [release.md](docs/guide/release.md) says a release build should,
  with its tests: `Sonde::Core` only, off by default, visible while on, asking
  before a client gets in, and confirming deletions.

### Changed

- **Misuse is reported loudly.** Calling a `Server` function off the
  server's thread, or an `ObjectTree::` or `Gui::` function off the GUI
  thread, prints a `qCritical()` that says what to do instead, and asserts
  in debug builds. So does calling `installQuickIntegration()` before the
  application object exists, or after a QML engine was created, which leaves
  `qml_binding` with C++ properties only.
- **Errors say more.** `Gui::objectGeometry()` and the integrations say why
  an object has no geometry ("is hidden", "has no window yet"), and
  `Gui::findWindow()` passes that on.
- **Headers include less.** `Server`, the event sources and `ToolResult`
  keep their members behind a private part, so `stalleventsource.h` no
  longer includes `QTimer` and `QElapsedTimer`, and `server.h` names no
  implementation classes.

### Removed

- **`tools/sonde`,** the Python stub that ran the built `sonde` in 0.8. Use
  `<build>/sonde`.

## 0.8.0 (2026-12-01)

### Added

- **[The ticket-triage example](examples/ticket-triage/)**: an agent that takes
  bug tickets from a tracker, reproduces each one in the running application
  through Sonde, cuts the steps down to the ones that matter, records them on
  the ticket with screenshots, and then spends a fixed time trying to fix it.
  It runs in a disposable container, with a stand-in tracker and a small
  application with three planted bugs.
  [ticket-triage.md](docs/guide/ticket-triage.md) explains how it works, and
  why it must run in a container. CI checks everything but the agent itself,
  which needs an API key: the tracker, the application's tests, and that each
  bug still reproduces.

### Changed

- **`sonde` is now a compiled program,** built with Sonde from QtCore and
  QtNetwork (design [0030](docs/design/0030-sonde-command-in-cpp.md)). It
  shares the library's code for instance keys, paths and the trust file, so
  the two can't disagree. Its commands, options, files and output are the
  same.
  - **Where it is:** at the top of your build directory, `<build>/sonde`
    (`sonde.exe` on Windows), when Sonde is part of your build; in `bin/`, with
    `sonde-bridge`, if you install Sonde. Building only your application's
    target doesn't build it: build it once with
    `cmake --build <build> --target sonde-cli`, or build everything.
  - **Python is no longer needed to use Sonde.** It is still needed to
    develop Sonde: its tests and `tools/check.py`.
  - **`tools/sonde` still works for this release.** It says it is replaced,
    and runs the built `sonde` with the same arguments. It goes away in the
    release after this one.
  - **Update your IDE tasks, `.mcp.json` and agent instructions:** change
    `python3 third_party/sonde/tools/sonde` to `build/sonde` (with your own
    build directory, such as `cmake-build-debug/` in CLion). In `.mcp.json`,
    `"command": "build/sonde", "args": ["bridge"]`. The
    [templates](templates/) show each.
  - **What you may notice:** some error messages are worded by Qt now: for
    a configuration that isn't valid JSON, and for a file or program that
    can't be opened or started. On Windows, the application
    `sonde start` runs gets `QT_FORCE_STDERR_LOGGING=1`, unless you set it,
    so that its Qt messages reach `.sonde/state/app.log`.
- **The install no longer has `share/sonde/wordlist/`:** the word list is
  built into the programs. Its license is in the documentation directory, as
  `LICENSE.wordlist`.

### For contributors

- The smoke test checks the `sonde` program's output directly, where it
  compared it with the Python script's, and checks that `tools/sonde`
  forwards. The docker CI job builds `sonde` on the host, since
  `tests/docker_test.py` runs `build/sonde bridge --docker` there.

## 0.7.0 (2026-12-01)

### Added

- **A documentation website**, <https://asgeir.github.io/sonde/>: the README,
  the guides, the walkthroughs and this changelog, with the API reference
  under [api/](https://asgeir.github.io/sonde/api/). It is published with each
  release, for that release.
- **One list of every environment variable** Sonde reads, in the application,
  in the tools, and for developing Sonde:
  [Environment variables](docs/guide/reference.md#environment-variables).
- **`sonde` on Windows accepts a `run` program without `.exe`**, so one
  `.sonde/config.json` serves every platform.

### Changed

- **On Windows, the examples now build into `build/examples/<name>/`**, as on
  other platforms and as the docs and their `.sonde/config.json` say, instead
  of the top of the build directory. (When Sonde itself is built as shared
  libraries on Windows, they stay at the top, beside its DLLs.)

### Fixed

- `agent-loop.md` said `run` paths are relative to the configuration file;
  they are relative to the project's root, the directory that holds `.sonde/`.

### For contributors

- The chaos test drives HTTP sessions and their event streams too, and
  1,000-step runs pass.
- CI checks that the tool tables in the README and `using.md` match the
  tools the server registers.
- The Python tests share `tests/mcptest.py`; the smoke test is split into
  `tests/smoke/`. `server.cpp`, `inputtools.cpp` and `qmlwindowtools.cpp` are
  split into smaller files.
- Windows CI sets up MSVC with `vcvars64.bat`, not an action.

## 0.6.1 (2026-12-01)

### Fixed

- **A use-after-free in `signal_watch` and `signal_trace`** when the watched
  or traced object emitted `destroyed()`: the recorder made a guarded pointer
  to the object whose destructor was running. An agent watching an object
  being deleted could crash the application. `destroyed()`'s argument is now
  recorded as the object's id.
- **The worker thread's hand-over** (`SONDE_THREADED=1`) is now visible to
  ThreadSanitizer, which couldn't see the ordering through Qt's blocking
  queued call.

### Added

- **The chaos test** ([0029](docs/design/0029-randomised-tests.md)), which
  found both: random changes to a running application while random tool
  calls, cancellations and disconnections hit its server, checked after every
  step. It runs only in a disposable, locked-down container, on every CI run,
  and nightly with AddressSanitizer.

## 0.6.0 (2026-12-01)

The names from before 0.5 are gone, so that Sonde starts clean for new users.
Everything else is as in 0.5. **Coming from 0.4 (QtMcp)? Upgrade to 0.5
first**, and follow the notes it prints: 0.6 no longer recognises the old
names, so it can't tell you about them. The table in
[Upgrading from 0.4](#upgrading-from-04) has every rename.

### Removed

- The `QTMCP_` environment variables (use `SONDE_HTTP`, `SONDE_LOCAL`, ...),
  and `app_info`'s `notes` about them.
- The 19 tool names from before 0.5 (`list_windows`, `mouse_click`, ...): a
  call by one is an unknown tool.
- `~/.config/qtmcp` (use `~/.config/sonde`, by renaming the directory).
- The `qtmcp` object in agent-made QML windows (use `sonde`), and the
  `// qtmcp-template` header line (use `// sonde-template`).
- `qtmcp-run`, `mcpcall.py` and `qtmcp-docker-bridge` (use `sonde`).
- The old project files: `sonde` refuses a project with `.qtmcp-run.json`
  and names `sonde migrate`, which moves it to `.sonde/`. The library no
  longer looks for `.qtmcp/qml`.

`sonde migrate` stays, for projects set up before 0.5.

## 0.5.0 (2026-12-01)

The project is now **Sonde** ("Sonde for Qt"), and almost every name a user
sees has changed: the project, the CMake package, the C++ namespace and
headers, the environment variables, the tools, the command-line tools and the
project files. 0.5 still accepts every old name, with a note saying what to
use instead. **0.6, released right after, removes them.** If you are on 0.4,
upgrade to 0.5 first, follow its notes, then go to 0.6.

### Upgrading from 0.4

| What | 0.4 | 0.5 | Old name in 0.5 |
|------|-----|-----|-----------------|
| Project and repository | QtMcp, `asgeir/qt-mcp` | Sonde, `asgeir/sonde` | GitHub redirects |
| CMake | `QtMcp::Widgets`, ... (`add_subdirectory`, FetchContent) | `Sonde::Widgets`, ...; also `find_package(Sonde 0.5)` | not kept |
| C++ | `namespace QtMcp`, `<qtmcp/server.h>`, `QTMCP_*_EXPORT` | `namespace Sonde`, `<sonde/server.h>`, `SONDE_*_EXPORT` | not kept |
| CMake options | `QTMCP_BUILD_*`, ... | `SONDE_BUILD_*`, ... | not kept |
| Environment variables | `QTMCP_HTTP`, `QTMCP_LOCAL`, `QTMCP_TOKEN`, ... | `SONDE_HTTP`, `SONDE_LOCAL`, `SONDE_TOKEN`, ... | read when the new one isn't set, with a warning (also in `app_info`'s `notes`) |
| Configuration directory | `~/.config/qtmcp/` | `~/.config/sonde/` | used while the new one doesn't exist; never moved |
| In agent-made QML windows | `qtmcp` | `sonde` | both work; `ui_open` warns |
| Template header | `// qtmcp-template` | `// sonde-template` | read, with a note |
| Bridge program | `qtmcp-bridge` | `sonde-bridge` | not kept |
| Command-line tools | `qtmcp-run`, `mcpcall.py`, `qtmcp-docker-bridge` | `sonde` (`sonde start`, `sonde call`, `sonde bridge --docker`, ...) | run `sonde`, with a note |
| Project files | `.qtmcp-run.json`, `.qtmcp-run.local.json`, `.qtmcp-run/`, `.qtmcp/qml/` | `.sonde/config.json`, `.sonde/local.json`, `.sonde/state/`, `.sonde/qml/` | read, with a note; `sonde migrate` moves them |
| Tools | `list_windows`, `screenshot`, `object_set_property`, `object_layout`, `list_actions`, `mouse_click`, `mouse_move`, `mouse_drag`, `mouse_scroll`, `key_press`, `type_text`, `wait_until`, `signal_trace`, `events_read`, `events_wait`, `ui_open_qml`, `qml_templates`, `qml_template_save`, `qml_template_delete` | `window_list`, `window_screenshot`, `object_set`, `layout_explain`, `action_list`, `input_click`, `input_move`, `input_drag`, `input_scroll`, `input_keys`, `input_text`, `state_wait`, `signal_trace_start`, `event_read`, `event_wait`, `ui_open`, `ui_template_list`, `ui_template_save`, `ui_template_delete` | accepted, not listed; the result says the new name |

To upgrade a project: change the CMake target names, includes and namespace;
run `sonde migrate` in the project (it moves the files with `git mv`, and keeps
your template trust grants); change `qtmcp-run` to `sonde` in IDE
configurations, `.mcp.json` and agent instructions; and rename any `QTMCP_`
variables you set. Then run the application once and read the notes it prints.

### Added

- **Installing as a CMake package** ([0025](docs/design/0025-installing-as-a-package.md)):
  `cmake --install` installs the libraries, headers, package files,
  `sonde-bridge`, `sonde` and the files they read, and an application uses
  `find_package(Sonde 0.5 REQUIRED COMPONENTS Widgets)`. Static and shared,
  Debug and Release (side by side on Windows), relocatable.
- **The `sonde` command** ([0028](docs/design/0028-one-command-and-one-directory.md)):
  everything `qtmcp-run`, `mcpcall.py` and `qtmcp-docker-bridge` did, as
  subcommands; `sonde TOOL` calls a tool; `sonde migrate`; `sonde --version`;
  `sonde-NAME` from `PATH` for commands it doesn't know.
- **`.sonde/`,** one directory for a project's files, which ignores its own
  machine-specific files.
- **Continuous integration** on Linux (Qt 6.8, GCC), macOS (Qt 6.12) and
  Windows (Qt 6.8, MSVC), with lint, the Docker test, and an application
  built against each install ([0024](docs/design/0024-continuous-integration.md)).
- **`app_info`** reports `toolCatalogue` (2), `sondeVersion`, and `notes`
  for old names in use.

### Changed

- **Tool names are `<group>_<verb>`,** in twelve groups that match the install
  functions ([0027](docs/design/0027-tool-names-and-token-cost.md)).
- **The tool list costs 20% fewer tokens** (about 9,700 to 7,750 per
  session): ideas the tools share are explained once, in the server's
  instructions, and every description is shorter. A unit test keeps the list
  within a budget. The guide lists what each group costs.
- **`XDG_CONFIG_HOME`** now applies on Windows too, when it is set.
- `Schema::property()` and the other schema builders leave out an empty
  description.

### Fixed

- `model_locate` on a Qt Quick view whose model had just changed said the row
  wasn't shown: the view hadn't laid out its model yet.
- On Windows, `qtmcp-run status` killed the application it asked about
  (`os.kill(pid, 0)` is `TerminateProcess` there); `stop` now ends the process
  tree, and a reused pid is told apart by its start time.
- On Windows, the command-line tools and the application computed different
  instance keys, so `{instance}` endpoints and trust grants didn't work: the
  separators differed, and so did paths with 8.3 short names (`RUNNER~1`).
- The installed `sonde-bridge` couldn't find a Qt outside the system paths:
  the install now keeps an RPATH to Qt's library directory.
- The GCC build with strict warnings failed on shadowed names in tests.
- Several tests assumed timings that a busy machine doesn't keep (a fixed
  wait, a port shared with a parallel copy, a callback on another thread).

## 0.4.1 (2026-11-30)

- Clicking a QML item in an agent-made window of a Qt Widgets application
  works ("is not shown in a window" before).
- The widgets-to-QML walkthrough, with the parts-bin example.

## 0.4.0 (2026-11-30)

- A library of QML templates for `ui_open_qml`, in the project and the user's
  configuration directory, opened by name once the user trusts their files
  ([0023](docs/design/0023-qml-template-library.md)).
- `signal_trace`: every signal a subtree emits while you act, without naming
  them first ([0021](docs/design/0021-signal-traces.md)).
- `qml_binding`: which properties are bound now, to find a binding an
  assignment broke ([0022](docs/design/0022-qml-binding-inspection.md)).

## 0.3.0 (2026-11-30)

- Input tools wait for scrolling views to stop before replying, and
  `screenshot` names the popups it can't show
  ([0020](docs/design/0020-scrolling-views-and-popup-windows.md)).

## 0.2.1 (2026-11-30)

- Sonde's own targets build with strict warnings as errors, and the warnings
  they found are fixed.

## 0.2.0 (2026-11-30)

- `{instance}` ports avoid clashes between checkouts, and two key mismatches
  between the application and `qtmcp-run` are fixed
  ([0019](docs/design/0019-avoiding-port-clashes.md)).

## 0.1.0 (2026-11-30)

The first tagged version: the server (Streamable HTTP and a local socket, on
the main thread or a worker), the object, window, input, model, state, layout,
action, signal and QML tools, events and stall detection, `qtmcp-bridge`,
`qtmcp-run` and `mcpcall.py`, `{instance}` endpoints for several checkouts,
the container workflow, hardening and fuzzing, and the walkthroughs.
