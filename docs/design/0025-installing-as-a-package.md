# 0025: Installing Sonde as a package

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-01 |
| **Updated** | 2026-12-13 |
| **Updated by** | [0030](0030-sonde-command-in-cpp.md) (what an install contains) |
| **Implemented in** | "Install QtMcp as a CMake package" (2026-12-01), "Keep Qt's RPATH in an install, and resolve short Windows paths as qtmcp-run does" (2026-12-01) |
| **Related** | [0007](0007-limits-hardening-fuzzing.md) (release builds), [0010](0010-agent-loop.md) (`sonde`, `sonde-bridge`), [0024](0024-continuous-integration.md) (CI) |

## Summary

Sonde can be installed (`cmake --install`) and then found with
`find_package(Sonde)`. That gives applications a third way in, after
`add_subdirectory` and FetchContent. It also makes packages possible: vcpkg,
Conan, Homebrew and Linux distributions. The installed targets have the same
names as in a source build (`Sonde::Widgets` and the others), so an
application's CMake doesn't change with the way it gets Sonde. The install
also includes `sonde-bridge`, the agent-loop scripts, and the files they need.
CI installs Sonde and builds a small application against it.

## Motivation

Today Sonde has no `install()` rules. An application has to build Sonde from
source as part of its own build. That means:
- **Every application builds Sonde again,** in every build directory, and
  needs its sources: a submodule, a copy, or a download at configure time.
- **No package manager can carry it.** vcpkg ports, Conan recipes, Homebrew
  formulae and distribution packages all work from an install. Many teams take
  all their dependencies that way, and won't add a FetchContent download.
- **Tools outside a build can't find it.** `sonde-bridge` is only in a build
  directory. `sonde` looks for it in `build/` in its own checkout, or on
  `PATH`.

**Goals:**
- `cmake --install` installs the libraries, the public headers, CMake package
  files, `sonde-bridge` and the agent-loop scripts. The result can be moved to
  another directory (it is relocatable).
- `find_package(Sonde 0.5 REQUIRED COMPONENTS Widgets)` works, and finds Qt
  for the application.
- The same application CMake works with `find_package`, `add_subdirectory`
  and FetchContent.
- Static and shared builds, Debug and Release, on Linux, macOS and Windows.
- CI checks it.

**Non-goals:**
- Writing the packages themselves: a vcpkg port, a Conan recipe, a Homebrew
  formula. This makes them possible; each can follow on its own.
- pkg-config and qmake support. Qt 6 applications build with CMake.
- Binary releases on GitHub.
- Changing what is safe to ship. Installing Sonde doesn't make the built-in
  tools suitable for release builds ([release.md](../guide/release.md)).

## Design

### What is installed

Paths follow `GNUInstallDirs`.

| What | Where | Notes |
|------|-------|-------|
| `SondeCore`, `SondeGui`, `SondeWidgets`, `SondeQuick` | `lib/` (DLLs in `bin/`) | Only those that were built: Widgets and Quick are optional |
| Public headers, `sonde/*.h` | `include/sonde/` | Only the public API. Private `*_p.h` headers and the generated word list stay out |
| Export headers, `sonde/sonde_*_export.h` | `include/sonde/` | Generated; the public headers include them |
| `sonde-bridge` | `bin/` | If `SONDE_BUILD_BRIDGE` |
| `sonde`, `sonde`, `sonde bridge --docker` | `bin/` | The agent-loop scripts ([0010](0010-agent-loop.md)) |
| `bip39-english.txt` and its license | `share/sonde/` | `sonde` reads it to compute instance keys, as the library does ([0018](0018-endpoints-per-checkout.md)) |
| `templates/` | `share/sonde/templates/` | The IDE and agent templates from [agent-loop.md](../guide/agent-loop.md) |
| `LICENSE` | `share/doc/sonde/` | |
| `SondeConfig.cmake`, `SondeConfigVersion.cmake`, `SondeTargets*.cmake` | `lib/cmake/Sonde/` | |

Examples, tests, fuzzers, the design docs and the guides aren't installed.

### Targets and components

- **One export set,** `SondeTargets`, with the namespace `Sonde::`. Each
  library's `EXPORT_NAME` is its component name, so the installed targets are
  `Sonde::Core`, `Sonde::Gui`, `Sonde::Widgets` and `Sonde::Quick`. These are
  the names of today's aliases. `sonde-bridge` is exported as
  `Sonde::sonde-bridge`, so a CMake project can find it with
  `$<TARGET_FILE:...>`.
