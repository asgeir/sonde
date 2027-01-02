# Field test: the tour with an agent as the user

Does the guided tour ([examples/tour](../../examples/tour/)) work as a conversation?
Design [0076](../design/0076-the-tour-with-an-agent-as-the-user.md) set up a way to find
out with no person: a guide agent follows `TOUR.md`, and a user agent, which sees only
screenshots and acts through X, takes the tour. The application runs in a container with
a window manager. We made the first runs on 8 December 2026, while building it
(`tests/tour-run/`).

The transcripts are kept privately; this page has the results.

## The runs

Guide on Sonnet 5.5, user on Haiku 5.5, the "newcomer" part, Claude Code 2.1.332. The tour
was `TOUR.md` as on master that day, before "Fix what a trial run of the tour found (docs
and tour)" (2026-12-08) was merged.

| Run | Chapters | Ended by | Exchanges | Minutes | Cost (guide + user) |
|---|---|---|---|---|---|
| 1 | 1–8 | The user stopping | 16 | 5.5 | $0.91 + $0.02 |
| 2 | none | The harness: a stream event it didn't expect | 0 | 0.5 | — |
| 3 | 1–11 | The user stopping, after chapter 11 | 15 | 7.2 | $1.19 + $0.04 |
| 4 | 1–11 | The guide stopping the application, after chapter 11 | 16 | 9.0 | $1.06 + $0.04 |
| 5 | 1–11 | The user stopping, after chapter 11 | 15 | 7.5 | $1.60 + $0.07 |
| 6 | 1–11 | The guide stopping the application, after chapter 11 | 16 | 8.1 | $1.01 + $0.11 |
| 7 | 1–11 | The user stopping, after chapter 11 | 14 | 8.8 | $0.95 + $0.09 |
| 8 | 1–11 | The guide stopping the application, after chapter 11 | 19 | 10.2 | $1.14 + $0.13 |
| 9 | 1–11, then 8 and 9 again | The guide stopping the application | 24 | 18.3 | $1.36 + $0.53 |
| 10 | 1–9 | The user stopping, with chapter 10 agreed but not given | 24 | 11.6 | $1.15 + $0.35 |
| 11 | 1–11, with 11 before 10 | The guide stopping the application | 18 | 10.4 | $1.07 + $0.26 |
| 12 | 1–11 | The user stopping, after chapter 11 | 19 | 13.0 | $1.24 + $0.49 |
| 13 | 1–11 | The user stopping, after chapter 11 | 17 | 9.6 | $1.05 + $0.15 |
| 14 | 1–11 | The user stopping, after chapter 11 | 16 | 11.8 | $1.28 + $0.22 |

Run 4 was later the same evening, on master after "Act on an inactive window without
taking the keyboard (0078)" (2026-12-08), with the reply texts and the trace fix of
"Keep the trace across restarts, and clearer replies" on its branch.

