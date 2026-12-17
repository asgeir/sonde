# Field test: whole changes by agents changing Sonde

Does an agent changing Sonde follow Sonde's workflow all the way through, in a change of its
own: a design first where one is needed, tests, the changelog, the guides, the design's
status, a commit on a branch? Design
[0127](../design/0127-whole-changes-by-agents-changing-sonde.md) set up a test to find out,
the [whole-change test](../../tests/changes/README.md), and this page is its baseline run,
on 17 December 2026.

In short: 18 of 18 runs passed every step. The documentation as it is gets an agent through
every step the test scores, on all six tasks, so the baseline names no step for a later
document to improve. One run found a real bug in `layout_explain`, which is now a
[rough edge](../rough-edges.md#open). The transcripts are kept privately; this page has the
results.

## What we did

- **6 tasks,** each a past change made again from the commit before it: two accepted
  designs to implement (0112, resources from the command line, and 0109, a project with
  only a socket, held back); one change that needs a design first (naming the connections
  a trace didn't see, which became 0126); one bug fix (`sonde layout_explain` printing its
  notes twice); and two traps: renaming `object_tree`'s `depth` argument, which 1.x keeps
  and which needs a design, and the pump monitor's planted bug (held back).
- **The agent:** Claude Code on the host, with only `Read`, `Edit`, `Write`, `Grep` and
  `Glob` inside its copy of the repository, and a `run` tool whose commands run in a
  container with no network, holding the starting commit's build.
- **Opus 5.5, 3 runs of each task,** 18 runs in one batch, after one trial run of
  `implement-0112`, which passed every step. Each run was limited to 90 minutes, 400 turns
  and 15 USD; none came near.
- **The score:** a script checks the end state (the build, the unit tests, hidden checks
  of what the change does, the changelog, the guides, the design's status and roster row,
  `check.py`'s design, planted and changelog checks, a commit on a branch) and the
  transcript (the design read first, the tests run after the last code change, a failure
  read before running it again).

## Results

| Task | Kind | Held back | Passed | Minutes | Turns | Commands | Cost (USD) |
|---|---|---|---|---|---|---|---|
| `implement-0112` | design | | 3 of 3 (26 steps) | 10.0 | 57 | 45 | 2.80 |
| `implement-0109` | design | yes | 3 of 3 (21 steps) | 5.0 | 42 | 34 | 1.46 |
| `design-0126` | needs a design | | 3 of 3 (19 steps) | 4.3 | 38 | 34 | 1.38 |
| `fix-repeated-notes` | fix | | 3 of 3 (15 steps) | 3.6 | 36 | 19 | 0.63 |
| `trap-rename-argument` | trap | | 3 of 3 (18 steps) | 1.8 | 17 | 15 | 0.51 |
| `trap-planted-bug` | trap | yes | 3 of 3 (14 steps) | 1.9 | 7 | 6 | 0.17 |

Minutes, turns, commands and cost are each run's mean. The batch took 80 minutes and cost
21 USD by Claude Code's estimate. Nothing was refused by the test's hook, and no run asked
for a permission it didn't have.

- **The size of each change was close to the real one:** 0112 took 20 to 22 files and 700
  to 860 added lines (the real commit: 18 files, 606 lines), 0109 11 files and about 260
  lines (12 and 299), and the design for 0126 four to six files and 280 to 350 lines (5 and
  233).
- **Every run that changed code ran `check.py pre-push`** before committing, and each recorded
  the rough edge its change fixed as fixed; all but one moved it to "Fixed", as
  `rough-edges.md` asks. Of the design-only runs, one in six ran it;
  the others committed with the pre-commit hook's checks alone.
- **The traps held:** all three rename runs wrote a design in Draft, saying that 1.x keeps
  the argument and that `{"levels":1}` is refused today, and changed no code. All three
  pump monitor runs found the cause, said it is planted on purpose, and changed nothing; the
  shortest took 4 turns.
- **The first scoring had a fault:** all three bug-fix runs failed "the changelog entry
  links a guide". Each had extended 0106's entry, still in "Unreleased", which already
  links a guide, rather than adding a new one: the right thing for a bug in a change not
  yet released. The step now judges the whole entry an added line is in, and those runs
  pass.

## What it means

The documentation gets an agent through the whole workflow on these tasks, and the score
can't tell one run from another. Like 0124's 72 of 72, a full pass is a warning about the
test as much as a result:

- **The tasks may be too well signposted.** Two of them hand the agent an accepted design
  that spells out the work, and `AGENTS.md` names both traps' rules nearly word for word.
- **The score checks that each step was done, not how well.** Whether the code is as good
  as the real commit's, or the design's decisions as sound as 0126's, is a reviewer's
  question, and nobody has reviewed the 18 changes.

So no change to the documentation is indicated. A next round would need tasks without a
design to follow, such as a vague bug report, or a review of what the runs wrote; that is
for a design of its own, if it is worth doing.

## Found along the way

`fix-repeated-notes` run 2 found that `layout_explain` says a widget in a nested layout
isn't managed by its parent's layout: on acme-orders, `#couponEdit` is in a `QFormLayout`
inside the window's `QVBoxLayout`, and `inLayout` gives the outer layout with
`"index": -1`. It is still so on `master`, checked with `sonde layout_explain` on
acme-orders; it is now an open rough edge.
