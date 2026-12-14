# 0018: An endpoint for each checkout

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-30 |
| **Updated** | 2026-12-13 |
| **Implemented in** | "Give each checkout its own endpoint with {instance}" (2026-11-30) |
| **Updates** | [0010](0010-agent-loop.md) |
| **Updated by** | [0019](0019-avoiding-port-clashes.md) (taken ports, the default range), [0028](0028-one-command-and-one-directory.md) (`endpoint.json`), [0109](0109-a-project-with-only-a-socket.md) (a project with only a socket) |
| **Related** | [0002](0002-core-server.md), [0006](0006-containers.md) |

## Summary

Today the application's socket name and port are fixed strings, repeated in
`.sonde/config.json`, `.mcp.json` and the IDE configurations. Two checkouts of
the same project, such as two git worktrees with an agent in each, therefore
use the same endpoint. One agent finds the other's copy listening and stops,
or, worse, drives it without noticing.

This design adds an *instance key*: three words, such as `amber-falcon-tide`,
from a hash of the application's executable path. Each checkout builds its
own executable, so each gets its own key. A `{instance}` placeholder in `SONDE_LOCAL` and `SONDE_HTTP` is
replaced by it, in the application and in the tools, which compute the
same key the same way. So one configuration, committed once, gives every
checkout an endpoint of its own. Also:
- `sonde bridge` starts the bridge with the right name, so `.mcp.json`
  is the same in every checkout;
- `sonde` finds the endpoint by itself;
- `app_info` says which executable and instance the agent is talking to;
- when an endpoint is taken, `sonde` says which copy took it.

Fixed names keep working as before.

## Motivation

The report came from an agent working in one of several worktrees of a QML
viewer, each with its own session. With the template's configuration:
- every worktree's `.sonde/config.json` says `"local": "viewer-mcp"` and
  `"http": 8765`;
- `sonde` in the second worktree finds the first one's copy listening.
  It refuses to start, and the template tells the agent that this is
  probably the developer's copy, to be left alone;
- an agent connected through the bridge, or with `sonde`, would talk
  to whichever copy holds the name: possibly the other worktree's build, of
  other code, with nothing in the replies to show it.

Goals:
- Each checkout gets an endpoint of its own, from one configuration that is
  committed once and identical in every checkout.
- The application started by `sonde`, the one started from an IDE, the
  bridge and `sonde` all arrive at the same endpoint for a checkout,
  without anyone copying a name from one to another.
- An agent can confirm which copy it is driving.
- When an endpoint is taken, the message says by what.

Non-goals:
- Running two copies from the *same* checkout at once (the agent's and
  yours). They still share an endpoint, and `sonde` still refuses to
  start the second, which is right: they run the same build.
- Containers. A containerized application sees its own paths, and its
  published port is set outside it. Fixed names stay the way to configure
  those (0006).
- Discovering running instances in general, e.g. a registry of every
  Sonde application on the machine.

## Design

### The instance key

The key comes from the SHA-1 of the application's executable path, as UTF-8,
after resolving symbolic links and making it absolute:
- **In the application:** `QFileInfo(QCoreApplication::applicationFilePath())
  .canonicalFilePath()`. A new public function, `Sonde::instanceKey()`,
  returns the key.
- **In the Python tools:** `os.path.realpath()` of the executable, which
  `sonde` takes from `run[0]`, resolved against the configuration's
  directory, or found on `PATH` if it is a bare name.

The executable path is chosen because both sides know it without being told:
the application from Qt, the tools from the configuration. A key that only
`sonde` knew, passed in an environment variable, wouldn't reach a copy
started from an IDE.

When `run[0]` isn't the application itself (a wrapper script, `open` on
macOS), a new configuration key names it: `"executable": "build/myapp"`.
On macOS, for an application bundle, it is the binary inside it
(`build/myapp.app/Contents/MacOS/myapp`), which is what
`applicationFilePath()` returns.

### The key as words

The key is written as three words from the BIP39 English word list, joined
by hyphens: `amber-falcon-tide`. The first 33 bits of the hash, most
significant first, are three 11-bit indexes into the list's 2048 words.

- **Why words:** the key appears in socket names, log lines, `app_info` and
  error messages, where `myapp-mcp-amber-falcon-tide` is easier to recognize
  and to tell apart from another checkout's than `myapp-mcp-3f9a0c12d`.
- **Why three:** 33 bits is far more than a few checkouts on one machine
  need. Even with a hundred, the chance of two sharing a key is about one in
  a million. A fourth word would add little, and approaches the size of
  the address space for something that only has to tell a handful of
  checkouts apart.
- **Why BIP39's list:** it was designed for the same job, writing bits as
  words people read and copy: 2048 common English words of 3 to 8 letters,
  chosen so that the first four letters identify each one, and with
  similar-looking words left out. It is under the MIT License, like Sonde, and the notice ships with
  the list.
