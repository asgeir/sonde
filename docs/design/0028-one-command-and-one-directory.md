# 0028: One command, and one project directory

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-01 |
| **Updated** | 2026-12-13 |
| **Implemented in** | "Add the sonde command: qtmcp-run, mcpcall.py and the docker bridge in one" (2026-12-01), "Find the project library in .sonde/qml, and .qtmcp/qml until 0.6" (2026-12-01), "Move the examples' project files to .sonde/, with sonde migrate" (2026-12-01), "Make qtmcp-run, mcpcall.py and qtmcp-docker-bridge run sonde, until 0.6" (2026-12-01), "Use sonde and .sonde/ in the templates, tests, install and guides" (2026-12-01) |
| **Updates** | [0010](0010-agent-loop.md) (`qtmcp-run`), [0006](0006-containers.md) (`qtmcp-docker-bridge`), [0018](0018-endpoints-per-checkout.md) (`endpoint.json`), [0023](0023-qml-template-library.md) (the project library) |
| **Updated by** | [0030](0030-sonde-command-in-cpp.md) (the command, in Python) |
| **Related** | [0026](0026-renaming-to-sonde.md), [0027](0027-tool-names-and-token-cost.md) (the other 0.5 renames) |

## Summary

The three scripts become one command, `sonde`, in the style of `git`: a
subcommand for each job (`sonde start`, `sonde call`, `sonde bridge`,
`sonde trust`, ...). The four places Sonde keeps files in a project become
one directory, `.sonde/`. The old scripts and file locations keep working
through 0.5, with a note, and are removed in 0.6. `sonde migrate` moves a
project's files to their new places.

## Motivation

**Three tools that overlap.**

| Tool | Language | Lines | What it does |
|------|----------|------:|--------------|
| `qtmcp-run` | Python | 923 | build, start, stop and watch the application; endpoints; the bridge for this checkout; trust |
| `mcpcall.py` | Python | 246 | list, describe and call tools from the command line |
| `qtmcp-docker-bridge` | shell | 76 | connect a client to an application in a container |

`qtmcp-run` and `mcpcall.py` each have an MCP client of their own, and both
find the project's endpoint. Someone new has to learn which tool does what.
The `.py` suffix is on one of them only. Two still have the old project name.

**Four places in a project.**

| File | What | In git |
|------|------|--------|
| `.qtmcp-run.json` | how to build and run the application | yes |
| `.qtmcp-run.local.json` | this machine's settings | no |
| `.qtmcp-run/` | pid, logs, `endpoint.json` | no, and each project adds it to its `.gitignore` |
| `.qtmcp/qml/` | the project's QML templates | yes |

Two prefixes, both with the old name, at a project's top level.

**Goals:**
- One command, `sonde`, that does everything the three scripts do, with one
  MCP client and one way to find the project.
- One directory, `.sonde/`, that ignores its own machine-specific files, so a
  project's `.gitignore` needs no line for it.
- Projects and IDE setups made for 0.4 keep working through 0.5, and a single
  command moves them over.

**Non-goals:**
- Publishing the command on PyPI (as `sonde-qt`, because `sonde` is taken).
  That can follow, now that there is one command to publish.
- Changing what any job does: this is a regrouping, not new behaviour.

## Design

### The `sonde` command

One Python file, `tools/sonde`, standard library only, installed in `bin/`
([0025](0025-installing-as-a-package.md)).

