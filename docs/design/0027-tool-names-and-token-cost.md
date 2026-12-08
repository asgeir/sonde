# 0027: Tool names, and what the tool list costs

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-01 |
| **Updated** | 2026-12-01 |
| **Implemented in** | "Rename 19 tools to <group>_<verb>, keeping the old names until 0.6" (2026-12-01), "Explain shared ideas once, and keep the tool list within a budget" (2026-12-01) |
| **Updated by** | [0072](0072-instructions-that-point-to-tools.md) (instructions that point to tools) |
| **Related** | [0026](0026-renaming-to-sonde.md) (the 0.5 renames), every design that added a tool |

## Summary

Every tool gets a name of the form `<group>_<verb>`, in twelve groups. That
makes the list easier to scan, and makes clear which install function brings
which tools. The old names keep working through 0.5 but aren't listed.

The tool list costs about 9,600 tokens in every session, before the agent
does anything. This design aims to bring it under 6,000, mainly by
explaining shared ideas (object specs, windows, coordinates, waiting for the
application to settle) once, in the server's `instructions`, not again in
every tool that uses them. A test keeps the list within a budget.

## Motivation

**The names grew one feature at a time.** Most are `<group>_<verb>`
(`object_inspect`, `model_read`), but not all:

- the verb comes first in `list_windows`, `list_actions`, `wait_until`,
  `type_text` and `ui_open_qml`;
- `screenshot` has no group;
- one topic has two prefixes: `object_layout` and `layout_overflow`;
- the templates for the agent's own windows are `qml_templates`, while the
  windows are `ui_open_qml` and `ui_close`;
- `signal_watch` and `signal_unwatch` pair up, `signal_trace` and
  `signal_trace_stop` almost do.

An agent finds a tool by scanning names. Consistent names make that cheaper,
and make it obvious what is missing when an application installs only some
groups.

**The list is big.** Measured on 2026-12-01 with every tool installed (the
parts-bin example):

| | Bytes | Share |
|---|---:|---:|
| Whole list (37 tools) | 38,610 | 100% |
| Tool descriptions | 14,468 | 37% |
| Argument descriptions | 9,877 | 26% |
| Names, titles, types, JSON structure, annotations | 14,265 | 37% |

About 9,600 tokens, sent in every session, used or not. Where it goes:

- **Repetition.** 3,860 bytes are identical argument descriptions repeated
  between tools: `settleMs` six times (224 bytes each), `window` seven times,
  `object`, `x`, `y` and `modifiers` four times each. A further 1,000 or so
  is the object-spec syntax, explained in full in four tool descriptions.
- **A few long tools.** `ui_open_qml` is 2,306 bytes. The four mouse tools
  are 6,213 bytes together, half of it the same targeting arguments.
- **The same argument name, explained differently:** `object` has ten
  descriptions, `window` four, `timeoutMs` three.

**Goals:**
- One naming rule for every tool, with groups that match the install
  functions.
- The whole list under 24 KB (about 6,000 tokens), with no tool over
  1,200 bytes, kept there by a test.
- No tool becomes harder to use: what is cut is repetition, not
  information.

**Non-goals:**
- Merging tools to save tokens (for example, one `input_pointer` for every
  mouse action). A merged tool needs a more complicated schema, and agents
  pick a tool by its name.
