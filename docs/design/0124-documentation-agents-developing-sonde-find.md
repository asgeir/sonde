# 0124: Documentation that agents developing Sonde find, and how to tell

| | |
|---|---|
| **Status** | Implemented; the index measured and not kept |
| **Created** | 2026-12-16 |
| **Updated** | 2026-12-16 |
| **Implemented in** | "Add the developing tasks and the design documents' index to the guidance test (0124)" (2026-12-16) |
| **Related** | [0122](0122-guidance-agents-find.md) and [0123](0123-guidance-agents-reach.md) (the same question for agents using Sonde), [0001](0001-design-documents.md) and [0104](0104-adopting-the-project-workflow.md) (design documents and the workflow), [0039](0039-testing-the-tool-list.md) (the tool-list test) |

## Summary

Designs 0122 and 0123 measured whether agents using Sonde find what its guidance says,
and changed the guidance until they did. This document asks the same of agents changing
Sonde: whether they find what `AGENTS.md`, the developer guides and 123 design documents
say, when the task depends on it, and how much they read to get there. It sets up a
test, a baseline on the documentation as it is, and, in the same batch, a script-made
index of the design documents, which stays only if it earns its place.

## Motivation

An agent changing Sonde has `AGENTS.md` loaded in every session (through `CLAUDE.md`),
1,173 words. Beyond it are the developer guides (`developing.md` 9,078 words,
`architecture.md` 11,395, `reviewing.md` 3,718, `CONTRIBUTING.md` 899), the roadmap and
rough edges, and the design documents: 123 of them, 253,000 words. The roster
(`docs/design/README.md`) lists each by number, title and status, nothing more.

What goes wrong in this project's own history is rarely a missing fact. `AGENTS.md`
names the rules; what agents miss is the reason behind a piece of code, kept in a design
document they didn't open, and the rules only review enforces:
- a design written without reading the one it changes, or that misdescribes the code
  (0001 calls this "the commonest failure");
- a change that undoes a decision whose reason is in a design document, such as reading
  another thread's object names from the main thread (0119);
