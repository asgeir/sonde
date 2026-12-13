# 0099: Saying what an input did

| | |
|---|---|
| **Status** | Accepted |
| **Created** | 2026-12-13 |
| **Updated** | 2026-12-13 |
| **Updates** | [0008](0008-input-delivery-reports.md) (the delivery report), [0053](0053-focus-and-hover.md) (focus), [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) and [0078](0078-acting-on-an-inactive-window.md) (the inactive-window note) |
| **Related** | [0092](0092-tools-that-do-what-they-say.md) (input tools), [0098](0098-checking-through-sonde.md) (checking through Sonde) |

## Summary

The input tools say where an event went. In the KDE field test and its reruns, agents
read those replies and drew the wrong conclusion seven ways: a click that worked looked
ignored, a scroll that nothing took looked passed on, a key that moved nothing was
spotted only by comparing ids by hand. They also couldn't aim at a tab, and asked for a
cheap way to see which widget has focus after a key sent from outside. This document
proposes seven changes to what the replies say, one decision each. None renames or
removes anything; two add to a reply's structured content.

## Motivation

Each item is an open entry in [rough edges](../rough-edges.md), found in the KDE field
test (2026-12-11) or the 0098 measuring runs (2026-12-12).

| # | What the agent saw | What it concluded | What was true |
|---|---|---|---|
| 1 | `input_keys`: "Focus: @0x… Konsole::TerminalDisplay" | had to compare with the last call's id to see the key did nothing | focus didn't move |
| 1 | xdotool key, then `app_info` after every key | the whole application summary, to read one line | it wanted only `focus` |
| 2 | `input_scroll`: the whole parent chain | the event propagated wrongly | nothing accepted it: the scroll bar was at its limit |
| 3 | middle `input_click` on a `QTabBar`: the press "passed on to the main window" | the click was ignored | the tab closed: `QTabBar` acts on the release |
| 4 | no tool gives a tab's rectangle | read positions off a screenshot | `QTabBar::tabRect(i)` has it |
| 5 | "Note: the window wasn't active" after a click | the cause of a key doing nothing | pointer input arrived as usual |
| 6 | `object_at` with an xdotool point: "outside the window" | converted by hand, more than once | the tools take window coordinates |
| 7 | the scroll bar listed between the viewport and its scroll area | Qt passed the event up that way | Dolphin's handler sent it on itself |

Two of these cost a run real time (2 and 4), and three led an agent to a wrong theory
for a while (2, 3, 5). Item 1 is the one 0098's runs met most: three of four agents
checking Konsole's focus shortcuts looked for it.

Agents in both bugs sent keys with xdotool, not `input_keys`, "to exercise the real
shortcut path". `input_keys` does go through Qt's shortcut handling as a real key does
(it enters at `QWindowSystemInterface`, before the shortcut map), but nothing says so.
That belongs with decision 1.

## The MCP specification

This relies on the survey in [docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)
and 0096's check of 2026-12-11, two days old, and was not checked again. Nothing there
targets what a tool result says about its effect:

