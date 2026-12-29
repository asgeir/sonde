# 0175: Arguments for `sonde start`

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Give the application arguments for one start" (2026-12-29) |
| **Created** | 2026-12-29 |
| **Updated** | 2026-12-29 |
| **Related** | [0159](0159-several-applications-in-a-project.md) (an application of its own in `"apps"`), [rough edges](../rough-edges.md) |

## Summary

`sonde start` runs the application with the command in `.sonde/config.json`'s `"run"`,
and nothing else: an agent can't start it with `--scene showcase` once, or paused, without
editing the configuration. With this design, `sonde start -- ARGS...` and
`sonde restart -- ARGS...` add `ARGS` to the end of `"run"` for that start, as `cargo run --`
and `dotnet run --` do. A repro script's `start()` and `restart()` take them too, and
`sonde status` says what the running copy was started with.

## Motivation

From Mote's list, on 2026-12-29: Mote's showcase needs `--scene showcase`, and a repeatable
screenshot needs `--paused` too, and `sonde start` takes only `--no-build`. Mote's
workaround is an application of its own in `"apps"` (0159) that always starts paused, which
is a copy of the configuration for each combination of options.

`sonde start` is also how an agent reproduces a bug: "start it with this file open", "with
this flag set". Today each of those is an edit of `.sonde/config.json`, which is shared with
the user and checked in, or a start outside `sonde`, which loses what `sonde start` gives:
the build, the endpoints, the log, the pid record and `sonde stop`.

**Goals:** arguments for one start, from the command line and from a repro script, with no
change to the configuration; and a way to see which arguments the running copy has.

**Non-goals:** named sets of arguments in the configuration (`"apps"` already does that,
for a set used often); arguments for `"build"`; a different `"env"` for one start.

## Prior art

### The MCP specification

Read on 2026-12-29: [transports, 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports)
says only that "the client launches the MCP server as a subprocess"; the command and its
arguments are the client's configuration (each client's `command` and `args`), not the
protocol's. Nothing in the specification, its extensions or the SEPs in
[the survey](../research/mcp-seps-2026-12.md) covers how a tool starts the *application*
that embeds a server, which is what `sonde start` does. **Not applicable.**

### Other prior art

