# 0159: Several applications in a project

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Run several applications of a project (0159)" (2026-12-27) |
| **Created** | 2026-12-27 |
| **Updated** | 2026-12-27 |
| **Updated by** | [0170](0170-the-running-application-by-default.md) (the running application by default) |
| **Related** | [0028](0028-one-command-and-one-directory.md) (one command, one directory), [0018](0018-endpoints-per-checkout.md) (endpoints per checkout), [0038](0038-bridge-before-the-application.md) (the bridge before the application), [rough edges](../rough-edges.md#open) (2026-12-27) |

## Summary

A project's `.sonde/config.json` names one application to build and run. A project with
two programs, such as a game engine's sandbox and its example game, or Sonde's own plain
server and its client, can drive only one with `sonde start`. This design lets the
configuration name several applications, each with its own state, so they can run side
by side, and lets every command and the bridge pick one with `--app NAME`.

## Motivation

Mote has two programs to drive, its sandbox and its roguelike. To check the roguelike, its
"build" and "run" were edited by hand, and put back after (Mote's rough edges,
2026-12-27).

`--config PATH` can already name a second configuration file, but it doesn't help: the
state is `.sonde/state/` at the project's root, whichever file is read. Both applications
would share one `pid`, one `app.log` and one `endpoint.json`, so `sonde start` of one stops
the other ("stop any copy started earlier"), and `sonde call` reaches whichever started
last.

Sonde has the same case itself: `examples/plain-server` is a server and a client, which
its README starts by hand with two `SONDE_LOCAL` names.

## Prior art

### The MCP specification

- [Transports, revision 2025-11-25](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports):
  with stdio, the client launches the server as a subprocess, one server a process. How a
  client names and configures its servers (`.mcp.json` in Claude Code) is the client's,
  not the specification's. *Used* as it is: an application is a server of its own, so
  each gets a bridge entry of its own in `.mcp.json`, and the agent sees each one's tools
  under its own server name.
- [Roots](https://modelcontextprotocol.io/specification/2025-11-25/client/roots): a client
  tells a server which directories it works in. *Not suitable*: it scopes files, not
  which process to reach.
- The survey in `docs/research/mcp-seps-2026-12.md` lists no SEP on several servers from
  one project, or on picking one. Nothing to use.

### Other tools

- VS Code's `launch.json` and the app's own `.claude/launch.json`: a list of named
  `configurations`, each with its command; one is picked by name. *Used*: named
  applications, each with its own command.
- Docker Compose: named `services` in one file, `docker compose up NAME` for one, every
  one by default; each has its own logs (`docker compose logs NAME`). *Used* for the
  state a name, and `status` of all.
- Cargo: `cargo run --bin NAME`, with `default-run` for the one without a name. *Used*
  for the default.

## Decisions

### D1. Where the applications are named

- **A (recommended): under `"apps"` in `config.json`,** an object of name to settings:
  the keys a configuration has now (`build`, `run`, `env`, `local`, `http`, `inject`,
  `executable`, `readyTimeout`). Keys at the top level are shared, and an application's
  replace them, as `local.json`'s do (with `env` added to). The first application is the
  default. A configuration without `"apps"` is one application, as now, so every existing
  project works unchanged.
- B: a file an application, `.sonde/apps/NAME.json`. Simple to read, but the shared keys
  (`build`, `env`) are repeated, and two places say what a project runs.
- C: keep one application, and give each `--config` file its own state directory. The
  smallest change, but an agent must remember a path where it could use a name, and
  nothing lists the applications.

*Decided (2026-12-27):* A, as recommended.

### D2. How a command picks one

- **A (recommended): a global option, `--app NAME`,** as `--config` and `--local` are,
  for every command: `sonde --app roguelike start`, `sonde --app roguelike call ...`,
  `sonde bridge --app roguelike`. Without it, the default application. A name that isn't
  in the configuration fails, listing the names.
- B: a positional name for the commands that run an application (`sonde start
  roguelike`, as Mote suggested), and `--app` for the others. Shorter to type, but two
  forms for one thing; `sonde marks` taking `--local` differently from `call` is already
  a rough edge.
- C: an environment variable, `SONDE_APP`, alone. Good for one session that works on one
  application, but invisible in a command line someone copies. It can come later,
  beside A.

*Decided (2026-12-27):* A, as recommended.

### D3. Whether they run side by side

- **A (recommended): yes.** Each application keeps its state in `.sonde/state/NAME/`
  (`pid`, `app.log`, `build.log`, `relay.pid`, `endpoint.json`, `images/`), so `sonde
  start` of one stops only an earlier copy of the same one. A configuration without
  `"apps"` keeps `.sonde/state/` as now. Their endpoints don't clash, since `{instance}`
  is already computed from each executable's path (0018), and fixed names and ports are
  the configuration's to keep apart; `sonde start` says so when one is taken, as now.
- B: one at a time: starting one stops the other. Simpler state, but a server and its
  client, the plain-server case, can't both run.

*Decided (2026-12-27):* A, as recommended.

### D4. What `sonde status` gives without `--app`

- **A (recommended): every application, a line each,** default first, as `docker compose
  ps` does. With `--app`, that one, as now.
- B: the default only, as every other command does. Consistent, but hides that another
  application is still running and holding its port.

*Decided (2026-12-27):* A, as recommended.

## Design

Assuming the recommendations.

```json
{
  "build": ["cmake", "--build", "build"],
  "env": {"QT_LOGGING_RULES": "mote.*=true"},
  "apps": {
    "sandbox":   {"run": ["build/sandbox"],   "local": "mote-sandbox-{instance}"},
    "roguelike": {"run": ["build/roguelike"], "local": "mote-roguelike-{instance}"}
  }
}
```

- `loadConfig()` gives the configuration of one application: the top-level keys, then
  the application's over them, then `local.json` over both. `local.json` may have
  `"apps"` too, merged by name, for one machine's settings of one application.
  `configError()` checks each application's merged settings, and that `"apps"` is a
  non-empty object of objects.
- `Project` gains the application's name, and `state()` is `.sonde/state/NAME` for a
  named one. Everything that uses `state()`, `endpointFile()` and `images()` follows.
- `--app NAME` is a global option (`globalOptions()`), so it goes before or after the
  command as the others do. `sonde --help` and `sonde start --help` show `"apps"` in the
  configuration section.
- `sonde status` lists every application without `--app`; `start`, `restart`, `stop`,
  `log`, `endpoint`, `call`, `tools`, `describe`, `resources`, `read`, `session`,
  `view`, `bridge`, `marks` and `record` act on the default or the one named.
- The guide on `sonde start` ([agent-loop.md](../guide/agent-loop.md)) gets a section
  on several applications, with the `.mcp.json` of a bridge an application.

### Tests

- A CLI test with two named applications (plain-server's server and client): `sonde
  --app server start` and `sonde --app client start` both run; `sonde status` lists both;
  `sonde --app server stop` leaves the client running; `sonde --app nope start` fails,
  listing `server, client`.
- A configuration without `"apps"` keeps `.sonde/state/` and behaves as now: the
  existing CLI tests.
- `loadConfig()`: shared keys, an application's over them, `env` added to, and
  `local.json`'s `"apps"` merged by name.

## Alternatives considered

D1 B and C, D2 B and C, D3 B and D4 B, above.

## Implementation notes

All in "Run several applications of a project (0159)" (2026-12-27).

- **The default needs the file's order.** Qt 6's `QJsonObject` sorts its keys, so "the
  first application" can't come from it. `orderedKeys()` in `tools/cli/project.cpp` reads
  the keys of `"apps"` from the text, which the JSON parser has already checked, skipping
  strings and nested values. The unit test puts a sorted-last name first.
- **`--app` after the command.** The design said it goes before or after the command "as
  the others do", but `start`, `stop`, `status`, `log`, `endpoint`, `bridge` and `record`
  didn't take `--config` after them either. They now take `--app` after them, as
  `sonde bridge --app NAME` reads best in `.mcp.json`; the tool commands took every
  option anywhere already.
- **`status` gives several lines an application,** not one: its first line starts with
  the name, and the others (a socket nobody listens on, how a crash's log ends) are
  indented under it.
- An application's name is a directory's in `.sonde/state/`, so it is letters, digits,
  `.`, `_` and `-`, not starting with `.`.
- Checked by `Cli.ApplicationsAreNamedUnderAppsInTheFilesOrder` (the order, the merge with
  `local.json`, an unknown name) and the smoke test's "plain server apps", which runs
  plain-server's server and client side by side.
- **D3's "their endpoints don't clash" was wrong** for two applications that run the same
  executable, as a server and a client of one program do: `{instance}` is computed from
  the executable alone, so a shared `"local": "name-{instance}"` gave both one socket, and
  the second's start blamed "this checkout's build, already running". `sonde start` now
  refuses two applications that would listen on the same local socket or fixed port,
  naming both ("Fix what the 1.28.0 review found" (2026-12-27)). The state directory's
  check for a committed link also checks `.sonde/state` itself now, which an
  application's directory is inside (same commit).

## Open questions

None yet.

## References

- Mote's rough edges, 2026-12-27:
  <https://github.com/asgeir/mote/blob/main/docs/rough-edges.md>
- [Sonde's rough edges](../rough-edges.md#open), 2026-12-27.
