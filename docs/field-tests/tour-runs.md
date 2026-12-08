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

Run 4 was later the same evening, on master after "Act on an inactive window without
taking the keyboard (0078)" (2026-12-08), with the reply texts and the trace fix of
"Keep the trace across restarts, and clearer replies" on its branch.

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

Each becomes a bug or a change to `TOUR.md`, with its own test, after a check.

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

## About the harness

- The user agent acted on its own as well as at hand-overs: in run 1 it added an item
  before the guide handed it the window, so Sonde didn't record its steps as the user's.
- A run takes 5 to 10 minutes, not the hour the trial run with a person took, and costs
  about $1.20. Run 4's 14.3 minutes included building the images; the harness now
  counts from the conversation.
- In run 4 the user agent's first message was what it said after typing, not what it
  typed, so the guide got no request until the second exchange. What the user types
  in the terminal should be what reaches the guide.
- The application's platform is `xcb` and its paths are the container's, while the
  guide's shell is on the host. It puzzled one guide, but did no harm.
