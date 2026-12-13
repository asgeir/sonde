# 0098: Asking the agent to check through Sonde

| | |
|---|---|
| **Status** | Implemented (released in 1.16.0) |
| **Implemented in** | "Name the screenshot in the skill's trigger (0098)" (2026-12-12) |
| **Created** | 2026-12-12 |
| **Updated** | 2026-12-13 |
| **Updates** | [0096](0096-guidance-that-reaches-the-agent.md) (the skill's trigger, the instructions block) |
| **Related** | [0088](0088-a-skill-for-checking-work.md) (the skill), [0072](0072-instructions-that-point-to-tools.md) (the instructions) |

## Summary

Design 0096 gave the `sonde` skill two triggers: "Load it before your first call to a
Sonde tool, and before saying a change works." In the skill-arm rerun of the
[KDE field test](../field-tests/kde.md) the first worked every time, and the second never
fired on its own. Four of seven agents never called a Sonde tool. Each read the trigger,
judged a screenshot enough for a result it could see, and said afterwards that it had
broken the rule. This document proposes wording that answers that judgment where the
agent makes it, and a one-line fix to the block that carries the application's late
instructions, which one agent misread. It proposes measuring the change on the two bugs
where the agents skipped Sonde, not on new ones.

## Motivation

### What the rerun showed

From the rerun's interviews and transcripts (0096's implementation notes):

- **The agents read the guidance.** All four that skipped Sonde saw the server's waiting
  text ("load it before your first call") and the skill's description. The runs' own
  `CLAUDE.md` was the field test's, the same in every arm: it says to reproduce, check and
  say how, and doesn't mention the skill, so the template's line wasn't tested.
- **They decided against it, for a reason.** The bugs' results were visible: does the tab
  close, which pane has focus. A screenshot after xdotool answered that, so "before saying
  a change works" read to them as already met. One said: "a screenshot seemed to settle a
  visible yes/no result, so I didn't follow the rule."
