# Roadmap

What is being done now, what comes next, and what is waiting on something else. Each
entry is a line or two, with a link to its design document, pull request or issue; done
work leaves the roadmap, since the [changelog](../CHANGELOG.md) and the
[design documents](design/README.md) keep the history.

Change it in the same pull request as the work that starts or finishes an item
([design 0104](design/0104-adopting-the-project-workflow.md)). The order within a section
is the order of work; the maintainer decides it.

## Now

- **Holds and sticks in a recording**
  ([0184](design/0184-holds-and-sticks-in-a-recording.md)): built for keys, gamepad
  buttons and sticks. Left: a mouse button held, which
  [0185](design/0185-mouse-buttons-held-down.md) gives `input_click`.
- **Mouse buttons held down**
  ([0185](design/0185-mouse-buttons-held-down.md)): `hold` and `release` on `input_click`,
  in a Qt window and on a surface; moves carry the held button; a recording of a surface
  records a still press as a hold.

## Next

- **The tour with an agent as the user, phase 2**
  ([0076](design/0076-the-tour-with-an-agent-as-the-user.md)): new runs, now
  that a run has [a report](../tests/tour-run/README.md#the-report). What the first runs
  found is
  [checked and fixed](field-tests/tour-runs.md#the-findings-checked).
- **The open [rough edges](rough-edges.md#open),** smallest first.

## Later

- **2.0** starts with a design document that maps every tool to the MCP specification's
  base type for it, with a link, and lists the extensions considered, using existing
  ones before inventing. Moving Sonde's own clients to 2026-07-28 (phase 3 of
  [0073](design/0073-mcp-without-a-handshake.md)) goes with it: they gain nothing by it
  until Sonde drops the handshake.
- **Symbol files for stack samples** (phase 2 of
  [0016](design/0016-main-thread-stack-samples.md)), so that a sample names a stripped
  application's own functions by itself (one that isn't stripped does since
  [0150](design/0150-the-code-behind-an-event.md)). `sonde symbolize` names them
  afterwards, so this waits until someone misses it.
- **Direct calls in a signal trace's `slots`:** a slot reached by a member-function
  pointer or a lambda shows as a count, named since
  [0126](design/0126-naming-the-unseen-slots.md), but not when it ran or what it took.
  Seeing those needs the slot object's function replaced, which
  [0103](design/0103-slots-in-signal-traces.md) rejected, so this waits until someone
  misses it ([rough edges](rough-edges.md#fixed), closed on 2026-12-28).
- **1.16.0's known issues** ([changelog](../CHANGELOG.md#known-issues)): ids on a 32-bit
  build, and a failed bridge answering a JSON-RPC batch one request at a time.
- **Smoke sections in parallel** within each run: most have ports and socket names of their
  own, so it could roughly halve the smoke test, at the cost of more load on CI's runners
  and output kept per section. It needs a decision of its own
  ([0097](design/0097-faster-checks.md), implementation notes).

## Waiting

- **Events scenarios in MCP's conformance suite,** for phase 3 of
  [0075](design/0075-the-events-extension.md). Its release 0.2.0 names none (looked at on
  2026-12-22).
- **A client that declares the Skills extension,** for phase 2 of
  [0088](design/0088-a-skill-for-checking-work.md): the skill served over MCP. MCP's client
  matrix doesn't list it for Claude Code (looked at on 2026-12-22).
- **Doxygen 1.19.0,** which fixes 1.18.0's crash on Apple silicon; until then Sonde pins
  1.17.0 ([developing.md](guide/developing.md#documentation-comments)).
- **A Windows smoke failure whose cause is unknown,** seen once; its message now carries
  the evidence. Read it when it fails again, and find what it races with: stream-player's
  playback checks (on [#82](https://github.com/asgeir/sonde/pull/82)).
