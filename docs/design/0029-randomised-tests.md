# 0029: Randomised tests, in disposable containers

| | |
|---|---|
| **Status** | Implemented (ThreadSanitizer is by hand only) |
| **Created** | 2026-12-01 |
| **Updated** | 2026-12-01 |
| **Implemented in** | "Add the chaos test, which runs only in a disposable container" (2026-12-01), "Run the chaos test in CI and nightly, and document it" (2026-12-01), "Drive HTTP sessions and event streams in the chaos test" (2026-12-01) |
| **Updated by** | [0032](0032-threadsanitizer-in-ci.md) (ThreadSanitizer against an instrumented Qt), [0060](0060-every-tool-on-worker-threads.md) (worker threads, and ThreadSanitizer against the instrumented Qt) |
| **Related** | [0006](0006-containers.md) (containers), [0007](0007-limits-hardening-fuzzing.md) (fuzzing), [0015](0015-threaded-transport.md) (the worker thread), [0024](0024-continuous-integration.md) (CI) |

## Summary

A new test, the **chaos test**, drives a Sonde server inside a running Qt
application with long random sequences of actions. It changes the
application under the tools' feet: it creates and destroys objects, swaps
models and closes windows. At the same time it calls tools with random
arguments, cancels calls and drops connections. After every step it checks
properties that must always hold. Each run is reproducible from a seed, and a
failure prints the seed and the operations that led to it.

**It runs only in a disposable, locked-down Docker container**, never
directly on a developer's machine. The designed tests (the unit tests, the
smoke test and the others) keep running anywhere, as they do now. The split
is between tests whose actions someone chose, and tests whose actions nobody
did.

## Motivation

The tests so far check what their authors thought of. The bugs found while
preparing 0.5 were in what nobody thought of: an ordering, not an input.
- `model_locate` was asked about a view whose model had just changed, before
  the view laid it out.
- A cancelled call's handler ran on another thread after the flag was set.
- A test's window was deleted before the tool had found it.

Object lifetimes in asynchronous handlers and signal connections have come up
in every code review. Random sequences find this kind of bug: many orderings,
cheaply, with a seed to replay the one that failed.

The fuzzers ([0007](0007-limits-hardening-fuzzing.md)) don't cover it. They
feed single inputs to the HTTP parser and the JSON-RPC dispatch, with no
application and no time. The chaos test is about the application changing
while tools run.

**Why only in a container.** A random run does things nobody chose: it
starts and kills processes, opens many ports and sockets, and writes trust
files and templates. Nobody has read what a given seed will do. On a
developer's machine it could reach an application they are running, take a
port their IDE uses, write to their configuration, or leave a process behind
when it crashes. A disposable container is thrown away with everything in
it, and gives the same isolation on Linux, macOS and Windows. The fuzzers
already run this way, and so does the Docker test.

**Goals:**
- Random sequences of application changes and client actions, in both
  threading modes, that check invariants after each step.
- A failure that can be reproduced: the seed, and the log of operations.
- Cheap enough for every CI run (a few seeds), with longer runs under the
  sanitizers on a schedule.
- New tools covered without changing the test: arguments come from each
  tool's schema.
- Run only in a disposable container, and refuse to run anywhere else
  unless forced.

**Non-goals:**
- Exact replay of a failure. The event loop's timing, and the worker
  thread's, aren't reproducible. The seed reproduces the operations; the
  operation log is what turns a failure into an ordinary test.
- Coverage-guided search, as libFuzzer does it. That suits single inputs, not
  a running GUI application.
- Random testing of platform-specific code (Windows named pipes, macOS
  paths). The container is Linux. The bugs this test is for (orderings and
  lifetimes) rarely depend on the platform, and the designed tests already
  run on all three.
- Changing how the designed tests run.

## Design

### The chaos test

A test executable, `sonde_chaos_tests`, with the server, the client and the
application in one process, as the GUI tests already work.

**The world it changes:** a window with a widget form, a Qt Quick window,
item models shown in views, and objects with properties and signals. Each
step, the *mutator* may do one of these:
- create or destroy a widget or a Qt Quick item, or move it to another
  parent;
- show, hide or close a window, or open a new one;
- insert, remove or move rows; reset a model; give a view another model;
- set a property, emit a signal, or start a short blocking stall.

**What the client does:** each step, the *driver* may:
- call a tool, with arguments drawn from its schema. Object specs are drawn
  from ids the last `object_tree` returned, which may be stale by now, or
  made up. Coordinates and windows are drawn from what exists, or not;
