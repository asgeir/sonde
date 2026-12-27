# 0097: Faster checks, in the hooks and in CI

| | |
|---|---|
| **Status** | Implemented (released in 1.16.0) |
| **Created** | 2026-12-12 |
| **Updated** | 2026-12-27 |
| **Implemented in** | "Faster checks in the hooks and in CI (0097)" (2026-12-12) |
| **Updates** | [0014](0014-code-style-and-hooks.md) (the hooks), [0024](0024-continuous-integration.md) (what runs where) |
| **Updated by** | [0104](0104-adopting-the-project-workflow.md) (what the hooks run), [0157](0157-a-macos-result-from-the-maintainers-mac.md) (the pre-push hook posts a macOS status), [0162](0162-a-shorter-wait-from-commit-to-green.md) (a shorter wait from commit to green) |
| **Related** | [0032](0032-threadsanitizer-in-ci.md) (TSan in CI), [0029](0029-randomised-tests.md) (the chaos test) |

## Summary

Sonde's checks have grown until they get in the way. A commit that touches code waits about
2.2 minutes for its pre-commit hook, and a push about 3.8 minutes for its pre-push hook.
Most of that is the smoke test, which used to take 15 seconds and now takes 82, and runs
three times between a commit and its push. In CI, a pull request that changes only
documentation still builds and tests everything on three platforms, under ThreadSanitizer,
in Docker and in the chaos test: about 22 minutes, and a scarce macOS runner. This document
proposes changes in two parts. The hooks stop testing the same tree twice, keep the smoke
test for the push, and run work side by side. CI skips the build and tests when only
documentation changed, shortens the Windows job, and doesn't test again on master what a
pull request has just passed.

## Motivation

### The hooks, measured

On a 12-core Mac, Debug build, nothing to compile (2026-12-12):

| Step | Pre-commit (code staged) | Pre-push |
|---|---|---|
| clang-format | under 1 s (the staged files) | 10.5 s (every file, one after another) |
| build | incremental | incremental |
| unit tests (`ctest -j12`) | 38 s | 38 s |
| smoke test | 82 s | 82 s |
| smoke test, `SONDE_THREADED=1` | | 82 s |
| clang-tidy, Doxygen, links, coverage | coverage under 1 s | 14 s |
| **Total** | **about 2.2 min** | **about 3.8 min** |

What makes it slow:

- **The smoke test** runs 22 sections one after another. The slowest: the stream player
  (19 s: a deadlock of 3 s, two freezes of 1.5 s and five sweeps of every tool), the tour
  (14.5 s), and the two reconnect runs (7 s each, mostly fixed sleeps).
- **The unit tests:** 1,517 tests, each in a process of its own, and each twice (the
  `.worker` copy). A process costs about 0.065 s to start, so that isn't it. Run in one
  process, they take 95 s for each threading mode; eleven tests take 23 s between them,
  mostly stalls on purpose. Under `ctest -j12` they compete for the CPU.
- **Repeats:** pre-commit tests the tree; pre-push tests the same tree again.

### CI, measured

