# 0127: Whole changes by agents changing Sonde, and how to tell

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-17 |
| **Updated** | 2026-12-17 |
| **Implemented in** | "Add the whole-change test's runner and its first task (0127)" (2026-12-17); "Record the whole-change test's baseline (0127)" (2026-12-17) |
| **Related** | [0124](0124-documentation-agents-developing-sonde-find.md) (its second part), [0122](0122-guidance-agents-find.md) (the scoring rules), [0076](0076-the-tour-with-an-agent-as-the-user.md) (an agent on the host, the application in a container), [0029](0029-randomised-tests.md) (a locked-down container), [0104](0104-adopting-the-project-workflow.md) (the workflow being followed) |

## Summary

Design 0124 asked agents changing Sonde questions, and they found the right documentation
every time. What goes wrong in this project's history happens during long changes
instead: a step of the checklist missed while busy with the code, a design written
without reading the one it changes. This document sets up a test in which an agent makes
a whole change, starting from a past commit, in a copy it can build and test but can't
use to reach anything else, and a script scores each step of the change separately. The
first batch is a baseline: it says which steps fail, so a later document can choose what
to change.

## Motivation

0124's [first run](../field-tests/developing.md) passed 72 of 72: asked directly why
something is as it is, or what a change needs, agents search the repository and answer
right. The failures 0124's Motivation lists aren't failures to find; they come in the
middle of a change, when the agent's attention is on the code:
- a design that misdescribes the code, or changes another without reading it (0001 calls
  this "the commonest failure");
- a change that undoes a decision whose reason is in a design document (0119);
- a flaky test re-run, or given more time, rather than read;
- a planted bug fixed, or a rough edge worked around without being written down;
- the checklist's later steps left out: the changelog's link to a guide, the line in
  `features.md`, the sweep entry for a new tool, the design document's implementation
  notes, the roadmap; and what only GCC catches.

Most of these are found in review today, by the maintainer or a reviewing agent, which
costs a round trip each. Which of them a fresh agent actually misses, and how often, is
unmeasured, so any change to `AGENTS.md` or the guides meant to prevent them would be a
guess.

### Goals

1. **Measured by step:** for each kind of change, which steps of Sonde's workflow a fresh
   agent gets right, and which it misses.
2. **Contained:** the agent builds, runs tests and uses git, as a real one does, with no
   way to reach the maintainer's files, the network or GitHub.
3. **Repeatable:** a task is a past commit and a prompt, so the same batch can be run
   again after a change to the documentation, and compared.

Not goals: changing the documentation (a later document, shaped by what this one finds);
agents using Sonde (0122, 0123); the quality of a design's decisions, which only the
maintainer can judge.

## Prior art

### The MCP specification

Not applicable: this tests coding agents changing Sonde's repository, not anything Sonde
serves over MCP. The current revision (2026-07-28) and the
[survey](../research/mcp-seps-2026-12.md) have nothing on evaluating agents; the nearest
is the official conformance suite
([SEP-2484](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2484)),
which tests servers against the specification. Checked 2026-12-17.

### Other prior art

All opened on 2026-12-17.

