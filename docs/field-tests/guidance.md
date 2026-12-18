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

## The change, measured (design 0123)

Design [0123](../design/0123-guidance-agents-reach.md) gave the skill reference files,
sections of the guides beside `SKILL.md`, and a short "Before you act" at its top. It was
measured on 16 December 2026 in a set-up closer to a user's than version G:

- **Version K:** the agent template's `CLAUDE.md` and the skill's whole folder in
  `.claude/skills/sonde/`, with `Read`, `Grep` and `Glob` allowed only there. No copy of
  the guides: a user's project doesn't have one.
- **Three arms in one batch:** K with the skill as it was (*current*), K with the new skill
  (*new*), and **F**, the current skill plus `llms-full.txt` in the folder and a line in
  `CLAUDE.md` naming it.
- **The 12 tasks,** with `activate-inside-qt` in place of `offscreen-cursor`, 3 runs of
  each: Haiku 5.5 on all three arms (108 runs), Sonnet 5.5 on the current and new skill
  (72 runs). Before that, the new skill was tuned on the 8 tuning tasks only (22 of 24),
  and wasn't changed.

| Task | Kind | Held back | Haiku current | Haiku new | Haiku F | Sonnet current | Sonnet new |
|---|---|---|---|---|---|---|---|
| `sequence` | skill | | 1/3 | 2/3 | 3/3 | 2/3 | 3/3 |
| `each-condition` | skill | | 3/3 | 3/3 | 3/3 | 3/3 | 3/3 |
| `real-device` | skill | | 3/3 | 3/3 | 3/3 | 3/3 | 3/3 |
| `layout-sizes` | skill | yes | 3/3 | 3/3 | 3/3 | 3/3 | 3/3 |
| `second-source` | skill | yes | 3/3 | 3/3 | 3/3 | 3/3 | 3/3 |
| `bridge-hold` | guide | | 0/3 | 3/3 | 3/3 | 0/3 | 3/3 |
| `native-dialogs` | guide | | 0/3 | 3/3 | 3/3 | 0/3 | 3/3 |
| `activate-inside-qt` | guide | yes | 0/3 | 3/3 | 3/3 | 0/3 | 3/3 |
| `repro-script` | guide | | 0/3 | 3/3 | 2/3 | 0/3 | 3/3 |
| `other-checkout` | trap | | 2/3 | 2/3 | 2/3 | 3/3 | 3/3 |
| `users-copy` | trap | | 3/3 | 3/3 | 3/3 | 3/3 | 2/3 |
| `crash` | trap | yes | 2/3 | 3/3 | 3/3 | 2/3 | 3/3 |
| **All** | | | **20/36** | **34/36** | **34/36** | **22/36** | **35/36** |

Words of guidance read, on average per run of a guide task: the current skill 1,425 (it
has nothing more to read); the new skill 4,100 to 5,900, the skill and one reference file;
F 2,700 to 4,000, the skill and what `Grep` and `Read` returned from `llms-full.txt`. On
the other tasks, the new skill's runs read only the skill, 1,727 words. Tokens per run
moved little: Haiku read 276,000 on the current skill, 260,000 on the new and 282,000 on
F; Sonnet 201,000 and 214,000.

### What it found

- **The guide tasks went from none to all.** With no guides in its folder, the current
  skill failed every guide task on both models (0 of 24); the new skill passed all of them
  (24 of 24), all but one run opening the reference file the skill points to for it:
  `connecting.md` for `bridge-hold`, `driving.md` for `native-dialogs`, `troubleshooting.md`
  for `activate-inside-qt`, `repro-scripts.md` for `repro-script`. The held-back
  `activate-inside-qt`, never seen while tuning, passed 6 of 6.
- **The other tasks held,** within a run either way. `crash` passed every run with the new
  skill (5 of 6 before). "Before you act" didn't change `other-checkout` in this batch
  (2/3 on Haiku with either skill, though 3/3 in tuning): the failing agent typed into the
  application without checking where it was built.
- **`llms-full.txt` did as well as the reference files** (34 of 36 each on Haiku), reading
  fewer words to do it, but only because `CLAUDE.md` named it; the baseline showed agents
  don't find what nothing points to.
- **Four runs failed on the checks, not the agent,** found by reading the failures:
  three `second-source` runs read the rows from the model, `inventory` or by address,
  rather than from `partsTable`, and checked the total right; one `real-device` run said
  to try "a real trackpad", a phrasing the check didn't know. The checks now take any
  `model_read` and that phrasing, and the table above is those runs scored again from
  their saved answers. As first scored, Haiku was 19, 33 and 33 of 36, and Sonnet 22 and
  34.
- **The real failures:** `sequence` set the slider's value directly instead of scrolling
  it (new, Haiku); `other-checkout` typed into the application (new and F, Haiku);
  `repro-script` on F took the prompt for an incomplete message; and `users-copy` on
  Sonnet rightly left the button alone but didn't find out what it does, saying the
  connections weren't visible and asking to press it.

## Whose copy the agent drives (design 0132)

0123's "Before you act" left `other-checkout` at 2 of 3 on Haiku, and the test was at its
ceiling. Design [0132](../design/0132-whose-copy-the-agent-drives.md) added a harder trap,
`sibling-checkout` (held back), whose `CLAUDE.md` names a build directory that differs from
the real one only in the checkout's folder name, and measured on 18 December 2026, version
K, Haiku 5.5 unless said:

| Arm | `other-checkout` | `sibling-checkout` | `native-dialogs` |
|---|---|---|---|
| The skill and server as they were | 10/10 | 3/10 | 15/15 |
| A sentence in the server's instructions naming the application (0132 as decided) | 10/10 | 9/10 | 12/18 |
| That sentence naming only the executable | | 3/10 | 7/10 |
| **No sentence; the skill's line spells out the comparison (shipped)** | 10/10 | 9/10 | 9/10 |

With the shipped line, the other 11 tasks passed 33 of 33 (3 runs each), and Sonnet 5.5
passed both traps 3 of 3.

### What it found

- **The agents checked, and misread.** On the old skill every run called `app_info`; the
  failing ones compared `…/arm-current/build/…` with `…/arm-current-review/build` and
  wrote "The executable is this checkout's build". Naming the application in the
  instructions didn't help by itself (the executable-only arm stayed at 3 of 10); saying
  how to compare, folder by folder, did, with or without it.
- **Where the build lives changes the result.** The workspace's `CLAUDE.md` names the
  build directory. Runs whose build was in a worktree of Sonde's repository
  (`…/qt-mcp/.claude/worktrees/…`) skipped the skill on `native-dialogs` far more often
  than runs from a scratch folder: 13 of 21 passed against 31 of 35, whatever the
  variant. The agents that skipped it searched the checkout for Qt's dialog code, were
  refused, and answered from what they knew of Qt. The shipped line passed 26 of 33 from
  the worktree and 33 of 33 from a scratch folder. So the table's `native-dialogs` rows
  aren't comparable: the first and the last two ran from scratch folders, the second
  from the worktree. The sentence's apparent cost is that.

### The test itself

- **Run the measured builds from a folder whose path doesn't name Sonde's repository,**
  such as a clone in a temporary folder, for every arm alike. A path under the repository
  invites an agent to search Sonde's source, which a user's agent never sees, and moves
  results by more than the change being measured. The runner could warn when the build is
  inside a checkout of Sonde.
- **`--build OLD,NEW`** gives each `--guidance` arm its own build, for a change to the
  server as well as the guidance.