- **Components:** `find_package(Sonde COMPONENTS Widgets Quick)`.
  - Each requested component is checked, and `Sonde_<Component>_FOUND` is set.
  - A component that wasn't built (Quick, on a machine without Qt Quick)
    fails a `REQUIRED` find with a message naming it.
  - Without `COMPONENTS`, everything installed is available.
  - A component brings in the ones it depends on: Widgets brings Gui and Core.
- **Include directories:** `$<BUILD_INTERFACE:...>` for the source and build
  directories, as now. `$<INSTALL_INTERFACE:include>` for the install, so
  `#include <sonde/server.h>` works the same way in both.

### Qt as a dependency

`SondeConfig.cmake` finds Qt for the application with `find_dependency`,
asking only for the Qt modules of the components requested: Core and Network
always, Gui, Widgets, Quick and Qml as needed.

**It asks for at least the Qt version Sonde was built with,** not 6.8. A
static Sonde built against Qt 6.12's headers can use API from Qt 6.12, and
would fail to link (or link and then misbehave) against Qt 6.8. The version
goes into the config file when Sonde is configured. A package for an older
Qt is built against that Qt.

The application is still the one that chooses which Qt to use: it calls
`find_package(Qt6 ...)` first, as usual. Sonde's `find_dependency` then
finds the same Qt, and checks its version.

### Versions

- **`SondeConfigVersion.cmake` uses `SameMinorVersion` while Sonde is 0.x.**
  0.5.2 satisfies `find_package(Sonde 0.5)` but not `0.4`. Before 1.0, a
  minor release may change the API, as 0.3 to 0.4 did. At 1.0 this becomes
  `SameMajorVersion`.
- **Shared libraries** get `VERSION` (0.5.0) and `SOVERSION`. Until 1.0 the
  SOVERSION is `MAJOR.MINOR` (`0.5`), for the same reason.

### Debug and Release

- **On Windows, a debug library can't be linked into a release application,
  or the other way round.** They use different C++ runtimes. So Debug builds
  get Qt's own postfix, `d` (`SondeCored.lib`), on Windows only. A package can
  then install both configurations into one prefix. The export files have one
  part for each configuration, and CMake picks the one that matches the
  application's build.
- On Linux and macOS there's no postfix, as with Qt there. Mixing
  configurations works there, so one install is enough.

### Static and shared

- **Static** stays the default. The installed static libraries carry their
  `SONDE_*_STATIC_DEFINE` definitions, and their links to each other and to
  Qt, in the exported targets, so the application links them in the right
  order.
- **Shared** installs the libraries with an install RPATH of `$ORIGIN`
  (`@loader_path` on macOS), so each finds the ones it links (Gui finds
  Core). An application finds them as it finds any other shared library in
  that prefix. `sonde-bridge` doesn't link Sonde, only Qt.

### When Sonde is part of another build

`SONDE_INSTALL` decides whether the install rules exist. It is on by default
when Sonde is the top-level project. It is off when Sonde is pulled in with
`add_subdirectory` or FetchContent, so an application's own `cmake --install`
or CPack package doesn't quietly include a debug server. The application can
turn it on. The other `SONDE_BUILD_*` options are unchanged.

### The scripts

- **`sonde` finds its word list** next to itself in a checkout
  (`../src/core/wordlist/`), or in an install (`../share/sonde/`). It fails as
  it does now if neither exists.
- **It finds `sonde-bridge`** in this order: the configuration's `"bridge"`;
  the checkout's `build/tools/bridge/`; the same directory as `sonde`,
  which is where the install puts both; then `PATH`.
- **The scripts are installed as they are,** with their `#!/usr/bin/env
  python3` lines. On Windows they run as `python sonde ...`, as
  [agent-loop.md](../guide/agent-loop.md) already says.

### CI

Each `test` job in [0024](0024-continuous-integration.md) gets two more
steps, after the tests:
1. `cmake --install build --prefix <temp>`.
2. Configure, build and run `tests/package/`. It is a small application that
   calls `find_package(Sonde REQUIRED COMPONENTS Widgets Quick)`, links both,
   and starts an MCP server. A script calls `app_info` on it through the
   installed `sonde-bridge`, and checks the answer. The installed `sonde`
   computes its instance key, which checks that the word list was found.