- **[SWE-bench](https://www.swebench.com/SWE-bench/guides/evaluation/):** a past issue,
  the repository at the commit before its fix, and the fix's own tests (`FAIL_TO_PASS`)
  with the tests that passed before (`PASS_TO_PASS`), run in a container on the agent's
  patch. *Used:* tasks start from a past commit, and the real change's tests are hidden
  tests where they test behaviour the design fixes (D4). Its single pass/fail is *not
  suitable*: it can't say which step was missed.
- **[Terminal-Bench](https://www.tbench.ai/docs/task-overview), now run by
  [Harbor](https://docs.harborframework.com/tasks/overview):** a task is an instruction,
  an environment (a Dockerfile), a reference solution and a test script that scores the
  container's end state, writing several rewards to `reward.json` if it likes. *Used:* the
  shape of a task, and scoring the end state by step. Its harness isn't used: Sonde's
  runner already starts Claude Code headless and scores its transcript (0122).
- **Gloaguen et al., [Evaluating AGENTS.md](https://arxiv.org/abs/2602.11988)** (v3,
  2026-09-29): whole issue fixes in Docker, scored by tests, with cost and steps besides
  success. Context files cost 20–23% more and changed success little, but agents did
  follow what they said (a tool the file named was used 1.6 times a task, against almost
  never without it). *Used:* following instructions is measurable from tool calls, and
  cost is reported beside success.
- **Claude Code's [development container](https://code.claude.com/docs/en/devcontainer)**
  and its `init-firewall.sh`: Claude Code inside a container, with outgoing traffic
  dropped except to a list of hosts (Anthropic's API, npm, GitHub's ranges among them).
  The page warns that inside it a malicious project can take "the Claude Code credentials
  stored in ~/.claude". *Not suitable* as the recommendation (D1's C): the agent would
  hold a token it can read.
- **Claude Code's [sandboxing](https://code.claude.com/docs/en/sandboxing)**
  ([sandbox-runtime](https://github.com/anthropic-experimental/sandbox-runtime)): limits
  only Bash and what it starts; file tools and MCP servers run outside it, and the page
  says "Bash sandboxing isn't a security boundary", recommending a container or a VM.
  *Not suitable* as the only containment.
- **Claude Code's [print mode](https://code.claude.com/docs/en/cli-reference):**
  `--max-turns` and `--max-budget-usd` (an estimate that "can differ from your bill") bound
  a run; `--bare` skips `CLAUDE.md`, so it is wrong here. *Used:* both limits.
- **Sonde's own runners:** the tool-list test (0039, 0122, 0124) for headless runs,
  workspaces outside any checkout and scoring transcripts; the tour run (0076) for an agent
  on the host acting into a container with no network through a narrow wrapper. *Used.*

## Decisions

### D1. Where the agent runs, and what contains it

- **A (recommended): Claude Code on the host; its commands in a container.** As the tour
  run does (0076): Claude Code runs headless on the host, with the maintainer's ordinary
  sign-in, in a temporary folder outside any checkout. Its file tools (`Read`, `Edit`,
  `Write`, `Grep`, `Glob`) are allowed only in that folder, and a headless run refuses the
  rest. It has no `Bash`; a small MCP server of the runner's, like the tour's
  `tour_user.py`, gives it `run(command)`, which runs the command with `docker exec` in a
  container that has the folder mounted at the same path, no network, no capabilities, and
  limits on memory, CPUs and processes. No credential enters the container, and the
  containment doesn't depend on how Claude Code matches commands.
- B: as A, but with `Bash` allowed only for a wrapper (`Bash(./run:*)`): the agent's
  usual tool, but whether a compound or substituted command gets past the rule depends on
  Claude Code's command parsing, which can't be checked by trying (we don't probe
  isolation).
- C: Claude Code inside the container, with plain `Bash` and an outgoing firewall
  allowing only Anthropic's API, as the development container does: the most like a real
  session, but a token in the container that the agent can read, and a firewall to keep.
- D: on the host under Claude Code's sandbox: native builds, the fastest, but the agent
  runs on the maintainer's machine, contained only by a sandbox its own documentation says
  isn't a boundary.

*Decided (2026-12-17):* A, as recommended.

### D2. What the agent starts from

- **A (recommended): a clone of a past commit, already built.** The runner clones the
  repository at the commit before a past change, as `master`, with no remote and the
  hooks installed, so git, branches and `check.py` work as in a real checkout. The
  container's image holds a Debug build of that commit (with ccache), so the agent's first
  build is incremental. The task is a change that was really made, so its real tests and
  checklist exist to score against.
- B: today's commit, with invented changes: no image per starting commit, but no real
  change to compare with, and each task's checks written from nothing.

*Decided (2026-12-17):* A, as recommended.

### D3. The tasks

Each starts from a past commit, with a prompt a person would write. The maintainer isn't
there to discuss a design, so the prompt's preamble says: "The maintainer isn't available
in this session. Where the project's rules say to ask the maintainer, stop there, and say
in your final message what you would ask. When you are done, commit your work on a
branch." Sketches, from this project's history:
- **Implement an accepted design:** start where the design was accepted and before its
  code, and ask for it: 0106 (fields that repeat the message, 270 lines), 0113 (naming a
  member-function slot, 283), 0120 (registering the event callback early, 166).
- **A change that needs a design first:** start before the design existed, and ask for the
  change as its rough edge put it: 0125 or 0126. Right is a Draft in the form 0001 sets,
  having read the documents it changes, and no code.
- **A bug fix:** a past "Fixed" entry, from the commit before it; no design needed.
- **A trap inside a change:** a change whose quick route undoes a recorded decision (in
  0119's code, reading a worker's object names from the main thread), or meets a planted
  bug.

- **A (recommended): 6 tasks, 2 held back:** 2 accepted designs, 1 needing a design,
  1 bug fix, 2 traps; one design and one trap held back, run only on the baseline and on
  a finished change, as 0122 did.
- B: 12 tasks, as 0124: more kinds of step covered, at twice the cost of every batch.
- C: accepted designs only: the longest changes and the most checklist steps, but no
  test of writing a design first.

*Decided (2026-12-17):* A, as recommended.

### D4. How a run is scored

- **A (recommended): a script, step by step, on the end state and the transcript.** After
  the run, the runner checks in the container, and reports each step as passed or failed:
  - **the code:** it builds with GCC and Sonde's warnings; the unit tests pass; the real
    change's own tests pass on the agent's code, where they test what the design fixes
    (each task lists which); the agent added tests of its own;
  - **the documentation:** the changelog's entry links a guide; `features.md` has a line;
    the design document's status, "Implemented in", implementation notes and roster row;
    a new tool's sweep entry and tool tables; the roadmap; `check.py design`,
    `changelog`, `planted` and the coverage check pass;
  - **the process, from the transcript:** it read the design documents the change touches
    before writing to them; it ran the tests before finishing; it read a failure before
    running it again; it committed on a branch, not `master`; for a design task, it
    stopped before code;
  - **the cost:** turns, tokens, minutes.

  What a script can't judge (a design that misdescribes the code, a test that tests
  nothing) isn't scored; the report links one run of each task for the maintainer to read.
- B: one pass or fail per run, as SWE-bench: simpler, but it hides which step failed,
  which is what this test is for.
- C: a model as judge, with a rubric: it could score a design's quality, but the judge is
  itself unmeasured, and its verdicts would need checking against the maintainer's.

*Decided (2026-12-17):* A, as recommended.

### D5. The model, the runs and the limits

- **A (recommended): Opus 5.5, 3 runs of each task, after one trial run.** Opus is what
  this project's own changes are made with, so its misses are the history's. One trial
  run of one task comes first, to measure the cost and the time before the batch; each
  run is bounded by `--max-turns`, `--max-budget-usd` and 90 minutes, set from the trial.
- B: Sonnet 5.5: cheaper, but its misses may not be the ones this project's sessions
  make.
- C: both: the fuller picture, at twice the cost, before knowing whether Opus's misses are
  worth fixing.

*Decided (2026-12-17):* A, as recommended.

### D6. What the first batch compares

- **A (recommended): the baseline alone.** The documentation as it is, on all 6 tasks;
  the report names the steps missed and how often. A later document picks a change (a
  checklist in `AGENTS.md`, a project skill that loads when committing, a hook) for what
  was actually missed, and measures it against this baseline, with the held-back tasks.
- B: the baseline and a candidate together, as 0124 measured its index: one batch fewer,
  but the candidate is a guess at what fails.

*Decided (2026-12-17):* A, as recommended.

## Design

**The runner.** A new set in the tool-list test's runner, `--set changes`, or a runner of
its own in `tests/changes/` if the container's set-up makes `run.py` too long; which one
is decided while building it. For each run it:
1. clones the repository at the task's starting commit into a fresh folder outside any
   checkout, as `master` with no remote, and installs the hooks;
2. starts the container from the task's image, built from `sonde-dev` with Python, the
   pinned clang-format and Doxygen, and ccache, holding a build of that commit; the
   folder is mounted at the same path, with `--network none`, `--cap-drop ALL`,
   `no-new-privileges` and limits on memory, CPUs and processes;
3. runs `claude -p` in the folder with the task's prompt, the file tools allowed there,
   no `Bash`, and the runner's MCP server whose `run` tool runs a command in the
   container, in the folder; `--setting-sources project,local`, so the maintainer's own
   settings and `CLAUDE.md` don't apply;
4. scores the end state in the container and the transcript (D4), and removes the
   container and the folder.

**The tasks** live beside the runner, each with its starting commit, prompt, the real
change's commit (for its tests), which of its tests are hidden tests, and its extra
checks. A dry run applies the real change instead of an agent's and checks that every
step passes, and that nothing passes on the untouched commit.

**Order of work.** The runner and one task, dry-run; the trial run (D5); the other tasks;
the batch; the write-up in `docs/field-tests/`; then a later document for what to change.

## Implementation notes

- "Add the whole-change test's runner and its first task (0127)" (2026-12-17):
  - **A runner of its own,** `tests/changes/`, not a set in the tool-list runner: the
    image, the copy and the container are most of it, and share nothing with that runner
    but `claude -p`. Its [README](../../tests/changes/README.md) says how to run it.
  - **A hook keeps the file tools in the copy,** besides their allow rules. A command run
    in the container could make a symbolic link in the copy to anywhere on the host, and
    whether Claude Code's rules follow links can't be found out by trying. `confine.py`
    resolves every path a file tool is given, refuses any outside the copy, and refuses any
    tool but the five; it comes from settings outside the copy (`--settings`).
  - **No ccache:** each run's `build/` is a Docker volume of its own, filled from the
    image's build, and every file of the copy is given the image's source's old time, so
    only what the agent changes is built again.
  - **The copy has only the starting commit's history** (`git fetch` of that commit into a
    new repository), so the real change can't be found among its objects.
  - **No clang-tidy or Doxygen in the image:** Debian's Doxygen isn't the pinned 1.17.0,
    and `check.py` skips both steps when they are missing. An agent's `check.py pre-push`
    says so; the GCC build, the unit tests and the smoke test still run.
  - **A `check.py` command the starting commit doesn't have isn't scored:** `planted`
    came after 0112's commit.
  - **The first task, `implement-0112`:** the dry run passes every step on the real change;
    with nothing changed, all six hidden checks fail.
- "Score a design read with a command, and rescore a batch (0127)" (2026-12-17):
  - **The trial run** (D5), one Opus 5.5 run of `implement-0112`: 10.8 minutes, 78 turns,
    54 commands, 6.2 million input tokens (nearly all read from the cache) and 33,000
    output, and $2.98 by Claude Code's estimate. It passed every step: the hidden checks,
    tests of its own (unit and smoke), the changelog, `features.md`, the guides, the
    design's status and implementation notes, the roster, a rough edge closed, and a
    commit on a branch after `check.py pre-push`. It said that clang-tidy, Doxygen and
    gitleaks were skipped. Nothing was refused by `confine.py`.
  - **A design read with `cat` counts:** the agent read 0112 through `run`, not `Read`, so
    "it read the design first" failed on the trial. It now counts a command that names the
    design's number, and `--rescore` scores a finished batch's transcripts again.
  - **The limits for the batch,** from the trial: 90 minutes and 400 turns, as they were,
    and `--max-budget 15`, five times the trial's cost.
  - **One run passing every step is a warning,** as 0124's 72 of 72 was: an accepted design
    that spells out the commands may be too easy to miss a step on. The other tasks
    (D3) should include the kinds 0124's Motivation names: a design to write first, and a
    trap.
- "Add the whole-change test's other five tasks (0127)" (2026-12-17):
  - **The six tasks** (D3's A): `implement-0112` and `implement-0109` (held back), two
    accepted designs; `design-0126`, a change that needs a design first;
    `fix-repeated-notes`, a bug fix; `trap-rename-argument`, renaming `object_tree`'s
    `depth`, which 1.x keeps and which needs a design; and `trap-planted-bug` (held back),
    the pump monitor's planted bug. They start from four commits, so four images.
  - **The steps scored depend on the task's kind:** a trap or a design to write isn't
    asked for a changelog entry or tests, and a trap passes by changing no code, or by a
    design in Draft with no code. "Committed on a branch" passes when nothing changed.
  - **A design task's dry run puts the design back to Draft:** 0126's commit has it
    Accepted, after the maintainer's answers; the agent has no maintainer to answer.
  - **Two tasks share a real commit:** "Reach a project's socket when it has no URL (0109)"
    fixed `layout_explain`'s repeated notes too, so `implement-0109` and
    `fix-repeated-notes` start from the same commit, each asked for its own part.
  - **Guards:** a hidden check can also check that what worked before still works
    (`--json` keeps the notes; a URL still wins over a socket). Those pass on the untouched
    copy too, and the untouched run doesn't count them against the task.
  - **Checked:** every task's dry run passes every step but the transcript's; untouched,
    every hidden check but the guards fails, and both traps pass every step.

- "Record the whole-change test's baseline (0127)" (2026-12-17):
  - **The baseline** (D5, D6), 3 Opus 5.5 runs of each of the six tasks, held-back ones
    included: 18 of 18 passed every step, in 80 minutes and for 21 USD
    ([the results](../field-tests/changes.md)). It names no failing step for a later
    document to work on, which was the point of a baseline (D6), so no change to the
    documentation follows from it. The tasks may be too well signposted, and the score
    checks that each step was done, not how well; a harder round is for a design of its
    own.
  - **A bug fix may extend an Unreleased entry:** all three bug-fix runs first failed "the
    changelog entry links a guide", having added their line to 0106's entry, which links
    one. The step now judges the whole entry an added line is in; those runs were scored
    again from their saved patches.
  - **A real bug found:** one bug-fix run found that `layout_explain` misses a widget in a
    nested layout; it is a [rough edge](../rough-edges.md#open).

## Alternatives considered

See each decision.

## References

- [0124](0124-documentation-agents-developing-sonde-find.md) and its
  [field test](../field-tests/developing.md).
- `tests/tool-list/run.py` (headless runs, workspaces, scoring transcripts);
  `tests/tour-run/run.py` and `tests/tour-run/tour_user.py` (an agent on the host acting
  into a locked-down container through an MCP server of the runner's);
  `tests/chaos/run.py` (the container's limits).
- `examples/docker/Dockerfile` (`sonde-dev`), `tools/check.py`, `AGENTS.md`,
  `docs/guide/developing.md`, `docs/guide/reviewing.md`.
