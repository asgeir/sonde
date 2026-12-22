# 0104: Adopting the project workflow

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Implemented in** | "Make the design documents consistent for their check (0104)" (2026-12-13), "Check the design documents, the changelog and the branch (0104)" (2026-12-13), "Rules, a roadmap and the guides for the project workflow (0104)" (2026-12-13) |
| **Created** | 2026-12-13 |
| **Updated** | 2026-12-22 |
| **Updates** | [0001](0001-design-documents.md) (decisions and prior art in design documents), [0097](0097-faster-checks.md) (what the hooks run) |
| **Updated by** | [0148](0148-statuses-that-stay-true.md) (statuses that stay true) |
| **Related** | [0014](0014-code-style-and-hooks.md) (the hooks), [0054](0054-every-feature-in-a-guide.md) (a check that a document says what it must) |

## Summary

Sonde's way of working (design documents first, one check script for the hooks and CI,
rough edges written down, real output in the guides) has been extracted into a Claude
Code plugin, `project-workflow`, so that other projects can use it. Its bootstrap was
run against Sonde to see whether the extraction is complete. It turned up two lists:
what Sonde does that the plugin missed, which goes back into the plugin, and what the
plugin does that Sonde doesn't, which is this document.

The plugin adds seven things. Six are worth taking, and one is worth taking only in
part. Each is a decision below, with a recommendation first.

## Motivation

Three problems, each found by running the plugin's checks and bootstrap on Sonde:

- **The design documents have drifted from 0001.** The plugin's design check, run on
  the 102 documents, finds 45 problems. 26 documents say Implemented but have no
  "Implemented in" row; 19 "Updates" links have no "Updated by" link back; 0057's
  status is "Done", which isn't a status; and the roster says 0068 is Accepted while
  0068 says Implemented. Nothing checks these, so they drift.
- **The plan lives in one agent's memory.** The agreed order of work, what is accepted
  but not built, and what is waiting is in an 82 KB file in Claude Code's memory
  directory for this repository. Only one agent on one machine reads it; no reviewer,
  contributor or other agent can. Most of it is history the changelog and the design
  documents already keep.
- **Some rules are only in memory too.** Building with GCC in Docker before pushing
  C++, pushing with SSH keepalives, and how to reproduce a timing failure under load are
  each in a memory file, learnt the hard way, and in none of the guides.

Goals: the documents pass a check that keeps them consistent; the plan is in the
repository; every rule is in `AGENTS.md` or a guide, and says how it is enforced.

Non-goals: replacing Sonde's `tools/check.py` with the plugin's (see D8); rewriting old
design documents into a new format.

## Prior art

### The MCP specification

Not applicable: this is about how Sonde is developed, not a feature of the server.

### Other prior art

Checked from knowledge, not looked up again for this document:

- **MADR** (Markdown Architectural Decision Records): one decision per record, with
  "Considered options" and "Decision outcome". *Not suitable as is:* a Sonde document
  usually settles several related decisions together, and splitting them would scatter
  one design. Its explicit list of options per decision is what D1 takes.
- **The `pre-commit` framework:** a hook manager configured in YAML. *Not suitable:*
  Sonde's hooks already run one script, and 0097's tested-tree skip needs state between
  the commit and the push that `pre-commit` doesn't keep.

## Decisions

### D1. Decisions in design documents

How should a new design document record its decisions?

- **A (recommended): a "Decisions" section before "Design", numbered D1, D2 and on.**
  Each gives the question, the options with the recommendation first, and, once
  settled, "Decided: ... (date)". This is what Sonde already does in 78 of 102
  documents, as "1. **Topic** ... Decided: ... (date)", but after the design and the
  implementation notes. Putting it first makes the document read in the order it is
  discussed, and "D3" can be named in a review or a commit without ambiguity, where
  "decision 3" and "design 3" (0098 uses both) can't.
- B: keep Sonde's current form and place.
- C: as A, and convert the old documents. Not recommended: the documents are a record,
  and 0001 says not to rewrite them.

Applies from 0104 on. 0001 gains a "Discussing a document" section (one decision at a
time, the answer recorded in the decision as given), which `AGENTS.md` says now but
0001 doesn't.

*Decided (2026-12-13):* A, as recommended.

### D2. "The MCP specification" or "Prior art"

