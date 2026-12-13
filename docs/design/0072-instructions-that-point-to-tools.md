# 0072: Instructions that point to tools

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Measure what agents miss, and explain events in the instructions (0072)" (2026-12-09) |
| **Created** | 2026-12-08 |
| **Updated** | 2026-12-13 |
| **Updates** | [0027](0027-tool-names-and-token-cost.md) (the instructions' sections) |
| **Related** | [0039](0039-testing-the-tool-list.md) (the tool-list test), [0040](0040-what-the-model-sees.md) (what the model sees), [0002](0002-core-server.md) (prompts as a non-goal) |

## Summary

Every Sonde server already sends instructions in its `initialize` reply: each install
function adds a paragraph about the ideas its tools share (0027), at most 2,600 bytes in
all. They say how to use tools (object specs, windows, coordinates). They rarely say which
tool answers a question, and 25 of the 41 tools in a Qt Quick application are never named.
This document proposes to measure first whether that costs agents anything, with new tasks
in the tool-list test (0039) for the tools the instructions leave out. Only if agents miss
those tools, each install function's paragraph would gain a sentence on which questions its
tools answer, and the instructions' budget would be set again from the measurements.

## Motivation

### Where this came from

The maintainer asked whether MCP prompts, a non-goal since 0002, would help an agent find
the right tool. They wouldn't: a client shows prompts to the user, as commands to choose,
and the model never sees the list. What the model does see, once per session, are the
server's instructions. So the question became whether the instructions do that job.

### What the instructions say now

Measured on the Qt Quick demo (`sonde describe`, 2026-12-08): 2,555 bytes of the 2,600
allowed, from seven paragraphs:

| Paragraph | From | Says |
|---|---|---|
| Objects | `installIntrospectionTools()` | `object_tree`, `object_inspect`, `object_set`, `object_invoke`; object specs (about 700 bytes) |
| Waiting and changes | `installStateTools()` | `state_wait`, `event_wait` instead of sleeping; `state_snapshot` and `state_diff` |
| Windows | `installWindowTools()` | `window_list`, `window_screenshot`; window arguments; coordinates |
| Input | `installInputTools()` | the `input_*` tools; `ctrl`; delivery reports; check the result |
| Actions | `installActionTools()` | `action_list`, and how to run an action |
| Models | `installModelTools()` | `model_read`, `model_locate` |
| Agent windows | `installQmlWindowTools()` | `ui_open`, `ui_template_list`, the instruments, trust |

Never named: `object_at`, `layout_explain`, `layout_overflow`, `window_resize`,
`state_record`, `event_read`, the four `signal_*` tools, `app_info`, `app_status`,
`app_stall_arm`, `app_freeze`, `app_handover`, `qml_eval`, `qml_binding`, and the
`ui_*` tools other than `ui_open` (the `input_*` tools are named as a group). The tools
that answer "why" are the ones left out: why it is that size, what fired, where the main
thread was stuck, whether a binding broke.

0027 also planned an "Events" paragraph, from the `Server` (the event sources, and
`sinceSeq`). It was never added.

### What we know already

The tool-list test (0039) ran 13 tasks written as a person would write them, with no tool
names, on Haiku, against the short tool list: 13 of 13 passed. Six of them needed a tool
the instructions don't name: `layout_explain` (button-size), `signal_watch` (signal),
`qml_eval` (qml-count), `event_read` and `event_wait` (warning, brief-message), and the
delivery report (blocked-click). So a tool's own description is enough for an agent to
find at least these. The field tests said the same in another way: no agent read `docs/`,
and "the descriptions and the server's instructions matter more than the guides for
agents" ([wireshark.md](../field-tests/wireshark.md)).

What we don't know: whether agents find the tools no task has asked for. Those are
`layout_overflow`, `window_resize`, `state_record`, `signal_trace_start`, `app_status`,
`app_stall_arm`, `app_freeze`, `qml_binding`, `app_handover` and `object_at`.

### Goals and non-goals

Goals:
- know, from runs and not from guessing, whether agents miss tools the instructions leave
  out;
- if they do, instructions that send a question to its tool, in the fewest bytes;
- keep each paragraph with its install function, so an application that installs some
  groups gets only their text (0027).

Non-goals:
- MCP prompts (still a non-goal of 0002; a separate document could propose them as recipes
  for the user);
- the tool descriptions themselves (0039 settled their form);
- the bridge's instructions while the application isn't running (0038), which already say
  to run `sonde describe`.

## Design

### Phase 1: measure

New tasks in `tests/tool-list/tasks.py`, one per tool not yet covered, each written as a
person would write it, with a check, as in 0039:

The prompts below show the kind of task; each is fitted to an example when it is written.

| Task | Example | Tool it needs |
|---|---|---|
| overflow | "Something in the order form is cut off on the right. What, and by how much?" | `layout_overflow` |
| small-window | "Does anything stick out of the window at 800 by 600?" | `window_resize`, then `layout_overflow` |
| stutter | "Does the gauge move smoothly when the value changes?" | `state_record` |
| what-fired | "Which signals fire when I press Place order?" | `signal_trace_start` |
| frozen | "The window hangs for a moment after Export. Where is it stuck?" | `app_stall_arm`, then the `stalls` event |
| binding | "The label stopped following the slider. Why?" | `qml_binding` |
| hand-over | "Ask me to pick a file, and tell me which one I picked." | `app_handover` |

They use the examples we have, with their planted bugs where one fits (the examples' bugs
stay as they are). Run on Haiku, as 0039 did, with the instructions as they are. A task
an agent fails, or finishes only by a long detour (more than twice its route's calls), is
a gap.

### Phase 2: point to the tools, only where phase 1 found gaps

- **One sentence per gap, in its group's paragraph:** the question, then the tool. For
  example, in the windows paragraph: "To see why something has its size or place, use
  layout_explain; to find what sticks out, layout_overflow." No routing table of its own:
  a table would name tools the application may not have installed.
- **The paragraphs that don't exist yet,** if phase 1 shows a need: events and signals
  (`installSignalTools()`, and the `Server` for `event_read`, as 0027 planned), QML
  (`installQmlEvalTool()`, `installQmlBindingTool()`), and the application's own state
  (`app_status`, `app_stall_arm`, `app_freeze`, `app_handover`).
- **The object-spec paragraph stays.** At 700 bytes it is the largest, but it is the only
  place the model learns the spec grammar: an `object` argument says only "Object spec."
- **The budget is set from the runs:** the new limit is what the passing version needs,
  with the reason in `test_catalogue.cpp`, as the tool list's limit has. Each added
  byte goes to the model in every session.
- **Run the 13 tasks of 0039 again** with the new instructions, so none of them gets worse.

### Compatibility (1.x)

The instructions' text is not API: no application parses it, and the stability rules in
[reference.md](../guide/reference.md#stability) don't cover it. `setInstructions()`,
`appendInstructions()` and the order (the application's own text first) don't change.

## Alternatives considered

- **Change the instructions now, without measuring.** Cheaper, but 0039's first run showed
  that guesses about what agents see are often wrong (0040), and every byte costs every
  session. Measuring costs about 3 M tokens, as 0039's runs did.
- **A routing table in the instructions,** like "Which tool answers my question?" in
  [tools.md](../guide/tools.md#which-tool-answers-my-question). It is clearer, but it is
  about 3,000 bytes, more than the whole budget. It would also name tools an application
  hasn't installed, unless it were built from the groups installed, which is what the
  sentence per paragraph already is.
- **Longer tool descriptions instead.** The descriptions are in the tool list, whose
  budget is nearly spent (23,394 of 23,400 bytes), and 0039 found short ones work as well.
  A sentence in the instructions costs the same bytes once, and can say when to use one
  tool rather than another, which no single description can.
- **MCP prompts.** Not seen by the model (see Motivation). They may still be worth a
  document of their own, as recipes for the user.
- **A tool that answers "which tool?"** It would add a tool to every list, and the agent
  would have to know to call it, which is the problem it is meant to solve.

## Decisions as proposed

1. **Measure before changing:** new tool-list tasks for the tools no task covers, on
   Haiku, with the instructions as they are. *Alternative:* change the instructions now.
2. **Where agents miss a tool, one sentence in its group's paragraph,** question first,
   then the tool. *Alternative:* one routing table.
3. **Add the missing paragraphs only where phase 1 shows a need:** events and signals,
   QML, the application's state. *Alternative:* add all three regardless.
4. **The budget is set from the runs,** not raised first. *Alternative:* raise it to about
   3,400 bytes now.
5. **Prompts stay out of this document.** *Alternative:* propose them here as recipes.

## Decisions

1. **Accepted (2026-12-08): measure first.** New tool-list tasks for the tools no task
   covers, on Haiku, with the instructions as they are; the instructions change only where
   the runs show agents miss a tool.
2. **Accepted (2026-12-08): one sentence per gap, in its group's paragraph,** the question
   first, then the tool. `test_catalogue.cpp` checks that each group's paragraph names only
   tools of that group, so a renamed or moved tool fails the test.
3. **Accepted, changed (2026-12-08): the events paragraph regardless; QML and the
   application's state only where phase 1 shows a need.** The events paragraph is the one
   0027 planned and never wrote: one event log, its named sources (`log`, `signals`,
   `stalls`, `focus`, `handover`), and `sinceSeq`, shared by `event_read`, `event_wait`,
   `signal_watch` and `signal_trace_*`. The `Server` adds it, since the log is always
   there; `installSignalTools()` adds the signals sentence. About 250 to 300 bytes.
4. **Accepted, changed (2026-12-08): raise the limit now only by the events paragraph,** as
   measured once it is written (about 2,900 bytes in all), with the reason in
   `test_catalogue.cpp` ("2,600 before the events paragraph (0072)"). After phase 2 the
   limit becomes what the passing version needs, and the comment names the run. No
   headroom in advance.
5. **Accepted (2026-12-08): prompts stay out of this document.** They are for the user, not
   the model, and new public surface; a document of their own may propose them.

## Implementation notes

Phase 1, 2026-12-09:
- **The tasks** are on the tour's application, which has every case the table needs: the
  tags cut off at 640 pixels wide, items done every 300 ms on a worker thread, the dial
  whose binding "Reset dial" breaks, and the stall in "Process all". The table's tasks
  became `overflow`, `small-window`, `stutter`, `what-fired`, `binding`, `frozen` and
  `hand-over`.
- **`hand-over` stops once the user has control.** No one is there to hand it back, and
  Sonde rightly refuses the runner as it refuses the agent, so its check is that an
  acting tool is refused afterwards.
- **Without the instructions** (version N in `run.py`), `no_instructions.py` sits between
  the bridge and Claude Code and takes `instructions` out of every result.
- **The results** are in [the tool-list report](../field-tests/tool-list.md#the-tools-no-task-covered-design-0072):
  14 of 14 runs passed, and the instructions made no clear difference. The one tool not
  used was `state_record`, where both agents timed the worker's items from its signals or
  log instead, which suited an object on another thread. By the rule in "Phase 1" (more
  than twice the route's calls), most runs count as detours, but the extra calls were
  `window_list` and `object_tree` at the start and checks at the end, not a search for
  the tool. So phase 1 found no gap that a sentence in the instructions would close.

Phase 2, 2026-12-09, the events paragraph alone (decision 3), since phase 1 found no gap:
- **The paragraph** (266 bytes) is added where the server registers `event_read` and
  `event_wait`, with its first event source, so it comes before the install functions'
  paragraphs. It names `log` and `stalls` as examples rather than listing the sources,
  since an application may have others or fewer, and `event_read`'s schema lists them.
- **`installSignalTools()`** adds a sentence (115 bytes) on the `signals` source.
- **The limit** is 2,933 bytes, what the instructions now are: 2,552 before.
- **The 13 tasks of 0039 again,** with the new instructions: 12 of 13 passed. The one
  that failed, `lowest-stock`, failed as often without the instructions (version N) and
  on a build from before 0082: Haiku misreads `model_read`'s long reply there, which is
  in [rough edges](../rough-edges.md), not something the instructions cause.

## Open questions

Settled 2026-12-08:
- **Clients that ignore `instructions`.** Claude Code shows them to the model; other
  clients weren't checked. Phase 1 runs the new tasks twice, with the instructions and
  without, so we see what those clients' agents get, and whether a gap comes from the
  instructions or from the descriptions. The 13 tasks of 0039 run with them only.
- **Bigger models.** As in 0039: Haiku runs every task; Sonnet and Opus run only the tasks
  Haiku fails.

## References

- `appendInstructions()` callers: `src/core/introspectiontools.cpp`,
  `src/core/statetools.cpp`, `src/gui/windowtools.cpp`, `src/gui/inputtools.cpp`,
  `src/gui/actiontools.cpp`, `src/gui/modeltools.cpp`, `src/quick/qmlwindowtools.cpp`
- The budget: `kMaxInstructionsBytes` in `tests/gui/test_catalogue.cpp`
- The tool-list test: `tests/tool-list/`, [tool-list.md](../field-tests/tool-list.md)
- [tools.md, "Which tool answers my question?"](../guide/tools.md#which-tool-answers-my-question)