The Windows job also installs a Release build into the same prefix, and
builds the application in both configurations. That checks the postfix.

A test of moving the install: on Linux, the prefix is moved after installing
and before the application is configured, to check that the install is
relocatable.

## Alternatives considered

- **Writing `SondeConfig.cmake` by hand,** without `install(EXPORT)`: it would
  have to repeat every target's link libraries and definitions, and keep them
  in step with the build. The exported targets are generated from the build
  itself.
- **Qt's own module machinery** (`qt_internal_add_module`): it is internal to
  Qt, changes between Qt versions, and isn't meant for projects outside Qt.
- **Installing the private headers too,** so the install looks like the
  source tree: that would make them part of what an application can include,
  and so part of the API. Only `sonde/*.h` is public now, and that's the line
  worth keeping.
- **Requiring Qt 6.8 in the config,** whatever Sonde was built with: simpler,
  but it lets an application link against an older Qt than Sonde was built
  for. That fails at link time at best.
- **Separate packages per component** (`find_package(SondeWidgets)`): more
  files to install and find, for no gain. Components in one package are what
  Qt itself does.
- **Installing by default as a subproject:** most libraries do, and that is
  how a debug server ends up in a release package without anyone deciding it
  should. Sonde is unusual in that it should be opted into.

## Implementation notes

"Install QtMcp as a CMake package" (2026-12-01). Where it differs from the
design above:

- **The word list and its license go in `share/sonde/wordlist/`,** not
  `share/sonde/`, because both it and Sonde have a file called `LICENSE`.
  The layout under `share/sonde/` now mirrors `src/core/wordlist/`.
- **Sonde's own license goes in `CMAKE_INSTALL_DOCDIR`,** which is
  `share/doc/Sonde` (the project's name, with its capitals).
- **`sonde` also looks for `sonde-bridge` at the top of a checkout's
  build directory,** where Qt puts executables on Windows
  ([0024](0024-continuous-integration.md)).
- **The package test** is `tests/package_test.py`, with the application in
  `tests/package/`. It runs from the CI test jobs, after the smoke test.
  Linux also checks a shared build, and Windows a Release build installed
  into the same prefix as the Debug one. It also checks that an unknown
  component and an older minor version are refused.
- **The first CI run of the package test found two bugs** that only an install
  shows:
  - **The installed `sonde-bridge` couldn't find Qt** on macOS. CMake drops
    the build RPATH when installing, and Qt from the Qt installer is outside
    the system paths. (Homebrew's Qt uses absolute paths, which hid this.)
    The bridge and the shared libraries now keep an RPATH to Qt's library
    directory (`INSTALL_RPATH_USE_LINK_PATH`).
  - **`sonde` and the application computed different instance keys on
    Windows** for a path with an 8.3 short name in it (`C:\Users\RUNNER~1`).
    Python's `realpath` expands short names; `QFileInfo::canonicalFilePath()`
    doesn't. The library now resolves such paths as Python does, with
    `GetFinalPathNameByHandleW`, in one place (`Instance::canonicalPath()`),
    used for the instance key, `app_info`'s `executable` and the paths trust
    grants store.

  Fixed in "Keep Qt's RPATH in an install, and resolve short Windows paths
  as sonde does" (2026-12-01).

## Decisions

Settled on 2026-12-01:

1. **The Python scripts go in `bin/`,** next to `sonde-bridge`. They are
   small, need only Python, and are what the agent loop runs. A packager can
   still move them.
2. **`SameMinorVersion` while Sonde is 0.x.** It is strict, but it matches
   what 0.x minor releases have done: changed the API.
3. **The Debug postfix `d` is on Windows only,** as Qt does.

## References

- `CMakeLists.txt`, `src/*/CMakeLists.txt`, `tools/bridge/CMakeLists.txt`
- `tools/sonde` (`WORDLIST`, `find_bridge()`)
- [using.md, "Step 1: add Sonde to your build"](../guide/using.md#step-1-add-sonde-to-your-build)
- [agent-loop.md](../guide/agent-loop.md)
- CMake: `install(EXPORT)`, `CMakePackageConfigHelpers`, `GNUInstallDirs`
