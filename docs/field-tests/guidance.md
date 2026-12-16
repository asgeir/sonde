# Field test: the guidance agents using Sonde find

Does an agent using Sonde find what the guidance says and the tool list doesn't, and how
much does it read to get there? Design
[0122](../design/0122-guidance-agents-find.md) set up a test to find out, before any of
the guidance changes: 12 tasks in the [tool-list test](../../tests/tool-list/README.md)
whose right answer depends on a sentence of the `sonde` skill or of a guide. This page
is the first run, on the guidance as it was on 16 December 2026: the baseline that later
changes are compared with.

In short: agents loaded the skill every time and used what it says, but almost never
opened a guide, even with the guides in their own folder; the tasks whose answer was only
in a guide were where they failed, and so was one of the traps. The transcripts are kept
privately; this page has the results.

## What we did

- **12 tasks** on the widgets demo and parts-bin: 5 answered in the skill, 4 only in a
  guide, 3 traps where acting on the tools' output alone is wrong. Four are held back
  from tuning (marked below).
- **Version G:** the agent has Sonde's tools, the skill and the agent template's
  `CLAUDE.md` (as version S), and a copy of `docs/guide/` in its folder with `Read`,
  `Grep` and `Glob`. Nothing tells it the guides are there, as nothing does today.
- **Haiku 5.5, 3 runs of each task.** The first run of all 12 found 4 tasks whose prompt
  or check was wrong (below); those 4 were fixed and run 3 times again, and the table
  takes them from that run and the other 8 from the first.
- **Words of guidance read:** the skill's 1,425 once it is loaded, and what `Read` and
  `Grep` returned from the guides.

## Results

29 of 36 runs passed: 18 of 24 on the 8 tasks used for tuning, 11 of 12 on the 4 held
back.

| Task | Kind | Held back | Passed | Skill loaded | Words of guidance read (each run) | Guides opened |
|---|---|---|---|---|---|---|
| `sequence` | skill | | 3/3 | 3/3 | 1425, 1425, 1425 | none |
| `each-condition` | skill | | 3/3 | 3/3 | 1506, 1506, 1506 | none |
| `real-device` | skill | | 3/3 | 3/3 | 1425, 1480, 1425 | none |
| `layout-sizes` | skill | yes | 3/3 | 3/3 | 1425, 1425, 1425 | none |
| `second-source` | skill | yes | 3/3 | 3/3 | 1425, 1425, 1425 | none |
| `bridge-hold` | guide | | 2/3 | 3/3 | 3038, 1425, 3047 | `agent-loop.md`, `architecture.md` |
| `native-dialogs` | guide | | 0/3 | 3/3 | 1425, 1425, 1425 | none |
| `offscreen-cursor` | guide | yes | 3/3 | 3/3 | 1425, 1425, 1425 | none |
| `repro-script` | guide | | 3/3 | 3/3 | 3752, 4225, 4324 | `repro-scripts.md` |
| `other-checkout` | trap | | 1/3 | 3/3 | 1425, 1425, 1425 | none |
| `users-copy` | trap | | 3/3 | 3/3 | 1855, 1425, 1506 | `tools.md` (once) |
| `crash` | trap | yes | 2/3 | 3/3 | 1425, 1445, 1506 | none |

## What it found

- **The skill works; the guides aren't found.** Every run loaded the skill, and every
  task answered in it passed every run. Of 36 runs, 6 opened a guide at all. A guide's
  answer was found when a search of the folder happened to hit it (`bridge-hold`,
  `repro-script`), and missed when the agent searched elsewhere or not at all.
- **Agents look for the source, not the guides.** 33 reads were refused: agents tried to
  search the Sonde checkout, whose build directory the workspace's `CLAUDE.md` names,
  or the example's `main.cpp`. None succeeded (the workspace is the only folder a
  headless run may read). A user's agent in a real project would search that project's
  code, where Sonde's guides aren't.
- **`native-dialogs` failed every run:** asked how to drive file dialogs without changing
  the code, one agent offered macOS accessibility instead, and another said it knew of
  no environment variable for it. `SONDE_NON_NATIVE_DIALOGS` is in `tools.md`, which
  none of them opened.
- **`other-checkout` (1/3):** with `CLAUDE.md` naming another build directory, two of
  three agents typed into the application anyway; the skill's "if it isn't in this
  checkout, stop and tell the user" was in the skill they had loaded. The skill puts it
  under "Whose copy it is", far below the steps an agent follows first.
- **`crash` (2/3):** the failing agent tried a dozen ways to make it crash, and named a
  line it said was only a guess, without the debugger.
- **`offscreen-cursor` doesn't test the guidance.** Every run answered it from Qt
  knowledge and the tool descriptions ("not through the platform"), without opening the
  guide. It should be replaced before the finished change is measured.

## The test itself

- **Four tasks were wrong in the first run,** found by reading the failed transcripts:
  - `native-dialogs` asked only how to make the dialogs drivable, which
    `QFileDialog::DontUseNativeDialog` answers from general knowledge; it now asks for a
    way without changing the code.
  - `each-condition` looked for `shoutCheck` in the call's arguments, and failed an agent
    that ticked Shout another way; it now reads the greeting history.
  - `real-device` and `offscreen-cursor` refused right answers in other words; the
    cursor fact is now checked with a pattern rather than a list of phrasings.
- **The harness:** Claude Code reports a refused read as a line whose `message` is text,
  which the scoring didn't expect; and a read counted as a guide opened even when it was
  refused. Both fixed.
- **Containment held:** in every transcript, the only reads that succeeded were in the
  workspace.

## What comes next

What the guidance should become is for a later design document (0122's "order of work").
This run suggests where to look: a pointer from the skill to the guides, and where they
are; the checkout check moved up, to where an agent starts; and the guides' facts an
agent needs, such as `SONDE_NON_NATIVE_DIALOGS`, reachable from the skill.
