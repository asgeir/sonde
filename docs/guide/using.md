# Using Sonde in your application

This guide shows how to add Sonde to a Qt application, switch it on, and
connect an AI agent (or another MCP client) to it. It assumes you know basic
Qt and CMake. It does not assume you know MCP. Having a coding agent do it?
Give it [for-agents.md](for-agents.md), the same in one condensed page.

- [Key terms](#key-terms)
- [Requirements](#requirements)
- [Step 1: add Sonde to your build](#step-1-add-sonde-to-your-build)
- [Step 2: create the server in your code](#step-2-create-the-server-in-your-code)
- [Step 3: switch it on](#step-3-switch-it-on)
- [Step 4: connect a client](#step-4-connect-a-client)
- [Where next](#where-next)

## Key terms

| Term | Meaning |
|------|---------|
| **MCP** | The [Model Context Protocol](https://modelcontextprotocol.io), a standard way for AI applications to call functions ("tools") in other programs. Messages are [JSON-RPC 2.0](https://www.jsonrpc.org/specification): small JSON objects with a `method`, `params` and, for requests, an `id`. |
| **Server** | The program that offers tools. Here that is *your Qt application*, through `Sonde::Server`. |
| **Client** | The program that calls the tools, for example Claude Code, Claude Desktop or the MCP Inspector. |
| **Tool** | A named function the client can call with JSON arguments, such as `window_screenshot` or `input_click`. Each tool has a description and a JSON Schema for its arguments so the AI knows how to use it. |
| **Resource** | Read-only data the client can fetch by URI, such as `events://log`. |
| **Transport** | How the bytes travel. Sonde supports HTTP (on a TCP port) and a local socket (a Unix domain socket, or a named pipe on Windows). |
| **Session** | One connected client. Each local socket connection is one session; over HTTP, a session is identified by the `Mcp-Session-Id` header. |
| **Event** | A line in Sonde's buffer: a Qt log message, a stall, a signal emission, or one of your own. Each comes from a named *event source* (`log`, `stalls`, `signals`, ...); `event_read` and `event_wait` read them. |
| **Object spec** | A short string that names an object in your application, for example `okButton` or `QPushButton[text=Save]`. See [Object specs](tools.md#object-specs). |

## Requirements

- Qt 6.8 or newer: QtCore and QtNetwork, plus QtGui for the GUI tools and
  QtWidgets or QtQuick if your application uses them.
- CMake 3.24 or newer and a C++17 compiler.
- RTTI and C++ exceptions are optional. An application built without them
  (`-fno-rtti -fno-exceptions`, or MSVC's `/GR-` without `/EHsc`) builds the
  Sonde libraries and `sonde-bridge` with its flags, and they work the same.
  The `sonde` command uses exceptions inside, so it turns them back on for
  its own sources; nothing it builds is linked into your application.

> **Tested with:** Qt 6.12 (macOS, Apple clang), Qt 6.8 (Linux, GCC;
> Windows, MSVC) and Qt 6.8.2 (Debian 13, GCC, in the container built by
> `tests/docker_test.py`), in CI. The full test suite passes on each. The unit
> tests also pass in an optimised build with Qt 6.11 (Fedora 44, GCC 16). Versions in between should work but haven't been tested.

## Step 1: add Sonde to your build

Sonde is built as part of your own CMake project. Copy it into your source
tree (or add it as a git submodule) and use `add_subdirectory`:

```cmake
add_subdirectory(third_party/sonde)
```

Or fetch it at configure time:

```cmake
include(FetchContent)
FetchContent_Declare(sonde
    GIT_REPOSITORY https://github.com/asgeir/sonde.git
    GIT_TAG        v1.33.0)
FetchContent_MakeAvailable(sonde)
```

Pin a release tag, as here, or a commit hash. `master` would fetch whatever
is newest when each machine first configures, so two machines, or a machine
and CI, could build different versions of Sonde. For the same reason, pin a
submodule to a tagged commit.

When Sonde is not the top-level project, its examples and tests are not
built. It also adds nothing to your own `cmake --install` or CPack package
unless you set `SONDE_INSTALL=ON`, so a debug server can't end up in a
release package by accident.

Then link the library that matches your application. Each pulls in the
ones below it: `Widgets` and `Quick` include `Gui`, and `Gui` includes
`Core`. An application that uses both Widgets and Quick can link both.

| Your application uses | Link | Header to include | Adds |
|---|---|---|---|
| Qt Widgets | `Sonde::Widgets` | `<sonde/widgetsintegration.h>` | `QWidget` screenshots, geometry and hit-testing |
| Qt Quick / QML | `Sonde::Quick` | `<sonde/quickintegration.h>` | Qt Quick windows and items, the `qml_*` tools, QML windows and instruments |
| QtGui only (`QWindow`, `QRasterWindow`, ...) | `Sonde::Gui` | `<sonde/guitools.h>` | windows, screenshots, mouse and keyboard input |
| No GUI (a service or command-line tool) | `Sonde::Core` | `<sonde/server.h>` | `Server`, the transports, the tool, resource and event API, the Qt log, the QObject introspection tools (QtCore and QtNetwork only) |

```cmake
target_link_libraries(myapp PRIVATE Sonde::Widgets)
```

Sonde also builds two programs. Building your application's own target
doesn't build them; build them once with
`cmake --build build --target sonde-cli sonde-bridge`:

- **`sonde`**, the command for agents and you, at the top of your build
  directory: `build/sonde`.
- **`sonde-bridge`**, stdio to the local socket, for clients that only
  start servers as child processes. It is in Sonde's own part of the build
  directory: `build/_deps/sonde-build/tools/bridge/sonde-bridge` when
  Sonde is fetched with `FetchContent`, or below the directory you gave
  `add_subdirectory()`, such as
  `build/third_party/sonde/tools/bridge/sonde-bridge`. You seldom need its
  path: `build/sonde bridge` runs the same bridge.

An install puts both in its `bin/`.

To build less, set these before Sonde is added (all on by default):
`SONDE_BUILD_GUI`, `SONDE_BUILD_WIDGETS` and `SONDE_BUILD_QUICK` for the
libraries (Widgets and Quick are skipped anyway when Qt has no such
module), `SONDE_BUILD_BRIDGE` for `sonde-bridge`, `SONDE_BUILD_CLI` for
`sonde`, `SONDE_BUILD_VIEWER` for `sonde-viewer` (`sonde view`), and
`SONDE_BUILD_SCRIPTING` for `sonde run` ([repro scripts](repro-scripts.md)).

The libraries are static by default, so there is nothing extra to ship. Pass
`-DBUILD_SHARED_LIBS=ON` if you want shared libraries.

### Only in debug builds

Because Sonde lets a client control your application, you will usually want it
only in development builds. One way:

```cmake
option(MYAPP_ENABLE_MCP "Embed the Sonde debug server" OFF)
if(MYAPP_ENABLE_MCP)
    add_subdirectory(third_party/sonde)   # or the FetchContent lines from step 1
endif()

# ... add_executable(myapp ...)

if(MYAPP_ENABLE_MCP)
    target_link_libraries(myapp PRIVATE Sonde::Widgets)
    target_compile_definitions(myapp PRIVATE MYAPP_ENABLE_MCP)
endif()
```

and wrap the code from step 2 in `#ifdef MYAPP_ENABLE_MCP`. Add Sonde inside
the option too, not only link it there: added outside, it is still built in
every configuration, so a release build compiles Sonde, downloads QuickJS
(which `sonde run` uses) and Sonde too if it is fetched, and fails to
configure on a build machine without internet access.

If you want an MCP interface in the version you ship, so that users can drive
your application from their own agent, don't ship the debug tools. Read
[release.md](release.md) for how to build a small, safe API of your own
instead.

### Or install Sonde once

Instead of building Sonde inside your project, you can install it once and
find it like any other package:

```bash
cmake -S sonde -B sonde/build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build sonde/build
cmake --install sonde/build --prefix ~/opt/sonde
```

```cmake
find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets)
find_package(Sonde 1.33 REQUIRED COMPONENTS Widgets)   # or Core, Gui, Quick
```

Configure your application with `-DCMAKE_PREFIX_PATH=~/opt/sonde`. Things to know:

- **The targets are the same** as with `add_subdirectory` or FetchContent
  (above), so the rest of your CMake doesn't change.
- **Find Qt first.** Sonde's package then finds the same Qt for its
  components, and checks it is at least the version Sonde was built with:
  Sonde built against Qt 6.12 can't be used with Qt 6.8.
- **The version you ask for must match the minor version** (`1.7` finds
  1.7.x, not 1.8): the binary interface may change between minor versions.
  What stays the same is in [Stability](reference.md#stability).
- **On Windows, install a Debug and a Release build into the same prefix.**
  MSVC can't link a debug library into a release application, so Debug
  libraries are named with a `d` (`SondeCored.lib`), as Qt's are, and CMake
  picks the one that matches your build. On Linux and macOS one build is
  enough.
- **The install also has `sonde` and `sonde-bridge`** in `bin/`, and the
  [agent-loop](agent-loop.md) templates in `share/sonde/templates/`.

Design: [0025](../design/0025-installing-as-a-package.md).

## Step 2: create the server in your code

Create the server after the `QApplication` (or `QGuiApplication` /
`QCoreApplication`), and keep it alive for as long as the application runs.

**Qt Widgets application:**

```cpp
#include <sonde/guitools.h>
#include <sonde/server.h>
#include <sonde/widgetsintegration.h>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);

    Sonde::Server mcp;                    // must outlive the event loop
    Sonde::installWidgetsIntegration();   // teach the tools about QWidget
    Sonde::installStandardTools(mcp);     // all built-in tools + Qt log capture
    mcp.listenFromEnvironment();          // see step 3

    MainWindow window;
    window.show();
    return app.exec();
}
```

**Qt Quick application:** the same, but include `<sonde/quickintegration.h>`
and call `Sonde::installQuickIntegration()` instead of
`installWidgetsIntegration()`. Call it before creating the QML engine (as in
the order above): it turns on QML debugging for `qml_binding` (see
[Is it still bound?](tools.md#is-it-still-bound-qml_binding)), and Qt's QML debugging
only sees engines created after it.

**A server the application owns.** Where `main()` is hard to change, as in an
existing application, the server can be a child of the application object instead:
`new Sonde::Server(&app)`. It is destroyed with the application, and closes before
the application stops delivering events, with or without its worker thread.

**Both:** an application in Qt Widgets that shows QML in a `QQuickWidget` calls both
`installWidgetsIntegration()` and `installQuickIntegration()`. The QML in the widget then
works as QML in a window of its own does: its items are below the widget in the object
tree, input reaches them through the widget, and `object_at` names them.

**Application without a GUI:** link `Sonde::Core` and choose what to install:

```cpp
#include <sonde/introspectiontools.h>
#include <sonde/logeventsource.h>
#include <sonde/server.h>

Sonde::Server mcp;
Sonde::installIntrospectionTools(mcp);           // object_tree, object_inspect, ...
mcp.addEventSource(new Sonde::LogEventSource);   // Qt log -> event_read / event_wait
mcp.listenFromEnvironment();
```

What each call does:

- `installWidgetsIntegration()` / `installQuickIntegration()` register an
  *integration*: code that knows how to take screenshots of, find, and
  hit-test that toolkit's objects. They are process-wide and safe to call more
  than once.
- `installStandardTools(server)` registers every built-in tool (see
  [The built-in tools](tools.md#the-built-in-tools)) and starts capturing the Qt log.
  It also registers a callback with Qt that the signal tools need for
  [slots](tools.md#which-slots-ran-slots), in a list Qt reads on every thread
  without a lock. When `SONDE_LOCAL` or `SONDE_HTTP` is set, Sonde registers it
  as its library loads, before `main()`, and the order doesn't matter (design
  [0120](../design/0120-registering-the-event-callback-early.md)). A server
  told to listen in code, without them, registers it here: call it before the
  application starts threads of its own.
- Set `QCoreApplication::setApplicationVersion()` if your application doesn't
  already: clients see it in `app_info` and when they connect, and without it
  Sonde reports `0.0.0`.
- `listenFromEnvironment()` starts listening only if you set the environment
  variables described in step 3. Without them, the server exists but nobody
  can connect.

The two demo applications are complete examples:
[examples/widgets/main.cpp](../../examples/widgets/main.cpp) and
[examples/quick/main.cpp](../../examples/quick/main.cpp).

## Step 3: switch it on

`listenFromEnvironment()` reads three environment variables:

| Variable | Example | Effect |
|----------|---------|--------|
| `SONDE_HTTP`  | `8765` or `127.0.0.1:8765` | Listen for HTTP on that port. The endpoint is `http://127.0.0.1:8765/mcp`. |
| `SONDE_LOCAL` | `myapp-mcp` | Listen on a local socket with that name. |
| `SONDE_TOKEN` | `s3cret` | Require `Authorization: Bearer s3cret` on HTTP requests. |

It returns `true` if at least one listener started.

```bash
SONDE_HTTP=8765 ./myapp
```

Every other variable Sonde reads is listed in
[Environment variables](reference.md#environment-variables).

**Coming from QtMcp (0.4 or earlier)?** Its variables started with `QTMCP_`,
and they are no longer read: use the `SONDE_` names. The
[changelog](../../CHANGELOG.md#upgrading-from-04) lists every renamed thing.

**Several checkouts.** To give each checkout, such as each git worktree, its
own socket and port from one setting, put `{instance}` in them:
`SONDE_LOCAL=myapp-mcp-{instance}`, `SONDE_HTTP={instance}`. See [Several
checkouts](agent-loop.md#several-checkouts). Like the rest of
`listenFromEnvironment()`, it is for development builds only.

**Threads.** By default Sonde answers on the thread that owns the `Server`,
so while that thread is blocked, clients get no answer. If yours can block
for long, see [WorkerThread mode](reference.md#if-the-main-thread-blocks-workerthread-mode).

You can also start listeners yourself, for example from command-line options:

```cpp
mcp.listenHttp(QHostAddress::LocalHost, 8765);   // port 0 picks a free port
mcp.listenLocal(QStringLiteral("myapp-mcp"));
qInfo() << "MCP at" << mcp.httpUrl();            // e.g. http://127.0.0.1:8765/mcp
```

Both functions return `false` and print a warning if they cannot listen, for
example because the port is taken or another running process already uses
the local socket name.

## Step 4: connect a client

### Claude Code over HTTP

```bash
SONDE_HTTP=8765 ./myapp &
claude mcp add --transport http myapp http://127.0.0.1:8765/mcp
```

### Any client over the local socket

Some clients only start servers as a child process and talk to them through
stdin and stdout ("stdio"). `sonde-bridge`, built with Sonde (where it is:
[Step 1](#step-1-add-sonde-to-your-build)), connects that pipe to your
application's local socket:

```bash
SONDE_LOCAL=myapp-mcp ./myapp &
claude mcp add myapp -- /path/to/sonde-bridge --reconnect myapp-mcp
```

`--reconnect` waits until the application is running, keeps running when it
exits, and reconnects when it is back, so starting the client first or
restarting the application doesn't break the connection. A client started
first gets an answer with no tools after 2 seconds, and the application's
tools when it is up. Requests sent
meanwhile wait up to 15 seconds (`--hold`), or, with `--wait-timeout` and no
`--hold`, for as long as the bridge waits, and are answered by the
application once it is there (design
[0121](../design/0121-requests-before-the-application.md)). Without it, the bridge exits when
the application does, which ends the client's connection; `--wait` alone
only waits for the first start (`--wait-timeout 30` for at most 30 seconds).
In a project set up for `sonde`, `sonde bridge` runs it on this checkout's
socket for you. See [agent-loop.md](agent-loop.md#3-choose-how-the-agent-connects)
for the details.

For a JSON configuration file (Claude Desktop and similar clients), the
equivalent entry is:

```json
{
  "mcpServers": {
    "myapp": { "command": "/path/to/sonde-bridge", "args": ["--reconnect", "myapp-mcp"] }
  }
}
```

### Letting a coding agent run the application itself

To have your coding agent build, restart and check the application on its
own, see [agent-loop.md](agent-loop.md). It covers the `sonde` command and
has templates for VS Code, CLion and your `CLAUDE.md` / `AGENTS.md`.

### An application in a Docker container

See [containers.md](containers.md). In short: run the bridge inside the
container with `docker exec`, so the agent gets a stdio connection, with no
ports or HTTP.

### Trying it by hand

At a terminal, the quickest way is `sonde`, a small client built with Sonde
that keeps a session between calls. It is at the top of your build directory
(`build/sonde`, or `sonde.exe` on Windows), or in `bin/` if you installed
Sonde. A coding agent should connect the tools as an MCP server instead, so
it sees their descriptions
([agent-loop.md](agent-loop.md#3-choose-how-the-agent-connects)).

```bash
export SONDE_URL=http://127.0.0.1:8765/mcp
build/sonde tools                                       # one line per tool
build/sonde describe layout_explain                     # its description and arguments
build/sonde layout_explain --help                       # the same
build/sonde window_screenshot                           # saves sonde-1.png, the next sonde-2.png
build/sonde input_click '{"object": "QPushButton[text=OK]"}'
```

[The walkthrough](../examples/invisible-overlay.md) uses it throughout.

- **Images** from a tool are saved as `sonde-N.png` (or `.jpg`), with N one
  more than the highest already there. In a project (a directory with
  `.sonde/`) they go to `.sonde/state/images/`, which git leaves out, and
  `sonde start` and `restart` empty it; outside a project, as in the example
  above, to the working directory. `--image-dir DIR` puts them in `DIR`, and
  `--image PATH` names the first image's file. The reply says where each one
  went ([0067](../design/0067-where-sonde-saves-images.md)).
- **Options** such as `--image` and `--url` may come before the command or
  after it: `sonde call window_screenshot '{}' --image shot.png`. So may `--local`,
  `--url` and `--docker` for every command that talks to an application, `sonde
  marks` and `sonde types` among them (design
  [0167](../design/0167-the-endpoint-options-after-every-command.md)); for `sonde run`,
  before the script's name. A word
  `sonde call` doesn't expect is an error. Its arguments are one JSON object;
  given `key=value` words instead, as in `sonde call input_click
  object=okButton`, the error gives the object to use:
  `sonde call input_click '{"object":"okButton"}'`. `--url` takes an `http://` URL
  only: `sonde` refuses `https://` rather than send the token in plain text.
- **`--json`** prints a result for a program to read: `sonde call TOOL --json`
  the structured content as it is, or, for a result without it such as a
  screenshot, `{"text": ..., "images": [the files]}`; `sonde tools --json`
  the tools as the server lists them, with their schemas.
- **Resources** the application offers, Sonde's `events://` ones and your
  own, are listed by `sonde resources`, with the templates after them, and
  read by `sonde read URI`: a template's URI with its variables filled in, such
  as `sonde read app://orders/1042`. Text is printed as it is; binary contents
  are saved as images are, with the extension of their type, and the reply
  says where. `--json` prints the lists, or what was read, as the server sent
  them ([0112](../design/0112-resources-from-the-command-line.md)).
- **The session** is kept between calls, one per server URL, in
  `$XDG_RUNTIME_DIR` (or `~/.cache/sonde`), so calls share it as an
  agent's would. `sonde session --reset` forgets it and starts a new one.

`man sonde` describes every command, and `man sonde-bridge` the bridge; bash
and zsh complete commands, options, tool names and resource URIs
([man pages and completions](reference.md#the-sonde-command-man-pages-and-completions)).

To check that the server is reachable, curl is useful: it shows the raw
protocol. Before MCP 2026-07-28, MCP over HTTP needs a session, so first send `initialize` and note
the `Mcp-Session-Id` header in the response:

```bash
curl -si -X POST http://127.0.0.1:8765/mcp \
  -H 'Content-Type: application/json' -H 'Accept: application/json, text/event-stream' \
  -d '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"curl","version":"1"}}}'
```

Then call a tool, passing that header:

```bash
curl -s -X POST http://127.0.0.1:8765/mcp \
  -H 'Content-Type: application/json' -H 'Accept: application/json, text/event-stream' \
  -H 'Mcp-Session-Id: <id from the first response>' \
  -d '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"window_list","arguments":{}}}'
```

The [MCP Inspector](https://github.com/modelcontextprotocol/inspector) can also
be used (not yet tested with Sonde): choose the "Streamable HTTP" transport and enter the URL.

## Without changing the application

On Linux and macOS, Sonde can start inside an application that doesn't embed
it, with no change to its code or its build (design
[0117](../design/0117-sonde-in-an-application-that-doesnt-embed-it.md)). The
system's loader puts `libsonde-inject` into the process; it starts a server
once the application object exists, with the widgets integration if the
application has Qt Widgets and the Qt Quick one if it has Qt QML. That is
early enough for `qml_binding` to see bindings in a QML engine that `main()`
creates.

With the [agent loop](agent-loop.md), add `"inject": true` to
`.sonde/config.json`, and `sonde start` does the rest. By hand, build Sonde
(`SONDE_BUILD_INJECT`, on by default, in a static build: with
`BUILD_SHARED_LIBS` it isn't built) and start the application with the
library and a place to listen:

```bash
LD_PRELOAD=/path/to/sonde/build/libsonde-inject.so SONDE_LOCAL=myapp ./myapp
```

On macOS the variable is `DYLD_INSERT_LIBRARIES`, and the library
`libsonde-inject.dylib`. The application says on standard error what
happened: "Sonde injected: listening (widgets)", or why not. `app_info` says
`"injected": true`.

Its limits:

- **The same Qt.** Sonde uses Qt's private API, so the library works only
  with the Qt it was built with. Build Sonde against the application's Qt; the
  library starts nothing, and says why, if the versions differ.
- **The standard tools only.** An application that embeds Sonde adds tools of
  its own, marks and checks; an injected server has the built-in ones.
- **Not in its children.** The library removes itself and the `SONDE_*`
  variables from the environment, so the programs the application starts
  run without it.
- **Not twice.** In an application that embeds Sonde already, the library
  starts nothing, and the application's own server listens where the
  variables say.
- **Not on Windows,** which has no such loader variable.
- **macOS's protections.** macOS ignores `DYLD_INSERT_LIBRARIES` for its own
  programs and for applications signed with the hardened runtime, unless
  they allow it. A local debug build is usually neither.

## The tour

To see what Sonde can do before adding it to your own application, ask your agent for
the tour. Build Sonde with its examples, start your agent in `examples/tour`, and say
"give me the tour". It follows [TOUR.md](../../examples/tour/TOUR.md) there: it starts a
small application built for it, offers eleven short chapters (what is on screen, driving
it, tables, what changed, layout, the log, QML, values over time, freezes and threads,
repro scripts, and a bug to find), and shows each one working in the window, with what to
look for in the answers. You choose the chapters, and can stop at any point.

An agent follows `TOUR.md` only when you ask for a tour; working in that folder on
anything else, it leaves the tour alone. [The tour's README](../../examples/tour/README.md)
says what is in the folder.

## Sending feedback

After a session in which your agent used Sonde, you can ask it for
feedback: "Write feedback on Sonde, following its feedback guide." The
[guide](feedback.md) gives it a fixed set of questions about that session,
and tells it to leave out your application's code, names and data unless
you agree, and to give the report to you. Read it, and send what you want
to share as an [issue](https://github.com/asgeir/sonde/issues). The `sonde`
skill points agents to the guide, only for when you ask; an agent never
brings it up on its own.

## Where next

- [The built-in tools](tools.md): which tool answers which question, object
  specs, waiting, events, and where the main thread was stuck.
- [QML windows and instruments](qml-windows.md): windows an agent writes
  inside the application, saved templates and trusting them, and the
  instruments that come with Sonde.
- [Repro scripts](repro-scripts.md): a bug report as a script that checks
  itself, run by `sonde run`, for tests and `git bisect run`.
- [Extending Sonde](extending.md): tools, resources and event sources of
  your own.
- [Reference](reference.md): environment variables, stability, security,
  troubleshooting and limitations.
- [The agent loop](agent-loop.md): letting an agent build, restart and check
  the application itself, with IDE templates.
