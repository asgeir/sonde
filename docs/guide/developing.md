# Developing and testing Sonde

This guide is for people changing the library: fixing bugs, adding tools or
features. It covers setting up a build, running and writing tests, the quality
checks every change must pass, and two worked examples. Read
[architecture.md](architecture.md) first for how the code fits together.

- [Set up](#set-up)
- [Build](#build)
- [Run the demos](#run-the-demos)
- [Code style and git hooks](#code-style-and-git-hooks)
- [Tests](#tests)
- [Writing tests](#writing-tests)
- [Coverage](#coverage)
- [Static analysis with clang-tidy](#static-analysis-with-clang-tidy)
- [Sanitizers](#sanitizers)
- [Fuzzing](#fuzzing)
- [The chaos test](#the-chaos-test)
- [Documentation comments](#documentation-comments)
- [Worked example: adding a tool](#worked-example-adding-a-tool)
- [Worked example: fixing a bug](#worked-example-fixing-a-bug)
- [Debugging tips](#debugging-tips)
- [Before you ask for review](#before-you-ask-for-review)
- [Continuous integration](#continuous-integration)
- [Making a release](#making-a-release)

## Set up

The quickest way is [mise-en-place](https://mise.jdx.dev). The repository's
[mise.toml](../../mise.toml) pins CMake, Ninja, Python, Doxygen and the exact
clang-format version the code is formatted with:

```bash
mise install        # the pinned tools, into mise's own directory
mise run setup      # configure build/ (Debug, Ninja) and install the git hooks
mise tasks          # build, test, format, lint, check, gcc, fuzz, chaos, package-test, docker-test
```

mise doesn't install Qt or LLVM. Get those as described below.

Without mise, you need:

| Tool | Version | Used for |
|------|---------|----------|
| Qt | 6.8 or newer, with Core, Network, Gui, Widgets, Quick, Qml and Test | building and testing |
| CMake | 3.24 or newer | the build |
| Ninja | any recent version | recommended generator (`make` also works) |
| A C++17 compiler | Clang, GCC or MSVC | the build. Coverage needs Clang. |
| Python 3 | 3.8 or newer | the end-to-end, package and Docker tests, and `tools/check.py` (using Sonde doesn't need it) |
| clang-tidy and run-clang-tidy | from LLVM | the `clang-tidy` target |
| Doxygen | 1.17.0, the version in `mise.toml` and CI; not 1.18.0 on Apple silicon (see below) | the `docs` target; other versions may warn about other things |
| clang-format | exactly the version in `mise.toml` (23.1.5) | formatting; other versions format some code differently |
| gitleaks | 8.30.1, the version in `mise.toml` and CI | the secrets check in the hooks; skipped when it is missing, except in CI |
| git | | GoogleTest is fetched with git if it is not installed |

On macOS with Homebrew:

```bash
brew install qt cmake ninja llvm
```

Homebrew's `llvm` provides `clang-tidy`. You don't have to change your
compiler: the build still uses Apple's clang, and the tooling finds
`/opt/homebrew/opt/llvm/bin/clang-tidy` by itself.

If your Qt is somewhere CMake doesn't look (for example from the Qt online
installer), tell CMake where it is:

```bash
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=$HOME/Qt/6.8.3/macos
```

GoogleTest does not need to be installed. If CMake can't find an installed
copy, it downloads v1.17.0 during configuration, so the first configure needs
network access.

## Build

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

This builds the libraries, the `sonde` command (`build/sonde`), `sonde-bridge`,
the examples and the test programs.

Build options (pass as `-D<option>=ON|OFF`):

| Option | Default | Effect |
|--------|---------|--------|
| `SONDE_BUILD_GUI` | ON | Build `Sonde::Gui` |
| `SONDE_BUILD_WIDGETS` | ON | Build `Sonde::Widgets` if Qt Widgets is found |
| `SONDE_BUILD_QUICK` | ON | Build `Sonde::Quick` if Qt Quick is found |
| `SONDE_BUILD_BRIDGE` | ON | Build `sonde-bridge` |
| `SONDE_BUILD_CLI` | ON | Build the `sonde` command, at the top of the build directory |
| `SONDE_BUILD_VIEWER` | ON | Build `sonde-viewer`, which `sonde view` runs, beside `sonde`; needs `Sonde::Quick` and the `sonde` command ([without-qt.md](without-qt.md#watching-a-daemon-sonde-view)) |
| `SONDE_BUILD_EXAMPLES` | ON when top-level | Build the demos |
| `SONDE_BUILD_GRPC_EXAMPLE` | OFF | Build the gRPC example and the tests of `<sonde/grpc.h>`; needs gRPC ([without-qt.md](without-qt.md#a-grpc-servers-completion-queue)). CI turns it on for Linux |
| `SONDE_BUILD_TESTS` | ON when top-level | Build the unit tests |
| `SONDE_STRICT_WARNINGS` | ON when top-level | Build Sonde's own targets with a strict warning set, as errors (see [Warnings](#warnings)) |
| `SONDE_BUILD_SCRIPTING` | ON | Build `sonde run`, with QuickJS: an installed `qjs` package if there is one, otherwise a pinned release, fetched (offline: set `FETCHCONTENT_SOURCE_DIR_QJS` to an unpacked copy). An installed one must have the pinned release's minor version; to use the pinned release instead, set `CMAKE_DISABLE_FIND_PACKAGE_qjs=ON` |
| `SONDE_CLANG_TIDY_CACHE` | ON | Skip clang-tidy for a file whose last check was clean and whose input is unchanged ([clang-tidy](#static-analysis-with-clang-tidy)) |
| `SONDE_INSTALL_SHELL_FILES` | ON | Install the man pages and the bash and zsh completions (written at build time; never on Windows or when cross-compiling) |
| `SONDE_COVERAGE` | OFF | Instrument for coverage and add the `coverage` target (Clang only) |
| `BUILD_SHARED_LIBS` | OFF | Build shared instead of static libraries |

Use a separate build directory for each configuration, for example `build`
for everyday work and `build-cov` for coverage. All `build*/` directories are
ignored by git.

### Warnings

Sonde builds with a strict set of warnings, as errors, set in
[cmake/SondeWarnings.cmake](../../cmake/SondeWarnings.cmake): `-Wall -Wextra
-Wpedantic`, `-Wshadow`, `-Woverloaded-virtual`, `-Wold-style-cast`,
`-Wconversion -Wsign-conversion` and more, for GCC and Clang. The reason:
an application that adds Sonde with FetchContent compiles Sonde's sources
with its *own* flags, and many applications turn warnings into errors. A
warning Sonde lets through can break someone else's build.

- It applies to every target in this repository (libraries, bridge, examples,
  tests), but not to googletest.
- It is off when Sonde is a subproject (`SONDE_STRICT_WARNINGS` defaults to
  `PROJECT_IS_TOP_LEVEL`), so a new warning in a newer compiler can't break a
  consumer's build.
- To build once without `-Werror`, for example while trying something out:
  `cmake --build build --compile-no-warning-as-error`.
- Fix warnings rather than silencing them. When Qt's API differs between
  versions (`QMetaEnum` takes `quint64` since Qt 6.9 and `int` before),
  convert to the type the version expects, as `metaEnumValue()` does.

## Run the demos

```bash
build/examples/widgets/sonde-widgets-demo           # HTTP on 8765, local socket "sonde-widgets-demo"
build/examples/quick/sonde-quick-demo               # HTTP on 8766, local socket "sonde-quick-demo"
SONDE_HTTP=8799 build/examples/acme-orders/acme-orders   # the walkthrough's app (has a deliberate bug)
```

To run without opening a window (on a server, or so it doesn't get in your way):

```bash
QT_QPA_PLATFORM=offscreen build/examples/widgets/sonde-widgets-demo
```

Then connect a client as described in [using.md](using.md#step-4-connect-a-client).
The demos are the quickest way to try a change by hand.

## Code style and git hooks

The code follows the Qt project's style: [.clang-format](../../.clang-format)
holds the settings of Qt's own `_clang-format` (4-space indents, 100
columns, the brace and line-break rules Qt's sources use). Don't format by
hand:

```bash
mise run format          # or: python3 tools/check.py format
```

It formats the files git tracks. A new file isn't tracked until you
`git add` it, and the command leaves it alone: it lists the untracked C++
files that aren't formatted, and suggests what to do. An untracked file
may be work you aren't ready to have changed. Add the file and format
again, or format every untracked file too with
`python3 tools/check.py format --untracked`, after stashing any you want
kept as they are. The format check lists them the same way, without
failing.

The git hooks in [.githooks/](../../.githooks/) check every commit and push.
`mise run setup` installs them, or run `python3 tools/check.py hooks`, which
sets `git config core.hooksPath .githooks`.

| Hook | Checks | Typical time |
|------|--------|--------------|
| pre-commit | The commit isn't on `master`, and what is staged has no secrets. The staged C++ files are formatted (their *staged* content); a file that isn't is formatted and staged again, unless it also has unstaged changes, which stops the commit. Staged Python files compile. If Markdown is staged, the documentation links resolve; if a design document is, the design documents are consistent. If code or build files are staged (or `README.md` or `docs/guide/tools.md`, whose tool tables a unit test checks): build and unit tests. | about 45 s; a few seconds for documentation-only commits |
| pre-push | The design documents are consistent, a branch that changes what ships changes the changelog, and no commit has a secret. Every C++ file is formatted, then build, unit tests (unless a commit already tested this tree), the smoke test with and without `SONDE_THREADED=1` side by side, and meanwhile clang-tidy, Doxygen and the link check. A push that only deletes branches checks nothing. | about 1.5 minutes, 2 when the unit tests run; none for a delete |

Both hooks run [tools/check.py](../../tools/check.py), which also runs the
checks by hand: `mise run test`, `mise run lint`, `mise run format-check`,
`mise run check` (everything the pre-push hook runs).

Things to know:

- **The hooks are the check** ([design 0162](../design/0162-a-shorter-wait-from-commit-to-green.md)).
  Running `mise run check` by hand before a commit and a push only runs it twice:
  while you work, run the parts you need, and let the hooks check the rest.
- **The build and the tests run on your working tree,** including changes
  you haven't staged; the hook says so when there are any. The format check
  looks at exactly what you're committing.
- **A tree is tested once** ([design 0097](../design/0097-faster-checks.md)). When
  the pre-commit hook's build and unit tests pass and nothing is left unstaged, it
  records the commit's tree in `build/.tested-trees`. The pre-push hook skips the unit
  tests if HEAD's tree was recorded, or differs from a recorded one only in
  documentation, and the working tree is HEAD's. A record goes stale when the build
  is configured again. The smoke tests always run at the push.
- **The build directory** is `build`, or `SONDE_BUILD_DIR`. If it doesn't
  exist, it is configured as a Debug build with Ninja.
- **Inside a mise environment** the hooks use mise's Python and the pinned
  clang-format. Outside one, they use `clang-format` from your PATH (or
  Homebrew's LLVM) and warn if its version isn't the pinned one.
- **Commit on a branch, not `master`:** the pre-commit hook refuses a commit there
  ([design 0104](../design/0104-adopting-the-project-workflow.md)). Merge through a
  pull request.
- **A branch that changes what ships needs a changelog entry** (0104): a change
  under `src/`, `tools/cli/`, `tools/bridge/`, `cmake/`, `templates/` or
  `plugins/`, or to `CMakeLists.txt`, needs one under "Unreleased", checked at the
  push and in CI. A commit whose change users can't see, such as a refactoring,
  says so with the trailer `Changelog: none` on a line of its own at the end of its
  message; the trailer covers that commit only. `python3 tools/check.py changelog`
  runs the check by hand.
- **The design documents are checked** (0104, 0148): their names and numbers, their status
  and dates, an "Implemented in" row for an implemented one, links both ways between
  a document and the one it updates or supersedes, and its row in
  [the roster](../design/README.md). The rows are written from the documents (title,
  status and date) by `python3 tools/check.py roster --fix`: change a status in its
  document, never in the roster. At the push and in CI, each Accepted design must also
  be linked from [the roadmap](../roadmap.md): say there what is left of it, or, if
  nothing is, make it Implemented. `python3 tools/check.py design` runs all of it by
  hand. These checks, and the branch check, are in `tools/workflow_checks.py`,
  copied unchanged from the project-workflow plugin; a fix to them goes into the
  plugin first. Sonde's own part, in `tools/check.py`, finds a document whose Status
  still says "unreleased" once a release has the commits its "Implemented in" row
  names: a `v*` tag has them, or a release commit (one whose changelog has no
  "Unreleased" section) does.
- **The planted bugs stay** (0104). The smoke test and `TicketTriage.Example`
  reproduce acme-orders', the tour's and the ticket-triage application's; nothing
  reproduces pump-monitor's, parts-bin's low-stock rule or the repro-scripts history,
  so [tools/planted.json](../../tools/planted.json) records a digest of each of their
  files, checked at the commit, the push and in CI. A change that keeps the bug
  records them again, in the same commit, with
  `python3 tools/check.py planted --update`.
- **Push with SSH keepalives.** The pre-push hook runs for about three minutes
  while the connection to GitHub is already open, and an idle connection can
  be dropped: the push then fails with "the remote end hung up unexpectedly"
  although every check passed. Keep the connection alive, and check with
  `git ls-remote` that the push arrived:

  ```bash
  GIT_SSH_COMMAND="ssh -o ServerAliveInterval=20 -o ServerAliveCountMax=30" git push
  ```

- **No secrets in what is committed.** gitleaks checks what is staged at each commit,
  and the whole history at the push and in CI, with [.gitleaks.toml](../../.gitleaks.toml):
  its default rules, and what they mistake for a secret here, each with the reason. A
  real secret comes out before the commit, and is rotated if it was ever pushed;
  removing it from a later commit leaves it in the history. Without gitleaks installed
  (`mise install` installs it), the check is skipped with a note.
- **Skip the hooks once** with `git commit --no-verify` or
  `git push --no-verify`, for example for a work-in-progress commit on a
  branch. Run the checks before you ask for review anyway.
- **Long single-statement `if`s need braces.** clang-tidy allows leaving
  them out only for one-line bodies, as Qt's coding style does. When
  clang-format wraps a statement onto two lines, add braces.
- **Put `NOLINT` comments on their own line,** as `// NOLINTNEXTLINE(check): reason`
  above the statement. clang-format can move a trailing `// NOLINT(...)` onto
  a continuation line, where it no longer suppresses anything.

The slower checks are not in the hooks, so run them yourself when they
apply: coverage, the [sanitizers](#sanitizers), the [fuzzers](#fuzzing)
(`mise run fuzz`) and the Docker test (`mise run docker-test`).

## Tests

There are several kinds:

| Kind | Where | What it covers | How to run |
|------|-------|----------------|------------|
| Unit tests (GoogleTest) | `tests/core/`, `tests/gui/`, `tests/cli/` | Everything in the libraries, in-process, including the real transports | `ctest --test-dir build` |
| The same unit tests in WorkerThread mode | the same programs, as tests named `*.worker` | Everything again, with the transports on a worker thread (`SONDE_THREADED=1`); `Tests.WorkerCopies` checks that each has it | `ctest --test-dir build` (runs both) |
| End-to-end smoke test (Python) | `tests/smoke_test.py`, with its parts in `tests/smoke/` (the transports; the `sonde` command on a project; every tool against the stream-player example, `sweep.py`, whose table needs an entry for each new tool) | The demo application, `sonde-bridge` and the `sonde` command (`build/sonde`) as separate processes | `python3 tests/smoke_test.py build` |
| Package test (Python) | `tests/package_test.py` | Installing Sonde, moving the install, and building and running an application against it with `find_package` | `python3 tests/package_test.py build` |
| Chaos test (only in its container) | `tests/chaos/` | Random changes to an application while random tool calls, cancellations and disconnections hit it ([below](#the-chaos-test)) | `python3 tests/chaos/run.py` |
| MCP conformance suite (needs Node) | `tests/conformance/` | MCP's official conformance suite, for 2025-11-25 and 2026-07-28, against a fixture application over HTTP ([below](#mcps-conformance-suite)) | `python3 tests/conformance/run.py build` |
| Docker test (Python) | `tests/docker_test.py` | Building against Qt 6.8 in Debian, and the container workflows in [containers.md](containers.md) | `python3 tests/docker_test.py` |
| Tool-list test (by hand; costs tokens) | `tests/tool-list/` | Whether agents with only Sonde's tools find and use the right ones, on today's list and on one with short descriptions ([its README](../../tests/tool-list/README.md), design [0039](../design/0039-testing-the-tool-list.md)) | `python3 tests/tool-list/run.py ...`; `--dry-run` checks the tasks for free |
| Tour run (by hand; costs tokens; needs Docker) | `tests/tour-run/` | Whether the guided tour works as a conversation: a guide agent follows `TOUR.md`, and a user agent, which sees only screenshots and acts through X in a container, takes it ([its README](../../tests/tour-run/README.md), design [0076](../design/0076-the-tour-with-an-agent-as-the-user.md)) | `python3 tests/tour-run/run.py`, then `report.py` on its records |
| Whole-change test (by hand; costs tokens; needs Docker) | `tests/changes/` | Whether an agent follows Sonde's workflow through a whole change: it makes a past change from the commit before it, in a copy whose commands run in a container with no network, and each step is scored ([its README](../../tests/changes/README.md), design [0127](../design/0127-whole-changes-by-agents-changing-sonde.md)) | `python3 tests/changes/run.py ...`; `--dry-run` checks the tasks without an agent |

The Python tests share `tests/mcptest.py`: `check()` and the summary, MCP clients
over HTTP and over a command's stdio, and a line reader with a timeout. They use only
the standard library.

The unit tests are built into three programs:

- `sonde_core_tests` tests `Sonde::Core` and uses only QtCore, QtNetwork and
  QtTest (no GUI). Its files: `test_types.cpp` (value types),
  `test_server.cpp` (dispatch, registries, environment variables),
  `test_toolcall.cpp` (asynchronous calls), `test_http.cpp`, `test_local.cpp`
  (transports), `test_events.cpp`, `test_objecttree.cpp` and
  `test_introspection.cpp`.
- `sonde_gui_tests` tests `Gui`, `Widgets` and `Quick` with real windows on
  Qt's `offscreen` platform. Its files include `test_windows.cpp`,
  `test_input.cpp`, `test_widgets.cpp`, `test_quick.cpp`, and
  `test_catalogue.cpp`, which keeps the tool list within its size budget and
  checks that the tool tables in `README.md` and `tools.md` name every tool and
  no other. On Windows, ctest also runs `test_dragwait.cpp` on Qt's real `windows`
  platform, one test at a time: it opens windows that take the keyboard focus.
- `sonde_cli_tests` (`tests/cli/test_cli.cpp`) tests the parts of the `sonde`
  command that start no processes, from `tools/cli/`.

### Running tests

```bash
ctest --test-dir build                         # everything (add -j8 to run in parallel)
ctest --test-dir build -R 'HttpTest\.'         # tests whose name matches a regex
ctest --test-dir build --output-on-failure     # show the output of failing tests
```

Run the whole suite with `--output-on-failure`: a test that fails once in thousands of
runs may not fail again, and without it its output is gone with the next run, which
overwrites `build/Testing/Temporary/LastTest.log`.

ctest runs each test case as its own process. To run a test program
directly, which is faster when you are iterating and easier to debug:

```bash
QT_QPA_PLATFORM=offscreen build/tests/sonde_core_tests --gtest_filter='ToolCallTest.*'
build/tests/sonde_core_tests --gtest_list_tests
```

The GUI test program sets `QT_QPA_PLATFORM=offscreen` itself if it isn't set.
To watch the GUI tests on your screen, set `QT_QPA_PLATFORM=cocoa` (macOS),
`xcb` or `wayland` (Linux), or `windows`.

## Writing tests

### The helpers

`tests/support/testsupport.h` has everything needed to talk to a server from
a test, without starting another process:

| Helper | Use |
|--------|-----|
| `waitUntil(predicate, timeoutMs)` | Run the event loop until the predicate is true. Use it instead of `sleep`. |
| `spin(ms)` | Run the event loop for a fixed time. Only use it when you need *nothing* to happen, e.g. to check that no notification arrives. |
| `uniqueName(prefix)` | A local socket name no other test uses. |
| `LocalClient` | An MCP client over the local socket: `initialize()`, `request()`, `callTool()`, `callToolText()`, `notify()`, `sendRaw()`, `notifications()`, `waitForNotification()`. |
| `HttpClient` | An MCP client over HTTP: `initialize()`, `request()`, `post()`. |
| `http()`, `rawHttp()` | Send one HTTP request, or exact raw bytes (for malformed requests and pipelining). |
| `SseStream` | Open `GET /mcp` and collect the server-sent events. |
| `resultText(result)` | The text blocks of a tool result, joined. |

`tests/support/jsonschema.h` checks JSON against the subset of JSON Schema
Sonde's own schemas use; the event-schema tests hold each built-in source's
events to the schema it advertises (design 0075).

`tests/support/testobject.h` defines `TestObject`, a `QObject` with
properties of many types, an enum, a flags type, slots and invokable methods,
for introspection and conversion tests.

`tests/gui/guifixture.h` defines `GuiTest`: a fixture with a server that has
all tools and integrations installed, a widget form (`edit`, `button`,
`check`, `slider`, `list`, `hiddenLabel`, and a `Ctrl+K` shortcut) and a QML
window (`box`, `input`). It provides `call()`, `text()` and `fails()`
shortcuts for calling tools.

### An example

```cpp
#include <sonde/server.h>

#include "testsupport.h"

#include <gtest/gtest.h>

using namespace Sonde;
using namespace SondeTest;

TEST(MyFeature, EchoToolReturnsItsArgument)
{
    Server server;
    const QString name = uniqueName(QStringLiteral("myfeature"));
    ASSERT_TRUE(server.listenLocal(name));

    ToolDefinition def;
    def.name = QStringLiteral("echo");
    server.addTool(def, [](const QJsonObject &args) {
        return ToolResult::text(args.value(QStringLiteral("text")).toString());
    });

    LocalClient client(name);
    client.initialize();
    EXPECT_EQ(client.callToolText(QStringLiteral("echo"), {{QStringLiteral("text"), QStringLiteral("hi")}}),
              QStringLiteral("hi"));
}
```

Add a new test file to the `sonde_add_test(...)` list in
[tests/CMakeLists.txt](../../tests/CMakeLists.txt).

### Tips and traps

- **Everything is asynchronous.** Sockets, queued log events and timers only
  move forward when the event loop runs. If a check fails because "nothing
  happened", wrap the condition in `waitUntil`.
- **Never use fixed sleeps to wait for something.** They make tests slow and
  flaky. `waitUntil` returns as soon as the condition is true.
- **Use `uniqueName()` for local sockets.** ctest runs tests in parallel, and
  two tests using the same name will interfere.
- **Some state is process-wide:** the GUI integration registry, the object
  tree providers, and the Qt message handler. Only one `LogEventSource` can be
  active at a time, and each `GuiTest` server creates one, so don't create
  another `LogEventSource` inside a `GuiTest`. Providers you register in a
  test stay registered for the rest of that test program, so register them
  under a test-specific key and reset them at the end, as
  `ObjectTreeTest.ProvidersAddAndReplace` does.
- **Test the error paths too.** Most branches in this code are error handling,
  and the coverage target expects them to be exercised: wrong argument types,
  unknown objects, closed windows, malformed HTTP.
- **Reproduce a timing failure under load with a load that can't outlive the
  command.** A failure seen only on a busy CI runner often shows up locally
  when every core is busy. Start the load so it ends by itself or with the
  shell, and check afterwards that nothing is left (`pgrep yes`); a load
  started in a subshell and killed by `jobs -p` once left 32 processes running.
  macOS has no `timeout`:

  ```bash
  for i in 1 2 3 4 5 6 7 8; do sh -c 'yes >/dev/null & p=$!; sleep 120; kill $p' & done
  ```

- **A test that sends a thread SIGSEGV must keep that thread out of
  ThreadSanitizer's runtime.** TSan calls the handler for SIGSEGV at once,
  wherever the thread is, even inside its own runtime holding its lock: in an
  intercepted `clock_gettime()`, say. The crash record's handler then waits
  for that lock at its first atomic, for ever. See `faultAndSpin()` in
  `tests/core/crash_child.cpp`, which calls nothing and isn't instrumented.

- **Give `gtest_discover_tests` no list in `PROPERTIES`.** CMake before 4.4
  splits a value such as `ENVIRONMENT "A=1;B=1"` into separate arguments of
  `set_tests_properties`, which loses `B` and every property after it, with
  no warning. Keep each value to one item: `sonde_add_test` puts its second
  variable in `ENVIRONMENT_MODIFICATION`. Until
  2026-12-28 every `.worker` test ran in the main thread on Linux CI's CMake
  3.31 and in the GCC image's 4.3; `Tests.WorkerCopies` now fails if one does.
  `sonde_add_test` also passes `NO_PRETTY_VALUES`: without it CMake 3.31
  names a test with a name generator after its printed parameters, which for
  a `const char *` are addresses that change from run to run.
- **Bug fix? Write the failing test first.** It proves the bug, and proves
  the fix.
- **QtTest is available** (`QSignalSpy`, `QTest::qWaitForWindowExposed`,
  `QTest::qWaitFor`, ...), but GoogleTest is the test framework: use `TEST`,
  `TEST_F` and `EXPECT_*`.
- **moc and `Q_PROPERTY(... MEMBER ...)` with a `QFlags` type** generate code
  that doesn't compile. Use `READ`/`WRITE` functions for flags properties.

## Coverage

```bash
cmake -S . -B build-cov -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSONDE_COVERAGE=ON -DSONDE_BUILD_EXAMPLES=OFF
cmake --build build-cov
cmake --build build-cov --target coverage
```

The `coverage` target runs all unit tests, then prints a per-file table for
the library sources (not tests, examples or the bridge). It also writes an HTML
report that shows each line's hit count: open
`build-cov/coverage/html/index.html`.

The project's bar is **at least 80% line coverage** of the libraries. It is
currently about 97%. A change should not lower coverage noticeably: new code
comes with tests for its success and error paths. The remaining gaps are
mostly paths behind long timers (the 15-second SSE ping, 30-minute session
expiry) and defensive branches that cannot be reached from outside.

Coverage needs Clang. The `coverage` target uses `llvm-cov` and
`llvm-profdata` (from Xcode on macOS, or from your LLVM installation).

## Static analysis with clang-tidy

```bash
cmake --build build --target clang-tidy
```

This runs clang-tidy over every `.cpp` file under `src`, `tools`, `examples`
and `tests`, using the configuration in [.clang-tidy](../../.clang-tidy). That
configuration enables the `bugprone`, `cert`, `clang-analyzer`, `concurrency`,
`cppcoreguidelines`, `misc`, `modernize`, `performance`, `portability` and
`readability` check groups, and **any finding fails the target**. The file
lists the checks that are switched off, with the reason for each. Most clash
with ordinary Qt code (parent-owned `new`, `QStringLiteral`, implicit
`QPointer` to bool).

**A clean file isn't checked twice.** `tools/tidy_cache.py` sits between
`run-clang-tidy` and clang-tidy, and skips a file whose last check found
nothing and whose input hasn't changed: the file preprocessed with its
compile command (so every header it includes, with comments, so a `NOLINT`
counts too), the compile command itself, every `.clang-tidy` above it, and
clang-tidy's version. A file with findings is checked every time. A full run
takes about a minute here and several in CI; after a small change, a few
seconds. The cache is `build/tidy-cache`; delete it to check everything
again, or configure with `-DSONDE_CLANG_TIDY_CACHE=OFF` to do without it. CI
keeps it between runs.

Two limits keep functions readable:
- **Cognitive complexity of at most 25** (`readability-function-cognitive-complexity`).
- **At most 120 lines** per function (`readability-function-size`).

Nested lambdas count towards the function that contains them. So a tool
is written as named functions (a handler, plus an `install...()` that registers
it), not as one long installer full of lambdas. See `src/core/introspectiontools.cpp`
for the pattern.

When clang-tidy reports something:

1. **Fix the code.** This is almost always the right answer.
2. If the finding is wrong for this one line, suppress it on that line with
   the reason:
   ```cpp
   // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access): QKeySequence has no at(); i < count()
   ```
   A `NOLINT` without a reason will not pass review.
3. Only change `.clang-tidy` if a check is wrong for the whole project, and
   explain why in the comment at the top of that file.

**Be careful with `-fix`.** clang-tidy can rewrite code automatically
(`run-clang-tidy -fix`), but review every change it makes before committing.
In this project an automatic `cppcoreguidelines-prefer-member-initializer` fix
once changed `LogEventSource` so that a second, inactive instance believed it
was active. Its destructor would then have removed the first instance's
message handler. Commit or stash your work before running `-fix`, so you can
diff the result.

## Sanitizers

The compiler's sanitizers find undefined behaviour and memory errors that
tests alone can miss. Run the whole suite under each before a release, and
after any change to parsing, number conversion, or object lifetimes:

```bash
# Undefined behaviour: overflow, out-of-range conversions, bad casts, ...
cmake -S . -B build-ubsan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSONDE_BUILD_EXAMPLES=OFF \
      -DCMAKE_CXX_FLAGS="-fsanitize=undefined,float-cast-overflow -fno-sanitize-recover=all" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=undefined"
cmake --build build-ubsan && ctest --test-dir build-ubsan

# Memory errors: use after free, use after scope, buffer overflows
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSONDE_BUILD_EXAMPLES=OFF \
      -DCMAKE_CXX_FLAGS="-fsanitize=address -fno-omit-frame-pointer" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address"
cmake --build build-asan && ASAN_OPTIONS=detect_leaks=0 ctest --test-dir build-asan

# Data races: ThreadSanitizer (works with a normal, uninstrumented Qt; see below)
cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSONDE_BUILD_EXAMPLES=OFF \
      -DCMAKE_CXX_FLAGS="-fsanitize=thread" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread"
cmake --build build-tsan && QT_QPA_PLATFORM=offscreen ctest --test-dir build-tsan
```

ThreadSanitizer usually needs every library built with it, because it can't
see the locking inside uninstrumented code, Qt's event queue included. Sonde
gets around that: whatever it hands from one thread to another goes through
`HomeLink`, which takes a mutex TSan can see on both sides. So TSan runs
against a normal Qt. Hand-overs of your own (a `QMetaObject::invokeMethod`
carrying data from another thread) should go through `HomeLink` too, or TSan
will report them.

Any report is a bug, in test code as much as in the library. Undefined
behaviour often "works" on one machine: an out-of-range `double` to
`quint64` cast happens to saturate on Apple silicon, for example. That is why a
passing test is not proof that none is there.

### ThreadSanitizer on every pull request

Against a normal Qt, TSan only sees the hand-overs that go through
`HomeLink`. ThreadSanitizer runs on every pull request and every push to `master` (the tsan job in
[ci.yml](../../.github/workflows/ci.yml)), and every Sunday and by hand from the Actions tab
([tsan.yml](../../.github/workflows/tsan.yml)), against Qt 6.8's qtbase and
qtdeclarative built with ThreadSanitizer too, so it sees Qt's own locking and
event queue as well ([design 0032](../design/0032-threadsanitizer-in-ci.md)):

- **The image,** `ghcr.io/asgeir/sonde-tsan-qt:6.8.5`, comes from
  [tests/tsan/Dockerfile](../../tests/tsan/Dockerfile), for amd64 and for arm64
  (Apple silicon): each is built on a runner of its own kind, since TSan can't run
  under emulation, and one tag names both. Building it takes
  hours, so [tsan-image.yml](../../.github/workflows/tsan-image.yml) does it
  only by hand and when the Dockerfile changes on master. Run by hand from a
  branch, it publishes `6.8.5-<branch>`, which the TSan workflow can be
  pointed at, so a change to the image is tried before it replaces the one in
  use. A push to a branch uses the branch's own image if it has one, and
  master's otherwise.
- **The run** builds `build-tsan/` with `-fsanitize=thread`, through ccache,
  whose directory (`build-tsan-ccache/`) CI keeps between runs. Then it runs
  the unit tests (each in both threading modes), the smoke test with and
  without `SONDE_THREADED=1`, side by side, and the
  [chaos test](#the-chaos-test). The smoke test
  calls every tool against the stream-player example, on an object of a
  worker thread among others, so a tool that reads one from the main thread
  is reported (design [0060](../design/0060-every-tool-on-worker-threads.md)).
  Every process, the applications the smoke test starts
  included, writes its reports to `build-tsan-out/tsan.<pid>`. Any report
  fails the run; each is an error annotation on the summary page, naming its
  first frame in Sonde, and the files are in the run's `tsan-reports`
  artifact.
- **Locally,** with Docker: `python3 tests/tsan/run.py`. To check a fix
  without the whole run, `--tests REGEX` runs only the unit tests whose names
  match, in both threading modes, and neither the smoke test nor the chaos
  test: `python3 tests/tsan/run.py --tests 'TraceTest'`. On a Linux host,
  first `sudo sysctl vm.mmap_rnd_bits=28`: TSan can't start with more address
  randomisation, and Docker stops it working around that itself. Where the image
  has no build for your machine, build one (about 40 minutes on an Apple silicon
  Mac) and use it: `docker build -t sonde-tsan-qt:local tests/tsan`, then
  `python3 tests/tsan/run.py --image sonde-tsan-qt:local --no-pull`.
- **Slower tests.** Under TSan the tests run several times slower, so the run
  raises the per-test limit (`-DSONDE_TEST_TIMEOUT`, 60 s by default) and the
  smoke test's (`SONDE_SMOKE_TIMEOUT`, 300 s). A test that fails only under
  TSan's slowness still has a timing assumption to fix.
- **Suppressions,** in [tests/tsan/tsan.supp](../../tests/tsan/tsan.supp),
  are only for races in Qt itself that Sonde reaches by using Qt as
  documented: three so far, in Qt Network, Qt Widgets and Qt Core. Each
  names the Qt function the race is in, never a library, and says what the
  race is. Qt is instrumented, so "it's inside Qt" is not enough: check that
  Qt's code is on both sides and that Sonde used Qt as documented. A false
  positive is avoided rather than suppressed where Qt allows it (the image
  turns off PCRE2's JIT with `QT_ENABLE_REGEXP_JIT=0`).

## Fuzzing

A *fuzzer* calls the code with millions of generated inputs. It keeps the
inputs that reach new code, mutates them, and stops when one makes the program
crash or trips a sanitizer. It finds the inputs nobody thinks of writing a
test for. Sonde uses [libFuzzer](https://llvm.org/docs/LibFuzzer.html) for
the code that reads what clients send, and the records of crashes:

| Target | What it feeds | What it checks |
|--------|---------------|----------------|
| `fuzz_http_parser` | Raw bytes to `Http::parseRequest` (as a stream of pipelined requests), `decodeChunked` and `bearerTokenMatches` | No crash or UB. Nothing is consumed unless a request completes, every complete request consumes input, bodies stay within the limit, and errors are 4xx |
| `fuzz_jsonrpc` | Lines of JSON to `ServerPrivate::handleMessage`, with the introspection tools, an event source and an echo tool installed | No crash or UB. Every request gets at most one reply, and every request other than `tools/call` is answered before `handleMessage` returns |
| `fuzz_json_variant` | JSON to `ObjectTree::jsonToVariant` for 20 property types, then back with `variantToJson`; the same text as an object spec to `ObjectTree::find` | No crash or UB |
| `fuzz_crash_record` | Text to `CrashReport::parse`, and an ELF file with a stack to the unwinder that reads crash records | No crash or UB. Every frame has a module or none, and there are at most 64 |

Apple's clang doesn't include libFuzzer, so the fuzzers are built and run in
a Debian container. You need Docker:

```bash
python3 tests/fuzz/run.py                 # all targets, 60 s each
python3 tests/fuzz/run.py --seconds 600 fuzz_jsonrpc
python3 tests/fuzz/run.py --seeds         # each seed once, as CI does
```

The script builds the `sonde-fuzz` image from
[tests/fuzz/Dockerfile](../../tests/fuzz/Dockerfile), then runs each target
with AddressSanitizer and UndefinedBehaviorSanitizer. The inputs a run finds
interesting are kept in `build-fuzz/corpus/<target>/` and reused next time,
so later runs start where earlier ones stopped. The hand-written starting
inputs ("seeds") are in `tests/fuzz/corpus/<target>/` and are always included.

CI's fuzz job builds the targets and runs each on its seeds, so a change that breaks a
target, or a check in it that is out of date, fails there. It doesn't look for new inputs:
run the fuzzers yourself when you change what they feed. A new target needs at least one
seed.

When a target crashes, the script prints the report and the input is saved in
`build-fuzz/crashes/`. To reproduce it:

```bash
docker run --rm -v "$PWD/build-fuzz:/out" sonde-fuzz build/tests/fuzz/fuzz_jsonrpc /out/crashes/<file>
```

Then fix it like any other bug:

1. Write a unit test that fails with the crashing input (shortened by hand to
   what matters).
2. Fix the bug.
3. Copy the crashing input into `tests/fuzz/corpus/<target>/` with a name
   that says what it was, so every later run tries it first.

On Linux with clang you can also build the fuzzers directly:
`CC=clang CXX=clang++ cmake -S . -B build-fuzz-native -DSONDE_BUILD_FUZZERS=ON`.
The option compiles the whole library with `-fsanitize=fuzzer-no-link,address,undefined`,
so use a separate build directory.

**Adding a target:** add `fuzz_<name>.cpp` to `tests/fuzz/`, with an
`extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)`
function. Add `sonde_add_fuzzer(fuzz_<name>)` to
[tests/fuzz/CMakeLists.txt](../../tests/fuzz/CMakeLists.txt), put a few
seeds in `tests/fuzz/corpus/fuzz_<name>/`, and add the name to `TARGETS` in
`run.py`. Check invariants with `std::abort()`, not `assert`, so they also
work in a release build. Keep per-input work small: a slow target explores
less. Shared state such as a `QCoreApplication` goes in a static fixture,
created once.

Run the fuzzers for a few minutes after any change to `httpparser.cpp`,
JSON-RPC dispatch, argument validation, or the JSON conversion code.

## The chaos test

The *chaos test* (design [0029](../design/0029-randomised-tests.md)) changes a
running application at random (widgets, Qt Quick items, windows, models, short
stalls of the main thread) while clients call tools with arguments drawn from
their schemas, cancel calls and disconnect. After every step it checks that
each request got exactly one well-formed answer (a cancelled one none, or over
HTTP error `-31004`), and that a tool's failure is a tool error, not a protocol
error. At the end it checks that the main thread
answers and nothing is left behind.

**It runs only in a disposable container,** never on your machine: nobody has
read what a given seed will do. The program is built only with
`SONDE_BUILD_CHAOS`, which a normal build leaves off, and refuses to start
without its image's marker.

```bash
python3 tests/chaos/run.py                         # 3 fixed + 3 random seeds, both modes, 300 steps
python3 tests/chaos/run.py --variant address 42    # one seed, with AddressSanitizer and UBSan
python3 tests/chaos/run.py --steps 1000 --random 10
mise run chaos
```

`run.py` builds the image (`sonde-chaos-none` or `-address`) and
runs the seeds in one new container, with `--rm`, no network, no
capabilities, no new privileges, a read-only root filesystem, and limits on
memory, CPUs and processes. Only `build-chaos-out/` is mounted.

- **Each run reports what it did** (calls, tool errors, cancellations,
  disconnections, changes to the application), so a run that passed because
  nothing happened shows.
- **A failure prints the seed** and the last 200 operations, as JSON lines,
  also in `build-chaos-out/`. Rerun it with `python3 tests/chaos/run.py
  --modes 1 <seed>` (the mode it failed in). The timing isn't reproducible, so
  a seed may not fail every time; the operation log is what turns the bug
  into an ordinary test, which is where a chaos failure should end up.
- **A crash prints a backtrace** of the thread that crashed, with the
  function and line of each of Sonde's frames, in place of the operation log,
  which a crashed run can't write. Builds with a sanitizer leave crashes to it.
- **CI runs it on every push** (the `chaos` job), and nightly with
  AddressSanitizer (the Chaos workflow, which can also be run by hand with
  another variant).
- **ThreadSanitizer runs it against the Qt built with it,** in the
  [TSan job](#threadsanitizer-on-every-pull-request), on every pull request: after the unit and
  smoke tests, `tests/tsan/run.py` runs seeds 1 to 3 and three random ones, in
  a second container of the same image, locked down as `run.py` locks its own.
  For a longer run, run the Chaos workflow's `thread` variant, or
  `python3 tests/tsan/run.py --chaos-steps 800 --chaos-random 16`
  (design [0060](../design/0060-every-tool-on-worker-threads.md)). To run
  again a seed that failed in CI, under TSan, add `--chaos-seed SEED`, with
  the seed the log names; `--chaos-only` skips the build and the other tests
  when `build-tsan/` is already built.
- **Worker threads:** the application has objects on two threads with an event
  loop and one without, found through a roots provider; the changes create,
  delete and move them, keep their threads busy, and emit a main-thread
  object's signal from the thread pool.

## MCP's conformance suite

[MCP's conformance suite](https://github.com/modelcontextprotocol/conformance) tests a
server over HTTP, scenario by scenario, and checks every message it sends against the
specification's schema. Sonde writes its protocol code by hand, so this is what checks it
against the specification (design [0089](../design/0089-the-conformance-suite.md)).

```bash
python3 tests/conformance/run.py build                          # both revisions
python3 tests/conformance/run.py build --revision 2026-07-28
python3 tests/conformance/run.py build --scenario tools-call-with-progress --revision 2025-11-25
```

It needs Node and npm. The first run installs the suite's pinned version into
`tests/conformance/node_modules`. It is not in the pre-push hook: run it when you change
the protocol code (`dispatch.cpp`, `modern.cpp`, the transports). CI runs it in the Linux
`test` job.

- **The fixture,** `sonde-conformance-fixture` (`tests/conformance/fixture.cpp`), registers
  the tools and resources the scenarios call, with the names the suite's reference server
  uses, through the public API only.
- **The scenarios** are those each revision requires (`--requirements`). Scenarios the
  suite runs without scoring, such as the tasks extension, are printed but can't fail.
- **What Sonde fails** is in `expected-2025-11-25.yaml` and `expected-2026-07-28.yaml`,
  each entry with its reason: not offered (prompts, sampling, elicitation, multi
  round-trip requests), API gap (none now), or bug. The suite fails the run
  when an entry passes, so a fix removes its entry. It counts a warning, a SHOULD, as a
  failure.
- **A new version of the suite** goes in a commit of its own: change the version in
  `tests/conformance/package.json`, run `npm install` there to update the lock, and run
  the suite.

## Documentation comments

```bash
cmake --build build --target docs
```

This runs Doxygen with the [Doxyfile](../../Doxyfile) configuration and writes
HTML to `build/docs/html/index.html`. Each published release also puts
them on the website, under [api/](https://asgeir.github.io/sonde/api/), with the release's version ([docs.yml](../../.github/workflows/docs.yml)). **Every class, function, member variable
and enum value must have a doc comment**, including private and internal ones.
Any undocumented entity, or a malformed comment, fails the target. Test case
bodies (`TEST`, `TEST_F`) are exempt; fixtures and helpers in test files are not.

The style used throughout:

```cpp
/// @brief One sentence saying what it does.
///
/// Optional details: when to use it, what to watch out for.
/// @param name   Only when the meaning isn't obvious from the name.
/// @return       Only when it isn't obvious.
QString describe(const QObject *object);

int count = 0;  ///< Short description, for members.
```

Each source file starts with a `/// @file` block saying what the file is for.

The guides in `docs/` are not processed by Doxygen, because it cannot
resolve their GitHub-style section links. The reference's front page is
[docs/api-reference.md](../api-reference.md), which avoids Markdown links
for that reason.

> **Doxygen 1.18.0 on Apple silicon:** it crashes with "Bus error" (exit
> status 138) in most runs, in its comment scanner. Homebrew's build and
> Doxygen's own both do; 1.17.0 doesn't. So `mise.toml` and CI use 1.17.0,
> and CMake warns when it finds 1.18.0 on a Mac with Apple silicon. The bug
> is [fixed for 1.19.0](https://github.com/doxygen/doxygen/issues/12326),
> not yet released; move both to it when it is. Homebrew
> has only 1.18.0: install Doxygen with `mise install`, or from
> [Doxygen's releases](https://github.com/doxygen/doxygen/releases/tag/Release_1_17_0).
> If `build/` was configured with another Doxygen, find it again with
> `cmake -U DOXYGEN_EXECUTABLE -S . -B build`.

Update the guides your change touches, in the same change
([CONTRIBUTING.md, "Changing the documentation"](../../CONTRIBUTING.md#changing-the-documentation)).

## Worked example: adding a tool

Suppose we want a `clipboard_text` tool that returns the clipboard's text.
It needs QtGui, so it belongs in `src/gui/` (see
[architecture.md, "Where to put new code"](architecture.md#where-to-put-new-code)).

**1. Write the tool.** Add it to `installWindowTools()` in
`src/gui/windowtools.cpp`, following the other tools there:

```cpp
// --- clipboard_text -------------------------------------------------------
{
    ToolDefinition def;
    def.name = QStringLiteral("clipboard_text");
    def.title = QStringLiteral("Clipboard text");
    def.description = QStringLiteral("The text currently on the clipboard (empty if it holds no text).");
    def.annotations = QJsonObject{{QStringLiteral("readOnlyHint"), true}};
    server.addTool(def, [](const QJsonObject &) {
        return ToolResult::text(QGuiApplication::clipboard()->text());
    });
}
```

Write the description for the AI that will read it. Say what comes back and
what happens in the edge cases.

**2. Test it.** In `tests/gui/test_windows.cpp`:

```cpp
TEST_F(GuiTest, ClipboardText)
{
    QGuiApplication::clipboard()->setText(QStringLiteral("copied"));
    EXPECT_EQ(text(QStringLiteral("clipboard_text")), QStringLiteral("copied"));
}
```

**3. Document it.** Add the tool to the table in
[tools.md](tools.md#the-built-in-tools) and in the repository README.

**4. Check everything** with the list in [Before you ask for review](#before-you-ask-for-review).

## Worked example: fixing a bug

Suppose `input_keys` with `"é"` types `É`. This really happened. The process:

1. **Reproduce it in a test.** In `tests/gui/test_input.cpp`, the
   `KeyPressAndShortcuts` test presses `é` and expects the line edit to contain
   `é`. Run it and see it fail:
   ```bash
   cmake --build build && build/tests/sonde_gui_tests --gtest_filter='GuiTest.KeyPressAndShortcuts'
   ```
2. **Find the cause.** `textForKey()` in `src/gui/inputtools.cpp` lower-cased
   ASCII letters only. Qt key codes for letters are always upper case, so the
   non-ASCII branch returned `É`.
3. **Fix it** with the smallest change that makes the test pass. Here, apply
   the Shift rule to non-ASCII characters too.
4. **Run the whole suite**, clang-tidy and docs, not just the one test.

## Debugging tips

- **Call tools by hand** with `build/sonde <tool> '<json>'`
  (see [using.md](using.md#trying-it-by-hand)).
- **See the protocol traffic.** Use the curl commands in
  [using.md](using.md#trying-it-by-hand), or the MCP Inspector.
  For the local socket, pipe JSON lines through the bridge:
  ```bash
  printf '%s\n' '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"me","version":"1"}}}' \
                 '{"jsonrpc":"2.0","id":2,"method":"tools/list"}' \
    | build/tools/bridge/sonde-bridge sonde-widgets-demo
  ```
  The bridge waits for the answers before it exits.
- **Sonde's own warnings** start with `Sonde:` and go through `qWarning()`, so
  they also show up in `event_read`.
- **Debug one test** in a debugger:
  ```bash
  lldb -- build/tests/sonde_core_tests --gtest_filter='HttpTest.ChunkedBodies'
  ```
  (`gdb --args ...` on Linux.)
- **A GUI test only fails on the offscreen platform?** Run it with your real
  platform (see [Running tests](#running-tests)) to see what happens on screen.
- **Widget or item not found?** Call `object_tree` with `visibleOnly: false`.
  Hidden objects are left out by default.

## Before you ask for review

Run all of these and make sure they pass:

```bash
mise run check                               # formatting, build, tests, smoke test, clang-tidy, Doxygen, links
mise run gcc                                  # the newest GCC, optimised, and the unit tests (needs Docker)
cmake --build build-cov --target coverage    # coverage still at or above the bar
```

`mise run check` is what the pre-push hook runs, so a push runs it for you.
`mise run docker-test` (Debian's Qt 6.8 and the container workflows) is for a
change to the containers' code or guide. Without mise, run
`python3 tools/check.py pre-push`. The individual commands are
`cmake --build build`, `ctest --test-dir build`, `python3 tests/smoke_test.py build`,
`cmake --build build --target clang-tidy`, `cmake --build build --target docs`
and `python3 tests/check_links.py`, `tests/check_coverage.py` (every
header, `sonde` command, environment variable and CMake option is in a user
guide, and every new changelog entry links to one) and `tests/check_site.py`
(the website's pages, redirects and `llms-full.txt`; with `--dist`, the built
site).

**New C++ needs GCC, and Linux-only C++ needs clang 23, before you push.**
A Mac's hooks build with Apple Clang, so two kinds of failure only show up in
CI ([design 0104](../design/0104-adopting-the-project-workflow.md)):
- GCC warns about things clang doesn't, such as a test's local named like a
  member of its fixture (`button`, `edit`, `name`; `GuiTest` has many), which
  `-Wshadow` makes an error. `mise run gcc` builds everything with the newest
  GCC, optimised, in the `sonde-gcc` image, and runs the unit tests, as CI's
  gcc job does. Its build is kept in a Docker volume, so a run after the first
  compiles only what changed.
- Code under `#if Q_OS_LINUX` isn't compiled on a Mac at all. CI's lint job
  builds it with clang 23 and its warnings, and checks it with clang-tidy 23,
  which has checks older ones lack. [tests/lint/Dockerfile](../../tests/lint/Dockerfile)
  does the same:

  ```bash
  docker build -t sonde-lint tests/lint
  docker run --rm -v "$PWD":/src:ro -v sonde-lint-build:/build sonde-lint
  ```

  It uses CI's Qt (the newest 6.12, installed with aqtinstall), since
  clang-tidy finds things in Qt 6.8's headers that it doesn't in 6.12's. The
  volume keeps the build and clang-tidy's cache between runs.

A third kind is rarer: GCC gives some warnings only when it optimises, and a new
GCC has new ones, a few of them false. Each would stop the build of a user with
that GCC, so CI's gcc job builds everything optimised with Fedora's GCC 16 and
runs the unit tests. `mise run gcc` is the same job, from
[tests/gcc/Dockerfile](../../tests/gcc/Dockerfile); without mise:

```bash
docker build -t sonde-gcc tests/gcc
docker run --rm --init -v "$PWD":/src:ro -v sonde-gcc-build:/build sonde-gcc
```

Write the code so that GCC sees what it missed, rather than turning the warning off.

If you touched parsing, number conversion or object lifetimes, also run the
[sanitizers](#sanitizers). If you touched the HTTP parser, dispatch or JSON
conversion, run the [fuzzers](#fuzzing) for a few minutes too.

Then check your change against [reviewing.md](reviewing.md). The reviewer
will.

## Continuous integration

[.github/workflows/ci.yml](../../.github/workflows/ci.yml) runs on every pull
request and every push to `master`. It catches what the hooks can't: other
platforms, other Qt versions, and pushes or pull requests made without the
hooks. Open a pull request for a branch to have it checked.

Its first job, changes ([tools/ci_changes.py](../../tools/ci_changes.py),
[design 0097](../design/0097-faster-checks.md)), says what a change needs:

- **A pull request that changes only documentation** runs lint alone, which checks
  the links, the guide coverage, the skills and the website. The other jobs are
  skipped. Documentation is `docs/`, `site/`, Markdown
  anywhere, `LICENSE` and the issue templates, except the Markdown that tests read:
  the skills, the examples', `README.md` and `docs/guide/tools.md`.
- **A push to `master`** only builds, in the jobs with a compiler cache, and runs lint,
  when master's tree is the one the merged pull request's checks passed on, as it is when
  the pull request was up to date with `master`. The build keeps the caches fresh: a pull
  request can read the caches `master` saved, but not another pull request's. Otherwise,
  and when run by hand, everything runs.
- **The hosted macOS leg** of test runs on `master`, and on a pull request only from a
  fork or with the label `macos`. GitHub's macOS runners are scarce, and the
  maintainer's pre-push hook has already built and tested the commit on a Mac: it posts
  a commit status, `macos-local`, which ci-ok takes in place of the hosted leg (below,
  [design 0157](../design/0157-a-macos-result-from-the-maintainers-mac.md)). On `master`
  the leg runs in full when the merged pull request had `macos-local` rather than the
  hosted leg, so every release has had a clean macOS run.

The last job, ci-ok, needs all the others, and passes when each passed or was skipped:
it is the one check `master` requires. On a pull request without the hosted macOS leg,
it also needs a `success` status called `macos-local` on the pull request's head commit,
and says which macOS result it took. (A job's own check can't be: GitHub doesn't
expand a skipped matrix job, so `test (Linux, ...)` never reports when it is skipped.)

| Job | Runs | Where |
|-----|------|-------|
| test (its legs are `LEGS` in `tools/ci_changes.py`) | `tools/check.py test` (build, unit tests, and the smoke test with and without `SONDE_THREADED=1` side by side; on Windows one after the other, with `SONDE_SMOKE_SERIAL=1`, as side by side they starved each other there ([0097](../design/0097-faster-checks.md#implementation-notes))), then the package test (`tests/package_test.py`), again with a shared build on Linux; on Linux, MCP's conformance suite ([below](#mcps-conformance-suite)) | Linux with Qt 6.8 and GCC, macOS with Qt 6.12 and Apple Clang, Windows with Qt 6.8 and MSVC |
| packages | the libraries in Debug, Release beside them, and shared, each with the package test | Windows with Qt 6.8 and MSVC |
| lint | design documents, changelog and secrets, format check, link check, clang-tidy and Doxygen, with the versions the hooks use (clang-format 23.1.5, LLVM 23, Doxygen 1.17.0) | Linux with Qt 6.12 and Clang 23 |
| gcc | everything built optimised (`RelWithDebInfo`) with the newest GCC, then the unit tests ([the newest GCC](#before-you-ask-for-review)) | Fedora 44 with its Qt 6.11 and GCC 16, in a container |
| chaos | the chaos test, 3 fixed and 3 random seeds in both threading modes, in its container ([the chaos test](#the-chaos-test)) | Linux |
| fuzz | the [fuzzers](#fuzzing) built, and each run on its seeds (`tests/fuzz/run.py --seeds`) | Linux, in a container |
| docker | `tests/docker_test.py`: `sonde-bridge` and the demos built against Debian's packaged Qt 6.8, and the container workflows. All of Sonde and the unit tests there run weekly, in the Qt next workflow (`--full`) | Linux |
| tsan | the unit, smoke and chaos tests under ThreadSanitizer ([below](#threadsanitizer-on-every-pull-request)) | Linux, in a container |

- **The `macos-local` status:** `tools/check.py pre-push`, when its checks pass on
  macOS, posts it for the commit being pushed, if that is `HEAD` and nothing tracked has
  changed since (`tools/macos_status.py`). A process of its own waits up to two minutes
  for GitHub to have the commit, then posts it with `gh`'s token, so it needs `gh`
  signed in with push access; it logs to `build/macos-local-status.log`. The status's
  description names the macOS, Qt and compiler versions. It vouches for that Mac as it
  is, not for a clean one. A push with `--no-verify`, or from Linux or Windows, posts
  nothing: add the label `macos` instead. A status that comes after ci-ok ran needs
  ci-ok run again; with code changes it rarely does, as ci-ok waits for the other jobs.
- **A hosted macOS job cancelled without running a step,** after about 15 minutes, got
  no runner: GitHub had no macOS arm64 machine free. Its annotations say so: "The job
  was not acquired by Runner of type hosted even after multiple attempts", and "Due to
  capacity constraints, jobs targeting macOS arm64 runners may experience longer queue
  times". No setting of the repository or the account changes it. Run the failed jobs
  again later, from the run's page ("Re-run failed jobs"). On 2026-12-29 every master
  push's macOS job was cancelled this way, five in a row, until a re-run started by hand
  found a runner.
- **Rules on `master`:** a change reaches `master` only through a pull
  request, merged with "Squash and merge" or "Rebase and merge" (no merge
  commits: the history stays linear), once ci-ok passes (every job passed, or was
  skipped as above) and its review threads are resolved. Nobody
  pushes to `master` directly, force-pushes or deletes it; the repository's
  admins can merge a pull request whose checks haven't passed, for an
  emergency. Release tags (`v*`) can't be moved or deleted.
- **More workflows:** [chaos.yml](../../.github/workflows/chaos.yml)
  runs longer chaos tests under AddressSanitizer every night;
  [tsan.yml](../../.github/workflows/tsan.yml) runs the unit, smoke and chaos
  tests under ThreadSanitizer every week, against a Qt built with it, as ci.yml's
  tsan job does for each pull request
  ([ThreadSanitizer on every pull request](#threadsanitizer-on-every-pull-request));
  [qt-next.yml](../../.github/workflows/qt-next.yml) tests against Qt's
  next release every week ([Qt's next release, weekly](#qts-next-release-weekly)); and
  [docs.yml](../../.github/workflows/docs.yml) publishes the documentation
  website, <https://asgeir.github.io/sonde/>, when a release is published
  ([The website](#the-website)): the guides, the walkthroughs, the design
  documents and the changelog, built with Astro Starlight, `llms.txt` and
  `llms-full.txt` for agents, and the API reference under `api/`. A push that
  changes the docs builds the site without publishing it, as a check. Both
  can also be run by hand from the Actions tab.
- **Caches:** the Linux and macOS jobs compile through ccache, and the Windows
  jobs through sccache, with the debug information in each object (`/Z7`), and lint keeps
  clang-tidy's cache of clean files (`build/tidy-cache`) between runs, so a
  push that changes a few files checks only those. Both are keyed so a new
  compiler or LLVM starts afresh.
- **Missing tools fail in CI.** Locally, `check.py lint` skips clang-tidy or
  Doxygen when CMake didn't find them, and the Docker test skips without
  Docker. CI sets `SONDE_REQUIRE_TOOLS=1`, which turns those skips into
  failures, so a broken install can't pass as green.
- **Why a job failed** is on the run's summary page: `check.py` also prints a
  failing step's output as an error annotation there. The full logs need a
  GitHub sign-in.
- **A test that fails now and then is a bug, not noise.** When unit tests
  fail, `check.py` shows each failed test's own output, then runs the failed
  ones again on their own. The step fails either way. If they pass the second
  time, it says so: look for a timing assumption, in the test or in the
  code. So far each has been one:
  - a fixed wait (`QTest::qWait(50)`) for something that takes longer on a
    busy machine. Wait for the condition with `waitUntil()` instead, or
    better, make the code under test not need the wait;
  - a port or file that a test running at the same time also uses. ctest
    runs each test and its `SONDE_THREADED` copy in parallel;
  - a callback that runs on another thread, or later, than the test assumed.
- **The smoke test has a time limit** of 5 minutes, after which it is ended
  with everything it started. In CI its output goes to the log as it runs.
- **Not in CI:** coverage, UndefinedBehaviorSanitizer and AddressSanitizer
  on the unit tests (the chaos test runs under both nightly), and the
  fuzzers. Run them yourself when they apply ([Coverage](#coverage),
  [Sanitizers](#sanitizers), [Fuzzing](#fuzzing)).
- **Push in batches, and take turns.** GitHub's macOS runners are scarce: a
  queued macOS job is cancelled after 15 minutes without a runner, and a newer
  push to the same branch cancels the older run's queued jobs. Fix failures
  locally and push them together; when several people or agents work on the
  repository, take turns with CI. If macOS was cancelled for want of a runner,
  rerun it off-peak with `gh run rerun RUN --failed` rather than pushing again.
- **Changing a tool version:** update `mise.toml` and the `env` block at the
  top of `ci.yml` together.

Design: [0024](../design/0024-continuous-integration.md).

### Qt's next release, weekly

Sonde relies on a few parts of Qt that Qt doesn't promise to keep: the
input functions `qt_handleMouseEvent` and `qt_handleKeyEvent`, the QML debug
protocol behind `qml_binding`, and moc's table layout, which the signal
tracer writes itself. The [Qt next workflow](../../.github/workflows/qt-next.yml)
runs every Saturday, and by hand from the Actions tab, to find out when one
changes, months before the release that would bring the change
([design 0043](../design/0043-testing-against-the-next-qt.md)):

- **The run** builds Qt's `dev` branch from source on Linux: qtbase,
  qtshadertools and qtdeclarative, at the commits `qt5.git` pins, which Qt's
  own CI has tested together. Then it builds Sonde in `build-qt-next/` and
  runs the unit tests, the smoke test and the threaded smoke test. It takes
  about an hour. It isn't part of CI, so a failure never blocks a merge
  or a release.
- **Warnings aren't errors** in this build: Qt deprecates functions on `dev`
  long before it removes them, and Sonde keeps using some while it supports
  Qt 6.8. The summary lists them instead.
- **The summary page** says which stage failed, links the Qt commits that
  were built, and lists the warnings.
- **Locally,** on Linux or macOS:
  `python3 tests/qt-next/run.py --work <dir>`, where `<dir>` holds Qt's
  sources, build and install (about 10 GB). A second run builds Qt again only
  if the pinned commits changed.

When it fails:
- **Qt's own build failed:** Qt's `dev` is broken, or needs something the
  runner lacks. It is usually fixed in Qt within days.
- **Sonde's build or a test failed:** compare the Qt commits with the last
  good run's. If Sonde relied on something Qt doesn't promise, change Sonde so
  it works on both, guarded by `QT_VERSION` if needed. If Qt broke something it
  does promise, report it to Qt. A break that can't be fixed yet goes in the
  changelog's "Unreleased" section, under "Known issues with Qt's next
  release", so it isn't forgotten before that release.

## The website

The website is built with [Astro Starlight](https://starlight.astro.build) from
`site/` (design [0056](../design/0056-a-website-for-people-and-agents.md)). The
guides stay plain Markdown in `docs/`: `tools/site.py` lays them out into
`site/src/content/docs/` (front matter, links rewritten to the site's
addresses, a redirect for each page's old `.html` address) and writes
`llms.txt` and `llms-full.txt` into `site/public/`. What it writes is
git-ignored; edit `docs/`, not that. Written for the site alone, in `site/`:
the home page (`src/content/docs/index.mdx`), the session player
(`src/components/SessionPlayer.astro`), the sidebar (`astro.config.mjs`) and
the colours (`src/styles/sonde.css`).

The `sonde` skill's reference files (`templates/skills/sonde/references/`) are sections
of the guides too, copied by `tools/skill_references.py`, whose list says which
(design [0123](../design/0123-guidance-agents-reach.md)). After editing a guide, run it;
the pre-commit check fails while a copy is out of date. To change which sections a file
takes, change the list, and the file's line in `SKILL.md`, which the check compares.

To build and look at it, with Node 26 (it downloads the packages in
`package-lock.json` the first time):

```bash
cd site
npm ci
npm run dev        # lays out the pages, then serves them at http://localhost:4321/sonde/
npm run build      # the site, in site/dist
python3 ../tests/check_site.py --dist dist
```

The scripts switch Astro's telemetry off. A new guide needs a line in the
sidebar; `tests/check_site.py` checks that every guide is a page, and the
docs workflow runs it on the built site.

**The session player** plays `site/public/sessions/<name>/session.json`.
Make one from a real session: delete any old `trace.jsonl`, since a trace is
added to rather than started afresh, then run the application with
`SONDE_TRACE=trace.jsonl` ([reference.md](reference.md#environment-variables)),
take the steps, then

```bash
python3 tools/session.py trace.jsonl site/sessions/<name>.captions.json \
        site/public/sessions/<name> --scrub "$PWD"
```

The captions file gives what is said before each tool call, by its number;
`--scrub` replaces the checkout's path in the replies with `...`, so no home
folder is published. The home page's session is the invisible-overlay
walkthrough: when its output changes, run the walkthrough again with
`SONDE_TRACE` set, and make the session from that run.

## Making a release

Releases are made from `master`, once its CI is green:

1. **Choose the version from "Unreleased":** only fixes and small changes
   make a patch release (1.16.1); new features worth one make a minor release
   (1.17.0). Say which, and why, when proposing the release.
2. **Run the [sanitizers](#sanitizers)** (UBSan and ASan) over the whole
   suite.
3. **Review the code, for a minor or major release.** When the release
   raises the minor version (1.12.0) or the major version (2.0.0), review
   every change since the last such release thoroughly: for 1.12.0,
   `git diff v1.11.0...master`. Look for bugs, races between threads,
   undefined behaviour and lifetimes, not style. Fix what it finds before
   the release, or put it in the changelog's known issues. A patch release
   doesn't need one.
4. **Review the examples.** The README's "See it in action" list should
   name the three to five examples that best show what Sonde can do. When
   an example has been added or has grown, ask whether it belongs there,
   and what it would replace. Check that every folder in `examples/` has a
   README, and a row in [examples/README.md](../../examples/README.md).
5. **Check the fetched dependencies:** a newer QuickJS release
   ([quickjs-ng](https://github.com/quickjs-ng/quickjs/releases)) than the
   one pinned in `cmake/SondeQuickJS.cmake` (`SONDE_QUICKJS_VERSION`, and the
   hash), and its changelog for security
   fixes. Dependabot doesn't watch FetchContent. Update the URL and hash in
   a change of their own, before the release commit. Sonde builds QuickJS from
   its own target (design [0115](../design/0115-building-quickjs-ourselves.md)):
   configure stops if the release's source list changed; compare the flags in
   its `meson.build` with the target's too.
6. **Read the latest [Qt next](#qts-next-release-weekly) run.** A failure
   doesn't block the release, but each break it shows should be in the
   changelog's known issues.
7. **Make the release commit**, "Release X.Y.Z", on a branch, with:
   - the version in the top-level `CMakeLists.txt`, `sonde-version` in
     `templates/skills/sonde/SKILL.md` and `version` in
     `plugins/sonde/.claude-plugin/plugin.json`, then
     `python3 tests/check_skill.py --update` (it checks they agree);
   - the skill's references, which link to the version's guides:
     `python3 tools/skill_references.py`;
   - the changelog's "Unreleased" heading changed to "X.Y.Z (date)";
   - the versions in the README's, [using.md](using.md)'s and
     [for-agents.md](for-agents.md)'s `find_package(Sonde X.Y ...)` and
     `GIT_TAG vX.Y.Z` lines, and the website home page's quick start
     (`site/src/content/docs/index.mdx`).
8. **Merge it, then tag it.** Open a pull request for the release commit and
   merge it with "Rebase and merge" once its checks pass. Then tag the
   commit it made on `master` `vX.Y.Z`, annotated "Sonde X.Y.Z", and push the
   tag.
9. **Publish the GitHub release** once CI is green, titled "Sonde X.Y.Z". A macOS job
   that got no runner is [run again](#continuous-integration) until one takes it.
   Use the changelog section as the notes, with its links made absolute to
   the tag (`https://github.com/asgeir/sonde/blob/vX.Y.Z/...`). Publishing
   puts the documentation of that version on the website.
