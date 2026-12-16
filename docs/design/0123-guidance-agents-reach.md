# 0123: Guidance that reaches agents using Sonde

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Give the sonde skill reference files copied from the guides (0123)" (2026-12-16) |
| **Created** | 2026-12-16 |
| **Updated** | 2026-12-16 |
| **Related** | [0122](0122-guidance-agents-find.md) (the measure and the baseline), [0088](0088-a-skill-for-checking-work.md) (the `sonde` skill), [0096](0096-guidance-that-reaches-the-agent.md) (guidance that reaches the agent), [0054](0054-every-feature-in-a-guide.md) and [0056](0056-a-website-for-people-and-agents.md) (`llms.txt` and `llms-full.txt`) |

## Summary

Design 0122's baseline found that agents using Sonde load the `sonde` skill every time
and use what it says, but almost never open a guide, even one in their own folder:
nothing points them there. This document decides where the guidance an agent needs
beyond the skill should live, what goes in it, what moves up within the skill, and what
becomes of `llms-full.txt`, each to be measured against the baseline by 0122's rule.

## Motivation

From [the baseline](../field-tests/guidance.md) (Haiku 5.5, 3 runs of 12 tasks):

- Every task answered in the skill passed every run. The skill is read, and followed.
- 6 of 36 runs opened a guide, each time because a search of the folder happened to hit
  it. `native-dialogs`, whose answer is only in `tools.md`, failed every run.
- 33 reads were refused: agents searched for Sonde's source, not its guides. In a user's
  project they would search the project's code, where Sonde's guides aren't at all.
- `other-checkout` passed 1 run in 3: the rule to stop on another checkout's copy is in
  the skill, under "Whose copy it is", below the steps an agent follows first.

What an agent using Sonde has today: the tool list and the server's instructions, the
skill (`SKILL.md`, 1,425 words, copied whole into the project's `.claude/skills/sonde/`
or installed from the plugin), and the agent template in `CLAUDE.md`. The guides are on
the website and in Sonde's checkout; the skill links only `feedback.md`.
`llms-full.txt` (0054) is the user guides in one file, about 53,000 words, linked from
`for-agents.md` for an agent that can fetch only one page.

## Prior art

### The MCP specification

