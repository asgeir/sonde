# 0064: A guided tour

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "QML in a QQuickWidget, and a guided tour" (2026-12-06) |
| **Created** | 2026-12-06 |
| **Updated** | 2026-12-13 |
| **Related** | [0039](0039-testing-the-tool-list.md) (testing the tool list) and [its results](../field-tests/tool-list.md), [0035](0035-repro-scripts.md) (repro scripts), [0048](0048-handing-control-between-user-and-agent.md) (taking turns), [0060](0060-every-tool-on-worker-threads.md) (the tool sweep) |

## Summary

A new example, `examples/tour`: a small application built to show every part of Sonde,
and a `TOUR.md` that an agent follows to show it to its user, chapter by chapter, in the
running application. The user asks their agent for the tour; the agent reads the
instructions, starts the application, and demonstrates each feature, handing the window to
the user where they should try something. A repro script makes the same calls in the smoke
test, so the tour can't go stale. The same application gives the tool-list test (0039)
tasks for the tools it never reached.

## Motivation

- **A new user doesn't know what to ask for.** The guides list 42 tools and many
  features; reading them takes longer than seeing them used. Asking an agent "show me what
  Sonde can do" today gets an answer made up from the README.
- **The examples show one thing each.** acme-orders is about a button that stopped
  working, stream-player about worker threads. Several have planted bugs and
  walkthroughs that depend on them, so they can't grow into a tour without breaking those.
- **Every tour is a usability test.** An agent following the tour uses the tool
  descriptions and `for-agents.md` as any user's agent would. Where it stumbles, we learn
  something, as the field tests did.
- **The tool-list test reached only some tools.** Its 13 tasks never called 14 tools,
  among them `input_drag`, `layout_overflow`, `qml_binding` and `window_resize`, because no
  example application gave them a natural task.

**Goals:**
- A user with a Qt toolchain can clone Sonde, build, and ask their agent for the tour.
- Each chapter shows a feature working in a live window, in a few minutes, and the user
  chooses which.
- The tour stays correct as Sonde changes, checked in CI without an agent.
- The application has a natural task for every tool, for the tool-list test.

**Non-goals:**
- **A replacement for the guides.** The tour shows; the guides explain. Each chapter
  links to its guide.
- **A recorded demo or a video.** Those don't adapt to the user's questions, and go
  stale.
- **Running without a desktop.** The tour is visual. Offscreen is for the tests only.

## Design

### The application

`examples/tour`, a Qt Widgets main window with a Qt Quick panel in it (a
`QQuickWidget`), so both kinds of UI are in one application. Each part is there for a
chapter:

| Part | For |
|---|---|
| A table of items (a model), with a filter field and Add, Remove buttons | `model_read`, `model_locate`, input, `state_wait` |
| A form whose side panel overflows when the window is narrow | `layout_explain`, `layout_overflow`, `window_resize`, `object_at` |
| Menu and toolbar actions, with shortcuts | `action_list` |
| A log category, and a status message shown briefly | `event_read`, `event_wait` |
| A slider and a dial whose values are bound in QML, one binding broken by a button | `qml_eval`, `qml_binding`, `state_record` |
| A list to reorder by dragging | `input_drag` |
| A worker thread with an event loop, filling a queue; a "Process all" button that blocks the main thread for a moment | worker-thread objects, `app_status`, `app_stall_arm`, `app_freeze`, stack samples |
| Signals with arguments | `signal_watch`, `signal_trace_start` |

It has no planted bugs, except in the last chapter's (below), which a switch turns on.

### The instructions

- **`examples/tour/TOUR.md`** is for the agent. It starts with how to run the tour:
  start the application (`sonde start`), offer the chapters as a short menu, and let the
  user choose; keep each chapter to a few calls and a few sentences; stop after each and
  ask whether to go on.
- **`examples/tour/AGENTS.md`** (and a `CLAUDE.md` that includes it) points an agent that
  opens the folder at `TOUR.md`, so "give me the tour" is enough. A `.mcp.json` connects
  Sonde through `sonde bridge`, and `.sonde/config` says how to build and start the
  application.
- **Each chapter** has the same parts:
  - **What it shows,** in a sentence the agent can say to the user;
  - **the calls,** as tool and arguments;
  - **what to point out** in the answers: what to look for, not the output itself, which
    changes with the platform, the window size and Sonde's version;
  - **the user's turn,** where there is one: `app_handover` with a message ("drag a row,
    then press Done"), then what the agent shows about what they did;
  - **the guide** to read for more.
