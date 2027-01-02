<!-- Written by tools/skill_references.py from docs/guide/agent-loop.md, docs/guide/reference.md: edit those, then run it. -->

# Connecting, restarts and several checkouts

Read this for what happens to calls while the application restarts or isn't there yet, several checkouts or copies of the application, and a main thread that blocks. Sections of Sonde's guides, as of Sonde 1.34.0.

## 3. Choose how the agent connects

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
([where it is built](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/using.md#step-1-add-sonde-to-your-build)), and
`"args": ["--reconnect", "myapp-mcp"]`. `sonde --local myapp-mcp bridge` does the
same with no project.)

For an application with no windows of its own, such as a daemon, make the
`"args"` `["view"]`: `sonde view` relays in the same way, and adds `ui_open` and the other
window tools, whose windows open in a viewer of its own
([watching a daemon](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/without-qt.md#watching-a-daemon-sonde-view)).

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
  [0121](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0121-requests-before-the-application.md)).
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
(design [0038](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0038-bridge-before-the-application.md)):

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
(design [0129](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0129-an-application-stopped-in-a-debugger.md)). A
bridge that doesn't wait answers `initialize` with the error.

The client reads a server's instructions only when it connects, so it
never gets the application's own that way. Instead, the bridge adds them to
the first tool result, once, after the tool's own text. It skips a result
with `structuredContent`, since a client may show the model only that (design
[0096](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0096-guidance-that-reaches-the-agent.md)). If the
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
([0109](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0109-a-project-with-only-a-socket.md)). `SONDE_URL` or
`--url`, and `SONDE_LOCAL` or `--local`, take precedence. When nothing listens at
a socket `SONDE_LOCAL` names, `sonde` says that the name came from it, and, in a
project, that unsetting it reaches the application `sonde start` started there.
`sonde` refuses a file that names a URL on another machine, or (on Linux
and macOS) one another user owns: `sonde` writes neither, and `SONDE_TOKEN`
goes to that URL ([0069](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0069-trusting-the-endpoint-file.md)).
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
[containers.md](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/containers.md#from-the-agents-shell-with-sonde) describes.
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
([0136](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0136-pointing-to-the-local-socket.md)). Windows, where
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
([0197](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0197-naming-the-application-on-the-default-port.md)).

Either route works for both ways of running the application. You can set up
both: the template in the next step tells the agent to use the MCP tools and
to fall back on `sonde` only when they aren't connected.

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
  ([0132](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0132-whose-copy-the-agent-drives.md)). It matters most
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
([design 0191](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0191-a-local-name-too-long-for-some-checkouts.md)).

Socket names won't collide in practice. Ports can, about one time in a
hundred with five checkouts, and then the second copy simply takes the next
port ([design 0019](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0019-avoiding-port-clashes.md)). `sonde`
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
[release.md](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/release.md). Nothing here changes that.
[Design 0018](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0018-endpoints-per-checkout.md) has the details.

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
([design 0105](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0105-a-name-another-copy-holds.md)).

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

**The application runs in a container.** Use [containers.md](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/containers.md)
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
samples](events.md#where-the-main-thread-was-stack-samples)). Run it before you start the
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
[0139](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0139-saying-that-the-application-crashed.md);
[0147](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0147-unwinding-a-crash-afterwards.md) for the stack on Linux, and
[0153](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0153-the-call-that-crashed-it.md) for what the message says;
[0155](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0155-a-crash-while-it-starts.md) for a crash during start-up).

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
  [0058](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0058-a-call-that-blocks-the-main-thread.md)). Resource
  reads work the same way.
- The same holds for a thread that pumps a `ThreadPort`
  ([extending.md](https://github.com/asgeir/sonde/blob/v1.34.0/docs/guide/extending.md#threads-without-an-event-loop)): 5 s for it to
  start a request, and once started, 30 s before Sonde answers that the
  request goes on (design
  [0174](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0174-a-port-request-that-takes-its-time.md)).
- The `app_status` tool answers on the worker thread, even during a block:
  whether the main thread is responding, how long it has been blocked, how
  many calls are waiting for it, where the main thread is now
  ([stack samples](events.md#where-the-main-thread-was-stack-samples)), and the last
  few stalls. The main thread counts as responding while its heartbeat, a 100 ms
  timer, is at most 250 ms late; starting a call, and finishing one added with
  `addTool()`, count as a heartbeat too, so a long call isn't taken for a block
  once it is over.
- `event_read`, `event_wait` and the `events://` resources also answer
  during a block. Events from other threads, such as log messages from a
  network thread, arrive in the meantime, so an agent can watch what the
  rest of the application does while the main thread is stuck.

[Design 0015](https://github.com/asgeir/sonde/blob/v1.34.0/docs/design/0015-threaded-transport.md) describes it.
