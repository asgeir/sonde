# 0162: A shorter wait from commit to green

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Shorten the wait from commit to green (0162)" (2026-12-27) |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Updates** | [0097](0097-faster-checks.md) (what the hooks and CI run) |
| **Related** | [0032](0032-threadsanitizer-in-ci.md) (TSan in CI), [0024](0024-continuous-integration.md) (what runs where), [0157](0157-a-macos-result-from-the-maintainers-mac.md) (the macOS result) |

## Summary

From "commit" to a green pull request takes close to an hour: about 20 minutes on the
maintainer's Mac before anything reaches GitHub, then about 19 minutes of CI. Locally,
most of it is the same checks run more than once, and a GCC check that compiles all of
Sonde from scratch each time. In CI, it is one job that builds and tests all of Sonde
inside a Debian image, with no compiler cache, before a test of ten seconds. This
document proposes six changes: the hooks are the check, the GCC check builds
incrementally, clang-tidy runs beside the smoke tests, the Docker job builds only what
its test uses, and the TSan job gets a compiler cache and runs its two smoke tests side
by side. Together they should bring the local part to about 5 minutes and CI to about
12, which the Windows job then sets.

## Motivation

### Locally, measured

The fixes from the 1.28.0 review, "Fix what the 1.28.0 review found" (2026-12-27), on a
12-core Mac, Debug build:

| What ran | Time | Needed |
|---|---|---|
| `tools/check.py pre-push` by hand, three times (stopped by clang-tidy, then by the skill references) | about 4.5 min a full run | once at most |
| `python3 tests/docker_test.py`, as the GCC check AGENTS.md asks for | about 8 min | no: it builds the whole Debian image from scratch |
| the pre-commit hook: build and unit tests | 1.5 min | yes |
| the pre-push hook: the smoke tests again, on the tree that had just passed them | 1.7 min | no |

A full `pre-push`: build 35 s (incremental), unit tests 68 s, the two smoke tests side by
side 104 s, clang-tidy 66 s (7.5 s with nothing changed), the rest under 5 s. clang-tidy
comes last, so its findings arrive after three and a half minutes of tests.

0097 already stopped the push from running the unit tests again on a tree the commit
tested. What is left is the habit of running `pre-push` by hand before committing, which
AGENTS.md's "run it before saying you're done" invites, and the GCC check.

### CI, measured

