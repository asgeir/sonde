# 0001: Design documents

| | |
|---|---|
| **Status** | Active |
| **Created** | 2026-11-29 |
| **Updated** | 2026-12-22 |
| **Updated by** | [0104](0104-adopting-the-project-workflow.md) (decisions and prior art in design documents), [0148](0148-statuses-that-stay-true.md) (statuses that stay true) |
| **Related** | Every document in [this directory](README.md) |

## Summary

Sonde records its designs as numbered documents in `docs/design/`, in the
style of RFCs:
- each one has a permanent number, a status and links to the documents it
  updates or replaces;
- it says what was decided and why;
- once it is implemented, it also says what changed while it was being
  implemented.

This document says how they work.

## Why

The guides in `docs/guide/` describe how Sonde works *now*, and they change
with the code. That is right for someone using or changing the library. It
loses the *why*:
- the alternatives that were rejected;
- the bugs that shaped a design;
- the reason an odd-looking piece of code is the way it is.

Design documents keep that, permanently and in one place, so a contributor,
a reviewer or an AI agent can find out why before changing something.

## When to write one

- **Before** building a feature that changes the architecture, adds a public
  API, adds threads or processes, or that a reviewer would otherwise ask
  "why this way?" about.
- **After the fact,** for something already built without one, if a future
  contributor would need its reasoning. Most of 0002 to 0014 are like this.
