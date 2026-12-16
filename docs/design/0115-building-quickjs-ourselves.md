# 0115: Building QuickJS from our own target

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Implemented in** | "Build QuickJS from our own target, without its compiler checks (0115)" (2026-12-15) |
| **Created** | 2026-12-15 |
| **Updated** | 2026-12-16 |
| **Updates** | [0035](0035-repro-scripts.md) (how `sonde run`'s engine is built) |
| **Related** | [0097](0097-faster-checks.md) (CI's Windows job and sccache) |

## Summary

QuickJS's own CMakeLists probes the compiler for each warning flag it might use: about
45 checks on MSVC, each a compile. On CI's Windows runners they take 22 of the test
job's 35 s of configure, and 35 of 48 s in the packages job, and every user who builds
Sonde from source on Windows pays the same. This document proposes building the four
QuickJS sources Sonde needs from a target of its own, with the few flags QuickJS
actually needs, and fetching the release without adding its CMake project. The path
that uses an installed QuickJS doesn't change.

## Motivation

CI's report of where Windows' configure goes ("Report where Windows CI's configure
and build time goes", 2026-12-15) found that, of the test job's 51 `try_compile` runs,
about 45 are QuickJS's `COMPILER_SUPPORTS_*` checks from `xcheck_add_c_compiler_flag`.
Most are GCC-style `-W` flags that MSVC can only reject. CMake caches the results, so
only a fresh configure pays, but CI configures fresh every time, three times a run on
Windows, and so does a user's first build. On Linux and macOS the same 32 checks take
about a second.

Goals:
- No compiler checks from QuickJS on any platform.
- The same engine as now, from the same pinned, hashed release.
- Little to keep in step when the pin moves.

Non-goals:
- sccache's cache errors on Windows (20 of 60 calls in a run), and the calls it can't
  cache. They are CI's configuration, not the build's, and are looked at separately.
- An installed QuickJS (`find_package(qjs)`): used as now.

## Prior art

### The MCP specification

Not applicable: this is how Sonde's command-line program is built, not the server.

### Other prior art

- **quickjs-ng's CMake build** ([CMakeLists.txt at
  v0.18.0](https://github.com/quickjs-ng/quickjs/blob/v0.18.0/CMakeLists.txt)): what
  Sonde uses now. It probes every flag on every compiler, the checks this document
  removes. *Not suitable* as it is.
- **quickjs-ng's Meson build** ([meson.build at
  v0.18.0](https://github.com/quickjs-ng/quickjs/blob/v0.18.0/meson.build)): lists the
  flags QuickJS needs, apart from warnings: `-funsigned-char`, or `/J` and
  `/experimental:c11atomics` on MSVC; `_GNU_SOURCE`; `WIN32_LEAN_AND_MEAN` and
  `_WIN32_WINNT=0x0601` on Windows; `m`, `dl` and threads on Unix. *Used* as the list
  for Sonde's target. Note that its CMake build never gives MSVC `/J` (it only probes
  `-funsigned-char`, which MSVC rejects), so Sonde's QuickJS on Windows has signed
  `char` today, unlike Meson's.
- **The amalgamated release** (`quickjs-amalgam.zip`, 572 kB, in the [v0.18.0
  release](https://github.com/quickjs-ng/quickjs/releases/tag/v0.18.0)): one C file,
  "for projects that want to use QuickJS without CMake" (its building guide). *Not
  suitable:* one translation unit compiles serially, where `quickjs.c` already sets
  the Release build's wall time (29 s on Windows), and it is a second download to pin.
- **CMake's FetchContent** (`SOURCE_SUBDIR`, CMake 3.18): may name a directory with no
  CMakeLists.txt, "to avoid adding a project that contains a CMakeLists.txt file in
  its top directory", and works with `FIND_PACKAGE_ARGS` (3.24, Sonde's minimum).
  *Used.* `FetchContent_Populate()` would do it too, but its one-argument form is
  deprecated from CMake 3.30 (CMP0169).

## Decisions

### D1. How to avoid the checks

- **A (recommended): our own target from the fetched sources.** `dtoa.c`,
  `libregexp.c`, `libunicode.c` and `quickjs.c`, with Meson's flags (D2). No checks
  anywhere, for users too, and Sonde decides QuickJS's flags rather than its
  CMakeLists' side effects (`add_compile_options` and `CMAKE_EXE_LINKER_FLAGS` in its
  directory). Costs: about 30 lines of CMake, and a check at each bump of the pin (D3).
- B: seed the `COMPILER_SUPPORTS_*` cache entries before adding QuickJS's project, with
  each compiler's known answers. Keeps upstream's CMakeLists, but a table per compiler
  to keep true, and a renamed flag is checked again quietly.
- C: cache the configure's results between CI runs. CI only; users still pay, and a
  stale cache could give a wrong answer.
- D: leave it. About 22 s of each Windows configure, three a run.

*Decided (2026-12-15):* A, as recommended.

### D2. Which flags our target uses

- **A (recommended): Meson's, with warnings off.** `-funsigned-char` (GCC and Clang),
  `/J` and `/experimental:c11atomics` (MSVC), `_GNU_SOURCE`, the two Windows defines,
  and `m`, `${CMAKE_DL_LIBS}` and threads to link. Its warnings are off (`-w`, `/w`):
  it isn't Sonde's code, and Sonde's warnings already don't reach it. This gives MSVC
  `/J`, which changes `char` to unsigned in QuickJS on Windows, as upstream's Meson
  build and every other platform have it; `sonde run`'s tests on Windows check it.
- B: CMake's, as built today: the same, but without `/J` on MSVC, keeping Windows'
  signed `char`. Smallest change in behaviour, but it keeps a difference from every
  other build of QuickJS that upstream doesn't intend.

*Decided (2026-12-15):* A, as recommended.

### D3. Keeping it in step when the pin moves

- **A (recommended): a configure-time check of the source list,** plus a line in the
  release checklist. At configure, read `set(qjs_sources ...)` from the fetched
  CMakeLists (without running it) and stop with a message if it differs from ours. A
  new source file is the change that breaks quietly at link time or not at all; a new
  flag shows in upstream's Meson file, which the checklist's QuickJS step says to
  compare.
- B: the checklist only. Simpler, but a new source file would show as link errors,
  or, for an optional feature, not at all.

*Decided (2026-12-15):* A, as recommended.

## Design

`cmake/SondeQuickJS.cmake` declares the same pinned, hashed release with
`SOURCE_SUBDIR none` (a directory it doesn't have), so `FetchContent_MakeAvailable`
fetches it, or finds an installed package, without adding QuickJS's project. When it
was fetched, a function adds `qjs`, a static library of the four sources, with D2's
flags and definitions, its directory as a system include directory, no clang-tidy, and
D3's check against the fetched CMakeLists' source list. The installed-package path,
`SONDE_QUICKJS_LICENSE`, `FETCHCONTENT_SOURCE_DIR_QJS` and the target's name `qjs` are
as now, so `tools/cli` doesn't change.

The release checklist's QuickJS step ([developing.md](../guide/developing.md)) adds:
compare the new release's `meson.build` flags with the target's.

Measured, once built: the Windows jobs' configure without QuickJS's checks, in CI's
report.

## Implementation notes

- "Build QuickJS from our own target, without its compiler checks (0115)" (2026-12-15):
  as designed. Locally (macOS), a fresh configure has no `COMPILER_SUPPORTS_*` entries
  in its cache, against 32 before; dropping a file from the target's list stops
  configure with the message D3 describes. The flags upstream's CMakeLists set for Debug
  (`-O0`, `-ggdb`) are left to CMake's Debug defaults, as for Sonde's own code.
- "Link sonde.exe with an 8 MB stack for scripts' recursion" (2026-12-16) answers the
  open question below. On macOS, `ulimit -s 1024` gives the main thread Windows' 1 MB,
  and a script that recursed without end crashed `sonde run` (signal 11), where with
  8 MB it caught `RangeError`. QuickJS measures its limit from the stack pointer when
  the runtime is made, so with 1 MB in all the stack runs out before the limit is
  reached. `sonde.exe` is now linked with `/STACK:8388608` (MSVC, clang-cl) or
  `--stack` (MinGW), as upstream links its programs; the smoke test checks the
  `RangeError` on every platform, Windows CI included. Sizing QuickJS's limit from the
  real stack (`JS_SetMaxStackSize`), which would also cover a small `ulimit` on Linux or
  macOS, and running scripts on a thread of our own were the alternatives; the
  maintainer chose the link flag.

## Open questions

- ~~**`sonde.exe`'s stack.**~~ Answered in the implementation notes: it did crash, and
  is now linked with an 8 MB stack. QuickJS's CMakeLists gives its own programs an
  8 MB stack on Windows, because QuickJS's default JS stack limit (1 MB) is the size of
  MSVC's default main-thread stack. That never reached `sonde.exe`, which runs scripts
  on its main thread with the default limit.

## References

- `cmake/SondeQuickJS.cmake`; `tools/cli/script.cpp` (the runtime).
- `tools/ci_build_report.py` and CI's "sccache's statistics" step (the measurements).
- [developing.md](../guide/developing.md): `SONDE_BUILD_SCRIPTING`, and the release
  checklist.