- **The chapters,** about ten:
  1. What is on screen (windows, the object tree, an object's properties).
  2. Driving it (clicks, typing, keys; where input went; waiting for a result).
  3. Tables (reading a model, finding a row, acting on it).
  4. What changed (a snapshot and a diff; a signal watched; a trace of what fired).
  5. Layout (why something is that size; what sticks out; another window size).
  6. The log and events.
  7. QML (state, and a binding that broke).
  8. Over time (a recording; a live chart in a window of the agent's own).
  9. Freezes and threads (a freeze on purpose, its stack, the worker thread's objects).
  10. Repro scripts (a script that checks itself, with `sonde run`).
  11. Now you try: the switch plants a bug; the user describes the symptom to the agent,
      who finds it with what the tour showed.

### Only when asked

The tour is for a user who asks for it. An agent that offers it unasked, or keeps going
when the user wants to work, is a nuisance, and to a user who knows Sonde an insult. As
with feedback ([0046](0046-feedback-when-asked.md)), the wording does the work:
- **Only the tour's folder mentions it to agents.** `examples/tour/AGENTS.md` applies to
  an agent working there. Sonde's server instructions, the tool descriptions and
  `for-agents.md`'s instructions to agents never suggest it. `for-agents.md` names it only
  in a line for people ("to see what Sonde can do, ask your agent for the tour in
  `examples/tour`").
- **`AGENTS.md` starts with the condition:** follow `TOUR.md` only when the user asks for
  a tour, a demonstration, or what Sonde can do. Asked for anything else, such as to work
  on the tour application, fix it, or try one tool, do that, and don't mention the tour.
- **`TOUR.md` keeps the user in charge:**
  - offer the menu once, at the start, and take a chapter by name or number;
  - when the user picks one tool or feature, show that and stop, rather than walking
    through the rest;
  - skip what the user says they know, without explaining it anyway;
  - after each chapter, ask once whether to go on; on "stop", "enough" or silence, stop,
    and don't offer the tour again in that session;
  - never ask the user to try something; say they can, through `app_handover`, and go on
    if they don't.

### Keeping it correct

- **`examples/tour/tour.js`,** a repro script (0035), makes each chapter's calls in order
  and checks what each chapter tells the agent to point out. The smoke test runs it
  against the application offscreen. When a tool changes in a way that breaks a chapter,
  the smoke test fails, not a new user's first try.
- **Every tool appears in a chapter.** A check, beside the tool sweep's (0060), fails if a
  tool is in neither `TOUR.md` nor a list of tools left out on purpose, with a reason.

### A harness for the tool-list test

The tool-list test (0039) gives agents tasks written as a person would, naming no tool,
and checks the result. `TOUR.md` names tools, so it isn't one of those tasks. The
application is: the next run of the test adds tasks on it, for the tools no task reached
("make the window narrow enough that the side panel is cut off, and say which field is
cut", "put the third row first"). Writing those tasks is part of that next run, not of
this design.

### Guides

- **The README** gets a "Try the tour" section near the top: build, `cd examples/tour`,
  ask your agent "give me the tour".
- **`using.md`** points to it, and **`for-agents.md`** in its line for people only (above); `features.md` gets a
  line; `examples/README.md` a row; the changelog an entry.

## Alternatives considered

- **Build the tour on the existing examples.** They are shaped around their own
  walkthroughs and planted bugs, and a tour across several applications would restart
  between chapters.
- **Two applications, one Widgets, one Quick.** Closer to what a user has, but twice the
  maintenance, and a tour that restarts halfway. A `QQuickWidget` shows both in one
  window.
- **A tour written for the user, not the agent.** The user would run `sonde` commands
  from a terminal. It would show the commands, not what an agent does with them, which is
  what a user wants to see.
- **Fixed expected output in `TOUR.md`.** Easier for the agent to compare, but it would go
  stale, and differ on every platform; "walkthroughs show real output" holds for the
  guides, where the output is recorded, not for instructions an agent follows.
- **No planted bug.** Smaller, but the last chapter is where the user sees the agent use
  the tools on its own, which is the point of Sonde.
- **No check in CI.** The tour would break silently the first time a tool changed.

## Decisions as proposed

1. **A new example, `examples/tour`,** built for the tour. *Alternative:* the existing
   examples.
2. **One application, Qt Widgets with a Qt Quick panel** (`QQuickWidget`). *Alternative:*
   two applications.
3. **`TOUR.md` for the agent,** with `AGENTS.md`, `CLAUDE.md`, `.mcp.json` and
   `.sonde/config`, so "give me the tour" is enough. *Alternative:* a tour for the user,
   with `sonde` commands.
4. **Chapters the user chooses,** each saying what to point out, never the output; with
   `app_handover` for the user's turns. *Alternative:* one fixed run, with expected
   output.
5. **A last chapter with a bug** that a switch plants, for the agent and user to find.
   *Alternative:* no planted bug.
6. **`tour.js` in the smoke test,** and a check that every tool is in a chapter or left
   out with a reason. *Alternative:* no check in CI.
7. **The application is the tool-list test's harness;** its tasks are written when the
   test next runs. *Alternative:* write them now.
8. **The release:** 1.11.0, with 0062 and 0063, since the tour shows both.
   *Alternatives:* release 1.11.0 first, and the tour in 1.12.0.

## Decisions

All eight settled as recommended (2026-12-06), with a condition from the maintainer: the
wording must not lead agents to pester users who know Sonde or don't want a tour ("Only
when asked", above).

1. **A new example, `examples/tour`,** built for the tour.
2. **One application, Qt Widgets with a Qt Quick panel** (`QQuickWidget`).
3. **`TOUR.md` for the agent,** with `AGENTS.md`, `CLAUDE.md`, `.mcp.json` and
   `.sonde/config`, so "give me the tour" is enough; followed only when the user asks.
4. **Chapters the user chooses,** each saying what to point out, never the output; with
   `app_handover` for the user's turns.
5. **A last chapter with a bug** that a switch plants, for the agent and user to find.
6. **`tour.js` in the smoke test,** and a check that every tool is in a chapter or left
   out with a reason.
7. **The application is the tool-list test's harness;** its tasks are written when the
   test next runs.
8. **The release:** 1.11.0, with 0062 and 0063.

## Implementation notes

- **The application** is [main.cpp](../../examples/tour/main.cpp) and
  [Panel.qml](../../examples/tour/Panel.qml). Its Qt Quick panel in a `QQuickWidget`
  found that such QML couldn't be driven, which design
  [0065](0065-qml-in-a-qquickwidget.md) fixed before the tour went on.
- **Changes from the table above:**
  - no list to reorder: `input_drag` drags the slider, in the Qt Quick panel, which shows
    0065 too;
  - the chart in chapter 8 draws the items model's `done` count, on the main thread: a
    window of the agent's own can only use main-thread objects, and the worker's object
    isn't one;
  - the worker's object has no parent, so a roots provider hands it to Sonde
    (design 0059);
  - the application runs Sonde's protocol on a worker thread
    (`ServerThreading::WorkerThread`), so `app_status` answers while `app_freeze` blocks
    the main thread, which chapter 9 shows.
- **Found on the way,** with Sonde: the worker's `QTimer` was a plain member, so
  `moveToThread()` left it behind and the queue never moved; the log said "Timers cannot
  be started from another thread", from the worker's thread. And on macOS a
  `QFormLayout` keeps a field at its size hint, which a plain `QWidget` doesn't have, so
  the tags overflowed at any width; the form now lets fields grow on every platform.
- **`app_status` at the start of a freeze** said the main thread was responding, and that
  `app_freeze` was blocking it: the main thread isn't late yet in the first 250 ms. It now
  says the freeze has just begun.
- **[tour.js](../../examples/tour/tour.js)** makes each chapter's calls and checks what
  the chapter says to point out; the user's turns are left out. The smoke test runs it
  offscreen (`run_tour()` in [scripts.py](../../tests/smoke/scripts.py)), in about 15 s.
- **Every tool in a chapter:** `TheTourShowsEveryTool` in
  [test_catalogue.cpp](../../tests/gui/test_catalogue.cpp) looks for each registered tool
  in `TOUR.md`'s chapters or its "Tools the tour leaves out" section, and checks that what
  that section names are tools that no chapter shows. Left out: `ui_template_save` and
  `ui_template_delete`, which would change the user's template libraries.
- **Stack samples on Linux** name only exported functions, so chapter 9's
  `prepareBatch` is an address there. The chapter has the agent run `sonde symbolize`,
  which names it with file and line (checked in the Linux image); a repro script can't run
  commands, so `tour.js` doesn't check it. 0016's phase 2 (symbol files) would name them
  in the event itself.
- **Screenshots:** `sonde window_screenshot` and `sonde run` save `sonde-N.png` in the
  working directory, so the tour's folder has a `.gitignore` for them.

## References

- The tool-list test: [tests/tool-list/README.md](../../tests/tool-list/README.md) and
  [its results](../field-tests/tool-list.md), whose "14 tools were never called" this
  answers.
- Repro scripts: [0035](0035-repro-scripts.md) and the
  [repro-scripts example](../../examples/repro-scripts/README.md).
- The tool sweep, whose check of every tool this follows: [sweep.py](../../tests/smoke/sweep.py).
- Taking turns: [0048](0048-handing-control-between-user-and-agent.md).
