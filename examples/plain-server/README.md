# plain-server: Sonde in code that isn't Qt

A server in plain C++, with no Qt, and its Qt client (design
[0068](../../docs/design/0068-sonde-in-code-that-isnt-qt.md)). The client sends
`set speed N cN` commands over TCP; the server applies each and sends every client an
update. Both take [timing marks](../../docs/guide/without-qt.md#timing-marks), so
`sonde marks` can time each leg of a command's round trip.

- **The server** ([server.cpp](server.cpp)) uses Sonde::Embedded, which runs Qt and
  Sonde's server on a thread of their own. Its loop waits in `select()` and pumps a thread
  port between commands: `settings` and `stats` show its state, and `stats.applyUs` makes
  each command take longer. `clients` is a table of the connected clients, for
  `model_read`, with a `drop(peer)` method; it logs each connection with `Sonde::log()`.
- **The client** ([client.cpp](client.cpp)) is an ordinary Qt application with Sonde::Core.
  Its `commands` object shows what it sent and received; `ratePerSecond` changes the rate.

```bash
SONDE_LOCAL=ps-server build/examples/plain-server/plain-server --port 0   # prints its port
```

```bash
SONDE_LOCAL=ps-client build/examples/plain-server/plain-client --port PORT --rate 200
```

```bash
build/sonde marks client=local:ps-client server=local:ps-server --legs client.send,server.received,server.applied,client.update --for 3
```

```bash
build/sonde --local ps-server object_set '{"object":"stats","property":"applyUs","value":500}'
```

```bash
build/sonde --local ps-server model_read '{"object":"clients"}'
```

The guide, [without-qt.md](../../docs/guide/without-qt.md), shows the output. Sonde::Embedded
isn't built on Windows with static libraries, so neither is this example there.