- call a tool and cancel it, or disconnect while it runs;
- open or close a session, a local connection, or an HTTP event stream;
- open, replace and close an agent window with `ui_open`.

Both mix by weights that the seed decides. Between steps, the event loop runs
for a random short time, so that asynchronous work happens in different
places relative to the next step.

**Invariants**, checked after each step and at the end:
1. No crash, and nothing the sanitizers report.
2. Every request gets exactly one response, within its timeout, unless it
   was cancelled or its connection closed. Nothing is sent for a cancelled
   request, except over HTTP, where one alone in its POST gets error `-31004`
   (design [0074](0074-protocol-limits.md)).
3. Every response is well-formed JSON-RPC. A tool's failure (a stale id, a
   closed window) is a tool result with `isError`, not a protocol error.
   Protocol errors are only for what dispatch refuses: an unknown tool, or
   arguments that don't match the schema.
4. The main thread answers: `app_status` replies promptly once any stall
   the mutator started is over.
5. At the end, with every client gone: no sessions or connections are left,
   no agent windows remain after `ui_close {"all": true}`, and no tool call
   is still active.

**Seeds and reproduction:**
- `SONDE_CHAOS_SEED` picks the seed; otherwise one is drawn and printed
  first.
- `SONDE_CHAOS_STEPS` sets how long a run is.
- On a failure, the test prints the seed and the last 200 operations as
  JSON lines: what the mutator did, which tool the driver called and with
  what arguments, and what came back. That log is usually enough to write a
  plain test for the bug, which is what a chaos failure should become.

### Only in a disposable container

**Not built by default.** The chaos test is built only when the CMake option
`SONDE_BUILD_CHAOS` is on. It is off in a normal build, so the chaos test is
never part of `ctest`, `check.py` or the git hooks.

**It refuses to run outside a container.** At start it checks for the
marker its image sets (`SONDE_CHAOS_CONTAINER=1`) and stops with a message
naming `tests/chaos/run.py` if the marker isn't there. `--force` overrides
this, for whoever deliberately wants it elsewhere.

**`tests/chaos/run.py`** builds the image and runs the test in it, as
`tests/fuzz/run.py` does for the fuzzers:
- **The image** builds Sonde with `SONDE_BUILD_CHAOS=ON` against Debian's
  Qt, in one of three variants: plain, AddressSanitizer and
  UndefinedBehaviorSanitizer together, or ThreadSanitizer.
- **Each run is a new container,** started with:
  - `--rm`, so nothing of it is kept;
  - an ordinary user, not root;
  - `--network none`, so only loopback works, which is all the test needs;
  - `--cap-drop ALL` and `--security-opt no-new-privileges`;
  - limits on memory, CPUs and the number of processes;
  - a read-only root filesystem, with a `tmpfs` for `/tmp` and the home
    directory;
  - no host directory mounted except an output directory, for the failure
    logs.
- **Its arguments** pick the variant, the seeds, the number of steps and the
  threading mode, and it exits with status 1 if any seed fails, printing the
  seed and the log.

**Budget:**
- **Every CI run:** a `chaos` job on Linux runs the plain image with three
  fixed seeds and three random ones, 300 steps each, in both threading modes.
  About a minute, most of it building the image.
- **A scheduled workflow, nightly,** and by hand (`workflow_dispatch`): many
  more seeds and steps, in the sanitizer images. It reports the seed of any
  failure as a CI annotation.
- **Locally:** `python3 tests/chaos/run.py`, or `mise run chaos`, with
  Docker.

## Implementation notes

"Add the chaos test, which runs only in a disposable container" (2026-12-01).
Where it differs from the design above, and what it found:

- **What it found, on its first runs:**
  - **A use-after-free in `signal_watch` and `signal_trace`,** under
    AddressSanitizer. A random watch on a selection model's `destroyed()` met
    the deletion of its view. The recorder made a `QPointer` to the object
    whose destructor was running, which touches data already freed. Fixed in
    "Fix a use-after-free when watching or tracing destroyed()" (2026-12-01),
    with a regression test.
  - **An ordering ThreadSanitizer couldn't see** in the server's hand-over to
    its worker thread (`runOnIo`): Qt copies the posted closure after any lock
    the sender can hold across a blocking call. It now posts under the
    hand-over lock and waits on a promise, as `HomeLink::run` already did.
    Fixed in "Make the worker thread's hand-over visible to ThreadSanitizer"
    (2026-12-01).
  - **A bug in the test itself:** reading the clients `std::remove_if` had
    already moved from. Every run crashed until it used `stable_partition`.
