# How Sonde is made

Most of Sonde's code, tests and documentation is written by coding agents, with one
maintainer deciding what gets built and how. This page says how that works, and why.
It is the reasoning, not the rules: the rules are in [AGENTS.md](../../AGENTS.md#rules),
the guides they link to, and [design 0001](../design/0001-design-documents.md).

If you let agents work on your own Qt application, some of this may be useful to you.
The parts that don't depend on Sonde are packaged as a Claude Code plugin,
[project-workflow](https://github.com/asgeir/project-workflow), which sets up the same
documents and checks in another project.

## The problem it solves

An agent writes code quickly and confidently. What it doesn't do on its own is:

- remember why something was done, from one session to the next;
- stop to ask whether a design is right before building it;
- notice that a guide, a table or a status it didn't touch is now wrong;
- say that a tool it used was awkward, rather than quietly working around it.

Each idea below answers one of these. None of them is new. What is particular to Sonde
is that each is written down where every agent reads it, and most are checked by a
program rather than left to memory.

## Decide before building

A change to the architecture, the public API, the tools or the `sonde` command starts as
a numbered design document in [docs/design/](../design/README.md); there are over a
hundred. The document lists its decisions, D1, D2 and on, each with the options and a
recommendation first. The maintainer goes through them one at a time, and the answer is
written into the document as it is given. Code waits until every decision is settled.

Why one at a time: a list of ten questions gets ten quick answers, and the ones that
change the others are missed. Why a recommendation first: the agent has read the code
and the specification, and a reasoned default is quicker to judge than an open question.
The maintainer changes it often enough that it is worth asking.

Before designing a feature, the agent checks whether the MCP specification, its
extensions or its proposals already cover it, and records what it found, with links and
a verdict for each. Sonde uses what the protocol already has rather than inventing its
own, and a reviewer can see what was considered.

The documents also answer the question a later agent asks first: why is it like this?
A commit links its design document, and the document links the commits that implemented
it.

## Say how each rule is enforced

Every rule in [AGENTS.md](../../AGENTS.md#rules) ends with how it is enforced: a named
check, or *Review* when only a reviewer catches it. That makes the weak rules visible.
A rule enforced by review only is one an agent can miss and nobody notices, so the aim
is to turn rules into checks where a check is possible.

The checks run in git hooks and in CI
([developing.md](developing.md#code-style-and-git-hooks)). At a commit: formatting, what
is staged has no secrets, the branch isn't `master`. At a push: the build, the unit and
smoke tests, clang-tidy, Doxygen and the links, with warnings as errors throughout.
Some checks are about the documents rather than the code:

- **The design documents agree with each other.** Every "Updates" link has an "Updated
  by" link back, an implemented document names its commits, and the index agrees with
  each document's status. When this check was first run, it found 49 problems in 102
  documents, accumulated over months without anyone noticing.
- **A change to what ships changes the changelog,** or says in its commit why it
  doesn't.
- **Every feature is in a guide,** and every tool is in the tool tables
  ([design 0054](../design/0054-every-feature-in-a-guide.md)).
- **The tool list stays within a token budget,** since it is in every agent's context
  for every call.

## Use Sonde on Sonde

Changes are checked in a running example application through Sonde itself, not only by
unit tests. When Sonde is awkward, missing something or wrong along the way, the agent
writes it down in [rough-edges.md](../rough-edges.md) at once, fixed or not, and
proposes a fix. There are over fifty entries so far, most of them fixed. Each one is a
problem found by an agent like the ones Sonde is for, before a user found it.

The example applications have bugs planted on purpose, which the walkthroughs find with
Sonde. The walkthroughs show real output: when a tool's output changes, the walkthrough
is run again rather than edited by hand, so the documentation can't claim more than the
tools do.

## Field tests

Whether Sonde helps is tested on real applications it hasn't been shown, with bugs
their users reported: [Wireshark](../field-tests/wireshark.md),
[KDE applications](../field-tests/kde.md) (bugs fixed after the model's training), and
others. Agents fix the same bugs with and
without Sonde, and the write-ups compare what they did.

The results are reported as they came out, including when they don't flatter Sonde. On
Wireshark and KDE, agents found every cause from the source with or without Sonde. Sonde
helped them check a fix, and drive the application where other tools failed. The KDE
test found that Sonde's guidance never reached the agents at all, and
[design 0096](../design/0096-guidance-that-reaches-the-agent.md) set out to fix that.

A field test only counts if the agents had nothing but the application and its source.
One KDE run used a browser tool nobody had thought to deny, and read the fix upstream.
That run was excluded, and [Running a field test](../field-tests/running.md) now says to
deny every tool that can reach the web and audit every transcript.

## When an agent doesn't use Sonde, we failed to teach it

Sonde is for agents, so an agent that could have used it and didn't is a failure on our
part, not the agent's: the guidance didn't say when or why the tools help, or didn't
reach it, or the tool itself was missing, awkward or wrong. Which of these it was is
the thing to find out. A missing or awkward tool goes in
[rough-edges.md](../rough-edges.md); guidance that didn't reach the agent is measured
with the guidance tasks of the tool-list test
([design 0122](../design/0122-guidance-agents-find.md)), whose
[first run](../field-tests/guidance.md) found agents loading the skill every time and
almost never opening a guide.

This is about using Sonde when it would have helped, not about using it more. Sonde's own
skill tells agents to start with the source for logic that has its own tests, and to use
the debugger for crashes; an agent that does is right. Counting how often the tools are
called would teach agents to call them for show, so the tests ask instead whether the
agent did the right thing on a task where Sonde, or knowing something about it, was the
right way.

## The data decides, not who suggested it

An idea is kept because a test showed it helps, not because the maintainer or an agent
proposed it, and an idea a test shows to be useless or harmful is dropped, whoever's it
was. Forcing an order on the tool list was tried and measured: a build that prefixed
every tool's name to make the order stick did no better than the reverse order, and was
never merged ([the tool-list field test](../field-tests/tool-list.md#does-the-order-of-the-list-matter)).
`llms-full.txt`, the whole documentation as one file for agents, is next in line: if it
confuses agents or only adds bulk, it goes.

What keeps this honest is practice, not good intentions:

- **Results are recorded as they came out,** including when they don't flatter Sonde.
- **A change isn't tuned to its own test:** some tasks are held back and run only on the
  finished change (0122).
- **A run that broke the test's conditions is excluded and explained,** not quietly
  dropped, as the KDE run that read the fix upstream was.
- **A check is changed only when a transcript shows the agent was right,** never to
  improve a number; the guidance baseline fixed four such checks, and says so.

## A flaky test is a timing bug

A test that fails sometimes is racing with something, in the test or in the code users
run. The rule is to find the race and fix it: never a retry, a longer sleep or a looser
check, and never a test that checks less than its name says. An agent's easiest fix for
a flaky test is a longer timeout, and it nearly always hides a real bug.

## The plan is in the repository

[The roadmap](../roadmap.md) says what is being done now, next and later, and what is
waiting. It used to be in one agent's memory, where no reviewer, contributor or other
agent could read it. Rules learnt the hard way, such as building with GCC before
pushing because it warns about things Clang doesn't, were moved from memory into the
guides for the same reason ([design 0104](../design/0104-adopting-the-project-workflow.md)).

## What we don't know yet

Some of this is measured and some isn't. The checks plainly work: they found the drift
in the design documents, and a gap in secret scanning (`git commit -a` stages into an
index the scanner wasn't reading). The field tests are small, a few bugs each, so their
results are indications, not proof.

The project-workflow plugin's first evaluations found something less expected: agents
followed the workflow as well without the plugin's skills as with them, because the
repository's own `AGENTS.md` and guides already told them how. That suggests the written
rules and the checks do most of the work, and that a project gets most of the benefit by
writing its rules down where agents read them.
