# 0188: sonde marks takes an app's name

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Implemented in** | "Let sonde marks take an app's name (0188)" (2027-01-01) |
| **Related** | [0068](0068-sonde-in-code-that-isnt-qt.md) (`sonde marks`), [0159](0159-several-applications-in-a-project.md) (several applications in a project), [0170](0170-the-running-application-by-default.md) (the running application by default), [0167](0167-the-endpoint-options-after-every-command.md) (the endpoint options after every command) |

## Summary

`sonde marks` names each application it reads as `[LABEL=]WHERE`, where WHERE is `here`,
`local:NAME`, `url:URL` or `docker:CONTAINER[:SOCKET]`. Every other command names one of
a project's applications by its name in `.sonde/config.json`, with `--app`. A bare word
in `sonde marks` becomes that: the application of that name, found as `--app NAME` finds
it, its running instance included. `sonde marks sandbox roguelike --legs a,b` reads both
of a project's applications, labelled by their names.

## Motivation

From Mote's list (2026-12-28), checked again on 2027-01-01 with 1.32.0: `sonde marks
roguelike --legs frame.start,render.done --for 1` fails with "APP is [LABEL=]here,
local:NAME, url:URL or docker:CONTAINER[:SOCKET], not 'roguelike'". `sonde --app
roguelike marks ...` works, and `sonde --app roguelike call ...` is how every other
command names it. Mote has three applications in one project (`sandbox`, `showcase`,
`roguelike`), started with `sonde start --app NAME`, whose sockets are named by instance
(`mote-roguelike-friend-dizzy-open`): `local:NAME` needs that name, which changes with
each checkout.

`appFrom()` in `tools/cli/marks.cpp` reads an APP argument; `clientFrom()` in
`tools/cli/client.cpp` finds an application from the options, `--app` included, through
`findProject()` (0159, 0170).

## Prior art

### The MCP specification

Not concerned: this is an argument of Sonde's own command line, which talks to each
application over MCP as it does now. Checked against the current revision (2026-07-28)
and the survey in `docs/research/mcp-seps-2026-12.md`: nothing there names clients'
command lines or projects of several servers.

### Elsewhere

- **`sonde --app NAME`** (0159, 0170): the name in `.sonde/config.json`'s `apps`, its
  running instance found by `.sonde/state`. *Used*: a bare word is found the same way, by
  the same code.
- **`docker compose logs SERVICE...`**: services named bare, as the project file names
  them, several at once. *Used* as the shape: names a project gives are bare words;
  addresses outside it carry a prefix.

## Decisions

### D1. What a bare word means

- **A (recommended): one of the project's applications,** by its name in
  `.sonde/config.json`, as `--app NAME` with `here`: `roguelike` and `r=roguelike` both
  work, and the label is the name unless given. A word that isn't one is refused, naming
  the project's applications and the forms with a prefix. `here` keeps its meaning, and a
  word with a colon keeps its prefix's, so nothing that works now changes.
- B: `local:NAME` without its prefix, a socket's name. Shorter for a socket, but a socket
  of `sonde start` is named by instance, which changes by checkout: the name Mote tried,
  and every other command takes, is the application's.
- C: leave the forms as they are, and make the error say `sonde --app roguelike marks`.
  No change of meaning, but two applications of one project then need their sockets'
  names, and `sonde marks` stays the one command that names an application differently.

*Decided (2027-01-01):* A, as recommended.

## Design

Assuming the recommendation.

```text
$ sonde marks sandbox roguelike --legs frame.start,render.done --for 1
```

- In `appFrom()`, a word that isn't `here` and has no known prefix is an application's
  name: its options are the global ones with `app` set to the word and the endpoint
  options cleared, as `local:` clears them, and `clientFrom()` finds it as for `--app`.
- Without a project, or with a name that isn't one of its applications, the error is
  `findProject()`'s, after "APP 'x'": which configuration was read, and the names it has,
  and the forms with a prefix.
- The help's `[APP...]` and the paragraph in `without-qt.md` on each application
  follow.

### Tests

CLI: with a project of two applications, `sonde marks a b` reads each by its name and
labels them so; `x=a` labels it `x`; an unknown name is refused, listing `a` and `b`;
`here`, `local:`, `url:` and `docker:` read as before.

## Alternatives considered

The options under D1. Also: a bare application's name for every command (`sonde roguelike
call ...`) would collide with commands' names, and `--app` already does it.

## Implementation notes

"Let sonde marks take an app's name (0188)" (2027-01-01):

- A word is an application's name only if the project here names it; otherwise the usage
  error lists the forms with the project's names among them, "NAME (.../config.json names
  one, two)", rather than `findProject()`'s message after "APP 'x'", which would have
  named `--app`.
- As with `--app`, an application is found through the endpoint record `sonde start`
  writes: one that `sonde start` didn't start isn't found by its name. `local:NAME` still
  reads it.

## Open questions

- None.

## References

- Mote's rough edges, 2026-12-28: "`sonde marks` names the app differently from every
  other command".
