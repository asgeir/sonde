# 0117: Sonde in an application that doesn't embed it

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Implemented in** | "Start Sonde in an application that doesn't embed it (0117)" (2026-12-15) |
| **Created** | 2026-12-15 |
| **Updated** | 2026-12-16 |
| **Related** | [0030](0030-sonde-command-in-cpp.md) (`sonde start`), [0081](0081-tool-profiles.md) (profiles) |

## Summary

Today an application gets Sonde by linking it and creating a server in its own code. This
document proposes a second way, with no change to the application: `libsonde-inject`, a
library that the system's dynamic loader puts into the process before it starts
(`LD_PRELOAD` on Linux, `DYLD_INSERT_LIBRARIES` on macOS). When the application creates
its `QCoreApplication`, the library installs the integrations the process can use and,
once the event loop runs, starts a server that listens as `SONDE_LOCAL` and `SONDE_HTTP`
say. `sonde start` does it for an application whose `.sonde/config.json` says
`"inject": true`.

## Motivation

An agent asked to use Sonde on a project wrote such a library itself rather than change
the project's code (2026-12-15), which says something: editing `main()` is the step that
stops people trying Sonde. The cases it serves:

- **Trying Sonde** on an application before deciding to embed it.
- **An application one may not change:** a customer's build, a certified one, a
  third-party Qt program, an old release being compared with a new one.
- **An agent working on a project** whose maintainer hasn't added Sonde yet.

The agent's library worked, but showed what a robust one has to handle:
- Child processes inherit `LD_PRELOAD`, so every Qt program the application starts would
  start a server too, on the same port or socket name.
- Sonde uses Qt's private API, which is only stable within one Qt build: a library built
  against another Qt may fail to load, or load and misbehave.
- Its server was never destroyed, so `SONDE_LOCAL`'s socket outlived the process.
- It installed the widgets integration whatever the application was.
- Started from the event loop, the Quick integration comes after a QML application's
  engine, which `main()` creates before `exec()`: `qml_binding` then sees nothing.

Goals:
- Sonde in an unchanged Qt 6.8+ application on Linux and macOS, with the standard tools
  and the integrations its process has.
- Only the process it was meant for: never its children.
- A clear message, and no server, when it can't work (another Qt, Sonde already in the
  process); never a crash.

Non-goals:
- **Windows,** in this version. It has no loader variable; injecting needs a process
  started suspended and a remote `LoadLibrary`. A later design, if asked for.
- **Attaching to a running process** (through a debugger, as GammaRay can): starting the
  application is enough for the cases above.
- **Applications' own tools.** An injected server has Sonde's tools only.
- **Signed macOS applications** that the system won't inject into (see "Open questions").

## Prior art

### The MCP specification

Checked against the 2026-07-28 revision and the SEP survey
([mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)):

- **Transports** ([stdio](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/stdio),
  Streamable HTTP): the client launches a server as a subprocess, or connects to one.
  How a server comes to be inside another program is outside MCP: the injected server
  speaks MCP exactly as an embedded one does. *Not applicable.*
- No SEP in the survey covers servers inside other processes.

### Other prior art

