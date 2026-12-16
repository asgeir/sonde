# Roadmap

What is being done now, what comes next, and what is waiting on something else. Each
entry is a line or two, with a link to its design document, pull request or issue; done
work leaves the roadmap, since the [changelog](../CHANGELOG.md) and the
[design documents](design/README.md) keep the history.

Change it in the same pull request as the work that starts or finishes an item
([design 0104](design/0104-adopting-the-project-workflow.md)). The order within a section
is the order of work; the maintainer decides it.

## Now

- **Guidance that agents using Sonde find, and how to tell**
  ([0122](design/0122-guidance-agents-find.md)): guidance tasks in the tool-list test,
  run on the current guidance first; the first part of the documentation item below.
  Its baseline is [recorded](field-tests/guidance.md).
- **Guidance that reaches agents using Sonde**
  ([0123](design/0123-guidance-agents-reach.md)): reference files in the skill's folder,
  copied from the guides by a script; "Before you act" at the top of the skill; measured
  against the current skill in a set-up like a user's, with `llms-full.txt` as a third
  arm that it has to earn its place against.

## Next

- **The open [rough edges](rough-edges.md#open),** smallest first.
- **The documentation for agents, read a little at a time:** whether the guides, design
  documents and reference let an agent find what it needs by reading little (progressive
  disclosure), from `AGENTS.md`, `for-agents.md` and the skill outward, and whether
  more structure or indices, such as a per-topic index of the guides or a summary line
  per design document, would help it recall the right page.

## Later

- **2.0** starts with a design document that maps every tool to the MCP specification's
  base type for it, with a link, and lists the extensions considered, using existing
  ones before inventing.
- **1.16.0's known issues** ([changelog](../CHANGELOG.md#known-issues)): ids on a 32-bit
  build, and a failed bridge answering a JSON-RPC batch one request at a time.
- **Smoke sections in parallel** within each run: most have ports and socket names of their
  own, so it could roughly halve the smoke test, at the cost of more load on CI's runners
  and output kept per section. It needs a decision of its own
  ([0097](design/0097-faster-checks.md), implementation notes).

## Waiting

- **Doxygen 1.19.0,** which fixes 1.18.0's crash on Apple silicon; until then Sonde pins
  1.17.0 ([developing.md](guide/developing.md#documentation-comments)).
- **Two Windows smoke failures whose cause is unknown,** each seen once; their messages
  now carry the evidence. Read it when one fails again, and find what it races with:
  "refuses to start when the name is taken" (1 of 4 runs on
  [#80](https://github.com/asgeir/sonde/pull/80)), and stream-player's playback checks
  (on [#82](https://github.com/asgeir/sonde/pull/82)).
