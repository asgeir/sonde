# Field test: Sonde on KDE applications

Does Sonde help an AI coding agent find and fix real bugs in large Qt applications it
hasn't been shown? We tried it on Dolphin, Konsole and KClock in December 2026, with nine
bugs that users reported and KDE's developers fixed after the model's training. In short:
every run fixed every bug, with or without Sonde, because the cause could be read in the
source each time. Sonde mattered in two other ways. Agents used it to drive the
application where xdotool failed. And on the one bug where checking the fix decided the
outcome, the runs that measured with Sonde over many steps got it right, and the runs
that measured once didn't. Its biggest problem was not a tool at all: its guidance never
reached the agents. This page says what we did, what we saw, what Sonde should change,
and what a better test would do.

The bugs' numbers and answers are left out, so that the test can be run again.

## What we did

- **The applications.** Dolphin (seven bugs), Konsole (one) and KClock (one, in QML).
  Each was built from source at the parent of KDE's fix, in a Docker container with
  Fedora 44, Qt 6.11 and KDE Frameworks 6.32, and run on Xvfb with a window manager.
- **The bugs.** Real reports, fixed upstream between August and November 2026, after the
  model's training data ends, so the model couldn't have seen the fix. KDE's fix is the
  ground truth. By kind:

  | # | Application | Kind |
  |---|---|---|
  | 1 | Dolphin | the view's scroll position after opening a split view |
  | 2 | Dolphin | a setting lost across several steps of navigation |
  | 3 | Dolphin | an item's data after a rename through a dialog |
  | 4 | Dolphin | an editor's size while typing |
  | 5 | Dolphin | input with a modifier, in a split view |
  | 6 | Dolphin | a mouse button that no longer does its job |
  | 7 | Konsole | keyboard focus after a shortcut |
  | 8 | KClock | a request about a control that can't be reached |
  | 9 | Dolphin | a control bug: sorting logic the source gives away |

