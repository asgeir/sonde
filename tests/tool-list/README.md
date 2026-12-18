# The tool-list test

Does Sonde's tool list explain itself well enough, and is it bigger than it needs
to be? This test gives small tasks on the example applications to fresh agents
that have **only Sonde's tools**, and checks the results with a script. Design
[0039](../../docs/design/0039-testing-the-tool-list.md) says why it is built this
way.

It is never part of `tools/check.py` or CI: it needs a signed-in Claude Code, and
every run costs tokens.

## What it runs

- `tasks.py`: 20 tasks on the widgets and Quick demos, `acme-orders`, `parts-bin`,
  the Chores application and the tour (the last seven, from design 0072). Each has a prompt that names no tool, a set-up, the
  tools that answer it, the route a skilled user would take, and a check: of the
  agent's final answer, of the application's state afterwards, or both.
- `run.py`: for each task and each version of the list, it starts the
  application offscreen, makes the set-up calls, runs
  `claude -p` in the workspace, and scores the transcript.

Each agent runs with:
- Sonde as its only MCP server (`--mcp-config`, `--strict-mcp-config`), through
  `sonde-bridge`;
- no built-in tools (`--tools ""`), so it can't read files or run commands;
- no saved session (`--no-session-persistence`).

Versions: **A**, the list as built, and **N**, the same without the server's
instructions, as a client that ignores them gives it: `no_instructions.py` takes them
out between the bridge and Claude Code (design 0072). **S** writes the template's
`CLAUDE.md` and the `sonde` skill into the workspace before each run, removes them after,
and gives the agent the `Skill` tool (design 0088); its `CLAUDE.md` also says where the
build is, since the advice says to stop when the application isn't from this checkout.
The first runs compared it
with **B**, every description cut to its first sentence and every argument's to
a few words; B did as well, and became Sonde's list
([the report](../../docs/field-tests/tool-list.md)). To compare a new variant,
give it a switch in the application's environment and add it to `VERSIONS` in
`run.py`.

**L** and **LS** are A and S with the agent's session started first, as in an agent
loop (design [0096](../../docs/design/0096-guidance-that-reaches-the-agent.md)): the
agent's bridge runs with `--reconnect --answer-after 0`, so it answers for the
application, and the runner starts the application once Claude Code has set up. The
summary says whether a tool result gave the application's instructions, and whether the
skill was loaded. L ends in one turn: with no tool at all in its first request, the
agent answers at once, before the application's tools come. LS has the `Skill` tool, so
its first step is loading the skill, as the bridge's waiting text asks.

## The guidance tasks (design 0122)

`--set guidance` runs 12 other tasks, whose right answer depends on a sentence of the
guidance (the `sonde` skill or a guide) that the tool list and the instructions don't
have: about 5 answered in the skill, 4 only in a guide, and 3 traps, where acting on the
tools' output alone is wrong. They run on version **G**: S, plus a copy of `docs/guide/`
in the workspace and `Read`, `Grep` and `Glob` for it. Design
[0122](../../docs/design/0122-guidance-agents-find.md) says why.

- Five are **held back** (`held_back=True`) and run only with `--held-back`: on the
  current guidance and on a finished change, never while tuning one. `activate-inside-qt`
  replaced `offscreen-cursor`, which agents answered without the guidance (design 0123).
  `sibling-checkout` (design 0132) is `other-checkout` with a build directory that differs
  from the real one only in the checkout's folder name.
- `--guidance DIR` takes the skill, the agent template and `docs/guide/` from another
  checkout, such as a branch's worktree; `--guidance OLD,NEW` runs each task on both, in
  turn, and `summary.md` adds a table by task: runs passed, and the means of the words of
  guidance read, the guide files opened and the tokens. When the change is in the server
  too, `--build OLD,NEW` gives each its own build (design 0132).
- `--repeats 3` runs each three times, as 0122 asks. The baseline is in
  [the field test](../../docs/field-tests/guidance.md).
- Words of guidance read: the skill's, once the agent loads it, and everything `Read`
  and `Grep` return.
- The file tools are limited to the copy by allow rules for `./docs/guide/**`, and by
  Claude Code asking before it reads outside the working folder, which a headless run
  can't answer. Look for refused reads in the first transcripts of a new client version.

```bash
python3 tests/tool-list/run.py --build build --workspace ~/tool-list/workspace --results ~/tool-list/results \
    --set guidance --repeats 3
```

Design [0123](../../docs/design/0123-guidance-agents-reach.md) measures changes to the
guidance on two more versions:

- **K**, a user's set-up: the template's `CLAUDE.md` and the skill's whole folder
  (`references/` included) in `.claude/skills/sonde/`, with `Read`, `Grep` and `Glob`
  for that folder only, and no copy of the guides. `--guidance OLD,NEW` with K compares
  the current skill with a branch's.
- **F**, K with `llms-full.txt` beside it, made by the checkout's own `tools/site.py`,
  and a line in `CLAUDE.md` naming it, as the skill names its reference files.

Design [0124](../../docs/design/0124-documentation-agents-developing-sonde-find.md) adds
a third set, `--set developing`: 12 questions for an agent changing Sonde, with no
application, on two versions:

- **D**, a read-only copy of the repository from `git archive` of the `--guidance`
  checkout's `HEAD` (so commit what is to be measured), whose `CLAUDE.md` loads
  `AGENTS.md`, with `Read`, `Grep` and `Glob` for all of it. The copy leaves out the
  test's own tasks, design 0124 and the index script, which give the answers away.
- **I**, D with the design documents' index written into the copy's roster, and
  `AGENTS.md` naming it.

The first run is in [the field test](../../docs/field-tests/developing.md).

```bash
python3 tests/tool-list/run.py --build build --workspace ~/tool-list/workspace --results ~/tool-list/results \
    --set developing --held-back --versions D,I --repeats 3
```

## Running it

Build first (`cmake --build build`). Then make an empty folder outside any
checkout, so no `CLAUDE.md` is found above it, and trust it once by starting
`claude` there and accepting the prompt. Keep the results out of the repository.

```bash
python3 tests/tool-list/run.py --build build --workspace ~/tool-list/workspace --results ~/tool-list/results
```

Options:
- `--model`: `claude-haiku-5-5` by default.
- `--versions A,N`: which versions (`VERSIONS` in `run.py`); A by default.
- `--tasks lowest-stock,greet`: only those tasks.
- `--timeout 600`: the most seconds one run may take.

Each run leaves its transcript (`<task>-<version>.jsonl`) and its score
(`<task>-<version>.json`) in a folder named after the time, with a `summary.md`
table: passed, whether a tool that answers the task was used, calls, failed
calls, turns and tokens.

## Checking the test itself

```bash
python3 tests/tool-list/run.py --build build --results /tmp/tool-list --dry-run
```

`--dry-run` runs each task's known route instead of a model, and costs nothing.
It also checks that no task's check passes when nothing was done. Run it after
changing a task, an example, or a tool the routes use. With `--set guidance` it also
checks that each task's sentence is still in the guidance it names (or says where it
moved), and that the tool list and the instructions don't already say it; run it after
changing the guidance.

## Adding a task

Give it a prompt a person would write, without tool names. Check what the
agent can't fake: the application's state afterwards where there is one, and
exact values in the answer. Then run `--dry-run --tasks <id>`.

The planted bugs in `acme-orders` and the Chores application are part of some
tasks: never fix them (AGENTS.md).
