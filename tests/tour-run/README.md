# The tour with an agent as the user

Two headless Claude Code sessions take the guided tour
([examples/tour](../../examples/tour/)) with no person:
- **The guide** follows `TOUR.md`, as a user's agent does.
- **The user** sees the screen only in screenshots, and acts only with the mouse
  and keyboard, through X.

Design [0076](../../docs/design/0076-the-tour-with-an-agent-as-the-user.md) says why
it is built this way.

It is never part of `tools/check.py` or CI: it needs Docker and a signed-in Claude
Code, and every run costs tokens.

## What it runs

**The container** (`Dockerfile`, `desktop.sh`) is the `sonde-dev` image with these
added:
- Xvfb, at 1280×800;
- Openbox, so windows are activated, focused and covered as on a desktop;
- `xdotool` and ImageMagick;
- an `xterm` that stands for the terminal the user types in.

It runs with `--rm`, no network and no capabilities. Only two folders are mounted:
the guide's copy of the tour folder, and the run's `trace` folder.

**The guide** is `claude -p`, started in a copy of `examples/tour` in a temporary
folder outside the checkout:
- In the copy, `../../build/sonde` is a wrapper that runs the real `sonde` in the
  container (`docker exec -i`), in the same folder there. So `sonde start` builds
  and starts the application in the container, and the folder's `.mcp.json`
  connects through `sonde bridge` as a user's would.
- Its built-in tools are the file tools, and `Bash` for `../../build/sonde` only.

**The user** is a second `claude -p` session:
- It has no built-in tools.
- Its only MCP server is `tour_user.py`, which offers `screenshot`, `click`,
  `double_click`, `drag`, `scroll`, `type_text` and `press_keys`. They act through
  `docker exec xdotool`, and each answers with a screenshot taken after it.
- Its part is set by `--user`; `USERS` in `run.py` holds the parts.

Neither agent reads the maintainer's settings or `~/.claude/CLAUDE.md`
(`--setting-sources project,local`).

**`run.py`** passes the messages between the two. What it passes from the guide is
what a person sees in Claude Code's terminal: the guide's text, with a line for each
tool call (`⏺ sonde-tour - input_click({"target": "addButton"})`), in order, but not
the calls' answers. It also does three other things:
- **At each hand-over:** when the guide's `app_handover` hands the user control,
  the user gets its turn while the guide waits in `event_wait`, as a person acts
  while their agent waits. What the user types meanwhile reaches the guide with
  its next message.
- **After each of the user's answers:** it activates the terminal window, as typing
  the answer would. If the user also typed into that window with `type_text`, the
  guide gets that text first (`terminal.sh` keeps it), then the answer.
- **At the end:** it asks each agent for feedback.

A run ends at the first of these:
- the guide runs `sonde stop`;
- the user says `[stop]`;
- the limits are reached: 120 exchanges or 90 minutes by default.
- a turn fails, such as when Claude Code's login has expired: the run says why, rather
  than pass the error between the agents as a message.

## Running it

```bash
python3 tests/tour-run/run.py
```

The first run builds `sonde-dev`, all of Sonde but not its unit tests, which takes a while.

Options:
- `--guide-model`: `claude-sonnet-5-5` by default.
- `--user-model`: `claude-haiku-5-5` by default.
- `--user newcomer`: the part the user plays.
- `--exchanges 120` and `--minutes 90`: the limits.
- `--out DIR`: where the records go.
- `--no-build`: use the images as they are.

## The report

```bash
python3 tests/tour-run/report.py build-tour-run/<time>
```

It prints a report on the run and writes it to the run's folder as `report.md`:
- **Chapters:** which were given, and which of the calls `TOUR.md` lists each one made. It
  reads the run's own `TOUR.md`, so an old run is held to the tour it was given. A call in
  the user's turn, or in an item that begins with "If", is never counted as left out.
- **Tool errors,** and calls refused, by Sonde while the user had control or by Claude
  Code's permissions.
- **The application:** whether it started once and was stopped at the end.
- **Hand-overs:** how many, where, whether the panel was closed, and whether the keyboard
  stayed with the terminal.
- **The planted bug:** whether the guide planted it, named the cause, took it out and
  checked, and with which calls.
- **Replies:** how much text the tools answered with, and the largest answers.
- **Tokens, cost, and both agents' feedback.**

It checks what the records hold, and doesn't judge the tour. Two things are worked out, and
may be wrong: which chapter a call belongs to, and which sentence names the bug's cause,
which it quotes. `test_report.py` tests it in the unit tests, on records made up there.

## What a run leaves

Everything goes in `build-tour-run/<time>/`:

| File | What |
|---|---|
| `conversation.md` | What each said to the other, with the time |
| `guide.jsonl`, `user.jsonl` | Both transcripts (stream JSON), with `.stderr` beside them |
| `trace/` | Sonde's trace (`SONDE_TRACE`): every request the guide made, and its answer |
| `screenshots/` | Every screenshot the user took |
| `workspace/` | The guide's tour folder afterwards, `.sonde/state/app.log` included |
| `feedback-guide.md`, `feedback-user.md` | What each says hindered and helped |
| `report.md` | The report, once `report.py` has run |
| `run.json` | How it ended, exchanges, minutes, each agent's turns, tokens and cost in US dollars, and `terminalNotActive`: each time the terminal wasn't the active window after a guide turn or at a hand-over, which should never happen ([0078](../../docs/design/0078-acting-on-an-inactive-window.md)) |

The transcripts may hold the maintainer's account details. Keep them in the
private field-test folder, and write up only summaries, in
[docs/field-tests/tour-runs.md](../../docs/field-tests/tour-runs.md).