- **Not** for bug fixes, small tools that follow an existing pattern, or
  documentation changes. Those are recorded in the commit message and, if
  instructive, in [reviewing.md, "Problems we have actually hit"](../guide/reviewing.md#problems-we-have-actually-hit).

## The file

- **Name:** `NNNN-short-name.md`. The number is the next free one, in order
  of creation. It is never reused, and the file is never renumbered or
  deleted.
- **Header:** a table with these rows. Leave out link rows that would be
  empty.

  | Row | Meaning |
  |-----|---------|
  | Status | One of the statuses below |
  | Created | Date the document was first written |
  | Updated | Date of the last change |
  | Implemented in | The commits that implemented it, by subject line and date |
  | Updates | Earlier documents this one extends or changes in part |
  | Updated by | Later documents that extend or change this one in part |
  | Supersedes | Earlier documents this one replaces |
  | Superseded by | Later documents that replace this one |
  | Related | Other documents worth reading alongside |

- **Sections**, in this order. Leave out the ones that don't apply.
  1. **Summary:** a paragraph.
  2. **Motivation:** the problem, and the goals and non-goals.
  3. **Prior art:** what already exists for this, and what Sonde takes from it.
     It always starts with "### The MCP specification" (see
     [below](#prior-art)).
  4. **Decisions:** each choice the design makes, with its options, as it is
     discussed and settled (see [below](#decisions)).
  5. **Design:** what was decided, put together. Concrete: APIs, data, rules.
  6. **Alternatives considered:** what was rejected as a whole, and why.
  7. **Implementation notes:** what changed while it was being implemented,
     and afterwards (review findings, test discoveries), each with its commit
     (subject line and date, as in the header).
     This is the part RFCs usually lack, and the most useful one later.
  8. **Open questions:** questions still open, and how they were settled.
  9. **References:** the code, tests and guides involved.

  Documents before 0104 have no "Prior art" or "Decisions" section: they have
  "The MCP specification" (from 2026-12-08), and settle their decisions in a
  numbered list after the design. They stay as they are.

## Prior art

Look for what already exists before inventing: in MCP first, then anywhere
else that fits, such as Qt's own APIs, GammaRay and other inspectors, or a
library. The section lists what was checked, each with a link and a verdict:
used, not suitable and why, or watched, for a draft that may change.

### The MCP specification

The section's first subsection, always, under this heading, so it can't be
left out quietly. It may say "Not applicable", with the reason, for a change
that isn't about the server, such as one to the hooks.

Sonde is an MCP server, so a feature it needs may already exist in MCP, or be on
its way. Before designing a new feature, or changing one, look for it in:
- the current specification revision and its changelog;
- the official extensions (`io.modelcontextprotocol/...`);
- SEPs that are accepted or final, and those in progress in a working group;
- rejected SEPs, only where one explains why something doesn't exist.

Use what fits, rather than inventing a shape of Sonde's own. A change too
small for a design document says what it checked in its pull request.

Why: twice in one week Sonde found the specification had moved without it.
The 2026-07-28 revision dropped the handshake (0073), and the tool groups we
hoped for had been rejected (the survey in
`docs/research/mcp-seps-2026-12.md`). Earlier,
0040 found Sonde had misread how text and structured content relate.

Documents written before 2026-12-08 don't have this section.

### Other prior art

Anything else checked, with the same verdicts. Leave it out when there was
nothing else to check.

## Decisions

Each choice the design has to make is a decision of its own, numbered D1, D2
and on, so that "D3" can be named in a review or a commit without ambiguity:

```markdown
### D3. Where the cache lives

- **A (recommended): in the build directory.** Why, briefly.
- B: in the user's cache directory. What it gives, and what it costs.

*Decided (2026-12-13):* A, as recommended.
```

The recommended option comes first and says so. Once settled, the decision
gets a *Decided* line with the date and the answer as it was given: the
option, a variant of it (A′), or what the discussion changed, and why. The
"Design" section then puts the decisions together.

## Discussing a document

A design document is agreed before the code, with the maintainer, one
decision at a time:
- present one decision, with the recommendation first and the reason for it;
- record the answer in that decision's *Decided* line as it was given,
  including any conditions, before moving to the next;
- when an answer changes an earlier decision or the design, change them too;
- once every decision is settled, the status becomes Accepted, and the code
  can start.

A decision that turns out wrong while building is not rewritten: the
implementation notes say what changed and why, and the maintainer agrees to
the change as to the decision.

## Statuses

| Status | Meaning |
|--------|---------|
| Draft | Being written or discussed; not agreed |
| Accepted | Agreed; not (fully) implemented. Say which parts are done, and in [the roadmap](../roadmap.md) what is left. With nothing left, it is Implemented |
| Implemented | Built as described, or with the changes listed in its implementation notes |
| Superseded | Replaced by a later document (see "Superseded by") |
| Withdrawn | Abandoned; kept for the record, with the reason |
| Active | For process documents like this one |

## Naming commits

Name a commit by its **subject line and date**, in quotes:
"Add QtMcp: an embeddable MCP server for Qt 6.8+ applications" (2026-11-29).
Not by its hash:
- A hash only exists once the commit does, so a document can't name the
  commit it is part of. Every phase would leave one more change to the
  document, for a commit of its own that is easily forgotten.
- A hash changes when a commit is rebased, amended or squashed. The subject
  usually survives.

So write the subject you are about to commit with, in the same commit. To
find it: `git log --grep="<subject>"`, or `git log -- <document>` for the
document's whole history. If you reword the subject before committing,
update the document too.

## Changing a document

- **Before it is implemented:** edit freely, and update the date.
- **While and after it is implemented:** change the status, the
  "Implemented in" row and the implementation notes. Fix mistakes and add
  clarifications. Don't rewrite the design to match what was built; record
  the difference in the implementation notes instead. The design as decided
  is part of the record.
- **A real change of design:** write a new document. It "updates" the old one
  (for a change to one part) or "supersedes" it (for a replacement). Add the
  reverse link ("Updated by" or "Superseded by") to the old one.
- **Cross-links** go both ways, and use relative links (`0005-events.md`), so
  they work on GitHub and in the link check (`tests/check_links.py`).

## Implementation notes

- [README.md](README.md) in this directory lists every document. Add yours
  there in the same change. Its "Implemented" column has the date of an
  Implemented document's main commit, the first its "Implemented in" row
  names, and is empty for any other. From 2026-12-09 rows were added without
  it, since nothing checked it; on 2026-12-15 the dates were filled in from
  each document, 0024's moved from its last fix's to its main commit's, and
  `tools/check.py design` began to check the column. Since
  [0148](0148-statuses-that-stay-true.md), `python3 tools/check.py roster --fix` writes
  the rows from the documents: don't edit them by hand.
- 0002 to 0014 were written after the fact, from the commit history and the
  review records, on the day 0015 was being implemented. Their "Created"
  dates are that day; "Implemented in" gives the real history.
- Until 2026-11-29 the documents named commits by short hash. That changed
  with the last phase of 0015, which left one commit too many each time (see
  "Naming commits"). The hashes were converted to subjects and dates then.
- On 2026-12-08 the maintainer added the rule in "The MCP specification": check
  the specification, its extensions and its SEPs before designing a feature,
  and add the section that says what was checked.
- [0104](0104-adopting-the-project-workflow.md) added "Decisions" and
  "Discussing a document", and made "The MCP specification" the first part of
  "Prior art". It also made `tools/check.py design` check every document's
  form, links and roster row, in "Check the design documents, the changelog
  and the branch (0104)" (2026-12-13).