- **Length:** three words are at most 26 characters. That matters for local
  sockets on macOS, where a socket's whole path is limited to about 104
  bytes and the temporary directory Qt puts it in already takes about 50.
  With a long name such as `groundMovementViewer-mcp-`, four words could
  pass the limit; three leave room.

The list is one file in the repository, `src/core/wordlist/bip39-english.txt`,
with its license beside it. The library embeds it at build time; `sonde`
and `sonde` read the same file relative to their own location. A test
checks that the library and the Python tools compute the same key for the
same paths, so the two can't drift apart.

If BIP39's list ever has to go, the fallback is the EFF short word list
(1296 words of up to 5 letters, about 10.3 bits a word), with attribution.
Three of its words give 31 bits, which is still plenty.

### The placeholder

`Server::listenFromEnvironment()` replaces `{instance}`:
- **in `SONDE_LOCAL`,** by the key: `myapp-mcp-{instance}` becomes
  `myapp-mcp-amber-falcon-tide`;
- **in `SONDE_HTTP`,** by a port: `{instance:8765-9764}` takes a port in
  that range from the key (the 33 bits, modulo the range's size, added to
  its start). Plain `{instance}` uses the default range, 8765 to 9764. A host
  can come first, as now: `0.0.0.0:{instance}`.

A value without `{instance}` means what it means today.

Socket names can't realistically collide. Ports can: with five checkouts
and the default range, there is about a 1 % chance that two of them get the
same port. When that happens, `sonde` says so (below), and one
checkout's local configuration settles it with another range or a fixed
port. The range is a setting rather than a choice made once for everyone:
the default only has to be reasonable. The template makes the local socket
the main endpoint, with HTTP as the fallback for `sonde`.

### `sonde`

`.sonde/config.json` takes the placeholder as it is:

```json
{
  "run": ["build/myapp"],
  "local": "myapp-mcp-{instance}",
  "http": "{instance}"
}
```

`sonde`:
- computes the key, sets `SONDE_LOCAL` and `SONDE_HTTP` to the values with
  the placeholder still in them, and waits for the resolved endpoints, so
  the application and the tool resolve them the same way, and a mismatch
  shows up as "not ready" at once rather than as a silent mismatch later;
- writes the resolved endpoints to `.sonde/state/endpoint.json`:
  `{"instance": "amber-falcon-tide", "local": "myapp-mcp-amber-falcon-tide", "url": "http://127.0.0.1:9318/mcp"}`;
- prints them with `ready:`, as now, and in `status`.

Two new commands:
- **`sonde bridge`** runs `sonde-bridge --reconnect` on the resolved
  socket name, with stdin and stdout passed through. `.mcp.json` becomes:

  ```json
  { "mcpServers": { "myapp": {
      "command": "python3",
      "args": ["third_party/sonde/tools/sonde", "bridge"] } } }
  ```

  It needs no running application: the name comes from the configuration
  and the key. It finds the bridge from the configuration's `"bridge"` key
  (a path), else next to `sonde` in a Sonde build
  (`build/tools/bridge/sonde-bridge`), else on `PATH`.
- **`sonde endpoint`** prints the resolved endpoints, for scripts and
  for setting up anything else by hand.

### `sonde`

Without `--url` or `SONDE_URL`, `sonde` looks for
`.sonde/state/endpoint.json` in the current directory and its parents, and
uses its URL. Only then does it fall back on `http://127.0.0.1:8765/mcp`.
So in a checkout set up with `sonde`, `sonde <tool>` needs no
environment at all.

### The IDE

The IDE templates set `SONDE_LOCAL` and `SONDE_HTTP` to the same strings,
placeholder included: `myapp-mcp-{instance}` and `{instance}`. The
copy you start from the IDE runs the same executable, so it resolves the
same endpoint as the agent's copy in that checkout. That keeps the rule in
0010: your copy and the agent's share an endpoint, and `sonde` won't
start a second.

### Telling copies apart

- **`app_info`** adds `executable` (the canonical path), `workingDirectory`,
  `instance` (the key) and `endpoints` (the socket name and the HTTP URL the
  server listens on). An agent can check that the executable is in its own
  checkout.
- **When the endpoint is taken,** `sonde` calls `app_info` on whatever
  answers there and says what it is:
  - the same executable: "a copy of this checkout's build is already
    running (pid 4242), perhaps from your IDE";
  - another one: "port 9318 is taken by a copy of
    /work/viewer-b/build/viewer (pid 4242); set a fixed "http" for this
    checkout";
  - not Sonde, or no answer: as today.

  Over HTTP that needs only the Python standard library. Over the local
  socket, so does a Unix domain socket. A Windows named pipe doesn't, so on
  Windows the check uses HTTP when it is configured and falls back on
  today's message.

### Templates and guides

- `templates/sonde-config.json`, `.mcp.json` in agent-loop.md, the VS Code and
  CLion templates and the agent instructions use `{instance}` and
  `sonde bridge`.
- The agent instructions say to compare `app_info`'s `executable` with the
  checkout when in doubt, and that "already running" from `sonde` now
  names the copy.
