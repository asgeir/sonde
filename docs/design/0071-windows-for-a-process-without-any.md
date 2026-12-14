# 0071: Windows for a process that has none

| | |
|---|---|
| **Status** | Implemented (phase 1 in 1.14.0, phase 2 in 1.15.0) |
| **Implemented in** | "Add sonde view, a window for a process without any (0071 phase 1) (#12)" (2026-12-08); "Show an application's models in sonde view's windows (0071 phase 2)" (2026-12-10) |
| **Created** | 2026-12-07 |
| **Updated** | 2026-12-13 |
| **Updated by** | [0100](0100-reading-values.md) (object_inspect's structured content), [0114](0114-the-viewers-windows-beside-the-applications.md) (the viewer's windows beside the application's) |
| **Related** | [0011](0011-qml-windows.md) (`ui_open`), [0034](0034-instruments.md) (instruments), [0038](0038-bridge-before-the-application.md) (the bridge before the application), [0051](0051-a-docker-bridge-that-stays.md) (the Docker bridge), [0068](0068-sonde-in-code-that-isnt-qt.md) (Sonde in code that isn't Qt), [0027](0027-tool-names-and-token-cost.md) (what the tool list costs) |

## Summary

A daemon has no windows: a `QCoreApplication`, or a server in plain C++ with
Sonde::Embedded. Sonde inspects it as well as any application, but `ui_open` and the
instruments need a `QGuiApplication` in the same process, so nobody can watch its state
live, neither the agent nor the person beside it. This document proposes `sonde view`: a
small GUI program that sits where `sonde bridge` sits, between the agent and the daemon. It
relays the daemon's tools as the bridge does, and adds the window tools the daemon lacks.
Its windows run the same QML as in a GUI application, with the same `sonde` object, whose
objects, values and events come from the daemon over MCP. So the four instruments work on a
daemon unchanged, and an agent writes windows for it as it would for any application.

## Motivation

- **Daemons are where watching matters.** A server's queue depth, a pipeline's rate, a
  connection's state: values that change many times a second, in a process with no window
  to show them. Today the agent samples them (`state_record`, `mark_read`) and reasons from
  text, and the person beside it sees nothing at all.
- **The instruments already exist** (0034): `strip-chart`, `timeline`, `inspector`,
  `model-table`, tested on every platform. They read the application only through the
  objects they were given and the `sonde` object a window has (`objects`, `params`,
  `read()`, `describe()`, `describeValue()`, `recentEvents()`, the `event` signal,
  `model()`); none of them touches anything else of the process.
- **The bridge is already the process between.** `sonde bridge` relays an agent's MCP
  connection to the application, survives restarts (0038) and reaches containers (0051).
  A process there that can also draw is the smallest step to windows for a daemon.
- **The work use-case** (0068): a gRPC server in plain C++, in a container, timed by marks.
  Its state is visible to the agent through ports, but not live, and not to a person.

Goals:
- a daemon's state in the instruments, live, with one `ui_open` call, as in a GUI
  application;
- one MCP server for the agent, configured as the bridge is;
- windows that the agent can screenshot and the person can see;
- no change to the daemon, and nothing new to link into it.

Non-goals:
- a general MCP proxy or aggregator for several applications;
- input tools for the viewer's own windows (an agent writes a window to look at, not to
  drive);
- live bindings: values arrive by polling, at the rate a window asks for, not on every
  change;
- a dashboard that outlives the agent's session (the person can keep a window open, but
  saving layouts is template work, 0023).

## Design

### `sonde view`: a bridge that can draw

```json
{ "mcpServers": { "orders": { "command": "build/sonde", "args": ["view"] } } }
```

- **A program of its own, `sonde-viewer`,** a Qt Quick application with Sonde::Quick
  inside, run by `sonde view` as `sonde bridge` runs `sonde-bridge`. The `sonde` command
  itself stays a `QCoreApplication`, as it must in CI and containers.
- **It relays what the bridge relays,** with the same options and behaviour: the project's
  socket or URL, `--docker`, `--reconnect` (the default here, as for `sonde bridge`), held
  requests while the application is away, and answering `initialize` itself before the
  application is there (0038). It reuses the bridge's code, which becomes a library both
  programs link.
- **It doesn't launch the application.** `sonde start` does that today, for the agent and
  for the person; the viewer reaches whatever listens there, as the bridge does.

### The tools it adds

To the daemon's tool list, the viewer adds the window tools a GUI application has and a
daemon doesn't:

