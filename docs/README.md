# Sonde documentation

Start here to find the right page for what you are trying to do. Every
feature, grouped, is in [Features](guide/features.md).

Sonde is a C++ library that you add to a Qt application so that an AI agent
(or any other [Model Context Protocol](https://modelcontextprotocol.io) client)
can look inside the running application: take screenshots, click buttons, type
text, inspect objects and read the application's log. It is meant as a
**debugging aid**: the built-in tools must not ship in a release build. An
application can still offer its own, deliberately limited MCP API in a
release; [Using Sonde in a release build](guide/release.md) explains how.

## Which document do I need?

| I want to...                                               | Read |
|------------------------------------------------------------|------|
| See everything Sonde can do                                | [Features](guide/features.md): every feature, grouped, with where it is explained |
| Add Sonde to my application and connect a client to it     | [Using Sonde in your application](guide/using.md) |
| Have a coding agent add Sonde to my application (the page to give it) | [Adding Sonde to an application: for coding agents](guide/for-agents.md) |
| Find the right tool for a question ("what is in this table?", "did it finish?") | [The built-in tools, "Which tool answers my question?"](guide/tools.md#which-tool-answers-my-question) |
| Let an agent open windows of its own in the application, or use Sonde's instruments | [QML windows and instruments](guide/qml-windows.md) |
| Turn a bug report into a script that checks itself (`sonde run`) | [Repro scripts: `sonde run`](guide/repro-scripts.md) |
| Add tools, resources or event sources of my own | [Extending Sonde](guide/extending.md) |
| Look up an environment variable, what stays stable, security, or what to do when it doesn't work | [Reference](guide/reference.md) |
| Let an agent build, restart and check my application itself (VS Code, CLion templates) | [Letting an agent run, restart and check your application](guide/agent-loop.md) |
| Use it with an application running in a Docker container   | [Using Sonde with applications in containers](guide/containers.md) |
| Use it in code that isn't Qt, or time a round trip across processes | [Sonde in code that isn't Qt, and timing marks](guide/without-qt.md) |
| Have an agent reproduce, minimise and try to fix bug tickets on its own | [An agent that triages bug tickets](guide/ticket-triage.md), with the code in [examples/ticket-triage/](../examples/ticket-triage/) |
| Offer an MCP interface in a release build, safely           | [Using Sonde in a release build](guide/release.md) |
| Let testers record bugs as repro scripts in a QA build      | [guide/release.md, "Recording bugs in QA builds"](guide/release.md#recording-bugs-in-qa-builds) |
| See how Sonde is built with coding agents, and why that way | [How Sonde is made](guide/how-sonde-is-made.md) |
| Understand how the library works inside                    | [How Sonde works](guide/architecture.md) |
| Build the library, run the tests, fix a bug or add a feature | [Developing and testing Sonde](guide/developing.md) |
| Review a change to the library                             | [Reviewing changes to Sonde](guide/reviewing.md) |
| Have my agent write feedback on Sonde after using it       | [Feedback on Sonde: for coding agents](guide/feedback.md) |
| Find out *why* something is designed the way it is, or propose a change | [Design documents](design/README.md): numbered design documents, RFC style, also on the website |
| See what Sonde can do, on a real bug, step by step         | [Walkthrough: the button that stopped working](examples/invisible-overlay.md) |
| See an agent visualise live data in its own QML window to find a timing bug | [Walkthrough: the alarm that wouldn't clear](examples/packet-lag.md) |
| See an agent port a Qt Widgets window to QML, against the running application | [Walkthrough: porting a widgets window to QML while it runs](examples/widgets-to-qml.md) |
| Turn a bug report into a script that checks itself, and find the commit that broke it | [Walkthrough: the commit that broke Place order](examples/commit-that-broke.md) |
| See how Sonde did in a field test on a large real application (Wireshark) | [Field test: Sonde on Wireshark](field-tests/wireshark.md) |
| See how Sonde did on real, recently fixed bugs in KDE applications | [Field test: Sonde on KDE applications](field-tests/kde.md) |
| See what agents needed from Sonde in an application whose work runs on worker threads | [Field test: a pipeline with worker threads](field-tests/stream-player.md) |
| See how well agents find and use Sonde's tools, and why the list is short | [Field test: how well the tool list works](field-tests/tool-list.md) |
| See whether the guided tour works with an agent as the user | [Field test: the tour with an agent as the user](field-tests/tour-runs.md) |
| Run a field test of your own, so that its results count     | [Running a field test](field-tests/running.md) |
| Find an example application to try or copy from            | [../examples/README.md](../examples/README.md): every example, what it shows, and how to run it |
| Get a one-page overview                                    | [../README.md](../README.md) (the repository README) |
| Look up a class or function                                | [api-reference.md](api-reference.md), then the [API reference](https://asgeir.github.io/sonde/api/) for the latest release, or generate it: `cmake --build build --target docs` and open `build/docs/html/index.html` |

### Suggested reading order by role

- **New to Sonde, or deciding whether to use it:** the walkthrough
  [Walkthrough: the button that stopped working](examples/invisible-overlay.md). It shows
  the tools solving a real bug, with real output.
- **Library user (application developer):** [using.md](guide/using.md), then
  [tools.md](guide/tools.md), then [agent-loop.md](guide/agent-loop.md) to
  let your coding agent run and check the application itself. Read
  [Security](guide/reference.md#security) before enabling the server
  anywhere other than your own machine, and [release.md](guide/release.md) before shipping any MCP
  interface to users.
- **Contributor (bug fixes, features):** [architecture.md](guide/architecture.md),
  then [developing.md](guide/developing.md). Skim [reviewing.md](guide/reviewing.md)
  so you know what reviewers will check.
- **Reviewer:** [reviewing.md](guide/reviewing.md), with
  [architecture.md](guide/architecture.md) open for reference.
- **AI agent working on the code:** [AGENTS.md](../AGENTS.md), then
  [architecture.md](guide/architecture.md); it has a file-by-file map and the
  rules the code relies on. Then
  [developing.md](guide/developing.md) for the commands that build and verify
  your changes. The doc comments in the headers under `src/*/sonde/` are the
  detailed reference.
- **AI agent using a running application through Sonde:** the server sends
  usage instructions in its `initialize` response, and every tool describes
  itself. [tools.md](guide/tools.md)
  explains the same material for humans.
