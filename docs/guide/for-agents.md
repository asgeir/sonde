# Adding Sonde to an application: for coding agents

You are a coding agent asked to add Sonde to a Qt application, so that you,
or another agent, can look inside it and drive it while it runs. This page
is the whole job, in order. [using.md](using.md) has the details behind each
step; read it only where this page sends you.

Sonde is an MCP server the application embeds. It needs Qt 6.8 or newer,
CMake 3.24 or newer and C++17.

An application that doesn't use Qt at all, such as a game engine or a plain server, still
runs Sonde, with Qt inside Sonde's own library: follow
[An application without Qt](#an-application-without-qt) in place of steps 1 and 2, then
steps 3 to 5.

## 1. Add it to the build

Fetch a pinned release in the application's CMake, behind an option, and link
the library that matches the application:

| The application uses | Link | Include |
|---|---|---|
| Qt Widgets | `Sonde::Widgets` | `<sonde/widgetsintegration.h>` |
| Qt Quick / QML | `Sonde::Quick` | `<sonde/quickintegration.h>` |
| QtGui only | `Sonde::Gui` | `<sonde/guitools.h>` |
| No GUI | `Sonde::Core` | `<sonde/server.h>` |

```cmake
option(MYAPP_ENABLE_MCP "Embed the Sonde debug server" OFF)
if(MYAPP_ENABLE_MCP)
    include(FetchContent)
    FetchContent_Declare(sonde
        GIT_REPOSITORY https://github.com/asgeir/sonde.git
        GIT_TAG        v1.33.0)      # pin a tag; never master
    FetchContent_MakeAvailable(sonde)
endif()

# ... add_executable(myapp ...)

if(MYAPP_ENABLE_MCP)
    target_link_libraries(myapp PRIVATE Sonde::Widgets)
    target_compile_definitions(myapp PRIVATE MYAPP_ENABLE_MCP)
endif()
```

Keep the fetch inside the `if()`. Outside it, a build without Sonde still
downloads Sonde and QuickJS (which `sonde run` uses) and compiles all of
Sonde, and a build machine without internet access fails when it configures.

Turn it on in the debug configuration the developer uses (a CMake preset,
or `-DMYAPP_ENABLE_MCP=ON`). Don't put the debug tools in a release build:
they let a client drive the application. A guard makes that a build error
rather than a rule to remember:

```cmake
if(MYAPP_ENABLE_MCP AND CMAKE_BUILD_TYPE MATCHES "^(Release|MinSizeRel|RelWithDebInfo)$")
    message(FATAL_ERROR "MYAPP_ENABLE_MCP is for debug builds only")
endif()
```

An MCP interface for users is a different job ([release.md](release.md)).

## 2. Start the server in `main()`

After the `QApplication`, before the event loop, kept alive until it ends:

```cpp
#ifdef MYAPP_ENABLE_MCP
#include <sonde/guitools.h>
#include <sonde/server.h>
#include <sonde/widgetsintegration.h>
#endif

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
#ifdef MYAPP_ENABLE_MCP
    Sonde::Server mcp;                    // outlives the event loop
    Sonde::installWidgetsIntegration();   // Qt Quick: installQuickIntegration(), before the QML engine
    Sonde::installStandardTools(mcp);
    // Qt Quick: also Sonde::installQmlTools(mcp), from <sonde/qmltools.h>, for qml_* and ui_*
    mcp.listenFromEnvironment();          // listens only if SONDE_HTTP or SONDE_LOCAL is set
#endif
    // ... the application's own start-up, unchanged
    return app.exec();
}
```

This is safe in every debug build: nothing listens until `SONDE_HTTP` (a
port) or `SONDE_LOCAL` (a socket name) is set.

For a Qt Quick application, also call `Sonde::installQmlTools(mcp)` (from
`<sonde/qmltools.h>`, in `Sonde::Quick`). It adds the tools that read and
change QML state (`qml_eval`, `qml_binding`) and open windows of the
agent's own (`ui_*`); `installStandardTools()` doesn't, because it can't
assume Qt Quick is linked.

Give the widgets you'll need to find an `objectName`
(`setObjectName("saveButton")`) where they have none; tools find objects by
it (`#saveButton`), and by class and text where there is none
([Object specs](tools.md#object-specs)).

### An application without Qt

[without-qt.md](without-qt.md#a-server-with-no-qt-sondeembedded) has the details of each
step.

1. **Build:** `find_package(Sonde REQUIRED COMPONENTS Embedded)`, or FetchContent as in
   step 1, behind the same option and guard, and link `Sonde::Embedded`. Its headers have
   no Qt types.
2. **Start it first** in `main()`, before anything else uses Qt:
   `Sonde::EmbeddedServer sonde("myapp", "1.0"); sonde.start();`, kept until `main()`
   returns. Give it instructions with `setInstructions()`: what the application is, its
   thread ports, and what spans its objects.
3. **Show the loop's state:** a `Sonde::ThreadPort` the loop pumps where its state is
   whole, with objects for what an agent will want to read, set and call. Choose them as
   [designing what a port shows](extending.md#designing-what-a-port-shows) says, and give
   each object, method and surface a `description`.
4. **If it draws its own window,** a `Sonde::Surface` for it, so the input and screenshot
   tools reach it; a space for the application's own units; and, for `sonde record` and
   "show me", `reportInput()` and a hand-over of its own
   ([without-qt.md](without-qt.md#input-for-a-window-you-draw-sondesurface)).

Then check it: `object_inspect` of each object says what it is for, and `window_list`
lists each surface with what its pixels are.

## 3. Describe the application to `sonde`

`sonde` is a program built with Sonde, at the top of the build directory
(`build/sonde`). It builds, starts and restarts the application for you,
and waits until it is ready. Building the application's own target doesn't
build it; build it once:

```bash
cmake --build build --target sonde-cli
```

Then create `.sonde/config.json` at the project's root:

```json
{
  "build": ["cmake", "--build", "build", "--target", "myapp"],
  "run": ["build/myapp"],
  "local": "myapp-mcp-{instance}",
  "http": "{instance}"
}
```

Use the build directory the project really uses. `{instance}` gives each
checkout its own socket and port. Then check it works:

```bash
build/sonde restart        # builds, starts, waits: "ready: local socket ..., http://127.0.0.1:.../mcp"
build/sonde tools          # the tools, one line each
build/sonde stop
```

## 4. Connect the agent

Add the application to `.mcp.json` at the project's root, through `sonde
bridge`, which keeps the connection across restarts:

```json
{
  "mcpServers": {
    "myapp": { "command": "build/sonde", "args": ["bridge"] }
  }
}
```

A client that takes a URL can use the `http` endpoint `sonde restart`
printed instead. Other set-ups: [agent-loop.md](agent-loop.md#3-choose-how-the-agent-connects);
an application in a container: [containers.md](containers.md).

### Calling the tools in this session

A client reads `.mcp.json` when it starts, so the tools appear in your next
session, not this one. Until then, call them through `sonde`. First run

```bash
build/sonde describe
```

It prints what the server tells every client when it connects (how to name
objects, how to wait for the application, how to check a result), then
every tool with its arguments. A call takes its arguments as one JSON
object:

```bash
build/sonde input_text '{"object": "#nameEdit", "text": "Ada"}'
build/sonde input_click '{"object": "#saveButton"}'
build/sonde event_wait '{"contains": "Saved", "sinceSequence": 0, "timeoutMs": 2000}'
```

A tool that returns data prints its message first, then its fields as JSON;
`build/sonde call event_wait '{...}' --json` prints the whole result as one
line of JSON, for a script.

An argument the tool doesn't have is refused, with the list of the ones it
has. Name the object you mean: `input_text` without `object` types into
whatever has focus.

## 5. Tell the next agent how to use it

Two parts. Paste [templates/agent-instructions.md](../../templates/agent-instructions.md)
into the project's `CLAUDE.md` or `AGENTS.md`, with the paths and names
changed: a few lines that say where `sonde` is, what the MCP tools are
called, to restart with `build/sonde restart` after each change, and to
check work in the running application before saying it works.

Then install the `sonde` skill, which says how: which tools answer which
questions, how to check a change, and what to do when a call doesn't return
([design 0088](../design/0088-a-skill-for-checking-work.md)). An agent keeps
only its name and description in context, and reads the rest when it needs
it. The description says when: before the first call to a Sonde tool, and
before saying a change works, even when a screenshot seems to show it. The
template above says so too, because in a field test no agent loaded the skill
on its description alone
([design 0096](../design/0096-guidance-that-reaches-the-agent.md)). The
screenshot is named because agents that never called a Sonde tool took one as
enough to call a fix done
([design 0098](../design/0098-checking-through-sonde.md)). Beside `SKILL.md`, in
`references/`, are sections of these guides that the skill points to for what it
doesn't cover itself, such as input that doesn't land or a call that isn't answered,
for the agent to read only when needed
([design 0123](../design/0123-guidance-agents-reach.md)). In Claude Code, either of:

```bash
mkdir -p .claude/skills && cp -R build/_deps/sonde-src/templates/skills/sonde .claude/skills/
```

which copies it from the Sonde that FetchContent fetched (from an installed
package, `<prefix>/share/sonde/templates/skills/sonde`) into the project, to
commit with it, at the version of the `sonde` you build; or, for yourself,
from this repository's plugin marketplace:

```bash
claude plugin marketplace add asgeir/sonde
```

```bash
claude plugin install sonde@sonde
```

which follows Sonde's `master`, so it may describe tools newer than the
Sonde you build. Other agents that read Agent Skills take the same folder in
their own skills directory. The server also sends a short guide to every
client when it connects.

An application that shows its own objects through a thread port has what the `sonde`
skill doesn't know: which object answers which question. Give it a skill of its own,
beside `sonde`, with a table from what an agent wants ("where a character is", "step the
world") to the object, method or surface that gives it, and the traps. Keep the table
true with a check that fails when an object the code shows isn't in it.

## Check your work

- `build/sonde restart` prints `ready:`.
- `build/sonde app_info` names the application.
- `build/sonde window_screenshot` saves `.sonde/state/images/sonde-1.png`,
  and says where; open it.
- The release build still builds, without Sonde in it.

## Where to read more

*For people reading this page:* to see what Sonde can do, ask your agent for the tour in
[examples/tour](../../examples/tour/README.md). It is for when a person asks for it; an
agent adding Sonde to an application doesn't offer it.

On the website, [llms-full.txt](https://asgeir.github.io/sonde/llms-full.txt)
has all of the user guides in one Markdown file, most needed first, for when
you can fetch only one page.

- [tools.md](tools.md): every tool, which answers which question, object
  specs, events; [qml-windows.md](qml-windows.md): windows of your own and
  Sonde's instruments; [reference.md](reference.md): environment variables,
  security, stability.
- [extending.md](extending.md): tools and event sources of the
  application's own.
- [agent-loop.md](agent-loop.md): IDE templates (VS Code, CLion), several
  checkouts, what goes wrong.
- [Repro scripts](repro-scripts.md): a bug report as a
  script that checks itself, for `git bisect run`.
