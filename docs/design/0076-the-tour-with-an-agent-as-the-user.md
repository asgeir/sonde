# 0076: The tour with an agent as the user

| | |
|---|---|
| **Status** | Accepted; phase 1 and phase 2's report implemented |
| **Created** | 2026-12-08 |
| **Updated** | 2026-12-22 |
| **Related** | [0064](0064-a-guided-tour.md) (the tour), [0039](0039-testing-the-tool-list.md) (agents on Sonde's tools), [0048](0048-handing-control-between-user-and-agent.md) (taking turns), [0029](0029-randomised-tests.md) (tests in containers), [0056](0056-a-website-for-people-and-agents.md) (`SONDE_TRACE`) |

## Summary

Run the guided tour with two agents and no person: a **guide**, which follows `TOUR.md`
as a user's agent does, and a **user**, which sees the application only in screenshots
and acts on it only with the mouse and keyboard, through the platform, as a person does.
A small orchestrator passes what each says to the other. The application runs in a
container with a real X server and a window manager, so windows are activated, focused
and covered as on a desktop. A run ends in a report: what each chapter did, objective
checks from Sonde's own trace, and what each agent says hindered it. It is an
evaluation, run by hand like the tool-list test (0039), not a test in CI.

## Motivation

The first trial run of the tour, by the maintainer on 2026-12-08, was rough: mostly
non-interactive, and the agent got confused at some steps. Its feedback found six real
problems, and a theme behind several of them: the tour's window wasn't active while the
agent drove it, because the person was typing in the terminal. Shortcuts didn't fire,
focus read as none, and a real freeze was reported as one that might not be real. The
first batch of fixes is "Fix what a trial run of the tour found (docs and tour)"
(2026-12-08).

That run cost a person an hour, on one platform, once. The tour changes with every tool
and every chapter; `tour.js` checks in CI that each chapter's calls still work, but not
whether the tour works *as a conversation*:
- whether the guide offers the user's turns, and hands over the window;
- whether a user who doesn't know Sonde can follow it;
- whether the guide gets confused by what the tools say;
- what goes wrong when the window isn't active, or is covered.

Goals:
- A run, started by one command, that takes the tour from start to end with no person.
- The user acts through the platform, so activation, focus and stacking behave as on a
  desktop; it never uses Sonde.
- The guide is set up as a user's agent is: `TOUR.md`, the folder's `.mcp.json`, and
  `sonde` on its path.
- A report a maintainer can act on: objective checks, both agents' feedback, and the
  transcripts kept privately.

Non-goals:
- A pass/fail test in CI. Two agents won't do the same thing twice, so a gate on them
  would be flaky by design ([AGENTS.md](../../AGENTS.md): "A flaky test is a timing
  bug"). What a run finds becomes an ordinary bug with an ordinary test.
- macOS. The trial run was on macOS, whose activation rules differ from X11's; a run on a
  desktop session there would take over the maintainer's screen. Later, if X11 misses
  what macOS shows (open questions).
- Judging the answers' wording automatically. The report shows them; a person reads it.

## The MCP specification

Nothing in MCP addresses running agents against a server to evaluate it; this is tooling
around Sonde, not protocol. Checked, from the survey of 2026-12
([docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)), not read again
for this document:
- **The official conformance suite**
  ([modelcontextprotocol/conformance](https://github.com/modelcontextprotocol/conformance)):
  tests that a server speaks the protocol, scenario by scenario. Not suitable: it checks
  messages, not whether an agent can use the tools. The two are complementary; the suite
  has its own design, next in the queue.
- **Sampling** (a server asking the client's model): deprecated by
  [SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577), and
  not relevant: the user agent is a client of its own tools, not something Sonde asks.
- **Elicitation** (a server asking the person a question): not relevant; Sonde asks
  nothing, and the tour's questions are the guide's, in chat.

## Design

### The pieces

```
  host                                   container (no network)
  ----                                   ----------------------
  orchestrator (tests/tour-run/run.py)
   |-- guide: claude -p, in a copy of     Xvfb + window manager
   |   examples/tour                        |
   |     ../../build/sonde  ---- docker exec -i ---->  sonde (start, stop, run, bridge, tools)
   |     .mcp.json: sonde bridge ------------------->  sonde-tour (the application)
   |                                                     ^
   `-- user: claude -p, one MCP server:                  | X events
         tour-user (screenshot, click, ... ) -- docker exec --> xdotool, screenshots
```

- **The container** is built from the sonde-dev image, with Xvfb, a small window manager
  (Openbox), `xdotool`, and a screenshot tool. It has no network and no capabilities, as
  the chaos test's has, and runs with `--rm`. Nothing from the host is mounted but the
  guide's copy of the tour folder (below) and an output folder. No `~/.claude` is mounted,
  ever: the agents run on the host.
- **The guide** is a headless Claude Code session (`claude -p`, streaming JSON in and
  out), as in 0039, started in a copy of `examples/tour`, laid out as in the repository so
  that `../../build/sonde` resolves. There, `build/sonde` is a wrapper that runs the real
  `sonde` in the container (`docker exec -i`), with the same arguments, in the same folder,
  which is mounted there. So the guide's `sonde start` builds and starts the application
  in the container, its `.mcp.json`'s `sonde bridge` connects over the local socket as a
  user's would, and chapter 10's script, written in the folder, is there for `sonde run`.
  Its built-in tools are limited to reading and writing in its folder and running
  `../../build/sonde`.
- **The user** is a second headless Claude Code session, with no built-in tools and one
  MCP server, `tour-user`, a small stdio server in Python (standard library only). Its
  tools act on the X server through `docker exec`: `screenshot`, `click`, `double_click`,
  `drag`, `scroll`, `type_text` and `press_keys`, in screen pixels, one to one with the
  screenshot. It can't reach Sonde, the source, or `TOUR.md`.
- **The orchestrator** starts the container and both sessions, and relays: when the
  guide's turn ends, its last message goes to the user as the user's next prompt; when
  the user's turn ends, its message goes back to the guide. It ends the run when the guide
  says the tour is over, when the user says to stop, or at a limit (decision 5).

### The user

The user's prompt sets the part it plays, which the orchestrator chooses per run:
- **who:** a Qt developer who has just built Sonde and asked their agent for the tour, and
  who doesn't know Sonde's tools;
- **what it may do:** look at the window, try what the guide offers, ask when something
  is unclear, say when it has had enough;
- **what it reports:** at the end, in a fixed form, what was clear, what wasn't, and
  where it lost track.

**Talking moves the focus.** A person answers in a terminal, which takes the keyboard
focus from the tour's window: the cause of half of the trial run's findings. So when the
user's turn ends, the orchestrator activates a terminal window in the container (an
`xterm`, doing nothing), as typing the answer would. The tour's window is active again
only if the user clicks it, or the guide's hand-over does it.

### What a run records

In an output folder per run:
- both transcripts (stream JSON), and the conversation as plain text;
- Sonde's protocol trace (`SONDE_TRACE`, 0056): every request the guide made, and its
  answer;
- the application's output, and a screenshot whenever the user took one.

### The report

`tests/tour-run/report.py` reads a run's folder and writes a summary:
- **Objective checks,** from the trace and the transcripts:
  - which chapters were given, and whether each made the calls `TOUR.md` lists;
  - errors from tools, and calls refused while the user had control;
  - whether the application was started once and stopped at the end, and never started
    again in the middle (the trial run's chapter 10);
  - whether the guide offered the user's turns and handed over the window;
  - whether the planted bug was found in chapter 11, and by which calls;
  - turns, tokens and time for each agent.
- **Each agent's feedback,** asked for at the end in the form of the trial run's: what
  hindered, most costly first; errors and large replies; what helped.

The summaries go to `docs/field-tests/tour-runs.md`, without the transcripts, which stay
in the private field-test folder, as for 0039.

### Running it

```bash
python3 tests/tour-run/run.py                     # one run, default models and user
python3 tests/tour-run/run.py --guide-model claude-opus-5-5 --user novice --runs 3
python3 tests/tour-run/report.py build-tour-run/<run>
```

It needs Docker and a signed-in `claude`. It refuses to start without Docker, as the
chaos test does.

### Phases

1. **One run end to end:** the container, the `sonde` wrapper, `tour-user`, the
   orchestrator, the transcripts and the trace. Done when a run reaches chapter 11 with
   no person, and its transcripts can be read.
2. **The report,** with the objective checks, and the first runs written up in
   `docs/field-tests/tour-runs.md`. Each finding becomes a bug, fixed with its own test.
3. **More users,** if the first runs suggest them: one who skips chapters, one who takes
   every turn, one who stops early.

## Decisions

Each with a recommendation first. All six recommendations were accepted on 2026-12-08.

### 1. An evaluation, not a test

- **Recommended: run by hand, with a report,** as the tool-list test (0039) and the field
  tests are. After a change to `TOUR.md`, to a tool's answers, or before a release.
- *In CI, as a gate:* flaky by design (two agents never take the same path), a cost on
  every push, and a secret in CI. Rejected.
- *In CI on a schedule, reporting only:* possible later, once the runs prove useful and
  their cost is known; it would need an API key in CI. Not now.

### 2. Which models

- **Recommended: the guide on Sonnet (`claude-sonnet-5-5`) by default, the user on Haiku
  (`claude-haiku-5-5`),** both changeable per run. The guide stands for the agent a user
  runs, so a weaker model would find problems no user meets, and we would rewrite
  `TOUR.md` for them. The user should be a little naive, so Haiku suits it, and it is
  cheap for a part that is mostly looking and clicking.
- *Both on Haiku,* as first suggested: cheapest, but it measures Haiku's limits more than
  the tour's. Worth a run now and then, to see how well `TOUR.md` holds up on a small
  model; not the default.
- *Both on Opus:* most capable, most expensive, and it would hide confusion a typical user's
  agent would show.

### 3. How the user sees and acts

- **Recommended: through the platform,** X events from `xdotool` on a real X server with
  a window manager, and screenshots of the whole screen. Only then do activation, focus,
  stacking and the hand-over panel behave as on a desktop.
- *Through Sonde's own tools* (`window_screenshot`, `input_*`): simplest, but they act
  inside Qt, where the window is always active and nothing covers it. The trial run's main
  theme would never show. Rejected.
- *Computer use on the maintainer's macOS desktop:* most faithful to the trial run, but it
  takes over the screen for an hour, and isn't repeatable. Later, if needed (open
  questions).

### 4. Where the agents run

- **Recommended: on the host, with the signed-in `claude`, and the application in the
  container,** reached through the `sonde` wrapper and `docker exec`. No credentials enter
  the container, and the container needs no network.
- *Everything in the container,* with an API key in its environment: simpler plumbing,
  but the container then needs a way out to the API, and it needs a key the runs don't
  use today (0039 used the subscription).

### 5. When a run ends

- **Recommended:** when the guide stops the application at the end of the tour, when the
  user says to stop, or at a limit: 120 exchanges or 90 minutes, whichever comes first,
  both changeable. A run that hits a limit is reported as such, with how far it got.
- *No limit:* a confused pair could go on for hours.

### 6. What the user knows

- **Recommended: only what a new user knows:** that it asked for the tour, the window it
  sees, and what the guide says. Not `TOUR.md`, not the source, not Sonde's tools.
- *Give it `TOUR.md`* so it can tell when the guide skips something: the report's
  objective checks already do that, and a user who knows the script isn't a new user.

## Alternatives considered

- **Replay a recorded conversation** instead of a second agent: deterministic, but it
  can't react to what the guide does differently, which is the point.
- **One agent playing both parts:** cheaper, but it knows what the guide knows, and would
  never be confused the way a user is.
- **Only the guide, with scripted answers** ("yes", "next chapter", "no thanks"): checks
  that the guide finishes, not whether the turns work, and the hand-over would never be
  clicked.

## Open questions

- **Is X11 enough?** The trial run's activation problems were on macOS. X11 with a window
  manager has activation and focus too, and the terminal trick should reproduce the main
  case, but Openbox isn't macOS. If the reports miss what users on macOS meet, a variant on
  a macOS desktop (computer use) can follow.
- **Cost of a run.** Unknown until phase 1: the trial run was about an hour. The report
  gives tokens per agent, so the default models can be revisited.
- **Streaming JSON input** to `claude -p`, to keep each session open across the
  conversation: to confirm in phase 1, with `--resume` per message as the fallback.

## Implementation notes

Phase 1 is in `tests/tour-run/` ([its README](../../tests/tour-run/README.md)). Its third
run on 2026-12-08 took the tour from start to end with no person: all eleven chapters,
three hand-overs, and the planted bug found by the user on screen
([the report](../field-tests/tour-runs.md)). Changes from the design above:
- **The guide's turn doesn't end at a hand-over.** `TOUR.md` has the guide call
  `app_handover`, then wait in `event_wait` until the user hands control back, inside one
  turn. Taking turns strictly would deadlock there. So `run.py` reads the guide's stream as
  it comes, and when `app_handover` hands control to the user, gives the user its turn at
  once. What the user types then reaches the guide with its next message, as a person's
  queued message does.
- **The user sees the tool calls.** A person in Claude Code sees a line for each of the
  agent's tool calls. Without them, the first run's user couldn't tell its own steps from
  the guide's, and spent four exchanges on it. `run.py` now passes a line for each call,
  in order with the text, but not the calls' answers.
- **Every action answers with a screenshot.** `tour_user.py`'s actions return a screenshot
  taken 0.4 s after them, so the user sees what it did without another call.
- **No maintainer's settings.** Both agents run with `--setting-sources project,local`,
  so neither reads `~/.claude/CLAUDE.md`. Without that, a headless session is told who
  the maintainer is, and the user agent would play them, not a new user.
- **The cost** in `run.json` is the last result's: each result gives the session's total
  so far.
- **The application's first window is active** at the start: Openbox activates a new
  window, as macOS does for an application started from a terminal. It stays so until
  the user answers.
- **The terminal waits for Openbox.** A window mapped before the window manager runs isn't
  managed, so it has no frame and can't be activated.

Phase 2's report is `tests/tour-run/report.py`, in "Report on a tour run (0076)"
(2026-12-22). The first runs' findings were checked and fixed before it, in "Fix what the
tour runs found" (2026-12-22). The first run with the report, run 5,
is in [the field test](../field-tests/tour-runs.md#run-5-after-the-fixes). Changes from
the design above:
- **The transcript, more than the trace.** The guide's transcript has the same calls and
  answers as Sonde's trace, with the guide's words between them, which place a call in its
  chapter. The trace gives what only it has: how often the application started.
- **A call's chapter is worked out,** from the calls `TOUR.md` lists and from the guide's
  "Chapter 5 …", as nothing in a call says it. A guide that takes the chapters in another
  order is followed; a stray call between two chapters may be counted with either.
- **The largest replies are listed,** which the design left to the agents' feedback: every full
  run so far complained of them.
- **The report has a unit test,** `TourRun.Report`, which also checks that `TOUR.md`'s calls
  can still be read. The runs stay out of CI.
- **The user agent is told to write its messages itself.** In run 4 it typed its request
  into the terminal window with `type_text`, and the guide got "I've sent the request"
  instead. Its part now says that its message is what reaches the agent. Run 5 showed that
  this isn't enough: since "Fix what tour run 5 found" (2026-12-22), `terminal.sh` keeps
  what is typed in that window, and `run.py` passes it on.

## References

- `examples/tour/`: `TOUR.md`, `tour.js`, `.mcp.json`, `.sonde/config.json`.
- `tests/tool-list/`: the harness of 0039, whose `claude -p` setup this one follows.
- `tests/chaos/run.py`: the container's limits.
- [docs/guide/developing.md](../guide/developing.md): `SONDE_TRACE`, every request and
  reply as a line of JSON.
- [docs/field-tests/](../field-tests/): where the reports go.
