# 0109: A project with only a socket

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-14 |
| **Updated** | 2026-12-14 |
| **Implemented in** | "Reach a project's socket when it has no URL (0109)" (2026-12-14) |
| **Updates** | [0018](0018-endpoints-per-checkout.md) (which server `sonde` reaches), [0069](0069-trusting-the-endpoint-file.md) (what it reads from `endpoint.json`) |
| **Related** | [0105](0105-a-name-another-copy-holds.md) (a name another copy holds) |

## Summary

`sonde start` starts a project's application and writes its endpoints to
`.sonde/state/endpoint.json`; every later `sonde tools`, `sonde describe`, `sonde call`
and `sonde TOOL` reaches the server the file names. It reads only the file's `"url"`,
though. A project whose configuration names only `"local"` gets a file with `"local"` and
no `"url"`, and those commands then try `http://127.0.0.1:8765/mcp`, where nothing
listens. This design has them use the file's socket when it has no URL, with the same
check of the executable that the URL gets.

## Motivation

Checking 0099 on acme-orders (2026-12-13), in a project whose configuration names only
`"local"`, `sonde start` said "ready: local socket acme-0099", and `sonde call
input_keys` said "nothing is listening at http://127.0.0.1:8765/mcp". Reproduced on
master with a scratch project:

```text
$ sonde start
ready: local socket call-socket-repro
$ cat .sonde/state/endpoint.json
{ "instance": "moon-risk-weekend", "executable": ".../acme-orders",
  "local": "call-socket-repro", "profile": "full" }
$ sonde call app_info
sonde: nothing is listening at http://127.0.0.1:8765/mcp
$ sonde status
running, pid 71847: local socket call-socket-repro
```

`sonde status` knows the socket; `sonde call` doesn't. The way round it, `--local NAME`,
needs the name typed again, and is easy to get wrong: `sonde call --local input_click`
took the tool's name as the socket's. The message doesn't say why 8765 was tried, so an
agent reads it as "the application isn't running", which `sonde status` contradicts.

The order today (`clientFrom()` in `tools/cli/client.cpp`):

1. `--url`, `--local` or `--docker`;
2. `SONDE_URL`;
3. `SONDE_LOCAL`, as `--local`;
4. the `"url"` of the project's `endpoint.json` (0018, 0069), with its `"executable"`
   checked against `app_info`'s when the session begins;
5. `http://127.0.0.1:8765/mcp`.

## Prior art

### The MCP specification

Checked against revision 2026-07-28
([transports](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports)):
the specification defines stdio and Streamable HTTP, and leaves how a client finds a
server to the client. *Not applicable;* Sonde's local socket carries the same JSON-RPC
messages, and nothing in the protocol changes.

### Other prior art

- **`sonde status` and `sonde bridge`** (`tools/cli/run.cpp`, `bridgecommand.cpp`): both
  take the socket from the configuration, through `Endpoints::local()`, the same
  `Endpoints` that `sonde start` writes `endpoint.json` from. *Used:* the bridge already
  treats `"local"` as the project's endpoint. This design reads it from `endpoint.json`,
  beside the URL, so that both come from the one file 0069 says how to trust.
- **Docker's and kubectl's contexts:** the CLI reads its endpoint from the current
  context, and a flag or environment variable overrides it. *Used* in spirit, as 0018
  was: the order of overrides stays.

## Decisions

### D1. What `sonde` reaches when `endpoint.json` has a socket and no URL

- **A (recommended): the socket, as `--local` would.** Step 4 becomes "the file's
  `"url"`, else its `"local"`". A project with only a socket then works with no flags,
  as one with a port does.
- B: fail, naming the socket and `--local NAME`. Nothing reaches a server it didn't
  before, but every call still needs the flag.
- C: leave it. The rough edge stays.

*Decided (2026-12-14):* A, as recommended.

### D2. Which one when the file has both

- **A (recommended): the URL, as now.** Projects that work today reach what they reach
  today, and an HTTP session is kept between calls (its session file), where a socket
  session is made for each call.
- B: the socket. Names collide less than ports, but every project with both would
  change where its calls go.

*Decided (2026-12-14):* A, as recommended.

### D3. Whether the socket gets the executable check

- **A (recommended): yes, as the URL does.** When the session begins, `sonde` compares
  `app_info`'s `executable` with the file's and refuses another build's copy, with the
  same message. A fixed socket name, not one with `{instance}`, can be held by another
  checkout's copy (0105): this check is what keeps a call from reaching it. It costs one
  `app_info` call per command, since a socket session lasts one command.
- B: no check. One call fewer, but a fixed name held by another checkout's copy would be
  reached without a word.

*Decided (2026-12-14):* A, as recommended.

## Design

Assuming the recommendations.

`endpointRecord()` returns the file's `"local"` too. In `clientFrom()`, step 4 uses the
URL when the file has one, else the socket, as a `StreamTarget` with the expected
executable; `Stream` gains the check `Client::checkExecutable()` makes, run once, after
`initialize`. The order of the overrides (`--url`, `--local`, `--docker`, `SONDE_URL`,
`SONDE_LOCAL`) doesn't change.

When nothing listens at the socket, the message says where the name came from: "nothing
is listening at the local socket 'call-socket-repro' (this project's, from
.sonde/state/endpoint.json); `sonde status` says whether it is running".

`--help` for `--url`, the agent-loop guide's paragraph on `endpoint.json` and
`sonde help` describe the new step.

Tests in `tests/cli`: a project with only `"local"` reaches its server with no flags; a
project with both still reaches the URL; a socket held by a server whose executable
differs is refused; and the message for a socket nothing listens at names the file.

## Open questions

- `--local` with no name could mean "this project's socket". An option with an optional
  value is ambiguous before a tool's name (`sonde call --local input_click`), so this
  design leaves `--local` as it is.

## Implementation notes

Implemented as designed: `endpointRecord()` returns an `EndpointRecord` with the file's
socket; `StreamTarget` carries the expected executable and where the name came from;
`Stream::checkExecutable()` makes the `app_info` check after `initialize`, and, like the
HTTP check, passes a server whose `app_info` gives no executable. Tested by the
`ProjectSocket` tests in `tests/cli/test_cli.cpp`, and by hand on acme-orders in a project
with only `"local"`.

## References

- [docs/rough-edges.md](../rough-edges.md): "`sonde call` doesn't use a project's local
  socket" (2026-12-13).
