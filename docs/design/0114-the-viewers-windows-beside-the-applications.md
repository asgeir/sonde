# 0114: The viewer's windows beside the application's

| | |
|---|---|
| **Status** | Implemented (released in 1.17.0) |
| **Created** | 2026-12-14 |
| **Updated** | 2026-12-14 |
| **Implemented in** | "Answer window_list and window_screenshot beside the application's (0114)" (2026-12-14) |
| **Updates** | [0071](0071-windows-for-a-process-without-any.md) (the tools `sonde view` adds: `window_list` and `window_screenshot`) |
| **Related** | [0011](0011-qml-windows.md) (`ui_open`), [0038](0038-bridge-before-the-application.md) (the bridge), [0027](0027-tool-names-and-token-cost.md) (what the tool list costs) |

## Summary

`sonde view` adds the window tools an application lacks (0071), each only if the
application doesn't have it. A widgets application without Qt Quick has `window_list` and
`window_screenshot` but not `ui_open`, so the viewer adds `ui_open` and its windows open,
but `window_list` and `window_screenshot` reach the application, which doesn't know them.
This makes the viewer answer those two tools itself whenever it adds `ui_open`: the list
has the application's windows and then its own, and a screenshot of one of its own windows
is taken by the viewer, anything else by the application.

## Motivation

Found checking 0071's phase 2 on ticket-triage's `chores` ([rough edges](../rough-edges.md),
2026-12-10), and reproduced on 2026-12-14 through `sonde view`:

- `ui_open {"template": "model-table", "objects": ["choreList"]}` opened "Model: choreList"
  and replied "window_screenshot and object_tree work on it too";
- `window_list` listed only the application's "Chores";
- `window_screenshot {"window": "Model: choreList"}` said no window matches.

So the agent can open a window it can't see, and the reply tells it the opposite. The
person beside it sees the window; the agent can't check what it wrote. A widgets
application is the common case for `sonde view` after a daemon: it has windows, but no
Qt Quick for `ui_open`.

The reply's `object_tree` is wrong for a daemon too: `object_tree` is always the
application's, and doesn't list the viewer's windows.

Goals:
- the viewer's windows in `window_list` and in reach of `window_screenshot`, whatever
  window tools the application has;
- no new tool, and no change to an application that has `ui_open` (the viewer is then a
  plain bridge, as now);
- `ui_open`'s reply says what works on the window in the viewer.

Non-goals:
- `window_resize`, the input tools and `object_at` on the viewer's windows (0071: a window
  in the viewer is to look at);
- several applications behind one viewer.

## Prior art

### The MCP specification