- agent-loop.md gets a section on several checkouts.

### Development only

Per-checkout endpoints are a development setup, and the documentation says
so as plainly as it says the rest of the release rules. The placeholder
exists only in `listenFromEnvironment()`, and [release.md](../guide/release.md)
already says never to call that in a release build: a release build reads
no Sonde settings from the environment at all. Nothing in this design
changes that. Where `{instance}` is introduced (agent-loop.md, using.md and
the templates), the text says that it is for development builds and points
to release.md, and release.md says the same next to its existing rule.

## Alternatives considered

- **Picking a free port and socket name at start, and recording them:**
  every checkout would be different, but a copy started from the IDE
  couldn't know what was picked, and neither could a bridge configured
  before the application ever ran.
- **A key from the checkout's directory, passed in an environment
  variable:** `sonde` knows the checkout, but the application doesn't,
  and an IDE would have to be set up per checkout. The executable path is
  known to both without being passed.
- **A key from the working directory:** IDEs and scripts start the
  application from different directories, so the key would change with how
  it was started.
- **An environment file written by `sonde` for the IDE** (VS Code's
  `envFile`): CLion can't read one without a plugin, and the file would only
  exist once `sonde` had run.
- **Editing the configuration in each worktree by hand:** it works today,
  but every new worktree starts with a clash, and the edits are local
  changes to committed files.
- **The key as hex digits** (`3f9a0c12`): just as unique, but hard to tell
  apart at a glance in a list of sockets or in an error message.
- **Other word lists:**
  - Docker's container names, an adjective and a scientist's surname: about
    15 bits, not designed to be unique, and real people's names.
  - The PGP word list, made for reading key fingerprints aloud: 8 bits a
    word, so four words for 32 bits, and long words and place names such as
    "Galveston".
  - SSH's bubble-babble fingerprints (`ssh-keygen -B`): pronounceable, but
    not words.
  - The EFF short list: a good fallback (above), with fewer bits a word.
- **A registry of running instances** (a directory of files, one per copy):
  more general, but stale entries after crashes need cleaning up, and it
  answers a question nobody asked yet.

## Implementation notes

All in "Give each checkout its own endpoint with {instance}" (2026-11-30):
- **The word list** was taken from the BIP39 repository and checked against
  its well-known SHA-256 (`2f5eed53…`), which `src/core/wordlist/LICENSE`
  records with the MIT notice. CMake checks that it has 2048 words.
- **Fixed test vectors** in the unit tests pin the mapping from path to
  words, and the smoke test checks that the application and `sonde`,
  computing the key independently, agree.
- **`sonde endpoint` and `sonde bridge` also write
  `endpoint.json`,** not only `start`, so `sonde` finds this checkout's
  copy even when it was started from the IDE.
- **Listen errors are reported at once.** `sonde` used to read Sonde's
  warnings only once the endpoints answered. An invalid port range means
  HTTP never answers, so it now reads them while it waits, and stops at the
  first one.
- **`sonde bridge --hold`** passes `--hold` on to the bridge.
- **After feedback, in "Avoid port clashes between checkouts, and fix two
  key mismatches" (2026-11-30):**
  - *Ports:* [0019](0019-avoiding-port-clashes.md) replaces "clashes are
    reported" with "the next free port is taken", and moves the default
    range to 28600-29599, away from 8888, 9000 and 9090.
  - *Spelling:* `os.path.realpath()` keeps the capitals a path was written
    with, while Qt gives the disk's spelling, so on a case-insensitive disk
    a `run[0]` written with other capitals gave another key. `sonde`
    now asks macOS for the disk's spelling (`F_GETPATH`).
  - *Bundles:* the design said to set `"executable"` for an `.app` bundle.
    `sonde` now finds the binary itself, from the bundle's
    `CFBundleExecutable`, and runs that binary, so it gets the environment.
- **The smoke test waited for a socket *file*,** which a copy stopped with
  SIGTERM leaves behind, so the next case raced. It waits for a connection
  instead.

## Decisions

- **The key is three BIP39 words.** Three because 33 bits is ample and keeps
  socket paths short; four would approach overkill. BIP39 because it was
  designed for writing bits as words, and its MIT License fits Sonde's. The
  EFF short list, with attribution, is the fallback.
- **The port range is a setting:** `{instance:<low>-<high>}`, with a default
  of 8765 to 9764. The exact default matters little, since a project can
  set its own.
- **Development only,** as stated in "Development only" above: release.md
  and the guides that introduce `{instance}` say so plainly.

## References

- `tools/sonde`, `tools/sonde`, `tools/bridge/main.cpp`
- `src/core/server.cpp` (`listenFromEnvironment()`), `src/gui/windowtools.cpp`
  (`app_info`)
- `src/core/wordlist/` (the BIP39 English list and its license)
- `templates/`
- [release.md](../guide/release.md)
- [agent-loop.md](../guide/agent-loop.md)
- `tests/smoke_test.py` (`run_launcher`, `run_reconnect`)