- [Structured content](https://modelcontextprotocol.io/specification/2025-06-18/server/tools#structured-content)
  (SEP-2106 makes `outputSchema` full JSON Schema): the input tools already put
  `windowActive` and `waiting` there. Decisions 1 and 4 add fields the same way. Verdict:
  use it, as now.
- [Tool annotations](https://github.com/modelcontextprotocol/experimental-ext-tool-annotations):
  describe a tool's effects in general, not one call's. Not relevant.
- MCP Apps (SEP-1865): renders a UI in the client. Not relevant.

Verdict: plain text in the result, with structured fields where an agent would compare
values.

## Design

### 1. Say whether focus moved

`input_keys` and `input_text` remember where focus was before the first key and report:

```
Focus: unchanged, @0x7f… Konsole::TerminalDisplay (in …)
Focus: @0x7f…a TerminalDisplay -> @0x7f…b TerminalDisplay (in …)
```

and add `focusBefore` and `focusAfter` (object ids) to the structured content, so an
agent can compare without parsing. The full chain (0053) stays on the "after" side.

For keys sent from outside (xdotool, a real keyboard), the answer already exists:
`event_read {"sources": ["focus"]}` lists every focus change since the last read, and
`app_info`'s `focus` says where it is now. The skill's "Measure a sequence" section and
the tools guide's "Where is focus?" say so: "after a key you sent from outside Sonde,
`event_read` with the `focus` source says whether focus moved". And `input_keys`'
description gains five words: "goes through shortcuts as a real key".

**Decided: both.** (2026-12-13) Alternatives: a new `focus_get` tool (a tool for one field
`app_info` and `event_read` already give; costs budget), or an `app_info` argument to
return only `focus` (an argument for one field; the real gap was knowing where to look).

### 2. Say when nothing accepted an event

The report ends "No object accepted it." when that is known. Qt Widgets passes an ignored
mouse or wheel event to the parent until one accepts it, or until it reaches a window or
a widget with `WA_NoMousePropagation`. So a chain whose last receiver is neither was
accepted by it, and one that ends at a window may not have been. For that case, and for
Qt Quick, the recorder reads the event's `isAccepted()` from the window's own delivery,
which encloses the chain.

Where neither tells, the report says nothing new. **This needs a spike first:** I haven't
checked that `QWidgetWindow` copies the inner event's acceptance back to the outer one in
Qt 6.8, or how Qt Quick's delivery agent sets it. If it doesn't, the note is limited to
the Widgets rule, and the implementation notes will say so.

**Decided: the note, where Qt's rules make it certain, and nothing where they
don't.** (2026-12-13) A wrong "no object accepted it" would be worse than silence. Alternative: mark
every receiver "ignored" or "accepted" (more text on every reply, for the one case that
misleads).

### 3. Report the release

The recorder follows presses, wheel events, key presses and shortcuts. It also follows
releases from now on. The report already folds identical chains together, so a click
whose release goes where its press did still reads "press, release: …". One whose
release goes elsewhere gets its own line. With a widget that acts on release, such as
`QTabBar` or `QAbstractButton`, the reply shows both. The header changes from
"each object before the last ignored the event" to "… ignored it", which holds for both.

**Decided: record releases.** (2026-12-13) Alternative: a note on known act-on-release classes
(a list to keep; misses the application's own widgets).

### 4. Give a tab bar's tabs

`object_inspect` of a `QTabBar` (or a subclass) adds `tabs`: for each tab its index,
text, tool tip and rectangle in window coordinates, the ones the input tools take. Then
`input_click {"window": …, "x": …, "y": …}` aims at a tab. The text form is one line per
tab, after the properties.

**Decided: this.** (2026-12-13) Alternatives: a `tab` argument on every pointer tool (budget,
and only for one class), or tabs as objects in the object tree, like Graphics View items
([0052](0052-objects-that-arent-qobjects.md)'s stand-ins; much more code for a list that rarely changes). `QHeaderView`
sections are the same problem; they can follow later if this works.

### 5. Give the inactive-window note only where it matters

The pointer tools (`input_click`, `input_move`, `input_drag`, `input_scroll`) stop
printing the note. They keep `windowActive: false` in the structured content, and
their delivery is unchanged. The keyboard tools keep it in full, since there focus is
what the note is about.

**Decided: this.** (2026-12-13) Alternative: keep the note everywhere but say "pointer input
was delivered as usual" first (it already says that, at the end; the agent read the
start).

### 6. Say which coordinates

The "outside the window" errors from `object_at` and the pointer tools give the
window's position on the screen, and say what to subtract:

```
Point (1020, 410) is outside QMainWindow "Dolphin" (793x515). Points are in window
coordinates; the window is at (243, 170) on the screen: for a screen point, subtract that.
```

**Decided: this, in the error only.** (2026-12-13) Alternative: a `screen` flag on every
pointer tool (budget; the error is where the mistake shows).

### 7. Mark events an application sent on itself

Qt passes an ignored event from a child to its parent. A receiver that isn't the
previous one's ancestor got the event some other way: the application sent it from a
handler. The report marks it, in its place in the order:

```
  wheel: @0x1 QWidget (viewport of DolphinView) -> [sent on by its handler] @0x2 QScrollBar
         -> @0x3 KItemListContainer
```

An anonymous receiver (no object name, not one of Qt's `qt_` helpers) is named with its
nearest named ancestor, as `qt_` helpers already are.

**Decided: this.** (2026-12-13) Alternative: leave it to the guide (the report would still
read as Qt's order).

## Testing

- Unit tests (`tests/gui`) for each: a key that moves focus and one that doesn't; a
  wheel event at a scroll bar at its limit (nothing accepts) and in its range; a
  middle click on a `QTabBar` that closes a tab on release; `object_inspect` of a
  `QTabBar` with three tabs; a pointer tool with an inactive window; a point outside the
  window; a handler that sends an event on to a sibling.
- The smoke test's sweep already calls every tool; it checks the new structured fields.
- On an example, through Sonde: Qt Widgets and Qt Quick, both for decision 2.
- The tools guide's examples that show these replies are rerun, not edited.

## Not in this design

- Reading values: several properties at once, getters that aren't properties,
  `object_tree`'s matches without their place. The next design.
- `object_at` under a toast returning the overlay, and `input_scroll`'s `deltaY`
  direction and `modifiers` in its description. Small fixes, after this one, weighed
  against the token budget.