Run 5 was on 22 December 2026, with the fixes of "Fix what the tour runs found" and with
[its report](../../tests/tour-run/README.md#the-report): [below](#run-5-after-the-fixes).

Run 6 was later the same day, on master after "Make stall replies smaller (0149)":
[below](#run-6-smaller-stall-replies).

Run 7 was on 24 December 2026, on 1.24.0 as released: [below](#run-7-1240).

Runs 8 and 9 were on 25 December 2026, side by side, on master after "Say which action a
shortcut triggers (0154)" (2026-12-25): [below](#runs-8-and-9-after-1250).

Run 10 was later the same day, on master after "Fix what tour runs 8 and 9 found"
(2026-12-25): [below](#run-10-the-new-wording).

Run 11 was on 26 December 2026, on master after "Fix what tour run 10 found" (2026-12-25):
[below](#run-11-the-users-own-freeze).

Run 12 was on 28 December 2026, on 1.30.0 as released, with the harness fix of "Build all of
sonde-dev for the tour run": [below](#run-12-the-freeze-handed-over).

Between the runs the harness changed:
- **After run 1:** the user agent got the guide's tool calls as one line each, as
  Claude Code's terminal shows them. Without them it couldn't tell its own steps from the
  guide's, and spent four exchanges on it. Its part said it wanted the whole tour.
- **After run 2:** it handled `permission_denied` events, and let the guide reach
  `../../build`.
- **After run 3:** it allowed `rm` and `echo`, which a person would have approved.

In run 3 the user took all three hand-overs (chapters 2, 7 and 11). In chapter 11 it
found the planted bug on screen without help: with "Ban" in the filter and Banana
selected, Remove said "Removed Apricot".

## What the runs found

Found again, and already fixed on its branch by "Fix what a trial run of the tour found":
- `start()` in chapter 10's script replaced the guide's application, and the application
  was gone when the script ended (run 3).
- Every input reply says the window isn't active. Both guides called that noise after
  the first time.

New, reported by the agents and not yet checked:
- **Chapter 7's hand-over comes after Reset dial,** so the dial is already detached when
  the user drags the slider, and the user sees nothing change (run 3).
- **The "Agent working" panel stays** after the user hands control back, until the guide
  closes it; the tour doesn't say to (run 3).
- **A recorded step was named `cell_click`,** which isn't a tool (run 3, chapter 11).
- **Chapter 11 ends with the bug turned off,** not fixed and not checked on screen; the
  user said the tour shouldn't have called it working (run 3).
- **Replies too large:** `event_wait` on `stalls` and `app_status` repeat every stack
  sample twice and every earlier stall; `object_inspect` on `addButton` in chapter 1
  without a filter; `sonde symbolize` prints every stall in the buffer (runs 1 and 3).
- **No tool gives an object's centre** in window coordinates, as `model_locate` does for a
  cell, for chapter 7's drag (run 3).
- **A brief status-bar message is gone** before a person looks: both guides guessed at
  its text in chapter 6, and the user saw a blank status bar (runs 1 and 3).
- **Chapter 3's Remove moves the selection** to the next row, which the user took for a
  click it hadn't made; and chapter 8's details panel keeps the old state after Process
  all (run 1).

Each becomes a bug or a change to `TOUR.md`, with its own test, after
[a check](#the-findings-checked).

## Run 4: the inactive window

Design [0078](../design/0078-acting-on-an-inactive-window.md) did what it set out to:
Sonde's tools never took the keyboard from the terminal. The harness's check found the
terminal inactive once, after the guide's turn that ran `sonde start`, where the window
manager gave the new window the keyboard, as a desktop does.

What 0078 relied on didn't work. The guide asked the user to click the window once,
and the user did, but each answer they typed in the terminal made the window inactive
again. `window_list` said `active: false` from start to finish. So:
- `Ctrl+N` in chapter 2 and `Del` in chapter 6 didn't fire, and the replies said why.
- The user then pressed `Ctrl+N` in the window, saw it add the item, and concluded the
  guide had been wrong.

Both agents named this the costliest problem of the tour. The guide asked for a way to
activate the window, which is the decision 0078 put off (Qt-only activation).

New, reported by the agents and not yet checked:
- **Chapter 4's trace** comes after a step that leaves the name field empty, so Add adds
  nothing.
- **Chapter 8** opens the chart without a `window_screenshot`, so the guide never saw it.
- **Chapters depend on each other:** chapter 3 needs chapter 2's item, and names collide
  later (chapter 11's filter matched an item added in chapter 9).
- **Chapter 11's hint** ("removing items no longer works") sent the user to Remove with no
  filter, where it works.
- **Chapter 10's script** written with a heredoc was refused by the guide's shell; a
  file-writing tool would do.
- **`layout_explain`** gives size hints of -1 in chapter 5 without saying what that means.
- **Chapter 9** gave two stalls for one click.

Found again: the large stall replies, `object_inspect` without a filter, and no way to
get a widget's centre for chapter 7's drag.

## The findings, checked

Checked on 22 December 2026 against master and today's `TOUR.md`: by reading both, and by
running the tour's application offscreen on macOS and making the calls. The two stalls were
looked up in run 4's trace. No new run was made. "Fix what the tour runs found"
(2026-12-22) then fixed what is marked **still so** or **a bug**, and the chapters'
wording, all but the size of the stall replies and of `sonde symbolize`'s output, which
[need a design](../rough-edges.md#open).

| Finding | Verdict |
|---|---|
| Ch. 7: the hand-over comes after Reset dial | **Still so.** The dial's binding is gone by then, and only a restart brings it back. The hand-over should come before Reset dial |
| Ch. 7: no way to get an object's centre | **Mostly answered.** `input_drag` takes `object` as its start, and `input_move` on the slider answers with the point it used. The chapter should say so; no new tool is needed |
| The "Agent working" panel stays | **As designed,** but `TOUR.md` never says to close it with `app_handover {"to": "close"}` |
| A recorded step named `cell_click` | **A bug in Sonde.** The `handover` event promises tool calls, and `sonde record`'s script turns the step into `model_locate` and `input_click`, but the event's message prints the step's own name |
| Ch. 11 ends with the bug turned off, not checked | **Still so.** The chapter should repeat the removal after turning it off |
| Ch. 11: the hint sends the user to Remove with no filter | **Still so.** The hint should mention the filter |
| Stall replies too large | **Still so.** One 1.2 s stall in a debug build is 17.6 kB of compact JSON, its samples in both `message` and `data`. `app_status` repeats every recent stall in full |
| `sonde symbolize` prints every stall in the buffer | **Still so,** with no option for the last one |
| `object_inspect` without a filter is too large | **Not a problem:** 3.9 kB for `addButton`, and the chapter is there to show the list |
| A status-bar message is gone before a person looks | **Still so, and worse for an agent:** an input that changes only the status bar's message says "Nothing changed in the window" |
| Ch. 3: Remove moves the selection to the next row | **Qt's own behaviour.** The chapter should say so |
| Ch. 8: the details panel keeps the old state after Process all | **A bug in the tour's application,** and not a planted one: `updateDetails()` runs when the current row changes or an item is removed, not when the item's state does |
| Ch. 8: the guide never sees the chart | **Still so.** The chapter needs a `window_screenshot` |
| Ch. 4: the trace's Add adds nothing | **On purpose:** the chapter points out the status bar's message. A name typed first would show more |
| Chapters depend on each other | **Still so** for chapter 3, which needs chapter 2's item, though the user may choose chapters in any order |
| Ch. 5: size hints of -1, unexplained | **Still so.** It means that the widget has no hint, and neither the reply nor the guide says it |
| Ch. 9: two stalls for one click | **Wrong.** They began 30 s apart, one for each Process all. The guide's `event_wait` started from before the first, so it got both |
| Ch. 10: a heredoc was refused | **The harness's permissions,** not the tour |
| The window goes inactive as the user types | **Fixed** by design [0079](../design/0079-activating-a-window-inside-qt.md), after run 4, and run 5 confirmed it |

## Run 5: after the fixes

The user chose its own order: chapters 1, 2, 7, 4, 3, 5, 9, 8, 10, 6 and 11. The guide
made every call `TOUR.md` lists but one, the click on Reset dial, which the user had
already made. There were five hand-overs, two of them in chapters that have none.

What the fixes and designs since run 4 changed:
- **The inactive window is no problem any more.** `Ctrl+N` fired from the background, and
  the keyboard stayed with the terminal but for the application's start
  ([0079](../design/0079-activating-a-window-inside-qt.md)). Neither agent complained of it.
- **The status bar's message** was in the replies, and both agents used it.
- **Chapter 7's hand-over** came before Reset dial, and the user saw the dial follow and
  then stop.
- **Chapter 11** worked on screen: with "an" typed and Mango selected, the user saw
  "Removed Blueberry". The guide named the cause, took the bug out, and checked.

What it found, checked afterwards unless it says otherwise. All but the stall replies and
the trace's length were fixed in "Fix what tour run 5 found" (2026-12-22):
- **Sonde makes Qt log a warning on most inputs,** "fontInfo: item has no JS engine". An
  input's comparison reads the property, so it shows under "Logged:", and chapter 6's wait
  for a warning finds it first ([rough edges](../rough-edges.md#open)).
- **The stall replies are the largest cost again:** 23.8 kB from `app_status`, 21.4 kB from
  `event_wait` and 9.9 kB from the click itself, a third of all the text the tools
  answered with. The guide put it first in its feedback.
- **`input_drag` with an `object` takes `x` and `y` from the object's corner,** but its
  description said window coordinates. Chapter 7's wording led the guide into it.
- **Chapter 8 after chapter 9 has nothing to process:** the guide had to add items, which
  `TOUR.md` doesn't say. By the time the user looked, the chart was flat.
- **`qml_eval` on `levelDial` with `levelSlider.value`** failed in runs 4 and 5 alike: an
  `objectName` isn't an id. The error didn't give the right id.
- **A trace ends after 5 s, and at most 60,** too short for a user's turn in chapter 4,
  which the guide made up. Reported, not checked.

The guide also reported that the panel's reply box doesn't take the user's text. It does:
two replies came through, and the others were empty because the user pressed the button
first.

## Run 6: smaller stall replies

The user took the chapters in order, with hand-overs in chapters 2, 7 and 11. The guide
made every listed call but the click on Reset dial, which the user had already made.

What the fixes since run 5 changed:
- **Stall replies** ([0149](../design/0149-smaller-stall-replies.md)) are a third of what
  they were: 22 kB in all, from 63. All the tools' text together was 102 kB, from 165,
  and the guide cost $1.01, from $1.60, though the two runs weren't the same conversation.

  | Reply in chapter 9 | Run 5 | Run 6 |
  |---|---|---|
  | The click that froze it | 9.9 kB | 0.7 kB |
  | `event_wait` on `stalls` | 21.4 kB | 7.7 kB |
  | `app_status` during the freeze | 23.8 kB | 10.3 kB |
  | `sonde symbolize` | 7.8 kB | 3.3 kB, with `--last` |

  The guide no longer put them first, but still called `app_status` and `event_wait` too
  large. Of `app_status`'s 10.3 kB, 7.8 were the two stalls before, which it had seen.
- **Qt's "no JS engine" warning** came in no reply, and chapter 6's wait found the
  application's own warning.
- **`qml_eval` with `levelSlider`** failed again, but the error gave the id, and the next
  call worked. The guide named that error among what helped.
- **What the user types into the terminal** reached the guide, in each exchange.
- **Chapter 11** ended with the bug taken out and checked: "an" typed, Orange selected, and
  Orange removed.

What it found, checked in the code, the trace or `TOUR.md`:
- **Chapter 2's scroll goes the wrong way.** Its `deltaY` of -3 scrolls up, and the table is
  at the top, so nothing moves. The guide told the user the table was short; it had 32
  rows. Run 5's guide reported it too. It should be 3.
- **`object_inspect` with `properties` leaves out the thread,** which is chapter 9's point.
  Runs 5 and 6 both hit it ([rough edges](../rough-edges.md#fixed)).
- **The `handover` event's data still says `cell_click`,** which no tool is called. Its
  message was fixed after run 4, the `steps` in its data weren't
  ([rough edges](../rough-edges.md#fixed)).
- **Chapter 8 tells the user to watch, then clicks at once.** The guide can't pause within a
  turn, so the user saw only the end of the climb. The chapter should end the turn there,
  and click after the user's answer.
- **The application's window takes the keyboard when it starts,** as on any desktop, so the
  user's first answer went into the filter field. `TOUR.md` could have the guide say so
  when it starts it.
- **Chapter 4's empty field** confused the user, who asked whether Kumquat had been added.
  The chapter says what the status bar shows, but not that the field is empty because the
  item was just added.
- **The planted bug's comment** in `main.cpp` says which line it is, so one search in the
  source finds it. The guide had the models' answer first.

All but the last are fixed in "Fix what tour run 6 found" (2026-12-22), which no run has
tried yet. The comment stays: a user's agent may read the source, as it would in any
application.

Reported, and left as it is: the size hints in an input's "Changed:" list, which followed
the one change that mattered in four chapters.

## Run 7: 1.24.0

The user took the chapters in order, with hand-overs in chapters 2, 7 and 11. No tool
failed. The guide left out chapter 2's own clicks and `state_wait`, since the user had
added an item, and Reset dial, which the user had pressed.

What the fixes since run 6 changed:
- **Chapter 8** worked: the guide opened the chart, ended its turn, and clicked once the
  user said they were watching. The user saw it climb.
- **Chapter 2's scroll** moved the table, from 0 to 9.
- **The keyboard:** the guide said that the window takes it, and the user clicked the
  terminal first.

What it found, checked in the trace, the code or `TOUR.md`. All but the stall replies are
fixed in "Fix what tour run 7 found" (2026-12-24), which no run has tried yet:
- **Chapter 9 freezes the window without warning.** The user saw neither freeze, and said so.
  The guide's words before `app_freeze` were in the same turn as the call. Chapter 8 had the
  same fault until run 6, and the same fix would do: say what is coming, and end the turn.
- **Chapter 9 is out of date on Linux.** It says that the application's frames are addresses
  there until `sonde symbolize` names them. Since
  [0150](../design/0150-the-code-behind-an-event.md) the event names them itself, unless the
  application is stripped.
- **Stall replies have grown again,** now that they have names: `event_wait` on `stalls` gave
  11.3 kB, from 7.7 in run 6, and `app_status` 11.8, from 10.3. Three things add up
  ([rough edges](../rough-edges.md#open)): `std::swap` and `QArrayDataPointer` frames above
  the application's own function, the same stacks in both `message` and `data`, and
  `app_status`'s earlier stalls, 10.1 kB of its 11.8.
- **Chapter 7's hand-over doesn't record** what the user does: it is `"to": "user"`, and only
  `"show"` records. The guide pieced the steps together from the log and `qml_binding`. Trying
  `"show"` there found [two bugs in the recorder](../rough-edges.md#fixed), now fixed.
- **Chapter 4's trace may begin with the last message expiring:** a `QTimer`'s `timeout()` and
  an empty `messageChanged`, from the item added just before. The chapter doesn't say so.
- **No chapter shows what 1.23.0 and 1.24.0 added.** The guide mentioned by itself that the
  watched signal's event names `ItemsModel::addItem()`. The application opens no dialog, so
  no event said who closed a window. It has a summary dialog now, which it closes by itself
  when an item is added, and chapter 6 asks who did.
- **The report** quoted the wrong sentence as the bug's cause, and counts `sonde symbolize`
  as left out when the frames had names.

Partly the harness: the user was surprised when "Yuzu" was typed and the level went to 70.
The guide had said both just before, in the same turn, which a person sees as it is written,
but the user agent only afterwards.

Not a problem: `object_tree`'s reply ended with Sonde's instructions. `sonde bridge` adds
them to the first result when the application started after the client, and says above them
that they aren't part of it.

Reported, and left as it is: the size hints in an input's "Changed:" list, again.

## Runs 8 and 9: after 1.25.0

Both took the chapters in order. No Sonde tool failed, but for a `qml_eval` with a wrong name,
whose error named the right one. In both, the user pressed Reset dial, so the guide didn't.

What the fixes since run 7 changed:
- **Chapter 6** worked in both: the `windows` events said who closed the summary. Neither user
  saw it open and close, which takes a moment.
- **Chapter 7's hand-over** came back as the user's steps in run 9. In run 8 there was no
  hand-over (below).
- **Stall replies are smaller:** `event_wait` on `stalls` gave 6.6 and 6.3 kB, from 11.3 in
  run 7, and `app_status` 3.3, from 11.8.
- **Chapter 9 warns first, and that isn't enough:** neither user saw a freeze (below).

What they found, checked in the transcripts, the code or by trying it. All are fixed in "Fix
what tour runs 8 and 9 found" (2026-12-25), which no run has tried yet:
- **Spaces typed at the application remove items.** In run 8's chapter 11 the user clicked
  Remove, then typed a sentence for the guide without clicking the terminal. Remove had the
  focus, and a space presses the button that has it: 36 more items went, and none was left. The
  guide blamed the Del shortcut. We tried it: "a b c d" typed after a click on Remove
  removes three items. The tour said to click the terminal only once, at the start. Now it
  says so at each turn, and a click on the tour's buttons no longer gives them the focus.
- **The user's turn is offered, and the window not handed over.** In chapter 2 of run 9 and
  chapter 7 of run 8 the guide described the panel and asked whether the user wanted a turn.
  The user took it at once: there was no panel, and nothing was recorded. `TOUR.md` said to
  hand over the window "if they want to", but not that the steps come after the hand-over.
- **Nobody can click during chapter 9's freezes.** The guide ends its turn once, before both,
  and what it writes with the calls arrives after them. The first lasts a second, too short for
  anyone. Run 9 tried again, with a turn for each: the user missed the second-long one, and
  clicked before the other, which the guide had made 15 s long, began. Now the guide
  ends its turn before each, and the second lasts ten seconds, with the clicking begun before
  it. Part of it is the harness, and stays: a person reads the guide's text as it is written
  and can click while the guide works; the user agent can do neither.
- **The chart may be covered.** In run 9 the user's terminal lay over it. The user had said
  that they were watching, and the guide closed the chart before they saw it climb. In run 8 it
  lay over a part of Process all.
- **Chapter 11's check needs the right filter.** The bug shows only when the row's number in the
  table isn't its number in the model. After run 8's loss, "Da" gave the same row in both.
- **Run 9's guide explained the user's removal wrongly.** With "Ba" typed, Banana selected and
  Remove clicked, Apple went. The guide said that Apple had stayed selected, hidden by the
  filter. The user was right: typing the filter selects Banana, the only row left, and Apple was
  the model's row 0. We tried it. The details panel says what is selected.
- **Taking the bug out isn't fixing it.** Run 9's user asked whether `main.cpp` had changed.
  The action is a switch, which the chapter didn't say.
- **New items are out of sight,** at the end of the table, and both users asked where they were.
- **A stall's threads that weren't sampled are listed one by one,** each with the same reason, 25
  of them here, where Mesa draws in software. With the 15 s freeze, that made `event_wait`'s
  reply 14.2 kB ([rough edges](../rough-edges.md#fixed)).

Reported, and left as it is:
- The size hints in an input's "Changed:" list, again, by both guides.
- An input's "Logged:" lines out of order: warnings come first
  [on purpose](../design/0131-what-an-input-logged.md).
- Sonde's instructions after the first result, [as in run 7](#run-7-1240).

Partly the harness: in run 8, `sonde run` couldn't read a script outside the tour's folder, as
only that folder is in the container.

## Run 10: the new wording

On master after "Fix what tour runs 8 and 9 found" (2026-12-25), to see whether the guide follows
the new wording. Chapters 10 and 11 weren't given, so the advice on chapter 11's filter is still
untried.

What the changes did:
- **The user's turns worked,** all four, two of them more than the tour asks for: the guide handed
  the window over, and every step came back. In chapter 5 it gave the steps with its offer, but
  the user waited for the panel.
- **No items were lost.** The guide ended nearly every message with a reminder to click the
  terminal, and the count of items came out right. Only the user's first reply after the start
  went to the application, into its filter, before the user had clicked the terminal.
- **The user saw the chart climb,** and the guide closed it only after that.
- **The guide ended its turn before each freeze, and still nobody clicked during one** (below).

What it found, checked in the transcripts or by trying it. All are fixed in "Fix what tour run
10 found" (2026-12-25), which no run has tried yet:
- **The user can't tell when the freeze begins.** After "go" the user clicked three rows, as
  `TOUR.md` says, but the guide's call came later. For a second freeze, of 20 s, the guide said to
  wait until the window stopped answering; nothing on the screen shows that, so the user didn't
  click at all. The user agent can't act while the guide works, but the cue is missing for a person
  too. Now the user starts the freeze, with "Freeze for 10 seconds" in the Tour menu, and the
  window says that it is frozen. We tried the turn in the container, with real clicks: the stall
  came while the freeze lasted, and the last row clicked was selected.
- **The clicks do wait.** The guide couldn't show it, and took back what `TOUR.md` says. We tried
  it in the tour's container: of three rows clicked during a 6 s freeze, the last was selected once
  it ended.
- **The guide changed what the user had just set.** Chapter 7 has it set the slider to 70 after
  the user's turn. The user had left it at 17, and objected. The tour didn't say to tell the
  user before a call that changes something. Now it does, and leaves this one out if the user
  has moved the slider after Reset dial.
- **Chapter 8's screenshot was taken too early,** sent together with the click and the recording.
  `TOUR.md` didn't say that it has to wait for the recording.
- **`event_wait` answered while the freeze lasted,** with the stall's `ongoing` event, and the guide
  took it for the end. `TOUR.md` didn't mention that event.
- **A stall's `data` still has the reason for each thread** that wasn't sampled, 25 times. The
  message is shorter, and the reply was 12.1 kB, from 14.2. The reason is now half as long. The
  rest is each thread's id, name and frames, which 1.x keeps.

Partly the harness: the user agreed to chapter 10 and said `[stop]` in the same message, which
ended the run. Its part now says that `[stop]` ends the test at once.

## Run 11: the user's own freeze

It gave every chapter, and what run 10's fixes were for mostly worked:
- **The user clicked during a freeze.** They started it from the Tour menu, and clicked
  Blackberry while the window was frozen. It was selected afterwards. The `stalls` events gave
  9.9 s and named `freezeOnPurpose()`.
- **The guide said what it would change** before nearly every change.
- **Chapter 8 went as written:** the user saw the whole chart climb, and the guide took its
  screenshot after the recording.
- **Chapter 11's advice on the filter helped,** in the first run to need it. The user tried
  `Ap`, with which the table's row numbers are the model's, and saw nothing wrong. The guide
  said why, and suggested `berry`, with which the user found the bug.

What it found, checked in the transcripts. All but the drag's description are fixed in "Fix
what tour run 11 found" (2026-12-26), which no run has tried yet:
- **The guide gave chapter 9's steps with its offer,** so the user started before the
  hand-over, and their steps weren't recorded. The tour said to offer a turn without its
  steps, which wasn't enough. Each turn now comes with the question to ask. No guide has yet
  handed the window over for the freeze.
- **The first drag of chapter 7 missed the slider.** With an `object`, `input_drag` counts `x`
  and `y` from the object's corner, but `toX` and `toY` from the window's. The guide gave all four
  from the object's. `TOUR.md` now says which is which; the tool's description does since "Say
  what a drag's end counts from, and that a start-up crash leaves no record" (2026-12-26).
- **The filter's advice came after the user's first try.** The hand-over's message now names the
  filter.

## Run 12: the freeze handed over

It gave every chapter, and run 11's fixes held:
- **Every turn came with its question,** four of them (chapters 2, 7, 9 and 11), and for the
  first time the guide handed the window over for chapter 9's freeze. The user started the
  freeze from the Tour menu and clicked four rows while it lasted.
- **Chapter 7's drag hit the slider** the first time, from the object's middle to a point in
  the window.
- **The user found the bug on the first try:** the hand-over named the filter, and with `berry`
  typed, Remove took Apricot instead of Blueberry. The guide found the cause through Sonde,
  turned the bug off, and checked that Remove takes the right row. The application was left
  running because the user asked for that.

What it found, checked in the transcripts and the trace:
- **Chapter 9's hand-back was undone by a space, a Sonde bug.** The user pressed "Hand to
  agent" and clicked the terminal during the freeze, and both clicks were queued. When the
  freeze ended, the press handed control over (event #104) and activated the window, which
  took the keyboard back from the terminal. Qt had moved the hidden button's focus to
  "Take back", so the space in the user's next message took control back 0.6 s later
  (#106). The rest of the message went into the filter box, which cleared the selection the
  chapter was meant to show, and the guide's `app_handover {"to": "close"}` was rightly refused
  twice. We reproduced it in the tour's container, and fixed it in "Keep the keyboard with the
  application after a hand-over press" (2026-12-28), design
  [0171](../design/0171-the-hand-over-panel-and-the-keyboard.md). Replayed there afterwards,
  the freeze turn left the terminal active, the agent in control and the last row selected.
- **The user said it couldn't see the tour window** after the start, and `raise()` and
  `showNormal()` changed nothing. The window was on screen all along: the user agent answered
  from its last screenshot, taken after it pressed Return at 16:33:04, before the guide
  started the application, and took no new one. Its next, at 16:33:37, shows the window clear
  of the terminal, where Sonde said it was. The harness only showed the user the screen after
  its own actions, and told it to look when the agent said something should have changed.
- **Chapter 4's trace stopped too soon** for the `QTimer`'s `timeout()` and the empty
  `messageChanged` that `TOUR.md` tells the guide to point out: 1.2 s after the click, where
  the message lasts 3 s. `TOUR.md` doesn't say to wait for them.
- **Things that last a moment were described as if the user would see them:** the status bar's
  messages, 3 s, and chapter 6's Summary window. `TOUR.md` doesn't say how long they last.
- **Chapter 7's `qml_eval` used `levelDial`,** an objectName, where QML needs the id `dial`.
  Sonde's error said so, and the next call worked.
- **Chapter 1 went through the `sonde` command,** 3 of the 7 calls it lists: the MCP tools
  appeared only after the guide's first `sonde` command.

The rest is fixed in `TOUR.md` in "Fix what tour run 12 found in TOUR.md" (2026-12-28), which
no run has tried yet. For the window the user couldn't see, the tour now has the guide ask
them to bring it up, which a real user's window behind another may need; the harness's user
now takes a screenshot before saying what is or isn't on screen.

## Run 13: after run 12's fixes

It gave every chapter, with no tool errors, and what run 12 found held:
- **The user looked before saying what was on screen:** its first answer after the start
  came after a screenshot, and said it could see the application.
- **Chapter 9's freeze turn went as designed (0171):** the user started the freeze from the
  Tour menu, clicked two rows while it lasted, wrote in the panel's reply box and handed back
  with the button. The terminal kept the keyboard throughout; the only time it wasn't active
  was when the application started, as on a desktop. The `stalls` event with
  `"ongoing": true` came while the freeze lasted.
- **`TOUR.md`'s fixes from run 12 held:** chapter 1 went through the MCP tools; chapter 4's
  trace waited for the `QTimer`'s `timeout()` and the empty `messageChanged`; the guide said
  that the status bar's message and chapter 6's Summary window last too short to see; and it
  named the dial `dial` in `qml_eval`.
- **The user found the bug,** and the guide found its cause, turned it off and checked Remove.

What it found, checked in the transcripts and the trace:
- **The ongoing event came 3.3 s into the freeze, not 2.1 s:** 25 of the application's
  threads weren't sampled, "as it didn't take the signal in time", 50 ms each. They are
  Mesa's (`llvmpipe-0` to `llvmpipe-11`, 12 queue threads named after the application, and
  `sonde-t:disk$0`), and Mesa starts its threads with every signal blocked: in the tour's
  image, the Quick demo's Mesa threads have `SigBlk` `fffffffe3ffbfaff`, Qt's threads none.
  So a capture of an application drawing with Mesa takes about 1.3 s, and a stall that ends
  before it gets no event while it lasts, the case design
  [0172](../design/0172-an-ongoing-stall-decided-when-sampled.md) left open. Fixed in "List
  a thread that blocks the signal at once" (2026-12-29), design
  [0173](../design/0173-threads-that-block-the-signal.md).
- **The user acted before the hand-over,** in chapters 2 and 7: asked "Do you want to add an
  item yourself?", it added Kumquat at once, before the guide called `app_handover`, so Sonde
  recorded no steps of its own. The guide took the user's report as the turn. `TOUR.md`
  doesn't say what to do then.
- **Chapter 8's screenshot was taken mid-climb:** `state_record` covers 3 s of a run of about
  10 s, so the guide reported "14 and still rising", and by the time the user read it the
  run had ended at 34. The user took it as out of date.
- **Not a finding:** the guide's feedback said chapter 4 assumes its Kumquat is the first.
  `TOUR.md` doesn't, and the guide said rightly that it was a second one, as the user had
  added a Kumquat in chapter 2.

The hand-over and chapter 8 are fixed in `TOUR.md` in "Fix what tour run 13 found in
TOUR.md" (2026-12-29), which no run has tried yet.

From the guide's feedback on Sonde's replies, checked afterwards:

- **Size hints in the `Changed:` lists,** reported since run 6: a bug, `minimumSizeHint`
  ranked as an ordinary value, fixed in "Rank a minimumSizeHint with the size hints, and say
  what set a held limit" (2026-12-29). Chapter 4's list came from `state_diff`, which doesn't
  rank.
- **`layout_explain` and the minimum height of 26:** it now says what set a held limit.
- **`app_status` repeats the stacks:** as designed (0040): the text folds frames, and
  `currentStall` has them all, for a script.
- **`input_drag`'s "No QDrag started" on the slider:** as designed (0140), which chose that
  line for a slider: it goes on to say every check held.

## Run 14: after run 13's fixes

It gave every chapter, with no tool errors, and handed the window over in chapters 2, 7, 9
and 11. What run 13's fixes were for held:
- **Chapter 9's ongoing stall came at 2.0 s** (`blockedMs` 2013), where run 13's came at
  3.3, and Mesa's 25 threads were one line, "not sampled, as it blocks the signal"
  ([0173](../design/0173-threads-that-block-the-signal.md)).
- **The user didn't act before the hand-over:** each of the four turns was handed over
  first, so the new sentence in `TOUR.md` wasn't needed.
- **Chapter 8's screenshot was told as a moment:** "at 16 and still rising… it has
  finished by the time you read this and should sit at 34", and the user saw 34.
- **Size hints came last** in every input's `Changed:` list; `layout_explain` said
  `tagsRow`'s minimum was "set on the widget, not by a layout".

What it found, checked in the transcripts:
- **The guide gave chapter 8's item count from memory,** 36, and the user read 34 on the
  chart. The chapter could have it read the count first.
- **The user took the guide's items for their own:** chapter 2 adds Tamarind and Yuzu before
  the user's turn, and the user, who added Pomelo, didn't know which were whose until
  chapter 3. The guide too said once that the user had added Tamarind.
- **Chapter 7's Reset dial:** the user expected it to put the slider back too. The chapter
  doesn't say what it does.
- **Chapter 9's held clicks:** the user's clicks looked lost until the guide explained.
  `TOUR.md` has the guide point it out afterwards, not say it before the turn.
- **Chapter 11's check removes a real item:** the guide added a throwaway one to remove
  instead, which `TOUR.md` could suggest. Banana, which the bug removed, stayed removed.

All five are fixed in `TOUR.md` in "Write up tour run 14" (2026-12-29), which no run has tried
yet.

Reported again, and left as they are: the stall replies' size (`app_status` 13.4 kB,
`event_wait` 11.9 kB), the size hints in `state_diff`, which ranks nothing, the `Logged:`
order ([0131](../design/0131-what-an-input-logged.md)), and a recorded step's `cell_click`.

## Run 15: Sonde 1.31.0, after run 14's fixes

It gave every chapter, with no tool errors, in 17 exchanges and 11.4 minutes, for $1.61,
and the guide stopped the application at the end. What run 14's fixes were for held:
- **Chapter 8's count came from the chart:** the guide said it "ends at the item count,
  33", and the user read 33.
- **Whose items were whose:** the guide called Tamarind and Yuzu its own and Durian the
  user's.
- **Chapter 7's Reset dial** was explained before the user's turn, and the user saw it
  leave the slider where it was.
- **Chapter 11's check removed "Test berry",** an item the guide added for it. The bug had
  already removed Apple, when the user tried Remove; the guide put it back.

The report counted four of chapter 7's calls as left out. They weren't: the user asked to
try the slider first, so the guide handed over before dragging, and left out its own drag,
Reset dial and `object_set`, as `TOUR.md` says.

What it found, checked in the transcripts and the trace:
- **Chapter 4's trace began after the message's timer had fired:** the timer starts when
  Kumquat is added, and `event_wait`, `signal_unwatch` and `signal_trace_start` took more
  than its three seconds. The guide said the trace ended before it, which wasn't what
  happened.
- **Chapter 8's recording began at 4 items done:** the click on "Process all" answers only
  after chapter 9's second-long freeze, while the worker has started.
- **Chapter 9's ongoing stall came at 2.0 s;** `TOUR.md` said about three.
- **Chapter 9's check of the user's clicks came before they named them:** the `handover`
  event came first, and the guide said it couldn't tell. Their recorded steps clicked rows
  21, 23 and 25, and the user named Papaya, Pear and Plum afterwards.

All four are fixed in `TOUR.md` in "Write up tour run 15" (2026-12-30), which no run has
tried yet.

From the guide's feedback on Sonde's replies, checked afterwards:
- **`isActiveWindow true -> false` in almost every input's `Changed:`** (30 replies; also in
  runs 13 and 14, never `false -> true`): Sonde's own doing. The keyboard tools make the
  window active inside Qt for the call
  ([0079](../design/0079-activating-a-window-inside-qt.md)), and the change is read across
  that. Recorded in [rough edges](../rough-edges.md).

Reported again, and left as they are: the stall replies' size (`app_status` 11.3 kB,
`event_wait` 9.9 kB), and size hints in `state_diff`, which ranks nothing.

## Run 16: after run 15's fixes and the activation fix

It gave every chapter, with no tool errors from Sonde, in 16 exchanges and 14.2 minutes,
for $1.66. The user said stop at the end, before the guide stopped the application. A
first attempt ran nothing: Claude Code's login had expired, and the harness passed the
error between the agents for 120 exchanges. A failed turn now ends the run ("End a tour
run when an agent's turn fails", 2026-12-31).

What run 15's fixes were for:
- **No input reply listed `isActiveWindow`,** though 16 calls made the window active
  inside Qt. Run 15 had it in 30 replies ("Read an input's changes before lending the
  activation back", 2026-12-31).
- **Chapter 9's ongoing stall** came as `TOUR.md` now says, and the guide checked the
  user's clicks against the row selected.
- **Chapter 4's trace still missed the timer.** Starting it "at once" wasn't enough: each
  call takes seconds, so Loquat's message had gone before the trace began, and the stop
  came before the click's own message went. `TOUR.md` now traces for 10 seconds and
  stops at least three seconds after the click, so the timer in the trace is the click's
  own. Tried by hand on the tour: the trace has the `timeout()` and the empty
  `messageChanged`.
  That still asked the guide to wait three seconds with nothing to wait with: in runs 14
  to 16 it stopped the trace 1.7 to 2.4 s after the click. `TOUR.md` now waits with
  `event_wait` for the trace's own empty `messageChanged`, which answered after 2.9 s on
  the tour ("Wait for chapter 4's message to go", 2026-12-31).

What it found, checked in the transcripts:
- **Chapter 4's "Kumquat" was the user's:** they had added one in chapter 2, and the guide
  chose Loquat. `TOUR.md` now says to choose another fruit then.
- **Chapter 7's steps gave window coordinates,** and the user compared x=710 with the
  screen's x=900. The guide's account was right (the window is at x=190), and the user's
  "none of that matched" forgot its own click on Reset dial. `TOUR.md` now says to name
  what was clicked rather than give the numbers. The report counted Reset dial and
  `object_set` as left out; the user had done the first, as `TOUR.md` allows.
- **Chapter 8's chart went behind the terminal** when the user clicked it to answer.
  `TOUR.md` now says so when it asks them to place the chart.
- **Chapter 10's failing check didn't run:** the guide wrote it outside the tour folder,
  where the harness's `sonde run`, in its container, can't see it. `TOUR.md` now says how
  to show exit status 4 with the script in the folder.

Reported again, and left as they are: the stall replies' size (`app_status` 10 kB) and
size hints in an input's `Changed:`. The user missed what lasts a second or two, the
Summary dialog and the status messages; the guide said they may go by fast.

## Run 17: Sonde 1.34.0

On 2 January 2027, on master after "Release 1.34.0" (2027-01-02), with the default models.
The user stopped it after chapter 10, in 14 exchanges and 9.0 minutes, for $0.86 + $0.13.
It gave nine chapters: chapters 8 and 11 were never given, so the planted bug wasn't
planted. Sonde answered every call but one that reached it: the guide once called
`window_screenshot` without Claude Code's `mcp__sonde-tour__` prefix, and Claude Code
refused it before it reached Sonde.

What 1.34.0 changed:
- **No input reply was cut.** Its 22 input replies were at most 1.4 kB, and none ended
  "(N more)"; four ended with the count of objects that moved or changed size
  ([0199](../design/0199-geometry-out-of-an-inputs-changes.md)). In run 16, 10 of 34 were
  cut and the longest was 1.7 kB. Neither agent reported them, where run 16's did.

Why two chapters were lost, checked in the transcripts:
- **Chapter 3 removed an item with no word first.** The user had asked to see Tamarind,
  then go on to chapter 3, and the guide made the chapter's calls, Remove among them, with
  no sentence before them, against `TOUR.md`'s "say what you will change before you change
  it". Tamarind was the guide's own item, but the user took it for theirs and asked for it
  back.
- **From then on the user refused changes.** Chapters 8 and 9 both need "Process all",
  which changes every item; the guide asked, the user said no, and chapter 8 was skipped
  and chapter 9 took its `app_freeze` route. The user then skipped chapter 11 because it
  removes an item, though the guide offered to remove only one it added itself.

What else it found, checked:
- **Chapter 5's note is out of date.** `layout_explain` said `tagsRow` is "held at its
  minimum height (26), set on the widget", which is right: the tour calls
  `setMinimumHeight(26)`. `TOUR.md` still says the form layout and its policy set it,
  from before "Rank a minimumSizeHint with the size hints, and say what set a held limit".
- **Chapter 6's `Delete` is also Remove's shortcut** (`QKeySequence::Delete`). It cleared
  the name field only because the field had the keyboard focus.
- **Chapter 10 writes and removes a file in the user's folder** without asking, and its
  variant that looks for a missing name would add a second Damson if the typing line
  stayed.
- **`model_read` with `rows: 0` read one row.** The schema gives `rows` no minimum, and
  the tool reads at least one; the guide used it to count rows.
- **`input_drag` on the slider** said why no QDrag started, though the slider moved as
  asked, and its `buttonHeld: true`, which means the moves were made with the button
  held, read to the guide as a button still held.
- **An input's "Logged:" put the warning first**, as 0131 decided, with nothing to say so:
  the guide reported the lines out of order.
- **The report counted the application's start as the terminal losing the keyboard.** A
  window manager activates a new window, as run 5 noted; `run.py` knows it, and the report
  still says **no**.

Reported again, and left as they are: the stall replies' size (7 kB for an
`event_wait` on `stalls`, mostly other threads' stacks and the modules). The user didn't
see the four-second freeze, the Summary dialog or the status messages, and asked for a
longer freeze.

## Run 18: after run 17's fixes

On 2 January 2027, on master after "Fix what tour run 17 found" (2027-01-02). The user
stopped it after chapter 6, in 10 exchanges and 5.8 minutes, for $0.59 + $0.03, with no
tool errors. They had asked for the whole tour and said they had an hour, then stopped
with "that's where I'm stopping for today", and their feedback asked why only six chapters
came: the user agent's choice, not the tour's. No hand-over was taken: the user declined
chapter 2's turn.

What run 17's fixes were for:
- **Chapter 3 asked first.** The guide said it would remove Tamarind, its own; the user
  chose the row by clicking it and agreed. The guide's "I'm going to click Remove" still
  read to the user as theirs to do, and they said they hadn't.
- **"Logged, warnings first:"** came in chapter 4's click, with the trace's events after
  the warning. The guide understood it, and still found the two orders in one block hard
  to read.
- **Chapter 5's note** matched the reply: the guide said the height came from
  `setMinimumHeight`, not the form layout.

What it found, checked in the trace:
- **Chapter 4's wait matched Kumquat's message, not the click's.** The trace began 2.3 s
  after Kumquat was added, and Kumquat's three-second message ran out inside it, before the
  click. Waiting with the trace's `sinceSequence` found that empty `messageChanged`; the
  guide saw the time was before the click, and waited again from the click's own. `TOUR.md`
  should wait from the `sinceSequence` the click's reply gives.
- **Chapter 6 empties a field that was already empty** after chapter 4, and the three
  calls change nothing.
- **Chapters 5 and 6 end what the user wanted to see in the same turn:** the narrow
  window and the Summary. The user asked for both to stay, and the guide obliged.
- **`event_read {"limit": 0}`** answers "0 event(s)" with `"more": true`, which is true,
  and read oddly to the guide, which wanted only `lastSequence`.

## Run 19: after run 18's fixes

On 2 January 2027, after "Fix what tour run 18 found" (2027-01-02). It gave
every chapter, with no tool errors, in 15 exchanges and 10.6 minutes, for $1.39 + $0.25,
and the guide stopped
the application at the end: the first whole tour since run 16. The user took four
hand-overs (chapters 5, 7, 9 and 11), and in chapter 11 the guide planted the bug, named
its cause, took it out and checked Remove again.

What runs 17 and 18's fixes were for:
- **Chapter 4's wait** began at the click's own `sinceSequence` and found the click's
  message.
- **Chapter 8 asked before "Process all".** The user said no, and the guide charted
  `items.count` with three items of its own instead.

What it found, checked in the transcripts:
- **Chapter 8's other way showed little.** The chart keeps ten seconds; the guide added
  the three items with `settleMs: 1500` each, and by the time the user looked, only the
  last step was on it. It has no `state_record` either.
- **A hand-over's recorded `cell_click` gives rows, not what was in them.** In chapter 9
  the guide said rows 24 and 26, and the user, who had clicked Pineapple and Pomegranate,
  corrected it.
- **The stall replies are about 10 kB.** `event_wait` on `stalls` and `app_status` list
  every thread, 25 of 38 not sampled, and every module; `app_status` gives the samples
  twice, as text and under `currentStall`. Runs 6, 16 and 17 said the same.
- **The report counted chapter 8's `ui_close` as not made;** the trace has it.

The user asked, as before, to see what lasts a moment (chapter 5's narrow window, chapter
6's Summary), and in chapter 5 to resize the window themselves, which the guide handed over
for.

## About the harness

- **The user agent still types some messages into the terminal window,** in run 5 too,
  though its part tells it not to. They are lost: the guide missed the request for the
  tour, and a question the user typed there after a hand-over. Telling it wasn't enough: since
  "Fix what tour run 5 found" (2026-12-22), `run.py` passes on what is typed there, and in
  run 6 it all arrived.
- The report put run 6's first hand-over in chapter 6: it was chapter 2's. The call before
  it, `event_read {"limit": 0}`, is one that chapter 6 lists. Since
  "Fix what tour run 6 found" (2026-12-22), the report also counts the calls of a chapter's
  user's turn, and puts that hand-over in chapter 2.
- The report was wrong twice in runs 8 and 9: it had run 8's hand-over in chapter 3, which was
  chapter 2's, and said that run 9 left out chapter 10, which it gave. Since "Fix what tour runs
  8 and 9 found" (2026-12-25), a hand-over's message says its chapter, and so does the call of a
  chapter that lists only one.
- It said that run 11 left out chapter 10, which the guide gave after chapter 11: every call after
  the bug was planted counted as looking for it. Since "Fix what tour run 11 found"
  (2026-12-26), a call that says its chapter by itself counts there too.
  It also had chapter 3's hand-over, which was the guide's own idea, in chapter 9: a call that
  only follows another chapter's turn now counts for less.
- **In run 12 the user agent said what was on screen without looking:** it saw the screen
  only after its own actions, so its view was from before the application started. Since
  "Have the tour's user look before saying what is on screen" (2026-12-29), its part tells it
  to take a screenshot first.
- The user agent acted on its own as well as at hand-overs: in run 1 it added an item
  before the guide handed it the window, so Sonde didn't record its steps as the user's.
- A run takes 5 to 10 minutes, not the hour the trial run with a person took, and costs
  $1 to $1.70. Run 4's 14.3 minutes included building the images; the harness now
  counts from the conversation.
- In run 4 the user agent's first message was what it said after typing, not what it
  typed, so the guide got no request until the second exchange. What the user types
  in the terminal should be what reaches the guide.
- Run 12's first attempt ended at once: since "Shorten the wait from commit to green (0162)",
  `sonde-dev` builds only the bridge and two demos by default, so the container had no
  `sonde` command. Since "Build all of sonde-dev for the tour run" (2026-12-28), `run.py`
  builds all of it.
- Run 14 took three attempts, the first two at almost no cost. In the first, the user agent
  pressed Ctrl+C before anything else, which ended the terminal's script and closed its
  window; the screen stayed black. Since "Write up tour run 14" (2026-12-29),
  `terminal.sh` ignores Ctrl+C, as Claude Code's terminal clears the line instead. In the
  second, the container's desktop didn't start within 30 s; it didn't happen again in six
  starts by hand, and as the container goes when it ends, nothing showed why. `run.py` now
  keeps the container's log in that error.
- The application's platform is `xcb` and its paths are the container's, while the
  guide's shell is on the host. It puzzled one guide, but did no harm.
