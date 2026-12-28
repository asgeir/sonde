# 0167: The endpoint options after every command

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Take the endpoint options after sonde marks and sonde types (0167)" (2026-12-28) |
| **Created** | 2026-12-28 |
| **Updated** | 2026-12-28 |
| **Updates** | [0067](0067-where-sonde-saves-images.md) (options after the command) |
| **Related** | [0068](0068-sonde-in-code-that-isnt-qt.md) (`sonde marks`), [0030](0030-sonde-command-in-cpp.md) (the command in C++) |

## Summary

`sonde call --local NAME` works, and so does `sonde --local NAME marks`, but `sonde marks
--local NAME` fails with "unrecognized arguments: --local". 0067 let the options that say
which application to talk to come after the command as well as before it, but only for the
commands that call tools then. `sonde marks` and `sonde types` came later, or were missed,
and read them only before. This design makes every command that talks to an application
read them after its name too, and tests that a new one does.

## Motivation

Mote, a game sandbox that embeds Sonde, wrote in its rough edges (2026-12-27): `sonde marks
--legs tick.start,tick.grid_done --local mote-sandbox-<instance>` failed with
"unrecognized arguments: --local"; it takes `local:mote-sandbox-<instance>` as a positional
argument, where `sonde call` and `sonde tools` take `--local NAME`. It asked that every
command accept both forms.

Checked on 2026-12-28, with `--local x` after each command's name:

- `tools`, `call`, `describe`, `resources`, `read`, `run` (before the script) and `view`
  take it.
- `marks` and `types` refuse it, though both talk to an application and take it before
  their name.
- `log`, `status`, `endpoint`, `restart`, `record`, `trust` and `symbolize` refuse it, and
  don't use it before their name either: they work on the project's configuration, or on
  files.

### Goals

- Every command that talks to an application reads the endpoint options after its name.
- A command added later can't miss it unnoticed.

### Non-goals

- The options for commands that don't talk to an application: they would be read and
  ignored.
- Changing the other commands' positional arguments.

## Prior art

### The MCP specification

- The [current specification](https://modelcontextprotocol.io/specification/2025-11-25)
  says nothing of a client's command line. *Not applicable.*

### Other prior art

- [cobra](https://github.com/spf13/cobra/blob/main/site/content/user_guide.md#persistent-flags),
  the command-line library of `kubectl`, `gh` and `docker`, has "persistent" flags: "For
  global flags, assign a flag as a persistent flag on the root." They are read after any
  subcommand. *Used:* the endpoint options are Sonde's global flags.
- `git` reads its own options only before the subcommand (`git -C <path> <command>`), and
  each subcommand has its own. *Not used:* `sonde` already reads its options after most
  commands (0067); one rule for all is easier to remember.

## Decisions

### D1. Which commands

- **A (recommended): every command that talks to an application:** `marks` and `types`
  now, besides those 0067 covered. A test walks the command list and checks that each
  such command takes `--local` after its name, so a new command can't miss it.
- B: `marks` only, as Mote hit it. `types` stays different, until someone hits it.
- C: every command. `status` or `log` would then take `--local` and ignore it, which
  looks like it did something.

*Decided (2026-12-28):* A, as recommended.

### D2. What `--local` after `marks` means

- **A (recommended): the same as before it:** it says what `here` is, the application
  read when no `APP` is given. `sonde marks --legs a,b --local NAME` reads NAME, as
  `sonde --local NAME marks --legs a,b` does. `local:NAME` stays the way to name several
  applications in one command.
- B: each `--local` adds an application to the list, so `--local a --local b` reads two.
  But everywhere else a second `--local` replaces the first, and the options would mean
  something different after `marks` than before it.

*Decided (2026-12-28):* A, as recommended.

### D3. `local:NAME` in other commands

- **A (recommended): no.** Mote asked for both forms in every command, but the other
  commands' words are tool names, JSON and scripts' arguments; a word that looks like
  `local:NAME` there could be one of those. `marks` takes `[LABEL=]WHERE` only because it
  reads several applications at once. `--local` stays the one way for the others.
- B: take a first word of the form `local:NAME`, `url:URL` or `docker:...` in every
  command. A second spelling for the same thing, and a tool can't then be named so.

*Decided (2026-12-28):* A, as recommended.

## Design

Assuming the recommendations.

`sonde marks` and `sonde types` read the endpoint options (`--url`, `--local`,
`--docker`, `--user`, `--token`, `--wait`, `--config`, `--app`) anywhere after their name,
as `sonde call` does, before parsing their own. A value given after the command replaces
one given before it.

Each command's entry in the command list (`tools/cli/commands.cpp`) says whether it talks
to an application. A unit test runs each such command with `--local` and a name nothing
listens at, after the command's name, and expects "nothing is listening at the local
socket", not a usage error.

`sonde marks --help` says, after `app`, that `--local` and the other options before or
after the command say what `here` is.

## Implementation notes

All of it is in "Take the endpoint options after sonde marks and sonde types (0167)"
(2026-12-28).

- **The list is `endpointCommands()`,** beside the command documentation in
  `tools/cli/commands.cpp`, not a field of each command's entry: the entries are built
  with positional braces, and a trailing flag would have meant spelling out every field
  before it. The test checks every command on the list, and fails for one it has no
  check for; it can't see a command that talks to an application but isn't on the list.
- **The test calls each command's function in-process,** since the CLI tests run no
  processes: `fail()` throws, so a refused option and an unreachable socket are told
  apart by the message. `run` and `session` are left to the tests that cover them, as
  neither connects when called so.
- **`view` isn't on the list:** it passes its arguments to the viewer, which reads them
  itself, and already takes `--local` after its name.

## References

- Mote's rough edges, on `sonde marks --local` (2026-12-27).
- [0067](0067-where-sonde-saves-images.md): options after the command.