[asgeir/sonde#66](https://github.com/asgeir/sonde/pull/66) (2026-12-12), jobs in parallel:

| Job | Time | Of which |
|---|---|---|
| test (Windows) | 21.9 min | build and tests 10.9 min (no compiler cache), threaded smoke test 1.7 min, Release and shared builds 6.6 min |
| tsan | 13.5 min | |
| docker | 9.5 min | |
| test (macOS) | 9.1 min | build and tests 5.3 min, threaded smoke test 1.8 min |
| test (Linux) | 5.5 min | |
| chaos | 3.8 min | |
| no-rtti | 3.2 min | |
| lint | 2.1 min | |

[asgeir/sonde#65](https://github.com/asgeir/sonde/pull/65) changed four files: the changelog,
two guides and the website's menu. It ran all of the above (20 minutes), and TSan again on its
push (17 minutes). Then master ran CI once more after the merge.

All eight jobs are required checks in master's ruleset. GitHub's `paths` filter on a
workflow would leave a required check waiting for ever on a pull request that it filtered
out, so a skip has to happen inside the jobs, not in their trigger.

### Goals

- A commit touching code takes under a minute to check; a push about 1.5 minutes.
- A documentation-only pull request is checked in a few minutes, and uses no macOS runner.
- Nothing checked today stops being checked before a change reaches master.

### Non-goals

- Making the tests themselves faster. The slow smoke sections are a follow-up (below).
- Choosing tests by the files a change touches, beyond "documentation or not": the
  libraries depend on each other, and a test of `Gui` exercises `Core`.

## The MCP specification

Not applicable: this is about Sonde's own build and checks, not a feature of the server.

## Design

### The hooks

1. **Check formatting in parallel.** `format-check` runs clang-format on every file, one
   after another. A pool of workers, one for each core, does the same check in about 1.5 s.

2. **Don't test the same tree twice.** When the pre-commit hook's build and tests pass and
   nothing is left unstaged, it records the tree it tested (`git write-tree`) in
   `build/.tested-trees`. The pre-push hook skips the steps that tree has already passed
   if HEAD's tree is recorded. A tree is the content, so an amend or a rebase that leaves
   the files as they were still counts. A tree tested with unstaged changes isn't
   recorded, because what was tested isn't what was committed. Each record carries a hash
   of the build's `CMakeCache.txt`, so a reconfigure (another Qt, another option) makes
   every earlier record stale.

3. **The smoke test moves to pre-push.** Pre-commit builds and runs the unit tests: about
   40 s. The push runs the smoke test, and the unit tests unless the tree is recorded. A
   smoke failure shows at the push, not at the commit.

4. **The two smoke tests run side by side** in pre-push: 81 s for both instead of 164 s
   (tried 2026-12-12). Their ports and socket names already come from the process id. One
   section isn't isolated yet: `run_instances` uses the demo's own executable, so both
   runs get the same instance key, and so the same first-choice port, and one fails with
   "Address already in use". It will use a copy of the demo in its own directory, which
   gives each run its own key.

With 1–4, a commit touching code takes about 45 s, and a push about 1.5 minutes, or about
2 minutes when the tree wasn't recorded at a commit.

### CI

5. **A documentation-only change skips the build and tests.** A first job, `changes`,
   compares the pull request with its base. If every changed file is documentation, the
   build-and-test jobs (test, no-rtti, chaos, docker, and TSan) are skipped: GitHub counts
   a job skipped by its `if` as passed, for a required check. lint always runs: it checks
   the links, the guide coverage, the skills and the website, which is what such a change
   can break. Documentation means: `docs/**`, `site/**`, `*.md` anywhere, `LICENSE`, and
   `.github/ISSUE_TEMPLATE/**`, except the Markdown that a build or test reads, which
   counts as code: the skills (`templates/`, `plugins/`), the examples' (the tour's
   `TOUR.md`), and the tool tables in `README.md` and `docs/guide/tools.md`, which
   `test_catalogue.cpp` checks. Anything else, the workflows, the examples and the tests
   included, runs everything. TSan moves from its own push-triggered workflow into `ci.yml`, so its required
   check is skipped the same way: it then runs on pull requests and on master, not on a
   push to a branch without one, and its weekly run stays.

6. **A shorter Windows job.** The Windows job builds with sccache, which supports MSVC
   (it needs debug information in the objects, `/Z7`, which CMake's
   `CMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded` gives). The Release and shared builds
   and their package tests (6.6 minutes) move into a job of their own, which runs in
   parallel. Expected: the Windows test job at about 9–10 minutes, and the whole run
   bounded by TSan (13.5 minutes).

7. **Master doesn't test again what a pull request has just passed.** After a merge, CI on
   master looks for the pull request that was merged. If master's tree is the one that
   pull request's checks passed on (the pull request was up to date with master when it
   was merged), the jobs are skipped; otherwise everything runs, as now. The weekly and
   nightly runs (TSan, chaos, Qt-next) are unchanged.

### Later: the slow smoke sections

The stream player, the tour and the reconnect runs take 48 of the smoke test's 82 seconds.
Each has its own reasons (deliberate stalls, five sweeps, fixed sleeps), and they're worth
a look of their own after this.

## Alternatives considered

- **`ctest -j` at three times the cores:** 38 s became 27 s, and every test passed. A
  modest gain, and more load makes a test with a timing assumption fail at a push rather
  than in CI. Not now.
- **Running the threaded smoke test only in CI:** it saves the same 80 s as running it
  beside the other, but then nothing local runs it.
- **A `paths` or `paths-ignore` filter on the workflows:** simpler, but a required check of
  a workflow that didn't run stays pending, and blocks the merge (see Motivation).
- **Running the worker-thread copies of the unit tests on one platform only:** saves about
  a third of each test job, but threading bugs differ by platform, and that's what the
  copies are for.
