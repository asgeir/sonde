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

## Build and check

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build -j8
python3 tests/smoke_test.py build
python3 tools/check.py pre-push     # everything the pre-push hook runs: run it before saying you're done
```

`tools/check.py pre-push` formats, builds, runs the unit and smoke tests,
clang-tidy, Doxygen and the link check, in about three minutes. Warnings
are errors, in the compiler, clang-tidy and Doxygen alike.

## Rules

- **A design document comes first** for a change to the architecture, the
  public API, the tools or the `sonde` command, threads or processes, and for
  anything a reviewer would otherwise ask "why this way?" about. The maintainer
  discusses it decision by decision, with your recommendation first; code
  waits until it is accepted. [0001](docs/design/0001-design-documents.md)
  says how.
- **Check the MCP specification first.** Before designing a new feature, or
  changing one, look for something in MCP that already targets it: the current
  specification revision, its official extensions, and SEPs that are accepted,
  final, or in progress in a working group. Use what fits rather than
  inventing; record what you checked, with links and a verdict for each, in
  the design document's "The MCP specification" section, or in the pull
  request when there is no design document. The survey in
  `docs/research/mcp-seps-2026-12.md` is a starting point, not a substitute.
- **1.x stays source compatible:** add and deprecate, never rename or
  remove, in the C++ API, the tools and their arguments, and `sonde`'s
  commands and options ([Stability](docs/guide/reference.md#stability)).
- **A flaky test is a timing bug.** Find what it races with and fix that.
  Never add a retry, a longer sleep or a looser check.
- **The chaos test runs only in its disposable Docker container**
  (`tests/chaos/run.py`), never on the host.
- **Don't fix the planted bugs** in `examples/acme-orders`,
  `examples/pump-monitor`, `examples/repro-scripts/history/`, the
  ticket-triage application and the tour (behind "Plant the bug"), and leave
  parts-bin's low-stock rule in its widgets: the walkthroughs and tests need
  them.
- **Use Sonde on Sonde.** Check a change in a running example with
  `build/sonde` or the MCP tools, not only with unit tests; reproduce an
  example's CI failure through Sonde; prefer tests that drive the examples
  through it. When Sonde is awkward, missing something or wrong along the
  way, say so and propose a fix, rather than working around it: we should
  hit its rough edges before its users do. Write each one down in
  [docs/rough-edges.md](docs/rough-edges.md) when you hit it, fixed or not.
- **Walkthroughs show real output.** When a tool's output changes, run the
  walkthrough again; don't edit its output by hand.
- **The tool list has a token budget**, checked by
  `tests/gui/test_catalogue.cpp`, which also checks that the tool tables in
  `README.md` and `docs/guide/tools.md` name every tool. A new tool, or a
  longer description, may need words cut elsewhere. A new tool also needs an
  entry in `tests/smoke/sweep.py`, which calls every tool against an
  application with worker threads.
- **Say what changed:** the changelog's "Unreleased" section, the guides
  the change touches, and a design document's "Implementation notes" when
  you implement one. A new feature is explained in the guide it belongs in,
  gets a line in [docs/guide/features.md](docs/guide/features.md), and its
  changelog entry links to that guide: `tests/check_coverage.py` checks the
  link, and that every header, command, environment variable and CMake
  option is in a guide ([0054](docs/design/0054-every-feature-in-a-guide.md)).
- **Commit and push only when asked,** on a branch, never on `master`.
  macOS CI runners are scarce: push in batches, not each commit.

## Writing

The guides are plain English (British spelling: behaviour, licence), in
short sentences, for a reader who doesn't know the code. A design document
names a commit by its subject and date: "Add repro scripts" (2026-12-02).
