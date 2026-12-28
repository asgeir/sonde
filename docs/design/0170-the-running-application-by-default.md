# 0170: The running application by default

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Take the running application without --app (0170)" (2026-12-28) |
| **Created** | 2026-12-28 |
| **Updated** | 2026-12-28 |
| **Updates** | [0159](0159-several-applications-in-a-project.md) (D2, how a command picks one) |
| **Related** | [0018](0018-endpoints-per-checkout.md) (endpoints per checkout), [0028](0028-one-command-and-one-directory.md) (one command, one directory) |

## Summary

In a project with several applications under `"apps"`, a command without `--app` that
uses a running copy, or what one left, picks the default application if it is running,
and otherwise the only one that is. `sonde log` with none running reads the newest log. A
choice other than the default is said on standard error. Commands that start an
application, and the bridge, keep the default.

## Motivation

Mote has two applications, `sandbox` (the default, first) and `roguelike`. With only the
roguelike running, `sonde log -n 2` printed a line of the sandbox's from the day before,
from `.sonde/state/sandbox/app.log`; `sonde --app roguelike log` read the running one's
([rough edges](../rough-edges.md), 2026-12-28, from Mote's list).

0159 D2 decided that a command without `--app` acts on the default application, and
`withApp()` in `tools/cli/project.cpp` does that for every command. It is right for
`sonde start`, which needs to know what to start. For a command that talks to a running
copy it isn't: `sonde call`, `tools` and the rest reach the default's endpoint, which is
nothing while only another runs, and `log` reads an old file as if it were current. Only
`status` looks at every application (0159 D4).

### Goals

- Without `--app`, a command that needs a running copy finds the one running.
- Every case that works now works the same: where the default runs, it is chosen.
- The agent can see which application a command chose.

### Non-goals

- A copy that `sonde` didn't start, such as one an IDE runs: `sonde` doesn't track it now
  (`status` says so) and still won't.
- `SONDE_APP`, which 0159 D2 left for later.

## Prior art

### The MCP specification

- *Not applicable.* This is how the `sonde` command reads its own configuration;
  nothing in MCP covers a client choosing among servers it starts.

### Other prior art

- **0159 D4, `sonde status`:** *used.* It already looks at every application without
  `--app`; this design uses the same "is it running" test, `readPid()`, which checks that
  the recorded process is the one `sonde` started.
- **`docker compose`,** as 0159 cites it: *not suitable* as the rule. `compose logs` with
  no service shows every service, interleaved, and `compose exec` needs a service named.
  Sonde's commands each act on one application, and an agent works on one at a time.

## Decisions

### D1. Which commands

- **A (recommended): those that use a running copy or what it left:** `log`, `stop`,
  `call` (and `sonde TOOL`), `tools`, `describe`, `resources`, `read`, `session`,
  `types`, `marks` and `symbolize`. The others keep the default: `start`, `restart`,
  `record` and `run`, which may start or restart one and need to know which; `bridge`
  and `view`, which `.mcp.json` starts once, and which must not depend on what happens to
  be running when the client starts; `endpoint`, which needs no copy running; and
  `status`, which shows them all.
- B: every command. `sonde start` would then restart whatever runs, not the default, and
  `sonde bridge` would connect to a different application from session to session.
- C: `log` alone, as Mote's entry asks. It fixes the case found, and leaves `sonde call`
  reaching an endpoint with nothing behind it.

*Decided (2026-12-28):* A, as recommended.

### D2. Which application they pick

- **A (recommended): the default if it is running; otherwise the only one running.** With
  several running and the default not among them, the command fails, naming them and
  `--app`. With none running, `log` reads the application whose log was written last,
  since a crash leaves nothing running and its log is what the agent wants; the others
  take the default, and say it isn't running, as now.
- B: never choose: when the default isn't running and another is, fail with "sandbox isn't
  running; roguelike is: give --app roguelike". No guessing, but every such call costs the
  agent a second one, for the case where only one answer is possible.
- C: the application started last, running or not. One rule for every command, but a copy
  of the default that is running would lose to another started later, which changes what
  works now.

*Decided (2026-12-28):* A, as recommended.

### D3. Saying which

- **A (recommended): a line on standard error when the choice isn't the default:**
  `sonde: roguelike, the only application running (--app picks another)`, or for `log`,
  `sonde: roguelike's log, the newest (--app picks another)`. Standard output stays the
  command's own, for scripts and `--json`. Nothing is said when the default is chosen,
  as now.
- B: say nothing. Quieter, but `log` showing one application's lines with nothing to say
  whose is how Mote's case went unnoticed.

*Decided (2026-12-28):* A, as recommended.

## Design

As decided.

- `project.cpp` gets `runningApp(Project, Use)`: with `--app`, that application, as
  now. Without it, for a command that uses a running copy (D1), it checks each
  application's `readPid()` in configuration order and applies D2; for `log` with none
  running, it compares the modification times of the applications' `app.log`.
- `withApp()` stays as it is for the commands that keep the default.
- The note of D3 is printed by `runningApp()` itself, so that every command says it the
  same way.
- `docs/guide/agent-loop.md`, where `--app` is described, says which commands pick the
  running application; the changelog's "Changed" says it.

A configuration without `"apps"` has one application, and nothing changes for it.

### Compatibility

No command or option changes. Where the default application runs, every command does
what it does now. Where it doesn't and one other does, a command that failed (no endpoint)
or misled (an old log) now reaches the one running, and says so on standard error. A
script that wants the default whatever runs gives `--app`.

## Implementation notes

- "Take the running application without --app (0170)" (2026-12-28): the choice is a hook,
  `setAppChooser()` in `project.cpp`, which `withApp()` calls when no `--app` is given;
  `main.cpp` sets it, to `runningApp()` in `run.cpp`, for the commands of D1 and for
  `sonde TOOL`. So every path to an application's state or endpoint goes through it, and
  it is asked once a command. The tool commands take `--app` anywhere, after the command
  is chosen; the hook runs only when a path is first needed, so it sees it.
- With `--url`, `--local`, `SONDE_URL` or `SONDE_LOCAL` the endpoint doesn't come from an
  application, and nothing is chosen unless the command saves an image to the state
  directory.
- "Keep the default where 0170 shouldn't choose" (2026-12-28), from the 1.30.0 review: the
  note above was wrong. The check that only looks for a project when `SONDE_LOCAL` is set,
  the image directory with `--url` or `--local`, and the socket in a `--docker` container
  all went through the chooser, so a call that needs no application could fail with
  "several others are". They take the default now, with `Pick::Default` in
  `findProject()` and `projectHere()`: the copies in a container aren't sonde's to track.
  And a default that sonde didn't start, such as one an IDE runs, counted as not running,
  so the command went to another that sonde started; now a default that answers on its
  endpoints stays the choice, as it was before 0170.

## References

- [0159](0159-several-applications-in-a-project.md), several applications in a project.
- `tools/cli/project.cpp`, `withApp()`; `tools/cli/run.cpp`, `readPid()` and `showLog()`;
  `tools/cli/main.cpp`, `applicationCommand()`.
- Mote's [rough edges](https://github.com/asgeir/mote/blob/main/docs/rough-edges.md),
  2026-12-28.
