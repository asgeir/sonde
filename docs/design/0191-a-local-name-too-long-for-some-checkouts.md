# 0191: A local name too long for some checkouts

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Warn of a local name too long for some checkouts (0191)" (2027-01-01) |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Related** | [0018](0018-endpoints-per-checkout.md) (an endpoint for each checkout), [0136](0136-pointing-to-the-local-socket.md) (pointing to the local socket), [rough edges](../rough-edges.md#open) (2027-01-01) |

## Summary

`{instance}` in a `"local"` name is replaced by the checkout's key: three words from the
executable's path, 11 to 26 characters. A local socket's path has a length limit, 103 bytes
on macOS, and macOS's temporary directory takes 49 of them. So a name can fit in one
checkout and be too long in the next, and the application then fails to listen only
there. This document has `sonde start` and `sonde endpoint` warn when a `"local"` name with
`{instance}` would be too long with the longest key, and say how many characters to cut,
while it still works in this checkout.

## Motivation

**The rough edge of 2027-01-01** ([rough edges](../rough-edges.md#open)): the smoke test's
"plain-server apps" checks failed every time in one worktree on macOS, in the pre-push
hook, and passed in others:

```text
cannot listen on local socket 'sonde-smoke-18178-apps-client-purchase-elevator-provide':
its path ... is 104 bytes
```

The key there was `client-purchase-elevator`, 24 characters; in the other checkouts it
was shorter. The smoke test is fixed (`instance_local()` in `tests/smoke/common.py` refuses
a name that could be too long with the longest key, in every checkout), and
[agent-loop.md](../guide/agent-loop.md#several-checkouts) says to keep the rest of the name
to 28 characters on macOS. A user who doesn't read that finds out only in the checkout
where it breaks, perhaps a colleague's, long after writing the configuration.

**What happens now,** in the checkout where it is too long: the application prints
`Sonde: cannot listen on local socket '...': its path, ..., is 104 bytes, longer than the
103 a local socket's path can have; give a shorter name, or an absolute path`, and `sonde
start` shows that line from its log (`listenErrors()` in `tools/cli/run.cpp`). That is
clear, but it comes late: in a checkout where the name fits, nothing says it is close.

**Why not a shorter directory.** Putting sockets in `/tmp` on macOS would leave room for
any name, but `$TMPDIR` is private to the user and `/tmp` is shared, and Qt clients that
aren't Sonde's look in `$TMPDIR`. The name is the user's to choose; Sonde can only say
early that it is too long.

## Prior art

### The MCP specification

Checked on 2027-01-01: the 2026-07-28 revision's
[basic/transports](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports)
defines stdio and Streamable HTTP; a local socket is Sonde's own transport, reached through
`sonde-bridge` as stdio. The SEP survey (`docs/research/mcp-seps-2026-12.md`) has nothing
on local sockets either. *Nothing to use:* how long a socket's name may be is below
anything the protocol says.

### Elsewhere

- **`LocalName::nameProblem()`** (`src/core/localname_p.h`) already works out a name's
  path in the temporary directory, as Qt does, and compares it with
  `sizeof(sockaddr_un::sun_path) - 1`. *Used:* the warning asks it about the name with the
  longest key in place of `{instance}`.
- **The smoke test's `instance_local()`** does the same check in Python, with
  `LONGEST_INSTANCE_KEY` of 26 characters (three words of at most 8 letters, and two
  hyphens). *Used* as the rule; the warning takes the longest key from the word list
  itself, so it can't drift from it.
- **Port clashes** (design [0019](0019-avoiding-port-clashes.md)): another way an
  `{instance}` endpoint differs between checkouts, settled there by taking the next free
  port. *Not suitable* here: a socket's name can't be made shorter behind the user's back
  without other clients losing it.

## Decisions

### D1. Which commands warn

- **A (recommended): `sonde start` and `sonde endpoint`.** They are where the
  configuration's endpoints are worked out for a run, and where a user looks when setting
  one up: `sonde endpoint` prints the name. `sonde start` warns before it starts the
  application, and carries on.
- B: also the library, with `qWarning()` when it listens. It would reach an application
  started from an IDE with `SONDE_LOCAL` set by hand, but it would print on every start
  of the application in every checkout, in the application's log, where nobody looks
  until something fails.
- C: also every `sonde` command that connects (`sonde call` and the others). They read
  the same configuration, but would repeat the warning on every call an agent makes.

*Decided (2027-01-01):* A, as recommended.

### D2. Too long against what

- **A (recommended): this machine's temporary directory.** The check measures what
  would happen here in another checkout, with the same rule the application uses when it
  listens. On Linux, `/tmp` leaves 102 bytes for the name, so the warning there is for
  names over 76 characters.
- B: the longer of this machine's and a typical macOS temporary directory's (49 bytes), so
  that a configuration committed from Linux is checked for colleagues on macOS too. A
  guess: `$TMPDIR` on macOS is usually 49 bytes, but it is set per user and can be
  anything.
- C: a fixed limit on the rest of the name, 28 characters, as the guide advises. Simple to
  state, but wrong on Linux, where much longer names are fine, and for absolute paths.

*Decided (2027-01-01):* A, as recommended.

### D3. What it does

- **A (recommended): warns on stderr and carries on.** The name works in this checkout
  now; a refusal would stop a setup that works, in a new version of `sonde`, for a failure
  that may never come. stdout keeps only what it printed before, for scripts that read
  `sonde endpoint`.
- B: refuses, with exit status 2, until the name is shorter. It settles the problem for
  good, but breaks working setups on upgrade.

*Decided (2027-01-01):* A, as recommended.

## Design

In `sonde start` (after the build, beside `refuseSharedEndpoint()`) and `sonde
endpoint`, when the configuration's `"local"` contains `{instance}`, not on Windows:

1. Replace `{instance}` with the longest key, built from the word list's longest words,
   and ask `LocalName::nameProblem()` about it.
2. If that name is too long and this checkout's isn't, print to stderr:

   ```text
   sonde: warning: the local name "acmecorp-traffic-control-center-mcp-{instance}" fits
   in this checkout but not in every one: with the longest instance key (26 characters)
   its path would be 111 bytes, over the 103 a local socket's path can have. Cut 8
   characters from the rest of the name.
   ```

3. If this checkout's name is already too long, say nothing more: the application's own
   refusal says why, and `sonde start` shows it.

The longest key is computed once from `kBip39English`, beside `instanceKeyFor()` in
`src/core/instance.cpp`, and exposed to the CLI as a private function
(`Instance::longestKey()`), not as public API.

### Tests

In `tests/cli/`:

- A configuration whose `"local"` is short: `sonde endpoint` prints no warning.
- One whose name fits with this checkout's key and not with the longest: the warning, on
  stderr, with the number of characters to cut, and stdout as before.
- One too long even with this checkout's key: no warning from `sonde endpoint` (D3's
  step 3).
- `Instance::longestKey()` is 26 characters, and no key from the word list is longer.

### Documentation

- [agent-loop.md](../guide/agent-loop.md#several-checkouts): "Keep the name short"
  says `sonde start` and `sonde endpoint` warn.
- The changelog, under Added.
- The rough edge moves to Fixed.

## Implementation notes

In "Warn of a local name too long for some checkouts (0191)" (2027-01-01):

- `Instance::longestKey()` returns a real key, the word list's first 8-letter word three
  times, so the check replaces `{instance}` as the application does.
- `LocalName::socketPath()` and `kMaxPath` came out of `nameProblem()`, so the warning
  and the application's refusal measure the path the same way.
- The CLI test picks an executable whose key is at least 4 characters shorter than the
  longest, from up to 100 names, so that there is room between the two; it then makes
  this checkout's path exactly as long as a socket's path can be.

## Alternatives considered

- **Shorter keys.** Two words, or a hash, would leave more room, but would change every
  checkout's endpoint, which 1.x keeps ([Stability](../guide/reference.md#stability)), and
  only move the limit.
- **Sockets in a shorter directory on macOS** (see Motivation).

## Open questions

None.

## References

- [0018](0018-endpoints-per-checkout.md): `{instance}` and the key.
- [agent-loop.md, Several checkouts](../guide/agent-loop.md#several-checkouts).
- `tests/smoke/common.py`: `instance_local()`.
