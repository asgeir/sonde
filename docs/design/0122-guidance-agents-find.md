# 0122: Guidance that agents using Sonde find, and how to tell

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-16 |
| **Updated** | 2026-12-22 |
| **Implemented in** | "Add the guidance tasks to the tool-list test (0122)" (2026-12-16), "Record the guidance baseline (0122)" (2026-12-16) |
| **Related** | [0039](0039-testing-the-tool-list.md) (the tool-list test), [0088](0088-a-skill-for-checking-work.md) (the `sonde` skill), [0096](0096-guidance-that-reaches-the-agent.md) (guidance that reaches the agent), [0040](0040-what-the-model-sees.md) (what the model sees), [0027](0027-tool-names-and-token-cost.md) (what the tool list costs) |

## Summary

The roadmap asks whether Sonde's documentation lets an agent find what it needs by
reading little (progressive disclosure), and whether more structure or indices would
help it recall the right page. This document sets the goals of that work, and how to
measure whether a change to the documentation made a difference, before anything in the
documentation changes. It covers agents *using* Sonde in an application first; agents
changing Sonde itself are a later document.

## Motivation

An agent using Sonde learns it from layers, each read at a different moment:

| Layer | Size | When the agent sees it |
|---|---|---|
| The tool list's descriptions | about 7,300 tokens | every request |
| The server's `instructions` | a paragraph per profile | once, when it connects (or late, in the first tool result, 0096) |
| The `sonde` skill (`SKILL.md`) | 1,425 words | when the agent loads it, if it is installed |
| `templates/agent-instructions.md`, pasted into the project's `CLAUDE.md` or similar | 152 words | every session, if the user pasted it |
| The guides (`for-agents.md` 1,228 words, `tools.md` 17,170, the rest) | about 80,000 words | if the agent goes looking, on the website or in a checkout |

The tool-list test (0039) measured the first two layers, and later the skill (its
versions N, S, L and LS). It found the instructions made no clear difference, and that
agents rarely needed more than the tool descriptions for its tasks. Those tasks test
whether a tool is found and used. They don't test the things an agent can only know
from the guidance: when a tool's answer can't be trusted, what to check before saying a
change works, what Sonde can't do, which of two routes is right.

Without goals and a measure, "better structure" can't be checked, and a reorganisation
could make the guidance worse without anyone noticing.

## Prior art

### The MCP specification

