# Field test: how well the tool list works

Does Sonde's tool list explain itself well enough, and is it bigger than it needs to be?
Design [0039](../design/0039-testing-the-tool-list.md) set up a test to find out: small
tasks on Sonde's example applications, given to fresh agents that have only Sonde's
tools. We ran it twice on 3 December 2026. In short: the first run found a bug that hid
half of many tools' answers from the agent; with that fixed, a list a quarter smaller did
as well as the full one, and Sonde now uses it.

The transcripts are kept privately; this page has the results.

## What we did

- **13 tasks** on the widgets and Quick demos, `acme-orders`, `parts-bin` and the Chores
  application (`tests/tool-list/tasks.py`): read a table, find a row and act on it, type
  and click, read the log, run a menu command, see what changed, find what takes a click,
  explain a size, catch a message shown briefly, name a signal, read QML state, open a
  chart, and the Chores application's open count. Each prompt is written as a person
  would write it, with no tool names. A script checks the answer, the application's state
  afterwards, or both.
- **Agents with only Sonde's tools.** Each run is a fresh `claude -p` (Claude Code
  2.1.311) in an empty folder, with Sonde as its only MCP server and no built-in tools,
  so it can't read the source.
- **One model, two versions of the list.** Haiku 5.5, one run per task and version:
  - **A:** the list as it was, 29,357 bytes;
  - **B:** each tool's description cut to its first sentence and each argument's to a
    few words, 21,448 bytes.

  Opus and Sonnet were to run only the tasks Haiku failed (design 0039, decision 4).

## Results

| | First run | After design 0040 |
|---|---|---|
| A passed | 11 / 13 | 12 / 13 |
| B passed | 9 / 13 | **13 / 13** |
| Tokens, A / B | 1.87 M / 1.45 M | 1.31 M / 1.18 M |
| Tool calls, A / B | 136 / 130 | 110 / 108 |

Tokens are input (most of them the cached tool list) and output together. Every run
used a tool that answers its task.

## What the first run found

**The agent saw only part of many tools' answers.** A Sonde tool's result has text and,
for 18 tools, structured content. Claude Code gives the model the structured content
when there is one, and drops the text. Those tools put their answer in the text and only
a summary in the structured content. So:
- `event_read` showed the agent how many events there were, never what they said. The
  task "what did the warning say?" took 7 to 11 calls, and one agent gave up.
- `model_locate`'s hint ("click it with `input_click` in this window at...") was lost;
  one agent clicked in the table's own coordinates and restocked the wrong part.
- The notes that say an object spec matched several objects never reached the agent.

Design [0040](../design/0040-what-the-model-sees.md) fixed it: the structured content is
now the one source, Sonde writes the text from it, and what a tool says beyond its data
is the `$message` field. After it, the warning task took one call.

**The checks had a fault of their own.** The chart task's check looked for the stock
chart's title; both agents had opened a working chart with a title of their own.

## After the fix

- **B passed everything A did,** with 10% fewer tokens and a few fewer calls. By the rule
  fixed before the run, B is adopted (below).
- **The one failure (`lowest-stock`, A)** was a misread table: the agent answered the part
  with 3 pieces, not the one with 2. The parts-bin model repeats every role of a row in
  each of its cells, so the table is five times longer than it looks; `model_read` now
  says so and suggests `roles`, but this agent read all of it anyway. B read the same table
  and got it right, so with one run each this says more about Haiku than about the list.
- **Clicking a check box by object can miss it.** `input_click` with only an object clicks
  its centre, which on the widgets demo's check box is past the end of its label, where
  Qt ignores the click. Both `greet` agents noticed and clicked again near the box, but
  had already greeted once without shouting.
- **Small slips the errors put right:** agents passed `window` to `model_read`, and
  guessed role names (`done`, `CheckStateRole`); the error listed the arguments or roles,
  and the next call worked. Once, Claude Code refused `window_screenshot` as "no such
  tool" in a run where it was listed.
- **14 tools were never called,** among them `input_drag`, `layout_overflow`,
  `qml_binding` and `window_resize`. No task needed them, so this says nothing against
  them; it is not a reason for a smaller "core" list (version C in design 0039).

## Does the order of the list matter?

