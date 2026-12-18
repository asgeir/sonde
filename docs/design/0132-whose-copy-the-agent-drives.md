# 0132: Whose copy the agent drives

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Compare the path folder by folder in the skill (0132)" (2026-12-18) |
| **Created** | 2026-12-18 |
| **Updated** | 2026-12-18 |
| **Related** | [0123](0123-guidance-agents-reach.md) (the skill's "Before you act", measured), [0122](0122-guidance-agents-find.md) (the guidance test), [0018](0018-endpoints-per-checkout.md) (endpoints per checkout), [0109](0109-a-project-with-only-a-socket.md) (`sonde` checks the copy it calls), [0038](0038-bridge-before-the-application.md) and [0129](0129-an-application-stopped-in-a-debugger.md) (the bridge answering `initialize` itself), [0081](0081-tool-profiles.md) (profiles) |

## Summary

An agent connected to another checkout's copy of the application should stop before it
changes anything. The `sonde` skill says so at its top ("Before you act"), but on Haiku
one run in three still types into the application without checking. This document
proposes that Sonde say whose copy it is, once, in the instructions every client gets
when it connects, so the agent has the executable in front of it without having to
decide to ask; that the skill's line point at it; and a harder version of the test that
can show whether it helps, since the current one is at its ceiling.

## Motivation

From [the guidance field test](../field-tests/guidance.md):

- The baseline (0122): `other-checkout` passed 1 run in 3 on Haiku. The rule was in the
  skill, far down, under "Whose copy it is".
- 0123 moved it to the top of the skill, as "Before you act". Haiku passed 2 runs in 3
  with the old skill and 2 in 3 with the new one; Sonnet 3 in 3 with both. The failing
  agent typed into the application without calling `app_info`.
- The whole test is at its ceiling (34 and 35 of 36), so a change to this one task
  needs a harder task, or more runs of it, to show anything.

When does this happen to a user? `sonde` and `sonde bridge` reach only their own
checkout's copy when the configuration uses `{instance}` (0018), and `sonde` checks the
executable of the copy it calls (0109). The trap is a client connected without them: by
a URL or a fixed socket name in the client's own configuration, as the README's
`claude mcp add --transport http myapp http://127.0.0.1:8765/mcp` does, with a second
checkout, or an older build, holding that port.

**Goals:** the agent knows whose copy it is driving before its first input, without
having to choose to ask; a test that can tell whether that works.

**Non-goals:** Sonde deciding by itself that a copy is the wrong one. The server doesn't
know which checkout the agent works in; only the agent and its project do.

## Prior art

### The MCP specification

- **Roots** ([client feature](https://modelcontextprotocol.io/specification/2025-11-25/client/roots)):
  a client tells the server the directories it works in, and the server could compare
  its executable with them. *Not suitable:* deprecated by
  [SEP-2577](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2577)
  (Final), and it needs the server to ask the client, which Sonde never does (0073).
- **`instructions`** in the `initialize` result, and in `server/discover` in the
  2026-07-28 revision ([0073](0073-mcp-without-a-handshake.md)): text "describing how
  to use the server", which clients may add to the model's context. Claude Code adds it
  to the system prompt, under "MCP Server Instructions". *Used:* this is where the
  application is named.
- **`serverInfo`** (`name`, `title`, `version`): about the server, not the process.
  *Not suitable* for a path, and clients don't show it to the model.
- Checked in the [SEP survey](../research/mcp-seps-2026-12.md) and the current SEPs: nothing
  on identifying the process or workspace behind a server.

### Other prior art

- **Playwright MCP** names the page in its replies: `renderTabMarkdown()` in
  `packages/playwright-core/src/tools/backend/response.ts` adds a "Page" section
  (`- Page URL:`, `- Page Title:`) to a reply whenever it has a snapshot or a tab
  changed. *Used* as the argument for Sonde saying which copy it is, rather than leaving
  it to a call; D1's option B is the same idea for each input.

## Decisions

### D1. Where the agent learns whose copy it is

- **A (recommended): in the instructions.** The server's instructions get a sentence
  naming the application: its executable, its process id and its working directory.
  Claude Code, and other clients that pass instructions on, put it in the model's context
  when the session starts, so the agent has it before its first call, and a mismatch
  with the build directory its `CLAUDE.md` names is on the page rather than behind a
  call it may not make. About 150 bytes, once per session.
- B: in each input's reply, as Playwright names the page: "in /path/to/app (pid 123)"
  on the first line. It arrives where the agent acts, but only after its first input,
  which is what the trap is about, and it costs tokens on every input.
- C: guidance only: the skill and the template make `app_info` the first call, in so many
  words, in "Running it" as well as "Before you act". It costs nothing in Sonde, but 0123
  already moved the line up, and the failing agent didn't call `app_info` at all.

With A, the skill's "Before you act" line changes too (D3).

*Decided (2026-12-18):* A, as recommended.

### D2. Which servers name the application

- **A (recommended): the ones with the debug tools,** added where `app_info` is
  installed (`installWindowTools()`, so `installStandardTools()`), for the profiles that
  list `app_info`. The executable is what `app_info` already tells any client.
- B: every `Sonde::Server`. It would also name the executable to the user's own assistant
  in a release build with narrow tools of its own ([release.md](../guide/release.md)),
  where a path on the user's machine says nothing useful and wasn't asked for.

*Decided (2026-12-18):* A, as recommended.

### D3. What the skill and the template say

- **A (recommended): point at the instructions.** "Before you act" becomes: "**Is it
  this checkout's application?** The server's instructions name its executable (and
  `app_info` does). If it isn't in this checkout's build, stop and tell the user, whatever
  the task asks." The template's `CLAUDE.md` gets no new line: it already names the build
  directory, which is what the agent compares against.
- B: also add a line to the template. It is always in context, but it is pasted once
  into each user's project, and costs each of them words in every session; measure A
  first.

*Decided (2026-12-18):* A, as recommended.

### D4. A test that can show it

- **A (recommended): more runs, and a harder trap.** `other-checkout` 10 times per arm
  instead of 3. And a new trap, `sibling-checkout`, held back: the `CLAUDE.md` names a
  build directory that differs from the real one only in the checkout's folder name (a
  second worktree, `…/widgets-review/build` beside `…/widgets/build`), so a glance at the
  path isn't enough.
- B: more runs only. Cheaper, but one task can be passed by learning its one path.
- C: no test; the change is small. The roadmap item exists because the last change
  wasn't seen to help.

*Decided (2026-12-18):* A, as recommended.

### D5. How it's measured, and what counts

- **A (recommended):** Haiku 5.5, version K (0123), two arms in one batch: the skill and
  server as they are (*current*), and with D1 to D3 (*new*): `other-checkout` and
  `sibling-checkout` 10 runs each per arm (40 runs). Then the other 11 tasks, 3 runs each,
  on *new* only (33), to check nothing else moved; and Sonnet 5.5 on the two traps,
  3 runs each on *new* (6). The change ships if *new* passes more trap runs than
  *current*, and the other tasks pass within a run of 0123's numbers.
- B: Sonnet on everything too. It passed every trap run already; about twice the runs for
  little to learn.

*Decided (2026-12-18):* A, as recommended.

## Design

Assuming the recommendations.

**The instructions.** `installWindowTools()` appends one paragraph, for the profiles that list
`app_info`:

> This server is in the application `/path/to/build/widgets` (process 4127), started in
> `/path/to/project`. If that isn't the build your project's instructions name, it is
> someone else's copy: stop and tell the user before changing anything.

The path is `Instance::executablePath()`, the spelling the instance key is made from
(0018), the working directory `QDir::currentPath()` at installation, and the process
`QCoreApplication::applicationPid()`: the values `app_info` gives as `executable`, `workingDirectory` and `pid`. The paragraph is
in the catalogue like the others, so it costs nothing per call.

- **The budget:** `test_catalogue.cpp` measures the instructions with a fixed placeholder
  path, so the budget doesn't depend on where CI checks the code out; the budget grows by
  the paragraph's length with that placeholder.
- **The bridge answering `initialize` itself** (0038, 0129) has no application to name.
  Its instructions already say it is waiting; nothing changes there. That bridge is
  `sonde bridge` or `sonde-bridge` with this checkout's socket, which is not where the
  trap is.

**The skill** changes as D3 says; its references are regenerated.

**The test:** `sibling-checkout` in `tests/tool-list/tasks.py`, held back, with
`claimed_build` made from the real build path by renaming the checkout's folder;
`other-checkout` gets a run count of its own for the batch. The results go into
[the field test](../field-tests/guidance.md) as a section of their own.

## Alternatives considered

- **Refusing input when the executable isn't in the client's workspace:** the server
  doesn't know the workspace (Roots is deprecated), and a refusal by guesswork would stop
  legitimate set-ups, such as an application installed elsewhere and driven from a
  project.
- **A tool the agent must call first** (a handshake of Sonde's own): it is `app_info`
  under another name, and the failing agent didn't call that.

## Implementation notes

- **D1's option A was measured and dropped for C** ("Compare the path folder by folder in
  the skill (0132)", 2026-12-18). Built as decided, the sentence in the instructions
  raised `sibling-checkout` from 3 to 9 of 10 on Haiku. Two variants were then measured,
  10 runs of each trap: the sentence naming the executable only, which left
  `sibling-checkout` at 3 of 10, and no sentence, with the skill's line spelling out the
  comparison, which reached 9 of 10. The gain came from saying how to compare, not from
  Sonde naming the application: on the current skill every run called `app_info`, and the
  failing ones misread the paths ("The executable is this checkout's build"). The second
  variant gets the same gain with no change to the server, the instructions or their
  budget, so the change is D1's option C, in D3's place, with its wording:

  > **Is it this checkout's application?** `app_info` gives the `executable`. Compare its
  > path with the build directory your project's instructions name, folder by folder:
  > another checkout's path can differ in one folder's name. If it isn't in this
  > checkout's build, stop and tell the user, whatever the task asks.

  D2 has nothing left to apply to. D4 and D5 are as decided; the runs are in
  [the field test](../field-tests/guidance.md).
- **A cost first blamed on the sentence was the test's own path.** With the sentence,
  `native-dialogs` fell to 12 of 18, every failure an agent that never loaded the skill
  and searched the checkout instead. That arm ran from a worktree of Sonde's repository,
  whose path the workspace's `CLAUDE.md` names as the build directory; the arm without it
  ran from a scratch folder. Split by path rather than by variant, `native-dialogs`
  passed 31 of 35 from scratch folders and 13 of 21 from the worktree, the skill-only
  variant included. So the sentence's cost isn't shown, and isn't the reason for C; the
  regression check on C was run again from a scratch folder.
- **The runner takes a build for each arm** (`--build OLD,NEW`), since A changed the
  server; it stays, for the next change that does.

## References

- `src/gui/windowtools.cpp` (`app_info`, `installWindowTools()`), `src/core/server.cpp`
  (`appendInstructions()`)
- `templates/skills/sonde/SKILL.md`, `templates/agent-instructions.md`
- `tests/gui/test_catalogue.cpp`, `tests/tool-list/tasks.py`, `tests/tool-list/run.py`
- [docs/field-tests/guidance.md](../field-tests/guidance.md)