- **Selecting tests by the library a change touches:** see Non-goals.

## Implementation notes

Implemented in "Faster checks in the hooks and in CI (0097)" (2026-12-12).

- **What a recorded tree covers.** The pre-push hook takes a recorded tree as tested if
  HEAD's tree differs from it only outside `check.py`'s `CODE_PATHS`, as a documentation
  commit after a tested one does; pre-commit doesn't run the tests for such a commit either.
  It looks at the last 20 records made with the same `CMakeCache.txt`.
- **Markdown that tests read.** `tests/gui/test_catalogue.cpp` checks the tool tables in
  `README.md` and `docs/guide/tools.md`, and the smoke test reads the tour's `TOUR.md`.
  Those count as code both in CI (`tools/ci_changes.py`) and in the hooks (`CODE_PATHS`,
  which didn't have the two tables before: a commit that changed only them never ran the
  unit tests).
- **TSan is a job in ci.yml, not a call of tsan.yml.** A reusable workflow's check is
  named `tsan / tsan` when it runs and `tsan` when its caller is skipped, so one required
  check can't cover both. Its shell moved into `tests/tsan/ci.sh`, which both workflows
  run; a pull request's branch image is found by `GITHUB_HEAD_REF`. tsan.yml lost its
  concurrency group, which as a called workflow would have shared ci.yml's.
- **The Windows split** is a second Windows entry in the test matrix, `packages`, which
  builds the Debug libraries without tests or examples, then the Release and shared builds
  and their package tests. sccache needs `/Z7`, which CMake gives with CMP0141, newer than
  the project's minimum (3.24): every configure on Windows passes
  `-DCMAKE_POLICY_DEFAULT_CMP0141=NEW -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded`
  (`SONDE_CI_CMAKE_ARGS`).
- **One required check, ci-ok** ("Gate CI on one check, ci-ok", 2026-12-12). The first
  master run after the merge showed the skipped test jobs reported under their raw name,
  `${{ ... }} (${{ matrix.name }})`: GitHub doesn't expand the matrix of a job its `if`
  skips, so on a documentation-only pull request the required `test (...)` and
  `packages (...)` checks would never have reported, and it could never have merged.
  ci-ok, the last job, needs every other one and passes when changes passed and each
  other job passed or was skipped; the ruleset requires it alone, in place of the nine.
