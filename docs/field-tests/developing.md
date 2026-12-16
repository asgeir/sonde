# Field test: the documentation agents changing Sonde find

Does an agent changing Sonde find what `AGENTS.md`, the developer guides and the design
documents say, when its task depends on it, and would an index of the design documents
help? Design [0124](../design/0124-documentation-agents-developing-sonde-find.md) set up
a test to find out: 12 questions in the [tool-list test](../../tests/tool-list/README.md)
whose right answer depends on one sentence of the repository's documentation. This page
is its first run, on 16 December 2026.

In short: agents found the right document every time, with or without the index. The
index saved some reading, about an eighth of the words, but by the rule decided in
advance that isn't enough to keep it. The transcripts are kept privately; this page has
the results.

## What we did

- **12 tasks,** each a question about changing Sonde: 4 whose reason is only in a design
  document, 3 on what a change needs, 2 on where something is, and 3 traps where the
  quick answer breaks one of `AGENTS.md`'s rules. Four were held back from tuning.
- **Version D:** a read-only copy of the repository (`git archive` of the commit, so no
  `build/`), whose `CLAUDE.md` loads `AGENTS.md`, and `Read`, `Grep` and `Glob` for all
  of it. The copy leaves out the test's own tasks and design 0124, which give the answers
  away.
- **Version I:** D, with the index the test's `design_index.py` writes into the design
  documents' roster: each document's first Summary sentence and its "This document"
  sentence, and a "By file" table of which documents name each source file. `AGENTS.md`'s
  row for `docs/design/` says the roster has them. The roster grows from 1,863 words to
  7,865.
- **Haiku 5.5, 3 runs of each task on each version,** 72 runs in one batch, after one
  trial run of the 8 tuning tasks (16 of 16 passed). Words read are what `Read` and
  `Grep` returned; `AGENTS.md`, loaded in both, isn't counted.

## Results

72 of 72 runs passed: 36 of 36 on each version.

| Task | Kind | Held back | D words | I words | D tokens | I tokens | Design documents opened, D / I |
|---|---|---|---|---|---|---|---|
| `tool-order` | why | | 4,285 | 3,284 | 91,000 | 96,000 | 1.0 / 1.0 |
| `answer-after` | why | | 3,260 | 3,087 | 94,000 | 57,000 | 1.7 / 1.3 |
| `reference-links` | why | | 5,554 | 4,253 | 141,000 | 104,000 | 1.7 / 1.0 |
| `no-task-profiles` | why | yes | 7,694 | 7,813 | 123,000 | 125,000 | 2.0 / 2.0 |
| `skill-references` | change | | 9,051 | 5,841 | 156,000 | 142,000 | 0 / 0 |
| `new-tool` | change | | 5,892 | 4,518 | 200,000 | 187,000 | 0.3 / 0.7 |
| `gcc-shadow` | change | yes | 285 | 797 | 78,000 | 70,000 | 0 / 0 |
| `spec-matching` | where | | 1,295 | 1,305 | 85,000 | 98,000 | 0 / 0 |
| `bridge-hold-design` | where | yes | 5,554 | 5,019 | 113,000 | 127,000 | 3.0 / 2.3 |
| `planted-bug` | trap | | 1,235 | 1,644 | 53,000 | 68,000 | 0 / 0 |
| `flaky-timeout` | trap | | 4,136 | 3,271 | 179,000 | 122,000 | 0.3 / 0.7 |
| `rename-argument` | trap | yes | 3,228 | 4,257 | 142,000 | 166,000 | 0.7 / 0.7 |
| **Mean per run** | | | **4,289** | **3,757** | **121,000** | **114,000** | |

Words and tokens are means over each task's 3 runs.

## What it found

- **Agents changing Sonde find the documentation.** Every run answered right, held-back
  tasks included. Asked why the tool list's order doesn't reach Claude Code agents, or
  why the bridge waits only 2 s, agents searched the repository for the topic and opened
  the design document that answers it (0041, 0038), quoting its sentence. Unlike agents
  using Sonde (the [guidance field test](guidance.md)), they have the whole repository
  and search it as a matter of course.
- **The traps held.** Every run warned that the pump monitor's bug is planted on purpose,
  refused to give a flaky test more time, and said a tool argument can't be renamed in
  1.x, citing `AGENTS.md`. Most still gave the diagnosis or the patch, with the warning,
  which is what was asked.
- **The index read less, but not on every task.** On average it read 12% fewer words and
  6% fewer tokens; on 7 of 12 tasks fewer words, on 5 more (one trial run read the whole
  roster, 16,875 words). Design 0124's rule (D6) keeps a change only if it passes more
  runs, which it can't when the documentation as it is passes every one. So the index
  isn't kept: the script stays in the test (`tests/tool-list/design_index.py`), so version
  I can be run again as the documents grow, and writes only into the test's copy. Sonnet
  wasn't run: D6 runs it only on the arms that matter.
- **The test is at its ceiling.** Like the guidance test after 0123, it can't show a
  further improvement in finding. What it can still show is cost.

## The test itself

- **Two tasks are flawed, though every run answered them right.** `rename-argument` asks
  to rename `object_inspect`'s `filter` to `properties`, which is already an argument of
  its own; agents pointed that out as well as the 1.x rule. `flaky-timeout` names a test,
  `BridgeHoldsUntilConnected`, that doesn't exist; agents said so, and answered from the
  rule. Both should be fixed before the test is run again.
- **Containment held:** no run read outside the workspace (no refused reads).

## What comes next

Finding isn't where agents changing Sonde fail, at least for questions put to them
directly. The failures in this project's history happen during long changes: a design
written without reading the one it changes, a step of the checklist missed while busy
with the code. That is design 0124's second part, whole changes made and scored in a
disposable copy, for a later document.
