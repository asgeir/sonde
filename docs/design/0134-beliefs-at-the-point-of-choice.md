# 0134: What an agent believes about a tool when it chooses one

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Report the application's drag, and let a drag hold on its way (0134)" (2026-12-20); "Say that input_drag carries an application's drag to the end, not that it drops it" (2026-12-20) |
| **Created** | 2026-12-20 |
| **Updated** | 2026-12-20 |
| **Related** | [0096](0096-guidance-that-reaches-the-agent.md) (guidance that reaches the agent), [0098](0098-checking-through-sonde.md) (checking through Sonde), [0122](0122-guidance-agents-find.md) (how to tell whether guidance made a difference), [0123](0123-guidance-agents-reach.md) (guidance that reaches agents), [0130](0130-what-an-input-changed.md) and [0131](0131-what-an-input-logged.md) (what an input's reply says) |

## Summary

In a second field test with KDE applications, agents that had Sonde used it to read
state, but at three kinds of moment chose something else: they drove a drag with
xdotool, believing `input_drag` couldn't start a real one; they pressed shortcuts with
xdotool, unsure `input_keys` fires them; and they waited with `sleep` between steps,
though they could quote the rule against it. Part of that was the test's own set-up,
which told agents to drive the application with xdotool before it mentioned Sonde. This
document separates what the set-up caused from what Sonde can fix, and proposes for the
rest that the fact an agent needs is where it chooses: a platform fact in
`input_drag`'s description, proof in its reply that a drag started and where it dropped,
a way to pause during a drag, and the wait advice where the agent drives the
application. It proposes measuring each against the field test's counts.

## Motivation

The second KDE field test (private, like the first; summarised here without its bugs)
gave twelve runs with Sonde injected and the `sonde` skill installed. From their
transcripts, each moment where a Sonde tool was the obvious next step and the agent did
something else was classed by the agent's reason at the time: an *unchecked belief*
(something false or untested about Sonde), a *known rule not followed* (the skill or the
instructions say it, and the agent didn't), or a *real gap* (Sonde can't do it). There
were 12, 27 and 7.

- **The drag.** All three runs on a drag-and-drop bug drove the drag with xdotool, each
  saying `input_drag` "probably" sends synthetic events that wouldn't start the
  application's drag. None tried it. Its description, "Press, move in steps, and
  release: for sliders, scrollbars, splitters, selections and dragging items", says
  nothing about a drag the application starts with `QDrag::exec()`. The skill's
  `references/driving.md` says such a drag is dropped where Qt runs the drag loop
  itself, as on X11 (the test's platform), and not on Windows or macOS. None read it.
  Behind the belief was also a real gap: the bug needed the pointer held over a button
  until a menu opened under it, and `input_drag` has no pause.
- **Shortcuts.** One run pressed every key with xdotool, unsure that `input_keys` fires
  shortcuts. Its description ends "Fires shortcuts as a real key", and its reply names
  the action a shortcut reached (`(shortcut) QAction …`), so the fact was there and the
  proof would have been, after one call.
- **Waiting.** Every run that drove the application from outside Sonde slept between
  steps, about 75 times in one run. Three places say not to: the server's instructions
  ("use state_wait … rather than sleeping"), `state_wait`'s description, and the skill
  ("never with `sleep`").

**The set-up's part.** The test's `CLAUDE.md`, the same in both arms, has a "Drive it"
line, `./kde x ...` runs `xdotool` with examples, before the section on Sonde. An agent
told how to drive the application drives it that way, and xdotool's commands return at
once, so it sleeps after each. Most of the shortcut and waiting moments follow from that
line, not from a belief about Sonde. The drag moment doesn't: those runs knew of
`input_drag`, loaded its schema in one case, and chose against it for a stated reason.

### Goals

- An agent that considers a Sonde tool for something it can do has the fact that
  decides it at hand, in the description it reads when it chooses, without opening a
  reference.
- A reply proves what the tool did, in the terms the agent doubted: that a drag started,
  where it dropped, which shortcut fired.
- A drag can do what a person's does: stop over a target until it reacts.
- Each change is measured by 0122's rule, against the field test's counts, with the
  set-up's part measured apart.

### Non-goals

- Words meant to persuade ("reliable", "real"). A description states facts; trust has to
  come from the facts being right and the replies proving them.
- Replacing other drivers. Where an agent must use another tool (a drag from another
  process, a system dialog), it should; the advice is how to wait when it does.
- The `sonde` command's message when it can't connect in a container, which two runs hit
  first: it is a rough edge of its own, fixed in the command.

## Prior art

### The MCP specification

Checked 2026-12-20:

- **The tools page of the draft specification**
  ([server/tools](https://modelcontextprotocol.io/specification/draft/server/tools)):
  a tool's `description` is "human-readable description of functionality", with no
  rule for its content. The only advice on what to say is in the non-normative stateful
  tools section: a handle's lifetime should be stated in the creating tool's
  description. Results have no field for guidance or a next step; the nearest is that
  an execution error should carry feedback the model can use to retry. *Used:* the
  facts go in the description's text and the reply's text, as Sonde does already.
- **Tool annotations** (`readOnlyHint`, `destructiveHint`, `idempotentHint`,
  `openWorldHint`, `title`, in the
  [schema](https://modelcontextprotocol.io/specification/draft/schema)): about effects
  and trust in the server, not about where a tool works. *Not suitable.*
- **The tool annotations interest group's drafts**
  ([experimental-ext-tool-annotations](https://github.com/modelcontextprotocol/experimental-ext-tool-annotations)):
  `data-labels` and `action-metadata`, about where data goes and what effects an action
  has. Nothing about platforms or reliability. *Not suitable.*
- **SEP-2487**, "Add execution.requirements field to Tool for preconditions"
  ([PR 2487](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2487)), a
  draft needing a working group's support. A machine-readable precondition could one day
  say "drops a QDrag on X11 only", but a client would have to show it to the model, and
  none does. *Watched.*
- **SEP-3313**, structured tool-failure classification
  ([PR 3313](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/3313)),
  draft: for errors, not for what a successful call did. *Not suitable.*
- No SEP or extension found that gives results a "next step", or tools a platform
  statement. The [SEP survey](../research/mcp-seps-2026-12.md) lists nothing more.

### Elsewhere

- **Playwright's MCP server,** as 0130 read it: after an action its reply gives the
  page's new state, so the agent sees the effect without asking. Proof in the reply.
  *Used,* as 0130 already does.
- **Sonde's own replies** already prove most of what agents doubted: an input names the
  objects that received it ([0008](0008-input-delivery-reports.md)), what it changed (0130), what it logged (0131), and a
  key that became a shortcut. A drag is the exception: its reply doesn't say whether the
  application started a drag or where it dropped.

## Decisions

### D1. Which findings to act on

- **A (recommended): the drag now; shortcuts and waiting after measuring without the
  set-up's xdotool line.** The drag moment came from a gap in what `input_drag` says and
  does, which the set-up didn't cause. Shortcuts and waiting mostly followed the "Drive
  it" line; changing Sonde for them now would measure Sonde's change and the set-up's
  together, and the fact for shortcuts is already in the description and the reply.
- B: all three now. Quicker, but the next round couldn't tell which change helped, and
  the shortcut and waiting changes may be answers to the set-up rather than to Sonde.
- C: none until a round with a set-up that doesn't name xdotool. Cleanest, but leaves a
  gap the evidence already shows (the drag's missing fact and missing pause).

*Decided (2026-12-20):* A, as recommended.

### D2. What `input_drag`'s description says about a drag the application starts

- **A (recommended): one clause with the platform fact.** "A drag the application starts
  (QDrag) is dropped too, except on Windows and macOS." The three runs doubted exactly
  this; it's the fact that decides the choice, and an agent knows its platform. About
  70 bytes, past the tool list's budget (23,670 of 23,700 bytes now), so the budget
  rises by that much, as 0063, 0087 and 0125 raised it, or words come out of
  `input_drag`'s other text ("for sliders, scrollbars, splitters, selections and
  dragging items" can lose "selections").
- B: a pointer to the reference ("see references/driving.md"). Cheaper in bytes, but the
  runs didn't open the reference they had; a pointer asks for the same step.
- C: nothing in the description; rely on D3's reply. Proof after the first call helps
  only an agent that makes it, and these didn't.

*Decided (2026-12-20):* A, as recommended.

### D3. What `input_drag`'s reply says about the drag

- **A (recommended): whether the application started a drag, and where it ended.** The
  delivery recorder ([0008](0008-input-delivery-reports.md)) also follows the drag events Qt sends to the targets:
  `DragEnter`, `DragMove`, `Drop`, and `DragLeave`. The reply adds a line: "The
  application started a drag; dropped on `QListView#places`, accepted (copy)", or
  "ignored by …", or "No drag started: pressed, moved and released." From public events
  only, on the platforms where the drop is delivered; on Windows and macOS the line says
  the drag's loop wasn't driven, as the guide does.
- B: only "a drag started" or not. Half the proof: whether it dropped where the agent
  meant is what it checks next, with a screenshot.
- C: nothing; the agent reads state afterwards. As now.

*Decided (2026-12-20):* A, as recommended.

### D4. A pause during a drag

- **A (recommended): `via`, a list of points the drag passes through, each with an
  optional `holdMs`.** `{"object": "a.txt", "via": [{"object": "arrowButton", "holdMs":
  800}], "toObject": "menu/Home"}` moves to the arrow, stays until a menu opens, then
  moves into it and drops. The bug needed both: a pause over one target, then a move to
  another that appears during the pause. A point is an object or `x`, `y`, like the
  ends. The hold runs the event loop (as the drag's steps already do, inside the
  application's own drag loop), so timers and hover menus react.
- B: `holdMs` only, at the end before the release. Smaller, but can't reach a target
  that the pause makes appear.
- C: separate press, move and release tools, so the agent can call `state_wait`
  between. The most flexible, but three tools against the budget, and a button left
  pressed if the agent stops halfway.

*Decided (2026-12-20):* A, as recommended.

### D5. Where the wait advice goes

Only if D1 is B, or after the measurement in D6 shows waiting is still Sonde's to fix
once the set-up no longer names xdotool.

- **A (recommended): say why no wait is needed after Sonde's inputs, and how to wait
  after another driver's.** The instructions' wait sentence gains "an input's reply
  comes when the application is still, so nothing needs waiting for after it", which no
  text says today, though 0130 built it. The skill's "Drive" step adds: when another
  tool drives the application (xdotool, a test script), wait in the same script with
  `sonde state_wait '{…}'`, not `sleep`. The second meets the agent in the shell
  script where it sleeps.
- B: a line in every input's reply. It reaches the agent at the moment, but only when it
  uses Sonde's input, which is when it needs it least, and it costs tokens on every
  call.
- C: leave the three existing mentions as they are.

*Deferred (2026-12-20):* by D1's answer, until D6's first step shows whether waiting is still Sonde's to fix.

*Decided (2026-12-20):* A, as recommended, after D6's first step met its rule: in all six
runs the agent drove with xdotool where a Sonde input would have done, and slept after it
(see D7 for what it found).

### D6. How to tell

- **A (recommended): two steps, each against the field test's counts.** First the
  set-up alone: the Sonde arm of the two bugs with the most moments (the drag bug, and
  the shortcut bug), three runs each, with the "Drive it" line naming Sonde's input
  tools first and xdotool for what they can't do. That measures the set-up's part.
  Then, with D2 to D4 built, three runs of the drag bug again. Counted from the
  transcripts as before: inputs sent with xdotool, `sleep` calls, whether `input_drag`
  was tried, and the three kinds of decision point. Made a difference, by 0122's rule:
  `input_drag` tried in at least two runs of three, against none of three.
- B: one round with everything changed. Half the runs, but no way to tell the set-up's
  part from Sonde's.
- C: a synthetic task, a drag to a menu that opens on hover, in an example. Cheaper and
  repeatable, and worth adding to 0122's tasks; but it can't tell whether a real
  application's agent believes the description, which is what the field test showed.

*Decided (2026-12-20):* A, as recommended.

### D7. When a reproduction fails, the input path is blamed first

Added after D6's first step. With "Drive it" naming Sonde's input tools first, two of
three runs on the shortcut bug began with them (23 inputs each), and moved to xdotool
when the bug didn't reproduce. One said why at the moment: "Synthetic keys go through
cleanly; I'll retry with real X key events (xdotool), since shortcut resolution could
differ". It found afterwards that both behaved the same; the other later reproduced the
bug with a step its Sonde attempts hadn't had. The reply had shown the shortcut reaching
`QAction#edit_find`, so proof in the reply didn't settle the doubt: the doubt was about
what the input path leaves out, which no text says where the agent chooses.

- **A (recommended): say in the skill's "Drive" step what Sonde's input shares with the
  platform's and what it skips.** One sentence: Sonde's input enters Qt where the
  platform's events do (the QtGui entry points QtTest uses), so focus, shortcuts, popups,
  modality and event filters see the same events; it skips the window manager and the
  platform's focus, and drives a drag only where Qt runs the drag loop. Then: when a
  reproduction fails, change the steps before the driver. `references/troubleshooting.md`
  ("Limitations") has the facts already, unread.
- B: the same sentence in `input_click`'s and `input_keys`'s descriptions. It meets the
  agent when it reads the tool, but costs the tool list's budget in every session, and the
  doubt came when the reproduction failed, long after the description was read.
- C: nothing more. The replies already name what received the input; that didn't settle
  it here.

*Decided (2026-12-20):* A, as recommended.

## Design

Assuming the recommendations:

1. **Measure the set-up's part first** (D6, step one): rerun the Sonde arm of two bugs
   with "Drive it" naming `input_click`, `input_keys`, `input_text` and `input_drag`
   first, and xdotool for the rest.
2. **`input_drag`'s description** gains "A drag the application starts (QDrag) is
   dropped too, except on Windows and macOS." The list's budget rises by what it costs,
   recorded in `test_catalogue.cpp` with this document's number.
3. **`input_drag`'s reply** adds the drag line: started or not; where it was dropped,
   and whether it was accepted and as which action; or, on Windows and macOS, that the
   application's drag loop isn't driven. The structured content gains `drag`:
   `{"started": true, "droppedOn": "…", "accepted": true, "action": "copy"}`.
4. **`input_drag` takes `via`:** up to ten points (`object`, or `x` and `y`), each with an
   optional `holdMs` (at most 10,000), passed in order between the start and the end. The
   recorder notes it in the reply ("held 800 ms over … ; a QMenu opened").
5. **The guides:** `tools.md` and `references/driving.md` describe `via` and the drag
   line; `features.md` gets a line; the skill references are regenerated.
6. **The wait advice** (D5): the instructions' wait sentence says an input's reply comes
   when the application is still, so nothing needs waiting for after it; the skill's
   "Drive" step says to wait with `sonde state_wait '{…}'` in a script that drives the
   application with another tool.
7. **What the input path shares and skips** (D7), in the skill's "Drive" step.
8. **Measure again** (D6, step two): three runs of the drag bug and three of the shortcut
   bug, counted as step one was.

## Alternatives considered

- **A "trust" paragraph in the instructions,** saying Sonde's inputs are real Qt events,
  as reliable as a person's. Instructions every session pays for, in the kind of words
  the non-goals rule out, and nothing in the evidence says agents lacked a general
  assurance: they lacked particular facts.
- **Make xdotool unnecessary by detecting it**, for example noticing input that didn't
  come through Sonde and saying so in the next reply. It answers the waiting moment
  after the fact, and it would flag a person's own input too.

## Open questions

- Whether a drag Qt runs itself is dropped on Wayland as on X11. `driving.md` names X11
  only. To be checked under a Wayland compositor before D2's clause names it, or left as
  "except on Windows and macOS" if Wayland drops it too.
- Whether the shortcut run's doubt would have survived a set-up that didn't name
  xdotool. D6's first step answered it: the doubt went with the set-up's line.

## Implementation notes

From "Report the application's drag, and let a drag hold on its way (0134)" (2026-12-20):

- **Whether the target accepted the drop** comes from `QDrag::actionChanged()`: what the
  target under the pointer accepted on the drag's last move, as the platform's drag
  cursor shows it. Qt gives no public way to read a `Drop` event's answer after the
  target has handled it. A target that accepts the moves and then refuses the drop
  itself would be reported as accepting; none in Qt's own views does.
- **The QDrag is found** among the objects created during the drag (their `ChildAdded`
  events, at most 1,000), once a drag event or a step has let its constructor finish:
  QtGui has no signal for a drag starting.
- **The lines are worded** "No QDrag started: the application got a press, moves and a
  release." and "The application started a drag (QDrag); dropped on …, accepted (copy).",
  close to D3's. A drag that ends with no drop says "it ended without a drop", and one
  dropped where no widget or item takes drops says "dropped where nothing takes drops".
- **A hold's line** says how long and where ("Held 800 ms at …"), not what opened: the
  reply's list of windows that opened (0092, 0130) already names a menu.
- **The steps of a drag are delivered from timers after a hold,** not from a nested
  event loop of Sonde's own: that loop would have answered the call early, as a dialog's
  does, and Sonde's other recorders ignore events in deeper loops. The answer for a
  nested loop is paused while a hold runs and armed again after it, so a drop that opens
  a menu with `exec()` is still answered from inside it.
- **Found by checking in Dolphin (X11):** a drop that opens a menu with `exec()` was
  answered early, naming the folder menu the hold had opened and saying the rest of the
  call's events waited, though all had been delivered. The answer for a nested loop now
  names the newest popup, and says all events were delivered when the last one was. A
  drop on a view's `qt_scrollarea_viewport` is named by the view, as the delivery report
  names it.
- **`via`'s moves** are `steps` moves on each leg, not shared out over the whole drag.
- **The skill has no "Drive" step:** D5's script line and D7's sentence went into a new
  "Drive it with the input tools" item under "Running it".
- **The budgets:** the tool list rises by 200 bytes to 23,900, for the description's
  clause and `via`; the instructions by 39 to 2,972.
- **D2's wording was misread.** In D6's second step, two of the three drag runs read
  "is dropped" (the description) and "they drop a drag" (the skill) as "discarded", and
  drove the drag with xdotool; the third used `input_drag` with `via` and called it the
  most helpful tool. Reworded in "Say that input_drag carries an application's drag to
  the end, not that it drops it" (2026-12-20): such a drag "is carried to the end and
  released there", within the same budget.
- **D6's second step, measured again after the rewording:** three runs of the drag bug,
  with Sonde and the skill from "Say that input_drag carries an application's drag to
  the end, not that it drops it". All three tried `input_drag`, every time with `via`,
  against one of three before the rewording and none of three in the field test; D6's
  rule (two of three) is met. One run drove the whole bug with it and waited with
  `state_wait` (4 calls, 5 `sleep`s). The other two moved to xdotool for reasons Sonde
  gave them: the report's drag came from another application, which the skill says
  `input_drag` can't start, and on X11 the in-app drag's release closed the menu the
  report says stays open. `sleep` calls fell from a mean of 61 in the field test to 37.
  None of the fixes, in any round, closed the menu for drops outside it, which KDE's
  fix does: the change was in what the agents chose, not in what they found.
- **What the runs asked for next,** in [rough-edges.md](../rough-edges.md): `via` and
  `toObject` can't name a popup the hold opens; "No QDrag started" gives no reason when
  the same steps had started one; gdb stops on the stack samples' signal; a crash shows
  only as "not running".
- **Checked on** the `minimal` platform, which runs Qt's own drag loop as xcb does (a
  new test holds over a spot until a hidden target appears, and drops on it), and
  `offscreen` for a drag with no QDrag.

"Count a drag's settle time from its last step" (2026-12-23):

- **A drag that is slow to start isn't one that hangs.** The time until an answer from a
  nested loop counted from the press. When the application took longer than that to begin its
  drag, the drop and the answer came in the same turn of the drag's loop, and the reply said
  that the loop was still running. It counts from the last step delivered now.

## References

- `src/gui/inputtools.cpp` (`mouseDrag()`, `deliverDragSteps()`, the tool's
  description), `src/gui/inputtools_p.h` (`DeliveryRecorder`),
  `src/gui/keyboardtools.cpp` (`input_keys`), `src/core/statetools.cpp` (the wait
  sentence of the instructions)
- `tests/gui/test_catalogue.cpp` (the budget)
- `docs/guide/tools.md`, `templates/skills/sonde/SKILL.md`,
  `templates/skills/sonde/references/driving.md`
- [docs/rough-edges.md](../rough-edges.md): the entries of 2026-12-19 on `input_drag`
  and the wait rule
