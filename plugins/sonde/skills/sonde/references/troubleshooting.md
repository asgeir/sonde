<!-- Written by tools/skill_references.py from docs/guide/reference.md: edit those, then run it. -->

# Troubleshooting, limitations and environment variables

Read this for a call that fails or isn't answered, something Sonde can't do, or what an environment variable does. Sections of Sonde's guides, as of Sonde 1.28.0.

## Troubleshooting

### The client can't connect

Check that the application printed no Sonde warning at startup. If you used
`listenFromEnvironment()`, check that the variable is set in the application's
environment, not just in your shell. Test the endpoint with the curl commands
in [Trying it by hand](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/using.md#trying-it-by-hand).

### `listenLocal()` fails with "in use by another process"

Another running application is listening on that name. The warning names it,
"Sonde: local server name 'myapp-mcp' is in use by another process: pid 1127
(/path/to/myapp)", where the system says who it is. Choose a different name, or
stop the other process. A stale socket file left by a crash is replaced
automatically.

The refused copy also leaves a record of it beside the socket, `<socket>.refused`
(on Windows, `sonde-<name>.refused` in the temporary directory), readable only by
its user. It holds the two process ids and the time. `sonde-bridge` and `sonde
status` read it to say which copy couldn't listen, and ignore it once that copy
has ended; the next copy that listens on the name removes it
([design 0105](https://github.com/asgeir/sonde/blob/v1.28.0/docs/design/0105-a-name-another-copy-holds.md)).

### HTTP requests get 400 "Missing Mcp-Session-Id header" or 404 "Session not found"

The client must call `initialize` first and send the `Mcp-Session-Id` it gets
back on every later request. Sessions end on `DELETE /mcp`, when the server
closes, or after 30 minutes without activity (unless the client has a
notification stream open; change the time with
`ServerLimits::sessionIdleTimeout`).

### Requests fail with 503 "Too many sessions" or "Too many connections", or a tool says "Too many tool calls in progress"

A `ServerLimits` limit was reached. Clients that never send `DELETE` leave
their sessions open until they time out. Resource reads and Sonde's own
methods count with tool calls against `maxConcurrentToolCalls`. Raise the limit with `setLimits()` if you
really need more.

### A cancelled HTTP request is answered with error -31004

A request cancelled with `notifications/cancelled` gets no answer, as MCP asks,
except over HTTP when it was alone in its POST: an HTTP request needs some
response, so it gets a JSON-RPC error with code `-31004`, "Cancelled", which the
client should ignore. A cancelled request in a batch is left out of the batch's
answer; a POST whose requests were all cancelled gets `202`.

### A tool says "The application's main thread has not responded for 5.0 s"

The server runs in WorkerThread mode and your GUI thread didn't start the
call in time: it is busy or blocked. Call `app_status` to see how long it has
been blocked, and read the `stalls` events once it recovers to see how long
the block lasted. If the application does long work on its GUI thread on
purpose, raise `ServerLimits::guiResponseTimeout`, or set it to 0 to wait
forever.

### A tool says it "started 30.0 s ago, and the main thread has been blocked inside it"

The call started, then your GUI thread stopped responding inside it, in a
deadlock, an endless loop or a long synchronous wait. The answer says where
the thread is now. The call may still finish: if it does, the `stalls`
event that ends the block says how. If the application does more than 30 s
of work on its GUI thread in one call on purpose, raise
`ServerLimits::blockedCallTimeout`, or set it to 0 to wait.

### Clicks or keys seem to do nothing

Take a `window_screenshot` to check the target is visible and not covered by a dialog.
Events to a window that is blocked by a modal dialog are ignored, just as for
a real user. Use `object_at` to see what is under the point you clicked.
For `QCheckBox` and `QRadioButton`, only the box and label react: with
`object` alone, `input_click` clicks there, but given `x` and `y`, click
within the box or label rather than the centre of a wide widget.

### Keyboard input goes to the wrong place

Keys go to the focused object of the target window. Pass `object` to
`input_keys` or `input_text` to focus a specific field first.

### Screenshots fail for a plain `QWindow`

Without a Widgets or Quick integration, Sonde falls back to
`QScreen::grabWindow()`. That needs screen-recording permission on macOS and
cannot capture covered windows on some platforms.

### No log messages appear in `event_read`

Only one `LogEventSource` can be active per process. If something else (a
second server, or your own code) installed one first, the second is inactive
and the call to install it prints a warning. Also check your Qt logging rules.

### `model_read` says "is not an item model and shows none"

Give the view (`QTableView`, `QListWidget`, `QComboBox`, a Qt Quick
`ListView`...), or the model itself. A QML `ListModel` is fine: it is a
`QAbstractItemModel`. But a Qt Quick view whose `model` is a JavaScript
array, a number, or a list of QObjects has no model to read; use `qml_eval`
on the view instead, for example `"model.length"` or `"model[3].name"`.

### `model_locate` says a cell "is not shown"

The row is in a collapsed tree item, filtered out by a proxy model, or the
view is hidden. In Qt Quick, the view must be visible for its delegates to
exist.

### `state_wait` timed out

That is a normal result, not an error: read its `state`, which says what it
saw last. A property without a NOTIFY signal is still checked every 50 ms.
If the object itself was never found, check the spec with `object_tree`.

### `qml_eval` says "Interrupted after ... ms"

The expression ran longer than `timeoutMs` (2 s by default), usually a loop
that never ends. The engine works normally afterwards.

### `state_diff` lists far too much

Pass `ignore` for properties that change on their own (`geometry`,
`cursorPosition`), or take the snapshot with `root` set to the part you
care about.

### Piping a script into `sonde-bridge`

This works: `sonde-bridge myapp-mcp < requests.jsonl`. When stdin closes, the
bridge delivers every request, waits for their responses (at most 30
seconds), then exits. It exits with status 0 when every request was
answered, and 1 when one wasn't: it gave up waiting, couldn't connect, or
the application closed the connection first. A request the application
never answered gets an error then, so the script hears which.

## Limitations

- Input is sent inside Qt, not through the platform. It doesn't bring the
  application to the front, it doesn't open an input method, and it
  doesn't change the platform's focus. From the background, the keyboard
  tools make the window active inside Qt only, for the call; the mouse tools
  leave it inactive. An input tool's reply says which
  ([When the window isn't active](driving.md#when-the-window-isnt-active)).
- Native drag and drop (`QDrag::exec()`) can be driven only where Qt runs the
  drag loop itself and reads Qt's own input, as on X11 (`xcb`) and the
  `minimal` platform. On macOS the platform's loop waits for the real mouse, and
  the `offscreen` platform ends every drag at once. On Windows Qt waits for the
  real mouse before it begins a drag, and does nothing else meanwhile, so the
  application would freeze: during `input_click` and `input_drag` Sonde ends that
  wait, after about 100 ms, and the drag ends without a drop. A drag started some
  other way, such as by `object_invoke`, freezes the application until the mouse
  moves.
- In Qt Quick, `object_at` returns the topmost visible item, which can be a
  decoration such as a focus frame. Target by object spec when that matters.
- Keyboard input to a window first makes it active (Qt Quick only delivers
  keys to an active window). Sonde asks the platform only while another of
  the application's windows is active; from the background the window is
  made active inside Qt only, for the call
  ([When the window isn't active](driving.md#when-the-window-isnt-active)).
- Input goes through `qt_handleMouseEvent` and `qt_handleKeyEvent`, the
  QtGui entry points QtTest uses, so it gets real `QGuiApplication`
  processing (double-clicks, enter and leave, popups, modality, shortcuts).
  They are exported but not documented API. Wheel events go through
  `qt_handleWheelEvent` the same way, or, in a Qt that doesn't export it, are
  sent as plain `QWheelEvent`s.
- For a window no integration handles, screenshots fall back to
  `QScreen::grabWindow()`, which may need screen-recording permission on
  macOS.
- Prompts, completions, sampling, elicitation and multi round-trip
  requests (other parts of MCP) are not implemented.
- `action_list`, `object_tree` and the other tools see only objects
  reachable from the windows and the application object. An action or model
  owned by nothing (created with no parent, held only by a pointer in your
  code) can't be found. Give such objects a parent.
- `model_read` reads only `QAbstractItemModel`s (see
  [Troubleshooting](#model_read-says-is-not-an-item-model-and-shows-none)).
- Snapshots stop at 2000 objects by default (10 000 at most); use `root` in
  big applications.
- Without `SONDE_NON_NATIVE_DIALOGS=1`, native file and colour dialogs can't
  be seen or driven ([Native dialogs](driving.md#native-dialogs)).

## Environment variables

Every environment variable Sonde reads, in one place. All of them are
optional.

**In the application** (read by the library):

| Variable | Read by | Effect |
|----------|---------|--------|
| `SONDE_HTTP` | `listenFromEnvironment()` | Listen for HTTP on a port, or `host:port`; `{instance}` picks a port for this build ([Step 3](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/using.md#step-3-switch-it-on)) |
| `SONDE_LOCAL` | `listenFromEnvironment()` | Listen on a local socket with this name; may contain `{instance}` ([Step 3](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/using.md#step-3-switch-it-on)) |
| `SONDE_TOKEN` | `listenFromEnvironment()` | Require `Authorization: Bearer <token>` on HTTP requests ([Security](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/reference.md#security)) |
| `SONDE_PROFILE` | `listenFromEnvironment()`, `sonde start` | `full` (the default), `observe` or `monitor`: what the listeners' clients may do ([profiles](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/tools.md#profiles-an-endpoint-that-only-watches)) |
| `SONDE_THREADED` | every `Server` created without a threading argument | `1`: start in WorkerThread mode, as `Server(ServerThreading::WorkerThread)` does ([Step 3](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/using.md#step-3-switch-it-on)) |
| `SONDE_NON_NATIVE_DIALOGS` | `installStandardTools()` | `1`: use Qt's own file and colour dialogs, which the tools can reach ([Native dialogs](driving.md#native-dialogs)) |
| `SONDE_STACK_SAMPLES` | `Server` | `off`: take no stack samples of stalls ([stack samples](events.md#where-the-main-thread-was-stack-samples)), nor of focus changes, windows and watched signals ([which code did it](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/tools.md#which-code-did-it)); `main`: only the main thread's, none of the other threads ([every thread](events.md#a-stall-that-lasts-and-every-thread)) |
| `SONDE_CRASH_RECORD` | `Server` (Linux, macOS) | `0`: don't record a fatal signal beside the local socket ([the application crashed](connecting.md#the-application-crashed)) |
| `SONDE_MARK_CAPACITY` | `Sonde::mark()`, at the process's first mark | How many marks each thread keeps, from 64 to 1048576, instead of 8192, unless the application calls `setMarkCapacity()`. A value that isn't one is ignored, with a warning ([marks](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/without-qt.md#timing-marks)) |
| `SONDE_STACK_SAMPLES_SIGNAL` | `Server` (Linux) | The signal to sample the main thread with, instead of `SIGURG` (or `SIGRTMIN + 3` when the application handles `SIGURG`); no other is tried ([stack samples](events.md#where-the-main-thread-was-stack-samples)) |
| `SONDE_ACTIVATE_INSIDE_QT` | `input_keys`, `input_text`, `input_drag` | `0` stops the keyboard tools and `input_drag` making a window active inside Qt when the application is in the background, for an application that misbehaves when its window gains and loses focus. They then act on the inactive window, and say what that changed (designs [0079](https://github.com/asgeir/sonde/blob/v1.28.0/docs/design/0079-activating-a-window-inside-qt.md) and [0141](https://github.com/asgeir/sonde/blob/v1.28.0/docs/design/0141-a-drag-from-the-background.md), [tools.md](driving.md#when-the-window-isnt-active)) |
| `SONDE_TRACE` | `Server` | A file to write every request the server receives and every reply it sends to, one JSON line each (`ms`, `kind`, `session`, `message`), with images from replies saved in a folder beside it (`session.jsonl` → `session-images/`). An existing trace is added to: each start of the application writes a `start` line with its process id and the time, and `ms` counts from there. For walkthroughs and demonstrations; it holds whatever the tools read, so debug builds only (design [0056](https://github.com/asgeir/sonde/blob/v1.28.0/docs/design/0056-a-website-for-people-and-agents.md)) |
| `SONDE_QML_DEBUG` | `Sonde::Quick` | `0`, `off`, `false` or `no`: don't start the QML debug service `qml_binding` uses ([qml_binding](qml.md#is-it-still-bound-qml_binding)) |
| `SONDE_QML_LIBRARY` | `Sonde::Quick` | The project's QML template library, instead of the `.sonde/qml/` found above the executable or working directory ([templates](qml.md#saved-windows-templates)) |
| `SONDE_TRUST_FILE` | `Sonde::Quick` | The trust file, instead of `~/.config/sonde/trust.json` ([templates](qml.md#saved-windows-templates)) |

**In the tools** (`sonde`, `sonde-bridge`):

| Variable | Read by | Effect |
|----------|---------|--------|
| `SONDE_URL` | `sonde` calling tools (`call`, `tools`, `describe`) | The HTTP endpoint to call, instead of the one `.sonde/config.json` gives ([Trying it by hand](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/using.md#trying-it-by-hand)) |
| `SONDE_LOCAL` | `sonde` calling tools | The local socket to call, as `--local` does, when neither `--url` nor `SONDE_URL` is given ([agent-loop.md](connecting.md#3-choose-how-the-agent-connects)) |
| `SONDE_TOKEN` | `sonde` calling tools | The bearer token to send; `--token` takes precedence |
| `SONDE_QML_LIBRARY`, `SONDE_TRUST_FILE` | `sonde trust` (and the trust file, `sonde migrate`) | As in the application, so `sonde` reads and writes where the application does |

`sonde start` sets `SONDE_HTTP` and `SONDE_LOCAL` for the application from
`.sonde/config.json` ([agent-loop.md](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/agent-loop.md)). `sonde-bridge` reads
none: it takes the socket name as an argument.

**Developing Sonde itself** (see [developing.md](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/developing.md)):

| Variable | Read by | Effect |
|----------|---------|--------|
| `SONDE_BUILD_DIR` | `tools/check.py` | The build directory, instead of `build` |
| `SONDE_REQUIRE_TOOLS` | `tools/check.py`, `tests/docker_test.py` | `1`: fail instead of skipping when clang-tidy, Doxygen or Docker is missing (CI sets it) |
| `SONDE_SMOKE_TIMEOUT` | `tools/check.py` | How long the smoke test may take, in seconds |
| `SONDE_SMOKE_PORT_HALF` | the smoke test | `0` or `1`: which half of its port blocks a run takes, so that two runs side by side never share a port (`tools/check.py` sets it) |
| `SONDE_TEST_SONDE` | `tests/docker_test.py` | The `sonde` program to test, instead of the one in `build/` |
| `SONDE_THREADED` | the unit and smoke tests | `1`: run them in WorkerThread mode, as the `*.worker` tests do |
| `SONDE_CHAOS_SEED`, `SONDE_CHAOS_STEPS` | the chaos test | The seed, and how many steps a run takes ([the chaos test](https://github.com/asgeir/sonde/blob/v1.28.0/docs/guide/developing.md#the-chaos-test)) |
| `SONDE_CHAOS_CONTAINER`, `SONDE_CHAOS_OUT` | the chaos test | Set by its image: the marker that it runs in its container, and where failure logs go |
