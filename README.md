# Sonde

[![CI](https://github.com/asgeir/sonde/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/asgeir/sonde/actions/workflows/ci.yml?query=branch%3Amaster)
[![Latest release](https://img.shields.io/github/v/release/asgeir/sonde?sort=semver)](https://github.com/asgeir/sonde/releases/latest)
[![Docs](https://img.shields.io/badge/docs-website-informational)](https://asgeir.github.io/sonde/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue)](LICENSE)
![Qt 6.8+](https://img.shields.io/badge/Qt-6.8%2B-41cd52)
![C++17](https://img.shields.io/badge/C%2B%2B-17-00599c)

<p align="center">
  <img src="docs/images/sonde.svg" width="720"
       alt="A cartoon sailor on a small ship lowers a sounding line into the sea; far below, a grinning mass of glowing eyes and tentacles waits for the weight.">
</p>

**Sonde for Qt** is an embeddable [Model Context Protocol](https://modelcontextprotocol.io)
server for Qt 6.8+ applications. Link it into your app, and an AI agent (or
any MCP client) can work with the running program the way you would in a
debugger: look at what is really there, poke at it, and check what happened.
(A sonde is a probe sent into an environment to measure it. This project was
called QtMcp until 0.5; see [design 0026](docs/design/0026-renaming-to-sonde.md).)

For example, customers say "Place order" sometimes does nothing. One click
through Sonde says why ([the walkthrough](docs/examples/invisible-overlay.md);
real output, trimmed):

```text
$ sonde input_click '{"object": "placeOrder"}'
Clicked at (180, 249) in @0x16f941908 QMainWindow "Acme Orders" on @0x8692d5bf0 QLabel#toast
Delivered to (in order; each object before the last ignored it):
  press, release: @0x8692d5bf0 QLabel#toast -> @0x8692d6250 QWidget -> @0x16f941908 QMainWindow#orderWindow
Note: the press did not reach @0x868fbb6f0 QPushButton#placeOrder text="Place order" or anything inside it; something else is receiving input at that point.
Nothing changed in the window.
```

A transparent "coupon applied" label was never hidden, only emptied, and
it catches the clicks meant for the button.

> **Coding agents:** to add Sonde to an application, follow
> [docs/guide/for-agents.md](docs/guide/for-agents.md), one page in order.
> The `sonde` skill says how to check work in the running application; in
> Claude Code, `claude plugin marketplace add asgeir/sonde`, then
> `claude plugin install sonde@sonde`.
> All of the user guides in one file:
> [llms-full.txt](https://asgeir.github.io/sonde/llms-full.txt). To
> work on Sonde itself, read [AGENTS.md](AGENTS.md).

## Why

Without it, an agent working on a Qt app can read the source and look at
screenshots, and has to guess the rest. With Sonde, it can ask the app:

- **It sees objects, not pixels.** The QObject, widget and Quick item trees,
  property values, QML bindings, layouts and the data in item models, all
  read from the live process. A widget that is invisible on screen but
  catches every click shows up as what it is.
- **It finds out what really happened.** Clicks and key presses report which
  object received them, and say so when the target didn't. `state_diff`
  shows what an action changed, `signal_trace_start` which signals fired, and
  `event_wait` waits for the app's own log line. The agent checks its work
  instead of assuming it.
- **It can try a fix before editing code.** Setting properties and calling
  slots in the running app tests a theory in seconds.
- **It can build its own tools inside your app.** `ui_open` opens a QML
  window bound to live objects (a plot, a probe, a draft of a new screen),
  and hot-reloads it as the agent edits.
- **It works without an agent too.** A bug report becomes a script that
  checks itself, recorded as you use the application (`sonde record`) or
  written by hand, for a regression test or `git bisect run`.
- **It takes a few lines to add.** It stays switched off unless a `SONDE_*`
  environment variable is set, and the core needs only QtCore and QtNetwork.

## Features

- **Seeing the application:** the object tree and each object's state,
  object specs, screenshots, the data in item models, why something has its
  size, what sticks out, every action, Graphics View items and other things
  that aren't QObjects, and where focus really is.
- **Driving it:** properties and slots, clicks, drags, scrolling, keys and
  text, each reply saying which objects received the input and what hover
  entered.
- **Watching it over time:** waiting for a condition, what an action
  changed, how values change, signals, the application's log as events,
  stalls with stack samples of where the main thread was.
- **QML:** JavaScript in an object's context, broken bindings, and windows
  the agent writes in QML, bound to live objects, saved as templates you
  trust.
- **Taking turns with the user:** a panel in the window says who has
  control; the agent can ask, and the user can show it what they mean.
- **Repro scripts:** a bug report as a script that checks itself, recorded
  or written, for a regression test or `git bisect run`; testers can record
  one in a QA build, with no server listening.
- **Running and connecting:** `sonde` builds, starts and stops the
  application for the agent; a bridge that stays connected while it
  restarts, on the host or in a Docker container; several checkouts at
  once.
- **Extending it:** tools, resources and event sources of your own,
  stand-ins for what isn't a QObject, and toolkits of your own.

[Every feature](docs/guide/features.md), with where it is explained.

## Try the tour

Build Sonde with its examples, from a clone of this repository (Qt 6.8 or later, CMake
3.24 or later):

```bash
cmake -S . -B build -G Ninja
cmake --build build
```

Then start your agent in `examples/tour` and ask it for the tour. It starts a small
application made for it, and shows you each part of Sonde working in it, chapter by
chapter, as you choose ([how](docs/guide/using.md#the-tour)).

## See it in action

Each walkthrough is a real session against an example app in this repository,
with real tool output:

- [**The button that stopped working**](docs/examples/invisible-overlay.md):
  diagnosing a UI bug that is hard to find by reading code or looking at the
  screen, step by step.
- [**The alarm that wouldn't clear**](docs/examples/packet-lag.md): the agent
  draws its own chart inside the app to find a network timing bug.
- [**From widgets to QML**](docs/examples/widgets-to-qml.md): the agent ports
  a Qt Widgets window to Qt Quick while the app runs, hot-reloading as it goes.
- [**The commit that broke Place order**](docs/examples/commit-that-broke.md):
  no agent this time. A bug report becomes a script that checks itself, and
  `git bisect run` finds the commit that broke it.

And two to build on:

- [**An agent that triages bug tickets**](docs/guide/ticket-triage.md): a loop
  that claims tickets over MCP, reproduces each in the running app, cuts the
  steps down to the ones that matter, records them with screenshots, and
  spends a set time trying a fix. In a disposable container, since tickets
  come from outsiders ([the code](examples/ticket-triage/)).
- [**An MCP interface in a shipped app**](examples/notebook/README.md): a
  note-taking app that lets the user's own AI assistant use it, without the
  debug tools. It has a few narrow tools of its own, is off until the user
  turns it on, asks before each client gets in, and confirms before deleting
  anything ([release.md](docs/guide/release.md) says why).

[examples/](examples/README.md) lists every example, including the smallest
Widgets and Qt Quick apps with Sonde in them.

![A bar chart the agent drew inside the running app, showing how old each network packet was when the app handled it](docs/examples/images/packet-lag-02-age.png)

*A window the agent wrote in QML during the packet-lag walkthrough: how old
each packet was when the app handled it. Packets that should take a
millisecond take 8 to 14 seconds, and the delay grows after each pressure
spike (red).*

## Drop it in

```cmake
add_subdirectory(third_party/sonde)   # or FetchContent, or an installed Sonde:
# find_package(Sonde 1.32 REQUIRED COMPONENTS Widgets)
target_link_libraries(myapp PRIVATE Sonde::Widgets)   # or Sonde::Quick / Sonde::Gui / Sonde::Core
```

```cpp
#include <sonde/server.h>
#include <sonde/guitools.h>
#include <sonde/widgetsintegration.h>   // or quickintegration.h

Sonde::Server mcp;
Sonde::installWidgetsIntegration();     // or installQuickIntegration()
Sonde::installStandardTools(mcp);       // log events + introspection + window + input tools
mcp.listenFromEnvironment();            // does nothing unless SONDE_* variables are set
```

`listenFromEnvironment()` keeps the server switched off in normal runs:

| Variable      | Meaning |
|---------------|---------|
| `SONDE_HTTP`  | `8765` or `127.0.0.1:8765`: Streamable HTTP endpoint at `/mcp` |
| `SONDE_LOCAL` | local socket name, e.g. `myapp-mcp` |
| `SONDE_TOKEN` | if set, HTTP requests need `Authorization: Bearer <token>` |

[Environment variables](docs/guide/reference.md#environment-variables) lists every variable Sonde reads.

You can also call `listenHttp()` / `listenLocal()` directly.

## Connect a client

Claude Code, over HTTP:

```bash
SONDE_HTTP=8765 ./myapp &
claude mcp add --transport http myapp http://127.0.0.1:8765/mcp
```

Any stdio client, over the local socket, through `sonde-bridge`
([where it is built](docs/guide/using.md#step-1-add-sonde-to-your-build)).
`--reconnect` lets the client start before the app, and keeps the
connection working when the app restarts:

```bash
SONDE_LOCAL=myapp-mcp ./myapp &
claude mcp add myapp -- /path/to/sonde-bridge --reconnect myapp-mcp
```

To let an agent build, restart and check the app on its own, use `sonde`,
a small program built with Sonde at the top of your build directory
(`build/sonde restart`, `build/sonde bridge`): see
[agent-loop.md](docs/guide/agent-loop.md).

## Built-in tools

Tool names are `<group>_<verb>`. Each group comes from one install function, so
an application can leave out what it doesn't use (see
[design 0027](docs/design/0027-tool-names-and-token-cost.md)).

| Group | Tools |
|-------|-------|
| `app` | `app_info`, `app_status`, `app_stall_arm`, `app_freeze`, `app_handover` |
| `window` | `window_list`, `window_resize`, `window_screenshot` |
| `object` | `object_tree`, `object_at`, `object_inspect`, `object_set`, `object_invoke` |
| `layout` | `layout_explain`, `layout_overflow` |
| `model` | `model_read`, `model_locate` |
| `action` | `action_list` |
| `input` | `input_click`, `input_move`, `input_drag`, `input_scroll`, `input_keys`, `input_text`; `input_gamepad` on a [surface](docs/guide/without-qt.md#a-gamepad) that takes gamepads |
| `state` | `state_wait`, `state_snapshot`, `state_diff`, `state_record` |
| `signal` | `signal_watch`, `signal_unwatch`, `signal_trace_start`, `signal_trace_stop` |
| `event` | `event_read`, `event_wait` |
| `mark` | `mark_read` |
| `qml` | `qml_eval`, `qml_binding` |
| `ui` | `ui_open`, `ui_close`, `ui_template_list`, `ui_template_save`, `ui_template_delete` |

The ideas the tools share (object specs, windows and coordinates, input
targeting) are explained once, in the server's MCP instructions, rather than in
every tool. All of it together costs an agent about 6,700 tokens per session: about
6,000 for the tools and 700 for the server's instructions
([what each group costs](docs/guide/tools.md#groups-and-what-they-cost)).
[tools.md](docs/guide/tools.md) says what each does, and which tool answers
which question.

Your own tools, resources and event sources go in next to these:
[extending.md](docs/guide/extending.md).

## Security

This is a remote-control port into your process: `object_set` and
`object_invoke` can do anything your app can do. By default HTTP binds to
`127.0.0.1` and refuses requests from web pages, the local socket accepts only
the current user, and `SONDE_TOKEN` adds a bearer token. That keeps other
people's programs out. Against the agent you connect, a listener's
[profile](docs/guide/tools.md#profiles-an-endpoint-that-only-watches) can
limit it to watching; at the default, `full`, it can do anything the
application can.

Don't ship the built-in tools in release builds: gate them behind a build
option. For an MCP interface in a release, register only narrow tools of your
own, off by default: [release.md](docs/guide/release.md) says what to do and
what not to. [Security](docs/guide/reference.md#security) has the rest.

## Documentation

What changed in each release is in [CHANGELOG.md](CHANGELOG.md); upgrading
from 0.4 (QtMcp) is covered there (go through 0.5). From 1.0, code that builds
with one 1.x release builds with every later one:
[Stability](docs/guide/reference.md#stability) says what stays the same. The
guides live in [docs/](docs/README.md), and on the
[website](https://asgeir.github.io/sonde/), which also has `llms.txt` and,
for an agent that reads one page, `llms-full.txt`: the user guides in one
Markdown file, most needed first.

- [Every feature](docs/guide/features.md), grouped, with where each is
  explained

- [Using the library](docs/guide/using.md): adding Sonde and connecting a
  client; then [the tools](docs/guide/tools.md),
  [QML windows and instruments](docs/guide/qml-windows.md),
  [repro scripts](docs/guide/repro-scripts.md),
  [extending it](docs/guide/extending.md) and the
  [reference](docs/guide/reference.md)
- [Letting an agent build, restart and check your app](docs/guide/agent-loop.md)
  (with VS Code and CLion templates)
- [Applications in Docker containers](docs/guide/containers.md)
- [Code that isn't Qt, and timing marks across processes](docs/guide/without-qt.md)
- [An agent that triages bug tickets](docs/guide/ticket-triage.md)
- [An MCP interface in release builds](docs/guide/release.md)
- [How it works](docs/guide/architecture.md),
  [developing and testing](docs/guide/developing.md) and
  [reviewing changes](docs/guide/reviewing.md), for working on Sonde itself

## How Sonde is made

Sonde is written with an AI coding agent, Claude Code, by one maintainer,
who decides what it does. Each change that shapes it starts as a numbered
[design document](docs/design/README.md), decided one point at a time
before any code is written. The code then passes the same checks a
contribution would: unit and smoke tests on Linux, macOS and Windows,
UndefinedBehaviorSanitizer, AddressSanitizer and ThreadSanitizer, fuzzing,
clang-tidy and Doxygen with warnings as errors, and a
[chaos test](docs/design/0029-randomised-tests.md). A test that fails now and
then is treated as a bug to find, never retried or loosened. Whether
agents really find Sonde useful is measured too: field tests give agents
real bugs to fix and record what they reached for and what was missing
([the latest](docs/field-tests/stream-player.md)).

## Working on Sonde

```bash
mise install && mise run setup             # pinned tools, configure build/, install the git hooks
mise run test                              # build, unit tests, end-to-end smoke test
mise run check                             # + formatting, clang-tidy, Doxygen, link check (= pre-push hook)
```

[developing.md](docs/guide/developing.md) has the rest, including the
commands without mise; [CONTRIBUTING.md](CONTRIBUTING.md) the rules, [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) how we treat each other, and
[AGENTS.md](AGENTS.md) the short version for coding agents.

## License

Sonde is released under the [MIT License](LICENSE). Qt itself is licensed
separately (LGPL, GPL or commercial); check that your use of Qt fits its
license.