- **[`cargo run`](https://doc.rust-lang.org/cargo/commands/cargo-run.html):** `cargo run
  [options] [-- args]`; everything after `--` goes to the program, for that run only.
  **Used:** the form, and nothing remembered between runs.
- **[`dotnet run`](https://learn.microsoft.com/en-us/dotnet/core/tools/dotnet-run):** the
  same `--`. It also passes on arguments it doesn't recognise without one, which its page
  warns can be misread; and a launch profile's `commandLineArgs` are *replaced* by
  arguments on the command line. **Used:** `--` only (D1). **Not used:** replacing
  `"run"`'s own arguments (D2).
- **Sonde's own `sonde run SCRIPT ARG...`** passes `ARG...` to the script as `args`, with
  no `--`: the script's name ends `sonde`'s own options. `sonde start` has no such word, so
  it needs the `--`.

## Decisions

### D1. How the arguments are given

- **A (recommended): after `--`:** `sonde start --no-build -- --scene showcase --paused`.
  Everything after the first `--` is the application's, whatever it looks like, so an
  application option can never be taken for one of `sonde`'s (`--app`, `--no-build`). The
  form cargo and dotnet use, which agents know.
- B: a repeated option, `--arg --scene --arg showcase`. Unambiguous, but long, and unlike
  any tool an agent has seen.
- C: anything `sonde start` doesn't recognise, as dotnet allows. A typo in a `sonde` option
  would reach the application instead of failing.

*Decided (2026-12-29):* A, as recommended.

### D2. With `"run"`'s own arguments

- **A (recommended): added after them.** `"run": ["build/mote", "--log", "debug"]` and
  `-- --paused` run `build/mote --log debug --paused`. What the project always needs stays
  in the configuration; the start adds to it. Most programs take the last of a repeated
  option, so a start can still override one.
- B: in place of them, as a dotnet launch profile's. A start would have to repeat what the
  project always needs, and may not know it.

*Decided (2026-12-29):* A, as recommended.

### D3. `sonde restart`

`restart` is "the same as start" today.

- **A (recommended): the same, still.** `sonde restart -- ARGS` takes them, and without
  them starts with `"run"` alone, as `start` does. Nothing is remembered: what runs is what
  the command line says, and an agent that wants the same arguments again gives them again,
  as with cargo.
- B: `restart` without arguments reuses the last start's. Handy after a rebuild, but what
  runs then depends on a file the agent can't see, and `start` and `restart` would differ
  for the first time.

*Decided (2026-12-29):* A, as recommended.

### D4. Repro scripts

A script's `start()` and `restart()` take nothing today, and always build (the native
function underneath takes a `build` flag, which the script's `start()` doesn't pass on).

- **A (recommended): `start({ args, build })`,** and the same for `restart()`; `start()`
  stays as it is. A script that starts its application with arguments repeats exactly, from
  the script alone, and `build: false` gives scripts what `--no-build` gives the command.
- B: `start(args)`, an array. Shorter, but a second setting, such as `build`, would need
  another form later.

*Decided (2026-12-29):* A, as recommended.

### D5. Saying what the running copy was started with

- **A (recommended): `sonde start` prints them, and `sonde status` shows them.** The line
  "started pid 4127" becomes "started pid 4127: build/mote --log debug --paused" when the
  start had arguments, and the pid record keeps them for `status`. An agent that comes back
  to a running copy can see it was started paused.
- B: nothing. The arguments are in the agent's own history, but not in a later session's,
  or the user's.

*Decided (2026-12-29):* A, as recommended.

## Design

### The command (`tools/cli/commands.cpp`, `main.cpp`, `run.cpp`)

`sonde start [--no-build] [-- ARGS...]` and `sonde restart [--no-build] [-- ARGS...]`. The
parser already stops at `--`; the start's spec gains a positional, "ARGS", for what comes
after it, which only a `--` can reach (a bare word before it is still refused, so a
mistyped option isn't taken for the application's).

`start(config, project, build, extra)` appends `extra` to `runCommand()`'s list. The pid
record gains `"args"`, the extra arguments, when there are any. `start` prints the whole
command line, `"run"` and the extra, after "started pid N:" when there are extra
arguments; `status` prints a line "started with: …" when the record has them.

### Repro scripts (`tools/cli/script.cpp`, `types.cpp`)

`start()` and `restart()` take nothing, as today, or an object
`{ args?: string[], build?: boolean }`. Anything else ends the script with exit status 3,
naming what was wrong. `sonde types` declares:

```ts
declare function start(options?: { args?: string[]; build?: boolean }): void;
```

### Tests

In `tests/cli/test_cli.cpp`: the extra arguments reach the application after `"run"`'s
(a helper program that writes its arguments to its log); `restart` without them starts
without them; `status` shows them; an option before `--` that `sonde` doesn't know is still
refused. A script's `start({ args })` in the script tests. And Sonde on Sonde: an example
started with an argument it reads, through `build/sonde`.

### Documentation

agent-loop.md, where `sonde start` is set up; repro-scripts.md's helpers; the command's
help and man page (from `commands.cpp`); features.md; the changelog. The rough edge moves
to Fixed.

## Alternatives considered

- **Named argument sets in `.sonde/config.json`** (`"profiles": {"paused": [...]}`, with
  `sonde start --profile paused`). It names what is used often, but `"apps"` already does
  that, and a one-off start still needs the command line.
- **An environment variable** (`SONDE_ARGS`). Invisible in the command, and it would need
  quoting rules of its own.

## Implementation notes

In "Give the application arguments for one start" (2026-12-29):

- **`--app` after `--` was taken as `sonde`'s.** `sonde` takes `--app NAME` from anywhere
  on the line, so `sonde start -- --app x` chose an application called `x`. It now stops at
  the first `--`, which the smoke test checks.
- **The tests are in the smoke test, not `test_cli.cpp`.** They start the widgets demo
  through `sonde`, which `test_cli.cpp` doesn't, and read the arguments back with
  `app_info`, whose `arguments` the demo's own command-line parser had accepted: its
  `--local`, and after its own `--`, any word. The demo refuses options it doesn't know,
  which is how the first try showed the arguments arrive.
- **`start()` in a script never took `build`.** The native function did, but the
  prelude's `start()` passed `true` always; `start({ build: false })` now reaches it. The
  prelude checks the options and hands the native function a JSON array.
- **The printed command quotes as a shell would read it back:** `--local 'a b'`.
- **`examples/repro-scripts/sonde.d.ts`** declares the new `start()` and `restart()`, as
  `sonde types` writes them.

## References

- `tools/cli/commands.cpp`: `addRunCommands()`
- `tools/cli/main.cpp`: `applicationCommand()`
- `tools/cli/run.cpp`: `start()`, `startApplication()`, `runCommand()`, `writePidTo()`,
  `status()`
- `tools/cli/script.cpp`: `nativeStart()`; `tools/cli/types.cpp`
- `docs/guide/agent-loop.md`, `docs/guide/repro-scripts.md`
