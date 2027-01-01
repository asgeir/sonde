# How Sonde works

This guide explains how the library is put together: which code lives where,
what happens to a request from the moment it arrives until it is answered, and
which rules the code relies on. Read it before changing the library, or when
reviewing a change. It assumes you have read the [key terms](using.md#key-terms)
in the user guide.

- [The layers](#the-layers)
- [Where things are](#where-things-are)
- [The life of a request](#the-life-of-a-request)
- [Transports](#transports)
- [Dispatch, sessions and tool calls](#dispatch-sessions-and-tool-calls)
- [Events](#events)
- [The object tree](#the-object-tree)
- [The GUI layer](#the-gui-layer)
- [Rules the code relies on](#rules-the-code-relies-on)
- [Why it is built this way](#why-it-is-built-this-way)
- [Where to put new code](#where-to-put-new-code)

## The layers

```
 your application
 ────────────────────────────────────────────────────────────────────────
  Sonde::Widgets             Sonde::Quick            (Qt Widgets / Qt Quick)
  WidgetsIntegration         QuickIntegration
          │                         │
          └────────── registered with ──────────┐
                                                ▼
  Sonde::Gui                                     (QtGui)
  GuiIntegration registry · window tools · input tools
          │ uses
          ▼
  Sonde::Core                                    (QtCore + QtNetwork only)
  Server ─ ServerPrivate: tools, resources, sessions, dispatch
     │         │
     │         ├── events: EventSource, LogEventSource, ring buffer
     │         └── ObjectTree + introspection tools
     ├── HttpTransport   (QTcpServer, Streamable HTTP + SSE)
     └── LocalTransport  (QLocalServer, one JSON message per line)
 ────────────────────────────────────────────────────────────────────────
  sonde-bridge: stdin/stdout ⇄ QLocalSocket   (separate executable)
```

Each library only depends on the ones below it. **Core must never depend on
QtGui**: the original requirement was a component that needs only
`QJsonDocument`, `QTcpServer`, `QLocalSocket` and the classes around them, so
that it can be dropped into any Qt application, including ones without a GUI.

## Where things are

Public headers are in `src/<library>/sonde/` and are included as
`<sonde/name.h>`. Everything else is internal.

| File | What it contains |
|------|------------------|
| `src/core/sonde/types.h`, `types.cpp` | Value types: `ToolDefinition`, `ToolResult`, `ToolCall`, `ResourceDefinition`, `ResourceTemplateDefinition`, `ResourceContents`, `Event`, `LogLevel` |
| `src/core/uritemplate.cpp`, `uritemplate_p.h` | `UriTemplate`: a resource template's `{name}` and `{+name}`, matched against a URI (design 0111) |
| `src/core/sonde/server.h` | The public `Server` class |
| `src/core/server_p.h` | Internal declarations shared by the core `.cpp` files: `ServerPrivate`, `Session`, `ToolCallPrivate`, `EventFilter`, `HttpTransport`, `LocalTransport`, `JsonRpc` helpers |
| `src/core/server.cpp` | `Server` methods, and `ServerPrivate`'s worker thread, sessions and notifications |
| `src/core/dispatch.cpp` | JSON-RPC dispatch (`ServerPrivate::handleMessage`), `initialize`, `tools/call` with argument validation, resources, Sonde's own methods (`addMethod()`, design 0035), the published catalog, and the `JsonRpc` helpers |
| `src/core/toolcall.cpp` | `ToolCall` and `ToolCallPrivate`: one call's result, progress and cancellation |
| `src/core/httpparser_p.h`, `httpparser.cpp` | `Sonde::Http`: the HTTP/1.1 request parser, chunked decoding and the constant-time token check. Pure functions with no sockets, so they can be unit-tested and fuzzed directly |
| `src/core/httptransport.cpp` | The Streamable HTTP rules: connections, sessions, SSE streams, connection limits and timeouts; 2026-07-28 requests without a session |
| `src/core/localtransport.cpp` | The local socket transport |
| `src/core/sonde/eventsource.h`, `eventsource.cpp`, `eventsource_p.h` | `EventSource`; its private part holds the schema of its events' `data`, which Sonde's own sources set (design 0075) |
| `src/core/eventsextension.cpp` | MCP's Events extension (design 0075): `events/list`, `events/poll`, `events/stream`, cursors, heartbeats, and the streams' catching up after back-pressure |
| `src/core/log.cpp`, `log_p.h`, `sonde/log.h` | `Sonde::log()`, with no Qt types: a bounded queue of lines, read into the log event source on its thread (design 0102) |
| `src/core/sonde/logeventsource.h`, `logeventsource.cpp` | `LogEventSource`, the Qt message handler, and the category filter behind `captureCategory()` |
| `src/core/events.cpp` | The event ring buffer, `event_read`, `event_wait`, `events://` resources, `Server::addEventSource` |
| `src/core/sonde/objecttree.h`, `objecttree.cpp`, `valuebudget_p.h` | Object tree providers, object specs, `describe()`, QVariant ⇄ JSON; the private `ValueBudget` the tools convert values within (design 0092) |
| `src/core/shownactions_p.h`, `shownactions.cpp` | Private: the actions a widget shows, said by the Widgets integration, so `action_list` and ids reach actions owned outside the tree (KDE's `KActionCollection`); and whether an action is on screen now, said by `Sonde::Gui`, for a spec that matches several |
| `src/core/sonde/schema.h` | `Sonde::Schema`: header-only helpers for building tool argument schemas (used by every built-in tool) |
| `src/core/sonde/introspectiontools.h`, `introspectiontools.cpp` | `object_tree`, `object_inspect`, `object_set`, `object_invoke` |
| `src/core/statetools.cpp` | `state_wait`, `state_snapshot`, `state_diff`, `app_info` (what needs only Qt Core, design 0156), `app_status`, `app_stall_arm`, `app_freeze` (`installStateTools()`) |
| `src/core/freeze.cpp`, `freeze_p.h` | The wait of `app_freeze`, and its mark on the main thread, which the stalls source and `app_status` read (design 0063) |
| `src/core/sonde/stalleventsource.h`, `stalleventsource.cpp`, `stalleventsource_p.h` | `StallEventSource`: a 100 ms timer that reports how late it fires, with stack samples of the stall; its private part is where the server starts and stops them |
| `src/core/objectnames_p.h`, `objectnames.cpp` | `ObjectNames`: copies of the names of other threads' objects, each read on its own thread and followed through `objectNameChanged`, and `nameOf()`, which the tree, specs and traces read names through (design 0119) |
| `src/core/maincalls_p.h` | `MainThreadCalls`: the calls whose handlers run on a server's thread, when each started and returned, for the `stalls` event's `insideCalls` (design 0116) |
| `src/core/latecalls_p.h` | `LateCallLog`: calls Sonde answered while the main thread was blocked that finished afterwards, for the `stalls` event that ends the block (design 0058) |
| `src/core/stacksampler_p.h`, `stacksampler.cpp` | `StackSampler`: a thread that watches the stall source's tick and samples the stalled thread's stack; arming (design 0016) |
| `src/core/ehframe_p.h` | Linux on x86_64 and arm64: unwinding a copy of a stack with `.eh_frame` tables, and by frame pointer through code without them (design 0093). Header-only and QtCore only, as the bridge uses it too |
| `src/core/ehunwind_p.h`, `ehunwind.cpp` | The same with the tables of the modules loaded in this process, for a stall's samples |
| `src/core/crashrecord_p.h`, `crashrecord.cpp` | The signal handler that writes a crash's record beside the socket, on Linux and macOS (designs 0139 and 0155): async-signal-safe calls only |
| `src/core/crashreport_p.h` | Reading that record, for `sonde` and the bridge: what became of the application, and why a call was cut off (design 0153). Header-only and QtCore only |
| `src/core/crashunwind_p.h` | The same with the tables read from the files that a crashed process had mapped, for a crash's record (design 0147). Header-only and QtCore only |
| `src/core/stackcapture_p.h`, `stackcapture.cpp` | Taking a sample per platform (a signal on Linux, whose handler copies the registers and stack, or calls `backtrace()` where it can't; suspending the thread on macOS and Windows), naming frames only when certain, build IDs, and the samples as text. Code that runs while the target is suspended, or in the signal handler, must not allocate, lock or be instrumented |
| `src/core/eventstack_p.h`, `eventstack.cpp` | The code behind an event (design 0150): takes the calling thread's stack for a focus change, a window's coming and going or a watched signal's emission, names it once for each place, finds the application's function in it, or Qt's that decided to, and keeps it beside the event for `event_read` |
| `src/core/visibility_p.h`, `visibility.cpp` | Between `signal_watch` and the `windows` source: the watches of what is shown, hidden and deleted below an object, and what both say of it (design 0151) |
| `src/core/elftable_p.h` | Linux: the functions that an ELF file's symbol tables name, its own or those it exports. Header-only and QtCore only, as `sonde` and the bridge name a crash's frames with it |
| `src/core/elfsymbols_p.h`, `elfsymbols.cpp` | The same for the modules loaded in this process, once a file's build ID is checked |
| `src/core/librarymodule_p.h`, `demangle_p.h` | Whether a module is Qt's or the system's, by its name and folder; and C++ names as in the source. Header-only and QtCore only |
| `src/core/sessions.cpp` | Letting clients in (design 0033): `initialize`, the application's approval, and ending sessions |
| `src/core/modern.cpp` | MCP 2026-07-28 (design 0073): telling the eras apart, `server/discover`, the fields of its results, approval per connection, `subscriptions/listen` |
| `src/core/peer_p.h`, `peer.cpp` | Which process is at the other end of a local socket, for each platform |
| `src/core/threadcheck_p.h`, `threadcheck.cpp` | The checks that a method is called on the thread that owns its object |
| `src/core/sonde/global.h`, `global.cpp` | `Sonde::version()`, the export macros, and what `Sonde::Expected` does when it is misused |
| `src/core/sonde/instance.h`, `instance.cpp`, `instance_p.h` | `instanceKey()`, three words from a hash of the executable's path, and the `{instance}` placeholder in `listenFromEnvironment()` (design 0018) |
| `src/core/wordlist/` | The BIP39 English word list for the key, with its MIT License. CMake embeds it as `sonde_wordlist_p.h`, for the library and the `sonde` command |
| `src/core/trust_p.h`, `trust.cpp` | `Sonde::Trust`: the configuration directory, where the project and user QML libraries are, and the trust store (design 0023). In Core, without QtQml, so that the `sonde` command shares them (design 0030) |
| `src/core/signaltools.cpp` | `signal_watch`, `signal_unwatch` and the `signals` event source (`installSignalTools()`, declared in `introspectiontools.h`); the argument capture they share with traces (`signalcapture_p.h`) |
| `src/core/signaltrace.cpp` | `signal_trace_start`, `signal_trace_stop`: handlers with a meta-object built at runtime (design 0021) |
| `src/core/eventfilters.cpp`, `eventfilters_p.h` | An object's event filters, read from QtCore's private extra data through a copied layout checked once at run time, and the registry of Sonde's own filters (design 0194) |
| `src/core/keptvalues.cpp`, `keptvalues_p.h` | `object_invoke`'s cut return values, the last 32, kept as objects of Sonde's own that `object_inspect` reads on (design 0195) |
| `src/core/signalspy.cpp`, `signalspy_p.h` | Qt's signal-spy callbacks, found at runtime, that put a trace's emissions in the order they began and nest what QML does for a signal inside it (designs 0086, 0095) |
| `src/core/trace.cpp`, `trace_p.h` | `SONDE_TRACE`: every request and reply, one JSON line each, with the images saved beside it (design 0056) |
| `src/gui/sonde/guiintegration.h`, `guiintegration.cpp`, `guiintegration_p.h` | `GuiIntegration` and the `Gui::` helpers (find a window, grab, hit-test, also into a window drawn inside an object, design 0065) |
| `src/gui/sonde/guitools.h`, `windowtools.cpp` | `app_info`'s GUI fields, `window_list`, `window_resize`, `window_screenshot`, `object_at`, `layout_explain`, `installStandardTools()` |
| `src/gui/overflowtools.cpp` | `layout_overflow`: the walk over the subtree, with `GuiIntegration::overflowFacts()` and `openPopups()` from the integrations (design 0017) |
| `src/gui/actiontools.cpp` | `action_list`. It walks the tree *and* plain QObject children, because Qt Quick's tree shows only visual children, while an `Action` inside an Item is a plain child. It recognizes widget classes by name (`inherits("QMenu")`), so the Gui library doesn't link Widgets |
| `src/gui/modeltools.cpp` | `model_read`, `model_locate`. Views are resolved to models, and cells to rectangles, through `GuiIntegration::model()` and `cellGeometry()` |
| `src/gui/itemviews.cpp`, `itemviews_p.h`, `sonde/itemviews.h` | Rows of a view without a model, for `model_read`: rows providers, and the view's `QAccessible` interface (design 0101) |
| `src/gui/inputtools_p.h` | `Sonde::Input`: what the mouse and keyboard tools share, including `DeliveryRecorder`, which reports where their events went |
| `src/gui/inputtools.cpp` | The mouse tools, the shared parts (targets, schemas, waiting for the application to settle), and `installInputTools()` |
| `src/gui/dragguard.cpp`, `dragguard_p.h` | `DragGuard`: on Windows, ends the wait for the real mouse that Qt begins a drag with (design 0146) |
| `src/gui/keyboardtools.cpp` | `input_keys` and `input_text` |
| `src/gui/shortcutmatch.cpp` | Which action a shortcut would trigger: Qt matches the keys, and an event filter takes the event that would have triggered it (design 0154) |
| `src/gui/bugrecorder.cpp`, `sonde/bugrecorder.h` | `BugRecorder`: a tester records a bug with the hand-over panel, saved with a screenshot of the end (design 0055) |
| `src/gui/focuseventsource.cpp`, `focuseventsource_p.h` | The `focus` event source: each change of where focus really is, with its reason (design 0053) |
| `src/gui/windoweventsource.cpp`, `windoweventsource_p.h` | The `windows` event source: each window shown, hidden or deleted, and `signal_watch`'s `visibility` for the widgets inside one (design 0151). An application event filter; Sonde::Widgets answers its questions about widgets |
| `src/widgets/widgetsintegration.cpp`, `src/quick/quickintegration.cpp` (and their public headers) | The Qt Widgets and Qt Quick integrations |
| `src/quick/sonde/qmltools.h`, `qmltools.cpp` | `qml_eval`, with the watchdog thread that interrupts runaway JavaScript |
| `src/quick/qmlbindingtools.cpp` | `qml_binding` (design 0022) |
| `src/quick/qmldebugclient_p.h`, `qmldebugclient.cpp` | `QmlDebug`: Sonde's own client of Qt's QML engine debug service, in the same process (design 0022) |
| `src/quick/sonde/qmlwindowtools.h`, `qmlwindowtools.cpp` | `ui_open` / `ui_close`: windows the client writes in QML, each with its own `sonde` object (`QmlWindowApi`: events, settings, objects, `describe`, `read`, value visualisers); `installQmlWindowTools()` and `addTemplateLibrary()` |
| `src/quick/qmltemplatetools.cpp` | `ui_template_list`, `ui_template_save`, `ui_template_delete` (design 0023) |
| `src/quick/qmltemplates_p.h`, `qmltemplates.cpp`, `sonde/qmltemplatetrust.h` | The template libraries (project, user, and the compiled-in ones) and their headers, settings included, on top of `Sonde::Trust`; `LibraryGuard` (the URL interceptor that checks every library file the engine loads), and `QmlTemplateTrust` / `TrustRequest` |
| `src/quick/instruments/` | Sonde's own template library, compiled in as resources under `:/sonde/instruments`: the four instruments, `components/` they share, and `components/values/`, the value visualisers (design 0034) |
| `tools/cli/commands.h`, `commands.cpp` | The command catalogue (design 0036): each command's forms, options, what completes its arguments, and the help's topics. `--help`, the parsing, the man pages and the completions all come from it |
| `tools/cli/manpage.h`, `manpage.cpp` | The man pages, in roff, written by the hidden `sonde __man` at build time |
| `tools/cli/script.h`, `script.cpp` | `sonde run` (design 0035): runs a JavaScript repro script in QuickJS. A prelude in JavaScript makes the globals over a few native functions; a Proxy on the global object's prototype turns any name with an underscore into a tool call; a failed check or start ends the script with an uncatchable error |
| `tools/cli/record.h`, `record.cpp` | `sonde record` (design 0035, phase 2): restarts the application, starts and stops the recording, and writes its steps as JavaScript |
| `src/gui/handover.cpp`, `handover_p.h` | `app_handover`, the `handover` event source, and the hand-over panel's state, which holds the tools that act while the user has control (design 0048) |
| `src/core/reproscript.cpp`, `sonde/reproscript.h` | The repro script writer, moved from `sonde record`, and `BugRecording`: saving a recorded bug with its context, in a folder or through a save handler (designs 0035, 0055) |
| `src/core/marks.cpp`, `marks_p.h`, `sonde/marks.h`, `marktools.cpp` | Timing marks: a ring per thread, written without waiting, read in order with what was lost; `mark_read`, listed at the process's first mark (design 0068) |
| `src/embedded/sonde/embedded.h`, `embedded.cpp` | Sonde::Embedded: Qt and a `Server` on a thread of their own, for a process with no Qt (design 0068) |
| `src/inject/inject.cpp` | libsonde-inject: Sonde in an application that doesn't embed it, started from Qt's startup function (design 0117) |
| `src/inject/injectwidgets.cpp`, `injectquick.cpp` | Its widgets and Qt Quick parts, loaded when the process has the toolkit |
| `tools/cli/marks.cpp` | `sonde marks`: marks of several applications matched by id, legs timed, clocks checked (design 0068) |
| `src/core/sonde/grpc.h` | `CompletionQueuePort`, header-only: a thread port that wakes a gRPC completion queue's loop with an alarm on the queue (design 0068) |
| `src/core/threadport.cpp`, `threadport_p.h`, `sonde/threadport.h` | Threads without an event loop: `ThreadPort`, whose requests run when the thread pumps, and `Snapshot`, which a thread publishes without waiting; their stand-ins (design 0062) |
| `src/core/screenshotregion_p.h` | `window_screenshot`'s region arguments, read alike by a Qt application's tool and a surface's (design 0182) |
| `src/core/pngwriter.cpp`, `pngwriter_p.h` | A PNG writer and box-filter scaler without Qt GUI, for a surface's `window_screenshot` (design 0158) |
| `src/core/surfacerecording.cpp`, `surfacerecording_p.h` | Recording what a surface's user does, as the surface's input tools' calls, for `sonde record` and "show me", and `app_handover` for an application that shows the turns in its own UI (design 0183) |
| `src/core/surfacetools.cpp`, `surfacetools_p.h` | The input tools and `window_list` for a `Surface`, a window an application draws without Qt GUI: each event delivered in its own pump of the surface's thread (design 0158) |
| `src/core/tablerows.cpp`, `tablerows_p.h` | `model_read`'s definition, rows that aren't an item model's (paging, `find`, columns, the result), and port objects' tables, read on their thread; `model_read` for an embedded server (design 0102) |
| `src/core/standin.cpp`, `standin_p.h`, `sonde/standin.h` | Stand-ins: QObjects Sonde keeps for things that aren't QObjects, with their class, properties, writes and place; and the application tick that says when what was learnt may be stale (design 0052) |
| `src/widgets/graphicsitems.cpp`, `graphicsitems_p.h` | Graphics View items under their view, as stand-ins for those that aren't QObjects: classes without RTTI, properties, geometry through the view, `object_at` (design 0052); the scene's focus item and the items that react to hover (design 0053) |
| `src/widgets/handoverpanel.cpp`, `src/quick/handoverpanel.cpp` | The hand-over panel, drawn as a widget over a Qt Widgets window and as a plain Qt Quick item in a Qt Quick window |
| `src/gui/recorder.cpp` | The recorder behind `sonde/recordStart` and `sonde/recordStop`: an application event filter that turns the person's input into steps, leaving out the input tools' own (`Input::Injecting`) |
| `src/core/objectspec_p.h` | `ObjectTree::uniqueSpecFor()`: the shortest spec that finds an object and no other, for the recorder |
| `tools/cli/types.h`, `types.cpp` | `sonde types`: TypeScript declarations of the tools (from their input schemas) and the helpers, for editors |
| `cmake/SondeQuickJS.cmake` | QuickJS (quickjs-ng) for `sonde run`: `find_package(qjs)` of the pinned minor version, or the pinned release fetched, built as a static library with its header as a system header |
| `tools/cli/completion.h`, `completion.cpp` | `sonde completion bash\|zsh`, and the hidden `sonde __complete`, which the scripts ask for tool, template and container names |
| `cmake/SondeShellFiles.cmake` | Runs `sonde` at build time to write a man page or a completion script into `build/share/` |
| `tools/cli/symbolize.h`, `symbolize.cpp` | `sonde symbolize`: names frames with `addr2line`, `llvm-symbolizer` or `atos`, after checking build IDs |
| `tools/cli/arguments.h`, `arguments.cpp` | Each command's options, read as argparse read them in the Python `sonde`: abbreviations, `-h`, `--`, and the same messages |
| `tools/cli/project.h`, `project.cpp`, `endpoints.h`, `endpoints.cpp` | A project's `.sonde/` files and configuration, and this checkout's endpoints with `{instance}` resolved (designs 0018, 0019, 0028) |
| `tools/cli/run.h`, `run.cpp`, `processes.h`, `processinfo.cpp`, `processstart.cpp`, `processstop.cpp`, `replaceprocess.h`, `replaceprocess.cpp` | `sonde start`, `restart`, `stop`, `status` and `log`, with the platform code that starts, recognises and stops the application, and hands the terminal to another program |
| `tools/cli/client.h`, `client.cpp`, `http.h`, `http.cpp`, `describe.h`, `describe.cpp` | Calling tools over HTTP (`sonde TOOL`, `tools`, `describe`, `session`), one request at a time |
| `tools/cli/resources.h`, `resources.cpp` | `sonde resources` and `sonde read`: listing and reading resources, binary contents saved as images are (design 0112) |
| `tools/cli/stream.h`, `stream.cpp` | The same over a local socket (`--local`) or a container's `sonde-bridge` (`--docker`), in a session of its own per command (design 0047) |
| `tools/cli/migrate.h`, `migrate.cpp`, `trustcommand.h`, `trustcommand.cpp`, `common.h`, `common.cpp` | `sonde migrate`, `sonde trust`, and what every command shares: stopping with an exit status, printing |
| `tools/bridge/` | The bridge between stdio and a local socket (`bridge.h`, `bridge.cpp`), what it talks to (`upstream.h`: a local socket, or a child process such as `docker exec`), and `sonde-bridge` (`main.cpp`), which runs it on its own: QtCore and QtNetwork only, for containers (designs 0010, 0030) |
| `tools/viewer/` | `sonde-viewer`, which `sonde view` runs (design 0071): `viewer.cpp` (the bridge's `Extension`: the window tools it adds, answered by a Sonde server of its own), `mirrors.cpp` (copies of the application's objects), `remotemodel.cpp` (copies of its models, for `sonde.model()`), `daemonclient.cpp` (its own MCP session with the application), `main.cpp` |
| `tools/cli/` | The `sonde` command (C++ with QtCore and QtNetwork, linking Sonde::Core for its private code; designs 0028, 0030), built at the top of the build directory as `sonde`. It builds, (re)starts and stops an application for an agent and waits until Sonde listens (`run.cpp`, with the platform code in `process*.cpp`); runs the bridge for this checkout, in its own process, or into a container (`bridgecommand.cpp`); calls tools and reads resources by hand (`client.cpp`, `stream.cpp`, `describe.cpp`, `resources.cpp`); trusts templates (`trustcommand.cpp`); and runs `migrate`. See [agent-loop.md](agent-loop.md) |
| `templates/` | Files for users to copy: `sonde-config.json` (for `.sonde/config.json`), VS Code tasks and launch configurations, CLion run configurations, agent instructions, and the `sonde` skill (`skills/sonde/`, design 0088), with its reference files in `references/`, written from the guides by `tools/skill_references.py` (design 0123) |
| `plugins/sonde/`, `.claude-plugin/marketplace.json` | The Claude Code plugin that holds the `sonde` skill, a copy of `templates/skills/` kept by `tests/check_skill.py --update`, and the marketplace that lists it |
| `examples/docker/Dockerfile` | Development image: Debian 13 (Qt 6.8), builds `sonde-bridge` and two demos (or all of Sonde, and tests it), runs `acme-orders` |
| `examples/` | Demo applications. `acme-orders` and `pump-monitor` (with its `hub.py`) contain deliberate bugs used by the walkthroughs ([invisible-overlay](../examples/invisible-overlay.md), [packet-lag](../examples/packet-lag.md)); don't "fix" them. `parts-bin` keeps its low-stock rule in the widgets on purpose, for [widgets-to-qml](../examples/widgets-to-qml.md), and its `.sonde/qml/` holds that walkthrough's finished QML port. `repro-scripts` is a repro script for acme-orders' bug, with a throwaway history (`history/*.patch`) to bisect ([commit-that-broke](../examples/commit-that-broke.md)). `tour` is an application with something for every tool, `TOUR.md` for an agent giving a user the tour, and `tour.js`, which the smoke test runs (design 0064); its bug is off until "Plant the bug" turns it on. |
| `tests/` | Unit tests and the end-to-end smoke test (see [developing.md](developing.md)) |
| `tests/changes/` | The whole-change test (design 0127): the runner, the image for a starting commit, the agent's `run` tool and the hook that keeps it in its copy |
| `tests/tour-run/` | The tour with an agent as the user: the container, the user agent, the runner and the report on a run (see [the field test](../field-tests/tour-runs.md)) |
| `tests/conformance/` | MCP's conformance suite: `fixture.cpp`, the server it tests, `run.py`, the pinned suite (`package.json`) and the expected failures (see [developing.md](developing.md#mcps-conformance-suite)) |
| `tests/fuzz/` | libFuzzer targets, their seed inputs, and `run.py`, which builds and runs them in a container (see [developing.md, "Fuzzing"](developing.md#fuzzing)) |
| `tests/qt-next/run.py` | Builds Qt's `dev` branch from source, then builds and tests Sonde against it; run weekly by `qt-next.yml` (see [developing.md, "Qt's next release, weekly"](developing.md#qts-next-release-weekly)) |
| `cmake/` | Coverage, clang-tidy and docs targets |
| `.clang-format` | The Qt project's clang-format settings |
| `mise.toml` | The development environment (pinned CMake, Ninja, Python for the tests, clang-format) and its tasks |
| `.githooks/`, `tools/check.py` | The pre-commit and pre-push hooks, and the checks they run |
| `tools/macos_status.py`, `tests/tools/test_macos_local.py` | The `macos-local` commit status that the pre-push hook posts on macOS, and its test (design 0157) |
| `tools/ci_changes.py` | CI's first job: what a change needs to run, and the test job's legs (designs 0097, 0157) |
| `tools/tidy_cache.py` | The cache in front of clang-tidy: skips a file whose last check was clean and whose preprocessed input is unchanged |
| `tests/check_links.py` | Checks the relative links in the Markdown documentation |
| `tests/check_coverage.py` | Checks that every public header, `sonde` command, environment variable and CMake option is in a user guide, and that new changelog entries link to one (design 0054) |
| `tests/check_worker_copies.py` | The ctest `Tests.WorkerCopies`: that each unit test's `.worker` copy has `SONDE_THREADED=1` and otherwise its plain copy's properties (design 0015) |
| `tests/check_site.py` | Lays the website out and checks its pages, redirects and `llms-full.txt`; with `--dist`, the built site (designs 0054, 0056) |
| `site/` | The website: Astro Starlight's configuration, the home page, the session player and its sessions (design 0056) |
| `tools/site.py` | Lays the guides out for the website, with `llms.txt`, `llms-full.txt` and the old addresses' redirects |
| `tools/skill_references.py` | Writes the `sonde` skill's reference files from sections of the guides, into both copies of the skill; with `--check`, fails when one is out of date (design 0123) |
| `tools/session.py` | Makes a session for the website's player from a `SONDE_TRACE` trace and its captions |

## The life of a request

Here is what happens when a client calls a tool over HTTP:

```
client                HttpTransport              ServerPrivate                 tool handler
  │ POST /mcp {tools/call}  │                          │                            │
  │────────────────────────▶│ parse HTTP, check Origin,│                            │
  │                         │ token, path, session id  │                            │
  │                         │ handleMessage(session,   │                            │
  │                         │   msg, replyFn)─────────▶│ find tool, validate args,  │
  │                         │                          │ create ToolCallPrivate ───▶│ handler(ToolCall)
  │                         │                          │                            │ ... maybe later ...
  │                         │                          │◀─── call.finish(result) ───│
  │                         │◀── replyFn(response) ────│                            │
  │◀── 200 application/json │                          │                            │
```

1. **The transport** turns bytes into JSON-RPC messages and finds the
   `Session` they belong to.
2. It calls `ServerPrivate::handleMessage(session, message, reply)`. `reply`
   is a function that sends the response back the way it came: as an HTTP
   response for HTTP, or as a line on the socket for the local transport.
3. **Dispatch** looks at `method`. Most methods answer at once. `tools/call`
   creates a `ToolCallPrivate`, wraps it in a `ToolCall` handle, and calls the
   tool's handler.
4. **The handler** answers through `ToolCall::finish()`, either during the call
   (synchronous tools) or later (asynchronous tools). `finish()` calls
   `reply`.
5. **The transport** writes the response.

Notifications (messages without an `id`) follow the same path but get no
reply. Server-to-client messages, such as log notifications and
`list_changed`, go through `Session::notify` instead (see below). A call's
progress goes through `ServerPrivate::notifyRequest()`: over HTTP in a
session, that is the answer to the call's own POST, from the session's
`requestStreams`, which turns into an event stream at the first progress
(design 0118); elsewhere it is `notify`.

## Transports

### HTTP (`httptransport.cpp`)

The MCP "Streamable HTTP" transport, on a hand-written HTTP/1.1 server
(QtHttpServer is not used, to keep Core's dependencies small).

- **Parsing.** Each connection has a `Connection` with a byte buffer.
  `onReadyRead` appends data and hands complete requests to `handleRequest`
  one at a time. The parsing itself is in `httpparser.cpp`:
  `Http::parseRequest` returns `Incomplete` (wait for more data), `Complete`
  (one request removed from the front of the buffer) or `Error` (with an HTTP
  status). `parseHead` handles the request line and headers up to
  `\r\n\r\n`. The body is read by `Content-Length` or, through
  `decodeChunked`, by `Transfer-Encoding: chunked`. Limits: 64 KiB of headers
  (431 if exceeded) and `ServerLimits::maxRequestBytes` of body (413). The
  buffer as a whole is capped too, so a client can't fill memory by sending a
  never-ending chunked body. Sizes from the client are compared without
  adding them to anything, so a huge value can't overflow the check.
- **Checks, in order:** Origin (only localhost pages, or no Origin header), then
  `OPTIONS` (the CORS preflight), then the path, then the bearer token. The
  token is compared with `Http::bearerTokenMatches`, which takes the same time
  however many characters match, so the token can't be guessed one character
  at a time by measuring response times.
- **POST** carries one JSON-RPC message or a batch (an array). An `initialize`
  creates a new session, whose id goes back in the `Mcp-Session-Id` header.
  Every other message must carry a known session id (400 without one, 404 if
  it's unknown). If the body contains only notifications or responses, the
  answer is `202 Accepted` with no body. Otherwise the connection is marked
  `busy` until every request in the body has been answered. That may take a
  while for asynchronous tools. The response is then written as one JSON
  object, or as an array for a batch. Requests that arrive on the same
  connection meanwhile wait in the buffer, and are processed afterwards in
  order.
- **A 2026-07-28 POST** (`handleModernPost()`; design 0073, phase 2) is told
  apart by its body or its `MCP-Protocol-Version` header, before any session
  lookup. Its headers are checked against the body (`headerMismatch()`), and
  its `_meta` by `ServerPrivate::modernMetaError()`, both answered with `400`.
  Then it gets a session of its own, `createSessionless()`, which lives as long
  as the request: `Connection::sessionless` holds its id. The session's
  `notify` turns the answer into an SSE stream at the first notification
  (`startModernStream()`, `Connection: close`); `finishModern()` writes the
  response, as the last event or as plain JSON (`404` for an unknown method),
  and ends the session. The connection closing ends the session first, which
  cancels the request. Above the write mark `notify` drops, and
  `onBytesWritten` resumes the session's event streams once the client has
  read enough.
- **GET** with `Accept: text/event-stream` turns the connection into a
  server-sent-events stream for that session. The session's `notify` function
  then writes `event: message` / `data: {json}` blocks to it. A new GET
  replaces the old stream. A `: ping` comment is sent every 15 seconds to keep
  proxies from closing it.
- **DELETE** ends the session.
- **Expiry.** Sessions that have no stream and no active calls, and have
  been idle for `ServerLimits::sessionIdleTimeout` (30 minutes by default),
  are ended. The check runs every quarter of that time, at most once a minute,
  and follows `setLimits()`; a timeout of 0 turns it off.
- **Input.** Requests on one connection are handled one at a time. While a
  connection is busy, Sonde doesn't read it, and Qt's read buffer (64 KiB) holds
  the client back. A chunked body is decoded as it arrives, through the
  connection's `Http::ParseState`, so each byte is read once. Input on a
  notification stream closes it.
- **Connection limits.** Every 250 ms, `expireConnections()` closes idle
  keep-alive connections, and answers `408` to connections that started a
  request but haven't finished it within `requestTimeout`. This stops a
  client from holding connections open by sending one byte at a time.
  A connection over `maxHttpConnections` gets a raw `503` written straight
  away. Its input is read and thrown away for a moment before the socket
  closes, because closing a socket with unread input sends a TCP reset, and
  the client would lose the 503.

### Local socket (`localtransport.cpp`)

One JSON-RPC message per line (the framing MCP uses for stdio), over a
`QLocalServer` restricted to the current user. **Each connection is one
session**, so no session ids are needed; closing the connection ends the
session. A connection over `maxSessions` gets one JSON-RPC error line and is
closed. A line longer than `maxRequestBytes` closes the connection. Arrays (batches, from older protocol versions) are answered with one
array line.

`listen()` first checks whether a live server is already answering on that
name and refuses if so. This check is necessary because `QLocalServer` with
socket options creates the socket elsewhere and renames it into place, which
would otherwise silently take over another process's socket. A leftover file
from a crashed process is removed. Once listening, it writes `NAME.sonde`
beside the socket, holding its process id, and removes it when it goes, so
`sonde` can tell Sonde's sockets from other programs' (design 0136,
`src/core/localname_p.h`).

### The bridge (`tools/bridge/main.cpp`)

A small separate program. A thread reads stdin line by line and posts each
line to the main thread, which writes it to the `QLocalSocket`. Lines from the
socket go to stdout. Diagnostics go to stderr, because stdout is reserved for
protocol messages. The bridge remembers the ids of the requests it forwards.
When stdin closes it still delivers everything it has read, waits for the
answers to those requests (at most 30 seconds), then exits. It also exits when
the server disconnects, unless it was started with `--reconnect`; then each
request still unanswered gets an error, and it exits with status 1:

- `Handshake` watches what the client sends and keeps what set the session
  up: `initialize`'s params, whether `notifications/initialized` was sent,
  the last `logging/setLevel` and the resource subscriptions.
- On disconnection, every forwarded request still unanswered gets a
  JSON-RPC error (code `-32000`). Lines from stdin are then held, each with
  a deadline (`--hold`, 15 s by default). A timer answers the expired ones
  with an error.
- On reconnection, the handshake is written first, with ids of the bridge's
  own (`"sonde-bridge:N"`). The answers to those ids are dropped instead of
  being copied to stdout. Then the held lines are written, and the client
  gets `tools/list_changed` and `resources/list_changed`. Sonde declares
  `listChanged` for both, so it is allowed to send those.
- Before the first connection, a bridge that waits starts a timer when the
  client's `initialize` arrives (`--answer-after`, 2 s). If it fires first,
  the bridge answers what it has been sent itself (design 0038): an
  `initialize` result with no tools and its own instructions, and empty
  lists. Anything else is held, as after a restart, for `--hold`, or until
  `--wait-timeout` gives up if `--hold` wasn't given (design 0121), and
  answered with "isn't running yet" when that runs out. The first connection is then handled as a
  reconnection: the handshake is replayed and the client gets
  `list_changed`. The answer to the replayed `initialize` is checked for the
  protocol version the bridge chose.
- Retrying after a disconnection ignores `--wait-timeout`: the bridge waits
  for as long as the client is connected.
- An `Extension` (`sonde view`'s, design 0071) adds tools: the bridge appends
  them to the application's answer to the client's `tools/list`, and passes it
  the client's `tools/call` of those tools instead of the application.
- A client of MCP 2026-07-28 (design 0073) has no handshake to replay. On
  each connection the bridge first sends a `server/discover` of its own and
  holds the client's lines until it is answered: an error means the
  application's Sonde is older, and the bridge answers the client's
  2026-07-28 requests itself with `-31003`. The bridge keeps the client's
  open `subscriptions/listen` requests, and on reconnection sends them again
  with the client's ids, drops their second acknowledgement, and sends each
  a `list_changed` tagged with its id. It drops a listen's completion
  result and `notifications/cancelled` from the application, which sends
  them only as it closes the connection: to the client, the listen goes on.
  Before the first connection it answers 2026-07-28 requests with `-31002`.
- It keeps the client's open `events/stream` requests too (design 0075),
  with the last cursor and heartbeat interval each carried. While the
  application is away it sends their heartbeats itself; on reconnection it
  sends each again with that cursor, and drops the new `active` unless it
  says `truncated`. It drops a stream's completion result and
  `notifications/cancelled` from the application as it does a listen's.

### The viewer (`tools/viewer/`)

`sonde-viewer` is the bridge with an `Extension`, in a `QGuiApplication`. It
runs a Sonde server of its own, with Sonde::Quick's window tools, on a local
socket whose file it removes once its own session has connected: nothing else
can connect to it. The tools it adds are that server's, called through that
session.

- **`ui_open`** first finds each object in the application, with
  `object_inspect` and `"sonde/structured": true` in the request's `_meta`
  (a template's own objects too, from `ui_template_list`). Each becomes a
  `Mirror`, a `QQmlPropertyMap` below the `sondeMirrors` object, and the call
  goes on to the viewer's server with the mirrors' ids in `objects`. The reply
  names the application's objects again.
- **`Mirrors`** reads each mirror with `object_inspect` on a timer, at the
  fastest `intervalMs` of the windows that show it, one read at a time, and
  drops it when the last of them closes. A window's assignment comes to
  `Mirror::updateValue()`, which calls `object_set`; if that fails, the mirror
  takes the old value back. `sonde.describe()` calls the mirror's
  `sondeDescribe()`, so it names the application's classes.
- **Events:** while a window is open, the viewer subscribes to the
  application's `events://` resources. Each update makes it call `event_read`
  from the last sequence it copied, and emit the events from event sources of
  the same names on its own server, where `sonde.event` and
  `sonde.recentEvents()` find them.
- **Its own session** (`DaemonClient`) is a second connection to the
  application, opened when the relay connects, so its reads and subscriptions
  never mix with the agent's session.

## Dispatch, sessions and tool calls

### `Session` (`server_p.h`)

One connected client: its id, transport, negotiated protocol version, client
info, log level, resource subscriptions, active tool calls, and, for a client of
MCP 2026-07-28, its open `subscriptions/listen` requests (`listens`), its open
`events/stream` requests (`streams`, each with its cursor and heartbeat timer) and
the requests waiting for approval (`waiting`). Its `profile` (design 0081) is
its listener's, or lower if the approval handler lowered it: `tools/list`
gives the list built for that profile, the instructions are that profile's, and
a call to a tool above it is refused with a tool error, in `dispatch.cpp`. A
`sessionless` session is a
2026-07-28 HTTP request's own: it is admitted at once, isn't counted against
`maxSessions` or shown in `sessions()` and the session signals, and its calls
and event streams count against one limit with every other such session's
(`requestsInFlight()`, `eventStreamsOpen()`), and so do its open
`subscriptions/listen` requests (`listensOpen()`), counted apart from the calls. And `notify`, the
function that sends server-to-client messages, which says whether it wrote the
message or dropped it above the write mark (design 0074). `notify` is empty when there is
nowhere to send them, for example an HTTP session with no open GET stream; such
messages are dropped. Sessions are held in `ServerPrivate::sessions` as
`std::shared_ptr` and referred to by `std::weak_ptr` from tool calls, so a call
that outlives its session can detect that.

### `handleMessage` (`dispatch.cpp`)

The first question is `JsonRpc::expectsResponse`, the same test the
transports use to decide whether to pass a reply function at all. Messages
that don't expect a response are either notifications (no `id`), which go to
`handleNotification` (`notifications/initialized`, `notifications/cancelled`),
or responses, which are ignored. A message with an `id` and a `result` is a
response even if it also has a `method`. Classifying it as a request here
once made the server call an empty reply function; the fuzzer found it. `tools/call` goes to `handleToolsCall`, because it can
answer later. Every other request goes to `handleRequest`, which looks the method
up in a table (`initialize`, `ping`, `tools/list`, `resources/*`, `logging/setLevel`)
and answers `-32601 Method not found` for anything else. To add a method, add
an entry to that table. Rules:

- A message that expects a response (`JsonRpc::expectsResponse`: it has an
  `id` and is not itself a response) **always** gets exactly one response,
  including invalid ones.
- Responses from the client (to requests the server never sends) are ignored.
- Requests before `initialize` are allowed. The server is deliberately
  lenient.
- A request of MCP 2026-07-28 (`isModernRequest()`: `server/discover`, or a
  `_meta` with a protocol version) goes to `handleModernRequest()` in
  `modern.cpp` before the admission check. It checks the `_meta`, answers
  `server/discover`, and asks for approval per connection, queueing the
  requests in `Session::waiting` meanwhile. Its reply function is a
  `ModernReply`, which adds the fields every 2026-07-28 result has and maps
  the error codes; then `route()` dispatches it as any other request.
- `createSession` returns null when `maxSessions` sessions exist, and
  `handleToolsCall` answers with a tool error when the session already has
  `maxConcurrentToolCalls` calls and resource reads in progress
  (`Session::otherRequestsInFlight` counts the reads and Sonde's own methods).
- A cancelled call still reaches its transport, as an empty response: the local
  socket sends nothing, a batch leaves it out, and an HTTP POST holding only it
  is answered with `JsonRpc::Cancelled` (design 0074).
- Each connection is held back above `maxPendingWriteBytes` unread
  (`aboveWriteMark()`), and goes on from `bytesWritten` once half has drained. The transports turn a null
  session into a 503 or a JSON-RPC error.
- `ServerPrivate::get(server)` gives tests and fuzzers the private object, so
  they can drive `handleMessage` without a socket. Application code must not
  use it.

### Tools

`ServerPrivate::tools` maps names to a definition and an `AsyncToolHandler`.
Synchronous tools added with `addTool` are wrapped into asynchronous ones that
call `finish()` straight away, so dispatch only knows one kind.

Before a handler runs, `validateArguments()` refuses arguments the schema's
`properties` doesn't list (unless `additionalProperties` is `true` or a schema,
or there is no `properties` at all), then checks the `required` list and each
property's `type` and `enum`. A failure becomes a tool error
result rather than a JSON-RPC error. Recent MCP versions recommend this,
because the model sees tool errors and can correct its call. Unknown tools and
non-object `arguments` are JSON-RPC errors (`-32602`).

Adding or removing a tool calls `scheduleListChanged()`. A zero-interval timer
collapses a burst of changes, such as `installStandardTools()` registering 16
tools, into one `notifications/tools/list_changed`.

### `ToolCall` and `ToolCallPrivate`

A `ToolCall` is a copyable handle holding a `std::shared_ptr<ToolCallPrivate>`.
The private object holds the request id, the `reply` function, a weak pointer
to the session, a `QPointer` to the server, the cancel callbacks, and the
`context` QObject. Lifetime rules:

- The **session** only holds a `std::weak_ptr` to each call, so the call is
  alive exactly as long as some handler keeps a `ToolCall`.
- If the last handle goes away without `finish()`, the destructor answers
  with an error ("did not produce a result"). This prevents hung clients.
  Once the application has left its main event loop (`aboutToQuit`), the
  answer says instead that the application quit before the call finished,
  not as an error: the call itself may have quit it, with Ctrl+Q or a Quit
  button.
- `finish()` sends the response (unless cancelled), removes the call from the
  session, and `deleteLater()`s the `context` object. Anything parented to it
  or connected through it (timers, connections) goes away too.
- **Cancellation** comes from `notifications/cancelled` or from the session
  ending (disconnect, DELETE, `close()`). `cancel()` runs the `onCancelled`
  callbacks and finishes the call *without* sending a response, as the MCP
  specification asks.
- **Threads.** A handler may finish the call, report progress or add cancel
  callbacks from any thread.
  - `finished`, `cancelled`, `reply`, `context` and the callbacks are guarded
    by `ToolCallPrivate::mutex`. The two flags are atomics, written under it.
  - The reply, the progress notification and removing the call from the
    session always run on the server's thread, through `HomeLink::run()`.
    That's immediate when already there, which keeps the single-thread
    behaviour and order exactly as before; otherwise the work is posted.
  - `HomeLink` exists so a post never reaches a `Server` being destroyed on
    another thread. `~Server` clears it, under its mutex, before tearing
    anything down.
  - It also takes a small process-wide "hand-over" mutex around each post,
    and again before the posted function runs. Qt's own event-queue locking
    is invisible to ThreadSanitizer unless Qt was built with it, so without
    this, TSan reports every hand-over as a race.
- **Starting a call** has two halves, the first step toward the
  [threaded transport](../design/0015-threaded-transport.md):
  - `handleToolsCall()` checks the tool and its arguments against the
    *catalog*, and creates the call.
  - `startToolCall()` runs on the server's thread. It looks the handler up
    in the registry (the tool may have been removed meanwhile), creates
    `context`, and skips calls cancelled before they started.

### The worker thread (WorkerThread mode)

`ServerPrivate::ensureIoThread()` starts it on the first `listen*()` call
when the mode asks for it. It creates `ioContext`, a QObject moved to the
worker, and points `ioLink` at it. Until then, and always in ServerThread
mode, `ioLink` is the same link as `homeLink`, so every "run on the
sessions' thread" runs inline, and the code paths are the same in both
modes.

- **The transports** are created, used and destroyed on the worker. The
  `Server` functions that touch them (`listenHttp()`, `close()`,
  `httpUrl()`, ...) use `runOnIo()`.
- **Notifications** from the server's thread go through `ioLink`:
  `sendLogMessage()` (every event), `notifyResourceUpdated()`, and the
  `list_changed` coalescing.
- **A tool call** is checked and answered on the worker, but started on the
  server's thread. `ToolCallPrivate::link` is `ioLink` and `guiLink` is
  `homeLink`. `resources/read` takes the same path.
- **`sessionStarted` and `sessionEnded`** are emitted through `homeLink`, so
  they always arrive on the server's thread.
- **The heartbeat:** a `QTimer` on the server's thread stores the time in
  `lastGuiTickMs` (an atomic) every `kHeartbeatMs` (100 ms).
  `guiUnresponsiveMs()` is how far it is behind, so the worker can tell that
  the server's thread is blocked without waiting for it.
- **The start timeout:** `handleToolsCall()` records `postedAtMs`, posts
  `startToolCall()` through `homeLink`, then `armStartTimeout()` starts a
  timer on the worker. When it fires after `guiResponseTimeout`,
  `ToolCallPrivate::expire()` answers with an error, but only if the call
  hasn't started: it checks `started` and sets `finished` under the call's
  mutex, so the call either runs or expires, never both. `resources/read`
  does the same with an atomic state (waiting, started, timed out).
- **A call that blocks the main thread** (design 0058):
  `scheduleBlockedCheck()` runs `answerBlockedCalls()` on the worker every
  200 ms. Once `guiUnresponsiveMs()` reaches `blockedCallTimeout`, it
  answers each started, unfinished call with
  `ToolCallPrivate::answerEarly()`, which sends the answer and runs the cancel
  handlers but keeps the call's context, since its handler may still run. A
  later `finish()` goes to a `Detail::LateCallLog` instead of the client,
  and the `StallEventSource` empties that log into the event that ends the
  block. A started read in `readsInFlight` moves from "started" to
  "answered early" in its atomic state, so exactly one of the reader and the
  worker answers.
- **Thread-safe tools:** `addThreadSafeTool()` (internal) registers a tool
  whose handler runs on the sessions' thread, directly from dispatch. It must
  only read thread-safe state: `app_status` (the heartbeat, the waiting
  calls, the last stalls, and the stall in progress from the samplers'
  registry, `ServerPrivate::stackSamplers()`), `app_stall_arm` (the same
  registry) and `event_read` and `event_wait` (the event buffer). `addThreadSafeResource()` does the same for `events://`.
- **`~Server`:**
  1. `close()` on the worker, which cancels the sessions' calls and posts
     their cancel callbacks;
  2. stop the worker;
  3. `sendPostedEvents(this)`, so those callbacks run;
  4. clear the links.
- **A server the application owns** (a child of the `QCoreApplication`) is
  destroyed after the application stops delivering events, on every thread, so
  step 1 would wait for a job the worker never gets. A server with a worker
  therefore registers a post routine (`qAddPostRoutine`), which runs at the
  start of `~QCoreApplication`, while events still flow: it closes each such
  server of its thread and stops its worker. `~Server` then has no worker to
  wait for.

### The catalog

`Catalog` is an immutable snapshot of what dispatch needs from the
registries: the server info, the instructions, the pre-built `tools/list`
and `resources/list` entries, and each tool's definition for argument
checks.
- `publishCatalog()` builds a new one after every change: `addTool()`,
  `removeTool()`, `addResource()`, `removeResource()`, `setServerInfo()`,
  `setInstructions()` and `appendInstructions()`. It swaps it in under
  `catalogMutex`.
- Dispatch only reads `currentCatalog()`, so it never needs the registries'
  thread.
- Any new code that changes a registry must call `publishCatalog()`, or
  clients won't see the change.

## Events

```
EventSource::emitEvent()          (any thread)
        │ signal eventOccurred, emitted and received on that thread (DirectConnection)
        ▼
EventBuffer::record()             under its mutex: assigns a sequence number, appends to
        │                         the ring buffer, takes the event_wait waiters that match
        │ posts one flush (queued, never inline) to the sessions' thread
        ▼
ServerPrivate::flushEvents()      on the sessions' thread
        ├── sendLogMessage()      notifications/message to sessions whose level allows it
        ├── deliverEventStreams() each events/stream, from the buffer after its cursor
        ├── waiters               answers the matched event_wait calls
        └── dirtyEventResources   notifications/resources/updated, at most every 250 ms
```

- **`EventBuffer`** is thread-safe, and shared (`std::shared_ptr`) with
  the sources' connections, so an emission on another thread never touches a
  half-destroyed server. `record()` may run deep inside arbitrary code (the
  message handler, a transport), so under its mutex it only does
  bookkeeping, and it never logs there. A thread-local flag drops an event
  emitted from inside `record()` itself, which would otherwise deadlock.
  Everything that touches sessions is pending work for the flush.
- So events from other threads reach the buffer **while the server's thread
  is blocked**. In WorkerThread mode `event_read`, `event_wait` and the
  `events://` resources are thread-safe tools and resources
  (`addThreadSafeTool()`, `addThreadSafeResource()`), so an agent can read
  and wait for them during the block. In ServerThread mode they are still
  buffered at once, and answered when the thread is back.
- **Waiters:** whoever removes a waiter from the buffer answers it: a
  matching event, the timeout or a cancel. `queryOrWait()` checks the buffer
  and registers the waiter in one step, so no event is missed in between.

- The **buffer** is a `std::deque<Event>`, capped at `eventCapacity` (5000 by
  default). Sequence numbers keep increasing even when old events are dropped,
  so clients can say "everything after #N" with `sinceSequence`.
- **`event_read`** returns the newest matches, or, with `sinceSequence`, the
  oldest matches after that number, so a client can page forward.
- **`event_wait`** answers at once if a match is already in the buffer after
  `sinceSequence`. Otherwise it registers a `Waiter` and a timeout timer
  parented to the call's `context()`. `sinceSequence` defaults to "now".
- The tool **descriptions list the source names**, so `registerEventTools()`
  re-registers both tools whenever a source is added or destroyed.

### `LogEventSource`

Qt allows exactly one message handler per process, so this is a process-wide
singleton. Its state lives in `state()` in `logeventsource.cpp`.

- `messageHandler` builds an `Event`. On the source's thread it **queues**
  it with `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`. From any
  other thread it emits `eventOccurred` there, under its mutex (which keeps
  the source alive), so the message reaches the buffer while the source's
  thread is blocked. Either way it never calls into the server beyond
  `EventBuffer::record()`, which only does bookkeeping. The handler can run
  from anywhere, including inside the transports while they write to a
  socket, and calling back into the server from there could recurse or
  deadlock.
- A thread-local `inHandler()` flag stops recursion if something logs while
  an event is being built.
- The previous handler is called afterwards, so console output keeps
  working, and it is reinstalled when the source is destroyed.
- A second instance is inactive (`isActive()` is false) and does nothing.
- **Categories for Sonde only** (`captureCategory()`): a category filter
  (`QLoggingCategory::installFilter()`) asks the previous filter first,
  records whether the application's rules enabled each level of a captured
  category, then turns the levels Sonde wants on, but only while a source is
  active. The handler doesn't pass a captured category's message on at a
  level the application's rules left off. Qt has no call to re-run the
  filters, but installing a filter applies it to every category, so
  `applyCaptureFilter()` installs ours again (and puts back a filter that
  was installed after it). Flags the filter reads are atomics: it can run
  while this thread holds the handler's mutex.

### Signal watches (`signaltools.cpp`)

`signal_watch` connects to a signal of any QObject without knowing its type
at compile time. This is the technique `QSignalSpy` uses (QtTest can't be a
dependency of Core). `SignalWatcher` is a QObject subclass *without*
`Q_OBJECT`. It connects the signal, with `QMetaObject::connect()`, to the
first method index after `QObject`'s own, and handles calls to that index in
its `qt_metacall()` override, where `argv[1..n]` point at the signal's
arguments. The connection is direct, so the arguments are converted to JSON
(`variantToJson`) while they are still valid.

- One watch id can hold several watchers, one per overload, when `signal` is
  a name rather than a signature. By name, moc's *clones* are skipped
  (`QMetaMethod::Cloned`). For a signal with a default argument, like
  `clicked(bool checked = false)`, moc adds `clicked()`, which is emitted
  together with it, so watching both would report every click twice.
- Watchers are children of the `signals` `EventSource`, which the server
  owns. The registry (`Watches`) is shared by the two tools'
  lambdas. The `destroyed` handler holds a `weak_ptr` to it, so a watch ends
  cleanly with its object, and no handler touches a deleted registry.
- Only objects in the server's thread are accepted. A worker thread can still
  emit such an object's signal (Qt allows that), and the direct connection
  then calls the watcher on the worker. So `record()` only copies the
  arguments into QVariants there. QObject arguments are held as
  `QPointer`s, because the object may be gone by the time it is described.
  The conversion and the event are posted to the watcher's thread
  (`emitRecorded()`).
- A `thread_local` flag stops recursion if someone watches a signal that the
  event machinery itself emits.
- `installSignalTools()` returns early if the tools exist already, because
  `installStandardTools()` may be called more than once.

### Signal traces (`signaltrace.cpp`)

`signal_trace_start` connects every signal of every object in a subtree, so it
can't afford a watcher object per signal. Each traced object gets one
`TraceHandler`, whose meta-object is built at runtime (`SlotMetaObject`):
one slot per traced signal, named after it, so the method index that
`qt_metacall()` receives says which signal fired, from any thread.

- **The tables** are moc's layout at revision 12 (Qt 6.8's moc), which later
  Qt versions must keep reading. The slots take no arguments: Qt accepts a
  slot with fewer arguments than its signal, and a direct connection still
  hands `qt_metacall()` the signal's `argv`. The class's own metatype entry
  is null; Qt looks it up by name and finds nothing, as it does for other
  dynamic meta-objects.
- **They are never freed**, and are shared by every handler with the same
  slot names: Qt 6.8 assumes a meta-object's strings stay put
  (`QMetaMethod::name()` points into them; only later versions know the
  `AllocatedMetaObject` flag).
- **Following new objects:** each handler filters its object's events, and
  a `ChildAdded` (or a `childrenChanged` signal, which is how a `QQuickItem`
  announces visual children) schedules a rescan of that object's children
  once the event loop runs, after the new child's constructor.
- **Counting** happens on the main thread, like `signal_watch`'s events:
  an emission from a worker thread copies its arguments there and posts the
  rest. Traces share `signal_watch`'s `SignalCapture` helpers and its
  recursion guard.
- **The order** comes from Qt's signal-spy callbacks, found by name in
  `signalspy.cpp` and installed while a trace runs (design 0086). The last
  trace leaves a set without callbacks, never null, which Qt may still be
  about to read. Each emission is numbered as it begins, on a per-thread
  stack. QtCore calls into
  QML before the begin callback, so Sonde also wraps that call
  (`QAbstractDeclarativeData::signalEmitted`, design 0095), and a QML
  handler's emissions are nested inside their signal.
- A trace ends on its timer, on `signal_trace_stop`, or with its root. It
  then deletes its handlers later (never during an emission), emits its
  summary as an event, and the registry keeps the last 8 summaries.

## The object tree

`ObjectTree` (`objecttree.cpp`) gives tools one view of "all the objects in
the application", even though Qt has several trees: `QObject` parents,
top-level widgets that have no parent, and Qt Quick's visual item tree, which
differs from its `QObject` tree.

- **Roots** come from *roots providers*: functions registered under a key.
  The GUI layer registers one that returns top-level windows, swapping each
  window for its `QWidget` when the Widgets integration knows it. The
  application object is always a root.
- **Children** come from *children providers*, asked in order. A provider
  returns `std::nullopt` to mean "not mine", and the final fallback is
  `QObject::children()`. The Quick integration uses this to return
  `QQuickItem::childItems()`.
- **Searches** (`find`, `contains`) are breadth-first and stop after 200 000
  objects as a safety limit.
- **Objects of other threads** (design 0059), which only a roots provider
  can return: `children()` gives none for them, so walks and searches stop
  there; `matches()` compares only class and `objectName`; `describe()`
  adds the thread (`threadOf()`, in `objectspec_p.h`). The object tools in
  `introspectiontools.cpp` do their reads, writes and calls in
  `runOnObjectThread()`, which posts the work to the object through its
  thread's event loop and fails the call after `guiResponseTimeout`;
  argument conversion, which may look objects up, stays on the main thread.
  A `SignalWatcher` of such an object makes its event on the emitting
  thread, and an ended watch only disconnects it, since that thread may be
  inside it; it is deleted with the signals source, or when the object
  goes.
- **Ids** (`@0x…`) are pointer values. `find()` never casts an id to a
  pointer: it walks the tree comparing addresses. This is a security rule as
  well as a correctness one. A client must not be able to make the process
  read arbitrary memory. An address can be reused, so `idFor()` remembers
  each address it named with a `QPointer` and a generation (design 0091): an
  id whose object has gone is refused, and a new object at the same address
  is named `@0x…~2`.
- **QVariant ⇄ JSON** (`variantToJson`, `jsonToVariant`) handles geometry
  types, enums and flags by key name (including enums in `Qt::`, via
  `metaEnumFor`), `QObject*` as ids, gadgets as objects of their properties
  (both ways), and containers (anything that converts to a `QVariantMap` or
  `QVariantList`) element by element, so that a gadget in a list isn't lost to
  `QJsonValue::fromVariant`'s null. It falls back to `QJsonValue::fromVariant`
  or string conversion. Nesting is cut off at 16 levels, since a gadget's
  property can hold another of its kind. A `QModelIndex`, a
  `QPersistentModelIndex` or a `QItemSelection` is written as a cell or
  ranges of cells, at most 50 ranges (design 0082). Every conversion a tool
  makes runs within a `ValueBudget`: 2,000 characters of a string, 200
  elements of a list or map, and a megabyte per reply (design 0092).

## The GUI layer

### Integrations (`guiintegration.cpp`)

`GuiIntegration` is an interface with five optional hooks: `grabWindow`,
`objectGeometry`, `objectForWindow`, `children` and `objectAt`. Integrations
are kept in a process-wide list and asked in registration order until one
handles the request. That is how `Sonde::Gui` supports Widgets and Quick
without depending on them.

Every hook returns an `Expected` (design
[0031](../design/0031-public-api-for-1-0.md)): a value, `notHandled()` for an
object that isn't the integration's own, so the next one is asked, or a
`failure()` for one that is but can't be answered for (a hidden widget, say),
which ends the search with that message. `ask()` in `guiintegration.cpp` does
the asking; the `Gui::` functions turn "nobody handled it" into a failure of
their own, so `NotHandled` never leaves the GUI layer.

`Gui::findWindow()` resolves a window spec. An empty spec tries the focus
window, then the modal window, then the first visible normal window. Other
specs try, in order: a window id, an exact title, an objectName, a partial
title, and finally any object spec, using that object's window.

`Gui::grabWindow()` asks the integrations, then falls back to
`QScreen::grabWindow()`.

Besides grabbing, geometry, children and hit-testing, an integration can
answer seven more questions. Each one has a "not handled" default:
- **`model(view)`:** the item model a view shows.
  - Widgets: `QAbstractItemView::model()` and `QComboBox::model()`.
  - Quick: the view's `model` property, if it holds a C++ model.
- **`cellGeometry(view, index, scroll)`:** where a cell is; `scroll` is
  `ScrollToCell::Yes` to scroll the view to it first.
  - Widgets: `scrollTo()` and `visualRect()`, mapped from the viewport to the
    window.
  - Quick: `positionViewAtIndex()` and `itemAtIndex()`, called by name. A
    `TableView` takes a `QModelIndex`; `ListView` and `GridView` take a row.
- **`layoutInfo(object)`:** the facts behind `layout_explain`, as JSON with a
  `notes` array.
- **`overflowFacts(object)`:** for `layout_overflow`, whether the object
  clips its children, the child it scrolls (if it is a scrolling view), how
  far it may stick out of its parent by design, and what placed it.
  - Widgets: every widget clips; a `QScrollArea`'s viewport scrolls its
    widget.
  - Quick: `clip`, a `Flickable`'s `contentItem`, a Control background's
    negative insets, negative anchor margins, and whether the item looks like
    a decoration.
- **`openPopups(root)`:** the open popups that belong to `root` or below it,
  with the bounds they must stay inside. Unlike the others, every
  integration is asked and the lists are joined.
  - Widgets: visible `Qt::Popup` and `Qt::ToolTip` windows whose parent
    widget is below the root; bounds: the screen's available area.
  - Quick: visible `Popup`s whose `parent` item is below the root; bounds:
    the window, or the screen for a popup in a window of its own.
  - `OpenPopup::window` is the popup's own window, if it has one;
    `window_screenshot` names those, since its image doesn't show them.
- **`movingViews(window)`:** the views still scrolling on their own, which
  the input tools wait for. Every integration is asked.
  - Widgets: active `QScroller`s.
  - Quick: visible `Flickable`s whose `moving` is true.
- **`appInfo()`:** fields an integration adds to `app_info`'s answer. Every
  integration is asked.
  - Quick: `qmlBindingInspection`, whether `qml_binding` can see QML
    bindings, and why not.
- **`embeddedWindow(object)`:** the window whose scene an object draws in
  itself, and where in the object's window (design
  [0065](../design/0065-qml-in-a-qquickwidget.md)). `Gui::objectAt`,
  `hoverAt` and `objectsAt` go on into that window at the moved point, at
  most four levels deep, and put its answers first.
  - Quick: a `QQuickWidget`'s offscreen `QQuickWindow`. The Quick integration
    doesn't link Qt Quick Widgets: it knows the widget by
    `inherits("QQuickWidget")`, and finds its window among the
    `QQuickWindow`s by `QQuickRenderControl::renderWindowFor()`, which says
    which real window, and where, each one is drawn into. The same function
    places every item of such a scene in the real window, so input goes
    there and through the widget, as a user's does. For the tree, the
    widget's children are its root item, then its QObject children; and the
    widget's focus item is the scene's.

A new toolkit integration should implement them where it can.

`object_inspect` also has an extension point,
`ObjectTree::addInspectProvider()`: providers add lines to its output. The
Quick integration uses it to say which QML file, and which id, an object
comes from. `ObjectTree::addHiddenProvider()` says why an object isn't shown
though its `visible` property says it is: `object_tree` leaves it out, and spec
matching prefers another. The Quick integration uses it for the delegates a
view let go (design 0108).

### Screenshots (`windowtools.cpp`)

Grab the window in device pixels, crop to the object's rectangle if one was
given, then scale to logical size (or smaller, to fit `maxSize`), so that image
pixels match the coordinates the mouse tools use. The text block states the
mapping whenever it is not 1:1.

### Input (`inputtools.cpp`)

- Mouse and key events are delivered with `qt_handleMouseEvent` and
  `qt_handleKeyEvent`. These are functions QtGui exports for QtTest.
  Events sent this way go through `QGuiApplication`'s normal processing, the
  same as real input: double-click detection, enter/leave, closing popups,
  modal blocking and shortcut matching. Plain `QCoreApplication::sendEvent()`
  skips most of that. In particular, shortcuts would not fire. The functions
  are declared at the top of the file because they are not in a public
  header.
- Wheel events use a plain `QWheelEvent` and `sendEvent`. QtTest's wheel hook
  (`qt_handleWheelEvent`) is more recent than the mouse and key hooks, and
  may not exist in every Qt version Sonde supports.
- `PointerState` remembers which buttons the tools are holding and keeps a
  synthetic, increasing event clock. After every click the clock jumps past
  the double-click interval, so two separate `input_click` calls are never
  merged into a double click.
- Keyboard tools first make the target window active (Qt Quick only
  delivers keys to an active window), in `whenActive()`. While another of
  the application's windows is active they ask the platform, and wait up to
  500 ms. From the background they don't, since that would take the keyboard
  from the person or be refused: the window is made active inside Qt only,
  for the call (`InsideQtActivation`, design 0079), or, with
  `SONDE_ACTIVATE_INSIDE_QT=0`, the keys are sent at once and the reply says
  what that changed (design 0078).
- Every input tool is asynchronous. It injects the events, waits `settleMs`
  (100 ms by default) so the application can react, then builds its reply,
  e.g. what is now under the pointer or what has focus. Windows can close
  during that wait, so the reply code uses `QPointer` and checks it.
- After `settleMs`, `finishWhenStill()` also waits, up to 3 s, until no view
  is scrolling on its own (`GuiIntegration::movingViews()`): a press on a
  moving Qt Quick `Flickable` only stops it. `input_click` notes a press
  that landed on one (design 0020).
- **The delivery report.** While a tool injects events, a `DeliveryRecorder`
  on the stack is installed as an *application event filter*. Those see
  every event `QCoreApplication::notify()` delivers in the main thread,
  including each step when Qt Widgets passes an ignored event to the parent
  widget, and each item Qt Quick offers an event to. The tools call
  `DeliveryRecorder::mark()` before each injected event, which starts a new
  chain, so the report can say which receivers belong to which press. Only
  presses, double-clicks, wheel events, key presses and `QEvent::Shortcut`
  are recorded; windows (every event reaches its `QWindow` first) and
  modifier-only keys are left out. Receivers are described with
  `ObjectTree::describeBrief()` *when the event arrives*, so a receiver that
  deletes itself is still reported correctly, and nothing is dereferenced
  later. Whether a receiver is inside the targeted object is checked at the
  same moment, following Qt Quick's visual parent where there is one.
  Recording stops after 256 deliveries. A recorder only lives for the
  synchronous injection, but a handler can run a nested event loop (a modal
  `exec()`), so recorders nest: `s_current` points at the innermost one.
- A call that enters a nested event loop, such as a modal dialog's `exec()`,
  is answered from inside it once the loop has run for the settle time
  (`NestedLoopAnswer`, design 0092): the reply names the dialog and has
  `waiting`. `input_drag` sends its moves and release one at a time, each
  carrying on from inside such a loop, so a drag the application starts with
  `QDrag::exec()` is finished where Qt runs the drag loop itself. A hold
  (`via`'s `holdMs`) returns, and a timer goes on with the steps; the call is
  answered once the step that started at the tool's own loop level ends
  (design 0134). `DragWatch` finds the application's `QDrag` among the
  objects created during the drag, and notes where the `Drop` event went.

### Widgets and Quick integrations

- **Widgets:** `QWidget::grab()` for screenshots, `mapTo(window())` for
  geometry, `childAt()` for hit-testing, and the top-level `QWidget` as the
  tree node for its window.
- **Quick:** `QQuickWindow::grabWindow()`, `mapRectToScene()`, a depth-first
  search of visible items for hit-testing, and `childItems()` as children.
  The hit-test and `itemsAbove` take children in paint order (by `z`, then
  `childItems()` order), not `childItems()` order alone: a control's
  background has `z` -1 but is often its last child.

### QML windows (`qmlwindowtools.cpp`)

`QmlWindows` (a child of the `Server`) owns a `QQmlEngine` of its own and
the windows made with it.

- **Why its own engine.** The application's engine can be destroyed before
  the server, for example when it is a local in `main()` declared after the
  server. Objects created in an engine that is gone crash when they are
  deleted. With an engine of our own, `~QmlWindows` deletes the windows
  first, then the engine (a child) goes.
- **Creating one.** A `QQmlComponent` is compiled from the client's text
  (`setData`, with a made-up URL so errors say `ui_open-N.qml:line:col`).
  It is created in a child `QQmlContext` holding the named objects and
  `sonde`, a `QmlEventBridge` that re-emits every event source's
  `eventOccurred`. The engine's `warnings` signal is collected while the
  component is created and returned to the client.
- **The window.** An `Item` root gets a `QQuickWindow` made around it, and
  follows the window's size. The window is hidden first, then shown with
  its flags. Transient parent: the application's window, which makes it a
  non-primary window, so `quitOnLastWindowClosed` ignores it.
  `WindowDoesNotAcceptFocus` is set, and if the platform activates it
  anyway, the application's window is activated again.
- **Templates** (design 0023) are loaded with `loadUrl()` from their file,
  so `import "components"` resolves in their library. `LibraryGuard`, a
  `QQmlAbstractUrlInterceptor` on the engine, hashes every file the engine
  loads from a library directory and looks it up in the trust store. An
  untrusted file is redirected to a path that doesn't exist (a local path,
  so the load fails at once rather than going asynchronous) and recorded;
  `ui_open` then reports the recorded files instead of the QML error.
  The template itself is checked before the engine sees it. Because a
  refused file hides what it imports, a trust request can lead to another,
  for the components it imports (at most eight per call). The component
  cache is cleared before each load, so a changed file is read and checked
  again. `ui_open` is an async tool, so it can wait for the application's
  `QmlTemplateTrust::setTrustApproval()` handler to answer.
- **Marking.** A dynamic property, `sondeCreatedWindow`, marks the window.
  `window_list` reports it, and `defaultWindow()` in `guiintegration.cpp`
  skips it, so input and screenshots without a `window` argument still go to
  the application.
- **Closing.** A window closed by the user (`QQuickWindow::closing`) is
  forgotten and deleted later. `replace` creates the new window first, and
  only then destroys the old one.

### The QML debug client (`qmldebugclient.cpp`)

`qml_binding` needs to know which properties declared in QML are bound, and
only QtQml knows. Rather than its private headers, Sonde asks Qt's QML
engine debug service, the one Qt Creator's QML inspector uses (design 0022):

- **Starting:** `installQuickIntegration()` opens a `QLocalServer`, turns QML
  debugging on without Qt's warning, allows only the `QmlDebugger` service,
  and asks Qt to connect its debug connector to that socket
  (`QQmlDebuggingEnabler::connectToLocalDebugger()`). The service only learns
  of engines created after this. The server accepts one connection and
  closes.
- **The protocol** is spoken directly, since Qt's client classes are
  private: little-endian length-prefixed packets of `QDataStream`s, a
  handshake in Qt 4.7's stream format that agrees on the stream version, then
  service messages (a type, a query id, arguments). Queries made during the
  handshake wait for it.
- **Finding an object:** the service names objects by ids of its own, and
  its `LIST_OBJECTS` lists only the roots of component instances (an object
  that is its own context's `contextObject()`). `Lookup` finds the nearest
  such ancestor the listing names unambiguously by `objectName`, QML id and
  file (comparing simple property values when instances look the same),
  then walks down with non-recursive `FETCH_OBJECT`s, by position among
  each object's children as the service counts them (`QObject::children()`
  without `QQmlContext`s). A recursive fetch would make the service create
  deferred objects. Ids found are cached per object.
- **Before Qt 6.12**, `LIST_OBJECTS` covers only components created in an
  engine's root context, so objects reachable only through child contexts,
  such as `Repeater` delegates (which have no QObject parent), can't be
  found; the error says so.
- Everything runs on the main thread. The service answers on the main
  thread too, so the tool is asynchronous.

## Rules the code relies on

Keep these true when you change the code. Reviewers check them
(see [reviewing.md](reviewing.md)).

1. **One owner per thread** ([design 0015](../design/0015-threaded-transport.md)).
   - **The server's thread** owns the registries, the event buffer and the
     GUI helpers, and runs every tool handler, resource reader and cancel
     callback.
   - **The sessions' thread** owns the transports and sessions, and does the
     dispatch. That's the same thread by default (ServerThread mode); with
     `Server(ServerThreading::WorkerThread)` or `SONDE_THREADED=1`, it's the
     "sonde-io" worker.
   - **Checked:** every public `Server` function, and the `ObjectTree::` and
     `Gui::` functions, start with `SONDE_CHECK_THREAD()` or
     `SONDE_CHECK_GUI_THREAD()` (`threadcheck_p.h`). A call from the wrong
     thread gets a `qCritical()` and, in debug builds, an assertion. Code
     inside the server that may run on the sessions' thread calls
     `ServerPrivate`'s functions instead (`sendLogMessage()`,
     `notifyResourceUpdated()`).
   - **Crossing between them:** `homeLink` (to the server's thread) and
     `ioLink` (to the sessions' thread), and `runOnIo()` when the server's
     thread needs an answer.
   - **The worker never waits for the server's thread.**
   - **The thread-safe entry points:** `EventSource::emitEvent()`,
     `ToolCall`'s functions, `currentCatalog()`, `sessionCount()`,
     `guiUnresponsiveMs()` and `EventBuffer`. Thread-safe tools and
     resources may use only these.
   - **Anything scheduled before the worker starts** (a timer, say) must go
     through `ioLink` when it fires, not when it was scheduled.

   Never add locking elsewhere as a substitute for moving work to the right
   thread.
2. **Every request gets exactly one response**, and cancelled requests get none,
   except an HTTP `POST` that held only the cancelled request, which is answered
   `-31004` so the connection isn't left waiting (design 0074).
3. **Never call into the server from the message handler**: queue instead.
   `EventBuffer::record()` is the one exception, because it only does
   bookkeeping and queues the rest.
4. **Never turn a client-supplied id into a pointer.** Look it up in the tree.
5. **Core depends only on QtCore and QtNetwork.** No QtGui types in `src/core`.
6. **Qt 6.8 API only.** Don't use functions added in later Qt versions.
   Check the "since" note in the Qt documentation.
7. **Handlers must not throw.** Report problems with `ToolResult::error()`.
8. **Tool descriptions are written for an AI reader.** Say what the tool does,
   what it returns, what units and coordinate systems it uses, and what can go
   wrong.
9. **Safe defaults:** listen on localhost, reject foreign origins, restrict the
   local socket to the current user.
10. **Everything a client controls is bounded** by a `ServerLimits` field or a
    fixed limit: the number of sessions, connections and calls, the size of
    requests, and how long a request may take to arrive. New buffers, queues or
    per-client state need a limit too.

## Why it is built this way

| Decision | Reason |
|----------|--------|
| Hand-written HTTP instead of QtHttpServer | Keeps Core's dependencies to QtCore and QtNetwork, as required. MCP only needs a small part of HTTP. |
| HTTP *and* local socket | HTTP is what clients such as Claude Code connect to directly. The local socket needs no port and is restricted to the user. The bridge makes it usable from stdio-only clients. |
| `qt_handle*Event` for input | Faithful input processing (above). These functions are not documented API, but QtTest uses them, which keeps them stable across Qt 6. If they ever change, the build fails at link time rather than misbehaving. |
| Process-wide integration and object-tree registries | There is one GUI per process. Per-server registries would make every tool take extra parameters for no benefit. |
| Asynchronous tool core | One code path for synchronous and asynchronous tools, and for cancellation. |
| Events through the server, not straight to clients | Lets clients read history (`event_read`), wait for something (`event_wait`) and filter, which plain log notifications cannot do. Many clients don't show log notifications to the model at all. |
| Static libraries by default | Dropping the server into an application should not add files to ship. |

## Where to put new code

| You are adding... | Put it in |
|-------------------|-----------|
| A protocol feature (a new MCP method) | `ServerPrivate::handleMessage` in `dispatch.cpp`, plus a capability in `handleInitialize` if MCP requires one |
| A tool that needs only QtCore | A new `src/core/<name>tools.cpp` with an `install<Name>Tools(Server&)` function declared in a public header in `src/core/sonde/` |
| A tool that needs QtGui | `src/gui/`, following `windowtools.cpp` |
| Support for another UI toolkit | A new `GuiIntegration` subclass in its own library, following `src/widgets/` |
| A new kind of event | An `EventSource` (subclass it if it needs to hook into something, like `LogEventSource`) |
| A transport change | `httptransport.cpp` or `localtransport.cpp`; keep transport details out of `server.cpp` |

[developing.md](developing.md) walks through adding a tool with tests.
