# Letting an agent run, restart and check your application

An AI coding agent that can only edit code has to ask you whether its change
worked. With Sonde it can look for itself, but only if it can also **build,
start and restart** the application, and reconnect each time. This guide sets
that up, with templates for VS Code and CLion.

**Audience:** application developers who use an AI coding agent (Claude Code
or similar) on a Qt application that already embeds Sonde in debug builds.
Read [using.md](using.md) first.

- [The loop](#the-loop)
- [Two ways to run the application](#two-ways-to-run-the-application)
- [Set up once](#set-up-once)
- [VS Code](#vs-code)
- [CLion](#clion)
- [What a session looks like](#what-a-session-looks-like)
- [Several checkouts](#several-checkouts)
- [Things that go wrong](#things-that-go-wrong)
- [What is tested](#what-is-tested)
- [Upgrading from an older set-up](#upgrading-from-an-older-set-up)

## The loop

What we want the agent to be able to do on its own, as often as it needs:

1. Build the application, and read the errors if the build fails.
2. Start it, replacing the copy it started last time, and wait until Sonde
   is listening.
3. Reproduce the problem with the tools, or exercise the new feature.
4. Change the code, then go back to step 1.
5. Stop when the problem no longer reproduces, and say what it checked.

Steps 1, 2 and 4 are where agents usually get stuck. They start the
application in the foreground and block. They start a second copy while the
first still runs. They lose their connection on every restart. Or they never
notice that the build failed. `sonde` deals with all of that.

`sonde` is a small program, built with Sonde, with QtCore and QtNetwork
only. It is at the top of your build directory: `build/sonde`, or
`build/sonde.exe` on Windows. The paths below use `build/`; use your own
build directory instead (CLion's default is `cmake-build-debug/`). If you
[installed Sonde](using.md#step-1-add-sonde-to-your-build), it is in the
install's `bin/`, with `sonde-bridge`.

## Two ways to run the application

**A. The agent runs it** with `sonde`. This is what you want for the
agent's own fix-and-check loop. It can restart the application as often as
it likes, without asking you.

**B. You run it** from your IDE, often in the debugger, and the agent connects
to that copy. This is what you want when *you* hit a bug and want help. The
agent can investigate, but it must not restart your copy. It asks you to
relaunch instead.

Both use the same socket name and port, so the agent's connection settings
work for either. Only one copy can listen at a time:
- the IDE templates below stop the agent's copy before you launch yours;
- `sonde` refuses to start while another copy is listening.

Another checkout, such as a second git worktree with an agent of its own,
gets a socket and port of its own: see [Several checkouts](#several-checkouts).

## Set up once

Set up before 0.8? See [Upgrading from an older set-up](#upgrading-from-an-older-set-up).

### 1. Make debug builds listen when asked

The application must start Sonde from the environment, as in
[using.md, step 3](using.md#step-3-switch-it-on):

```cpp
Sonde::Server mcp;
Sonde::installWidgetsIntegration();
Sonde::installStandardTools(mcp);
mcp.listenFromEnvironment();   // SONDE_LOCAL / SONDE_HTTP
```

Nothing listens unless those variables are set, so this is safe to leave in
every debug build.

### 2. Describe the application to `sonde`

Copy [templates/sonde-config.json](../../templates/sonde-config.json) to
`.sonde/config.json` at the root of your project, and edit it:

```json
{
  "build": ["cmake", "--build", "build", "--target", "myapp"],
  "run": ["build/myapp"],
  "env": {},
  "local": "myapp-mcp-{instance}",
  "http": "{instance}",
  "readyTimeout": 30
}
```

| Key | Meaning |
|-----|---------|
| `build` | Command that builds the application. Optional. Use the build directory your IDE uses: CLion's default is `cmake-build-debug`, VS Code's CMake Tools uses `build`. |
| `run` | The program and its arguments. Paths are relative to the project's root, the directory that holds `.sonde/`. On Windows the program may leave out `.exe`, so one configuration serves every platform. |
| `env` | Extra environment variables, e.g. `QT_LOGGING_RULES`, or `QT_QPA_PLATFORM: offscreen` to keep windows off your screen. |
| `local` | Local socket name; sets `SONDE_LOCAL`. `{instance}` in it is this checkout's instance key (see [Several checkouts](#several-checkouts)). |
| `http` | Port; sets `SONDE_HTTP` (localhost only). `"{instance}"` is a port chosen by the instance key, from 28600 to 29599, or the next free one; `"{instance:9000-9099}"` picks from another range. |
| `executable` | The application's path, if `run` starts a wrapper script rather than the application. Optional. Not needed for an `.app` bundle: `sonde` runs the binary inside it. |
| `bridge` | A `sonde-bridge` program for `sonde bridge` to run. Optional: by default, `sonde bridge` runs the same bridge in its own process. |
| `readyTimeout` | Seconds to wait for the listeners, 0 to 86400 (default 30). |
| `inject` | `true` to start Sonde inside an application that doesn't embed it, with `libsonde-inject` (Linux and macOS; [without changing the application](using.md#without-changing-the-application)), or the library's path. Optional. `sonde status` says whether it was injected. |

Add `.sonde/state/` and `.sonde/local.json` to your `.gitignore`. The
directory holds the process id, the logs and `endpoint.json`; `sonde` refuses
one that is a link, since it writes and deletes there. The file is
optional and holds this machine's settings: its keys replace those of
`.sonde/config.json`, and its `env` adds to the shared one. Use it for what
differs per machine, such as `QT_QPA_PLATFORM` or another port range. A copy
started from the IDE doesn't read it.

Then try it. Building your application's target doesn't build `sonde`, so
build it once (building everything does too):

```bash
cmake --build build --target sonde-cli
build/sonde restart
```

```
built in 4.2 s
started pid 63104
ready: local socket myapp-mcp-amber-falcon-tide, http://127.0.0.1:9318/mcp
```

To start it once with arguments of its own, give them after `--`: they go
after `run`'s, for that start only (design
[0175](../design/0175-arguments-for-sonde-start.md)). `sonde start` says what
it started, and `sonde status` says it too while that copy runs:

```bash
build/sonde start --no-build -- --scene demo --paused
```

```
started pid 63117: build/myapp --scene demo --paused
ready: local socket myapp-mcp-amber-falcon-tide, http://127.0.0.1:9318/mcp
```

`restart` takes them the same way. Nothing is remembered: a `start` or
`restart` without them runs `run` as it is. A word before `--` is
`sonde`'s, so a mistyped option fails instead of reaching the application.

The other commands are `stop`, `sonde status` (whether it is running, its
process id and endpoints, who holds the local socket name, and whether it waits for an answer in a modal window), `log -n 100`, `endpoint` (this checkout's
endpoints, with no application needed) and `bridge` (step 3). On Windows,
`sonde start` sets `QT_FORCE_STDERR_LOGGING=1` for the application, unless
the configuration sets it, so Qt's messages reach `sonde log` even though
the application has no console window.

The application's output reaches `.sonde/state/app.log` through a small
process of `sonde`'s own, the relay (`sonde __relay` in a process list), so
the application never waits on a slow disk to log a line: from an IDE or a
terminal it wouldn't, and Sonde would report the wait as a freeze of the
application's
([design 0128](../design/0128-the-application-log-without-waiting-on-the-disk.md)).
The relay exits once the application does, after writing its last lines,
and `stop` waits up to a second for it. It ignores `SIGTERM`, `SIGINT` and
`SIGHUP`, since the application's next line would end it once the relay is
gone: leave it to stop by itself, and don't `kill -9` it while the
application runs.

`sonde` only
ever stops the process it started itself. It records the process's start
time next to its id, so an id that the system later gives to another process
(after a crash or a reboot) is never mistaken for the application. Output is kept
short for agents. The end of the build or application output is printed only
when something fails, and the exit status says what happened:
- 0: success;
- 1: the application didn't start or become ready;
- 2: the build failed;
- 3: the configuration is wrong.

### 3. Choose how the agent connects

There are two ways. Use the bridge unless the agent can't add an MCP server.
Both survive restarts.

**As an MCP server through `sonde-bridge --reconnect` (recommended).** The
tools appear among the agent's own tools, with their descriptions and
argument schemas. That matters more than it seems: an agent picks the tools
it can see. With `sonde`, it only learns what there is if it runs
`sonde describe` and reads the output. Without that, it tends to stick to
the few tools it already knows, and to ask you to check by hand what a tool
could have checked. The bridge also needs no HTTP. Put this in
`.mcp.json`:

```json
{
  "mcpServers": {
    "myapp": {
      "command": "build/sonde",
      "args": ["bridge"]
    }
  }
}
```

`sonde bridge` runs the bridge, as `sonde-bridge --reconnect` would, on
this checkout's socket name, from `.sonde/config.json`, so the same
`.mcp.json` works in every checkout. (With a fixed name, you can run the bridge directly instead:
`"command"` the path of `sonde-bridge`
([where it is built](using.md#step-1-add-sonde-to-your-build)), and
`"args": ["--reconnect", "myapp-mcp"]`. `sonde --local myapp-mcp bridge` does the
same with no project.)

For an application with no windows of its own, such as a daemon, make the
`"args"` `["view"]`: `sonde view` relays in the same way, and adds `ui_open` and the other
window tools, whose windows open in a viewer of its own
([watching a daemon](without-qt.md#watching-a-daemon-sonde-view)).

Claude Code reads `.mcp.json` when a session starts, from the folder it
starts in. A worktree on a branch that doesn't have the file yet has no
`myapp` tools until it is merged in; `sonde` works there meanwhile.

`--reconnect` keeps the bridge running when the application exits, so the
agent's MCP connection survives restarts:

- **A request the application didn't get to answer** gets a JSON-RPC error
  saying the application closed the connection. The agent sees that and
  tries again. If the application crashed, the error says so, and where
  ([the application crashed](#the-application-crashed)).
- **Requests sent while the application is away** are held for up to 15
  seconds (`--hold SECONDS` to change it), then answered with an error saying
  the application isn't running. So a call made just after `sonde
  restart` simply waits until the new copy is up. The same holds before
  the application first starts, once the bridge has answered `initialize`
  itself; there, `--wait-timeout` without `--hold` holds a call for as long
  as the bridge waits (design
  [0121](../design/0121-requests-before-the-application.md)).
- **When the application is back,** the bridge connects again. It replays
  the client's `initialize`, `notifications/initialized`, log level and
  resource subscriptions, and swallows the answers, so the new copy has a
  session as if nothing happened. It then sends `tools/list_changed` and
  `resources/list_changed`, since a rebuild may have changed the tools.

Without `--reconnect` (just `--wait`), the bridge exits when the application
does, and someone has to reconnect the MCP server (in Claude Code, `/mcp`).
Agents usually can't do that themselves.

**If the agent starts first,** as it usually does in an agent loop, the
application isn't there to answer the client's `initialize`. A client
waits only so long for that answer: Claude Code then marks the server
failed, and doesn't try again by itself. So a bridge that waits (`--wait`,
`--reconnect`, `sonde bridge`) gives the application 2 seconds
(`--answer-after SECONDS` to change it), then answers `initialize` itself
(design [0038](../design/0038-bridge-before-the-application.md)):

- with no tools, and instructions saying what Sonde is for, that the
  application isn't running yet, and to load the `sonde` skill if it is
  installed;
- a tool call gets an error saying the application isn't running yet;
- when the application starts, the bridge sets it up as after a restart
  (above) and sends `tools/list_changed`. The client fetches the list, and
  the application's tools are there, on the same connection.

**If the application is stopped in a debugger** when the agent starts, its
socket accepts the connection but nothing answers. After 5 s, a bridge that
waits answers `initialize` itself in the same way, and its instructions say
which process holds the socket and that it may be stopped in a debugger. A
tool call gets that as an error at once, rather than waiting for the
breakpoint. When you continue the application, the bridge sends
`tools/list_changed`, and the agent has its tools without reconnecting
(design [0129](../design/0129-an-application-stopped-in-a-debugger.md)). A
bridge that doesn't wait answers `initialize` with the error.

The client reads a server's instructions only when it connects, so it
never gets the application's own that way. Instead, the bridge adds them to
the first tool result, once, after the tool's own text. It skips a result
with `structuredContent`, since a client may show the model only that (design
[0096](../design/0096-guidance-that-reaches-the-agent.md)). If the
application restarts with different instructions, the next tool result
gives the new ones. `sonde describe` prints them too.

**From its shell with `sonde`,** for agents that can't add an MCP
server, or whose MCP client refuses it. The agent runs
`sonde` like any other command:

```bash
build/sonde input_click '{"object": "saveButton"}'
```

It finds the application by itself: `sonde start` writes this checkout's
endpoints to `.sonde/state/endpoint.json`, and every later `sonde` call
reads the one in its project: the project `--config` names, or the nearest
`.sonde/config.json` here or above. It uses the file's URL, or, for a project
whose configuration names only `"local"`, its socket; either way it checks
that the copy there is this checkout's build
([0109](../design/0109-a-project-with-only-a-socket.md)). `SONDE_URL` or
`--url`, and `SONDE_LOCAL` or `--local`, take precedence. When nothing listens at
a socket `SONDE_LOCAL` names, `sonde` says that the name came from it, and, in a
project, that unsetting it reaches the application `sonde start` started there.
`sonde` refuses a file that names a URL on another machine, or (on Linux
and macOS) one another user owns: `sonde` writes neither, and `SONDE_TOKEN`
goes to that URL ([0069](../design/0069-trusting-the-endpoint-file.md)).
Delete the file, or give `--url`.

- It survives restarts: when the application restarts, `sonde`
  notices the old session is gone and starts a new one.
- It needs nothing in the agent's MCP configuration.
- It uses HTTP on localhost. That is the agent's *shell* making the request,
  so it works even with agents whose MCP client refuses HTTP servers.

If the application listens only on its local socket, give `sonde` the
socket instead: `--local NAME`, or `SONDE_LOCAL` in the environment (used
when neither `--url` nor `SONDE_URL` is). For an application in a
container, `--docker CONTAINER [SOCKET]` runs `sonde-bridge` in it, as
[containers.md](containers.md#from-the-agents-shell-with-sonde) describes.
Add `--wait SECONDS` to wait for the application to be there. These go
before the command:

```bash
build/sonde --local myapp-mcp --wait 10 app_info
```

Over a socket, each command is a session of its own: nothing is
remembered between commands, as it is over HTTP.

When `sonde` finds no server, with no `--url`, `SONDE_URL`, `SONDE_LOCAL`
or project to go by, as in a second shell in the application's container
that didn't inherit `SONDE_LOCAL`, it says where it looked and names the
local sockets Sonde listens on in this user's temporary directory, each
with the process that holds it, and the `--local` that reaches it. A
project command such as `sonde status` names them too when there is no
`.sonde/config.json`. Sonde's server marks its socket with a small record
beside it, `NAME.sonde`, holding its process id, so other programs'
sockets aren't named; a record a crashed copy left is ignored
([0136](../design/0136-pointing-to-the-local-socket.md)). Windows, where
a socket is a named pipe, has no such list.

With nothing to go by, `sonde` calls the default,
`http://127.0.0.1:8765/mcp`, and whatever application answers there may not be
yours: on a machine where several agents each run one, the first to start on
that port has it. So when `sonde` starts a session there, it names the
application on standard error, from its `app_info`, and then does what it was
asked:

```text
sonde: nothing configured here, so the default http://127.0.0.1:8765/mcp: /home/me/app/build/myapp (pid 4242)
```

It says so once a session; a different application on the port starts a new
session, and is named in turn. An application without `app_info` is named as
one. Standard output is as before
([0197](../design/0197-naming-the-application-on-the-default-port.md)).

Either route works for both ways of running the application. You can set up
both: the template in the next step tells the agent to use the MCP tools and
to fall back on `sonde` only when they aren't connected.

### 4. Tell the agent

Paste [templates/agent-instructions.md](../../templates/agent-instructions.md)
into your project's `CLAUDE.md` or `AGENTS.md`, adjusting paths and names, and
install the `sonde` skill ([for agents, step 5](for-agents.md#5-tell-the-next-agent-how-to-use-it)).
The pasted lines say where `sonde` is and to check work in the running
application; the skill tells the agent:
- how to restart the application, talk to it and read its log;
- how to check a change: reproduce first, then repeat the same steps after
  the fix, and check state and signals, not just screenshots;
- not to touch a copy you are running in the debugger.

Agents follow concrete instructions like these much more reliably than
general advice.

## VS Code

Copy [templates/vscode/](../../templates/vscode/) into your project's
`.vscode/` folder, merging with any files already there.

- **tasks.json** adds three tasks, run with *Terminal → Run Task*:
  - *Sonde: restart app for agent*;
  - *Sonde: stop app for agent*;
  - *Sonde: show app log*.

  The restart task's build errors appear in the Problems panel.
- **launch.json** adds two debug configurations that start your application
  with `SONDE_LOCAL` and `SONDE_HTTP` set:
  - one for the C/C++ extension (`cppdbg`);
  - one for CodeLLDB (`lldb`).

  Both run *Sonde: stop app for agent* first, so your copy can take the
  socket name. The program comes from the CMake Tools extension
  (`${command:cmake.launchTargetPath}`); without that extension, put the
  path in instead.

Change `build/` (where `sonde` is) and `myapp-mcp` to match your project.
With the CMake Tools extension, `${command:cmake.buildDirectory}/sonde`
follows its build directory setting. The `{instance}` placeholders stay: they
give each checkout the same socket and port as `sonde` does.
On Windows the tasks run `sonde.exe`.

## CLion

Copy the [templates/clion/.run/](../../templates/clion/.run/) folder into
your project. CLion picks up run configurations stored in `.run/`, and they
appear under *Run → Edit Configurations*:

- **myapp (Sonde on)** runs or debugs your CMake target with `SONDE_LOCAL` and
  `SONDE_HTTP` set. Replace `myapp` with your CMake project and target names
  (the `PROJECT_NAME`, `TARGET_NAME` and `RUN_TARGET_*` attributes). To have
  it stop the agent's copy first, add *Restart app for agent*'s command, with
  `stop` in place of `restart`, under *Before launch*.
- **Restart app for agent** is a Shell Script configuration that runs
  `./cmake-build-debug/sonde restart` in the project directory. Change
  `cmake-build-debug` if your CMake profile builds elsewhere.

If CLion doesn't load a file, set the configuration up by hand: in your
existing configuration, set *Environment variables* to
`SONDE_LOCAL=myapp-mcp-{instance};SONDE_HTTP={instance}`. Then add a Shell Script
configuration that runs `./cmake-build-debug/sonde restart`
in the project directory.

## What a session looks like

You ask the agent to fix "the Save button does nothing after an import". With
the setup above, it can work through it like this, without you:

1. `sonde restart`, which prints `ready`.
2. Reproduce with the tools: import a file, then call `signal_watch` on
   `saveButton`'s `clicked`, then `input_click` on `saveButton`. The click
   reply's delivery report shows the press went to an overlay, and the
   `signals` events show `clicked()` never fired. `layout_explain` on the
   button names the overlay in its `siblingsAbove`.
3. `object_tree` and `object_inspect` on the overlay: a progress widget from
   the import, left visible but fully transparent.
4. Fix the code that should hide it, then `sonde restart` again. The
   build fails; it reads the error, fixes it, and restarts again.
5. Repeat step 2: the press now reaches the button, and `clicked(false)`
   appears.
6. Report what it changed and what it verified.

[The walkthrough](../examples/invisible-overlay.md) shows this kind of
investigation in full, with real output.

## Several applications

A project with more than one program to drive, such as a server and its client, or a game
engine's sandbox and its example game, names them under `"apps"` in `.sonde/config.json`
(design 0159). The keys outside `"apps"` are shared; an application's replace them, and
its `"env"` is added to the shared one:

```json
{
  "build": ["cmake", "--build", "build"],
  "readyTimeout": 30,
  "apps": {
    "server": {"run": ["build/server", "--port", "4000"], "local": "myapp-server-{instance}"},
    "client": {"run": ["build/client", "--port", "4000"], "local": "myapp-client-{instance}"}
  }
}
```

The first is the default. `--app NAME` picks another, before the command or after it:
`sonde start --app client`, `sonde --app client call app_info`. Each application keeps its
pid, logs, endpoint file and images in `.sonde/state/NAME/`, so they run side by side, and
`sonde start` of one stops only an earlier copy of the same one. Give each its own
`"local"` and `"http"`: `{instance}` comes from the executable, which two applications may
share, so `sonde start` refuses two that would listen on the same socket or fixed port,
naming both. `sonde status` lists them all, in the configuration's order:

```text
server: running, pid 64027: local socket ta-server
client: running, pid 64030: local socket ta-client
```

Without `--app`, a command that uses a running copy (`sonde log`, `stop`, `call` and
`sonde TOOL`, `tools`, `describe`, `resources`, `read`, `session`, `types`, `marks`,
`symbolize`) takes the default if it is running, and otherwise the only one that is. A
default run from your IDE counts as running when it answers on its endpoint. It says so on
standard error when that isn't the default:

```text
sonde: client, the only application running (--app picks another)
```

With several running and the default not among them, it fails, naming them. With none
running, `sonde log` reads the log written last, so after a crash it shows the one that
crashed. The commands that start an application (`start`, `restart`, `run`, `record`),
`bridge`, `view` and `endpoint` always take the default without `--app`.

An agent reaches each one through a bridge of its own, and sees each one's tools under its
own name:

```json
{
  "mcpServers": {
    "myapp-server": { "command": "build/sonde", "args": ["bridge", "--app", "server"] },
    "myapp-client": { "command": "build/sonde", "args": ["bridge", "--app", "client"] }
  }
}
```

`.sonde/local.json` may have `"apps"` too, by the same names, for one machine's settings
of one application. A configuration without `"apps"` is one application, as before, with
its state in `.sonde/state/`.

## Several checkouts

If you work in several checkouts of the project at once, such as git
worktrees with an agent in each, each one needs a socket and port of its
own. Otherwise one agent finds another's copy listening, or worse, drives it
without noticing. `{instance}` does this with one configuration, committed
once:

- **The instance key** is three words, such as `amber-falcon-tide`, from a
  hash of the application's executable path. Each checkout builds its own
  executable, so each has its own key. The application computes it
  (`Sonde::instanceKey()`, in `<sonde/instance.h>`), and so do `sonde` and its `bridge`, so they
  all arrive at the same endpoint without being told.
- **`SONDE_LOCAL=myapp-mcp-{instance}`** becomes
  `myapp-mcp-amber-falcon-tide`.
- **`SONDE_HTTP={instance}`** becomes a port from 28600 to 29599 chosen by
  the key, and `{instance:9000-9099}` one from that range. A host can come
  first: `0.0.0.0:{instance}`. If the port is taken, the application takes
  the next free one in the range, and `sonde` asks it which, so
  `endpoint.json` has the port it really got.
- **`app_info`** gives the `executable`, the `workingDirectory`, the
  `instance` and the `endpoints`, so an agent can check that it is talking to
  its own checkout's copy. The `sonde` skill tells it to compare the
  executable's path with the build directory the project names, folder by
  folder, and to stop at another checkout's copy: agents misread a second
  worktree's path, which differs in one folder's name, as their own
  ([0132](../design/0132-whose-copy-the-agent-drives.md)). It matters most
  for a client connected by a URL or a fixed socket name, which `{instance}`
  doesn't keep apart.

**Keep the name short.** A local socket is a file in the temporary directory,
and its path can be at most 103 bytes on macOS and 107 on Linux. macOS's
temporary directory, under `/var/folders/`, takes about 49 of them, and the key
is up to 26 characters, so keep the rest of the name to 28 characters or fewer
on macOS: `myapp-mcp-{instance}` is fine, `mycompany-trafficcontrol-mcp-{instance}`
is not. The key is different in each checkout, so a name too long for one fits in
another, and the application fails to listen in only some checkouts. It says why:
"its path, ..., is 104 bytes, longer than the 103 a local socket's path can have".
`sonde start` and `sonde endpoint` warn earlier, in a checkout where the name still
fits: "the local name ... fits in this checkout but not in every one", with how many
characters to cut
([design 0191](../design/0191-a-local-name-too-long-for-some-checkouts.md)).

Socket names won't collide in practice. Ports can, about one time in a
hundred with five checkouts, and then the second copy simply takes the next
port ([design 0019](../design/0019-avoiding-port-clashes.md)). `sonde`
checks, when it starts a session, that the copy at the URL in
`endpoint.json` is this checkout's build, and says so if it isn't: a copy
started from the IDE may since have taken another port. `sonde endpoint`
then finds the right one.

**Spelling and bundles.** The key comes from the executable's path as the
system reports it, so `sonde` uses the same: on macOS, the spelling the
disk has, whatever capitals `.sonde/config.json` uses, and for an `.app` bundle,
the binary inside it, which it then runs directly so that it gets the
environment. Run the bundle, not `open`, which starts it through Launch
Services.

**For development builds only.** `{instance}` belongs to
`listenFromEnvironment()`, which a release build never calls: see
[release.md](release.md). Nothing here changes that.
[Design 0018](../design/0018-endpoints-per-checkout.md) has the details.

## Things that go wrong

**"something else is already listening".** Another copy holds the socket
name or port, and `sonde` says which, from that copy's `app_info`:
- *this checkout's build:* usually one you started from the IDE. Stop it, or
  have the agent connect to it instead (way B). Agents should ask before
  stopping it; the instructions template says so.
- *another build:* another checkout's copy holds the endpoint. With fixed
  names, use `{instance}` ([Several checkouts](#several-checkouts)). With
  `{instance}`, a taken port isn't a problem: the application takes the
  next one.

**"Something holds the socket … but hasn't answered".** A process has the
socket name but doesn't answer, so the bridge names it: "Something holds the
socket 'kde-mcp' but hasn't answered in 5 s: pid 1127 (/build/bin/dolphin).
It may be stopped in a debugger, paused, hung or busy." Often it is an old
copy stopped in a debugger, and a newer copy that couldn't listen is named
too: "pid 1180 (...) couldn't listen on the socket 'kde-mcp' at 12:03:41:
another process held it." Continue the old copy or stop it, then start the
application again. `sonde status` says the same. If the old copy answers
again while the newer one runs, its first answer to a tool call says so,
with which process to stop
([design 0105](../design/0105-a-name-another-copy-holds.md)).

**Tool calls time out.** The application is probably paused in the
debugger, at a breakpoint or after a crash. Its event loop isn't running,
so Sonde can't answer. Continue it in the IDE. If it was already stopped
when the agent's session started, the agent gets no tools until you continue
it ([above](#3-choose-how-the-agent-connects)).

**"not listening after 30 s".** The application started but Sonde didn't
listen. Check that it calls `listenFromEnvironment()`, and look at
`sonde log` for Sonde warnings. If a listener can't start, `sonde`
prints Sonde's warning about it.

**The agent's MCP server disappeared.** The application restarted and the
bridge exited, because it was started without `--reconnect` (see
[step 3](#3-choose-how-the-agent-connects)). Add `--reconnect`, then
reconnect the server once (in Claude Code, `/mcp`).

**A tool call failed with "The application closed the connection before
answering".** The application exited or restarted while the call was in
progress. That's expected after a restart; send it again. If the application
crashed during the call, the message says that instead, and where: don't send
the call again before that is fixed (see
[the application crashed](#the-application-crashed)).

**`sonde status` says "not running" while the copy it started runs.**
`sonde` stops only the process it started: it records the process's id with
when it started, and an id whose process started at another time now
belongs to someone else. Before 1.15, `sonde` on Linux and macOS recorded
that time as local time, so run with another time zone (`TZ`), or on Linux
after the clock was corrected, it didn't recognise its own copy. Stop that
copy yourself once; `sonde` 1.15 records a time that neither changes.

**Windows pop up on your screen while the agent works.** Set
`"env": {"QT_QPA_PLATFORM": "offscreen"}` in `.sonde/config.json`. Screenshots
still work, because Sonde renders them itself. Leave it out when you want to
watch what the agent does.

**The application runs in a container.** Use [containers.md](containers.md)
instead. `sonde` starts local processes only.

### The application crashed

On Linux and macOS, when the application listens on a local socket and is
stopped by a fatal signal (`SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE` or
`SIGABRT`), Sonde writes down the signal and the crashed thread's stack in a
file beside the socket, `NAME.crash`. The call that was in progress is answered from it,
through `sonde-bridge` and by `sonde` alike, so the agent that crashed the application learns
it from that call:

```text
$ sonde --local myapp-1a2b input_click '{"object": "#total"}'
sonde: the server at the local socket 'myapp-1a2b' closed the connection before answering
The application (pid 2467) crashed during this call: SIGSEGV, a bad memory access, at 21:07:34 UTC. Where: OrderView::showTotal() (myapp), …, in libQt6Core.so.6.8.2+0x1c2958, in QAbstractButton::clicked(bool) (libQt6Widgets.so.6.8.2), in libQt6Widgets.so.6.8.2+0x2c0080, in libQt6Widgets.so.6.8.2+0x2c1144, and on. For files and lines, before the application starts again: `sonde symbolize /tmp/myapp-1a2b.crash`.
```

A call made afterwards, and `sonde status`, say it too while nothing listens on the socket.
The application's own log gets a line, on standard error: `Sonde: the application crashed:
SIGSEGV. The stack is in …`. If the application has a handler for the signal, the line says
that the handler takes it next, since that may repair the fault. Nothing is written if
standard error is a pipe that is full, or has become another file since the start.

The message shows the first five frames, then the application's own function nearest to them.
On Linux it names the functions: yours if your binary isn't stripped, and of a stripped
library those that it exports. A frame that nothing names for certain stays an offset, as all
do on macOS. `sonde symbolize` with the file names what it can of those, and gives file and
line, as it does for a stall ([stack
samples](tools.md#where-the-main-thread-was-stack-samples)). Run it before you start the
application again, which removes the record. If a library was rebuilt after the crash, its
frames stay unnamed.

On Linux, the stack is unwound when the record is first read, by whichever of these
commands does it, from the application's own files. It goes on through JavaScript that
Qt's QML engine compiled, to the C++ that called it. The frames then replace the rest of
the stack in the record, so a rebuild after that loses none. A rebuild before it, while the
application ran or since it crashed, may: the stack then ends at the replaced file's code,
and Sonde says so and names the file. So does a `sonde-bridge` in another container than the application's; it
leaves the record as it was, for a `sonde` that can see the files. On processors other than
x86-64 and 64-bit Arm, and where a sandbox forbids `process_vm_readv()`, the record has only
where the application crashed.

`sonde status` also shows the last lines of the log, when `sonde start`
started the application.

Without a record, Sonde still knows that a copy listened there and didn't
shut its server down. It says the application "ended without shutting Sonde
down: it crashed, was killed, or exited without closing Sonde's server". That
is what you see after `kill -9`, on Windows, and with the record turned off.
`sonde stop` isn't reported: `sonde` knows it stopped the application.

**A crash while the application starts is recorded too,** in `main()` before `exec()`, say, or
in the main window's constructor, from the moment Sonde listens. So start Sonde early, right
after the `QApplication` is made. A crash before that leaves no record: `sonde start` says that
the application exited, with the last lines of its log.

The record is written by a signal handler. Sonde installs it when it starts to
listen, and once more when the event loop has started, over any handler that the application
installed in between, such as KCrash's. It writes the file and hands the signal on to the
handlers that were there before, the last installed first, so a crash reporter still runs and
the process still ends as it would have. A handler that
repairs the fault, as a language runtime's may, lets the application go on: the
record is then removed, and Sonde leaves that signal to it from then on.

Two crashes go unrecorded:

- **One that the application's own handler keeps to itself,** if the application installed it
  after Sonde listened, and crashes before the event loop starts. KCrash's does: it ignores the
  handlers before it. One that hands the signal on, as most do, reaches Sonde.
- **On macOS, one that the application handles itself.** Sonde can't tell there how a handler
  was installed, so it leaves that signal alone, unless the handler hands it on to Sonde's.

The file is readable by your user only. It holds the process's memory map and, on Linux
until it is first read, addresses from up to 1 MiB of the crashed thread's stack: those of
code and of the stack itself. What else is on the stack, such as text, passwords and other
values, is left out. A new copy listening on the socket removes it. Set
`SONDE_CRASH_RECORD=0` for the application to leave the handler, and the line in the log, out. A
debugger sees the signal before any handler, so a crash under a debugger
stops there as before (design
[0139](../design/0139-saying-that-the-application-crashed.md);
[0147](../design/0147-unwinding-a-crash-afterwards.md) for the stack on Linux, and
[0153](../design/0153-the-call-that-crashed-it.md) for what the message says;
[0155](../design/0155-a-crash-while-it-starts.md) for a crash during start-up).

## What is tested

- **`sonde-bridge --reconnect`** is covered by the end-to-end test. It
  kills and restarts the application under one bridge and checks that:
  - the request in flight gets an error;
  - a request sent meanwhile is answered by the new copy;
  - the client gets `list_changed`, but not the replayed handshake's answers;
  - `--hold` expires held requests;
  - closing stdin while reconnecting answers what is held, then exits.
- **A client before the application** is covered by the end-to-end test
  too, with `sonde-bridge --reconnect` and with `sonde bridge`: the bridge
  answers `initialize` with no tools, a tool call gets an error, and when
  the application starts the client gets `tools/list_changed` and then the
  application's tools. A unit test checks that a Sonde server speaks every
  protocol version the bridge may answer with.
- **A client of MCP 2026-07-28,** which has no handshake, is covered by the
  end-to-end test too: before the application it gets `-31002`; then its
  requests go through, and its `subscriptions/listen` lives on across a
  restart of the application.
- **`sonde`** is covered by the end-to-end test (`tests/smoke_test.py`).
  The test checks:
  - start;
  - `sonde` across a restart;
  - status;
  - refusing to start while another copy holds the name;
  - stop.

  It runs on Linux, macOS and Windows in CI.
- **The templates** are checked to be valid JSON and XML, but have not been
  tried in VS Code or CLion. If something in them doesn't work, please fix it
  and say what you changed.

## Upgrading from an older set-up

> **Set up before 0.5?** `qtmcp-run` and `mcpcall.py` are now one command,
> `sonde`, and a project's files live in `.sonde/` (design
> [0028](../design/0028-one-command-and-one-directory.md)). Run `sonde migrate`
> in your project to move `.qtmcp-run.json`, `.qtmcp-run.local.json` and
> `.qtmcp/qml/` there (with `git mv`, keeping your trust grants), then change
> `qtmcp-run` to `sonde` in your IDE configurations and `.mcp.json`.

> **Set up before 0.8?** `sonde` is now a compiled program, not the Python
> script `tools/sonde` (design
> [0030](../design/0030-sonde-command-in-cpp.md)). Change
> `python3 third_party/sonde/tools/sonde` to `build/sonde` (with your build
> directory) in your IDE configurations, `.mcp.json` and agent instructions.
> `tools/sonde` ran the built program in 0.8, and is gone since 0.9.