- **A (recommended): rename the section "Prior art" for new documents, with MCP first
  and required.** It lists the MCP revision, extensions and SEPs as now, then anything
  else checked: Qt's own APIs, GammaRay, other inspectors, libraries. Several documents
  already discuss such prior art under other headings.
- B: keep "The MCP specification", the heading the plugin's template lets a project
  name. Its strength is that it names exactly what Sonde must check.
- A′: as A, but MCP is a subsection: "Prior art" always starts with "### The MCP
  specification", which may say "Not applicable" and why.

*Decided (2026-12-13):* A′, not A. The rule to check MCP was added on purpose
(2026-12-08), after the specification had moved twice without Sonde; a fixed heading
can't be skipped quietly, as "first and required" in prose can, and it keeps the words
`AGENTS.md` and reviewers look for. `AGENTS.md`, `CONTRIBUTING.md` and 0001 point to
"Prior art, under The MCP specification".

### D3. A roadmap in the repository

- **A (recommended): add `docs/roadmap.md`** with Now, Next, Later and Waiting, each
  entry a line or two with a link to its design document, branch or pull request. Move
  the live part of the memory file there (the gap report lists it), drop the history
  (it is in the changelog, the design documents and git), and delete the memory file.
  Done work leaves the roadmap.
- B: GitHub issues and a project board. Also public and reviewable, but outside the
  repository, so an agent can't read it offline and a change to the plan isn't in the
  same pull request as the work.

Anything private (the viewer test case, private field-test folders) stays out of it and
in memory.

*Decided (2026-12-13):* A, with three conditions:
- The repository is public, so the roadmap is too: a plan not yet for publication stays
  out of it.
- An entry links only to what others can see: a design document, a pushed branch, a
  pull request. Unpushed work is named by its design document.