- A version number in the names (see [Alternatives](#alternatives-considered)).

## Design

### Groups and names

`<group>_<verb>`, lower case, words separated by `_`. A group is a singular
noun. A verb is what the tool does, or what it returns when it only reads.

| Group | What it is about | Installed by |
|-------|------------------|--------------|
| `app` | The application as a whole | `installWindowTools()`, `installStateTools()` |
| `window` | Top-level windows | `installWindowTools()` |
| `object` | QObjects, widgets and Qt Quick items | `installIntrospectionTools()`, `installWindowTools()` |
| `layout` | Why things have their size and place | `installWindowTools()` |
| `model` | Item models and their views | `installModelTools()` |
| `action` | QActions and Quick Controls Actions | `installActionTools()` |
| `input` | Synthetic mouse and keyboard input | `installInputTools()` |
| `state` | Waiting for, and comparing, the application's state | `installStateTools()` |
| `signal` | Watching and tracing signals | `installSignalTools()` |
| `event` | The event buffer (log, stalls, the application's own sources) | the `Server` itself |
| `qml` | QML objects: evaluating JavaScript, bindings | `installQmlEvalTool()`, `installQmlBindingTool()` |
| `ui` | Windows the agent writes, and their templates | `installQmlTools()` |

### The rename table

| Old name | New name | Why |
|----------|----------|-----|
| `app_info` | `app_info` | |
| `app_status` | `app_status` | |
| `list_windows` | `window_list` | group first |
| `window_resize` | `window_resize` | |
| `screenshot` | `window_screenshot` | had no group; it can still capture one object of a window |
| `object_tree` | `object_tree` | |
| `object_at` | `object_at` | |
| `object_inspect` | `object_inspect` | |
| `object_set_property` | `object_set` | shorter; it sets properties, and nothing else is set |
| `object_invoke` | `object_invoke` | |
| `object_layout` | `layout_explain` | one group for layout |
| `layout_overflow` | `layout_overflow` | |
| `model_read` | `model_read` | |
| `model_locate` | `model_locate` | |
| `list_actions` | `action_list` | group first |
| `mouse_click` | `input_click` | one group for input |
| `mouse_move` | `input_move` | |
| `mouse_drag` | `input_drag` | |
| `mouse_scroll` | `input_scroll` | |
| `key_press` | `input_keys` | it takes a key sequence, not one key |
| `type_text` | `input_text` | |
| `wait_until` | `state_wait` | it waits for a state |
| `state_snapshot` | `state_snapshot` | |
| `state_diff` | `state_diff` | |
| `signal_watch` | `signal_watch` | |
| `signal_unwatch` | `signal_unwatch` | |
| `signal_trace` | `signal_trace_start` | pairs with `signal_trace_stop` |
| `signal_trace_stop` | `signal_trace_stop` | |
| `events_read` | `event_read` | groups are singular |
| `events_wait` | `event_wait` | |
| `qml_eval` | `qml_eval` | |
| `qml_binding` | `qml_binding` | |
| `ui_open_qml` | `ui_open` | the group says it is QML |
| `ui_close` | `ui_close` | |
| `qml_templates` | `ui_template_list` | templates are for `ui` windows |
| `qml_template_save` | `ui_template_save` | |
| `qml_template_delete` | `ui_template_delete` | |

19 of the 37 names change. The C++ install functions keep their names: they
already name groups (`installInputTools()`, `installModelTools()`), and the
API review before 1.0 can look at them as a whole.

### Shared ideas in the server's instructions

MCP's `initialize` reply has an `instructions` field, which clients show to
the model once per session (Claude Code does, as "MCP Server Instructions").
`Server::setInstructions()` already sets it, for the application's own text.

Each install function now also contributes a short section for the ideas its
tools share, and the server joins them after the application's own
instructions:

| Section | From | Explains |
|---------|------|----------|
| Objects | `installIntrospectionTools()` | Object specs: ids, names, classes, `Class#name`, `Class[prop=value]`, paths |
| Windows and coordinates | `installWindowTools()` | The `window` argument; window coordinates in logical pixels |
| Input | `installInputTools()` | Targeting by object or coordinates; `modifiers`; `settleMs`; delivery reports |
| Events | the `Server` | The event sources, and `sinceSeq` |
| Agent windows | `installQmlTools()` | The `sonde` object in QML; template names and libraries |

Then an argument's description can be short, because the idea behind it is
explained once: `window` becomes "Window (default: the focused one)",
`object` "Object spec of the target", `settleMs` "Settle time in ms (default
100)".

A client that ignores `instructions` still gets a usable list: every tool
still says what it does and what each argument is, and the first tool an
agent usually calls, `app_info`, says where the details are.

### Shorter descriptions

A tool's description says, in order:
1. what it does or returns, in one sentence;
2. when to use it rather than a neighbouring tool, if that isn't obvious;
3. anything surprising about its result.

It doesn't repeat its arguments' descriptions, or ideas from the
instructions. Examples stay where the syntax isn't obvious otherwise (key
sequences, object specs in the instructions).

### The budget

A unit test installs every tool (`installStandardTools()` and
`installQmlTools()`), asks for `tools/list`, and checks:
- the whole list is at most 24,000 bytes;
- no tool is over 1,200 bytes;
- every name matches `^[a-z]+(_[a-z]+)+$` and starts with a known group.

When it fails it prints the table of sizes, as in the Motivation. Raising a
limit is allowed, in the same commit as the tool that needs it, so that the
growth is a decision someone made.

### The old names, until 0.6

The server keeps a table of the old names. A call by an old name runs the
new tool, and its result gets a note: "`list_windows` is now `window_list`;
the old name works until Sonde 0.6." The old names aren't in `tools/list`, so
they cost nothing. Text that names tools changes with this design: the
guides, the walkthroughs, the agent instructions in `templates/`, and the
tool descriptions that point at each other.

### A catalogue version

`app_info` reports `sondeVersion` (the library's version) and
`toolCatalogue: 2` (1 was the names before this design). A script or an
agent instruction that depends on particular names can check it. It changes
only when tools are renamed or removed, not when one is added.

## Implementation notes

"Rename 19 tools to <group>_<verb>, keeping the old names until 0.6"
(2026-12-01) and "Explain shared ideas once, and keep the tool list within a
budget" (2026-12-01). Where it differs from the design above:

- **The numbers.** Measured as the server sends it (compact JSON), with every
  tool installed:

  | | Before | After |
  |---|---:|---:|
  | Tool list | 37,290 bytes | 28,253 bytes (-24%) |
  | Largest tool | `ui_open_qml`, 2,306 | `ui_open`, 1,640 |
  | Tool descriptions | 14,468 | about 9,100 |
  | Argument descriptions | 9,877 | about 6,500 |
  | Instructions | 1,551 | 2,781 |
  | Together | 38,841 bytes, about 9,700 tokens | 31,034 bytes, about 7,750 tokens (-20%) |

- **The 24 KB goal was missed,** and the budget was set at what was reached:
  29,000 bytes for the list, 1,700 per tool, 3,500 for the instructions. With
  the repetition gone, the largest part is the JSON structure itself
  (property names, types, enums, titles, annotations): about 12 KB that only
  removing arguments or tools would shrink. The goal assumed the
  descriptions were most of the list; they were 63% of it.
- **No new API for the sections.** `Server::appendInstructions()` already
  existed, and six tool sets already added a paragraph with it. The shared
  ideas went into those paragraphs (objects, windows, input), plus new ones
  for the agent's windows. The event tools' paragraph wasn't needed: their
  sources stay in `event_read`'s description, because the server builds that
  list from the sources added at run time.
- **The descriptions were replaced by script:** a table from each tool and
  argument to its new text, matched against the C++ string literals that
  produce the old text. Sixteen texts are built at run time (with `.arg()`,
  or with the object-spec paragraph appended); those were edited by hand.
- **`Schema::property()` and the other builders leave out an empty
  description,** so array items (which said "A modifier.", "A row.") have
  none.
- **`app_info` reports `toolCatalogue` (2) and `sondeVersion`.**
- **The groups' cost** is in [using.md](../guide/tools.md#groups-and-what-they-cost),
  for applications that install only some.

- **0.6 removed the old tool names:** a call by one is an unknown tool, as
  for any other name. Removed in "Remove the library's old names: QTMCP_ variables, tools and QML names" (2026-12-01).

## Alternatives considered

- **A version in every name** (`v2_window_list`): it costs tokens in every
  name and makes them harder to scan. Agents read the list fresh in each
  session, so nothing is compiled against a name, and the catalogue version
  covers what a version number would.
- **Dots or slashes for groups** (`window.list`): some clients only accept
  `[A-Za-z0-9_-]` in tool names, and would refuse the whole server.
- **Fewer, bigger tools** (one `input` tool with an `action` argument): fewer
  names, but schemas full of arguments that apply to only some actions, which
  agents get wrong more often. The groups give most of the overview without
  that.
- **Letting the application leave tools out to save tokens:** it already
  can, by calling the install functions it wants instead of
  `installStandardTools()`. The guides will say so, with the cost of each
  group.
- **Moving the argument descriptions out entirely** (only in the
  instructions): smallest, but a client that ignores the instructions would
  have arguments with no description at all.

## Decisions

1. **The rename table** was accepted as proposed on 2026-12-01, including
   `object_set`, `input_keys` and `window_screenshot`.

## Open questions

1. **The budget:** 24 KB total and 1.2 KB per tool are a guess at what the
   shorter descriptions will need. The real numbers come from doing it, and
   are recorded in the implementation notes.

## References

- `src/core/introspectiontools.cpp`, `statetools.cpp`, `signaltools.cpp`,
  `signaltrace.cpp`, `events.cpp`; `src/gui/windowtools.cpp`,
  `inputtools.cpp`, `actiontools.cpp`, `modeltools.cpp`, `overflowtools.cpp`;
  `src/quick/qmltools.cpp`, `qmlbindingtools.cpp`, `qmlwindowtools.cpp`
- `Server::setInstructions()` (`src/core/sonde/server.h`)
- The tool tables in [README.md](../../README.md) and
  [using.md](../guide/using.md)
