# 0024: Continuous integration

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-30 |
| **Updated** | 2026-12-26 |
| **Implemented in** | "Add continuous integration on Linux, macOS and Windows" (2026-11-30), with the fixes in the implementation notes (2026-11-30 to 2026-12-01) |
| **Updates** | [0014](0014-code-style-and-hooks.md) |
| **Updated by** | [0032](0032-threadsanitizer-in-ci.md) (ThreadSanitizer, weekly), [0097](0097-faster-checks.md) (faster checks), [0157](0157-a-macos-result-from-the-maintainers-mac.md) (a macOS result from the maintainer's Mac) |
| **Related** | [0006](0006-containers.md), [0007](0007-limits-hardening-fuzzing.md) |

## Summary

A GitHub Actions workflow, `.github/workflows/ci.yml`, runs on every push to
any branch and every pull request. It has three jobs:
- **test:** builds Sonde and runs the unit tests and the smoke test on Linux,
  macOS and Windows.
- **lint:** runs the pre-push hook's static checks, with the same tool
  versions.
- **docker:** runs the existing Docker test.

## Motivation

The git hooks from [0014](0014-code-style-and-hooks.md) check every commit and
push, but only on the machine that makes them:
- **One platform.** The hooks have only ever run on macOS with Homebrew's Qt.
  Input goes through `qt_handleMouseEvent` and `qt_handleKeyEvent`, which
  aren't documented API. Local sockets are named pipes on Windows. The docs
  name Linux and Windows, but nothing ran there except the Docker test, which
  someone has to remember to run.
- **One Qt version.** The minimum is 6.8, and development happens on the
  newest Qt (6.12). A use of an API newer than 6.8 would only show up in the
  Docker test.
- **Only with the hooks.** A `--no-verify` push, or a pull request from a
  contributor who never installed the hooks, isn't checked at all.

**Goals:** every push and pull request is built and tested on the three
desktop platforms, on both the minimum and the newest Qt, and checked by the
same static analysis the hooks run.

**Non-goals:**
- Replacing the hooks. They stay the first line, because they're faster.
- Coverage, sanitizers and fuzzing in CI. See [Decisions](#decisions).
- Building release packages. Sonde has no install rules yet.

## Design

**Triggers:** pull requests, pushes to `master`, and by hand
(`workflow_dispatch`). Until 2026-12-07 every push to any branch ran too, so a
branch was checked before it had a pull request, at the price of running a
pull request from this repository twice (see "Implementation notes"). A newer push to a branch cancels its
running checks. Pushes to master always finish. The workflow can only read the
repository.

**test**, a matrix. It runs `tools/check.py test` (build, ctest, smoke
test), then the smoke test again with `SONDE_THREADED=1`, exactly as the
pre-push hook does.

| Runner | Qt | Compiler | Why |
|--------|----|----------|-----|
| ubuntu-24.04 | 6.8 | GCC 13 | The minimum Qt, on the most common server platform |
| macos-15 | 6.12 | Apple Clang | The newest Qt, as the developers use it |
| windows-2025 | 6.8 | MSVC 2022 | The platform nothing checked before |

Qt comes from `jurplel/install-qt-action`, which uses the official Qt
binaries and caches them between runs.

**lint**, on Linux with Qt 6.12 and Clang 23:
- the format check, with clang-format 23.1.5 from PyPI, as mise installs it;
- the link check;
- clang-tidy 23 from apt.llvm.org;
- Doxygen 1.18.0, the official binary.

These are the versions the hooks use, because clang-format, clang-tidy and
Doxygen all report differently from one version to the next. The versions sit
in the workflow's `env` block, next to a comment saying they must match
`mise.toml`. clang-tidy runs with Clang as the compiler, so the compile
database has flags clang-tidy understands.

**docker** runs `tests/docker_test.py`. It builds against Debian's packaged
Qt 6.8 (a different build of Qt from the official binaries) and tests the
container workflows from [0006](0006-containers.md).

**No silent skips.** Locally, `check.py lint` skips clang-tidy or Doxygen if
CMake didn't find them, and the Docker test skips without Docker. Those skips
are right on a developer's machine, and wrong in CI, where a broken install
step would then pass as green. With `SONDE_REQUIRE_TOOLS=1`, which CI sets,
they fail instead.

## Alternatives considered

- **Qt from the system package managers** (apt, Homebrew, vcpkg): Ubuntu
  24.04 packages Qt 6.4, below the minimum. Homebrew only has the newest
  version. install-qt-action gives any version on every platform the same
  way. Debian's own build is still covered, by the Docker job.
- **Running `check.py pre-push` in every job:** it would run clang-tidy and
  Doxygen three times, with tools that aren't installed on every runner, and
  differ by platform. One lint job, with pinned versions, is enough: these
  checks read the source, and the source is the same everywhere.
- **Running the whole matrix on both 6.8 and 6.12:** six jobs instead of
  three, for little more coverage. The Qt version and the platform rarely
  interact. Each Qt version runs on at least one platform, and Linux gets
  both (6.8 in test and docker, 6.12 in lint).
- **mise in CI** (`jdx/mise-action`): it would install CMake, Ninja, Python
  and clang-format from `mise.toml`, so the versions couldn't drift. But it
  covers neither Qt nor LLVM, and it puts one more tool between the
  workflow and the commands. This is worth revisiting if the versions do
  drift.

## Implementation notes

- **The first run found a real problem on Linux.** GCC's `-Wshadow` reports a
  function parameter that has the same name as a member of a base class.
  Clang doesn't. Four helpers in `test_qmltemplates.cpp` took a `name`
  parameter, which shadowed `GuiTest::name`, so the build broke on GCC with
  `-Werror`. This had been the case since the template library was added, and
  nobody ran the Docker test in between. Fixed in "Fix the GCC build, and
  show CI failures without signing in" (2026-11-30).
- **GitHub shows a run's logs only to signed-in users,** even for a public
  repository. Annotations are public, so `check.py` now also prints a failing
  step's output as an `::error` annotation when it runs on GitHub Actions.
  That lets anyone see why a run failed from its summary page, including a
  contributor looking at their pull request. Same commit.

- **The first Windows run found the QML template tests sharing state.** The
  configuration directory ignored `XDG_CONFIG_HOME` on Windows, so tests
  that point it at a temporary directory used the real
  `%LOCALAPPDATA%\sonde` instead. In parallel they overwrote each other's
  templates and trust files. `XDG_CONFIG_HOME` now applies on every platform
  when it's set ([0023](0023-qml-template-library.md)). Fixed in "Fix the QML
  template tests on Windows" (2026-11-30).
- **On Windows, Qt puts every executable at the top of the build directory,**
  next to the DLLs (`qt_standard_project_setup()`), not in its target's
  directory. The smoke test looks there too. The examples' `.sonde/config.json`
  files name the Linux and macOS paths, so they don't work on Windows yet.
- **`sonde` had never run on Windows, and three things were wrong there:**
  - `os.kill(pid, 0)` is `TerminateProcess` on Windows, so asking whether the
    application was running killed it. It now asks Windows (`OpenProcess`,
    `GetExitCodeProcess`), records the creation time against reused pids, and
    stops the process tree with `taskkill /T`.
  - The instance key hashed the path with `\` separators, and the application
    hashes `QFileInfo::canonicalFilePath()`, which has `/`. They never agreed,
    so `{instance}` endpoints didn't work, and trust grants (which store the
    same paths) never matched. `canonical()` now uses `/` on Windows.
  - Asking the application on the local socket which program it is now uses
    the named pipe.

  Fixed in "Make qtmcp-run's process handling work on Windows" (2026-12-01)
  and "Fix sonde's instance keys on Windows, and stop the smoke test
  hanging" (2026-12-01).
- **The Windows smoke test hung** on a `readline()` from a bridge waiting for
  an application that never started, and `check.py` captured the output
  until the end, so the cancelled run's log showed nothing. Reads in the
  smoke test now time out. `check.py` streams the smoke test's output in CI
  and ends it after 5 minutes.
- **Three tests failed now and then on the slower runners,** each passing
  when run again, and each had a wrong assumption:
  - a cancellation test checked a flag before the handler that follows it
    had run, which in `SONDE_THREADED` mode is later, on another thread;
  - a port test's threaded copy ran at the same time, on the same ports;
  - a Quick table view test waited a fixed 50 ms for the view to lay out its
    new model. Without the wait it failed every time: `model_locate` said the
    row wasn't shown, because the view hadn't laid out its model yet. That
    was a bug in the library, which an agent asking right after a model
    change would hit too. `cellGeometry()` now finishes a pending layout
    first. Fixed in "Fix model_locate on a view that hasn't laid out its
    model yet" (2026-12-01), with two more fixed waits in the tests.

  For a while `check.py` reported a test that passed on rerun as a warning
  instead of a failure. That hid exactly these bugs, so it was reverted:
  a failure fails the step, and the rerun only says it was a timing
  problem. `check.py` now also shows the first failure's own output, which
  the rerun-only output had lost.
- **install-qt-action installs its own Python** (3.15 at the time) and puts
  it first on PATH, so the Windows jobs ran on that, not the pinned 3.13.
  Its `setup-python: false` keeps the pinned one.
- **The first green run** of all five jobs took about 7 minutes; the Windows
  job is the slowest, mostly building.
- **A job without RTTI or exceptions,** `no-rtti`, added in "Build Sonde in
  an application without RTTI or exceptions" (2026-12-04): an application
  that builds with `-fno-rtti -fno-exceptions` builds Sonde with them too.
  It builds everything with those flags on Linux (GCC) and runs the unit and
  smoke tests. The `sonde` command turns exceptions back on for itself.
- **Pull requests, and master's pushes, only** (2026-12-07). With rules on
  `master` (a pull request for every change, merged once its checks pass,
  linear history), every branch gets a pull request, so running CI for the
  branch's pushes as well only doubled every job, the scarce macOS runners
  included. `ci.yml` now runs on `pull_request` and on pushes to `master`.
  A branch is checked once it has a pull request; tsan.yml still runs on
  every push, since it has no `pull_request` trigger.
- **A job with the newest GCC, optimised,** `gcc`, added in "Build with GCC 16,
  optimised, in CI" (2026-12-26). The Linux jobs built Debug with Ubuntu's and
  Debian's GCC (13 and 14), so a false warning that GCC 16 gives only when it
  optimises stopped Fedora 44's builds from 1.23.0 until 1.25.0, unseen here. It
  uses a Fedora container ([tests/gcc](../../tests/gcc/Dockerfile)), as Fedora
  has a new GCC first and its own Qt built with it, and runs the unit tests too:
  no other job runs them optimised on Linux. It found tests that relied on a
  Debug build, and a race in the hand-over panel's test. It has no compiler
  cache; the job runs beside longer ones.

## Decisions

- **Coverage, sanitizers and fuzzing stay out of CI for now.** Coverage
  needs a threshold to enforce before it means anything in CI. The
  sanitizers need an instrumented build per sanitizer. Fuzzing needs a time
  budget, and a way to keep the corpus. Each is worth a job later. Until
  then, [developing.md](../guide/developing.md#before-you-ask-for-review)
  says when to run them by hand.
- **Strict warnings stay GCC and Clang only.** `SondeWarnings.cmake` has no
  MSVC set, so the Windows job builds with MSVC's defaults. An MSVC set
  (`/W4 /WX`) can be a follow-up, once the Windows job is green.

## References

- [.github/workflows/ci.yml](../../.github/workflows/ci.yml)
- [tools/check.py](../../tools/check.py) (`SONDE_REQUIRE_TOOLS`)
- [tests/docker_test.py](../../tests/docker_test.py)
- [developing.md, "Continuous integration"](../guide/developing.md#continuous-integration)