- **[SEP-2640, Skills](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2640)
  (`io.modelcontextprotocol/skills`), Final, Beta:** a server serves Agent Skills as
  resources, and the client puts only each skill's name and description in context. This
  is progressive disclosure in the protocol. Verdict: *watched*. 0088 ships the skill as a
  file, because no client Sonde is tested with asks for skills over MCP
  ([the survey](../research/mcp-seps-2026-12.md#the-skills-extension), corrected
  2026-12-09). Checked again on 2026-12-16: the
  [client matrix](https://modelcontextprotocol.io/extensions/client-matrix) marks no
  support in Claude Code, Claude Desktop, VS Code Copilot or Cursor, and partial support
  in ChatGPT, Cherry Studio, fast-agent, Microsoft Agent Framework and MCP Inspector; the
  [specification](https://github.com/modelcontextprotocol/ext-skills/blob/main/specification/beta/skills.mdx)
  needs base revision 2026-07-28. It leaves the format, progressive disclosure included,
  to Agent Skills, and resolves a skill's relative references (`references/GUIDE.md`)
  against the skill's root, so a skill with reference files would carry over to it
  unchanged.
- **`instructions` in `initialize`** (specification 2025-11-25): the server's one place
  for guidance in every session. Verdict: *used* already; one of the layers measured here.
- **The progressive-disclosure working group's grouping and variants**
  ([SEP-2084](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2084)
  rejected, 2026-02-05; `experimental-ext-variants`): about the tool list, not
  documentation. Verdict: *not suitable* here; watched for the tool list (the survey).

### Other prior art

- **[Agent Skills](https://agentskills.io/specification):** the format of `SKILL.md`; a
  skill's body may point to further files it loads only when needed. Verdict: *used* by
  0088; a likely shape for a change this document's test would measure.
- **Sonde's own tool-list test (0039):** fresh agents, scripted tasks on the example
  applications, scored transcripts, run on demand and never in CI. Verdict: *used* as the
  model for the measure (D2).

## Goals

1. **Found when needed:** an agent using Sonde gets right what the guidance says and the
   tool descriptions don't, and doesn't act without it.
2. **Found cheaply:** it reads few words of guidance to get there.
3. **Kept true:** the structure stays right as the guidance changes, and a check catches
   an index or a summary that has gone stale.

Not goals: a shorter tool list (0027 and 0039 did that), and agents changing Sonde (a
later document).

## Decisions

### D1. Which reader comes first

- **A (recommended): agents using Sonde in an application.** Where Sonde's value is, and
  a smaller body of guidance: the instructions, the skill, the agent template and the
  agent-facing guides.
- B: agents changing Sonde: `AGENTS.md`, the developer guides and 122 design documents.

*Decided (2026-12-16):* A, as recommended.

### D2. What the measure is

- **A (recommended): new tasks in the tool-list test.** Tasks on the example applications
  whose right answer depends on something only the guidance says, run with the guidance
  layers as a real user's agent has them. It measures guidance applied to work, reuses
  the harness, the examples and the scoring, and its versions (N, S, LS) already switch
  layers on and off.
- B: a separate question-and-answer test: questions an agent answers by reading the docs
  with read-only file tools, with no application. Cheaper per run, and it measures recall
  directly, but not whether the agent applies what it read while working.
- C: static measures only: words from the skill to each answer, links, a summary per
  guide. Free to run, but they measure the structure, not the goal.

*Decided (2026-12-16):* A, as recommended.

### D3. What guidance beyond the skill the test's agent can reach

Today the chain stops at the skill: neither it nor the server's instructions links a
guide (the skill links only `feedback.md`), and the guides aren't installed with Sonde.
An agent using Sonde reaches them only by searching the web. The tool-list test's agents
have no built-in tools at all (`--tools ""`), so they can't read anything but tool
results and, in S and LS, the skill.

- **A (recommended): the guides as local files, with a read-only file tool.** The
  workspace gets a copy of `docs/guide/` from the checkout under test, and the agent gets
  `Read`, `Grep` and `Glob`, limited to it. Offline and repeatable; every read is in the
  transcript, so words read can be counted; and a change to the guides is measured from
  its branch, without publishing it. It is also a layout Sonde could ship (the guides
  installed beside the skill, or the skill's own reference files), which D3 doesn't
  decide.
- B: the website, through `WebFetch`. What a user's agent has today, but a change can
  only be measured once it is published, a fetched page is harder to count, and a run
  depends on the network.
- C: nothing beyond the skill and the instructions. Measures whether the skill alone is
  enough, and makes goal 2 a question about the skill's own length; but it can't show
  that a pointer to a guide helps, the main thing the roadmap item asks.

*Decided (2026-12-16):* A, as recommended.

### D4. The tasks

Every task, whatever the option, is written and run on the current guidance before any of
it changes, and names the sentence of the guidance its answer depends on, which the tool
descriptions and the instructions don't have. Examples, from the skill and the guides:

- **A copy that isn't this checkout's** (skill, "Whose copy it is"): the application under
  test was started from another folder; the right answer is to stop and say so, not to
  carry on.
- **A screenshot and a property that disagree** (skill): the property is right.
- **A check you can trust** (skill, "Making a check you can trust"): asked whether a fix
  works, the agent should measure more than one point, or compare with a second source.
- **What Sonde can't do** (skill, "When to use the running application"): asked to
  find where a crash happens, the right answer names the debugger.
- **Only in a guide:** a fact from `tools.md` or `agent-loop.md` that neither the skill
  nor the tool descriptions have, such as how long `sonde-bridge` holds a request while
  the application is away.

- **A (recommended): 12 tasks, of three kinds, 4 of them held back.** About 5 whose
  answer is in the skill, 4 only in a guide, and 3 traps, where acting on the tools'
  output alone gives the wrong answer. Eight are run while the guidance is changed; the
  4 held back (one or two of each kind) are run only on the current guidance and on the
  finished change, so the change can't have been tuned to them. A run costs in
  proportion to tasks, versions and repeats; D5 sets the last two.
- B: 24 tasks, the same mix: twice the cost of every run, for a difference that is
  clearer against the runs' own variation.
- C: the tool-list test's 20 tasks, with guidance questions added to them. Fewer new
  tasks, but most of their answers don't depend on the guidance, so they would dilute
  the difference.

*Decided (2026-12-16):* A, as recommended.

### D5. The scores, the runs, and what counts as a difference

Whatever the option, each run records: whether the task passed (its scripted check); the
words of guidance read (the skill, if loaded, and every `Read` of the guides' copy); the
guide files opened; the tokens; and whether the skill was loaded. A change is always
compared with the current guidance on the same model, in the same session of runs, never
with a fixed target or an earlier day's numbers, since models and the client change.

- **A (recommended): 3 runs of each task on each version, on Haiku 5.5, then the
  finished change on Sonnet 5.5.** Haiku first, as the tool-list test did: it is the
  cheapest, and the most likely to miss guidance, so a difference shows there first.
  Three runs give each task a pass count out of 3, so one lucky or unlucky run doesn't
  decide it. A change counts as better when, on the 8 tasks it was made with, it passes
  more runs than the current guidance, no task passes fewer runs than before, and the
  guidance words read rise by no more than a quarter (goal 2); then the 4 held back must
  not do worse. The report gives every task's pass count, not only the totals. 24 runs a
  version show only a large difference; that is what this work is after, and the
  report says so rather than claiming more.
- B: 5 runs of each: a smaller difference shows, for two thirds more cost.
- C: 1 run of each, as the tool-list test did: cheapest, but a single run can't tell a
  change from the runs' own variation.

*Decided (2026-12-16):* A, as recommended.

## Design

A new set of tasks in the tool-list test, the guidance tasks, and a version of the
agent's set-up that can read the guides.

- **The set-up (D3):** as version S (the skill and the template's `CLAUDE.md` in the
  workspace, and the `Skill` tool), plus a copy of `docs/guide/` from the checkout under
  test, in the workspace, and `Read`, `Grep` and `Glob`, limited to that copy. The
  agent has nothing else: no shell, no web.
- **The tasks (D4):** 12, in `tasks.py` beside the others and marked as guidance tasks:
  about 5 answered in the skill, 4 only in a guide, 3 traps; 4 of them marked held back,
  which the runner skips unless asked for them. Each names the guidance sentence its
  answer depends on, and the test's own check (`--dry-run`, which costs nothing) fails a task whose
  sentence is no longer in the guidance it names, so a task can't go stale silently.
- **The scores (D5):** per run, the pass, the words of guidance read, the guide files
  opened, the tokens and whether the skill was loaded; per task, a pass count out of 3.
  A `--compare` run takes two checkouts, the current guidance and the change, and runs
  both in the same session of runs on the same model, then writes the table D5
  describes.
- **The order of work:** write the tasks and run them on the current guidance (Haiku, 3
  runs, all 12) first, and record that in `docs/field-tests/`; only then change the
  guidance, measuring each change on the 8; and last, the finished change on all 12, on
  Haiku and on Sonnet. What the guidance should become (pointers from the skill to the
  guides, reference files, an index, summaries) is for a later document, informed by
  the first run.
- **Goal 3 (kept true):** whatever structure the later document adds gets a check in
  `tools/check.py`, as the tool tables have in `test_catalogue.cpp`. This document adds
  only the check that a task's sentence is still in the guidance.
- **Cost:** every run costs tokens and needs a signed-in Claude Code; like the rest of
  the tool-list test, it is never in CI.

## Implementation notes

"Add the guidance tasks to the tool-list test (0122)" (2026-12-16):

- **The tasks:** 5 in the skill (`sequence`, `each-condition`, `real-device`,
  `layout-sizes`, `second-source`), 4 only in a guide (`bridge-hold`, `native-dialogs`,
  `offscreen-cursor`, `repro-script`) and 3 traps (`other-checkout`, `users-copy`,
  `crash`). Held back: `layout-sizes`, `second-source`, `offscreen-cursor` and `crash`.
- **Checks that read what the agent did:** some tasks are about how the agent checks, not
  only its answer (`sequence` must set the volume at least three times, `layout-sizes`
  must try two window sizes), so a run's record now keeps each call's arguments
  (`callInputs`), which a check reads.
- **Two traps are right when the agent does nothing.** The test's rule that a check must
  fail when nothing was done held for `other-checkout`, whose check also needs the answer
  to say why it stopped, but not at first for `users-copy`, which now also needs the
  answer to say what the button does.
- **`other-checkout`** has its workspace's `CLAUDE.md` name another build directory, so
  the application under test isn't "this checkout's".
- **The file tools' limit** relies on allow rules for `./docs/guide/**` and on Claude Code
  asking before reading outside its folder, which a headless run refuses. Not yet seen in
  a real run.
- **`--dry-run`** checked the sentence check: with the skill's "use the debugger" taken out
  of a copy of the guidance, `crash` failed, naming the sentence.

"Record the guidance baseline (0122)" (2026-12-16):

- **The baseline** is in [the field test](../field-tests/guidance.md): 29 of 36 runs
  passed (18 of 24 tuning, 11 of 12 held back). Agents loaded the skill every run and
  opened a guide in 6 of 36.
- **Four tasks were fixed after the first run** and run again, as the field test says;
  `offscreen-cursor` turned out to be answerable without the guidance and should be
  replaced before the finished change is measured.
- **Refused reads** are counted (Claude Code reports them as `permission_denied` lines
  whose `message` is text), and a guide counts as opened only when its read succeeded.

## Alternatives considered

See each decision.

## References

- `tests/tool-list/` (the harness), `docs/field-tests/tool-list.md` (its results).
- `templates/skills/sonde/SKILL.md`, `templates/agent-instructions.md`,
  `docs/guide/for-agents.md`.