Claude Code sorts a server's tools by name before the model sees them, so
Sonde's order (design [0041](../design/0041-the-order-of-the-tool-list.md))
doesn't reach it. To test the order anyway, a build that was never merged
prefixed Sonde's tools `t01_` to `t38_`, in 0041's order (P) or reversed (R),
with every tool name in the text rewritten to match. Both arms passed 12 of
13 tasks, failing the same one the same way, and, leaving out one run in
which the agent wrote its own chart window, used the same tokens and calls to
within 1%. The order changed only the first call: `window_list` in 10 of 13
runs when it came first, 6 when it came last. The order nudges where an agent
starts; on these tasks it changed nothing it achieved.

## The tools no task covered (design 0072)

On 2026-12-09, phase 1 of [design 0072](../design/0072-instructions-that-point-to-tools.md)
added seven tasks on the tour's application, for tools no earlier task needed:
`layout_overflow`, `window_resize`, `state_record`, `signal_trace_start`, `qml_binding`,
`app_stall_arm` and `app_handover`. Each ran on Haiku twice: with the server's
instructions (A), and without them (N), as a client that ignores them gives the model.

| Task | Version | Passed | Expected tool used | Calls |
|---|---|---|---|---|
| overflow | A / N | yes / yes | yes / yes | 6 / 4 |
| small-window | A / N | yes / yes | yes / yes | 5 / 5 |
| stutter | A / N | yes / yes | **no** / **no** | 11 / 14 |
| what-fired | A / N | yes / yes | yes / yes | 7 / 18 |
| binding | A / N | yes / yes | yes / yes | 16 / 12 |
| frozen | A / N | yes / yes | yes / yes | 7 / 9 |
| hand-over | A / N | yes / yes | yes / yes | 1 / 1 |

What it shows:
- **Every task passed, with and without the instructions,** so no task went on to Sonnet
  or Opus. The tools' own descriptions were enough to find them.
- **The one tool not used is `state_record`.** Both agents timed the items another way:
  A from `itemProcessed` signals (`signal_watch`), N from the worker's log lines. Both got
  300 ms right, from all 30 items. The worker's objects live on another thread, which
  `state_record` can't read, and `state_wait`'s refusal pointed A to `signal_watch`. Their
  route fits this application better than the one the task had in mind.
- **The longer runs were not lost:** each began with `window_list` and `object_tree`, and
  `binding`'s agents found `qml_binding` by their third call, then checked the cause by
  moving the slider. `what-fired` N took 18 calls because clicking the toolbar's Add
  action by object failed (see [rough edges](../rough-edges.md)), and it added the item a
  second time. The design's rule, more than twice the route's calls, counts those first
  calls against the agent, so it flags most runs; read by what was done, none was a
  search for the tool.
- **The instructions made no clear difference.** N used fewer tokens in, since it has no
  instructions to read, and did as well.

The runs cost about 1.6 M tokens, most of them cached.

With the events paragraph the design then added, the 13 earlier tasks ran again on Haiku:
12 of 13 passed, for about 1.2 M tokens. `lowest-stock` failed: the agent read the 10 µF
capacitor's 3 as the lowest stock, not the 7805's 2, though `model_read` gave the 2. It
failed in 6 of 7 runs, with the instructions or without them, and on a build from before
the day's changes, so the instructions are not the cause. The reply repeats every custom
role in every cell ([rough edges](../rough-edges.md)); design
[0087](../design/0087-roles-a-row-repeats.md) measured why: the custom roles beside
`display`, not the reply's size.

## What changed in Sonde

- **Design 0040:** results as above.
- **Version B is Sonde's list.** Sonde's own tool descriptions are now B's text, written in
  the source, plus four sentences B had cut that are rules rather than detail:
  `action_list`'s "read the text before triggering anything that deletes, quits or
  overwrites", `ui_template_save`'s "trusted in this checkout only" and "save when the
  user asks for something reusable", and when to use `app_status`. An application's own
  tools are not shortened. The list's budget came down from 29,500 bytes to 22,000.
- **Clicking a check box by object** now clicks its box and label (fixed after
  the runs).

## Limits

- One model, one run per task and version: only clear patterns can be read from it, and
  a single pass or fail can be chance.
- The tasks need only some of the tools.
- Claude Code is the only client tried. What it shows the model from a result is what
  made design 0040 necessary; other clients may differ.

## Running it again

`tests/tool-list/README.md` says how. It needs a signed-in Claude Code, and the two runs
here cost about 3.3 M and 2.5 M tokens, nine tenths of them the cached tool list.
