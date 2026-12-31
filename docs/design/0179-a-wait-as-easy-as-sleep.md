# 0179: A wait as easy as sleep

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Wait for the application to be still after input from elsewhere (0179)" (2026-12-31), "Count a key a shortcut took as input" (2026-12-31); measured 2026-12-31 |
| **Created** | 2026-12-31 |
| **Updated** | 2026-12-31 |
| **Related** | [0134](0134-beliefs-at-the-point-of-choice.md) (what an agent believes about a tool; the wait advice where the agent drives), [0130](0130-what-an-input-changed.md) (what an input changed), [0092](0092-tools-that-do-what-they-say.md) (the settle time), [0096](0096-guidance-that-reaches-the-agent.md) and [0123](0123-guidance-agents-reach.md) (guidance that reaches agents), [0122](0122-guidance-agents-find.md) (how to tell whether guidance made a difference), [0027](0027-tool-names-and-token-cost.md) (the tool list's cost) |

## Summary

Agents that drive an application with another tool, such as xdotool, sleep after each
input before they look, though three places tell them not to. They do it because `sleep`
asks nothing of them, and every Sonde wait asks them to name what they are waiting for,
which after a keystroke they often don't know. This document proposes a wait that asks
nothing either: `state_wait {"still": true}`, and `sonde settle` in a shell, which return
once the application has handled the input it received and is still, by the rule Sonde's
own inputs already use, and say what input arrived.

## Motivation

The rough edge of 2026-12-19, "the skill's 'wait with `state_wait`, never with `sleep`'
is known and not followed", came from the second KDE field test (private; summarised here
without its bugs). 0134 found that most of its waiting followed from the test's set-up,
which told agents to drive with xdotool, and added the advice where the agent drives (the
skill's "Drive it with the input tools" item: in a script that drives with another tool,
wait with `sonde state_wait '<json>'`). Its measurement after that change still counted a
mean of 37 `sleep` calls a run, against 61 before.

Counted again for this document across all the KDE runs' transcripts, up to each run's
interview: the 67 runs with Sonde slept 2,362 times, the 61 without it 1,634 times. Sonde
didn't reduce sleeping; per run it rose (35 against 27), as those runs also slept before
Sonde's reads. By what came just before and just after each `sleep` in the runs with
Sonde:

