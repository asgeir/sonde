# grpc-server: a gRPC server's loop, through its completion queue

[plain-server](../plain-server/)'s settings, served over gRPC (design
[0068](../../docs/design/0068-sonde-in-code-that-isnt-qt.md)). A client calls
`/sonde.example.Settings/Set` with `NAME VALUE ID`; the server applies it and answers
`update NAME VALUE ID`.

- **The server** ([server.cpp](server.cpp)) uses Sonde::Embedded, and gRPC's generic
  async API, so it needs no generated code. Its loop waits in the completion queue's
  `Next()` and nothing else. A `Sonde::CompletionQueuePort` from `<sonde/grpc.h>` shows the
  loop's `settings` and `stats`, and Sonde wakes the loop with an alarm on the same queue.
  On SIGTERM it shuts down in the order the header asks for.
- **The client** ([client.cpp](client.cpp)) is plain gRPC with no Sonde: it calls `Set`
  `--count` times and prints each answer.

It is built only with `-DSONDE_BUILD_GRPC_EXAMPLE=ON`, which needs gRPC (on Debian and
Ubuntu: `libgrpc++-dev`, `libprotobuf-dev` and `protobuf-compiler-grpc`), and not on
Windows.

```bash
SONDE_LOCAL=grpc-server build/examples/grpc-server/grpc-server --port 0   # prints its port
```

```bash
build/sonde --local grpc-server object_inspect '{"object":"stats"}'
```

```bash
build/examples/grpc-server/grpc-client --port PORT --count 5
```

```bash
build/sonde --local grpc-server object_set '{"object":"settings","property":"mode","value":"busy"}'
```

The guide, [without-qt.md](../../docs/guide/without-qt.md#a-grpc-servers-completion-queue),
explains the port.