| Tool | In the viewer |
|------|---------------|
| `ui_open`, `ui_close` | Open and close a window in the viewer, its objects named by specs in the daemon |
| `ui_template_list`, `ui_template_save`, `ui_template_delete` | The project's templates and the instruments, as in a GUI application |
| `window_list`, `window_screenshot` | The viewer's windows, so the agent sees what it opened |

- **Only the tools the application lacks.** If the application already lists `ui_open`
  (it is a GUI application), the viewer adds nothing and is a plain bridge; a project can
  then use `sonde view` everywhere. Names are never shadowed.
- **Added after the application's,** and announced with `tools/list_changed` when the
  application comes and goes, as the bridge does. Their descriptions are Sonde::Quick's, so
  the tool list grows by what a GUI application's does: no new budget (0027).
- **No input tools** for the viewer's windows (see the non-goals), and none of the viewer's
  own introspection tools: `object_tree` and the rest are the daemon's.

### The `sonde` object, backed by the daemon

A window in the viewer gets the `sonde` object every `ui_open` window has. Its objects
are the daemon's, read over MCP:

- **`ui_open`'s `objects`** are specs, resolved in the daemon when the window opens (one
  `object_inspect` each). Each becomes a *mirror* in the viewer: a `QQmlPropertyMap` with the
  object's properties, so QML reads `target.count` or `target.geometry.width` as it would on
  a live object. A spec that matches nothing fails the call, as in a GUI application.
- **Values are polled,** not pushed. The viewer reads a mirror's properties at the rate its
  windows ask for: the instruments' `intervalMs` (100 ms by default), and for a window of
  the agent's own, the `intervalMs` of `ui_open` (new, 250 ms by default). Reads of one
  mirror coalesce; a mirror no window shows any more is dropped. `sonde.read()` answers from
  the last values at once, so a window never waits on the daemon.
- **Writes go to the daemon:** assigning a mirror's property calls `object_set`. A write
  that fails is logged in the window, and the mirror keeps the daemon's value.
- **`sonde.describe()`** answers from the mirror's class, name, and its properties with
  their types and declaring classes. `describeValue()` and `visualiser()` work in the
  viewer as they are, on the mirrored values.
- **Events:** the viewer subscribes to the daemon's `events://` resources while a window
  wants them, and gives them to `sonde.event` and `sonde.recentEvents()`, so `timeline` shows
  the daemon's log, signals, stalls and handovers.
- **Models wait for phase 2:** `sonde.model()` returns null in the viewer, with a message
  in the window's log, so `model-table` says there is no model.

### A structured `object_inspect`

Mirrors need the daemon's values as data, and every tool answers with text today. A caller
that puts `"sonde/structured": true` in the request's `_meta` (MCP's place for such
extensions) gets `object_inspect`'s answer as `structuredContent`: the object's spec, class,
name, and its properties as `{name, type, class, value, dynamic}` (`class`: the class that
declares it), the values as JSON (numbers, strings, booleans; points, sizes and rects as
objects; other types as their text). Without the flag nothing changes: agents read the same
text, and the tool list costs nothing more. The structure is documented in tools.md and
covered by the stability promise from then on. The Graphics View follow-up (2026-12-07) asked
for the same thing, for agents and scripts; this is the first half of that request.

### Where the windows appear

- **On the viewer's screen.** For a daemon on this machine, that is the person's desktop.
  For a daemon in a container, the viewer runs on the host and reaches it through
  `--docker`, as `sonde` does, so the windows appear on the host.
- **Offscreen, for an agent alone:** `QT_QPA_PLATFORM=offscreen` as for any Qt program;
  `window_screenshot` still works. CI runs it that way.

### Building it

`SONDE_BUILD_VIEWER` (ON), built where Sonde::Quick is. Installed beside `sonde-bridge`, with
a man page and completions, as the other programs.

### The example, tests and guides

- **plain-server** (0068) is the daemon: the smoke test runs `sonde view` against it,
  opens a `strip-chart` of `stats.applied` and an `inspector` of `settings`, writes a setting
  through the inspector's mirror, and checks the values in the windows and a screenshot.
  On Linux, macOS and Windows.
- **Unit tests:** the tool list merged and announced as the daemon comes and goes; a GUI
  application gets nothing added; mirrors polled at the asked rate and dropped when unused;
  a failed write; events relayed in order; `object_inspect`'s structured content for each
  value type.
- **Guides:** a section in without-qt.md ("Watching a daemon"), `sonde view` in
  agent-loop.md and the command reference, `object_inspect`'s structure in tools.md,
  features.md, the changelog, architecture.md's map.