- **Tool names** ([2025-11-25, Tools](https://modelcontextprotocol.io/specification/2025-11-25/server/tools)):
  names "SHOULD be unique within a server"; nothing on proxies. *Used:* the viewer's tool
  list keeps one tool per name.
- **The draft's note on aggregation**
  ([draft, Tools](https://modelcontextprotocol.io/specification/draft/server/tools)):
  clients or proxies that aggregate tools MAY meet collisions, and SHOULD disambiguate,
  "such as prefixing tool names with a server identifier". *Watched;* it is about two
  servers' different tools with one name. Here both are Sonde's `window_list` with the
  same schema, answered for two sets of windows; prefixing is D1's option B.
- **SEP-986** ([tool name format](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/986)),
  Final: the characters a name may have; nothing on collisions. *Not relevant.*
- **SEP-993** ([namespaces](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/993))
  and **SEP-1292** ([namespaces using URIs](https://github.com/modelcontextprotocol/modelcontextprotocol/issues/1292)):
  both closed without being adopted. *Not suitable.*
- **MCP Apps** (SEP-1865, Final): a `ui://` resource the client renders. *Not suitable*,
  as 0071 found: the viewer's windows are QML for a person beside the agent.

### Other prior art

- **0071 itself:** for a daemon, the viewer already answers `window_list` and
  `window_screenshot` from its own server, with Sonde::Gui's tools. *Used:* this reuses them.

## Decisions

### D1. Who answers `window_list` and `window_screenshot`

- **A (recommended): the viewer, whenever it adds `ui_open`, for both sets of windows.**
  `window_list` asks the application (if it has the tool) and the viewer's own server,
  and lists the application's windows, then the viewer's, each of the viewer's with
  `"viewer": true`. `window_screenshot` goes to the viewer when its `window` names one of
  the viewer's windows (D2), else to the application, or says no window matches if the
  application has none. The tools keep the application's definitions when it has them,
  which are Sonde's with the same schema. No new tool, nothing more in the tool list.
- B: new tools for the viewer's windows (`view_list`, `view_screenshot`), as the draft's
  note suggests. Clear about which process answers, but two more tools for every agent of
  a widgets application, and an agent that tries `window_screenshot` first, as `ui_open`'s
  reply says, still fails.
- C: `ui_open` and a new `ui_show` return the window's screenshot. One way in, but the
  agent can't list the windows, and `window_screenshot`'s options (`maxSize`, `format`)
  would be copied.

*Decided (2026-12-14):* A, as recommended.

### D2. Which window a `window_screenshot` means

The viewer's windows and the application's are in two processes: ids are addresses, which
may in principle be equal, and titles may be.

- **A (recommended): the viewer's window when `window` is its id or its exact title, else
  the application's.** The viewer's windows have titles of their own ("Model: choreList")
  and are the ones `ui_open` named; an id the viewer gave is checked against the viewer's
  windows first, so the window `ui_open` named is the one captured. No `window` keeps the
  application's default window, as now.
- B: a prefix on the viewer's ids (`view:@0x…`). Never ambiguous, but an id unlike any
  other in Sonde, and `ui_close` would need to accept it too.

*Decided (2026-12-14):* A, as recommended.

### D3. `ui_open`'s reply

- **A (recommended): the viewer says what works on its window:** "window_screenshot and
  window_list show it; object_tree and the other tools are the application's". The viewer
  already rewrites the reply (it names the application's objects for the mirrors);
  this replaces one sentence, for a daemon too.
- B: leave Sonde::Quick's sentence. It stays wrong for the viewer in both cases.

*Decided (2026-12-14):* A, as recommended.

## Design

- **Which tools the viewer answers:** as now, nothing when the application has `ui_open`.
  Otherwise it adds what the application lacks, and answers `window_list` and
  `window_screenshot` itself whether it added them or not. `toolsToAdd()` keeps the
  application's definitions of the two when it has them; `call()` takes both.
- **`window_list`:** the application's call and the viewer's own, side by side; the
  application's windows first. A failed application call (it is away, 0038) lists the
  viewer's windows with a note, rather than failing.
- **`window_screenshot`:** the viewer's own windows by id, then by exact title; a match
  goes to its own server, as for a daemon. Otherwise the call is relayed unchanged.
- **`ui_open`'s reply:** the sentence replaced in `namingTheApplication()`'s pass.
- **Tests:** `tests/gui/test_viewer.cpp` with an application that has `window_list` and
  `window_screenshot` but not `ui_open`: both list and capture the viewer's window, and
  the application's window is still captured. The smoke test's viewer section, run against
  `chores` as in the reproduction.
- **Docs:** the viewer's section in `tools.md` and `using.md` where they say what it adds;
  0071's "The tools it adds"; the changelog (Fixed); the rough edge to Fixed.

## Implementation notes

All in "Answer window_list and window_screenshot beside the application's (0114)"
(2026-12-14).

- **A screenshot of the application's window is relayed unchanged,** through the agent's
  own session, as before: the viewer takes the call only when `window` names one of its
  windows. `window_list` asks the application through the viewer's own session, since it
  has to put the two lists together.
- **The viewer's own list is unchanged for a daemon:** its windows there have no
  `"viewer": true`, since there is nothing to tell them from.
- **0071's text isn't edited;** its header links here.
- **Checked with Sonde:** through `sonde view` on ticket-triage's `chores`, `window_list`
  listed "Chores" and then "Model: choreList", a screenshot by the viewer window's title
  and by its id was the viewer's, and one of "Chores", or with no window, the
  application's. The smoke test does the same (`run_viewer_beside_windows`).

## References

- `tools/viewer/viewer.cpp` (`addable()`, `toolsToAdd()`, `call()`,
  `namingTheApplication()`), `src/gui/windowtools.cpp`, `src/quick/qmlwindowtools.cpp`
- `tests/gui/test_viewer.cpp`, `tests/smoke/viewer.py`
- [rough edges](../rough-edges.md), 2026-12-10
