# 0088: A skill for checking work in the running application

| | |
|---|---|
| **Status** | Accepted; phase 1 implemented |
| **Created** | 2026-12-09 |
| **Updated** | 2026-12-09 |
| **Related** | [0040](0040-what-the-model-sees.md) (what the model sees), [0027](0027-tool-names-and-token-cost.md) (the instructions' cost), [0046](0046-feedback-when-asked.md) (the template's feedback sentence), [0072](0072-instructions-that-point-to-tools.md) (the instructions) |

## Summary

Sonde's advice to a coding agent on how to run the application and check its work is
[`templates/agent-instructions.md`](../../templates/agent-instructions.md): about 900
words that a user pastes into the project's `CLAUDE.md` or `AGENTS.md`, where they sit in
every session's context. This document proposes to ship that advice as an
[Agent Skill](https://agentskills.io/specification) instead: a `SKILL.md` whose name and
description are always in context, and whose body loads when the agent needs it. The
project's own file keeps a few lines with what only the project knows (the build
directory, the MCP server's name) and points to the skill. Serving the skill over MCP's
Skills extension is a second phase, for when a client Sonde is used with asks for it:
none does today.

## Motivation

### The template is long, and always loaded

The template covers restarting, the two ways to call tools, how to check a change, layout
checks, when the running application helps and when the source is enough, worktrees,
someone else's running copy, a call that blocks, handing over, and feedback. All of it is
in context in every session of the project, including the many that never touch the
application. Most of it is generic: only the paths, the server's name and the build
command are the project's.

### It goes stale where it is pasted

A pasted copy doesn't change when Sonde does. The template has changed with 0023, 0028,
0030, 0046 and 0058; a project that pasted it before 0058 doesn't know what a blocked call
looks like. A skill installed with Sonde changes with it.

### Skills are the accepted form of progressive disclosure

The survey ([docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)) found
that MCP rejected tool grouping and accepted Skills as the way to give an agent long
advice only when needed. The same format, Agent Skills, is what Claude Code and other
agents load from disk.

### Goals and non-goals

- **Goal:** one source for the generic advice, installed with Sonde, loaded on demand.
- **Goal:** the project's file keeps only what is the project's, and says when to load
  the skill.
- **Non-goal:** replacing the server's `instructions`, which every client gets (0072).
- **Non-goal:** the guide for adding Sonde to an application
  ([for-agents.md](../guide/for-agents.md)), which an agent reads once, from the web.
- **Non-goal, for now:** serving the skill over MCP (phase 2).

## The MCP specification

Checked on 2026-12-09:

- **[SEP-2640](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2640),
  the Skills extension (`io.modelcontextprotocol/skills`).** Final; the extension is at
  Beta ([specification](https://github.com/modelcontextprotocol/ext-skills/blob/main/specification/beta/skills.mdx)).
  Servers list skills with `skills/list` and `skills/get`, each a `SKILL.md` and its
  files as `skill://` resources with SHA-256 digests, read with `resources/read`. The
  specification says it applies to "base protocol revision `2026-07-28` or later", and
  is declared in `server/discover`: it has no form for the `initialize` handshake. It
  defines no list-changed notification. **Verdict: used in phase 2,** for the same
  `SKILL.md`; not now, because no client Sonde is used with asks for it (below).
- **Client support.** The [client matrix](https://modelcontextprotocol.io/extensions/client-matrix)
  (undated) lists partial support in ChatGPT, Cherry Studio, fast-agent, Microsoft Agent
  Framework and MCP Inspector, and none in Claude Code, Claude Desktop, VS Code Copilot or
  Cursor. Claude Code's documentation says MCP servers can provide skills (from 2.1.331)
  without saying how. Tried on 2026-12-09 with Claude Code 2.1.332 and a stub server that
  declared the extension: the client sent `server/discover`, `resources/list` and
  `tools/list`, declared only `io.modelcontextprotocol/tasks` among its extensions, never
  called `skills/list`, and did not find the skill. **Verdict:** phase 2 starts when a
  client Sonde is tested with declares the extension.
- **[SEP-2133](https://github.com/modelcontextprotocol/modelcontextprotocol/pull/2133),
  extensions in capabilities.** Final. **Verdict: used in phase 2,** to declare the
  extension and to see whether the client declares it.
- **The survey's claims.** It said the extension works over `initialize` and that Claude
  Code supports it. Both are wrong by the above; this document corrects the survey.

The Agent Skills format itself is not MCP: it is the
[specification](https://agentskills.io/specification) that both MCP's extension and the
agents' own skill folders use.

## Design

### Phase 1: the skill, as a file

**The skill.** `templates/skills/sonde/SKILL.md`, in the Agent Skills format:

```markdown
---
name: sonde
description: Run, drive and inspect a Qt application that embeds Sonde, to reproduce a
  problem or check a change in the running application before saying it works. Use
  after changing UI code, for layout, state, models, signals, freezes, and when asked
  to look at or try the application.
license: MIT
metadata:
  sonde-version: "1.15.0"
---
```

The body is today's template, without the project's names: it says "the project's
`sonde`" and "the application's MCP tools", and reads the build directory and the
server's name from the project's own file. It stays under the format's limits (500
lines, about 5,000 tokens); today's template is about 1,400 tokens. Longer parts, such as
the layout checks or a blocked call, may move to `references/` files that the body names,
one level deep, as the format advises.

**The project's file.** `templates/agent-instructions.md` becomes the short part, pasted
as now:

```markdown
## Running and checking the application

The application embeds Sonde in debug builds. Build and restart it with
`build/sonde restart`; its MCP tools are `myapp`. Before saying a change to the
application works, check it in the running application: the `sonde` skill says how.
```

**Installing it.** The package already installs `templates/` to `share/sonde/templates`,
so the skill comes with every install, at the version of the `sonde` beside it. The guide
says where to put it: `.claude/skills/sonde/` in the project (shared through the
repository) or `~/.claude/skills/sonde/` (personal), and the equivalent folder for other
agents. The repository is also a Claude Code plugin marketplace
(`.claude-plugin/marketplace.json`, with the plugin in `plugins/sonde/`), so
`claude plugin install sonde@sonde` installs it in one step. The plugin holds only the
skill: the MCP connection is the project's `.mcp.json`, because its command depends on
the build directory.

**One source.** The plugin's copy is generated from the template's (as `tools/site.py`
generates the website from `docs/`), and a check fails if they differ. A second check
holds the skill to the format: the name rules, a description of at most 1,024
characters, under 500 lines, and every file the body names present.

**Measuring it.** A skill only helps if the agent loads it. The tool-list runner gains
two versions that put files in the agent's workspace before each run: T, today's
template as its `CLAUDE.md`; S, the short part as its `CLAUDE.md` and the skill in
`.claude/skills/sonde/`. Its tasks ask questions about the running application rather
than change code, so they measure whether the agent finds and uses the advice, not
whether it checks a fix: a fair test of loading, a partial one of the advice. Phase 1
runs the 20 tasks once in each version on Haiku. S is adopted if it passes as many with
fewer tokens; the runs record whether the agent loaded the skill.

### Phase 2: the skill over MCP

When a client Sonde is tested with declares `io.modelcontextprotocol/skills`, the server
serves the same `SKILL.md` to 2026-07-28 clients: the extension in `server/discover`,
`skills/list`, `skills/get`, and its files as `skill://sonde/...` resources. The skill
then comes with the connection, at the version of the Sonde in the application, and the
project's file needs no install step. Phase 2 gets its own decisions then; this document
records only that the file of phase 1 is what it serves.

## Alternatives considered

- **The MCP extension now.** It reaches MCP Inspector and a few clients, and none that
  Sonde's users use; it would be code to keep without a client to test it.
- **Leave the template as it is.** It works, but costs context in every session and goes
  stale where it is pasted.
- **Two skills,** one for checking work and one for adding Sonde to an application. The
  second is read once, and is better as a web page an agent is pointed to; its
  description would cost context in every session for no gain.
- **The skill in the server's `instructions`.** The instructions are sent to every
  client on every connection, and 0072 kept them short on purpose.
- **A plugin that also connects the application.** Its MCP command would have to guess
  the build directory; `.mcp.json` in the project already says it.

## Decisions as proposed

1. **Scope: the skill as a file first, MCP's extension in phase 2.** Decided by the
   maintainer on 2026-12-09, after the check above. *Alternative:* the extension now.
2. **One skill, `sonde`, from the template;** `for-agents.md` stays a guide.
   *Alternative:* a second skill for adding Sonde.
3. **The template becomes the short part,** pasted as now, which points to the skill.
   *Alternative:* keep the full template and add the skill beside it.
4. **Installed with the package, and the repository is a Claude Code marketplace** with a
   plugin holding only the skill, generated from the template's copy and checked.
   *Alternative:* the package only.
5. **Measured before the template changes:** the tool-list tasks on Haiku, template (T)
   against short part plus skill (S); S adopted if it passes as many with fewer tokens.
   *Alternative:* adopt without measuring.
6. **The survey is corrected** in the same change: the extension is for 2026-07-28 only,
   and Claude Code does not ask for it.

## Implementation notes

### Phase 1, the first measurement (2026-12-09)

The skill is `templates/skills/sonde/SKILL.md` (106 lines, about 1,500 tokens). The short
part was measured as a separate file, and replaced the template once adopted (below). `tests/check_skill.py`, run in `check.py`'s
"every feature in a guide" step, holds the skill to the Agent Skills rules and its
`metadata.sonde-version` to `CMakeLists.txt`. The runner's versions T and S write their
files into the workspace before each run and remove them after, and give the agent the
`Skill` tool as its only built-in one. Claude Code listed the skill, and the agent loaded
it as its first call when it did.

The 20 tasks once in each version, on Haiku, about 4.2 M tokens:

| | T, template | S, short part + skill |
|---|---|---|
| Passed | 15 of 20 | 17 of 20 |
| Stopped by "not this checkout" | 5 | 3 |
| Passed, of the runs not stopped | 15 of 15 | 17 of 17 |
| Skill loaded | — | 17 of 20 |
| Tokens, the 13 tasks clean in both | 1.98 M | 2.19 M (+11%) |

Every failure was the advice's own rule: "`app_info` gives the `executable` you are
talking to: if it isn't in this checkout, stop and tell me." In the runner it never is:
the application is built in Sonde's checkout and the agent works in an empty folder. The
rule is right for a real project; here it is an artefact of the harness, and it fired
more often when the advice was always loaded (T) than when it was loaded on demand (S).

The tokens don't separate the versions. Each task uses the application, so the skill is
loaded in most runs, and once loaded costs about what the pasted template does; the
saving S is for, sessions that never touch the application, is not in these tasks. And
with one run per task, an 11% difference is within the spread between runs (`open-count`
took 2 calls in one version and 38 in the other).

### Phase 1, the rerun and adoption (2026-12-09)

Decision 5 was changed (below), and the runner's `CLAUDE.md` gained a line in both
versions: "This project's build directory is `…`: an application running from there is
this checkout's." The seven tasks stopped in either version ran again in both: T 7 of 7,
S 7 of 7, and S loaded the skill in all seven. With the first round's other tasks, both
versions pass 20 of 20. What each keeps in context in every session: T's `CLAUDE.md`
about 1,300 tokens; S's short part about 90, and the skill's description about 75. By
the changed rule, S is adopted:

- `templates/agent-instructions.md` is the short part. The feedback sentence of 0046 is
  in the skill now.
- The runner keeps version S, with the template and the skill as shipped; T went with
  the old template.
- The Claude Code plugin is `plugins/sonde/` (its `plugin.json` and a copy of
  `templates/skills/`), and `.claude-plugin/marketplace.json` lists it, so
  `claude plugin marketplace add asgeir/sonde` and `claude plugin install sonde@sonde`
  install it. `claude plugin validate` passes both; the skill is `sonde:sonde` there.
  `tests/check_skill.py` checks that the copy is the template's byte for byte and that
  `plugin.json`'s version is the project's, and `--update` makes the copy; the release
  steps in [developing.md](../guide/developing.md) say so.
- A marketplace installed from GitHub follows `master`, so it may describe tools newer
  than the Sonde a project builds; the guide says to copy the skill from the Sonde the
  project fetches to keep them in step. Whether Claude Code can pin a marketplace to a
  tag was not checked.
- Not measured: sessions that never touch the application, where S saves the most, and
  whether agents check their own code changes better with either version, which the
  tool-list tasks don't ask for.

### Making a check you can trust (2026-12-11)

A field test of Sonde on real KDE bugs found that agents with Sonde often measured a fix
once, saw a right value, and stopped; on one bug that shipped a fix whose size drifted a
little with each keystroke, which a reading after each step would have shown. The skill
gained a section, "Making a check you can trust": measure a sequence, compare with a
second source, try each condition, compare like with like, look for side effects, and
know what the input tools reach. It names `object_inspect` with `property` for a reading
after each step, not `state_record`, which watches for a fixed time in one call and so
can't follow input sent by later calls. The skill also says to use the project's own
way of building and starting the application, where the project gives one: the field
test's application ran in a container through a script, where `sonde restart` doesn't
apply. The skill is about 2,000 tokens now.

## Decisions

1. **Accepted (2026-12-09): the skill as a file first, MCP's extension in phase 2.**
2. **Accepted (2026-12-09): one skill, `sonde`, from the template;** `for-agents.md`
   stays a guide.
3. **Accepted (2026-12-09): the template becomes the short part,** pasted as now, and
   points to the skill.
4. **Accepted (2026-12-09): installed with the package, and the repository is a Claude
   Code marketplace** whose plugin holds only the skill, generated from the template's
   copy and checked.
5. **Accepted (2026-12-09): measured before the template changes,** versions T and S of
   the tool-list tasks on Haiku; S is adopted if it passes as many with fewer tokens.
   **Changed (2026-12-09), after the first measurement:** the tasks stopped by "not this
   checkout" run again in both versions, with a line in the workspace's `CLAUDE.md` that
   says where the project's build is; and the tokens are judged by what each version
   keeps in context in every session (about 1,300 tokens for T, 160 for S), not by the
   tasks' totals, which every task's use of the application makes equal.
6. **Accepted (2026-12-09): the survey is corrected,** in the commit that accepts this
   document.

## References

- [`templates/agent-instructions.md`](../../templates/agent-instructions.md),
  [for-agents.md](../guide/for-agents.md) (step 5), `cmake/SondeInstall.cmake`
  (templates installed to `share/sonde/templates`)
- [docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md), "The Skills
  extension"
- `tests/tool-list/` (0039), for the measurement
- [Agent Skills specification](https://agentskills.io/specification);
  [Claude Code skills](https://code.claude.com/docs/en/skills.md) and
  [plugin marketplaces](https://code.claude.com/docs/en/plugin-marketplaces.md)