- **ThreadSanitizer is by hand only,** not weekly as decided above. Against
  Debian's Qt, which isn't built with it, it reports races inside Qt's own
  threads (the QML type loader, QtGui's helpers, GLib's wake-ups), with only
  Qt's frames on top. `tests/chaos/tsan.supp` silences the ones seen, as
  narrowly as possible, but new ones keep appearing, and suppressing them by
  library would hide Sonde's races too (nearly every stack runs through Qt).
  A useful weekly run needs a Qt built with ThreadSanitizer: a separate, much
  larger image, left for later. The image and the suppressions are kept for
  runs by hand, and `QT_NO_GLIB=1` takes GLib's dispatcher out.
- **HTTP came second,** in "Drive HTTP sessions and event streams in the
  chaos test" (2026-12-01). The first client is always local; each later one
  is local or HTTP, half and half. An HTTP client opens its session with
  `initialize`, posts each message, and the driver may open or close its
  `text/event-stream` GET, end its session with `DELETE`, or drop it without
  ending it. At the end, sessions dropped that way are ended too, and no
  session may be left. It found nothing new in Sonde, with and without
  AddressSanitizer. Its first CI runs found a bug in that client: ending a session aborted
  the requests in flight while walking the list that each abort's
  `finished` handler edits, so a request could escape the abort and reach
  the server after the `DELETE`, which rightly answered 404.
  Longer runs (1,000 steps) then found that the `DELETE` itself could be
  lost: the client, and with it the network manager still sending it, went
  at the next step, so a session was left at the end. A session now counts
  as ended only once its `DELETE` is answered; any other is ended at the
  end of the run with the abandoned ones.
- **The clients are the test's own,** not the GoogleTest helpers: an
  asynchronous client that counts every response per request id, so a second
  response, or one never asked for, is caught.
- **`object_invoke` and `qml_eval` draw from safe lists** (`update`, `click`,
  `close`, ...; `1 + 1`, `objectName`, ...), so a random call can't quit the
  application. `ui_template_save` and `ui_template_delete` aren't called:
  they write into the libraries.
- **Each run reports what it did:** about 210 calls in 300 steps (a tenth
  to a half of them over HTTP), half of them tool errors (stale ids and
  made-up arguments), 10 to 25 cancellations, 5 to 15 disconnections, up to
  about 20 event-stream toggles and about 120 changes to the application.

## Alternatives considered

- **Running it on the host, isolated with namespaces** (`unshare`,
  bubblewrap), with private directories and process cleanup on macOS and
  Windows. This was this document's first draft. It needs a different
  mechanism on each platform, gives macOS and Windows weaker isolation, needs
  the CI runners' restriction on unprivileged user namespaces lifted, and
  still runs actions nobody chose on the developer's machine. A disposable
  container is simpler and isolates the same way everywhere.
- **A property-based testing library** (RapidCheck, or Hypothesis driving a
  separate process): both shrink failing cases, which is valuable. But
  shrinking needs exact replay, which a live event loop and a worker thread
  don't give. And either would be a new dependency for a project that has
  avoided them.
- **Driving a separate application process from Python,** as the smoke test
  does: closer to real use, but the driver can't change the application's
  objects from outside. Those changes are what the test is about.
- **Structure-aware fuzzing** (libFuzzer generating operation sequences):
  coverage guidance is good at reaching new code, but each input would need
  a fresh application to be meaningful, which is far too slow.
- **Running the designed tests in containers too:** they are written to be
  safe on a normal machine (unique names and ports, temporary directories),
  run on all three platforms, and are what the git hooks run before every
  commit. A container would slow that down for no gain.

## Decisions

Settled on 2026-12-01:

1. **Schema-driven arguments** are generic by type and enum, with three
   argument names special-cased: `object` and `window` are drawn from what
   exists (or recently existed), and template names from the libraries.
2. **The scheduled runs:** the AddressSanitizer image nightly, the
   ThreadSanitizer image weekly, and both by hand (`workflow_dispatch`).

## References

- `tests/support/testsupport.h` (the clients), `tests/gui/guifixture.h`
- `tests/fuzz/run.py` and `tests/fuzz/Dockerfile` (the same pattern),
  `tests/docker_test.py`
- [containers.md](../guide/containers.md)