| Before the sleep | After it | Sleeps | Share |
|---|---|---:|---:|
| an input (xdotool) | a look (screenshot, log, a Sonde read) | 652 | 28% |
| an input | another input | 385 | 16% |
| starting the application | anything | 380 | 16% |
| other (the test's shell, gdb, nothing) | anything | 945 | 40% |

The first row is the case this document is for: the agent has sent an input and wants to
look once the application has reacted. `state_wait` can't be used there without knowing
what will change, and the point of looking is often to find out. `sleep 1` (the commonest
length, 834 times) needs no knowledge, and the agent writes it in the same shell line as
the input. Every wait Sonde offers costs a JSON condition the agent can't fill in, so the
advice loses, however often it is repeated.

Sonde already knows when the application is still after an input: its own inputs reply
then (0092, 0130), after a settle time with no further input and nothing scrolling. It
doesn't offer that wait for input it didn't send.

### Goals

- A wait that needs no condition, for "the application has handled what I just sent",
  as cheap to write in a shell line as `sleep`.
- Proof in its reply that the input arrived, and where, which a screenshot after `sleep`
  doesn't give.
- A measurement of whether agents use it in place of `sleep`, by 0122's rule.

### Non-goals

- **Sleeps between inputs** (the second row). Many pace a gesture: a hold over a button
  until a menu opens, a drag's steps. `input_drag`'s `via` and hold (0134) cover the
  gestures Sonde can make; the new wait works between inputs too, but isn't argued for
  there.
- **Sleeps after starting the application** (the third row). They follow the test's own
  start script; `sonde start` already waits until Sonde listens.
- **A wait for work the application does in the background** (a thread, a network
  reply). "Still" here is about input; a background job needs `state_wait` or
  `event_wait` on what it changes, as now.
- The 2026-12-12 rough edge (the skill not loaded before saying a change works), which
  needs a field test, not code.

## Prior art

### The MCP specification

Checked 2026-12-31: the 2025-11-25 revision's tools page, its progress utility, the draft
Tasks extension, and the SEPs, by a search of the specification repository's pull
requests and issues for "idle", "quiescence", "settle" and "wait for condition", with
[the December survey](../research/mcp-seps-2026-12.md) as the starting point.

- [Tools](https://modelcontextprotocol.io/specification/2025-11-25/server/tools):
  nothing. It covers listing, calling and errors; its only timing advice is that clients
  should time calls out. *Not suitable.*
- [Progress](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/progress):
  related but different. Notifications about a request in progress, not a way to wait
  for the state of something else. *Not suitable.*
- [Tasks](https://modelcontextprotocol.io/specification/draft/basic/utilities/tasks)
  (SEP-2663, an extension): related but different. A handle for long work the server
  itself runs, polled by the client. A settle wait is short and blocks for under a
  second. *Not suitable;* watched in the survey for `event_wait` on `handover`.
- [SEP-1391](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1391)
  (long-running operations, closed) and
  [SEP-1686](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1686)
  (Tasks, accepted): the same idea as Tasks. No proposal concerns waiting until a server's
  application is idle, or telling a client to wait rather than sleep.

Verdict: nothing in MCP targets it; it is Sonde's to provide, as a tool argument.

### Elsewhere

- **Espresso's idling resources**
  ([Android](https://developer.android.com/training/testing/espresso/idling-resource)):
  Espresso waits before each action until the main thread's queue is empty and every
  registered idling resource is idle; `UriIdlingResource` also wants its counter at zero
  for a time. The application must register what Espresso can't see. *Used* for the
  idea of a quiet period, not the registration: Sonde waits for input it sees arrive.
- **Playwright** ([actionability](https://playwright.dev/docs/actionability),
  [`waitForLoadState`](https://playwright.dev/docs/api/class-page#page-wait-for-load-state)):
  it waits before each action until the element is stable ("at least two consecutive
  animation frames") and enabled, so tests rarely wait at all. Its `networkidle`, no
  network for 500 ms, is the nearest to "settled", and its documentation says not to
  test with it. *Used* as a warning: a quiet period proves the application is quiet, not
  that it is right, so the wait reports what it saw, and the guide says to check the
  result with a read.
- **Qt Test** ([QTest](https://doc.qt.io/qt-6/qtest.html)): `qWait` waits a fixed time
  while processing events; `qWaitFor` polls a condition. The same split as `sleep` and
  `state_wait`. *Not suitable* as a model for an agent that can't name the condition.
- **Squish** ([`snooze`](https://doc.qt.io/squish/snooze-function.html),
  [API](https://doc.qt.io/squish/squish-api.html)): `snooze` sleeps, and the
  documentation calls `waitForObject` "usually more robust". Squish, like Sonde today,
  says so and offers only the conditional wait. *Not suitable;* the field test is
  evidence that saying so isn't enough.

## Decisions

### D1. What an agent gets in place of `sleep`

- **A (recommended): a wait for the application to be still, as `state_wait`'s
  `"still": true`.** No condition to name; it returns once the input the application
  received has been handled. An argument costs the tool list far less than a tool (the
  list is 3 bytes under its budget), and `state_wait` is where an agent that knows the
  advice already looks.
- B: a tool of its own, such as `app_wait_still`. Easier to find in the list, but a
  tool's name and description cost about 200 bytes, which would mean cutting another's.
- C: better advice only. 0134 tried that; the sleeps fell from 61 to 37 a run, and the
  first row's case is unchanged, because the advice still asks for a condition.

*Decided (2026-12-31):* A, as recommended.

### D2. What "still" means

- **A (recommended): the rule Sonde's inputs use.** Wait `settleMs` (100 by default, as
  for the inputs) with no input event delivered to any window, starting again at each
  one, then until no view is scrolling, as an input does (up to its 3 s). An input
  that is still on its way when the call arrives restarts the wait when it lands. It
  ignores what never ends, such as a blinking cursor or a busy indicator, which is why
  the inputs use it.
- B: also until nothing repaints. It would catch work that ends in a repaint, but a
  blinking cursor or a spinner repaints forever, so a wait in a window with a focused
  line edit would always run to its timeout.
- C: until the event loop has nothing queued. Timers make that rare, and it says nothing
  about input.

*Decided (2026-12-31):* A, as recommended.

### D3. What the reply says

- **A (recommended): the input it saw, where it went, and how long it waited.** "Still
  after 140 ms. Received: key press and release (Ctrl+F), to @0x… QLineEdit#search." Or
  "No input arrived; still after 100 ms." Plus what an input's reply adds when it
  applies: a view still scrolling, or a modal window waiting for an answer. In the
  structured content, `waitedMs` and `received`. This is the proof a screenshot after
  `sleep` doesn't give: whether xdotool's input reached the application at all, and
  which object took it.
- B: also what changed since the call arrived, as an input's reply does. The input has
  usually been handled before the call arrives (xdotool returns once it has sent it, and
  `sonde` takes tens of milliseconds to start), so the changes would usually be empty,
  and an empty "Changed" would mislead.
- C: only how long it waited.

*Decided (2026-12-31):* A, as recommended.

### D4. The shell form, and where the advice goes

- **A (recommended): `sonde settle`, and the advice names it where the agent drives.**
  `sonde settle` calls `state_wait {"still": true}` and prints its reply, as short as
  `sleep 1` in a shell line: `xdotool key ctrl+f; sonde settle; …`. The skill's "Drive
  it" item changes its script advice to `sonde settle`, with `state_wait` for something
  the agent knows will change; `state_wait`'s description and the server's instructions
  name `still` in their wait sentence (the instructions are at their budget, so the
  sentence is reworded, not lengthened); `tools.md`'s "Waiting for the application"
  gains it. It is a new command, so 1.x allows it.
- B: no command; agents write `sonde state_wait '{"still":true}'`. Nothing new to
  document, but the JSON is what a shell line avoids.
- C: A, and a line in `templates/agent-instructions.md` too. Every project that copies it
  carries it, but that template is the project's own text, and the field test's failure
  was that its own "Drive it" line won.

*Decided (2026-12-31):* A, as recommended.

### D5. How to tell

- **A (recommended): three runs of each of 0134's two bugs, in its set-up.** The drag bug
  and the shortcut bug, with Sonde and the skill, as 0134's D6 ran them. Counted from the
  transcripts as here: sleeps after an input and before a look, and calls to `sonde
  settle` or `state_wait` with `still`. Made a difference, by 0122's rule: those sleeps at
  most half as many as in the same bugs' runs before, in two runs of three. Six paid
  runs; asked for before they run.
- B: one round of three runs. Half the cost, but one bug's set-up may be why.
- C: a synthetic task in an example, through the tour harness. Cheap and repeatable, but
  the tour's agent drives with Sonde's own inputs, which already wait, so it can't show
  the case.

*Decided (2026-12-31):* A, as recommended.

## Design

Assuming the recommendations.

**`state_wait {"still": true}`** (with `settleMs` and `timeoutMs`): Sonde's GUI module
installs an application-wide event filter for the call's length, which notes each
spontaneous input event (key, mouse, wheel, touch, tablet), its receiver and, for keys,
the key combination. A timer of `settleMs` starts when the call arrives and again at each
input event; when it runs out, the wait finishes as an input's does, once no view is
scrolling. `still` can't go with a condition (`object`, `exists`, `gone`): the call is
refused with a message naming what goes with what. The core module, without a GUI, has no
input to see, and answers after `settleMs` with "No input arrived".

The reply follows D3. Consecutive events to one receiver are grouped, as the inputs'
"Delivered to" lines are, and at most ten receivers are listed.

**`sonde settle [--ms N] [--timeout N]`** calls it, prints the reply, and exits 0, or with
the status of a failed call. It is listed under "Call tools" in `sonde --help`.

**The advice** as in D4 A. The instructions' sentence becomes, at the same length or less:
"To wait for the application, use state_wait: a property, an object, or still (after
input from elsewhere); or event_wait (a log line or signal). Never sleep."

### Tests

- An input event posted to a widget after the call arrives (a timer of 50 ms) restarts
  the settle: the reply names it, and `waitedMs` is at least 50 plus `settleMs`, compared
  with the time around the call.
- No input: "No input arrived", `waitedMs` at least `settleMs`.
- A view scrolling (a kinetic scroll started before the call) makes it wait until it
  stops, as `input_click` does.
- `still` with `object` is refused.
- `sonde settle` against an example, in the CLI tests.
- `tests/smoke/sweep.py` calls it against the application with worker threads.

## Alternatives considered

- **Make the inputs Sonde can't see visible by asking the agent to send them through
  Sonde.** That is 0134's finding about the set-up: when the project's instructions name
  xdotool, agents use it, and there are inputs Sonde can't send (a drag from another
  application, a key the window manager takes).
- **Shorten `sleep` for the agent, by a shell function or a hook.** It changes the agent's
  environment, which isn't Sonde's, and still gives no proof the input arrived.

## Open questions

- Whether `sonde settle` should also wait for the application to be running and
  listening, after `sonde start` in a script. `sonde start` already waits, so not
  unless the measurement shows sleeps there move to `settle`.

## Implementation notes

"Wait for the application to be still after input from elsewhere (0179)" (2026-12-31):

- **The reply's lines** are those of an input's "Delivered to": one per run of events to
  one object, the object the event reached first after its window. Characters typed run
  together as `text "Kiwi"`, other keys as `key Ctrl+A`, and a modifier pressed on its
  own isn't named, as the key it goes with names it: the first try, with xdotool-like
  input sent through Sonde's own tools while a wait ran, read "keys Shift+K, I, W, I,
  Control, Ctrl+A".
- **`sonde` leaves out** a still wait's `received`, `met` and `waitedMs` when it prints the
  reply, as the message gives each; `--json` keeps them.
- **The budgets.** D1 expected an argument to cost far less than a tool. The two
  arguments, `still` and `settleMs`, and the description's clause cost 219 bytes, 168
  after trimming their words, so the tool list's budget rises by 200 to 24,200, as
  0134's did. The instructions' wait sentence is reworded within their 2,972: "use
  state_wait (a property, an object, or still: after outside input) or event_wait (a log
  line or signal), never sleep."
- **The settle timer is precise:** a coarse timer may fire up to 5% early, and the reply
  said "still after 98 ms" for a settle of 100.
- **A timeout shorter than the settle,** with no input, says "Not still after N ms.":
  the quiet time hadn't passed.
- **Without the GUI module** nothing delivers input, so the wait answers after `settleMs`
  that none arrived.
- **What is left:** D5's measuring runs, asked for before they run.

"Count a key a shortcut took as input" (2026-12-31):

- **A shortcut's key reached no window.** Tried in the field test's image before the
  runs: with xdotool pressing a shortcut during `sonde settle`, the reply named only the
  keys around it. Qt tries shortcuts before a window sees the key, so a key a shortcut
  takes arrives only as a shortcut event, to its action. The wait now counts that as
  input, and names the action: `key Ctrl+N: QAction#addAction` on the tour.
- **D5 ran on one bug, not two.** Counting 0134's runs again found the case 0179 is for,
  a `sleep` after each xdotool input, only in the shortcut bug's: every one of 71 to 146
  inputs per run. The drag bug's runs drove with `input_drag`, whose reply already waits,
  and sent xdotool input 0 to 4 times. The maintainer chose three runs of the shortcut
  bug alone (2026-12-31).

The measurement (2026-12-31): three runs of the shortcut bug, in 0134's set-up, with
Sonde at "Count a key a shortcut took as input" and Claude Code 2.1.358, as the run before.
Counted from the transcripts before the interview: xdotool inputs, and how many a `sleep`
followed.

| | Six runs before (1.20.1 to 1.25.0) | Three runs with 0179 |
|---|---|---|
| xdotool inputs | 5, 111, 216, 146, 71, 102 | 0, 11, 34 |
| followed by `sleep` | 4, 111, 214, 146, 71, 101 | 0, 10, 23 |
| `sonde settle` | none | 0, 2, 3 |
| Sonde's input calls | 21 to 73 | 34 to 72 |
| Fixed, by KDE's check | 3 of 6 | 2 of 3 |

- **D5's bar is met in three of three:** a sleep after an input 0, 10 and 23 times,
  against 71 to 214 in five of the six runs before.
- **But mostly because the agents sent less input from outside,** not because they settled
  where they had slept. Of the xdotool inputs they did send, 91% and 68% were still
  followed by a `sleep`, against 99% before; Sonde's own input calls were no more
  frequent. Three runs can't say whether the advice's new words, or chance, made them
  reach for xdotool less.
- **Where `sonde settle` was used, it was used as meant.** One agent's script drove the
  application with xdotool and ran `sonde settle` after every step, several hundred times.
  Another settled after its first three clicks, then went back to `sleep 0.3` for a
  sequence of keys, and said in the interview that this went against the skill's advice.
- **What it leaves:** the rough edge stays open
  ([2026-12-19](../rough-edges.md)): a sleep between keys typed in one command is still
  the habit. The interviews' other wishes are rough edges of their own.

## References

- [docs/rough-edges.md](../rough-edges.md), 2026-12-19: the wait advice known and not
  followed.
- [0134](0134-beliefs-at-the-point-of-choice.md)'s implementation notes: its
  measurement after the "Drive it" advice.
- The KDE field tests' transcripts (private), counted with a script kept with them.