| Command | Was |
|---------|-----|
| `sonde start [--no-build]`, `sonde restart` | `qtmcp-run start`, `restart` |
| `sonde stop`, `sonde status`, `sonde log [-n N]` | `qtmcp-run stop`, `status`, `log` |
| `sonde endpoint` | `qtmcp-run endpoint` |
| `sonde bridge` | `qtmcp-run bridge` (`sonde-bridge --reconnect` on this checkout's socket) |
| `sonde bridge --docker CONTAINER [--user U] [--timeout S]` | `qtmcp-docker-bridge CONTAINER SOCKET` |
| `sonde tools` | `mcpcall.py list` |
| `sonde describe [TOOL ...]` | `mcpcall.py describe` |
| `sonde call TOOL [JSON]`, or just `sonde TOOL [JSON]` | `mcpcall.py TOOL [JSON]` |
| `sonde session --reset` | `mcpcall.py reset` |
| `sonde trust NAME... \| --all \| --list \| --revoke NAME...` | `qtmcp-run trust` |
| `sonde migrate` | new: moves a project's files to `.sonde/` |
| `sonde --version` | new |

- **`sonde TOOL`:** tool names have an underscore and subcommands don't
  ([0027](0027-tool-names-and-token-cost.md)), so `sonde window_screenshot`
  can't be mistaken for a subcommand.
- **The socket name for `bridge --docker`** comes from the configuration's
  `local`, as for `sonde bridge`. It can still be given, for a container that
  isn't this checkout's.
- **Options** that several commands share are the same everywhere:
  `--config PATH`, `--url URL` and `--token TOKEN`, with the environment
  variables as before (`SONDE_URL`, `SONDE_TOKEN`).
- **Other commands, as git does it:** `sonde NAME` with a name it doesn't
  know runs `sonde-NAME` from `PATH`, if there is one. So a team can add its
  own subcommands without changing Sonde.
- **`sonde-bridge` stays a C++ program of its own.** It has to run inside
  containers that have no Python, and MCP clients start it directly.
- **Exit statuses** stay as they were: 0, 1 (didn't start), 2 (build failed),
  3 (configuration error).
- **`sonde --version`** says `sonde 0.5.0 (Sonde for Qt)`, so it can be told
  apart from PyPI's unrelated `sonde` if both are on `PATH`.

### The `.sonde/` directory

| Path | Was | In git |
|------|-----|--------|
| `.sonde/config.json` | `.qtmcp-run.json` | yes |
| `.sonde/local.json` | `.qtmcp-run.local.json` | no |
| `.sonde/state/` | `.qtmcp-run/` | no |
| `.sonde/qml/` | `.qtmcp/qml/` | yes |
| `.sonde/.gitignore` | (new) | yes |

- **`.sonde/.gitignore`** contains `state/` and `local.json`. `sonde`
  writes it when it first creates `.sonde/`, so nothing is added to the
  project's own `.gitignore`.
- **Finding the project:** `sonde` looks for `.sonde/config.json` from the
  working directory upwards, as it looked for `.qtmcp-run.json`.
- **The library finds its project library** in `.sonde/qml/`, and the
  checkout by `.sonde/` or `.git` above the executable or the working
  directory ([0023](0023-qml-template-library.md)). Paths in the
  configuration are still relative to the project's root (the directory
  that holds `.sonde/`), not to `.sonde/` itself.
- **The configuration's content doesn't change.**

### Until 0.6

- **The old scripts** stay in `tools/` and in installs, each a few lines
  that print a note to stderr and run `sonde` with the same arguments:
  `qtmcp-run X` runs `sonde X`; `mcpcall.py list` runs `sonde tools`;
  `qtmcp-docker-bridge C S` runs `sonde bridge --docker C S`. The note says
  which command to use instead.
- **The old files:** where `.sonde/config.json` doesn't exist and
  `.qtmcp-run.json` does, `sonde` uses the old files (`.qtmcp-run.json`,
  `.qtmcp-run.local.json`, `.qtmcp-run/`), with a note naming
  `sonde migrate`. The library looks for `.qtmcp/qml/` where `.sonde/qml/`
  doesn't exist, and says so in `ui_template_list`.
- **`sonde migrate`** moves the files: `git mv` where they are tracked, a
  plain move otherwise. It writes `.sonde/.gitignore`, and says which line of
  the project's `.gitignore` (`.qtmcp-run/`) can go. Moving the QML library
  changes the paths that trust grants record, so it updates the user's trust
  file for the files it moved: the user ran it, and the files' content is
  unchanged. It does nothing, and says why, where there's nothing to move or
  where both old and new files exist.

### What changes with it

- The IDE templates (`templates/vscode/`, `templates/clion/`), the agent
  instructions (`templates/agent-instructions.md`) and the `.mcp.json`
  examples in the guides.
- The examples: `examples/parts-bin/` and `examples/pump-monitor/` move to
  `.sonde/`, with `sonde migrate`, which tests it on real projects.
- The smoke, package and Docker tests, which drive the scripts.
- The guides and walkthroughs that show commands.

## Implementation notes

- **`sonde` began as a copy of `qtmcp-run`,** with `mcpcall.py`'s client and the
  docker bridge added, so its history starts with the commit above; `git log
  --follow tools/qtmcp-run` has what came before.
- **The installed `sonde` knows its version:** the install fills in
  `@SONDE_VERSION@` with `configure_file()`. A checkout's `sonde` reads it from
  `CMakeLists.txt`.
- **`sonde migrate` was tried on the two examples first,** which moved their
  files with `git mv`, and on a scratch project with a trusted template, whose
  grant still matched after the move.
- **The starter configuration** is `templates/sonde-config.json`, for
  `.sonde/config.json`: a hidden `templates/.sonde/` would be easy to miss.
- **The library's own messages** say `sonde trust` where they said
  `qtmcp-run trust`.
- **A C++ `sonde`,** on QtCore and QtNetwork, was considered while this was
  built: it would share the library's code for instance keys, paths, the
  configuration directory and the trust file, where the Python copy has
  diverged more than once. It keeps the same commands, so it was left for
  after 0.6.

- **0.6 removed the old scripts and the old project layout.** `sonde`
  refuses a project that still has `.qtmcp-run.json`, naming `sonde
  migrate`, which stays: it is how a project set up before 0.5 gets to 0.6.
  The library no longer looks for `.qtmcp/qml` or the old checkout markers.
  Removed in "Remove the old scripts and the old project layout from sonde" (2026-12-01) and "Remove the library's old names: QTMCP_ variables, tools and QML names" (2026-12-01).

## Alternatives considered

- **A Python package** (`tools/sonde/` with modules): easier to split up,
  but an install would then need a module path set up as well as a script,
  and the one-file script can be copied anywhere. It can become a package
  when it is published on PyPI.
- **Keeping `qtmcp-docker-bridge` in shell:** it needs no Python, but the
  host that runs an MCP client and `sonde` has Python anyway, and in Python
  it can find the socket name from the configuration and share the error
  messages. Inside the container, `sonde-bridge` still needs nothing.
- **Putting the state outside the project** (in `~/.cache/sonde/<hash>`):
  nothing to ignore at all, but the logs are harder to find, and
  [0018](0018-endpoints-per-checkout.md) relies on each checkout having its
  own state next to it.
- **Moving files automatically** on first use: quicker for the user, but it
  changes files in git without being asked. `sonde migrate` does the same
  when the user chooses.
- **One more release with the old names** (removing them in 0.7): 0.5 and
  0.6 come back to back ([0026](0026-renaming-to-sonde.md)), so that new
  users start without them. 0.5 is the step for anyone on 0.4.

## References

- `tools/qtmcp-run`, `tools/mcpcall.py`, `tools/qtmcp-docker-bridge`
- `src/quick/qmltemplates.cpp` (finding the project library)
- [agent-loop.md](../guide/agent-loop.md), [containers.md](../guide/containers.md),
  `templates/`