### Compatibility (1.x)

Additions only: a command, a program, a CMake option, `structuredContent` on one tool when
`_meta` asks for it, and `intervalMs` on `ui_open`. A client that doesn't ask sees no change.

### Phases

1. **The viewer:** relaying, the added tools, mirrors, events, and the structured
   `object_inspect`. `strip-chart`, `timeline` and `inspector` work; so do the agent's own
   windows over the objects it names.
2. **Models:** `sonde.model()` through `model_read`, so `model-table` works.

## Alternatives considered

- **Two MCP servers:** the daemon as now, and the viewer as a Sonde-enabled GUI application
  of its own, with a tool to name the daemon to watch. No relaying, but every agent set-up
  and every guide doubles, and the agent must learn which server a spec belongs to.
- **Images, not windows:** a `sonde plot` command that draws `state_record`'s samples into a
  PNG. The agent would see a chart, but nothing live, and the person nothing at all; and it
  would be a second charting stack beside the instruments.
- **A GUI inside the daemon:** make the daemon a `QGuiApplication` when inspected
  (offscreen). It changes the program under test, needs Qt GUI in a server's image, and
  can't apply to Sonde::Embedded, whose application isn't Qt.
- **The viewer launches the daemon:** one command less, but a second launcher beside
  `sonde start`, with its own copy of the configuration and restart rules.