- The memory file is deleted only once the roadmap is on `master` (memory isn't in git,
  so deleting it can't be undone); until then its index line points to the roadmap.

`AGENTS.md`'s "Say what changed" rule gains "and the roadmap, when a change finishes or
starts an item", enforced by review: a program could check its form, not whether the
plan is current.

### D4. Say how each rule is enforced

- **A (recommended): each rule in `AGENTS.md` ends with how it is enforced,** in
  italics: a named check, or *Review*. `CONTRIBUTING.md` keeps its short list but links
  each rule to `AGENTS.md#rules` instead of restating it, so it is stated once.
  A rule enforced only by review is a candidate for a check; the list makes them
  visible.
- B: leave the rules as they are.

*Decided (2026-12-13):* A, as recommended. The rules stay in `AGENTS.md`, not a neutral
`docs/rules.md`: it is the file every agent loads, and a rule behind a link is missed.
Two review-only rules that could become checks later, in changes of their own: a
pre-commit check on the files with planted bugs, and the chaos test refusing to run
outside its container, if it doesn't already.

### D5. A design-document check

- **A (recommended): add `check.py design`** (the plugin's, adapted), run at pre-commit
  when a file in `docs/design/` is staged and at pre-push, and in CI's lint job. It
  checks file names and numbers, the status and dates, "Implemented in" for an
  Implemented document, links both ways, and the roster's row and status. One
  preparatory commit fixes the 45 problems first: the 26 "Implemented in" rows from
  `git log --grep`, the 19 reverse links, 0057's status (Implemented), and 0068's
  roster row.
- B: as A, but only for documents from 0104 on. Avoids the preparatory commit, but
  leaves the old drift in place, and the drift is mechanical to fix.
- C: no check.

The check reads the status's first word, so "Accepted; phases 1 and 2 implemented" and
"Implemented (released in 1.1.0)" pass.

One part of the plugin's check doesn't fit: it fails when the numbers have a gap. This
document's own branch has one, because 0103 is on another branch, not yet merged. Sonde
often has designs in flight on several branches, so the gap check would fail every one
but the first. Recommended: leave the gap check out (a duplicate number is still caught
when both are merged), and change the plugin the same way.

*Decided (2026-12-13):* A″: the check as in A, on every document, without the gap check
(the plugin dropped it in "Fix what applying the plugin to Sonde found, and allow gaps in
design numbers", 2026-12-13). The preparatory commit fills the 26 "Implemented in" rows
honestly rather than completely: a commit's subject and date where it is confirmed as
the implementation (11 have a commit naming the document, some only the design commit),
otherwise "not recorded (before 0104)", which the check accepts. 15 have no commit
naming them, and a guess would put a false record into the history. 0057's status
becomes Implemented. Open: 0068 says Implemented with its phase 2 "unreleased" while the
roster says Accepted; which is right depends on whether phase 2 is built.

### D6. A changelog check

- **A (recommended): at pre-push and in CI's lint job, a branch that changes code must
  change `CHANGELOG.md`**, unless one of its commits has the trailer `Changelog: none`
  (for a test, a refactoring or a CI change users can't see). `tests/check_coverage.py`
  already checks that a new entry links to a guide; this checks there is one.
- B: review only, as now.

*Decided (2026-12-13):* A, with "code" meaning what ships: `src/`, `tools/cli/`,
`tools/bridge/`, `cmake/`, `CMakeLists.txt`, `templates/` and `plugins/`, not the hooks'
`CODE_PATHS`, which include tests, examples and guides; against that list the trailer
would become a habit and stop meaning anything. In CI the lint job's checkout fetches
`master`'s history, and the check fails there, rather than passing, when `origin/master`
is missing.

### D7. No commits on `master`

- **A (recommended): the pre-commit hook refuses a commit on `master`.** GitHub's
  rules already refuse a push to it, but only after the work is committed in the
  wrong place, and in the main checkout an agent can do that without noticing.
- B: leave it to GitHub's rules.

*Decided (2026-12-13):* A, as recommended. Fast-forwarding `master` after a merge, and
rebases, make no commit through the hook, so neither is affected.

### D8. Whose check script

- **A (recommended): add the three checks (D5 to D7) to Sonde's own
  `tools/check.py`;** don't replace it with the plugin's. Sonde's script checks the
  *staged* content's formatting and stages the fix, stops a step that hangs, runs both
  smoke tests side by side, and prints only the failing tests' output. The plugin's
  does none of these yet; those go into the plugin, and Sonde can switch once it has
  them.
- B: replace it with the plugin's, driven by `tools/checks.toml`. One script to
  maintain across projects, but a step back for Sonde today.
- A′: as A, but the three checks are the plugin's, copied unchanged into
  `tools/workflow_checks.py` and called from Sonde's `check.py` with Sonde's settings
  (the design directory, D6's shipped paths, `master`).

*Decided (2026-12-13):* A′. Since the draft, the plugin checks the staged content (through
a step's `stdin` command) and has timeouts ("Check what is staged at a commit, and end
steps that run too long", 2026-12-13); it still lacks fixing and restaging the format,
running steps side by side, trimmed failure output and the threaded smoke test, so Sonde
keeps its script. Copying the built-ins as one file keeps one version of them: a fix
moves between the plugin and Sonde by copying the file. The plugin moves its built-in
checks into a module of their own to make that possible.

### D9. Rules from memory into the guides

For each rule now only in an agent's memory, where it goes (the gap report has the
full list):

| Rule | Where | Enforced by |
|---|---|---|
| Build new C++ with GCC in the `sonde-dev` image before pushing; Linux-only code with clang on Linux, and clang-tidy 23 | `AGENTS.md` rule, commands in developing.md "Before you ask for review" | Review; CI's docker and lint jobs catch it after the push |
| Push with SSH keepalives, because the pre-push hook keeps the connection idle | developing.md, the hooks' "Things to know" | — |
| Reproduce a timing failure under load with a load that can't outlive the command | developing.md "Tips and traps" | Review |
| Timing tests compare against the same machine (a ratio), never a fixed limit | `AGENTS.md`, the flaky-test rule | Review |
| A test never checks less than its name says | `AGENTS.md`, the flaky-test rule | Review |
| Choose the version from "Unreleased": fixes a patch, features a minor | developing.md "Making a release", a new first step | Review |
| Every pushed branch gets a pull request at its first push | `AGENTS.md`, the commit rule | Review |
| A field test denies every web-capable tool, the app's browser included, and audits transcripts for them | a field-test guide (docs/field-tests/) | The audit script |

Recommended: all eight, in one change with D4. Rules that are about one agent's tools or
one person's machine (the Claude app's Auto-fix setting, the private viewer test case,
not probing sandboxes) stay in memory.

*Decided (2026-12-13):* A′: the eight rows, and:
- the first row's images exist in the repository: Dockerfiles under `tests/` for the
  clang image (Linux-only code) and the clang-tidy 23 image (what CI's lint job runs).
  Only `sonde-dev` (`examples/docker/Dockerfile`) is there now, and the clang-tidy 23
  setup was a script in a session's scratch directory, so the rule would name images
  nobody else can build;
- a ninth row: take turns with CI pushes between sessions, and rerun macOS jobs that
  found no runner off-peak (`gh run rerun --failed`) rather than pushing again;
  developing.md's CI section, *Review*;
- the open Windows failure of "refuses to start when the name is taken" (1 of 4 runs,
  cause unknown, evidence now in its message) goes in `docs/roadmap.md` under Waiting,
  not in a rule. Its memory file goes when the roadmap is on `master` (D3).

## Design

As decided:

- **0001** gains "Discussing a document", the Decisions section before Design (D1), and
  "Prior art", which always starts with "### The MCP specification" (D2), with the note
  that documents before 0104 don't have them.
- **`AGENTS.md`** ends each rule with how it is enforced (D4), gains the rules from D9,
  and its "Say what changed" rule names the roadmap (D3). **`CONTRIBUTING.md`** links to
  the rules instead of restating them.
- **`docs/roadmap.md`** holds the live part of the plan (D3), with the Windows failure
  under Waiting (D9).
- **`tools/workflow_checks.py`** is the plugin's built-in checks, copied unchanged (D8).
  `tools/check.py` runs `design` at pre-commit when `docs/design/` is staged and at
  pre-push (D5), `changelog` at pre-push against the shipped paths (D6), and `branch` at
  pre-commit (D7). CI's lint job runs `design` and `changelog`, with `master`'s history
  fetched.
- **Two Dockerfiles** under `tests/`, for clang and for clang-tidy 23 (D9), with their
  commands in developing.md.

The order: the preparatory commit that fixes the design documents (D5), then the checks,
then the documents and rules.

## Alternatives considered

- **Adopt the plugin wholesale** (its `AGENTS.md`, guides and script over Sonde's).
  Rejected: Sonde's guides are far more specific, and the bootstrap's own merge rule is
  that the project's facts win.
- **Leave Sonde as it is and only fix the plugin.** Rejected: the drift in the design
  documents and the plan in memory are Sonde's problems whether or not the plugin
  exists.

## Implementation notes

- **The preparatory commit (D5),** "Make the design documents consistent for their check
  (0104)" (2026-12-13), found 49 problems, not 45: 0104's own two links back, to 0001 and
  0097, were missing too. Every one of the 26 missing "Implemented in" rows has a
  confirmed commit, so none says "not recorded": the draft had searched commit subjects
  for "(NNNN)" only, and missed forms such as "(design 0068, phase 1)", "as design 0034
  decided" and "(0082-0086)", and commits that name the document only in their message.
  Each commit was confirmed by what it changed. Each "Updated by" link added reuses the
  description of the "Updates" row it answers.
- **Two more stale statuses,** fixed in "Say that 0071's phase 2 and 0095 were released
  in 1.15.0" (2026-12-13) and "Say that 0096 to 0101 were released in 1.16.0"
  (2026-12-13): documents that still said "unreleased" after their release. The second
  was found only after rebasing onto `origin/master`: the branch had been cut from a
  local `master` older than 1.16.0. A check for this would compare an "unreleased"
  status with the release tags; not built.
- **The checks (D5 to D8),** "Check the design documents, the changelog and the branch
  (0104)" (2026-12-13). `tools/workflow_checks.py` is the plugin's file, which the
  plugin split out of its own `check.py` for this ("Move the built-in checks into
  tools/workflow_checks.py", 2026-12-13). Each check takes the root and its settings
  and returns its problems and a note, so Sonde's `check.py` prints them in its own
  form, with GitHub annotations in CI.
- **"Changelog: none" covers its own commit only,** not the branch as D6 was worded.
  Wiring the check showed why: this branch's documentation commits carry the trailer,
  and it excused a later commit's code. The check now names each commit that changes
  what ships and has neither the trailer nor a changelog entry on the branch. The
  plugin changed the same way ("Let "Changelog: none" excuse only its own commit",
  2026-12-13).
- **CI's strictness** comes from `CI=true`, which GitHub sets: there the changelog check
  fails without `master` to compare with, rather than skipping, and the lint job's
  checkout fetches the whole history (6 MiB).
- **The documents and rules (D1 to D4, D9),** "Rules, a roadmap and the guides for the
  project workflow (0104)" (2026-12-13):
  - **One image, not two.** D9 named a clang image and a clang-tidy 23 image. CI's lint
    job builds with clang 23 and checks with clang-tidy 23, so one image with both,
    `tests/lint/Dockerfile`, checks Linux-only code as CI does; the old clang image used
    Debian's clang 19, a compiler CI doesn't run. It installs CI's Qt, the newest 6.12,
    with aqtinstall: against Debian's Qt 6.8, its first run failed on 23 reports of a
    leak inside Qt 6.8's `qobjectdefs.h` (`invokeMethod` with a functor), which CI's
    Qt 6.12 doesn't give.
  - **The field-test rule** is in [docs/field-tests/running.md](../field-tests/running.md),
    enforced by auditing the transcripts. The audit script lives with the private runs,
    not in this repository, so `AGENTS.md` doesn't name it.
  - **The planted bugs** are enforced by review only: no test fails when one is fixed.
  - **The roadmap** took the live part of the plan as of 2026-12-13, without anything
    private. The memory file goes once this is on `master` (D3).
  - "Making a release" gained a first step, so its other steps moved down by one.
- **Afterwards, from the plugin's review against current practice,** "Check for secrets
  with gitleaks, and take workflow_checks.py 0.2.0" (2026-12-13): gitleaks at each
  commit (what is staged) and push (the whole history), and in CI's lint job.
  `.gitleaks.toml` allows apt.llvm.org's key fingerprint, which the default rules took
  for an API key in six places; nothing else was found in 531 commits. The commit
  check keeps git's hook variables, since `git commit -a` stages into a temporary index
  that only `GIT_INDEX_FILE` names: without them gitleaks scanned the old index and let
  a token through. `tools/workflow_checks.py` is now the plugin's 0.2.0, which differs
  from the copy above only in saying its version.
- **The checks D4 left for later,** "Check the planted bugs and released design
  documents" (2026-12-14):
  - **The chaos test** already refused to run outside its container: the program exits
    with status 2 without the `SONDE_CHAOS_CONTAINER=1` its Dockerfile sets, unless
    given `--force`. Only `AGENTS.md` changed.
  - **Three planted bugs were already checked by tests,** which this document missed:
    the smoke test reproduces acme-orders' (`repro.js` exits 4) and the tour's
    (`tour.js`, chapter 11), and `TicketTriage.Example` the ticket-triage
    application's. The other three, pump-monitor's timing bug (it takes minutes to
    show), parts-bin's low-stock rule and the repro-scripts history, have a digest
    of each of their files in `tools/planted.json`, which `check.py planted` checks
    at the commit, the push and in CI's lint job. A digest rather than marked regions:
    a comment around the bug would give its place away to anyone who searches.
  - **"Unreleased" after a release:** part of `check.py design`, in Sonde's
    `check.py` rather than the plugin's `workflow_checks.py`. It finds an
    "Implemented in" commit by its subject (with or without a squash merge's
    "(#N)"), and skips a document whose commits it doesn't find all of.

## Open questions

- **0068's status,** settled in the preparatory commit: phase 2, the gRPC adapter, was
  built in "Wake a gRPC loop through its completion queue (0068, phase 2) (#11)"
  (2026-12-07) and released in 1.13.0, so 0068 is Implemented, and the roster said
  Accepted by mistake.

## References

- The plugin: `~/projects/project-workflow` (not yet published). It changed with this
  discussion: "Fix what applying the plugin to Sonde found, and allow gaps in design
  numbers" and "Check what is staged at a commit, and end steps that run too long"
  (2026-12-13); its built-in checks move into a module of their own (D8).
- The gap report this document comes from, with every finding: kept outside the
  repository for now.
- [0001](0001-design-documents.md), [0097](0097-faster-checks.md), `tools/check.py`,
  `AGENTS.md`, `CONTRIBUTING.md`, [developing.md](../guide/developing.md).
