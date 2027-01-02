# Features

Everything Sonde can do, grouped by what it is for, each with a link to
where it is explained. New in a release? The [changelog](../../CHANGELOG.md)
says what changed; this page says what there is. To see them working, ask your agent
for [the tour](using.md#the-tour).

- [Seeing the application](#seeing-the-application)
- [Driving it](#driving-it)
- [Watching it over time](#watching-it-over-time)
- [QML, and windows of the agent's own](#qml-and-windows-of-the-agents-own)
- [Taking turns with the user](#taking-turns-with-the-user)
- [Repro scripts](#repro-scripts)
- [Running and connecting](#running-and-connecting)
- [Security and sessions](#security-and-sessions)
- [Extending it](#extending-it)
- [Building and packaging](#building-and-packaging)

## Seeing the application

- **The object tree:** QObjects, widgets and Qt Quick items, narrowed by
  root, depth, class and visibility, naming the hidden parts it skips, and
  where each object of a class it looked for is
  (`object_tree`; [object specs](tools.md#object-specs))
- **Rows a Qt Quick view let go,** pooled for reuse or being removed, told
  apart from live ones and refused as targets
  ([rows a view let go](tools.md#rows-a-view-let-go))
- **An object's state:** properties, signals, slots and invokables, which
  properties are bound, and where a QML object is declared
  (`object_inspect`; [which tool](tools.md#which-tool-answers-my-question))
- **What a signal is connected to,** each receiver and the method or function
  it calls, without emitting it (`object_inspect` with `connections`;
  [what a signal is connected to](tools.md#what-is-a-signal-connected-to))
- **Long values cut to fit:** a long string, list or map, and a reply's values
  past a megabyte, with a note on how to read the rest
  ([long values](tools.md#long-values))
- **Several properties in one call,** just those, with a line for a name
  that isn't one, and why a C++ getter can't be read (`object_inspect` with
  `properties`; [several properties](tools.md#reading-several-properties))
- **A view's rows without a model,** from a rows provider or from what the
  view tells screen readers (`model_read`, `<sonde/itemviews.h>`;
  [views without a model](tools.md#views-without-a-model))
- **An event's whole call stack,** Qt's frames included, on request (`event_read` with
  `"stacks": "full"`; [which code did it](tools.md#which-code-did-it))
- **A long value a part at a time,** or a path into it, in every application,
  a method's cut return value included (`object_inspect` with `property` and `from`;
  [reading a part](tools.md#reading-a-long-value-a-part-at-a-time))
- **What is at a point,** and what else is under it (`object_at`;
  [which tool](tools.md#which-tool-answers-my-question))
- **Object specs:** naming objects by id, name, class, QML type, property
  values, part of a value, the nearest ancestor and paths
  ([object specs](tools.md#object-specs))
- **Screenshots** rendered by the application itself, at logical
  resolution, of a window or one object, PNG or JPEG, small by default; of a region, or an
  object and what is around it, at the device pixels
  (`window_screenshot`; [coordinates and screenshots](tools.md#coordinates-and-screenshots))
- **The data in item models:** tables, lists, trees and combo boxes, by
  column, with expanded rows, each cell's text alone if asked (`compact`), and where a
  cell or header is on screen
  (`model_read`, `model_locate`; [tables](tools.md#tables-lists-and-trees))
- **Cells in values:** a `QModelIndex` in a signal, property or result is written as a
  cell with its model, and selections as ranges ([tables](tools.md#tables-lists-and-trees))
- **Why something has its size and place:** hints, policies, layouts,
  anchors, clipping, and what is drawn over it (`layout_explain`;
  [sizes](tools.md#why-is-it-that-size))
- **What sticks out** of a panel or window, and text drawn over other text
  (`layout_overflow`; [what sticks out](tools.md#what-sticks-out))
- **Every action,** with its menu path, shortcut and state, closed menus
  included (`action_list`; [menus](tools.md#menus-toolbars-and-shortcuts))
- **Graphics View items,** and anything else that isn't a QObject, as
  stand-ins every tool works on, clicked where they are drawn and through a
  view that shows them, with a note when the click missed
  ([Graphics View](tools.md#graphics-view-and-things-that-arent-qobjects))
- **Where focus really is,** through scenes and proxied widgets
  (`app_info`; [where is focus?](tools.md#where-is-focus))
- **The application and its build:** name, version, Qt, platform, screens,
  executable, instance key and endpoints (`app_info`;
  [which tool](tools.md#which-tool-answers-my-question))
- **Native dialogs** made Qt's own, so the tools can drive them
  (`SONDE_NON_NATIVE_DIALOGS`; [native dialogs](tools.md#native-dialogs))
- **Results with data and a message,** for clients that show the model
  only structured content ([what a result looks like](tools.md#what-a-result-looks-like))

## Driving it

- **Setting properties and calling slots,** with enums by name, geometry,
  colours, object pointers and gadgets (`object_set`, `object_invoke`;
  [driving the application](tools.md#driving-the-application))
- **A method's arguments by name,** for a Qt method and a port's (`object_invoke`'s
  `args` as an object; [arguments by name](tools.md#arguments-by-name))
- **A wait after input from elsewhere,** in place of `sleep`, that says what
  input arrived (`state_wait`'s `still`, `sonde settle`;
  [after input from elsewhere](tools.md#after-input-from-elsewhere-sonde-settle))
- **A method's value as data,** for a script or any client, beside the text
  (`object_invoke`'s `value`; [a method's value as data](tools.md#a-methods-value-as-data))
- **How long a method took,** measured in the application (`object_invoke`'s `timed`;
  [how long a method took](tools.md#how-long-a-method-took))
- **Pointer input:** click, double click, move, drag and scroll, at a point
  or on an object, with modifiers (`input_click`, `input_move`,
  `input_drag`, `input_scroll`; [driving the application](tools.md#driving-the-application))
- **Drag and drop:** whether the application started a drag and where it was
  dropped, or why none started, and drags that stay over a point on the way and go on into
  a menu it opens (`input_drag`'s `via`;
  [driving the application](tools.md#driving-the-application))
- **Keys and text,** with shortcuts that fire (`input_keys`, `input_text`;
  [driving the application](tools.md#driving-the-application))
- **Keys held down,** several at once and across calls, to steer a game (`input_keys`'
  `hold` and `release`; [driving the application](tools.md#driving-the-application))
- **Mouse buttons held down** across calls, moved with and let go later (`input_click`'s
  `hold` and `release`; [driving the application](tools.md#driving-the-application))
- **Which action a shortcut would trigger now,** or that two clash so that
  neither is, without pressing it (`input_keys`' `dryRun`;
  [which action](tools.md#which-action-does-a-shortcut-trigger))
- **Where the input went:** which objects received each press and release,
  events the application sent on itself, and a note when the target didn't
  ([where did the input go?](tools.md#where-did-the-input-go))
- **What a wheel event scrolled,** or that nothing did (`input_scroll`;
  [where did the input go?](tools.md#where-did-the-input-go))
- **Whether keys moved focus,** and where to (`input_keys`, `input_text`;
  [where is focus?](tools.md#where-is-focus))
- **A tab bar's tabs,** with where each is, to click one (`object_inspect`;
  [coordinates](tools.md#coordinates-and-screenshots))
- **A header's sections,** in the order shown, with where each is and which
  one the view is sorted by, to click one (`object_inspect`;
  [coordinates](tools.md#coordinates-and-screenshots))
- **Waiting for the application to settle** after input, scrolling views
  included ([where did the input go?](tools.md#where-did-the-input-go))
- **A dialog the input opened,** named in the reply, with an answer while a
  dialog's `exec()` still runs ([where did the input go?](tools.md#where-did-the-input-go))
- **An object's event filters,** in the order they run, in `object_inspect`, and the
  application's in `app_info` ([where did the input go?](tools.md#where-did-the-input-go))
- **A modal window waiting for an answer,** named by `app_info` (`modalWindow`) and
  `sonde status` while it is open ([where did the input go?](tools.md#where-did-the-input-go))
- **Hover:** which items the pointer entered and left, and what stopped it
  ([where is focus?](tools.md#where-is-focus))
- **Windows at other sizes** (`window_resize`;
  [driving the application](tools.md#driving-the-application))
- **Input to a window that isn't active:** the keyboard tools make it
  active inside Qt only, so shortcuts fire and the keyboard stays with the
  user's application; the reply says what the application saw
  ([when the window isn't active](tools.md#when-the-window-isnt-active))

## Watching it over time

- **Waiting for a condition:** a property value, an object appearing or
  going (`state_wait`; [waiting](tools.md#waiting-for-the-application))
- **What an input changed,** in the reply of each input tool, `object_invoke`
  and `object_set`: the most telling changes in the window first, sizes and positions
  counted rather than listed, and what was
  logged meanwhile, a stall it caused included ([what changed](tools.md#what-did-that-change))
- **What an action changed** (`state_snapshot`, `state_diff`;
  [what changed](tools.md#what-did-that-change))
- **How values change over time,** with hitches and jumps (`state_record`;
  [does it change smoothly?](tools.md#does-it-change-smoothly-state_record))
- **Whether a signal fired,** and with what (`signal_watch`;
  [did the signal fire?](tools.md#did-the-signal-fire))
- **Which code did it:** a focus change and a watched signal name the application's
  function that caused them, in C++ or QML, and `event_read` with `stacks` has the
  whole call stack ([which code did it](tools.md#which-code-did-it))
- **Who closed that window:** each menu, dialog and window that is shown, hidden or
  deleted is an event that names the code behind it, or what of Qt's closed it, such as
  Escape; a watch does the same for the widgets inside one (`event_read`, `signal_watch`;
  [who closed that window](tools.md#who-closed-that-window))
- **Every signal a subtree emits** while you act, in the order they began, each under
  the one it happened inside (`signal_trace_start`;
  [what fired?](tools.md#what-fired-signal_trace_start))
- **Which slots each signal ran,** queued ones too, on which thread and for how long,
  as a tree by cause across threads, and at the end, the connections it couldn't see
  run, by name (`slots` on `signal_trace_start` and `signal_watch`;
  [which slots ran?](tools.md#which-slots-ran-slots))
- **The application's log as events,** from before the agent connected
  (`event_read`, `event_wait`; [events](tools.md#the-application-log-and-other-events))
- **Stalls:** each time the main thread was blocked, and for how long
  ([events](tools.md#the-application-log-and-other-events))
- **A block told from a delay:** a stall whose samples show the main thread
  waiting in its event loop is reported as delayed timers, not a freeze
  ([blocked, or only delayed](tools.md#the-application-log-and-other-events))
- **Which of Sonde's calls a stall was in,** named in the event
  ([a stall inside Sonde's own call](tools.md#a-stall-inside-sondes-own-call))
- **Where the main thread was** during a stall: stack samples, library
  frames and Qt's and Sonde's own code folded, identical samples merged,
  the frames a sample shares with the one before given once,
  `sonde symbolize` for the rest
  ([stack samples](tools.md#where-the-main-thread-was-stack-samples))
- **That the application crashed,** with the signal and where, in the answer to the
  call that crashed it, in `sonde status` and in the application's log, also while it starts
  ([the application crashed](agent-loop.md#the-application-crashed))
- **Sampling an expected freeze closely** (`app_stall_arm`;
  [stack samples](tools.md#where-the-main-thread-was-stack-samples))
- **A stall on purpose:** the main thread, or a worker's, blocked for a given
  time (`app_freeze`; [tools.md](tools.md#a-stall-on-purpose-app_freeze))
- **Threads without an event loop:** a `ThreadPort` the thread pumps, and a
  `Snapshot` it publishes
  ([extending.md](extending.md#threads-without-an-event-loop))
- **A port's objects removed, with tables and methods:** `removeObject()`,
  rows that `model_read` reads and methods that `object_invoke` calls, on the
  thread, which may return values such as a result and a reason, and may be
  overloads, to leave arguments out
  ([removing, tables and methods](extending.md#removing-tables-and-methods))
- **A slow port method takes its time:** a request the thread has started runs
  on, with progress every 5 s, and a call waiting behind it names it
  ([threads without an event loop](extending.md#threads-without-an-event-loop))
- **Input for a window drawn without Qt GUI,** such as a game's SDL window: a
  `Surface` on a thread port takes the input tools, one event a pump, aimed in pixels,
  in its own spaces such as world cells, or at places it names; with its frames for
  `window_screenshot`, and its clock in each reply; one without input is for
  screenshots only ([Sonde::Surface](without-qt.md#input-for-a-window-you-draw-sondesurface))
- **Lists, records, kinds and rows in a port:** a value that is a list or a record, shown
  as JSON and set whole; kinds for a method's arguments, shown and checked before the
  call; a method that answers with rows; a method marked as only reading; and an id from
  `addSurface()` ([thread ports](extending.md#removing-tables-and-methods))
- **Which of a port object's values can be set,** and why a write was refused
  (`PortObject::settable`;
  [thread ports](extending.md#threads-without-an-event-loop))
- **What a port object, method or surface is for,** in a line of the application's own
  beside each (`description`; [tables and methods](extending.md#removing-tables-and-methods),
  [aiming in the game's own terms](without-qt.md#aiming-in-the-games-own-terms))
- **A gamepad for such a window** (`input_gamepad`): buttons by position and sticks and
  triggers by value, held across calls, plugged in at the first use; an SDL game makes
  it a virtual gamepad of SDL's own ([a gamepad](without-qt.md#a-gamepad))
- **A log for code that isn't Qt** (`Sonde::log()`;
  [logging](without-qt.md#logging-sondelog)), and instructions of the
  application's own for an embedded server
  ([telling the agent](without-qt.md#telling-the-agent-about-the-application))
- **Timing marks:** a named point in time with an id, from any thread, matched
  across processes to time each leg of a round trip (`Sonde::mark`, `mark_read`,
  `sonde marks`; [timing marks](without-qt.md#timing-marks))
- **A stall that lasts, reported while it lasts,** with the stack of every thread
  that isn't idle, so both halves of a deadlock show
  ([every thread](tools.md#a-stall-that-lasts-and-every-thread))
- **Whether the main thread is responding,** answered during a freeze in
  WorkerThread mode, and how busy the thread pool is (`app_status`;
  [WorkerThread mode](reference.md#if-the-main-thread-blocks-workerthread-mode))
- **Objects on worker threads,** named by the application, read and written
  on their own thread, and their signals watched
  ([worker threads](tools.md#applications-with-worker-threads))
- **An answer from a call that blocks the main thread,** with where it is,
  instead of none
  ([WorkerThread mode](reference.md#if-the-main-thread-blocks-workerthread-mode))
- **Focus changes as events,** with the reason
  ([where is focus?](tools.md#where-is-focus))

## QML, and windows of the agent's own

- **QML in a `QQuickWidget`,** inside a Qt Widgets window, driven and found like QML
  in a window of its own ([using.md](using.md#step-2-create-the-server-in-your-code))
- **Evaluating JavaScript** in a QML object's context (`qml_eval`;
  [QML state](tools.md#qml-state-qml_eval))
- **Which properties are still bound,** to find a binding an assignment
  broke (`qml_binding`; [is it still bound?](tools.md#is-it-still-bound-qml_binding))
- **Windows the agent writes in QML,** bound to live objects and
  hot-reloaded as it edits them (`ui_open`;
  [QML windows](qml-windows.md#windows-the-agent-writes-in-qml))
- **Saved templates,** in the project or the user's library
  (`ui_template_save`; [templates](qml-windows.md#saved-windows-templates))
- **Trusting templates** before they run, from the command or inside the
  application (`sonde trust`; [trusting templates](qml-windows.md#trusting-templates)),
  with what they import from outside the libraries named
  ([outside imports](qml-windows.md#imports-from-outside-the-libraries))
- **Instruments that come with Sonde:** a strip chart, a timeline, an
  inspector and a model table
  ([instruments](qml-windows.md#instruments-windows-that-come-with-sonde))

## Taking turns with the user

- **A panel in the window** that says who has control and what the agent
  is doing (`app_handover`; [taking turns](tools.md#taking-turns-with-the-user))
- **Asking the user a question,** and waiting for the answer
  ([taking turns](tools.md#taking-turns-with-the-user))
- **"Show me":** the user's turn recorded as steps
  ([taking turns](tools.md#taking-turns-with-the-user))
- **Recording and taking turns in a window the application draws,** without
  Qt GUI, with the user's own button to take control (`ThreadPort::reportInput`,
  `setHandover`, `takeControl`;
  [recording what the user does](without-qt.md#recording-what-the-user-does-and-taking-turns))
- **Feedback on Sonde,** when the user asks for it ([feedback](feedback.md))

## Repro scripts

- **A bug report as a script that checks itself,** in JavaScript, with the
  tools as functions (`sonde run`; [repro scripts](repro-scripts.md))
- **Recording a script** as you use the application (`sonde record`;
  [recording](repro-scripts.md#recording-a-script-sonde-record))
- **Finding the commit that broke it** (`sonde run --bisect` with
  `git bisect run`; [walkthrough](../examples/commit-that-broke.md))
- **Testers record bugs in a QA build,** with the hand-over panel, as a
  script with what went wrong, the build, a screenshot and the
  application's own context, with no server listening (`BugRecorder`;
  [QA builds](release.md#recording-bugs-in-qa-builds),
  [replaying](repro-scripts.md#recordings-from-testers))
- **Stress-testing the UI:** a flow repeated hundreds of times, or random
  actions from a seed, checked for freezes, warnings, slowdowns and the
  application's own rules ([stress-testing](repro-scripts.md#stress-testing-the-ui))
- **Declarations for an editor** (`sonde types`; [repro scripts](repro-scripts.md))
- **An agent that triages bug tickets** ([ticket triage](ticket-triage.md))

## Running and connecting

- **A skill for coding agents,** `sonde`, that says how to check work in the
  running application, with reference files of guide sections it points to as they are
  needed; installed with Sonde and as a Claude Code plugin
  ([for agents](for-agents.md#5-tell-the-next-agent-how-to-use-it))
- **HTTP and a local socket,** switched on by environment variables
  ([switch it on](using.md#step-3-switch-it-on))
- **Building, starting and stopping the application** for the agent
  (`sonde start`, `sonde stop`, `sonde status`, `sonde log`;
  [describe the application](agent-loop.md#2-describe-the-application-to-sonde))
- **Arguments for one start:** `sonde start -- ARGS`, a script's
  `start({ args })`, and `sonde status` saying what the running copy was started with
  ([describe the application](agent-loop.md#2-describe-the-application-to-sonde))
- **Several applications in a project,** such as a server and its client, side by side
  (`"apps"`, `--app`, and the running one without it;
  [several applications](agent-loop.md#several-applications))
- **Several checkouts at once,** each with its own endpoints
  ([several checkouts](agent-loop.md#several-checkouts))
- **Whose application answered** on the default port, when nothing is configured: `sonde`
  names it on standard error
  ([choose how the agent connects](agent-loop.md#3-choose-how-the-agent-connects))
- **A bridge that reconnects** while the application restarts
  (`sonde bridge`, `sonde-bridge --reconnect`;
  [how the agent connects](agent-loop.md#3-choose-how-the-agent-connects))
- **A session that starts at a breakpoint:** with the application stopped in a debugger,
  the bridge answers for it and gives the agent its tools once it is continued
  ([how the agent connects](agent-loop.md#3-choose-how-the-agent-connects))
- **Who holds the socket name,** when a copy stopped in a debugger keeps it from a
  newer one: the bridge, `sonde status` and the refused copy say so
  ([things that go wrong](agent-loop.md#things-that-go-wrong))
- **Applications in Docker containers,** with a bridge that stays while the
  container restarts (`sonde bridge --docker`; [containers](containers.md))
- **Calling tools from the command line** (`sonde tools`, `sonde call`,
  `sonde TOOL`; [trying it by hand](using.md#trying-it-by-hand))
- **VS Code and CLion templates** ([VS Code](agent-loop.md#vs-code),
  [CLion](agent-loop.md#clion))
- **Instructions for the agent:** sent on connecting, and a template for
  your project's agent file
  ([tell the agent](agent-loop.md#4-tell-the-agent))
- **WorkerThread mode,** for answers while the main thread is blocked
  ([WorkerThread mode](reference.md#if-the-main-thread-blocks-workerthread-mode))
- **Man pages and shell completions** for `sonde`
  ([the sonde command](reference.md#the-sonde-command-man-pages-and-completions))
- **Commands of your own:** `sonde NAME` runs `sonde-NAME`
  ([the sonde command](reference.md#the-sonde-command-man-pages-and-completions))
- **The MCP versions and features supported** ([protocol](reference.md#protocol))
- **MCP 2026-07-28,** with no handshake, on the local socket, through the
  bridge and over HTTP without a session, alongside the earlier versions
  ([MCP 2026-07-28](reference.md#mcp-2026-07-28),
  [over HTTP](reference.md#over-http))
- **Events by MCP's Events extension** for 2026-07-28 clients: each event
  source an event type, polled or streamed from a cursor, across restarts
  through the bridge, and over HTTP
  ([the Events extension](reference.md#the-events-extension))

## Security and sessions

- **Who Sonde keeps out, and who not**
  ([security](reference.md#who-sonde-protects-you-from-and-who-not))
- **Loopback only, web pages refused, the socket for its user only, and a
  bearer token** ([security](reference.md#security))
- **Limits** on sessions, connections, request size and time, calls and reads in
  flight, and what waits unread for a client
  ([security](reference.md#security))
- **Approving each client,** and listing and disconnecting them
  ([security](reference.md#security))
- **Endpoints that only watch:** `monitor` and `observe` profiles, set per
  listener or lowered by the approval, which list and accept only the tools
  that don't act on the application
  ([profiles](tools.md#profiles-an-endpoint-that-only-watches))
- **Debug builds only,** and an MCP interface for release builds done
  safely ([debug builds](using.md#only-in-debug-builds),
  [release builds](release.md))

## Extending it

- **Tools of your own,** synchronous or asynchronous, with argument
  checking ([your own tools](extending.md#adding-your-own-tools))
- **Resources** ([resources](extending.md#adding-resources)), and resource
  templates for keyed data ([resource templates](extending.md#resource-templates)),
  listed and read from the shell with `sonde resources` and `sonde read`
  ([trying it by hand](using.md#trying-it-by-hand))
- **Event sources of your own** ([event sources](extending.md#adding-your-own-event-sources))
- **Stand-ins** for what isn't a QObject, shown and compared by their own
  values ([stand-ins](extending.md#showing-things-that-arent-qobjects))
- **Sonde's helpers** in your own tools, and results that are a value or an
  error ([helpers](extending.md#using-sondes-helpers-and-toolkits-of-your-own))
- **A toolkit of your own** the built-in tools understand
  ([toolkits](extending.md#teaching-the-tools-a-toolkit-of-your-own)), and why
  something of it isn't shown (`ObjectTree::addHiddenProvider()`)
- **Only the tool groups you want,** and what each costs an agent
  ([groups](tools.md#groups-and-what-they-cost))
- **Code that isn't Qt:** Sonde in a process with no Qt of its own, such as a
  server around its own event loop (Sonde::Embedded, `SONDE_BUILD_EMBEDDED`;
  [without Qt](without-qt.md#a-server-with-no-qt-sondeembedded))
- **An application that doesn't embed Sonde,** on Linux and macOS: the loader puts
  it in (`libsonde-inject`, `SONDE_BUILD_INJECT`, `"inject"` in the agent loop's
  configuration; [without changing the application](using.md#without-changing-the-application))
- **A gRPC server's loop,** woken through its completion queue (`<sonde/grpc.h>`;
  [without Qt](without-qt.md#a-grpc-servers-completion-queue))
- **Windows for a process without any:** `sonde view` relays as `sonde bridge` does and
  adds `ui_open` and the window tools, over copies of the application's objects and
  models (`SONDE_BUILD_VIEWER`; [watching a daemon](without-qt.md#watching-a-daemon-sonde-view))

## Building and packaging

- **Adding it to a build,** with FetchContent or as a subdirectory, and
  choosing the libraries and programs to build
  ([step 1](using.md#step-1-add-sonde-to-your-build))
- **Installing it once** as a CMake package
  ([install](using.md#or-install-sonde-once))
- **Without RTTI or exceptions** ([requirements](using.md#requirements))
- **Source compatible within 1.x,** with deprecation macros and version
  checks ([stability](reference.md#stability))
- **The documentation for agents:** [for-agents.md](for-agents.md), and on
  the website `llms.txt` and `llms-full.txt`
  ([documentation](../../README.md#documentation))