- **Push instead of polling:** `signal_watch` on each property's notify signal. Properties
  without one (most of a port's, 0062) would show nothing, and a value that changes a
  thousand times a second would cost a thousand events; the instruments already poll for
  the same reasons (0034).
- **Parse `object_inspect`'s text:** no change to any tool, but the viewer would depend on a
  format written for reading, and every change to it would break the viewer.

## Decisions as proposed

1. **A GUI program between the agent and the daemon,** relaying the daemon's tools and
   adding the window tools. *Alternatives:* two MCP servers; images from the command line; a
   GUI inside the daemon.
2. **Names:** the command `sonde view`, the program `sonde-viewer`, the option
   `SONDE_BUILD_VIEWER`. *Alternatives:* `sonde scope` / `sonde-scope`; `sonde watch`.
3. **It doesn't launch the application;** `sonde start` stays the one launcher.
   *Alternative:* the viewer launches it.
4. **It adds only tools the application lacks,** from a fixed set (`ui_*`, `window_list`,
   `window_screenshot`), and is a plain bridge for a GUI application. *Alternative:* add them
   always, renamed (`viewer_ui_open`), at a cost in the tool list.
5. **The same `sonde` object, backed by mirrors** (`QQmlPropertyMap`), so instruments and
   the agent's windows run unchanged. *Alternative:* instruments of their own for remote
   data.
6. **Values by polling,** at the windows' rate, coalesced per object; `ui_open` gains
   `intervalMs` (250 ms by default). *Alternative:* push through `signal_watch`.
7. **`object_inspect` gains `structuredContent`,** without an `outputSchema`.
   *Alternatives:* parse its text; a tool of the viewer's own (it would show in every
   application's tool list). (Changed after acceptance: see Decisions.)
8. **Events through the `events://` resources,** subscribed while a window wants them.
   *Alternative:* `event_wait` in a loop.
9. **Phase 1:** relaying, the tools, mirrors, events, structured `object_inspect`;
   `strip-chart`, `timeline`, `inspector`. **Phase 2:** models, for `model-table`.
   *Alternative:* one phase.
10. **The release:** 1.13.0 is the gRPC adapter (0068 phase 2) alone, released when it is
    merged; this document's first phase is 1.14.0. *Alternative:* hold 1.13.0 for both.

## Decisions

All ten settled as recommended (2026-12-07).

1. **A GUI program between the agent and the daemon,** relaying the daemon's tools and
   adding the window tools.
2. **Names:** the command `sonde view`, the program `sonde-viewer`, the option
   `SONDE_BUILD_VIEWER`.
3. **It doesn't launch the application;** `sonde start` stays the one launcher.
4. **It adds only tools the application lacks,** from a fixed set, and is a plain bridge
   for a GUI application.
5. **The same `sonde` object, backed by mirrors** (`QQmlPropertyMap`).
6. **Values by polling,** at the windows' rate, coalesced per object; `ui_open` gains
   `intervalMs` (250 ms by default).
7. **`object_inspect` answers with `structuredContent` when the request's `_meta` asks**
   (`"sonde/structured": true`). As first proposed, it would always have had structured
   content, without an `outputSchema`. But Sonde puts a structured result's JSON in its
   text block, as MCP advises, so every agent's text would have become JSON. And the tool
   list was 6 bytes under its budget, too little for an argument. An `object://` resource
   template was the other way considered; resource reads are synchronous, and objects on
   thread ports need async reads. Settled 2026-12-07.
8. **Events through the `events://` resources,** subscribed while a window wants them.
9. **Phase 1:** relaying, the tools, mirrors, events, structured `object_inspect`;
   `strip-chart`, `timeline`, `inspector`. **Phase 2:** models, for `model-table`.
10. **The release:** 1.13.0 is the gRPC adapter alone; phase 1 is 1.14.0.

## Open questions

1. **What polling costs a daemon.** A mirror read is an `object_inspect`; for an object on a
   thread port (0062) every read wakes the port's thread. Ten reads a second is little for
   a server, but it is the observer's effect, and the guide should say what it is. Phase 1
   measures it on plain-server with `sonde marks` and states it.
2. **Marks in the viewer.** The work use-case times round trips with marks; a `marks`
   instrument (legs as bars, live) would show them to the person as `sonde marks` shows them
   to the agent. Left for after phase 1, as an instrument of its own.
3. **A person without an agent.** `sonde view --open strip-chart '{"series": ...}'` could
   open an instrument from the shell, with no agent connected. Cheap once phase 1 exists;
   not needed for it.

## Implementation notes

### The structured `object_inspect`, 2026-12-07

- The request's `_meta` is kept with the call (`ToolCallPrivate::meta`), and
  `ServerPrivate::state()` gives Core's tools the call's private side, so no public API
  was added to `ToolCall`.
- Each property also says whether it is `writable`: a mirror needs to know which of its
  values it may write back.
- Values are `variantToJson()`'s, the form `object_set` takes back, rather than "other types
  as their text": enums by name, objects by id, gadgets and lists as JSON. A mirror writes
  what it read.
- The three ways `object_inspect` reaches an object all answer this way: on the server's
  thread, on the object's own thread (0059), and through a thread's port (0062). The tests
  cover each; the port test fails if the port isn't read first.

### Phase 1: `sonde view`, 2026-12-07

- **The bridge's `Extension`** (`tools/bridge/bridge.h`): the tools it adds go after the
  application's in the answer to the client's `tools/list`, and the client's `tools/call`
  of one of them goes to it, not to the application. `sonde bridge`'s command code takes an
  extension, so `sonde-viewer` has `--docker`, `--hold`, `--answer-after` and the project's
  socket as `sonde bridge` has them; it links the `sonde` command's library to get them.
  `sonde view` becomes `sonde-viewer` (beside `sonde`, else on `PATH`), with the same
  arguments.
- **The tools are a Sonde server's.** The viewer runs a `Server` of its own, with
  `installQmlWindowTools()` and `installWindowTools()`, and calls it through a session of
  its own on a local socket. So `ui_open` there is Sonde::Quick's, unchanged, with no new
  public API. The socket's file is removed once that session has connected: nothing else
  can connect, and none is left when the relay ends the process with `_Exit`.
- **A second session with the application.** Mirrors and events use a connection of the
  viewer's own (`DaemonClient`), opened each time the relay connects, rather than the
  agent's session: the viewer's reads and subscriptions never show in it, and the agent
  can't unsubscribe the viewer's resources.
- **Objects:** `ui_open`'s `objects`, and a template's own (from `ui_template_list`'s
  structured content), are found in the application with a structured `object_inspect`;
  the call reaches the viewer's server with the mirrors' ids in their place, and its reply
  is rewritten to name the application's objects. A mirror is a `QQmlPropertyMap` below
  `sondeMirrors`. A property whose name `QQmlPropertyMap` keeps for itself (`objectName`,
  its methods) isn't in the map; the mirror's own objectName is the object's.
- **`sonde.describe()`** asks an object for its own answer when it has an invokable
  `sondeDescribe()`; mirrors have one. That is the only change to Sonde::Quick in phase 1;
  phase 2 adds `sondeModel()` the same way.
- **Events** come through the `events://` resources as decided, but only as the signal to
  read: their text isn't events. Each update makes the viewer call `event_read` from the last
  sequence it copied, and the events are emitted again from sources of the same names on the
  viewer's server, where `sonde.event` and `recentEvents()` look. Subscribed while a window
  of `ui_open`'s is open. They carry the viewer's time, not the application's.
- **`intervalMs` is the viewer's own:** it is added to the `ui_open` the viewer lists, not
  to Sonde::Quick's, so the tool-list budget of a GUI application doesn't change.
- **Not done:** `sonde.model()` returns null without the message in the window's log;
  `sonde-viewer` has no man page of its own (`sonde view` is in `sonde`'s); and the
  smoke test doesn't run on Windows, where plain-server isn't built with static libraries.
  Phase 2 did the first two.
- **Tests:** `tests/gui/test_viewer.cpp` runs the extension against a `Server` in the same
  process: the tools added, none for an application with windows, values read as they
  change, a mirror dropped with its last window, a write, a refused write, `describe()`,
  a missing object, and events in order. Breaking the polling timer or the writes fails
  them. `tests/smoke/viewer.py` runs `sonde view` against plain-server with its client
  sending commands: the tools, a strip chart, an inspector, a window that follows the
  server's count and writes a setting, and a screenshot.


### The 1.14.0 review, 2026-12-08

The review before 1.14.0 found eight faults in phase 1, all fixed:

- **`sonde view --docker`** lost the container: `sonde-viewer` takes the options before the
  command, `--docker` and `--user` among them, and the bridge read them only after it. It now
  takes them from either place, and so does `sonde --docker C bridge`.
- **Mirrors are held** from the `object_inspect` that makes them until their window opens or
  fails: another `ui_open` finishing in between dropped them as unused, leaving a freed
  mirror in the first call. A window is found by the id in `ui_open`'s reply, not as the one
  that wasn't there before, which another call's window could also be.
- **A restart** of the application: each mirror keeps the spec that found it, and is found
  by it again when the session is ready again; event copying starts from the new process's
  first event, not after the old one's last. An object that can't be read, or isn't found
  again, is said once on the viewer's own event source `sonde-viewer`, and looked for by its
  first spec until it is back.
- **A refused session** (0033) fails what waits, with the application's reason, and says
  so on `sonde-viewer`.
- **The relay** waits for the extension's answers before it exits when stdin closes; a batch
  with a call the extension takes gets one array back, the extension's answers joined with
  the application's; `ui_open`'s reply rewrites only whole ids.

### Phase 2: models, 2026-12-10

- **`sonde.model()`** asks an object for a model of its own when it has an invokable
  `sondeModel(QStringList)`, as `describe()` asks for `sondeDescribe()`; a mirror has one.
  The argument is the window's `roles` parameter, the roles `model-table` shows: model_read
  reads named roles, and the copy can only offer QML the roles it read. One copy per set of
  roles, a child of the mirror, so it goes with it.
- **The copy** (`tools/viewer/remotemodel.cpp`, a `QAbstractTableModel`) is read with
  `model_read` on the mirror's timer, at the fastest rate of the windows that show it, and at
  once when a window asks for it. Rows or columns that come or go reset it; a changed cell
  or header is signalled as such, so a table doesn't rebuild on every read. It holds what
  one `model_read` gives: the first 500 rows and 50 columns, the top level only.
  `totalRows` says how many rows the application's model has.
- **An object without a model** leaves the copy empty, and `sonde-viewer`'s event source
  says why, once until it reads again. The design's message for a null `sonde.model()`
  wasn't needed: `sonde.model()` is never null for a mirror.
- **The man page:** `sonde __man sonde-viewer`, written at build time with the others from
  `sonde view`'s catalogue entry, and installed with `sonde-viewer`.
- **Tests:** `ViewerTest.ModelTableShowsTheApplicationsModelAsItChanges` (rows, headers, a
  named role, a row added, a cell changed) and `AnObjectWithoutAModelIsSaidSo`; both fail
  without `sondeModel()`. `Catalogue.TheViewersManPageHasViewsOptions`. The smoke test's
  daemon, plain-server, has no model, so phase 2 has no smoke check.
- **Tried on ticket-triage's `chores`**, a widgets application without Qt Quick, through
  `sonde view`: a window over `choreList` read its two chores, and the third once it was
  added. It also showed that the viewer's windows can't be listed or captured there,
  since `chores` has `window_list` and `window_screenshot` of its own: recorded in
  [rough edges](../rough-edges.md), for a design of its own.

## References

- The bridge: [tools/bridge/](../../tools/bridge/), [agent-loop.md](../guide/agent-loop.md#3-choose-how-the-agent-connects).
- `ui_open` and the `sonde` object: [qml-windows.md](../guide/qml-windows.md),
  [src/quick/instruments/](../../src/quick/instruments/).
- Daemons and ports: [without-qt.md](../guide/without-qt.md), [0062](0062-threads-without-an-event-loop.md).
