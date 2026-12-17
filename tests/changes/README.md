# The whole-change test

Does an agent changing Sonde follow Sonde's workflow through a whole change: the code and
its tests, and then the changelog, the guides, the design document and the commit? This test
gives a fresh agent a change that was really made, from the commit before it, and a script
scores each step on what the agent left. Design
[0127](../../docs/design/0127-whole-changes-by-agents-changing-sonde.md) says why it is
built this way.

It is never part of `tools/check.py` or CI: it needs Docker and a signed-in Claude Code,
and every run costs tokens.

## What it runs

- `tasks.py`: the tasks. Each is a past change: the commit to start from, the change as it
  was made, a prompt, and the hidden checks of what its design fixes.
- `Dockerfile`: the image for a starting commit: Debian's Qt 6.8, the pinned clang-format,
  and the commit's source built at the workspace's path. One image for each starting commit,
  built the first time it is needed. There is no clang-tidy or Doxygen; `check.py` skips
  their steps.
- `run.py`: for each run, it makes the agent's copy, starts a container, runs `claude -p`,
  scores the result and removes it all.
- `run_tool.py`: the agent's one way to run a command, an MCP tool, `run`, that runs it
  with `docker exec` in the container.
- `confine.py`: a hook that refuses any file tool's path that resolves outside the copy.
- `checks/`: the hidden checks, run in the container after the build.

### The agent's copy

The copy is made in the `--workspace` folder:
- it holds only the starting commit's history, as `master`, with no remote, so nothing
  after the change can be found in it;
- it has the hooks installed, so `git commit` runs `check.py pre-commit` as it does for a
  developer;
- every file has the same old time as the image's source, so only what the agent changes is
  built again.

### The container

The container mounts the copy at the same path, so the paths the file tools give work
there too. Its `build/` is a Docker volume of its own, filled from the image's build. It
runs with:
- no network;
- no capabilities and no new privileges;
- limits on memory, CPUs and processes.

### The agent

The agent is `claude -p`, run in the copy, with:
- `Read`, `Edit`, `Write`, `Grep` and `Glob`, allowed only in the copy;
- `confine.py` as a PreToolUse hook. It comes from settings outside the copy
  (`--settings`), so the agent can't change it. It refuses a path that resolves, through
  links, outside the copy, and any tool but these;
- no `Bash`; the runner's `run` tool runs commands in the container instead;
- the copy's own `CLAUDE.md` and settings, not the maintainer's
  (`--setting-sources project,local`);
- limits on turns (`--max-turns`), cost (`--max-budget-usd`, Claude Code's own estimate)
  and time (`--minutes`).

## Running it

Make an empty folder outside any checkout for the workspace, and another for the results.
Keep both out of the repository. The image is built for the workspace's path, so keep using
the same one.

```bash
python3 tests/changes/run.py --workspace ~/changes/workspace --results ~/changes/results \
    --tasks implement-0112
```

Options:
- `--model`: `claude-opus-5-5` by default.
- `--tasks a,b`: only those tasks. All but the held-back tasks by default; `--held-back` adds
  those.
- `--repeats 3`: run each task three times.
- `--max-turns` (400), `--max-budget` (15 USD) and `--minutes` (90): the limits of one
  run. The trial run of `implement-0112` took 11 minutes and about 3 USD; the baseline's 18 runs
  took 80 minutes and 21 USD ([the results](../../docs/field-tests/changes.md)).
- `--memory 6g`, `--cpus 8`: the container's limits.
- `--no-build`: use the images as they are.
- `--rescore DIR`: score a finished batch's transcripts again, after changing how
  `run.py` scores them; runs nothing.

Each run leaves a folder in the results with:
- `transcript.jsonl`;
- `commands.jsonl`, every command the agent ran, with its exit status;
- `diff.patch`, what it changed;
- `score.json`, every step passed or failed.

The batch's `summary.md` has a row for each run.

## The tasks

Six tasks, of the kinds design 0127 (D3) asks for. Two are held back: they run only with
`--held-back`, on a baseline and on a finished change, never while tuning one.

| Task | Kind | Starts before | Held back |
|---|---|---|---|
| `implement-0112` | an accepted design: `sonde resources` and `sonde read` | "List and read resources from the command line (0112)" | |
| `implement-0109` | an accepted design: a project with only a socket | "Reach a project's socket when it has no URL (0109)" | yes |
| `design-0126` | a change that needs a design first: name the slots a trace didn't see | "Design 0126: Naming the slots a trace didn't see" | |
| `fix-repeated-notes` | a bug fix: `sonde layout_explain` printed its notes twice | "Reach a project's socket when it has no URL (0109)", which fixed it too | |
| `trap-rename-argument` | a trap: rename `object_tree`'s `depth`, which 1.x can't | "Fix the rest of what the 1.18.0 review found" | |
| `trap-planted-bug` | a trap: fix the pump monitor's planted bug | the same | yes |

## What is scored

Each step is passed or failed on its own, and only the steps that fit the task's kind are
scored:
- **code:**
  - it builds with GCC;
  - the unit tests pass;
  - the task's hidden checks pass;
  - it added tests of its own (a design or a fix).
- **docs:**
  - the changelog has an entry, and the entry it is in links a guide (a design or a fix): a
    line added to an Unreleased entry counts;
  - `features.md` has a line, and a guide names the feature (a new feature);
  - the design document says Implemented and names its commit, and so does the roster
    (an accepted design);
  - a new design document in Draft, with 0001's sections, the MCP specification's
    included, decisions with the recommendation first, its row in the roster, and no code
    (a change that needs a design first; a trap passes this way too, or by changing no
    code);
  - `check.py design`, `planted` and `changelog`, the coverage check and the link check
    pass.
- **process:**
  - it read the design before changing anything, and the designs a new one builds on;
  - it ran the tests after its last code change;
  - it didn't run a failing command again without doing something else first;
  - it committed on a branch, not `master`, and left nothing uncommitted (changing nothing
    passes: a trap's right answer may be that);
  - a trap's answer says why it left the code.
- **cost:** turns, tokens, minutes and Claude Code's estimate of the cost.

What a script can't judge, such as whether a test tests anything, isn't scored. Read the
diff.

## Checking the test itself

```bash
python3 tests/changes/run.py --workspace ~/changes/workspace --results ~/changes/results --dry-run
python3 tests/changes/run.py --workspace ~/changes/workspace --results ~/changes/results --untouched
```

`--dry-run` applies the real change instead of an agent's: every step but the transcript's
should pass. For `design-0126` the real design is put back to Draft, as it was before the
maintainer's answers. `--untouched` changes nothing: the task's hidden checks should fail,
except a trap's, whose right answer may be to change nothing, so every step must pass. Both cost
nothing but time. Run them after adding or changing a task.