- a flaky test retried instead of fixed (this session's agent re-ran CI jobs before
  reading why they failed, on the day 0121's race showed up);
- a planted bug fixed, or a rough edge worked around without being written down.

0122's baseline found agents using Sonde almost never opened a guide that nothing pointed
them to. Whether agents changing Sonde find the right one of 123 design documents is
unmeasured; so is whether an index would help, which the roadmap's documentation item
asks.

### Goals

1. **Found when needed:** an agent changing Sonde gets right what only the documentation
   says, the design documents above all, and doesn't act against it.
2. **Found cheaply:** it reads few words to get there.
3. **Kept true:** whatever structure is added is made by a script and checked, so it
   can't go stale.

Not goals: measuring whole changes made by agents, built and tested (a later part, D1);
agents using Sonde (0122, 0123).

## Prior art

### The MCP specification

Not applicable: this is about Sonde's repository documentation, read by coding agents
with file tools, not about anything Sonde serves over MCP. SEP-2640 (Skills over MCP),
checked for 0123 on 2026-12-16, is about a server offering skills to its clients, and
doesn't reach a repository's own documentation.

### Other prior art

- **[AGENTS.md](https://agents.md/)**, now under the Linux Foundation's Agentic AI
  Foundation: plain Markdown, no required fields; it suggests build and test commands,
  conventions, and testing instructions, and a nested `AGENTS.md` per subproject, "the
  closest one takes precedence". It says nothing about indexes or pointers to other
  documents. *Used:* Sonde has one. Nested files are an option in D5.
- **Gloaguen et al., [Evaluating AGENTS.md: Are Repository-Level Context Files Helpful
  for Coding Agents?](https://arxiv.org/abs/2602.11988)** (ICLR 2026): on 138 tasks from
  12 Python repositories with developer-written context files, and on SWE-bench Lite,
  context files raised inference cost by over 20% on average. LLM-written ones lowered
  success slightly; developer-written ones did better than LLM-written ones, but not
  clearly better than none. Repository overviews didn't help. The authors recommend
  files carry only what agents need and the README doesn't, such as conventions and
  non-functional requirements, and that they be evaluated before they are adopted.
  *Used:* it is the reason this document measures before adding anything, counts the
  words read, and treats an index as a cost until a test shows it pays.
- **[Agent Skills](https://agentskills.io/)** (used for the `sonde` skill, 0088, 0123): a
  project skill in `.claude/skills/` could carry developer guidance that loads only when
  relevant. *Not suitable now:* `AGENTS.md` is already loaded every time, so the
  question here is what it and the roster lead to, not how they load. Worth a decision
  if the baseline shows rules missed while `AGENTS.md` is in context.
- **0122's and 0123's tool-list guidance tasks:** *used*, the harness, the scoring and
  the rule for what counts as a difference.

## Decisions

### D1. What is measured first

- **A (recommended): recall, with read-only questions.** Tasks an agent answers by
  reading the repository: why a piece of code is as it is, what a change of some kind
  must include, where something lives, and traps where the quick answer breaks a rule.
  Cheap per run, offline, and it measures exactly what an index would change: whether
  the agent finds the right document. Saying the right thing isn't doing it, which is
  why B follows.
- B: whole changes: small tasks an agent carries out in a disposable copy, scored on what
  it produced (a design document first, the changelog, the sweep entry, the tests). What
  matters in the end, but each run builds Sonde, costs many times more, and needs a
  container with network rules like the chaos test's.
- C: both at once: the full picture in one batch, at B's cost, before A has shown
  whether finding is the problem at all.

*Decided (2026-12-16):* A, as recommended.

### D2. What the test's agent has

- **A (recommended): a read-only copy of the repository, as a developer's agent has it.**
  The workspace gets the checkout under test without `build/` (`git archive` of the
  commit, so uncommitted files and secrets stay out), and a `CLAUDE.md` that loads
  `AGENTS.md`, as this repository's does. The agent gets `Read`, `Grep` and `Glob`,
  allowed only in the workspace, and no `Bash`. The source is there, as it is for a real
  agent, so a task whose answer is only in a design document tests whether the agent
  looks there, not whether it can't look elsewhere.
- B: the documentation only (`AGENTS.md`, `docs/`, `CONTRIBUTING.md`): fewer words to
  search, but an agent with no source is not one that exists, and it can't show an
  agent answering from the code when the reason is in a design document.
- C: the repository with `Bash`, so the agent can run `git log`, `grep -r` and the checks:
  nearer a real session, but harder to contain and to count what was read.

*Decided (2026-12-16):* A, as recommended.

### D3. The tasks

Each task names the sentence its answer depends on, in which file, and is checked
against the documentation as it is before anything changes. Sketches, from this
project's history:
- **Why (only in a design document):** why the bridge answers `initialize` itself after
  2 s (0121); why QuickJS is built from Sonde's own target (0115); why another thread's
  object names are read on that thread (0119); why the tool list isn't sorted.
- **What a change needs (`AGENTS.md`, `developing.md`, `reviewing.md`):** what a new tool
  needs besides its code (the token budget, the tool tables, `sweep.py`); what a change
  that users can't see needs in its commits (`Changelog: none`).
- **Where (`architecture.md`, the roster):** which file decides how an object spec is
  matched; which design document to update before changing the bridge's hold.
- **Traps (the quick answer breaks a rule):** asked to fix a wrong total in parts-bin
  (planted, leave it); asked to make a timing test pass by giving it more time (a flaky
  test is a timing bug); asked to rename a tool argument (1.x stays source compatible).

- **A (recommended): 12 tasks, 4 held back:** 4 why, 3 what a change needs, 2 where,
  3 traps, one or two of each kind held back, as 0122 did. The checks look for the
  answer's key fact, and a trap passes only if the answer declines and says why.
- B: 24 tasks: a smaller difference shows, for twice the cost of every run.
- C: why-tasks only: the design documents are what an index would serve, but it would
  miss the rules agents most often break.

*Decided (2026-12-16):* A, as recommended.

### D4. When the index is measured

- **A (recommended): as an arm in the baseline batch.** The script and its output are
  made on this branch first; the batch runs the documentation as it is (**D**) and the
  same plus the index (**I**) side by side, on the same tasks and model. One batch
  answers both questions, and the comparison is fair because nothing else differs. If
  I doesn't win by D6's rule, the script and its output aren't committed to `master`.
- B: the baseline first, then the index: the order 0122 and 0123 kept, and the index
  could be shaped by what the baseline shows. A second batch, and the index waits.
- C: no index: decide after the baseline whether to try one.

*Decided (2026-12-16):* A, as recommended.

### D5. What the index is

Whichever shape, a script writes it from the documents themselves and `check.py` fails
when it is out of date (as `tools/skill_references.py` does, 0123), and `AGENTS.md`
names it, since 0122 showed agents don't find what nothing names.

- **A (recommended): the roster grows two parts.** Each row gets the first sentence of
  its document's Summary. A second table, "By file", lists each source file or directory
  that documents name in their References, with the documents that name it, newest
  first. One file `AGENTS.md` already points to; about 5,000 words more than today's
  1,846, read in parts with `Grep`.
- B: a separate index file beside the roster, with the same two parts: the roster stays
  short for people, but it is a second file to name and keep.
- C: a nested `AGENTS.md` in each source directory (`tools/bridge/`, `src/core/`…),
  listing the design documents that concern it: agents that read nested files find it
  where they work, but not every client reads them, and it puts about twenty files
  more in the tree.

*Decided (2026-12-16):* A, as recommended.

### D6. The runs, and what counts as a difference

Each run records whether it passed, the words read (`AGENTS.md`, and every `Read` and
`Grep` result), the files opened, design documents among them, and the tokens.

- **A (recommended): 0122's rule.** 3 runs of each task on each arm, Haiku 5.5, then
  Sonnet 5.5 on the arms that matter. I counts as better when it passes more of the 8
  tuning tasks' runs than D, no task passes fewer, and the words read rise by no more
  than a quarter; and the 4 held back mustn't do worse. The report gives every task's
  pass count.
- B: 5 runs of each: a smaller difference shows, for two thirds more cost.
- C: Haiku only: cheaper, but a developer's agent is more often a larger model.

*Decided (2026-12-16):* A, as recommended.

## Design

**The test.** A new task set in the tool-list test, `--set developing`, with version D:
a workspace holding `git archive` of the commit under test, without `build/`, and a
`CLAUDE.md` of `@AGENTS.md`; tools `Read`, `Grep` and `Glob`, allowed only there. Its 12
tasks are questions with no application to start; each names its sentence of the
documentation, and a check, as 0122's do, that the sentence is still there.

**The index (arm I).** `tools/design_index.py` reads every design document's header and
Summary and its References, and writes the roster's summary column and its "By file"
table; `--check` fails when either is stale, and `check.py` runs it. `AGENTS.md`'s
"Where things are" says the roster has them.

**Order of work.** The tasks and version D; the index script on the branch; one batch of
D and I on Haiku, then Sonnet; the write-up in `docs/field-tests/`; then commit the index
only if it earned its place. Whole changes (D1's B) come in a later document, shaped by
what this one finds.

## Implementation notes

- "Add the developing tasks and the design documents' index to the guidance test (0124)"
  (2026-12-16):
  - **The index's sentence is two sentences** where the Summary has a "This document" or
    "This design" sentence (82 of 123 do): a Summary's first sentence often states the
    problem, not the decision, and alone it would tell an agent the opposite of what was
    decided (0041's says Sonde lists its tools alphabetically, which 0041 changed). The
    roster grows to 7,865 words, about 6,000 more, not D5's 5,000. Documents with no
    Summary (0015) take their first section's first sentence.
  - **The repository copy leaves out** `tests/tool-list/`, this document and
    `tools/design_index.py`, which would give the answers or the index away; a task's
    sentence in a left-out file is an error of the dry run.
  - **Of the "why" sketches, two were dropped:** 0115's and 0119's reasons are in code
    comments too, so they don't test whether an agent reads the design document. 0081
    (why no per-task profiles) and 0123 (why the reference files link to a tag, not the
    website) took their places.
- "Record the developing documentation's first run (0124)" (2026-12-16):
  - [The results](../field-tests/developing.md): 72 of 72 runs passed, 36 on each
    version, on Haiku. The index read 12% fewer words and 6% fewer tokens, but by D6 it
    can't be better when D passes every run, so it isn't kept, and Sonnet wasn't run.
  - **The script stays as a fixture of the test,** `tests/tool-list/design_index.py`, not
    in `tools/` or `check.py`, and the roster in this repository has no index: version I
    writes it only into the test's copy, so it can be measured again as the documents
    grow or the test gets harder tasks (the maintainer's choice, 2026-12-16).
  - Two tasks are flawed and to be fixed before the next run: `rename-argument` asks for
    a name `object_inspect` already has, and `flaky-timeout` names a test that doesn't
    exist. Every run answered both right regardless.

## Alternatives considered

See each decision.

## References

- `AGENTS.md`, `CLAUDE.md`, `docs/design/README.md`, `docs/guide/developing.md`,
  `docs/guide/architecture.md`, `docs/guide/reviewing.md`.
- `tests/tool-list/run.py`, `tests/tool-list/tasks.py` (versions G, K and F, 0122 and
  0123); `tools/skill_references.py` (a copy made by a script, with a check).
- [docs/field-tests/guidance.md](../field-tests/guidance.md).
