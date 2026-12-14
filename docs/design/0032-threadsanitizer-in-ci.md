# 0032: ThreadSanitizer in CI, against a Qt built with it

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-01 |
| **Updated** | 2026-12-14 |
| **Implemented in** | "Run ThreadSanitizer weekly, against a Qt built with it" (2026-12-01), "Match the Qt Widgets race's suppression anywhere on the stack, as x64 needs" (2026-12-01) |
| **Updates** | [0024](0024-continuous-integration.md) (sanitizers stay out of CI), [0029](0029-randomised-tests.md) (ThreadSanitizer is by hand only) |
| **Updated by** | [0060](0060-every-tool-on-worker-threads.md) (on every push, with the chaos test) |
| **Related** | [0015](0015-threaded-transport.md) (the worker thread), [0006](0006-containers.md) (containers) |

## Summary

A weekly workflow builds Sonde with ThreadSanitizer and runs the unit tests
and the smoke test, in both threading modes, inside a Docker image that has
Qt 6.8's qtbase, qtshadertools and qtdeclarative built with
`-fsanitize=thread`. Because Qt itself is instrumented, TSan sees Qt's own
locking and event queue, and a report means a race, not a blind spot. The
image takes hours to build, so a workflow of its own builds it, by hand and
when its Dockerfile changes on master, and publishes it to GHCR as
`ghcr.io/asgeir/sonde-tsan-qt`. Everything runs on the free, standard
GitHub-hosted runners.

## Motivation

[0015](0015-threaded-transport.md) put the transports and dispatch on a
worker thread. That is the only code in Sonde where two threads share state,
and its rules (one owner per piece of state, hand-overs through `HomeLink`,
immutable catalog snapshots) are checked only by review and by TSan runs
someone remembers to do.

