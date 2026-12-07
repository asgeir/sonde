# Examples

The example applications build with Sonde (`cmake --build build`), into
`build/examples/<name>/`. Each folder has a README that says what the example
shows, how to run it and where to read more.

| Example | What it shows | Read |
|---------|---------------|------|
| [widgets](widgets/) | The smallest Qt Widgets application with Sonde: the lines to add, and a form to try the tools on | [README](widgets/README.md) |
| [quick](quick/) | The same for Qt Quick | [README](quick/README.md) |
| [acme-orders](acme-orders/) | A button that stops working, found with the object tree and the log, not the screen | [The button that stopped working](../docs/examples/invisible-overlay.md) |
| [pump-monitor](pump-monitor/) | A network timing bug, found by the agent drawing its own chart inside the application | [The alarm that wouldn't clear](../docs/examples/packet-lag.md) |
| [graphics-scene](graphics-scene/) | A harbour chart in a Graphics View: items that aren't QObjects, and the parts an item paints, shown as stand-ins | None yet: the [README](graphics-scene/README.md) has commands to try |
| [parts-bin](parts-bin/) | An agent porting a Qt Widgets window to Qt Quick while the application runs | [From widgets to QML](../docs/examples/widgets-to-qml.md) |
| [repro-scripts](repro-scripts/) | A bug report as a script that checks itself, run by `sonde run`, and `git bisect run` finding the commit that broke it; no agent | [The commit that broke Place order](../docs/examples/commit-that-broke.md) |
| [ticket-triage](ticket-triage/) | An agent that reproduces, cuts down and tries to fix bug tickets on its own, in a disposable container | [ticket-triage.md](../docs/guide/ticket-triage.md) |
| [notebook](notebook/) | An MCP interface in a release build, done safely: its own narrow tools, off by default, asking before a client gets in | [README](notebook/README.md), [release.md](../docs/guide/release.md) |
| [grpc-server](grpc-server/) | A gRPC server in plain C++ whose loop waits in its completion queue; Sonde reaches the loop through `<sonde/grpc.h>`. Built only with `SONDE_BUILD_GRPC_EXAMPLE` | [without-qt.md](../docs/guide/without-qt.md#a-grpc-servers-completion-queue), [design 0068](../docs/design/0068-sonde-in-code-that-isnt-qt.md) |
| [plain-server](plain-server/) | A server in plain C++ with no Qt, using Sonde::Embedded, and its Qt client; both take timing marks for `sonde marks` | [without-qt.md](../docs/guide/without-qt.md), [design 0068](../docs/design/0068-sonde-in-code-that-isnt-qt.md) |
| [stream-player](stream-player/) | A media pipeline on worker threads: decoders, queues, an audio device without Qt, a thread pool, and stages inserted while it runs | [README](stream-player/README.md), [design 0057](../docs/design/0057-a-pipeline-with-worker-threads.md) |
| [tour](tour/) | Every tool, shown by your agent in one window, chapter by chapter, as you choose: ask it for the tour | [README](tour/README.md), [TOUR.md](tour/TOUR.md) |
| [docker](docker/) | A development container with a Sonde application in it, and an agent outside connecting to it | [containers.md](../docs/guide/containers.md) |

acme-orders, pump-monitor, repro-scripts' history and ticket-triage's
application have bugs planted on purpose, as has the tour behind its "Plant the bug"
switch, and parts-bin keeps its low-stock
rule in its widgets on purpose. Don't fix them: the walkthroughs, the tests
and the triage agent need them.
