# Working on Sonde: notes for coding agents

Sonde is an MCP server that a Qt 6.8+ application embeds, so an AI agent can
look inside it and drive it. This file is for an agent changing Sonde
itself. To *use* Sonde in an application, read
[docs/guide/for-agents.md](docs/guide/for-agents.md) instead.

People read [CONTRIBUTING.md](CONTRIBUTING.md) and
[docs/guide/developing.md](docs/guide/developing.md); this is the short
version, with what an agent most often gets wrong.

## Where things are

| Path | What |
|---|---|
| `src/core/`, `src/gui/`, `src/widgets/`, `src/quick/` | The libraries: `Sonde::Core` (server, protocol, events), `Gui` (windows, input), `Widgets`, `Quick`. Public headers in `src/*/sonde/`; `*_p.h` are private |
| `tools/cli/` | The `sonde` command, built to `build/sonde` |
| `tools/bridge/` | `sonde-bridge`, stdio to a local socket |
| `site/`, `tools/site.py` | The website (Astro Starlight), built from `docs/`; see [developing.md](docs/guide/developing.md#the-website) |
| `tests/` | GoogleTest suites (`core/`, `gui/`, `cli/`), the smoke test (`smoke_test.py`, `smoke/`), the package test, the chaos test |
| `examples/` | Demo applications; some have bugs planted on purpose |
| `docs/guide/` | The guides; [architecture.md](docs/guide/architecture.md) has a map of every file |
| `docs/design/` | Numbered design documents: why things are as they are |
| `docs/roadmap.md` | What is being done now, next and later, and what is waiting |
| `docs/rough-edges.md` | Where Sonde was awkward, missing something or wrong, found by using it |
| `tools/check.py` | The checks the hooks and CI run; `tools/workflow_checks.py`, copied from the project-workflow plugin, has the design, changelog and branch checks |

## Build and check

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build -j8 --output-on-failure
python3 tests/smoke_test.py build
python3 tools/check.py pre-push     # everything the pre-push hook runs
mise run gcc                        # the newest GCC, optimised, and the unit tests (needs Docker)
```

`tools/check.py pre-push` checks the design documents, the changelog and secrets,
formats, builds, runs the unit and smoke tests, clang-tidy, Doxygen and the
link check, in about three minutes. Warnings are errors, in the compiler,
clang-tidy and Doxygen alike.

**The hooks are the check**
([0162](docs/design/0162-a-shorter-wait-from-commit-to-green.md)): the pre-commit
hook builds and runs the unit tests, and the pre-push hook runs all of
`pre-push`. Don't run it by hand before committing, which only runs it twice;
while you work, run what you need: a test, `check.py format`, `check.py lint`.
A push the hook stops is fixed and pushed again. Run `pre-push` by hand only when
you are done and won't push.

Each rule below ends with how it is enforced, in italics: a check, or
*Review* when only a reviewer catches it.

## Rules

- **A design document comes first** for a change to the architecture, the
  public API, the tools or the `sonde` command, threads or processes, and for
  anything a reviewer would otherwise ask "why this way?" about. The maintainer
  discusses it decision by decision, with your recommendation first; code
  waits until it is accepted. [0001](docs/design/0001-design-documents.md)
  says how. *Review; `check.py design` checks the documents' form, links and
  roster.*
- **Check the MCP specification first.** Before designing a new feature, or
  changing one, look for something in MCP that already targets it: the current
  specification revision, its official extensions, and SEPs that are accepted,
  final, or in progress in a working group. Use what fits rather than
  inventing; record what you checked, with links and a verdict for each, in
  the design document's "Prior art" section, under "The MCP specification", or
  in the pull request when there is no design document. The survey in
  `docs/research/mcp-seps-2026-12.md` is a starting point, not a substitute.
  *Review.*
- **1.x stays source compatible:** add and deprecate, never rename or
  remove, in the C++ API, the tools and their arguments, and `sonde`'s
  commands and options ([Stability](docs/guide/reference.md#stability)).
  *Review.*
- **A flaky test is a timing bug.** Find what it races with, and whether the
  race is in the test or in the code users run, and fix that. Never add a
  retry, a longer sleep or a looser check, and never make a test check less
  than its name says. A timing test compares against the same machine (a
  ratio), never a fixed limit, which a slower CI runner misses. To reproduce a
  failure under load, use a load that can't outlive the command
  ([Tips and traps](docs/guide/developing.md#tips-and-traps)). *Review.*
- **Build new C++ with GCC before pushing it:** `mise run gcc`, which builds
  with the newest GCC, optimised, and Sonde's warnings, as CI's gcc job does,
  keeping its build between runs, and runs the unit tests. GCC warns about things clang doesn't, such as a test's local
  shadowing a fixture member. Linux-only code (`#if Q_OS_LINUX`) also needs
  clang and clang-tidy 23, as CI's lint job has them: the `sonde-lint` image
  ([Before you ask for review](docs/guide/developing.md#before-you-ask-for-review)).
  *Review; CI's gcc and lint jobs catch it after the push.*
- **The chaos test runs only in its disposable Docker container**
  (`tests/chaos/run.py`), never on the host. *The chaos program refuses to run
  without its container's `SONDE_CHAOS_CONTAINER=1`; review for `--force`.*
- **Don't fix the planted bugs** in `examples/acme-orders`,
  `examples/pump-monitor`, `examples/repro-scripts/history/`, the
  ticket-triage application and the tour (behind "Plant the bug"), and leave
  parts-bin's low-stock rule in its widgets: the walkthroughs and tests need
  them. *The smoke test (acme-orders, the tour) and `TicketTriage.Example`
  reproduce theirs; `check.py planted` refuses a change to the other files
  unless `tools/planted.json` records it again.*
- **Use Sonde on Sonde.** Check a change in a running example with
  `build/sonde` or the MCP tools, not only with unit tests; reproduce an
  example's CI failure through Sonde; prefer tests that drive the examples
  through it. When Sonde is awkward, missing something or wrong along the
  way, say so and propose a fix, rather than working around it: we should
  hit its rough edges before its users do. Write each one down in
  [docs/rough-edges.md](docs/rough-edges.md) when you hit it, fixed or not.
  *Review.*
- **Walkthroughs show real output.** When a tool's output changes, run the
  walkthrough again; don't edit its output by hand. *Review.*
- **The tool list has a token budget**, checked by
  `tests/gui/test_catalogue.cpp`, which also checks that the tool tables in
  `README.md` and `docs/guide/tools.md` name every tool. A new tool, or a
  longer description, may need words cut elsewhere. A new tool also needs an
  entry in `tests/smoke/sweep.py`, which calls every tool against an
  application with worker threads. *`test_catalogue.cpp`; the sweep fails when a
  tool is missing from it.*
- **Say what changed:** the changelog's "Unreleased" section, the guides
  the change touches, a design document's "Implementation notes" when you
  implement one, and [docs/roadmap.md](docs/roadmap.md) when a change finishes
  or starts an item. A design with nothing left to do is Implemented; until then the
  roadmap says what is left ([0148](docs/design/0148-statuses-that-stay-true.md)). A new feature is explained in the guide it belongs in,
  gets a line in [docs/guide/features.md](docs/guide/features.md), and its
  changelog entry links to that guide
  ([0054](docs/design/0054-every-feature-in-a-guide.md)). A change users can't
  see says so with the trailer `Changelog: none` in each commit that changes
  what ships. *`check.py changelog`: a branch that changes what ships changes
  the changelog; `tests/check_coverage.py`: the entry links to a guide, and
  every header, command, environment variable and CMake option is in one;
  `check.py design`: each Accepted design is on the roadmap; review for the rest.*
- **Commit and push only when asked,** on a branch, never on `master`. Every
  branch you push gets a pull request at its first push. macOS CI runners
  are scarce: push in batches, not each commit, and take turns with other
  sessions ([Continuous integration](docs/guide/developing.md#continuous-integration)).
  *`check.py branch` refuses a commit on `master`, and GitHub a push to it;
  review for the rest.*
- **Take turns with other sessions on this machine.** Sessions working on Sonde
  and on applications that use it, such as Mote, share one machine. Before a run
  that loads it (a build, the unit or smoke tests, the GCC container, the
  pre-push hook), tell the others; before a timing run, ask, and wait if one of
  theirs is going. While another session measures, hold yours until it says it
  is done. A timing test that fails while another session builds says nothing
  about the code. *Review.*

## Writing

The guides are plain English (British spelling: behaviour, licence), in
short sentences, for a reader who doesn't know the code. A design document
names a commit by its subject and date: "Add repro scripts" (2026-12-02).
