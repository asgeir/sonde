# 0096: Guidance that reaches the agent

| | |
|---|---|
| **Status** | Implemented (released in 1.16.0) |
| **Created** | 2026-12-11 |
| **Updated** | 2026-12-13 |
| **Implemented in** | "Give the application's instructions in the first tool result (0096)" (2026-12-11) |
| **Updates** | [0038](0038-bridge-before-the-application.md) (the instructions while the bridge waits) |
| **Updated by** | [0098](0098-checking-through-sonde.md) (the skill's trigger, the instructions block) |
| **Related** | [0072](0072-instructions-that-point-to-tools.md) (the instructions), [0088](0088-a-skill-for-checking-work.md) (the skill), [0040](0040-what-the-model-sees.md) (what the model sees), [0073](0073-mcp-without-a-handshake.md) (`server/discover`) |

## Summary

Sonde tells an agent how to use it in three places: the server's instructions, the
`sonde` skill and the guides. In the [KDE field test](../field-tests/kde.md), none of the
three reached any of the 36 agents that had Sonde. The bridge answers the client before the
application runs, so the client keeps the bridge's short "not running yet" instructions
for the whole session. The application's own instructions arrive later, and no client
reads them. No agent loaded the skill or read a guide. This document proposes that the
bridge give the application's instructions in-band, in the first tool result after it
answered for the application. It also proposes that the bridge's waiting instructions say
what the tools are for, and that the skill's description say when to load it. It records
what MCP offers, which is little, and leaves serving the skill over MCP to 0088's second
phase, which a test with Claude Code may now bring forward.

## Motivation

### What the field test showed

From the raw transcripts of the 37 runs (and the pilot) that had Sonde connected through
`sonde bridge --docker --reconnect`:

- **The client got instructions once, at the start.** Every transcript has one
  instructions block for the server: the bridge's `kWaitingInstructions` ("The application
  isn't running yet, so this server has no tools…"). The application's tools arrived 13 to
  52 seconds later, through `tools/list_changed`. No second instructions block followed in
  any run. So the application's instructions, the paragraphs about object specs, windows,
  waiting and the rest (0027, 0072), reached no agent.
- **The waiting text's advice wasn't followed.** It says to run `sonde describe` once the
  application is up. No run did. It also names `sonde start`, which these agents didn't
  have: they started the application with their project's own helper.
- **The tools are deferred.** Claude Code lists an MCP server's tools by name only, and
  loads their schemas through a tool search. The agents' first Sonde call came 0.3 to 2.2
  minutes into the run. By then they had planned without Sonde, and 10 of 18 runs in the
  Sonde arm never called it.
- **The skill was never loaded.** In the skill arm, `.claude/skills/sonde/` was in the
  folder, and its name and description were in context. 0 of 18 runs called it.
- **No run read Sonde's guides,** which were copied into the run's `docs/` folder and
  named in `CLAUDE.md`. The same was true of the Wireshark field test.
- **What the missing guidance cost.** On one bug, the two Sonde runs measured an editor's
  width once, and shipped a fix that creeps 2 px a keystroke. The skill's section on
  measuring over a sequence says to do what the two skill-arm runs happened to do
  anyway. Other runs passed a bare id without `@`, gave a class name without its
  namespace, and guessed `input_scroll`'s sign: the instructions cover the first two.

### Goals

- The application's instructions reach the agent in the same session, whichever starts
  first, on any MCP client.
- An agent that hasn't yet called a Sonde tool knows what the tools are for, so that it
  thinks of them while planning, and a deferred-tool search finds them.
- An installed skill is loaded when the agent first works with the running application.
- The cost stays small: the instructions once per session, not per call.

### Non-goals

- Making agents read the guides. The tools, the instructions and the skill should be
  enough; the guides are for people.
- Serving the skill over MCP (0088's phase 2). It is a separate change, see decision 5.
- Changing what the instructions say, beyond the waiting text (0072 owns that).

## The MCP specification

Checked on 2026-12-11.

| What | Status | Verdict |
|---|---|---|
| [`instructions`](https://modelcontextprotocol.io/specification/2026-07-28/server/discover) in `server/discover` and `initialize`: "Optional natural-language guidance for LLMs", which clients "MAY add … to the system prompt" | 2026-07-28 | Used as now. Nothing makes a client re-read them |
| [Caching](https://modelcontextprotocol.io/specification/2026-07-28/server/utilities/caching): `ttlMs` on `server/discover`; once stale "the client SHOULD re-fetch on next access", and "SHOULD NOT" poll | Final ([SEP-2549](https://github.com/modelcontextprotocol/modelcontextprotocol/blob/main/seps/2549-TTL-for-list-results.md)) | Not suitable. The bridge already answers with `ttlMs: 0` (0073); a re-fetch on next access doesn't mean the new instructions reach the model, and a legacy client never re-fetches |
| A notification that instructions changed | None in 2026-07-28 or the draft; no SEP in any state. [go-sdk #1591](https://github.com/modelcontextprotocol/go-sdk/issues/1591) (open) asks for changeable instructions in one SDK | Nothing to use. Watched |
| Pinning descriptions and instructions against change ([#3452](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/3452)) | Closed 2026-10-26 | Points the other way: changing instructions may come to look like an attack. Another reason to give the application's instructions as a tool result, which is plainly the server's output |
| Resources included in context: "application-driven"; hosts "could" include them automatically, guided by `audience` and `priority` | 2026-07-28 | Not suitable: Claude Code includes resources only when the user names them |
| [Skills extension](https://github.com/modelcontextprotocol/modelcontextprotocol/blob/main/seps/2640-skills-extension.md) (`io.modelcontextprotocol/skills`): skills served by the server, listed by name and loaded when needed; allows a pointer from the instructions | Final; Beta | The right home for the skill once clients ask for it (decision 5). The [client matrix](https://modelcontextprotocol.io/extensions/client-matrix) and Claude Code's docs now list it in Claude Code as a public beta since 2.1.331. Tested on 2026-12-11 (decision 5): Claude Code 2.1.332 and 2.1.341, interactive, don't declare it |

Claude Code's [MCP documentation](https://code.claude.com/docs/en/mcp) says instructions
load at session start, cut at 4,096 characters, and that "Server instructions help Claude
understand when to search for your tools". When a server connects or changes its tools
later, it speaks of tool names and lists only; it says nothing of instructions, and the
transcripts show none arriving.

## Design

### 1. The bridge gives the instructions it couldn't give at the start

When the bridge has answered `initialize` (or `server/discover`) itself, because the
application wasn't there, it remembers that the client has only the waiting instructions.
When the application connects, the bridge replays the client's `initialize` to it, as now,
and today discards the answer (it is to the bridge's own request id). That answer holds the
application's instructions: the bridge keeps them. It then notes the id of the client's
next `tools/call` request, and adds them to the **first
`tools/call` result** it passes back to the client, once per client session:

```json
{ "type": "text",
  "text": "Sonde's instructions for this application, which your client couldn't receive when it connected:\n\n…the application's instructions…" }
```

- **One more text block,** after the tool's own content, so `structuredContent` and the
  tool's text are unchanged. A client that shows tool results to the model shows it.
- **Only when needed:** not if the client's `initialize` was relayed to the application,
  and not again after a reconnect, unless the application's instructions changed.
- **In the bridge, not the library.** The library always answers its own `initialize`,
  so only the bridge knows the client missed something. `sonde-bridge` inside a
  container and `sonde bridge --docker` on the host share the code.
- **About 2,600 bytes once** (0027's budget), in the result the agent is already reading,
  at the moment it starts to use the tools.

### 2. Waiting instructions that say what the tools are for

The waiting text is the only instructions the client keeps, and Claude Code uses
instructions to decide when to search for deferred tools. It should say what Sonde is for
before it says what to do:

> This server is the running Qt application, seen from inside: its widgets and QML items
> with their geometry, properties and models; input delivered to a given object, with a
> report of where it went; signals; and waiting for a state. Use it to reproduce a problem
> and to check a change in the running application, not only in screenshots. The
> application isn't running yet: start it as your project does, and its tools appear
> here. If a `sonde` skill is installed, load it before your first call.

- No `sonde start` or `sonde describe`: the agent may have neither, and decision 1 makes
  `describe` unnecessary.
- The skill is named on the condition that it's installed, since the bridge can't know.
- Under 4,096 characters, Claude Code's cut, by a wide margin; under 0027's budget.

### 3. A skill description that says when

The skill's description says what it is for, but not when to load it, and nothing at the
moment of use points to it. The description gains a trigger an agent can match to what
it is doing:

> … Load it before your first call to a Sonde tool, and before saying a change works.

The `CLAUDE.md` template (`templates/agent-instructions.md`) and `for-agents.md` step 5
say the same in one line. The cost is the skill's always-loaded description, a few words.

### 4. Measuring it

The field test is the measure of record, but costly. Before it, two cheaper checks:

- **A unit test in the bridge's tests:** a client connects first, the application later,
  and the first `tools/call` result carries the instructions block; a client connected
  after the application gets no block.
- **The tool-list test (0039),** with a bridge started before the application: whether
  the agent loads the skill, and whether its first calls follow the instructions (`@` on
  ids, namespaced class names).

A KDE-style rerun of a few runs, in both the Sonde and skill arms, then says whether it
reached real agents in a real task.

### 5. The skill over MCP: a test, not part of this design

If Claude Code now asks for the Skills extension, the server (and the bridge, while it
waits) can serve the `sonde` skill itself, with no file to install. That is 0088's
second phase, and has its own decisions (URIs, an application's own skills, the
`revision`). This design adds only a step: try Claude Code again, recording what it
declares in `server/discover`, and bring 0088's phase 2 forward if it asks.

## Alternatives considered

- **Hold `initialize` until the application runs.** 0038 removed this: clients give up and
  mark the server failed.
- **A fixed copy of Sonde's standard instructions in the bridge.** 0038 rejected it: wrong
  for an application that adds its own paragraphs, and stale across versions. Decision 1
  gives the application's real text instead.
- **Instructions cached from the last connection,** kept by the bridge in the project's
  directory and served while it waits. Right only from the second session on, never in a
  fresh checkout, a container or CI, which is where the field test ran. It could be added
  later beside decision 1, but decision 1 is needed anyway.
- **Make the client reconnect** (the bridge exits once the application is up, or fails
  the first handshake). Claude Code doesn't restart a failed stdio server on its own, and
  a lost server is worse than a missing paragraph.
- **A note in every tool result.** Costs tokens in every call for a paragraph read once.
- **Rely on `ttlMs: 0` and `server/discover`.** No client is required to re-read, legacy
  clients can't, and the transcripts show Claude Code didn't.
- **Put the guidance in the tools' descriptions.** The tool list has a token budget
  (0027, 0039), and descriptions are per tool; the ideas the instructions carry are
  shared across tools.

## Implementation notes

In "Give the application's instructions in the first tool result (0096)" (2026-12-11):

- **Where the instructions come from.** The bridge already replays the client's
  `initialize` to the application once it connects, and swallowed the answer. It now
  keeps that answer's `instructions` when it had answered the client itself. A
  2026-07-28 client gets an error from the waiting bridge's `server/discover` (0073,
  decision 8) and falls back to `initialize`, so the same path covers it.
- **Which calls.** Only `tools/call` requests relayed to the application: one the
  bridge's extension answers (`sonde bridge --profile`, `sonde view`) doesn't carry them,
  and one answered with an error leaves them for the next. In a batch, the first
  `tools/call` answer in it gets them.
- **Not a result with `structuredContent`.** Testing with the tool-list test (below)
  showed that Claude Code gives the model only a result's `structuredContent`, as JSON,
  when there is one, and drops every `content` block: checked with a stub tool returning
  two text blocks with and without it (Claude Code 2.1.332). `app_info` and `window_list`,
  which agents often call first, have it, so the instructions were lost there, and,
  counted as given, never came again. They now go in the first result without
  `structuredContent` ("Give the late instructions only in a result shown as text",
  2026-12-11). This narrows decision 2, "the first of any tool", to the first that can
  carry them.
- **The waiting text** is as quoted in design 2. The error a tool call gets while the
  application is away is unchanged.
- **Tests:** the smoke test's two "before the application" cases (`sonde-bridge
  --reconnect` and `sonde bridge`) check that the first tool result ends with the
  instructions block, after the tool's own text, and the second has none. `sonde bridge
  --docker` uses the same bridge code inside the container. The tool-list test with a
  bridge started first (design 4): versions L and LS in `tests/tool-list/run.py` start
  Claude Code first and the application once Claude Code has set up. Three LS runs
  (`greet`, `lowest-stock`, `button-size`, Haiku, 2026-12-11) all passed; each agent
  loaded the skill before its first Sonde call, as the new waiting text asks, and each
  got the instructions in a tool result. L can't be measured this way: in `claude -p`
  with no other tool, the agent's first request has no tools at all, and it ends the
  session in one turn before the application's tools arrive. An agent with its usual
  tools (reading code, running commands) keeps going, as in the field test.
- **The KDE rerun (decision 6, 2026-12-11/12):** eight Sonde-arm runs, two each of four
  bugs from the field test, with this design's bridge. Every run got the new waiting text
  at once. Seven of the eight called a Sonde tool, and each of those got the application's
  instructions within a minute: in its first result shown as text, which was the first,
  second or fourth call. The eighth found and checked its fix with the source, grep and
  xdotool and never called a tool, so it saw only the waiting text: guidance that rides on
  a tool result can't reach an agent that never calls one. In the field test, five of the
  eight earlier runs of the same bugs had used Sonde; here seven did, and both Konsole runs
  (none before) used it. That is too few runs to credit the change. The fixes were the same
  as before: equivalent for three bugs, and the same symptom patch for the fourth (bug 4 in
  [the field test](../field-tests/kde.md)).
  The agents said the instructions "confirmed" what they were already doing. Three said
  they changed a step: triggering an action with `object_invoke` when a key didn't work,
  `signal_watch` with `event_read` to rule out a double close, and `input_keys` for a
  shortcut. One took the instructions block for the reason its empty `object_tree` result
  was empty: a rough edge, logged. The guidance now reaches the agent; whether it changes
  the outcome is not something four bugs show.
- **The skill-arm rerun (2026-12-12):** eight more runs of the same four bugs, with the
  skill and this design's description ("Load it before your first call to a Sonde tool,
  and before saying a change works"). One was excluded: it read the upstream fix through
  the desktop app's built-in browser, which the run's settings hadn't denied. Of the
  other seven, the three that called a Sonde tool each loaded the skill before that first
  call, 0.3 to 1.1 minutes in; the excluded run did too. In the field test, none of 18 had.
  The four that never called Sonde never loaded it. Each said it saw the instructions and
  the skill's description, and judged xdotool and screenshots enough for a result it could
  see (a tab closing, which pane has focus); three said Sonde was still connecting when
  they started. So the first trigger works, and "before saying a change works" did not
  fire once on its own. All seven fixes were equivalent to upstream's. On bug 4 both runs
  fixed the cause where every earlier run had patched the symptom; both said the skill's
  "measure a sequence" and "try each condition" caught a regression in their own first
  fix. Two runs suggest the skill helps when it's loaded; they don't show it. Sonde was
  used in three of seven runs, against seven of eight in the rerun before; why is open
  ([rough edges](../rough-edges.md)).

## Decisions

1. **The instructions in the first tool result** (design 1). Decided: yes, as described
   (2026-12-11). The alternative was to do nothing in the bridge and rely on 2 and 3.
2. **Which result carries them:** the first `tools/call` of any tool, or the first of a
   tool that isn't `app_status`? Decided: the first of any tool (2026-12-11). A smaller
   rule is easier to test, and `app_status` is a natural first call.
3. **The waiting text** (design 2): its wording, and whether to drop `sonde describe`.
   Decided: as quoted, without `sonde start` and `sonde describe` (2026-12-11).
4. **The skill's trigger** (design 3). Decided: as quoted, and the same line in the
   template and `for-agents.md` (2026-12-11).
5. **Testing the Skills extension in Claude Code now** (design 5). Decided: yes,
   with the current Claude Code, before any implementation here (2026-12-11).
   **Result (2026-12-11):** the stub server from 0088, declaring the extension and
   serving one skill, against an interactive Claude Code 2.1.332 (0088 had used a
   non-interactive run, where the documentation says MCP skills aren't offered). The
   client sent `server/discover`, `resources/list` and `tools/list`, declared only
   `io.modelcontextprotocol/tasks`, and never called `skills/list`. The session was
   started from another Claude Code session, and inherited its child-session marker,
   which may affect which features are switched on. The same with 2.1.341, the latest
   release: only `tasks` declared, no `skills/list`, and the model, asked which skills
   it had from MCP servers, named none from the stub. So decisions 1 to 4 carry the
   whole job for Claude Code, and 0088's phase 2 keeps waiting.
6. **A field-test rerun after implementation** (design 4): how many runs, which bugs.
   Decided: four bugs, two runs each in the Sonde arm, from the KDE set, with the
   same harness, so the comparison is with the same bugs (2026-12-11).

## References

- `tools/bridge/bridge.cpp`: `kWaitingInstructions`, the early answer and the replayed
  handshake.
- `src/core/server.cpp`: `Server::setInstructions()`, `instructionsFor()`.
- `templates/skills/sonde/SKILL.md`, `templates/agent-instructions.md`,
  `docs/guide/for-agents.md`.
- [Field test: Sonde on KDE applications](../field-tests/kde.md);
  [docs/rough-edges.md](../rough-edges.md) (guidance never reaching agents, 2026-12-11).
- `docs/research/mcp-seps-2026-12.md` (the Skills extension).