- **[SEP-2640, Skills](https://github.com/modelcontextprotocol/ext-skills/blob/main/specification/beta/skills.mdx):**
  serves a skill's files as resources, and resolves a skill's relative references
  (`references/GUIDE.md`) against its root. Verdict: *watched*, as in 0122 (no support in
  the clients Sonde is tested with, checked 2026-12-16); a skill with reference files, as
  D1 recommends, carries over to it unchanged.
- **`instructions`:** a paragraph per profile, read once. Verdict: *not suitable* for more
  than a pointer; 0096 found it often doesn't reach the model.

### Other prior art

- **[Agent Skills](https://agentskills.io/specification):** name and description are
  loaded at startup, the body "when the skill is activated", and files in `references/`
  "only when required"; SKILL.md "under 500 lines" and "< 5000 tokens" recommended;
  references "focused", by "relative paths from the skill root", "one level deep".
  Verdict: *used* (D1, D2).
- **[llms.txt](https://llmstxt.org/) (v2.1, 2024-09-03):** a small index of links to
  Markdown pages, which agents "view or search", then "follow the relevant links". It
  doesn't define `llms-full.txt`, which is a convention from elsewhere. Verdict: Sonde's
  `llms.txt` stays as it is; `llms-full.txt` is measured (D4).

## Decisions

### D1. Where the guidance beyond the skill lives

- **A (recommended): reference files in the skill's own folder,** `references/*.md`, each
  named in `SKILL.md` with a line on when to read it. Both ways of installing the skill
  copy the folder whole, so they arrive with no new step, at the version of Sonde the
  project builds, and work offline; `tests/check_skill.py` already keeps the plugin's
  copy the same as the template's, files included. It is the layout Agent Skills
  describes, and the MCP Skills extension would serve it unchanged.
- B: links from the skill to the website's pages. Nothing to ship, but an agent needs web
  access, the pages follow `master` rather than the Sonde being built, and 0122's agents
  didn't follow pointers they weren't sure of.
- C: grow `SKILL.md`. Read every time, so certain to reach the agent, but every task pays
  for it, and at about 1,900 tokens it is already over a third of the way to the
  recommended 5,000.

*Decided (2026-12-16):* A, as recommended.

### D2. What the reference files hold

The candidates are the parts of the guides an agent using Sonde needs while working, not
the parts for the person adding Sonde to the build: in `tools.md` (17,170 words) the
sections on object specs, coordinates, tables, waiting, what changed, input and focus,
native dialogs and taking turns with the user; in `reference.md` troubleshooting and
limitations; in `agent-loop.md` what a session looks like, several checkouts and what
goes wrong; in `repro-scripts.md` `sonde run` and `sonde record`; in `qml-windows.md`
templates and trust.

- **A (recommended): sections of the guides, copied by a script.** A list in the
  script names, for each reference file, the guide sections it takes by heading, and a
  line on when to read it; the script writes `references/*.md` into the skill's folder
  (both copies), and `tools/check.py` fails when they differ from what it would write.
  One source for every fact, as `llms-full.txt` is made from the guides; the guides stay
  written for people, and an agent reads the same words.
- B: short digests written for agents. Shorter, and shaped for the task, but a second
  copy of each fact, which drifts from the guide, and a check can only see that a file
  exists, not that it still says what the guide says.
- C: whole guides copied. Nothing to choose, but `tools.md` alone is 17,000 words; an
  agent that opens it for one fact pays for all of it, against Agent Skills' "keep
  individual reference files focused".

*Decided (2026-12-16):* A, as recommended.

### D3. What moves up within the skill

The skill starts with how to run the application, then how to check a change; three
rules that decide whether an agent should act at all come after them, under "When to use
the running application" and "Whose copy it is": stop if `app_info`'s executable isn't
this checkout's; on the user's own running copy, look but don't click until they say so;
use the debugger for a crash. The baseline's `other-checkout` agents followed the steps
and never reached the first rule.

- **A (recommended): a short "Before you act" at the top,** with those three rules, one
  line each, and below it the list of reference files (D1), each with when to read it.
  The sections they came from keep their detail; the rest of the skill keeps its order.
  The skill grows by a few lines.
- B: only the list of reference files, at the top; the rules stay where they are. A
  smaller change, which would show what the reference files alone do, but leaves the
  trap the baseline found.
- C: rewrite the skill around what an agent does first. Possibly better, but too large a
  change to tell from its result which part helped, and the skill's every task passed
  the baseline as it is.

D1 to D3 change the guidance together, so one comparison can't say which of them made a
difference; D5 decides whether that is worth separate runs.

*Decided (2026-12-16):* A, as recommended.

### D4. What becomes of `llms-full.txt`

`llms-full.txt` (0054) is the user guides in one file, most needed first, for an agent
that can fetch only one page; `for-agents.md` links it. Nothing has measured whether it
helps. At about 53,000 words, an agent can't read it whole in one go; it searches it,
as 0122's agents searched the folder. [How Sonde is made](../guide/how-sonde-is-made.md)
says an idea stays because a test showed it helps.

- **A (recommended): measure it, and keep it only if it earns its place.** A version of
  the test, **F**, gives the agent the skill and `llms-full.txt` in its folder, in place
  of the guides' copy, and runs the 12 tasks beside the new guidance (the skill with its
  reference files). If F passes no task more often than the new guidance and reads more
  words to do it, `for-agents.md` stops pointing agents to it, and the website keeps it
  only as long as something outside Sonde is known to use it; if it does better on some
  task, that says what the reference files lack.
- B: drop it now. The baseline suggests agents don't find what they aren't pointed to,
  but it never gave them this file, so dropping it now is a guess.
- C: keep it unmeasured. Cheapest, and against the rule above.

*Decided (2026-12-16):* A, as recommended.

### D5. How the change is measured

0122's rule holds: the change is compared with the current guidance on the same model in
the same batch of runs, 3 runs of each task, Haiku first, then Sonnet. What is open is
the set-up and the arms. The baseline's version G put a copy of the guides in the
agent's folder, which no user's agent has; a user's agent has the skill's folder and
nothing more.

- **A (recommended): a set-up like a user's, three arms, and one task replaced first.**
  - **Version K:** the skill's whole folder, the template's `CLAUDE.md`, and `Read`,
    `Grep` and `Glob` for the skill's folder; no copy of the guides.
  - **The arms:** the current guidance on K (the skill alone, as users have it today);
    the new guidance on K (the skill with "Before you act" and its reference files);
    and F (D4): the current skill and `llms-full.txt`.
  - **First,** `offscreen-cursor`, which the baseline showed can be answered without the
    guidance, is replaced by another held-back task whose answer is only in a guide.
  - **While the change is made,** the 8 tuning tasks run on the new guidance alone, as
    often as needed; then the three arms run all 12 tasks in one batch on Haiku (108
    runs), and the current and new guidance on Sonnet (72 runs).
  - **No separate arm for each decision:** if the result is clear, which part helped
    matters less than that the whole did; if it is mixed, an arm with only "Before you
    act" is the next run.
- B: the same, with two more arms from the start, the reference files alone (D1, D2) and
  "Before you act" alone (D3): says which part helped, for 72 more runs on Haiku.
- C: compare with the baseline already recorded instead of running the current guidance
  again. A third cheaper, but breaks 0122's rule: the model and the client may have
  changed since, and the baseline's set-up (G) isn't a user's.

*Decided (2026-12-16):* A, as recommended.

## Design

**The skill's folder.** `templates/skills/sonde/` keeps `SKILL.md` and gains
`references/`, one Markdown file per subject, each a few guide sections long. The
plugin's copy in `plugins/sonde/skills/sonde/` is the same, as `tests/check_skill.py`
already requires. Both ways of installing the skill copy the folder whole, so nothing
changes for users but what they get.

**The reference files** are written by a script from a list: for each file, its name, a
line on when to read it, and the guide sections it takes, by file and heading. The script
copies each section's text, turns its links to other guides into links to the website at
the skill's version, and writes the file into both copies of the skill.
`tools/check.py` runs it in a mode that writes nothing and fails when a file differs from
what it would write, so a guide edit that isn't carried over fails the pre-commit check.
The first list is drawn from the sections named in D2 and from the baseline's tasks; the
tuning runs decide what stays.

**`SKILL.md`** starts with "Before you act": stop if `app_info`'s executable isn't this
checkout's; on the user's running copy, look but don't click until they say so; use the
debugger for a crash. Then the reference files, one line each, saying when to read them.
The rest keeps its order and its detail. The `sonde-version` in the skill's metadata
changes with each release, as now.

**`llms-full.txt`** is left as it is until the comparison (D4) is run. If it does no
better than the new guidance, `for-agents.md` stops pointing agents to it; whether the
website keeps it is then a separate question.

**Measuring.** The tool-list test gains version K (the skill's folder and the template's
`CLAUDE.md`, file tools for the skill's folder, no copy of the guides) and version F (the
current skill and `llms-full.txt`). `offscreen-cursor` is replaced first by a held-back
task whose answer is only in a guide. The change is tuned on the 8 tuning tasks with K,
then measured in one batch on Haiku (current K, new K, F; 108 runs) and on Sonnet
(current K, new K; 72 runs), and written up in
[docs/field-tests/guidance.md](../field-tests/guidance.md) beside the baseline.

**Order of work.** The new task and versions K and F; the script and its check, with the
first list; "Before you act"; tuning; the measured runs and the write-up; then what D4's
result says about `llms-full.txt`.

## Alternatives considered

See each decision.

## Implementation notes

- "Add the user's set-up and llms-full.txt to the guidance test (0123)" (2026-12-16):
  - `activate-inside-qt` replaces `offscreen-cursor`. Its answer,
    `SONDE_ACTIVATE_INSIDE_QT=0`, is in `tools.md` and `reference.md` only: not in the
    skill, the tool list or the instructions, and not guessable. Its prompt describes
    the symptom (a focus handler that runs on each keyboard call), not the variable.
  - F's `CLAUDE.md` has one line more than K's, naming `llms-full.txt`. Without it, F
    would measure whether agents find a file no one mentions, which the baseline already
    answered (they don't); with it, F is pointed to its guidance as the new skill points
    to its reference files, so the two are compared on what they hold.
  - The sentence check (0122) also looks in the skill's `references/`.
- "Give the sonde skill reference files copied from the guides (0123)" (2026-12-16):
  - Nine reference files, 545 to 3,558 words each, 21,600 in all: driving, finding,
    changes, layout, qml, events, connecting, troubleshooting and repro-scripts. A
    section may be a `###` heading too, as `bridge-hold`'s answer is in agent-loop.md's
    "3. Choose how the agent connects"; `""` takes the part of a guide before its first
    section.
  - Links to a section that a reference file holds stay within the references; others
    go to the repository at the tag of `metadata.sonde-version`, not the website, which
    follows `master`.
  - The check also compares each file's "when" line with its line in `SKILL.md`, so the
    list and the skill can't drift apart.
  - The skill grew from 1,425 words to 1,727, more than "a few lines": "Before you act"
    is three lines, and the list of nine files with when to read each is the rest.
- "Record the measured guidance runs (0123)" (2026-12-16):
  - [The results](../field-tests/guidance.md#the-change-measured-design-0123): on Haiku,
    the current skill passed 19 of 36, the new skill 33 and F 33; on Sonnet, 22 and 34.
    The guide tasks went from 0 of 24 to 24 of 24 across both models. Tuning changed
    nothing; the new skill passed 22 of 24 tuning runs on its first measured try.
  - D5's fallback, an arm with only "Before you act", wasn't needed: the result isn't
    mixed. "Before you act" alone didn't move `other-checkout` (2/3 on Haiku with either
    skill).
  - D4's rule keeps `llms-full.txt`: F passed as many tasks as the new skill and read
    fewer words to do it. `for-agents.md` keeps pointing agents to it. It did as well only
    because `CLAUDE.md` named it; the reference files reach an agent with the skill and
    need no such line.
  - Four failures were the checks', not the agents' (two `second-source`, one
    `users-copy`, one `real-device`); they are left as scored, and the checks are to be
    loosened before the next run.
- "Loosen two of the guidance test's checks" (2026-12-16):
  - Of the four failures put down to the checks above, `users-copy` on Sonnet wasn't one:
    it didn't find out what the button does, which the check rightly asks for.
  - `second-source` now takes any `model_read`, as parts-bin's only models are the
    inventory, its filter and the table; `real-device` takes "real trackpad". Scored
    again from the saved answers, which flips one more `second-source` run, on the
    current skill: Haiku 20, 34 and 34 of 36; Sonnet 22 and 35.

## References

- [docs/field-tests/guidance.md](../field-tests/guidance.md) (the baseline).
- `templates/skills/sonde/SKILL.md`, `plugins/sonde/skills/sonde/`,
  `tests/check_skill.py`; `tools/site.py` (`llms.txt`, `llms-full.txt`).