- **GammaRay** ([KDAB/GammaRay](https://github.com/KDAB/GammaRay), `launcher/core/injector/`),
  the Qt inspector. Read for ideas only: it is GPL, and none of its code is used.
  - Its *preload* injector sets `LD_PRELOAD` or `DYLD_INSERT_LIBRARIES`, and a variable
    that has the probe unset them, so children don't inherit it. On Linux it puts an
    ASan runtime the program needs before the probe. *Used:* D1, D5.
  - Its probe starts from Qt's startup hook (`qtHookData[QHooks::Startup]`) and creates
    itself with a queued call on the application's thread. *Used,* by Qt's public
    `Q_COREAPP_STARTUP_FUNCTION` instead of the private hook table: D2.
  - It builds one probe per Qt version and compiler, and detects which one a program
    needs. *Not used* for now: D4.
  - Its *style* injector loads the probe as a widget style plugin (`-style`), which works
    everywhere but only in widgets applications, and replaces their style. *Not
    suitable.*
  - Its *windll* and debugger injectors: Windows and attaching. *Watched,* for the
    non-goals.
- **The agent's library** (above): the starting point, and its pitfalls the motivation.
- **Qt's `Q_COREAPP_STARTUP_FUNCTION`**: Sonde already uses it
  (`src/core/threadport.cpp`) to learn that Qt has started.

## Decisions

### D1. How the library gets into the process

- **A (recommended): the loader's variables:** `LD_PRELOAD` on Linux,
  `DYLD_INSERT_LIBRARIES` on macOS, set by whoever starts the application (`sonde start`,
  or a person, D6). Simple, public, and the same mechanism on both systems.
- B: a Qt plugin the application loads anyway (a style or platform plugin through
  `QT_PLUGIN_PATH`). Portable to Windows, but a style plugin works only in widgets
  applications and replaces their style, and a platform plugin replaces the platform.
- C: a debugger that loads it into a running process. Needs gdb or lldb and
  `ptrace` permission; for "attaching", a non-goal.

*Decided (2026-12-15):* A, as recommended.

### D2. When it starts

- **A (recommended): all of it from `Q_COREAPP_STARTUP_FUNCTION`,** while `main()` is
  still on the line that creates the application object: install the integrations (D3),
  create the server as a child of the application object, install the standard tools
  and listen. That is before the first QML engine, which the Quick integration needs,
  and before the application starts threads of its own, which `installStandardTools()`
  needs ([using.md](../guide/using.md#step-2-create-the-server-in-your-code)). The
  server is destroyed with the application, which closes its socket.
- B: the integrations from the startup function, the server from a queued call once the
  event loop runs. A server only once events flow; but by then `main()` may have started
  threads.
- C: everything from a queued call, as the agent's library did. Simplest, but
  `qml_binding` sees no engine created before `exec()`, which is most of them.

A spike (a library preloaded into the demos, Qt 6.12 on macOS) checked what A assumes:
the startup function ran with the application object complete, `QApplication` in the
widgets demo and `QGuiApplication` in the Quick one, its screen known, before `main()`
went on to create its engine. Qt 6.8, the oldest Sonde supports, on Linux is checked in
implementation.

*Decided (2026-12-15):* A, as recommended.

### D3. Which integrations

- **A (recommended): those whose Qt module the process has already loaded.**
  `libsonde-inject` links only Sonde's core and GUI tools. Its widgets and Quick parts are
  two small libraries of their own, loaded only if `QtWidgets` or `QtQuick` is already in
  the process (`dlopen` with `RTLD_NOLOAD` tells, without loading it). An application
  with both, a `QQuickWidget` one, gets both.
- B: link everything and install both. Loads `QtWidgets` and `QtQuick` into
  applications that don't use them, which may not even have them installed.
- C: a variable names them (`SONDE_INJECT=widgets,quick`). Leaves the choice to the
  person, who has to know.

*Decided (2026-12-15):* A, as recommended.

### D4. Matching the application's Qt

- **A (recommended): build the library with Sonde, against the application's Qt, and
  check at start.** If `qVersion()` isn't the version the library was built with, it
  prints why on standard error and starts nothing. That fits the agent-loop case: Sonde
  built in the same tree as the application.
- B: one library per Qt version, chosen by what the application loads, as GammaRay does.
  What a packaged Sonde would need; a later design, if packages ask for it.

*Decided (2026-12-15):* A, as recommended.

### D5. Only the process it was meant for

- **A (recommended): the library forgets how it got in.** At its first step it removes
  `LD_PRELOAD` or `DYLD_INSERT_LIBRARIES` (only its own entry, keeping others, such as an
  ASan runtime) and `SONDE_LOCAL`, `SONDE_HTTP` and `SONDE_TOKEN` from the process's
  environment, having read them. Children start without it; and an application that
  embeds Sonde itself finds nothing to listen on, so only one server listens (the
  injected one, which said so on standard error).
- B: leave the environment as it is. Every Qt child starts a server and fights for the
  name.

*Decided (2026-12-15):* A, as recommended.

### D6. How it is asked for

- **A (recommended): `"inject": true` in `.sonde/config.json`,** which `sonde start` and
  `sonde restart` turn into the loader variable, with the library found next to `sonde`
  (or `"inject": "path"`). The agent loop then works unchanged. The guide also gives the
  line to do it by hand: `LD_PRELOAD=…/libsonde-inject.so SONDE_LOCAL=myapp ./myapp`.
- B: a new command, `sonde inject PROGRAM ARGS`. A second way to start an application,
  without the project's build, logs and restarts.
- C: only by hand. Every user writes the same platform-specific line.

*Decided (2026-12-15):* A, as recommended.

## Design

**The library.** `libsonde-inject` (`Sonde::Inject`, built when `SONDE_BUILD_INJECT` is on
and the system is Linux or macOS), with `libsonde-inject-widgets` and
`libsonde-inject-quick`. Nothing in it is public API: no header.

**In the process,** at `Q_COREAPP_STARTUP_FUNCTION` (D2):
1. Read `SONDE_LOCAL`, `SONDE_HTTP`, `SONDE_TOKEN` and `SONDE_PROFILE`, then remove them
   and its own loader entry from the environment (D5).
2. If `qVersion()` isn't the version built against, print why and stop (D4).
3. Load the widgets and Quick parts whose Qt modules are present, and install their
   integrations (D3).
4. Create a `Sonde::Server` as a child of the application object,
   `installStandardTools()`, and listen as the saved variables say.

Standard error gets one line: "Sonde injected: listening on …", or why not.

**`sonde start`.** With `"inject"` set, it adds the loader variable to the application's
environment, as it adds `SONDE_LOCAL` now. `sonde status` says the server was injected
(from `app_info`, which gains `"injected": true`).

**Guides.** A section in using.md, "Without changing the application", with its limits;
the agent-loop guide's configuration table gains `inject`.

## Alternatives considered

- **Ship the agent's version as an example** in `examples/`. Quick, but it would carry
  the pitfalls above into every copy.
- **A Qt plugin everywhere** (D1's B): rejected for what it replaces.

## Implementation notes

"Start Sonde in an application that doesn't embed it (0117)" (2026-12-15):

- **An application that embeds Sonde already,** a case the design missed. D5 said such an
  application would find nothing to listen on. That holds only if it listens from the
  variables; our widgets demo listens on fixed endpoints when they are unset. Worse, on
  macOS the mere presence of the second copy crashed it: the loader merged the two copies'
  template code (Qt's slot wrappers, which are weak symbols), so the demo's own
  `FocusEventSource` slot was checked against the injected copy's type, and Qt's
  assertion stopped it. *Decided (2026-12-15):* one Sonde per process. The library and
  Sonde's libraries are built with inline symbols hidden (`VISIBILITY_INLINES_HIDDEN`),
  so loading it can't merge anything; and when the process has Sonde already (a shared
  Sonde library loaded, or `Sonde::Server`'s constructor in the main program), it starts
  nothing, says so, and leaves the `SONDE_*` variables for the application's own server,
  which then listens where `sonde start` asked. With inline symbols hidden, two copies
  ran side by side on macOS, each answering.
- **Finding Sonde in a Linux executable.** A Linux executable exports no symbols unless
  linked with `-rdynamic`, so the constructor's symbol, which finds Sonde in a macOS
  one, isn't there; in the GCC container both servers started, and the second copy's
  stack sampling found the signal taken. *Decided (2026-12-15):* `server.cpp` puts an
  ELF note (owner "Sonde", type 1, a few bytes) in every program that creates a server,
  and the library looks for it in the main program's loaded headers. It survives
  stripping and `--gc-sections`, and needs no file reading.
- **Parts have tools too.** The Qt Quick part registers `qml_eval`, `qml_binding` and the
  QML window tools once the server exists, as an embedding application's
  `installQmlTools()` does; so a part exports `sondeInjectTools(Server &)` besides
  `sondeInjectIntegration()`.
- **Qt QML counts as Qt Quick.** A QML application may load Qt Quick only with its first
  `import QtQuick`, after the startup function; Qt QML is loaded by then.
- **D2 held:** in a QML application whose engine `main()` creates, `qml_binding` reports
  a property bound, which needs the integration installed before that engine.
- **Where `sonde` finds it:** beside itself in a build directory, or in the library
  directory of an installed prefix, where the install rules put the three libraries.
  `sonde status` asks `app_info` over the local socket whether the server was injected.
- **The macOS question** stays a sentence in the guide: no detection.

"Fix what the 1.17.0 review found" (2026-12-16):

- **Static builds only** (Decided 2026-12-16). Linked to a shared `libSondeCore`, the
  library loaded it itself, took it for the application's own Sonde, and stepped aside
  every time. It isn't built with `BUILD_SHARED_LIBS`, and configure says why. Telling the
  application's Sonde from the library's own needs which objects depend on
  `libSondeCore` (`DT_NEEDED`, `LC_LOAD_DYLIB`): a later design, if a shared build needs
  it.
- **macOS separates entries with ':' only:** the library split them at spaces too, and
  left half of a path with a space in it behind for the application's children.
- **`sonde start` refuses a path the loader can't name,** with ':' in it, or on Linux a
  space, and an empty `"inject"`.
- **Known issues,** in the changelog: on Linux the library's exported copy of Sonde
  takes the place of an application's shared one before it can step aside, and it doesn't
  see a Sonde inside the application's own libraries.

## Open questions

- **macOS's protections.** `DYLD_INSERT_LIBRARIES` is ignored for system binaries and for
  applications signed with the hardened runtime unless they allow it. A local debug build
  is usually neither; a notarised release usually both. Whether to say only that, or
  detect it and say so: settled in implementation.

## References

- `src/core/threadport.cpp`: Sonde's own startup function.
- `tools/cli/`: `sonde start` and the project configuration.
- `docs/guide/using.md`, `docs/guide/agent-loop.md`: where it is explained.