[asgeir/sonde#208](https://github.com/asgeir/sonde/pull/208) (2026-12-27), jobs side by
side, 19 minutes in all:

| Job | Time | Of which |
|---|---|---|
| docker | 18.8 min | building `examples/docker/Dockerfile` 16.9 min: all of Sonde, every example and test, then every unit test; the container tests themselves 10 s |
| tsan | 16.5 min | build 6 min, unit tests 5 min, the smoke tests one after the other 5 min |
| test (Windows) | 11.9 min | |
| lint | 10.8 min | clang-tidy, Doxygen and links 8 min |
| gcc | 8.7 min | |
| test (Linux) | 8.1 min | |
| packages (Windows) | 7.5 min | |
| no-rtti | 6.7 min | |
| chaos, fuzz | 4.1, 2.4 min | |

The Linux, GCC, no-rtti and TSan jobs already build Sonde and run the unit tests. What
only the Docker job adds is Debian's Qt 6.8.2: the others use 6.8.3 or newer.

### Goals

- A typical change waits about 5 minutes on the Mac before its push, and about 12 in CI.
- Nothing that catches a real problem today stops catching it; where something moves out
  of a pull request's CI, it still runs every week.

### Non-goals

- The Windows job, which is next at 12 minutes: 0097 shortened it, and it is no longer
  on the critical path until the two above are fixed.
- The smoke tests' own length (104 s): 0097's "Later: the slow smoke sections" still
  stands.

## Prior art

### The MCP specification

Not applicable: this is about Sonde's hooks and CI, not the server.

### Other prior art

- **ccache:** *used.* CI's Linux jobs already build through it
  (`hendrikmuhs/ccache-action`), keeping its directory between runs; D5 does the same for
  TSan.
- **sccache:** *used* on Windows (0097); not needed here.
- **A Docker build cache** (BuildKit cache mounts, or a registry or GitHub cache for the
  image's layers): *not chosen*. It would keep the Docker job's full build, but with D4
  there is little left to cache, and the layer that compiles changes with every commit.
- **The `sonde-gcc` image with a build volume:** *used*. CI's `gcc` job already builds
  in it incrementally; D2 uses it locally.

## Decisions

### D1. What runs by hand before a push

- **A (recommended): the hooks are the check.** AGENTS.md says to commit and push and let
  the hooks check, rather than run `pre-push` first; by hand, run only what you need while
  working (a test, `check.py format`, `check.py lint`). A push stopped by the hook is
  fixed and pushed again, as it is today. It costs nothing to build, and removes the
  biggest repeat. The rule "before saying you're done" becomes "before asking for review",
  which the push hook covers.
- B: keep the hand run, and have `pre-push` record each tree it passed, so the hooks skip
  what it already ran. It keeps the habit, but needs the tree recorded from an
  uncommitted working tree, which the hooks can't match reliably.
- C: as now.

*Decided (2026-12-27):* A, as recommended.

### D2. The local GCC check

- **A (recommended): the `sonde-gcc` image with a build volume,** as CI's `gcc` job runs
  it, behind `mise run gcc`. After the first build it compiles only what changed, with
  the newest GCC (Fedora's), optimised, which is what CI's `gcc` job checks, so a pass
  here predicts that job. AGENTS.md's rule names it instead of `docker-test`, which
  stays for changes to the container workflows.
- B: keep `docker-test`: it builds with Debian's older GCC, from scratch, about 8 minutes.
- C: no local GCC check: CI's `gcc` job finds the problems, one CI round trip (about
  20 minutes) later each time. GCC-only failures have happened often enough (shadowing,
  a dangling else) that this costs more than A.

*Decided (2026-12-27):* A, as recommended.

### D3. clang-tidy beside the smoke tests

- **A (recommended): run clang-tidy and Doxygen while the smoke tests run.** The smoke
  tests mostly wait on their applications; clang-tidy uses the CPU. A failure shows as
  soon as its step ends, and a full run saves about a minute. To be measured: if the
  smoke tests slow by more than clang-tidy's time, this becomes B.
- B: clang-tidy before the tests: no saving in time, but its findings come after about a
  minute rather than three and a half.
- C: as now.

*Decided (2026-12-27):* A, as recommended.

### D4. What the Docker job builds

- **A (recommended): only what its test uses, and the full build weekly.**
  `examples/docker/Dockerfile` takes the targets and whether to run the unit tests as
  build arguments. By default it builds `sonde-bridge`, `acme-orders` and
  `sonde-widgets-demo`, which the test and the containers guide use, and no tests. The
  weekly Qt run (`qt-next.yml`, Saturdays) builds it with every target and runs the unit
  tests, so Debian's Qt 6.8.2 is still checked every week. Estimated: about 4 minutes
  instead of 19.
- B: keep the full build, with a Docker build cache. The compile layer changes with each
  commit, so the cache would have to be a compiler cache inside the build, kept between
  runs outside it: more machinery for a job whose own test takes ten seconds.
- C: as now.

*Decided (2026-12-27):* A, as recommended.

### D5. A compiler cache for TSan

- **A (recommended): ccache in the TSan image,** its directory kept between runs with
  `actions/cache` as the Linux jobs keep theirs, and mounted into the container. The
  image is built by `tsan-image.yml` when its Dockerfile changes, about 40 minutes, and
  `ci.sh` already uses a branch's own image, so the pull request can test it. Saves most
  of the 6-minute build when little changed.
- B: no cache.

*Decided (2026-12-27):* A, as recommended.

### D6. TSan's smoke tests side by side

- **A (recommended): side by side, as `pre-push` runs them** (`check.py smoke-both`),
  measured on the pull request. A GitHub runner has 4 cores, and on Windows the two
  starved each other (0097's `SONDE_SMOKE_SERIAL`), so this stays only if the job gets
  shorter and no smoke section comes near its timeout; otherwise it stays one after the
  other. Saves up to 2.5 minutes.
- B: one after the other, as now.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations:

**Locally.** An agent commits and pushes, and the hooks check: the commit builds and runs
the unit tests (1.5 min), the push runs the smoke tests with clang-tidy beside them (about
2 min). For a change to C++, `mise run gcc` builds incrementally in `sonde-gcc` and runs
the unit tests, as CI's `gcc` job does. About 5 minutes, against about 20.

**In CI.** The Docker job builds three targets in Debian's Qt and runs the container tests
(about 4 minutes); the weekly Qt run builds and tests all of it there. The TSan job builds
through ccache and runs the smoke tests side by side (about 9 minutes, estimated). The
Windows job, at 12 minutes, is then the longest.

## Implementation notes

In "Shorten the wait from commit to green (0162)" (2026-12-27):

- **D3, measured:** on the Mac, with clang-tidy checking six changed files again (22 s),
  the two smoke tests took 104 s alone and 105 s beside it: they didn't slow, and the
  lint's time disappeared into theirs. With 66 s of clang-tidy, as in the 1.28.0 review's
  fixes, that is a minute saved. The smoke tests now start, the lint runs and prints, and
  the smoke tests' result comes after it.
- **D2, measured:** `mise run gcc` took 139 s the first time, into a new volume, and 43 s
  after a change to one file, 31 s of it the unit tests (2,305 of them, every one passed).
  `docker-test` took about 8 minutes each time.
- **D4:** the Dockerfile takes `TARGETS` and `TESTS` as build arguments;
  `tests/docker_test.py --full` passes them. The weekly build is a second job in
  `qt-next.yml`, `debian-qt68`.
- **D5:** ccache goes in the image's last stage, not the toolchain's, so that the Qt
  stages come from the registry cache and only that stage is built again; the image takes
  hours from scratch, not the 40 minutes D5 says. Its directory is `build-tsan-ccache/`
  in the checkout, which the container already sees, rather than a mount of its own. The
  run builds through ccache only when the image has it, so CI works the same until the new
  image is published.
- **D4 to D6 in CI,** measured on the pull request (2026-12-27):
  - D4: the Docker job took 3.8 minutes, against 18.8 on "Fix what the 1.28.0 review
    found" (2026-12-27).
  - D5 and D6: the TSan job took 23 minutes on the pull request's first run, before the
    branch's image with ccache was published (the image took 72 minutes to build, the Qt
    stages from the registry cache), and 16.5 minutes on "Fix what the 1.28.0
    review found". With the image, after a rebase onto master that changed some files,
    ccache hit 223 of 299 compiles and the job took 11.9 minutes: 3 minutes to pull the
    image and build, 6.7 for the unit and smoke tests, 1.9 for the chaos test. Run again
    on the same commit, ccache hit 291 of 299 and the build took 1.9 minutes, but the job
    took 14.6: the tests took 10.7 minutes, the stream player's smoke section 67 s rather
    than 23 s. A shared runner's speed varies that much from run to run; the build's
    saving, about 9 minutes against a build without ccache, holds.
  - CI was green 13 minutes after the push: the Windows test job, at 12.9 minutes, was
    the last to finish, TSan at 11.9 just before it. On #208 it took about 19.
- **The image for master** is built by `tsan-image.yml` when this change reaches master,
  as its Dockerfile changed; until then master's runs use the image without ccache.

## References

- `tools/check.py` (`pre_push`), `.githooks/`
- `tests/gcc/`, `mise.toml`
- `examples/docker/Dockerfile`, `tests/docker_test.py`, `.github/workflows/ci.yml`
  (`docker`, `tsan`), `.github/workflows/qt-next.yml`
- `tests/tsan/Dockerfile`, `tests/tsan/ci.sh`, `tests/tsan/run-in-container.sh`
- `AGENTS.md`, [developing.md](../guide/developing.md),
  [containers.md](../guide/containers.md)