- **Measured in CI:** the first run (#67, sccache's cache empty) took 12.7 minutes, against
  about 22: Windows' test job 11.3 minutes, its packages job 10.7 beside it, TSan 12.5 the
  longest. Master's run after the merge skipped everything in seconds, as decision 7 says.
- **Master builds after all** ("Build on master to keep the caches fresh", 2026-12-12).
  The second run with sccache (#68) built Windows in 253 s, no faster than the first: a
  pull request reads the caches its own branch and master saved, never another pull
  request's, and with decision 7 master saved none. Linux's and macOS's ccache and lint's
  clang-tidy cache would have aged the same way. So when master's tree has passed, the jobs
  with a compiler cache (test, packages, no-rtti) build without testing, and lint runs; the
  tests, TSan, chaos and docker stay skipped. A step prints sccache's statistics on Windows.
- **Measured locally:** the format check 10.5 s to 1.5 s; the two smoke tests side by side
  81–82 s, four runs out of four after `run_instances` took its own copy of the demo.
  The hooks themselves, committing and pushing this change: pre-commit 38 s (was about
  2.2 minutes), pre-push 92 s with the unit tests skipped (was about 3.8 minutes).
- **The slow smoke sections, started** ("Time the smoke test's sections, and make the
  docker relay checks retry", 2026-12-15). The smoke test prints its five slowest sections,
  and `check.py` shows that line for each run when they pass, so CI's logs say where the
  time goes on each platform. `sonde bridge --docker`'s six checks took 10 s each when run
  from a terminal: a bridge that fails before its client has asked anything waits 10 s
  for a first request, and the test's stdin stayed open without one. With stdin at its
  end, as the pre-push hook has it and probably CI, they took 0.1 s: the stand-in
  `docker` echoed its command, `--answer-after` in it, which the relay reads as a bridge
  inside too old to wait for (0038): one attempt, not retries until `--timeout`. The
  stand-in now says something else, each check asks `initialize` and keeps stdin open,
  and checks that the relay answered it and ran `docker exec` more than once: about 1 s
  each, wherever it runs.
- **The stale holder** ("Run the stale holder's three clients together in the smoke
  test", 2026-12-15): a second bridge, a relay and `sonde status` each waited out the same
  unanswered `server/discover`, one after another. Started together, the section took
  8 s instead of 16, and both smoke runs 74 s instead of 89 on a Mac.
- **What the other slow sections wait for** is mostly what they check: the stream
  player's 3 s deadlock, two 1.5 s freezes and a second of audio; the tour's 2 s
  `state_record` and its freeze, in the script the tour itself uses; the reconnect runs'
  restarts. Shortening the stalls would save about 3 s and narrow the margins a loaded
  Windows runner needs, so they stay. Running sections in parallel could save more; it is
  on the roadmap's "Later", for a decision of its own.
- **Measured in CI** (#103's run): Linux 72 s, macOS 93 s and Windows 184 s for each smoke
  run. Windows' stream player took 113 s of that, against 11 to 13 s elsewhere: the next
  thing to look at, on the roadmap's "Now".
- **What sccache couldn't cache** ("Spell QuickJS's MSVC atomics flag with a dash, so
  sccache caches it", 2026-12-15). Its debug log, read through the build report's
  `--sccache-about`, showed that it never looked `quickjs.c` up: an option it doesn't know
  counts as an input file unless it starts with a dash, so `/experimental:c11atomics` made
  every QuickJS compile "multiple input files". With `-experimental:c11atomics` all three
  lookups hit, and the packages job's builds went from 30, 38 and 38 s to 20, 16 and 16 s.
  Its "cache errors" are configure checks meant to fail (a missing `pthread.h`, a GCC
  flag): sccache counts a failed preprocessor as one, and they cost nothing. Its "shared
  pdb" calls are `tests/package_test.py`'s own configures and test applications, which
  don't get `/Z7`; they are small, and stay uncached.
- **The stream player on Windows** ("Keep Windows CI's smoke tests one after the other, and record why" (2026-12-15)). Its section took 26 to 123 s
  from run to run. The section now prints its slowest stalls, with each stack sample's
  innermost frames: the slow calls were `state_snapshot` and `mark_read` themselves,
  allocating, in Sonde's frames, with no other thread holding them up (two playing sessions
  made a snapshot 1.3 times dearer than none). What varied was the runner: AMD Milan ones
  took about 40 µs per property value, Zen 5 ones 15 µs, and on Milan one snapshot took
  0.75 s at best and 23.5 s in the sweep of the same run. Run one after the other, the two
  smoke tests no longer starve each other's main threads on four cores: on Milan the
  longest stall fell from 23.5 s to 0.67 s and the section to 31 s, and both runs took
  205 s against 183 to 196 s side by side. On Zen 5 it costs 30 s (170 s against 137 s).
  So Windows CI sets `SONDE_SMOKE_SERIAL=1`, and the other systems keep them side by side.

## Decisions

Settled one by one with the maintainer on 2026-12-12, the hooks (1–4) first, then CI (5–7).

1. **Formatting checked in parallel** (2026-12-12): as proposed.
2. **A tested tree isn't tested again at the push** (2026-12-12): as proposed, with the
   record tied to the build's `CMakeCache.txt`.
3. **The smoke test runs at the push, not the commit** (2026-12-12): as proposed. A tree
   recorded at a commit has passed the build and unit tests only, so the push always runs
   the smoke tests.
4. **The two smoke tests side by side** (2026-12-12): as proposed, once `run_instances`
   uses a copy of the demo. A failure under the extra load is a timing bug in the test.
5. **A documentation-only change skips the build and tests** (2026-12-12): as proposed;
   the first such pull request confirms that a skipped job passes the required checks.
6. **A shorter Windows job** (2026-12-12): as proposed. The saving is measured on the pull
   request that brings it in; the new job joins the required checks with the maintainer's
   OK, as a change to the ruleset.
7. **Master doesn't test again what a pull request passed** (2026-12-12): as proposed. A
   manual run, and the scheduled ones, still run everything. Changed the same day: master
   still builds, to keep the caches fresh (see the implementation notes).

## References

- `tools/check.py`, `.githooks/`
- `.github/workflows/ci.yml`, `.github/workflows/tsan.yml`
- `tests/smoke_test.py`, `tests/smoke/project.py` (`run_instances`)
- [0024](0024-continuous-integration.md), [developing.md](../guide/developing.md)
