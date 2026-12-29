# Reference

Environment variables, WorkerThread mode, the `sonde` command's man pages
and completions, what stays the same between releases, security,
troubleshooting, the protocol, and limitations.

## Environment variables

Every environment variable Sonde reads, in one place. All of them are
optional.

**In the application** (read by the library):

| Variable | Read by | Effect |
|----------|---------|--------|
| `SONDE_HTTP` | `listenFromEnvironment()` | Listen for HTTP on a port, or `host:port`; `{instance}` picks a port for this build ([Step 3](using.md#step-3-switch-it-on)) |
| `SONDE_LOCAL` | `listenFromEnvironment()` | Listen on a local socket with this name; may contain `{instance}` ([Step 3](using.md#step-3-switch-it-on)) |
| `SONDE_TOKEN` | `listenFromEnvironment()` | Require `Authorization: Bearer <token>` on HTTP requests ([Security](#security)) |
| `SONDE_PROFILE` | `listenFromEnvironment()`, `sonde start` | `full` (the default), `observe` or `monitor`: what the listeners' clients may do ([profiles](tools.md#profiles-an-endpoint-that-only-watches)) |
| `SONDE_THREADED` | every `Server` created without a threading argument | `1`: start in WorkerThread mode, as `Server(ServerThreading::WorkerThread)` does ([Step 3](using.md#step-3-switch-it-on)) |
| `SONDE_NON_NATIVE_DIALOGS` | `installStandardTools()` | `1`: use Qt's own file and colour dialogs, which the tools can reach ([Native dialogs](tools.md#native-dialogs)) |
| `SONDE_STACK_SAMPLES` | `Server` | `off`: take no stack samples of stalls ([stack samples](tools.md#where-the-main-thread-was-stack-samples)), nor of focus changes, windows and watched signals ([which code did it](tools.md#which-code-did-it)); `main`: only the main thread's, none of the other threads ([every thread](tools.md#a-stall-that-lasts-and-every-thread)) |
| `SONDE_CRASH_RECORD` | `Server` (Linux, macOS) | `0`: don't record a fatal signal beside the local socket ([the application crashed](agent-loop.md#the-application-crashed)) |
| `SONDE_MARK_CAPACITY` | `Sonde::mark()`, at the process's first mark | How many marks each thread keeps, from 64 to 1048576, instead of 8192, unless the application calls `setMarkCapacity()`. A value that isn't one is ignored, with a warning ([marks](without-qt.md#timing-marks)) |
| `SONDE_STACK_SAMPLES_SIGNAL` | `Server` (Linux) | The signal to sample the main thread with, instead of `SIGURG` (or `SIGRTMIN + 3` when the application handles `SIGURG`); no other is tried ([stack samples](tools.md#where-the-main-thread-was-stack-samples)) |
| `SONDE_ACTIVATE_INSIDE_QT` | `input_keys`, `input_text`, `input_drag` | `0` stops the keyboard tools and `input_drag` making a window active inside Qt when the application is in the background, for an application that misbehaves when its window gains and loses focus. They then act on the inactive window, and say what that changed (designs [0079](../design/0079-activating-a-window-inside-qt.md) and [0141](../design/0141-a-drag-from-the-background.md), [tools.md](tools.md#when-the-window-isnt-active)) |
| `SONDE_TRACE` | `Server` | A file to write every request the server receives and every reply it sends to, one JSON line each (`ms`, `kind`, `session`, `message`), with images from replies saved in a folder beside it (`session.jsonl` → `session-images/`). An existing trace is added to: each start of the application writes a `start` line with its process id and the time, and `ms` counts from there. For walkthroughs and demonstrations; it holds whatever the tools read, so debug builds only (design [0056](../design/0056-a-website-for-people-and-agents.md)) |
| `SONDE_QML_DEBUG` | `Sonde::Quick` | `0`, `off`, `false` or `no`: don't start the QML debug service `qml_binding` uses ([qml_binding](tools.md#is-it-still-bound-qml_binding)) |
| `SONDE_QML_LIBRARY` | `Sonde::Quick` | The project's QML template library, instead of the `.sonde/qml/` found above the executable or working directory ([templates](qml-windows.md#saved-windows-templates)) |
| `SONDE_TRUST_FILE` | `Sonde::Quick` | The trust file, instead of `~/.config/sonde/trust.json` ([templates](qml-windows.md#saved-windows-templates)) |

**In the tools** (`sonde`, `sonde-bridge`):

| Variable | Read by | Effect |
|----------|---------|--------|
| `SONDE_URL` | `sonde` calling tools (`call`, `tools`, `describe`) | The HTTP endpoint to call, instead of the one `.sonde/config.json` gives ([Trying it by hand](using.md#trying-it-by-hand)) |
| `SONDE_LOCAL` | `sonde` calling tools | The local socket to call, as `--local` does, when neither `--url` nor `SONDE_URL` is given ([agent-loop.md](agent-loop.md#3-choose-how-the-agent-connects)) |
| `SONDE_TOKEN` | `sonde` calling tools | The bearer token to send; `--token` takes precedence |
| `SONDE_QML_LIBRARY`, `SONDE_TRUST_FILE` | `sonde trust` (and the trust file, `sonde migrate`) | As in the application, so `sonde` reads and writes where the application does |

`sonde start` sets `SONDE_HTTP` and `SONDE_LOCAL` for the application from
`.sonde/config.json` ([agent-loop.md](agent-loop.md)). `sonde-bridge` reads
none: it takes the socket name as an argument.

**Developing Sonde itself** (see [developing.md](developing.md)):

| Variable | Read by | Effect |
|----------|---------|--------|
| `SONDE_BUILD_DIR` | `tools/check.py` | The build directory, instead of `build` |
| `SONDE_REQUIRE_TOOLS` | `tools/check.py`, `tests/docker_test.py` | `1`: fail instead of skipping when clang-tidy, Doxygen or Docker is missing (CI sets it) |
| `SONDE_SMOKE_TIMEOUT` | `tools/check.py` | How long the smoke test may take, in seconds |
| `SONDE_SMOKE_PORT_HALF` | the smoke test | `0` or `1`: which half of its port blocks a run takes, so that two runs side by side never share a port (`tools/check.py` sets it) |
| `SONDE_TEST_SONDE` | `tests/docker_test.py` | The `sonde` program to test, instead of the one in `build/` |
| `SONDE_THREADED` | the unit and smoke tests | `1`: run them in WorkerThread mode, as the `*.worker` tests do |
| `SONDE_CHAOS_SEED`, `SONDE_CHAOS_STEPS` | the chaos test | The seed, and how many steps a run takes ([the chaos test](developing.md#the-chaos-test)) |
| `SONDE_CHAOS_CONTAINER`, `SONDE_CHAOS_OUT` | the chaos test | Set by its image: the marker that it runs in its container, and where failure logs go |

## If the main thread blocks: WorkerThread mode

By default, Sonde runs on the thread that owns the `Server`. So
when that thread is blocked (a long computation, a synchronous call, a
deadlock), clients get no answer at all. Create the server with
`Sonde::Server mcp(Sonde::ServerThreading::WorkerThread)`, or set
`SONDE_THREADED=1`, and the transports and the protocol move to a worker
thread called "sonde-io":
- `ping`, `initialize` and `tools/list` keep answering while your thread is
  blocked.
- Tool handlers, resource readers and cancel callbacks still run on the
  `Server`'s thread, so your tools need no changes.
- Tools and resources added before `listen*()` are announced on the
  server's thread's next turn. A session, or a `subscriptions/listen`, is
  told only of changes made after it began, so a client isn't told of what
  its first list already had.
- A tool call made during a block waits. If your thread doesn't start it
  within 5 s (`ServerLimits::guiResponseTimeout`), the call fails with an
  error that says the main thread seems blocked, and the handler never runs.
  Resource reads, and Sonde's own methods that need your thread, work the
  same way.
- A call that started in time may take as long as it needs, while your
  thread keeps responding. If your thread stops responding while the call
  is in flight, such as a method `object_invoke` called that deadlocks,
  Sonde answers the call itself after 30 s
  (`ServerLimits::blockedCallTimeout`): an error that says the call started,
  how long the main thread has been blocked, and where it is now (its stack
  samples). The call goes on. If it finishes after all, what it does still
  happens, its result is not sent, and the `stalls` event that ends the
  block says how it ended (design
  [0058](../design/0058-a-call-that-blocks-the-main-thread.md)). Resource
  reads work the same way.
- The same holds for a thread that pumps a `ThreadPort`
  ([extending.md](extending.md#threads-without-an-event-loop)): 5 s for it to
  start a request, and once started, 30 s before Sonde answers that the
  request goes on (design
  [0174](../design/0174-a-port-request-that-takes-its-time.md)).
- The `app_status` tool answers on the worker thread, even during a block:
  whether the main thread is responding, how long it has been blocked, how
  many calls are waiting for it, where the main thread is now
  ([stack samples](tools.md#where-the-main-thread-was-stack-samples)), and the last
  few stalls. The main thread counts as responding while its heartbeat, a 100 ms
  timer, is at most 250 ms late; starting a call, and finishing one added with
  `addTool()`, count as a heartbeat too, so a long call isn't taken for a block
  once it is over.
- `event_read`, `event_wait` and the `events://` resources also answer
  during a block. Events from other threads, such as log messages from a
  network thread, arrive in the meantime, so an agent can watch what the
  rest of the application does while the main thread is stuck.

[Design 0015](../design/0015-threaded-transport.md) describes it.

## The sonde command: man pages and completions

`man sonde` describes every command, `man sonde-bridge` the bridge, and
`man sonde-viewer` the program `sonde view` runs. The package installs them
(`sonde-viewer`'s where it is built), with completions for bash and zsh that complete
commands, options, files, and tool names from the running application.
Windows and cross-compiled builds have no man pages or completions; use
`sonde --help`, which says the same.

If you installed Sonde under a prefix the system doesn't search, such as
`~/opt/sonde`, tell the shell where they are:

```bash
export MANPATH="$HOME/opt/sonde/share/man:$MANPATH"
```

For bash, source `share/bash-completion/completions/sonde` from `~/.bashrc`;
for zsh, add `share/zsh/site-functions` to `fpath` before `compinit` in
`~/.zshrc`. Or, for a `sonde` that isn't installed, such as `build/sonde`,
load the script from `sonde` itself, in `~/.bashrc` or after `compinit` in
`~/.zshrc`:

```bash
eval "$(build/sonde completion bash)"   # or: completion zsh
```

(`eval` works with macOS's bash 3.2, where `source <(...)` reads nothing.)

Besides tool names, they complete the templates `sonde trust` can trust
and, after `--docker`, the running containers. To leave the man pages and
completions out of an installed package, configure with
`-DSONDE_INSTALL_SHELL_FILES=OFF`.

`sonde --version` prints the version. A command `sonde` doesn't know, such
as `sonde lint`, runs `sonde-lint` from `PATH` with the rest of the
arguments, as git does, so a project can add commands of its own.

## Stability

From 1.0, Sonde keeps these promises within a major version (design
[0031](../design/0031-public-api-for-1-0.md)). Before 1.0, a minor release
could change anything; the changelog says how to move from each to the next.

- **Your C++ code keeps building.** Code that builds with 1.0 builds with
  every 1.x, without new warnings unless it uses something deprecated. A
  minor release may deprecate something, with `[[deprecated]]` and a note that
  says what to use instead; it is removed only in the next major version.
  Define `SONDE_DISABLE_DEPRECATED_BEFORE` (`<sonde/global.h>`, which
  every header includes; for example to
  `SONDE_VERSION_CHECK(1, 2, 0)`) to remove what was deprecated up to that
  version from the headers, and check that your code doesn't use it.
- **Rebuild for a new minor version.** The binary interface stays the same
  only within a minor version (1.2.0 to 1.2.5, not 1.2 to 1.3): a shared
  library's version is `major.minor`, so a program built against 1.2 doesn't
  load 1.3's. The package finds any 1.x at least as new as the one you ask
  for (`find_package(Sonde 1.8)` finds 1.12), since your code is then built
  against its headers. Classes keep their data
  in a private part (`Sonde::PrivatePtr`, `<sonde/privateptr.h>`), which
  lets a patch release fix them without changing their size.
- **Structs only grow at the end.** `ToolDefinition`, `ServerLimits`,
  `Event` and the other plain structs may get new fields after the existing
  ones, with defaults that keep the old behaviour, so code that fills them
  in by position keeps working.
- **`GuiIntegration` may get new hooks,** always with a "not handled"
  default, so an integration written for 1.0 still builds.
- **The tools:** no tool or argument is renamed or removed. New tools,
  optional arguments and `structuredContent` fields may be added. Tool
  descriptions and text output are written for models, and may change in any
  release. `$message` is Sonde's own field in structured content: what a
  tool says beyond its data (design
  [0040](../design/0040-what-the-model-sees.md)).
- **The `sonde` command, the files in `.sonde/`, the environment variables
  and the CMake package:** no command, option, file, key, variable or target
  is renamed or removed, and a file written by 1.0 is read by every 1.x.
  Text output and error messages may change; scripts should use exit
  statuses, and `--json` where there is one.
- **Not promised:** the wording of human-readable text (such as
  `ObjectTree::describe()` and `Event::toLine()`), anything in a `_p.h`
  header or a `*Private` class, and the wire protocol beyond what MCP
  specifies. Nor the methods and fields of an MCP extension that is still
  Beta, such as the [Events extension](#the-events-extension): they follow the
  extension, and may change in a minor release when it does. The guides name
  the date of the extension's text that Sonde implements.

`<sonde/version.h>` has the version the headers are: `SONDE_VERSION_STR`,
and `SONDE_VERSION`, to compare with `SONDE_VERSION_CHECK(major, minor,
patch)` in an `#if`. `Sonde::version()` is the version linked.

## Security

Sonde is a remote control for your process. `object_set` and
`object_invoke` can do anything your code can do, and the input tools can do
anything a user can do. Treat an enabled server like an open debugger port.

### Who Sonde protects you from, and who not

**Sonde keeps out other people's programs. It does not protect you from the
agent you connect.**

- **Kept out:** other users' processes on the local socket, and web pages
  in a browser (see below). On HTTP, any process on the machine can connect
  to `127.0.0.1`, whichever user runs it, unless you set a token.
- **Not kept out: the agent you connected.** In a debug build it can do
  anything the application can: set any property, call any method, run any
  QML with `ui_open` or `qml_eval`, and click anything, including a dialog
  that asks you to approve something. So these are **not boundaries
  against the agent**:
  - template trust ([Trusting templates](qml-windows.md#trusting-templates)):
    it stops QML that changed in a pull from running by habit, not an agent
    that runs `sonde trust` or clicks "Trust";
  - your own approval dialogs, in the same application the agent drives.

  If you don't trust the agent, don't give it Sonde in an application with
  data or access you care about, or run both somewhere isolated, such as a
  devcontainer (see [containers.md](containers.md)).
- **In a release build** with a server of your own
  ([release.md](release.md)), the gate is your approval: the user decides
  whether a client gets in. What they decide from is weak. The client names
  itself, so its name proves nothing. `SessionPeer` says which process is at
  the other end of a local socket and its parent, as far as the system tells
  Sonde; that helps the user recognise what they just started, but is no
  proof of identity (a process can be started through a wrapper, and a
  process id can be reused). Over HTTP, Sonde knows only the address. Keep
  the tools narrow, so a client let in by mistake can do little.

What Sonde does to protect you:

- HTTP listens on `127.0.0.1` unless you choose another address.
- HTTP requests from a web browser on another origin are refused (status 403).
  This stops a malicious web page from reaching your local server through DNS
  rebinding. Requests from `localhost` pages are allowed.
- The local socket can only be opened by the user who started the application.
- `SONDE_TOKEN` or `setHttpAuthToken()` adds a bearer token to HTTP.
- **Profiles** limit what an endpoint's clients may do: a `monitor` or
  `observe` listener's clients can't act on the application, whatever they
  call ([profiles](tools.md#profiles-an-endpoint-that-only-watches)). An
  approval handler can lower a client's profile with `approve(ToolProfile)`.
- **Approving clients** (`<sonde/session.h>`): with `setSessionApproval()`,
  set before listening, each new client waits until your handler calls
  `approve()` or `deny()` on its `SessionRequest`, which says what the
  client calls itself, the transport, and on a local socket the process at
  the other end (`SessionPeer`). One not answered within `approvalTimeout`
  (2 minutes) is refused. `sessions()` lists the clients let in, and
  `endSession()` disconnects one. A client of MCP 2026-07-28 can read the
  name, version and instructions you give the server before you answer
  ([MCP 2026-07-28](#mcp-2026-07-28)): put nothing secret in them. With a
  handler set, 2026-07-28 clients use HTTP only through a session
  ([Over HTTP](#over-http)). Meant for release builds:
  [release.md](release.md#step-2-make-it-an-explicit-opt-in) shows a dialog
  that asks the user.
- Object ids are checked against the live object tree before use, so a client
  cannot make Sonde dereference an arbitrary address. An id of an object that has
  gone is refused, even when another object is at its address now.
- `ServerLimits` caps sessions, connections, request size, request time,
  concurrent tool calls and what waits to be written to a client, so a
  misbehaving client gets an error, or is held back, instead of exhausting the
  application. Change them with `setLimits()`:

  | Field | Default |
  |-------|---------|
  | `maxSessions` | 32 |
  | `maxHttpConnections` | 32 |
  | `maxRequestBytes` | 4 MiB |
  | `requestTimeout` | 30 s, to send a whole HTTP request |
  | `maxConcurrentToolCalls` | 16 per session, tool calls, resource reads and Sonde's own methods together; 2026-07-28 requests over HTTP have no session, and share one limit |
  | `sessionIdleTimeout` | 30 min (0: sessions never expire) |
  | `guiResponseTimeout` | 5 s (WorkerThread mode: time for the main thread to start a call; in either mode, for a thread port to start a request; 0 waits forever) |
  | `blockedCallTimeout` | 30 s (WorkerThread mode: how long the main thread may be blocked while a call it started is in flight, before Sonde answers the call; in either mode, how long a request a thread port started may run before Sonde answers; 0 waits forever) |
  | `approvalTimeout` | 2 min (how long a client waits for the application's approval; 0 waits forever) |
  | `maxPendingWriteBytes` | 64 MiB per connection (0: no limit) |

  A client that stops reading is held back rather than cut off. Once more than
  `maxPendingWriteBytes` sent to it waits unread, Sonde reads no more of its
  requests and drops the notifications to it. When it has read half of that,
  Sonde goes on, and a warning log notification says how many notifications were
  dropped. A response is always sent whole, however large.

  The times are `std::chrono::milliseconds`: `limits.requestTimeout = 10s;`
  with `using namespace std::chrono_literals;`.

What you should do:

- Do not ship the standard tools in release builds (see [Only in debug
  builds](using.md#only-in-debug-builds)). For a release API, follow
  [release.md](release.md).
- Do not bind HTTP to a public address (`QHostAddress::Any`) unless you have to.
  If you do, set a token, and remember that the traffic is not encrypted.
- Remember that screenshots and `object_inspect` can expose whatever data is in
  the application.
- `installQuickIntegration()` turns on Qt's QML debugging with only the
  engine debug service, connected to a local socket that only your user can
  open and that Sonde closes once Qt has connected. It gives nothing beyond
  what `qml_eval` already gives; set `SONDE_QML_DEBUG=0` to turn it off.
- Saved QML templates open only once you trust their content (see [Trusting
  templates](qml-windows.md#trusting-templates)). Read a template before you trust it,
  especially one that arrived with a pull.

## Troubleshooting

### The client can't connect

Check that the application printed no Sonde warning at startup. If you used
`listenFromEnvironment()`, check that the variable is set in the application's
environment, not just in your shell. Test the endpoint with the curl commands
in [Trying it by hand](using.md#trying-it-by-hand).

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
([design 0105](../design/0105-a-name-another-copy-holds.md)).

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

## Protocol

- Negotiates MCP `2025-11-25`, `2025-06-18`, `2025-03-26` and `2024-11-05`,
  and speaks `2026-07-28`, which has no handshake, on the local socket,
  through the bridge and over HTTP ([below](#mcp-2026-07-28)). The HTTP
  transport follows the 2025-03-26 and later "Streamable HTTP" rules, and
  2026-07-28's; clients of the older `2024-11-05` HTTP+SSE transport use the
  local socket through the bridge instead.
- HTTP: `POST /mcp` returns `application/json`, unless a tool call reports
  progress before it is answered. Then the answer is a server-sent-event
  stream: the progress, then the response, which ends the stream and the
  connection (`Connection: close`). A batch's responses are an event each. So
  progress arrives before its call's answer, with or without a GET stream
  (design [0118](../design/0118-progress-on-the-calls-own-stream.md)). `GET
  /mcp` with `Accept: text/event-stream` opens the notification stream, for
  everything that belongs to no one request: log messages, list changes and
  resource updates. `DELETE /mcp` ends the session. Sessions use
  `Mcp-Session-Id` and expire after 30 minutes idle without a stream.
- The local socket carries newline-delimited JSON-RPC.
- Before 2026-07-28, a request before `initialize` gets JSON-RPC error
  -32002, as MCP requires, and so does one from a client still waiting for
  [approval](#security). `ping` is always answered.
- Supports tool `listChanged`, resource `subscribe`/`listChanged`,
  `logging/setLevel`, progress notifications and cancellation. Each event
  source's events also go out as MCP log notifications and as a resource,
  `events://<source>`.
- Input that fails a tool's schema check (unknown arguments, required
  fields, types, enums) comes back as a tool error, so the model can correct
  itself. Unlike plain JSON Schema, an argument the schema's `properties`
  doesn't list is refused unless `additionalProperties` allows it, so a
  misspelt argument isn't silently dropped.

### MCP 2026-07-28

A client of MCP 2026-07-28 sends no `initialize`: every request carries the
protocol version and the client's capabilities in its `_meta`. Sonde answers
each request in the era it comes in, so older clients work as before
([design 0073](../design/0073-mcp-without-a-handshake.md)).

- **On the local socket, through the bridge, and over HTTP**
  ([below](#over-http)).
- **`server/discover`** says the versions, capabilities and instructions. It
  is answered at once, also to a client still waiting for
  [approval](#security), so such a client can read the application's name,
  version and instructions before you let it in.
- **Approval is per connection:** the first request other than
  `server/discover` asks your handler. That request, and those after it,
  wait for the answer; a refusal fails them and closes the connection.
- **Every result** has `resultType: "complete"` and the server's name and
  version in `_meta`. Lists and `resources/read` say `ttlMs: 0` and
  `cacheScope: "private"`: Sonde's tools and resources change while it runs.
- **`subscriptions/listen`** replaces `resources/subscribe` and the
  notification stream: it carries the `list_changed` and
  `resources/updated` notifications it asked for, tagged with its request
  id. Prompts Sonde has none of, so it doesn't agree to their notifications.
  A session may have `maxConcurrentToolCalls` of them open, counted apart
  from its calls; 2026-07-28 requests over HTTP share one such limit. One
  more is refused with `-32025` and `data.limit` `subscriptions`.
- **No log notifications:** 2026-07-28 deprecates them. Events come through
  the [Events extension](#the-events-extension) instead, and stay in
  `event_read`, `event_wait` and the `events://` resources.
- **Removed methods** (`ping`, `logging/setLevel`, `resources/subscribe`,
  `resources/unsubscribe`) get "method not found", `-32601`.
- **The bridge** relays such a client as it is. While it waits for the
  application, it answers a 2026-07-28 request with `-31002`, so a client
  that also speaks the older versions falls back to `initialize`, and one
  that doesn't hears what to do. When the application restarts, the bridge
  sends the client's open `subscriptions/listen` requests again, and tells
  each that its lists may have changed. It keeps
  [event streams](#the-events-extension) open the same way.
- **Errors** for 2026-07-28 requests:

  | Code | Meaning |
  |---|---|
  | `-32602` | A required `_meta` field is missing, or the resource doesn't exist (with `data.uri`) |
  | `-32022` | The protocol version isn't one Sonde speaks (with `data.supported` and `data.requested`) |
  | `-32020` | Over HTTP: a required header is missing, or doesn't match the body |
  | `-31001` | Your approval handler refused the client |
  | `-31002` | The bridge isn't connected to the application |
  | `-31003` | The application's Sonde is older than the bridge's, and speaks only earlier versions |
  | `-31004` | Cancelled, over HTTP ([above](#a-cancelled-http-request-is-answered-with-error--31004)) |
  | `-32023` | No such event type (with `data.kind: "event"`): see [below](#the-events-extension) |
  | `-32025` | Too many event streams open on this connection, or over HTTP (with `data.limit` and `data.max`) |

#### Over HTTP

A 2026-07-28 client has no session over HTTP: each request is a `POST` of its
own, and Sonde tells it apart by its body, or by its `MCP-Protocol-Version`
header ([design 0073](../design/0073-mcp-without-a-handshake.md), phase 2).

- **Headers:** `MCP-Protocol-Version`, `Mcp-Method`, and for `tools/call`
  and `resources/read` `Mcp-Name` (the tool's name or the resource's URI,
  Base64-encoded as `=?base64?…?=` when it isn't plain ASCII). One missing,
  or different from the body, gets `400` with `-32020`. So does an
  unsupported version (`-32022`) or a missing `_meta` field (`-32602`).
  `Mcp-Session-Id` is ignored.
- **One message per `POST`:** a batch, or a response from the client, gets
  `400`; a notification gets `202`. An unknown method gets `404` with
  `-32601`.
- **The answer** is plain JSON, unless the request has something to send
  before it: progress, a `subscriptions/listen` or an `events/stream`. Then
  it is a server-sent-event stream, and the final response ends it and the
  connection. Closing the connection cancels the request; nothing more is
  sent for it. A stream's answer says `Connection: close`: a request sent
  behind it on the same connection is dropped, unanswered, and the client
  sends it again on another.
- **The application doesn't see these clients:** they aren't in
  `sessions()` and emit no `sessionStarted`, and `ToolCall::sessionId()` is
  empty for their calls. They share one `maxConcurrentToolCalls` between
  them, so a busy client can hold back another.
- **With an approval handler** there is nothing to approve them by, so they
  get `400` with `-32600`, as a request without `Mcp-Session-Id` always has.
  A client that also speaks the older versions then falls back to
  `initialize`, and is asked about as before.

### The Events extension

A client of MCP 2026-07-28 can read Sonde's events through MCP's
[Events extension](https://modelcontextprotocol.io/extensions/events/overview)
(`io.modelcontextprotocol/events`), which `server/discover` declares. Sonde
implements the extension's text as it stood on 2026-12-08, while the extension
is still Beta ([design 0075](../design/0075-the-events-extension.md);
[Stability](#stability) says what that means for you). Clients of the earlier
versions don't get it; they keep the log notifications and `event_wait`.

- **Each event source is an event type**, named as the source: `log`,
  `stalls`, `focus`, `windows`, `signals`, `handover`, and each source you add with
  `Server::addEventSource()`. `events/list` lists them. A type's arguments are
  the filters `minLevel`, `category` (exact), `contains` and `regex`. Its
  payload is the event as `event_read` shows it, without the source and the
  time, which the extension carries itself. Sonde's own sources describe their
  `data` field by field; yours say only that it is an object.
- **`events/poll`** answers at once from the event buffer: at most
  `maxEvents` (100 by default, 1,000 at most), with `hasMore` when more
  follow, and `nextPollMs`.
- **`events/stream`** sends `notifications/events/active`, then the
  buffered events from its cursor, then each new one, and a heartbeat when it
  has been quiet for its interval: what the client asks, between 5 and 60
  seconds, 30 by default. Each connection may hold as many streams as
  `ServerLimits::maxConcurrentToolCalls`, apart from its calls; over HTTP,
  all 2026-07-28 clients together.
- **Cursors** say where a client got to, so it can carry on without missing
  anything the buffer still has. No cursor means "from now". A cursor older
  than the buffer, or from an earlier run of the application, starts at the
  oldest event still buffered, and the answer says `truncated: true`, the
  extension's sign that some events were lost.
- **A client that stops reading** loses nothing the buffer still holds: once
  it catches up, its streams carry on from where they stopped, and say
  `truncated` only if the buffer dropped some events meanwhile.
- **Sources come and go:** a `subscriptions/listen` that asks for
  `eventsListChanged` hears when they do, and a stream whose source is
  destroyed ends with `notifications/events/terminated`.
- **Through the bridge,** a stream lives on while the application restarts:
  the bridge sends heartbeats meanwhile, then asks the new run for the events
  after the last cursor it relayed. The client sees one `active` with
  `truncated: true`, the new run, and then its events.

## Limitations

- Input is sent inside Qt, not through the platform. It doesn't bring the
  application to the front, it doesn't open an input method, and it
  doesn't change the platform's focus. From the background, the keyboard
  tools make the window active inside Qt only, for the call; the mouse tools
  leave it inactive. An input tool's reply says which
  ([When the window isn't active](tools.md#when-the-window-isnt-active)).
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
  ([When the window isn't active](tools.md#when-the-window-isnt-active)).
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
  be seen or driven ([Native dialogs](tools.md#native-dialogs)).
