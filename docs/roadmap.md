# Roadmap

What is being done now, what comes next, and what is waiting on something else. Each
entry is a line or two, with a link to its design document, pull request or issue; done
work leaves the roadmap, since the [changelog](../CHANGELOG.md) and the
[design documents](design/README.md) keep the history.

Change it in the same pull request as the work that starts or finishes an item
([design 0104](design/0104-adopting-the-project-workflow.md)). The order within a section
is the order of work; the maintainer decides it.

## Now

- **A stale instance holds the socket name, and nothing says so**
  ([rough edge](rough-edges.md#open), 2026-12-11): design
  [0105](design/0105-a-name-another-copy-holds.md), accepted; to be implemented.

## Next

- **The open [rough edges](rough-edges.md#open),** smallest first. Two need a design:
  `sonde view`'s windows over an application with windows of its own, and resource
  templates in `Server`.
- **Two small things found while checking
  [0099](design/0099-what-input-did.md):** the diff in
  [the invisible-overlay walkthrough's step 8](examples/invisible-overlay.md#step-8-fix-it)
  shows two places in `main.cpp` as one; `sonde call` prints an input's focus report as
  raw structured JSON.
- **CI, after [0097](design/0097-faster-checks.md):** sccache's cache errors on Windows
  (20 of 60 calls) and the packages job's 140 calls it can't cache; the Windows smoke
  tests side by side, as on Linux and macOS; the slowest smoke sections (the stream
  player, the tour, the reconnect waits).
- **Checks that could follow 0104:** a pre-commit check on the files with planted bugs;
  the chaos program refusing to run outside its container; a design document still
  saying "unreleased" after its release.

## Later

- **2.0** starts with a design document that maps every tool to the MCP specification's
  base type for it, with a link, and lists the extensions considered, using existing
  ones before inventing.
- **1.16.0's known issues** ([changelog](../CHANGELOG.md#known-issues)): ids on a 32-bit
  build, and a failed bridge answering a JSON-RPC batch one request at a time.

## Waiting

- **Doxygen 1.19.0,** which fixes 1.18.0's crash on Apple silicon; until then Sonde pins
  1.17.0 ([developing.md](guide/developing.md#documentation-comments)).
- **Two Windows smoke failures whose cause is unknown,** each seen once; their messages
  now carry the evidence. Read it when one fails again, and find what it races with:
  "refuses to start when the name is taken" (1 of 4 runs on
  [#80](https://github.com/asgeir/sonde/pull/80)), and stream-player's playback checks
  (on [#82](https://github.com/asgeir/sonde/pull/82)).