Those runs are weak today:
- **Against an uninstrumented Qt** (Homebrew's, the official binaries,
  Debian's), TSan can't see the synchronisation inside Qt. Sonde works around
  that by passing everything through `HomeLink`'s mutex
  ([developing.md, "Sanitizers"](../guide/developing.md#sanitizers)), but a
  hand-over that relies on Qt's queued connections alone is invisible to it,
  in either direction: a missed race, or a report that isn't one.
- **The chaos test's thread image** ([0029](0029-randomised-tests.md)) runs
  against Debian's Qt. It reports races between Qt's own threads, and
  `tests/chaos/tsan.supp` has to silence whole libraries, which could hide
  Sonde's races too. So 0029's decision, a weekly TSan run, was never put
  into practice.
- **Nothing runs it on a schedule.** 0024 left the sanitizers out of CI.

**Goals:**
- A TSan run with no suppressions for Qt, so that any report is worth
  reading.
- The designed tests: every unit test (ctest already runs each in both
  threading modes) and the smoke test, also with `SONDE_THREADED=1`.
- Weekly, and by hand; on free runners only.
- Reproducible locally with Docker, with the same image.

**Non-goals:**
- Running it on every push. Under TSan the tests are several times slower;
  weekly catches a race within a week of it landing, which is enough for the
  one threaded code path.
- macOS and Windows. TSan with an instrumented Qt is a Linux build; the code
  under test is not platform-specific.
- The chaos test under this image. It is the natural next step (see
  [Open questions](#open-questions)), but its image and lockdown are
  separate.
- Instrumenting the rest of the system (libstdc++, fontconfig, FreeType,
  ICU). They either have no threads of their own or synchronise through
  `pthread`, which TSan intercepts.

## Design

### The image

`tests/tsan/Dockerfile`, on `debian:trixie` like the other images, with
Debian's Clang 19 and `llvm-19` (for `llvm-symbolizer`):

| Stage | What |
|-------|------|
| `toolchain` | clang, cmake, ninja, python3, the headers Qt needs (fontconfig, FreeType, libpng, zlib, ICU) |
| `qtbase` | qtbase 6.8.5, configured with `-sanitize thread` |
| `qtdeclarative` | qtshadertools 6.8.5 (qtdeclarative needs its `qsb`), then qtdeclarative 6.8.5 |
| final | the toolchain plus the installed Qt in `/opt/qt`, nothing else |

- **Sources:** the `opensource-src` tarballs from `download.qt.io/archive`,
  checked against their published SHA-256, which the Dockerfile pins.
  6.8.5 is the newest open-source 6.8 release, and 6.8 is Sonde's minimum.
- **Configure:** `-release -sanitize thread -nomake tests -nomake examples`,
  with `-gline-tables-only`, so reports have file and line without the size
  of full debug info. Each stage builds, installs and deletes its build tree
  in one `RUN`, so no layer keeps it.
- **Trimmed,** for build time and to keep uninstrumented threads out:
  - `-no-opengl`: no Mesa, whose llvmpipe threads TSan can't see. Qt Quick
    uses its software renderer (`QT_QUICK_BACKEND=software` in the image),
    with the `offscreen` platform the tests already use.
  - `-no-xcb`, `-no-dbus`, `-no-glib`, `-no-openssl`, and no Qt SQL: none
    is used by Sonde or its tests, and GLib and D-Bus start threads of
    their own.
  - qtdeclarative: no QML tooling Sonde doesn't need (`qmlls`, the language
    server, `qmldom` tooling where its features allow).
- **Qt's own build tools** (`moc`, `qmlcachegen`, `qsb`) are instrumented
  too, so the Qt build runs with `TSAN_OPTIONS=report_bugs=0`. Reports from
  them are Qt's business, not Sonde's.
- **Labels:** `org.opencontainers.image.source` names the repository, so
  GHCR links the package to it, and the Qt version.

### Building it: `tsan-image.yml`

- **Triggers:** `workflow_dispatch`, and pushes to master that change
  `tests/tsan/Dockerfile` or the workflow itself. Not every push: the build
  takes hours.
- **Two jobs,** because one job on a hosted runner may run for 6 hours and
  this one's length isn't known yet:
  1. `qtbase` builds the stages up to `qtbase` and exports them to a
     registry cache (`ghcr.io/asgeir/sonde-tsan-qt:buildcache`, `mode=max`).
  2. `qtdeclarative` builds the whole image, taking `qtbase` from that
     cache, and pushes it.

  If a run fails in the second job, rerunning it reuses the first job's
  work.
- **Disk:** a standard runner guarantees 14 GB. The jobs first delete the
  preinstalled toolchains the build doesn't use (.NET, Android, GHC, the
  tool cache) and print `df -h`, so a run that comes close shows it.
- **Tags:** `6.8.5` from master. A dispatch from another branch pushes
  `6.8.5-<branch>` instead, so a change to the image can be tried without
  replacing the one the weekly run uses.
- **Permissions:** `packages: write`, with `GITHUB_TOKEN`; nothing else.

### Running it: `tsan.yml`

- **Triggers:** weekly (`schedule`, Sunday night), and `workflow_dispatch`
  with an input for the image tag (default `6.8.5`), so a branch's image can
  be tested.
- **One job on `ubuntu-24.04`:**
  1. `sudo sysctl vm.mmap_rnd_bits=28`. The runner's kernel uses 32 bits of
     address randomisation, which TSan can't map its shadow memory around.
     Newer TSan re-executes itself without randomisation instead, but
     Docker's default seccomp profile refuses that `personality()` call, so
     the host setting is what works.
  2. Pull the image (logged in with `GITHUB_TOKEN`, `packages: read`).
  3. `python tests/tsan/run.py`, which runs the image with the checkout
     mounted, as the runner's user, and in it:
     - configures `build-tsan` with Clang, `-fsanitize=thread -O1
       -gline-tables-only`, Debug, examples on (the smoke test needs them);
     - `tools/check.py test` (build, ctest, smoke test), then
       `tools/check.py smoke-threaded`;
     - with `TSAN_OPTIONS=log_path=/out/tsan:halt_on_error=0:second_deadlock_stack=1`,
       so every process, including the applications the smoke test starts,
       writes its reports to a file of its own.
  4. **The job fails if any test fails or any report file exists,** and
     uploads the reports as an artifact. Each report's first Sonde frame is
     also printed as an error annotation, so the summary page says where.
- **Timeouts.** TSan makes the tests several times slower. Two limits
  become settable, with today's values as defaults: the ctest `TIMEOUT`
  (`SONDE_TEST_TIMEOUT`, a CMake cache variable, 60 s) and the smoke test's
  (`SONDE_SMOKE_TIMEOUT`, an environment variable `check.py` reads, 300 s).
  The run sets both higher. The tests' own waits (`waitUntil`'s 5 s, the
  5 s start timeout of 0015) stay as they are: a test that fails only under
  TSan's slowness has a timing assumption, which is a bug to fix like any
  other, not a limit to raise.
- **Locally:** `python3 tests/tsan/run.py` pulls the image and does the
  same. Docker Desktop's VM may need the same `sysctl`; `run.py` says so if
  TSan fails to start.

### Reports and suppressions

- A report is a bug until shown otherwise. The fix goes in Sonde, kept to
  the smallest change that makes the hand-over correct (while 0031 reworks
  the public API on another branch).
- **No suppression file to start with.** (Changed while implementing: see
  the [implementation notes](#implementation-notes).) One is added only for a
  demonstrated false positive in third-party code, one entry per report,
  each with a comment saying what it is and why it is not a race. Qt is
  instrumented, so "it's in Qt" is not enough: a race between Qt's threads
  is reported to Qt, and suppressed by its function, not its library.
- `tests/chaos/tsan.supp` stays as it is, for the chaos image's runs
  against Debian's Qt.

## Alternatives considered

- **Building Qt in the weekly job itself,** with a cache: the cache is
  limited to 10 GB per repository and evicted after a week unused, which a
  weekly job would hit every time. An image is built once and kept.
- **Ubuntu's or Debian's packaged Qt, with suppressions:** what the chaos
  image does today. See [Motivation](#motivation): it either reports Qt's
  internals or suppresses so broadly that Sonde's races hide too.
- **The whole of Qt (`qt-everywhere`, `-submodules qtdeclarative`):** one
  tarball of about 1 GB, far more than the three modules needed, and more
  disk than a runner can spare.
- **GCC instead of Clang:** both support TSan. Clang's
  `-gline-tables-only` keeps the image smaller, and its TSan runtime is
  the one LLVM fixes first. The other CI jobs keep using GCC, so both
  compilers are still covered.
- **A larger or self-hosted runner:** larger runners cost money, and a
  self-hosted one would run strangers' pull requests. Two jobs on standard
  runners fit.
- **Keeping OpenGL with Mesa's llvmpipe:** closer to a desktop, but Mesa
  would need building with TSan as well, or its threads suppressed. The
  software renderer is what the containers already use in practice.

## Implementation notes

"Run ThreadSanitizer weekly, against a Qt built with it" (2026-12-01). Tried
first in Docker Desktop on arm64 (a Mac), not yet on GitHub's x64 runners.
Where it differs from the design above, and what it found:

- **The image** needs Debian's `libclang-rt-19-dev` besides `clang`: the
  TSan runtime is packaged on its own, and without it Qt's configure fails a
  check that has nothing to do with it ("a std::atomic implementation that
  fails for function pointers"). qtdeclarative needed no trimming:
  without qtlanguageserver it leaves `qmlls` out by itself. On arm64 with 6
  jobs, qtbase took 15 minutes and the rest 26; the image is 1.8 GB.
- **Sonde is built Debug, at `-O1`, with full debug info,** not
  `-gline-tables-only`: the build tree isn't kept, so its size doesn't
  matter, and full debug info gives better reports.
- **The checkout is mounted at `/sonde`,** not `/src`: Qt was built from
  `/src/qtbase`, and reports name Qt's files by that path, so `/src` couldn't
  tell Sonde's frames from Qt's.
- **Clang 19 reports Qt's logging macros** (`qCInfo(category) << ...`)
  under `-Wc++20-extensions`. Clang 20 moved that to
  `-Wvariadic-macro-arguments-omitted`, which `SondeWarnings.cmake` already
  turns off for the examples and tests; for older Clang it now turns off
  `-Wc++20-extensions` for them instead. The libraries keep both.
- **`check.py` gained `unit` and `smoke`,** so the run goes on to the smoke
  tests after a unit test fails, and one run lists every report.
- **The smoke test's `tools/sonde` check** assumed the build is in `build/`.
  It is skipped for other build directories now, as the examples' check
  next to it already was.
- **What TSan reported.** No race in Sonde's own code. Four kinds of report,
  each with Qt's code on both sides:
  1. *A false positive in PCRE2's JIT* (Qt's bundled copy). It scans a
     subject with vector loads that read past its end, by design and within
     the page. On arm64 those loads are C code that TSan instruments
     (`pcre2_jit_neon_inc.h`), so a match next to freed memory is reported
     as a heap-use-after-free; on x64 they are JIT-generated code, which TSan
     doesn't see. The image sets `QT_ENABLE_REGEXP_JIT=0`, so PCRE2 uses its
     interpreter, and needs no suppression.
  2. *A race in Qt Network.* When a request ends, Qt's HTTP thread deletes
     its `QHttpThreadDelegate`, whose children call virtual functions on the
     `QNetworkReply` (`QObject::~QObject`, qobject.cpp:1084) while the main
     thread deletes it. Reached by the `sonde` command, which deletes a
     reply after it has finished. It made `sonde` exit with TSan's status 66,
     which failed five smoke checks.
  3. *A race in Qt Widgets.* `QApplication::notify()` runs on every thread
     with an event loop (here the worker thread of 0015) and reads the
     gesture manager without a lock, while the GUI thread creates it the
     first time a widget grabs a gesture. Reached by the widgets demo.
  4. *A race in Qt Core.* Connecting to a signal can grow the sender's
     signal vector, which `resizeSignalVector()` publishes with a relaxed
     store; a signal emitted on another thread reads it with a relaxed load
     (`maybeSignalConnected()`). Reached when `LogEventSource` emits a message
     logged on another thread (Qt's QML debug server, in the GUI tests)
     while `Server::addEventSource` connects to it. It failed a few GUI tests
     at random in each run.

  2 to 4 are real races, not false positives, so the rule above didn't
  allow suppressing them. They are Qt's, and Sonde reaches them by using Qt
  as documented, so the run would stay red until Qt fixes them, and would
  report nothing of Sonde's meanwhile. Decided on 2026-12-01: suppress each
  one narrowly, in `tests/tsan/tsan.supp`, by the Qt function the race is
  in (none of them calls back into Sonde's code), with a comment saying what
  it is and that it should go when Qt fixes it. Sonde could avoid 4 by
  emitting log events only once the server has connected, but that changes
  the library while 0031 reworks it.
- **On GitHub's x64 runners** (first runs from the branch, with temporary
  push triggers, because GitHub only lets a workflow be started by hand once
  it is on master): the image took 67 minutes (qtbase 28, the rest 39), and
  the TSan run under 5. The PCRE2 report doesn't occur there, as expected.
  The Qt Widgets race does, in another form: the worker thread reads into the
  gesture manager while it is being constructed, so its suppression matches
  `QGestureManager::instance` anywhere on the stack rather than on top. With
  that, the run passed: about a minute of unit tests and 23 seconds for each
  smoke test, with no reports. The temporary triggers were then removed, in
  "Remove the TSan workflows' temporary branch triggers" (2026-12-01), and
  the branch's image (`6.8.5-claude-tsan-ci-6ecc56`) stays in GHCR until
  master's is built.
- **With those,** the unit tests (three times over) and the smoke test pass
  in both threading modes, with no reports. One smoke check fails locally
  only: "the disk's spelling of the path counts", because the checkout is
  mounted from the Mac's case-insensitive disk into a Linux container, where
  the path exists in capitals but isn't canonicalised to the disk's
  spelling. Only macOS and Windows report a path as the disk spells it, so
  the check now runs only there, in "Run the disk's-spelling smoke check only
  where the system reports the disk's spelling" (2026-12-01).
- **An image for arm64 too.** tsan-image.yml built the image on x64 runners only,
  so `run.py` couldn't pull it on an Apple silicon Mac ("no matching manifest for
  linux/arm64"), though the image was first built there. In "Build the TSan image for
  arm64 too" (2026-12-14) each architecture is built on a runner of its own kind
  (`ubuntu-24.04-arm` for arm64), not under QEMU: Qt's instrumented tools run while it
  builds, and TSan can't run under emulation. Each has its own build cache, and a last
  job joins the two under the one tag. Built locally in Docker Desktop on an M-series
  Mac with 6 jobs, the image took 33 minutes (qtbase 13) and came to 1.9 GB; in it, the
  `Threading`, `StackSamplesTest` and `SlotsTest` tests passed in both threading modes
  with no reports. When the pull fails, `run.py` now says how to build the image and use
  it with `--image ... --no-pull`.

## Open questions

1. **Make the GHCR package public?** Settled on 2026-12-02: it is public.
   GHCR made it public by itself, since a workflow of this public repository
   published it with the repository as its source, not private as expected
   above. Anyone can pull it for a local run, without signing in.
2. **The chaos test against this image,** in the weekly run: the image
   would become the base of a variant of `tests/chaos/Dockerfile`, keeping
   the chaos container's lockdown. Proposed as a follow-up once this runs
   green, after which `tests/chaos/tsan.supp` could go.
3. **Newer Qt.** The image builds 6.8, the minimum. Moving it to the newest
   Qt later is a tag and two checksums.

## References

- [tests/tsan/Dockerfile](../../tests/tsan/Dockerfile), [run.py](../../tests/tsan/run.py),
  [run-in-container.sh](../../tests/tsan/run-in-container.sh), [tsan.supp](../../tests/tsan/tsan.supp)
- [tsan-image.yml](../../.github/workflows/tsan-image.yml), [tsan.yml](../../.github/workflows/tsan.yml)
- [ci.yml](../../.github/workflows/ci.yml), [chaos.yml](../../.github/workflows/chaos.yml),
  `tests/chaos/tsan.supp`
- [developing.md, "Continuous integration"](../guide/developing.md#continuous-integration)
  and ["Sanitizers"](../guide/developing.md#sanitizers)