- **Each named a better check it didn't make.** Reading `QTabBar::count`, counting
  `tabCloseRequested` once per click ("a stronger test of 'no double close' than counting
  tabs in a screenshot"), `object_at` on the point the focus code probes.
- **It wasn't the connection.** Sonde's tools arrived about 9 s after the agent started
  the application, as in every earlier run ([rough edges](../rough-edges.md)).
- **The fixes were right anyway.** All seven were equivalent to KDE's. A screenshot was
  enough for these two bugs. It isn't for the kind the skill was written for: bug 4, where
  a width crept 2 px per keystroke, and runs that measured once shipped the creep.

So the trigger reaches the agent and loses an argument it doesn't address. The skill's
body has the answer ("measure a sequence, not a point"; "compare with a second source"),
but an agent that doesn't load the skill never reads it.

### The instructions block

When an agent's first tool result is empty, the bridge's block follows it directly, and
one agent in the 0096 rerun took the block for the reason the result was empty. Since
"Answer a call the application quit during, and three clearer errors" (2026-12-12)
`object_tree` says "No object of class …" instead of nothing, but any tool can return
little, and the block's lead doesn't say where the tool's own result ends.

### Goals

- An agent that is about to call a change done from a screenshot meets a reason to check
  through Sonde, in text it has been shown to read.
- The block says which text is the tool's result.

### Non-goals

- Forcing a check. A hook or a gate that refuses to finish is the project's or the
  client's choice, not Sonde's.
- Making every agent use Sonde. For a visible yes/no result a screenshot may be enough;
  the aim is that skipping Sonde is a choice made knowing what a screenshot misses.

## The MCP specification

This relies on 0096's check of 2026-12-11 (its table), one day old, and was not checked
again. Nothing in it targets when an agent should verify: `instructions` are guidance a
client may show; the [Skills extension](https://github.com/modelcontextprotocol/modelcontextprotocol/blob/main/seps/2640-skills-extension.md)
serves a skill and lets the instructions point to it, but doesn't say when it is read, and
Claude Code doesn't ask for it yet (0096, decision 5). Tool annotations describe a tool's
effects, not when to call it. Verdict: plain text, in the places the agent reads.

## Design

### 1. Name the screenshot in the trigger

The trigger names the moment and the argument the agents made. The skill's description:

> … Load it before your first call to a Sonde tool, and before saying a change works,
> even when a screenshot seems to show it: a screenshot is one moment, and misses what
> changes over steps, what happens twice, and state it doesn't draw.

The template's line in "Running and checking the application" and `for-agents.md` say the
same. The waiting text's last sentence gains "and before saying a change works". The
description grows by about 30 words, about 40 tokens loaded in every session that has the
skill. It is then 530 characters, within the Agent Skills format's 1,024.

### 2. Say where the tool's result ends

The block's lead becomes:

> The text above is this tool's result. Below are Sonde's instructions for this
> application, which your client couldn't receive when it connected, because the
> application wasn't running yet:

When the tool's own text is empty, the bridge says so instead of "The text above …":
"This tool returned no text. Below are …".

### 3. Measuring it

On the two bugs where agents skipped Sonde (bugs 6 and 7 of the field test), two runs
each, with the skill arm's set-up and the new wording: four runs, with the same interview.
The measure is whether agents that would have stopped at a screenshot check through Sonde,
and what they check. Four runs can show the wording working; they can't show it not
working, as the rerun had two runs per bug too. The tool-list test can't measure this:
its agents have no other tools, so a screenshot is never the alternative.

## Alternatives considered

- **Put the checking advice in the server's instructions.** Agents read them, but they
  are cut at 4,096 characters, carried in every session, and the waiting text is meant to
  be short. The trigger is already there in short form (design 1 adds five words).
- **A longer section in the CLAUDE.md template on what a screenshot misses.** Possible,
  and the template is read by every agent. But it is the project's file: Sonde's template
  can suggest a line, not a section. Design 1 keeps it to the trigger.
- **Say nothing about screenshots, and rely on the skill.** The rerun shows the skill
  isn't loaded by an agent that decided it doesn't need it.
- **Leave the block as it is,** since `object_tree` no longer returns empty text. Other
  tools can still return little; the fix is one sentence.

## Decisions

1. **The trigger's wording** (design 1): as quoted, or shorter ("…before saying a change
   works, even when a screenshot seems to show it")? Decided: as quoted (2026-12-12). The reason
   is what answers the agents' argument; without it the line is the same rule, louder.
2. **Where it goes:** the skill's description, the template, `for-agents.md` and the
   waiting text, or only the first three? Decided: all four (2026-12-12). The waiting text is
   the one place every agent in the rerun saw before deciding.
3. **The block's lead** (design 2), with the empty-result variant. Decided: yes
   (2026-12-12).
4. **Measuring** (design 3): four runs on bugs 6 and 7 before release, or ship and let the
   next field test measure? Decided: the four runs (2026-12-12). The images are kept, it costs
   about an hour, and the change is cheap to revert if it does nothing.

## Implementation notes

In "Name the screenshot in the skill's trigger (0098)" (2026-12-12):

- **The texts** are as quoted in designs 1 and 2. A result has "no text" when none of its
  content blocks is a text block with more than white space; a result with only an image
  gets the second lead.
- **Tests:** the smoke test's "before the application" cases check the new lead after
  `object_tree`'s text, and a new case, "sonde-bridge --reconnect before an application
  whose result has no text", puts a stand-in application on the local socket whose one
  tool returns an empty content list, and checks the other lead. POSIX only, like the
  `--docker` relay's stand-in.
- **The measuring runs (decision 4, 2026-12-12):** on bugs 6 and 7, two runs each, set up
  as the skill-arm rerun. A first set of four got the new skill description but, by a
  set-up mistake, the old waiting text: the host's `sonde bridge --docker` answers
  `initialize` itself, and only the bridge inside the containers had been replaced. One of
  the four loaded the skill and made one Sonde call; the other three quoted the new clause
  back, called it clear, and skipped it anyway ("exactly the shortcut the description
  warns about"). A corrected set of four, with this design's host `sonde` too, did better:
  three loaded the skill before their first Sonde call (19 to 40 s in) and checked their
  fix through Sonde, reading `DolphinTabBar.count` and `tabsClosable` before and after, or
  which terminal had focus after each key. The three said they loaded it because the
  server's instructions said to; one said the late instructions' object-spec syntax led it
  to `Konsole::TerminalDisplay[focus=true]`. The fourth again judged screenshots enough.
  Before this design, none of four runs of these bugs had loaded the skill or called Sonde.
  All twelve fixes were equivalent to KDE's. With four runs a set, this suggests that the
  waiting text, which every agent reads before deciding, does what the description alone
  doesn't; it doesn't prove it. Three agents asked for a direct way to read which widget
  has focus ([rough edges](../rough-edges.md)).

## References

- [0096](0096-guidance-that-reaches-the-agent.md), its implementation notes (the skill-arm
  rerun)
- [The KDE field test](../field-tests/kde.md)
- [Rough edges](../rough-edges.md): "the skill's 'before saying a change works' doesn't
  fire on its own", "agents that start before Sonde connects may never use it", "a tool
  result that is empty looks broken next to the late instructions"
