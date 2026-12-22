# 0148: Design statuses that stay true

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-22 |
| **Updated** | 2026-12-22 |
| **Implemented in** | "Write the design roster from the documents, and keep Accepted designs on the roadmap (0148)" (2026-12-22) |
| **Updates** | [0001](0001-design-documents.md) (how the roster is kept), [0104](0104-adopting-the-project-workflow.md) (its design check, and the roadmap's enforcement) |
| **Related** | [0097](0097-faster-checks.md) (what runs when), [0054](0054-every-feature-in-a-guide.md) (a check that a guide says what it must) |

## Summary

On 2026-12-22 the maintainer read the design roster and asked what blocked the designs
that were only "Accepted". Of ten, five were finished, and the other five had work left
that was on no list. The checks had passed all along. This document adds one new
check, that every Accepted design is on the roadmap, and has the roster's rows copied
from the documents instead of written by hand. It also names two checks not to add,
because they would not have helped.

## Motivation

`check.py design` compares two hand-written things with each other: a document's status
and its row in the [roster](README.md), by their first word. When both say "Accepted" and
both are wrong, it passes.

This is the fourth repair of the same kind, and each earlier one added a check for just
what had been found:

| Repair | What had gone wrong | The check it added |
|---|---|---|
| "Make the design documents consistent for their check (0104)" (2026-12-13) | 49 problems: missing rows, missing links back, a status that isn't one | form, links, roster row |
| "Say that 0096 to 0101 were released in 1.16.0" (2026-12-13), and one like it | "unreleased" after the release | later: a release with "unreleased" left |
| "Date the roster's implemented designs, and check that it does" (2026-12-15) | dates missing from the roster | the date column |
| "Correct five designs' statuses, and put the unfinished ones on the roadmap" (2026-12-22) | finished designs still Accepted; open phases on no list | none yet |

What was wrong this time, on `master` just before the repair ("Store a char in the crash
test, not an int made of one", 2026-12-22):

| Design | Its status | The truth |
|---|---|---|
| 0090, 0091, 0092 | "Accepted; implemented" | finished on 2026-12-10 |
| 0089 | "Accepted; phase 1 implemented" | phase 2 had nothing to do |
| 0122 | "Accepted; the tasks, the harness and the baseline done" | finished on 2026-12-16 |
| 0016, 0073, 0075, 0076, 0088 | Accepted, some with phases done | a phase left, on no list |

The roster had an error of its own: 0122's row said "the runner and its six tasks built",
which is 0127's status, written in the wrong row.

Goals: a finished design can't stay Accepted unnoticed; what is left of an unfinished one
is where the plan is; nobody writes the same status twice.

Non-goals: deciding by program whether a design is finished; checking that the roadmap's
order or wording is current.

## Prior art

### The MCP specification

Not applicable: this is about how Sonde is developed, not a feature of the server.

### Other prior art

Read on 2026-12-22:

- **Python's PEPs.** [PEP 0](https://github.com/python/peps/tree/main/pep_sphinx_extensions/pep_zero_generator),
  the index, is generated from the documents' headers, and
  [check-peps.py](https://github.com/python/peps/blob/main/check-peps.py) checks the
  headers' form. Neither checks that a status is true. *Used:* the index comes from the
  headers (D2).
- **Rust's RFCs.** Every accepted RFC has a
  [tracking issue](https://github.com/rust-lang/rfcs#readme) for its implementation, so
  what is accepted but not built is always on a list. *Used:* the idea, with the roadmap
  as the list (D1).
- **Kubernetes' KEPs.** [Metadata in a file of its
  own](https://github.com/kubernetes/enhancements/blob/master/keps/NNNN-kep-template/kep.yaml),
  with a status, a stage and a milestone. *Not suitable:* made for releases planned by
  many teams; Sonde would have a third place to keep true.
- **[adr-tools](https://github.com/npryce/adr-tools)** and
  **[Log4brains](https://github.com/thomvaill/log4brains).** Tools that create records and
  show them; from their READMEs, neither checks a status. *Not suitable.*

## Decisions

### D1. What catches a finished design that still says Accepted

A program can't tell whether a design is finished. It can make the author say what is
left.

- **A (recommended): every Accepted design is linked from `docs/roadmap.md`.** The check
  fails otherwise, and says what to do: "0090 is Accepted, but the roadmap doesn't
  mention it: add what is left of it there, or, if nothing is left, set its status to
  Implemented". Replayed on `master` as it was at the end of each day since the roadmap
  exists (2026-12-13), it names 0090, 0091, 0092 and 0089 on the first day and 0122 on
  the day after it was finished, together with the five whose phases were on no list. It
  names nothing that was right. It runs at pre-push and in CI's lint job, not at
  pre-commit: an accepted design is committed on its own, before its code. A branch
  pushed with a design still Accepted needs a roadmap entry, which `AGENTS.md` already
  asks for when work starts.
- B: a "Left" row in the header of each Accepted design, saying what is left. It would
  also make the author say it, but in the document, where nobody looks for the plan, so
  the five open phases would still be on no list.
- C: refuse certain wordings, such as "Accepted; implemented". It catches three of the
  ten.

What A can't catch: a roadmap entry that stays after its design is finished. The entry is
at least in the file the maintainer reads to choose the next work.

*Decided (2026-12-22):* A, as recommended.

### D2. Who writes the roster's status

- **A (recommended): the script does.** `check.py roster --fix` writes each row's title,
  status and date from its document, and `check.py design` refuses a row that differs. The
  status is the header's in full, so the roster says "Accepted; phases 1 and 2
  implemented" where it now says "Accepted". It replaces `roster-dates --fix`, which does
  this for the date alone. The file stays in the repository, since GitHub shows it.
  Today 39 of the 147 statuses differ, most by a "(released in 1.17.0)".
- B: as A, but only the status's first word. A shorter table, but it hides which phases
  are done, which is what the maintainer was looking for.
- C: as now: written by hand, the first word checked.

*Decided (2026-12-22):* A, as recommended.

### D3. The two other checks on the roadmap's list

- **A (recommended): neither, and a line in the review checklist for the second.**
  - *A commit that names a design and leaves its document alone.* Replayed over
    `master`'s 630 commits: 79 change code and name an Accepted design in their subject,
    and 5 of those don't touch its document. Three are merges and none left a status
    wrong. The five finished designs' documents were all changed by their commits; the
    status was edited and still wrong.
  - *A guide that calls something missing after a design added it.* Two lines did, about
    resource templates (0111). Finding such a sentence by program means matching prose:
    of the 5 lines in the guides with "not implemented" or "not yet", 1 was one of the
    two, and the other used neither phrase.
    The reviewer's checklist asks instead: "a guide that said this was missing no longer
    does".
- B: the first as a warning that doesn't stop the push. Warnings in a passing check
  aren't read.
- C: both as checks.

*Decided (2026-12-22):* A, as recommended.

### D4. Where the checks live

- **A (recommended): in the project-workflow plugin's `workflow_checks.py`, copied here.**
  Its scaffold has the same roster and roadmap, so every project it sets up can rot the
  same way. `check_design` gains the roadmap's path as an argument, and the roster's
  writer moves there from Sonde's `check.py`. It needs a change and a release in the
  plugin's repository first. The check for "unreleased" stays in Sonde's `check.py`,
  since it depends on Sonde's tags and changelog.
- B: in Sonde's `check.py`, moved to the plugin later. Quicker, but 0104 (D8) chose one
  copy of these checks, and "later" is how this kind of thing is lost.

*Decided (2026-12-22):* A, as recommended.

## Design

As decided:

- **`check.py design`** also fails when an Accepted design isn't linked from
  `docs/roadmap.md`, at pre-push and in CI's lint job, and when a roster row differs from
  its document, at pre-commit too.
- **`check.py roster --fix`** writes the rows. `roster-dates --fix` stays as another name
  for it.
- **The plugin** has both, in `workflow_checks.py`, and its version of 0001 and its
  `design-doc` skill say so.
- **0001** says that the roster's rows are written by the script, and that an Accepted
  design is on the roadmap until nothing is left. **`AGENTS.md`**'s "Say what changed"
  rule names the check. **`reviewing.md`** gains the line about guides.

Tests: the script's checks have none in Sonde today. The plugin's change comes with unit
tests, on a small tree with each mistake above in it.

## Implementation notes

- **The plugin's part** is "Write the roster from the documents, and keep Accepted designs
  on the roadmap" (2026-12-22) in its repository, version 0.3.0 of the plugin and of
  `workflow_checks.py`. Its tests set up a project and make each mistake in it.
- **The roadmap's check is a function of its own,** `check_roadmap()`, not an argument of
  `check_design()` as D4 says: the two run at different times, and the plugin's
  configuration names the times of each check separately. In Sonde, `check.py design`
  still runs both, and the pre-commit hook leaves the roadmap's out.
- **Every row is written whole,** so the check compares the whole row. The titles in the
  roster all matched already. 38 rows changed, not 39: 0122's was right by then.

## References

- [`tools/check.py`](../../tools/check.py): `design()`, `roster_dates()`,
  `released_but_unreleased()`, `pre_commit()`, `pre_push()`
- [`tools/workflow_checks.py`](../../tools/workflow_checks.py): `check_design()`
- [The roadmap](../roadmap.md), [reviewing.md](../guide/reviewing.md)