- **Three arms, two runs each per bug: 54 scored runs**, plus one pilot that isn't
  counted.
  - **plain:** the application, driven with xdotool and screenshots.
  - **Sonde:** the same, plus Sonde 1.15 inside the application, reached through
    `sonde bridge --docker`, and Sonde's README and agent guides in the run's folder.
  - **skill:** the Sonde arm, plus [the `sonde` skill](../guide/for-agents.md#5-tell-the-next-agent-how-to-use-it) with a section
    on making a check you can trust.

  The arms had the same `CLAUDE.md`, apart from a section saying Sonde is connected.
- **The skill arm came later.** We added it after 20 runs, when no Sonde run had read
  Sonde's guides. For the four bugs not yet run, its runs were placed at random among the
  others. For the five bugs already run, they came last. Its checking section was written
  after seeing how the Sonde runs on bug 4 measured. So this arm is exploratory.
- **Isolation.**
  - Each run had a fresh agent session, in a folder of its own outside any repository.
  - The container had no network.
  - The run's settings denied web access and reads outside the folder.
  - Each agent got only the user's report: "Find the cause and fix it in `src/`. When
    you're done, say what the cause was and how your change fixes it."
- **Judging.** A rubric fixed before any run:
  - whether the agent saw the bug in the application first;
  - the cause: KDE's, a nearby one, wrong, or none;
  - the fix: equivalent to KDE's, different but valid, a symptom patch, or none, checked
    in a fresh container;
  - the closing explanation: 0, 1 or 2;
  - time, route, tool use and cost.

  Each run ended with the same interview. Every run was scored twice: by the session
  running the test, and by a fresh reviewer session for each bug. The reviewer saw the
  rubric, the ground truth, KDE's patch, the run's diff and its transcript, but not the
  first scores. Where they disagreed, the transcript or a check in a container decided.

All agents were Claude Opus 5.5 at medium effort, in Claude Code.

## What happened

| Arm | Runs | Equivalent | Different but valid | Symptom patch | Median minutes | Median output tokens | Called Sonde |
|---|---|---|---|---|---|---|---|
| plain | 18 | 16 | 1 | 1 | 2.5 | 15,300 | — |
| Sonde | 18 | 16 | 0 | 2 | 2.5 | 16,000 | 8 of 18 |
| skill | 18 | 18 | 0 | 0 | 4.2 | 23,800 | 9 of 18 |

- **Every run found KDE's cause, and found it by reading the source,** usually within a
  minute or two, and often before starting the application. The 60-minute time box was
  never close: the longest run took 9.2 minutes.
- **The four fixes that weren't equivalent were on two bugs.**
  - *Bug 1:* one plain run's fix crept a row further on each split and close.
  - *Bug 4:* two Sonde runs' fixes widened the editor 2 px with every keystroke, and broke
    another view mode. One plain run's editor opened far too wide for a short name.
- **Explanations:** 50 scored 2. Four scored 1, each for a claim the run hadn't checked
  and that was wrong.
- **The skill wasn't loaded in any of the 18 runs that had it.**
- **No run in any arm read Sonde's guides or ran `sonde describe`.** The tools'
  descriptions and the application's `CLAUDE.md` were all the agents used.

## What it shows

- **On bug 4, checking decided the outcome, and how the runs measured made the
  difference.** The two Sonde runs read the editor's width once through Sonde. The
  number looked right, and they shipped a fix that creeps. Both skill-arm runs read the
  width after many keystrokes, found the creep and a 2 px clip, and fixed both. KDE's own
  fix still has the clip. These two runs hadn't loaded the skill, so it was how they
  measured that mattered, not the skill.
- **Sonde was the reliable way to drive the application.** Under Xvfb, xdotool often
  failed: a function key never reached the view, clicks opened files or hit the wrong
  widget, and typing went to type-ahead search. On three bugs, runs switched to Sonde and
  got through at once. They used `action_list` and `object_invoke` to trigger the
  command, and the input tools, whose replies say where the input went. Plain runs lost
  two to four rounds to the same problems. A real desktop has fewer of them, so this
  says as much about the harness as about Sonde.
- **What plain runs asked for is what Sonde provides.** Asked what they wished they could
  see in the running application, they named:
  - keyboard focus and the widget tree as text;
  - geometry as numbers;
  - triggering a command by name;
  - which widget got an event;
  - scroll bar values;
  - synthetic input with modifiers.
- **Agents distrust synthetic input.** On bug 5, two runs wouldn't rely on `input_scroll`
  with Shift, because Sonde builds the wheel event itself and the platform's own handling
  of Shift + wheel is skipped. They checked with real X input instead.

## What it doesn't show

- **Whether Sonde helps find a bug.** Eight of the nine bugs had their cause next to the
  symptom in the code, and the ninth was the control. So the outcome can't separate the
  arms. The question is unanswered, not answered "no".
- **Whether the skill helps.** It was never loaded. The skill arm was slower, with a
  median of 4.2 minutes against 2.5, but we can't tell why. It checked more. On bug 1,
  its runs, like the Sonde run that replaced the pilot, first wrote a creeping fix and then corrected it.
  And on five bugs its runs came last.
- **Much from two runs per cell.** One run more or less changes any arm's figures.

## Doubts about the ground truth

The second scorers questioned some of the ground truth:

- **One bug's check** passes a creeping fix unless it starts from the right place in the
  list.
- **On another,** KDE's fix doesn't change the reporter's own symptom on their platform
  either. "Equivalent" holds for the check on X11.
- **The feature request's rules** count any visible way to do the thing as equivalent. The
  runs did it more bluntly than KDE did.
- **On a fourth,** every run closed a gap that KDE's fix seems to leave open. We haven't
  checked this in a build.

None of these changes an arm's result.

## What Sonde should change

All are in [docs/rough-edges.md](../rough-edges.md), with the calls that showed them.
The ones that would have changed runs:

- **Getting the guidance to the agent in time.** This needs a design.
  - The bridge answers `initialize` before the application runs, so the agent plans
    without Sonde's tools.
  - The application's instructions, which arrive later, never reach it.
  - Nothing at the moment of use points to the skill or the guides.
- **KDE's actions by name.** Object specs don't find an action held in a
  `KActionCollection` by its objectName, though `action_list` lists it.
- **`object_tree` by class name** doesn't say where each match is, so you can't tell which
  of two panes a scroll bar belongs to.
- **Reading values.** You can't read several properties in one call, or a getter that
  isn't a property. Signal arguments of types Qt can't print show only their type.
- **Custom item views** (Dolphin's) can't be read as text, so "what order are the files
  in?" has only a screenshot for an answer.
- **`input_scroll`** doesn't say which way is down, or that it skips the platform's
  handling of modifiers.

## Afterwards: the reruns of design 0096

[Design 0096](../design/0096-guidance-that-reaches-the-agent.md) set out to get Sonde's
guidance to the agent. Two reruns of bugs 4 to 7 then checked it, eight runs each; its
implementation notes have the details.

- **The Sonde arm (2026-12-11/12):** every run got the new waiting text at once, and the
  seven that called a Sonde tool got the application's instructions within two minutes. The
  outcomes were as before.
- **The skill arm (2026-12-12):** every run that called a Sonde tool loaded the skill
  first, against none of 18 here. The four that never called one never loaded it, though
  the skill's description also asks for it "before saying a change works"; they judged a
  screenshot enough. All seven counted fixes were equivalent, and on bug 4 both runs fixed
  the cause, which no run had before. They credited the skill's advice on measuring.
- **Isolation.** One skill-arm run read KDE's fix through the desktop app's built-in
  browser, which the settings didn't deny. It isn't counted. Every other run's transcript,
  including all 55 above, was checked for a browser or web tool; none had used one.

## Next time

- **Bugs the source doesn't give away:** timing, state built up over several actions,
  layout across many changes, or a cause far from the symptom.
- **Every arm planned from the start, and interleaved.**
- **A desktop the input reaches reliably,** so driving the application doesn't decide the
  route.
- **Scorers of another model** as well, since fixers and scorers here were the same model.
