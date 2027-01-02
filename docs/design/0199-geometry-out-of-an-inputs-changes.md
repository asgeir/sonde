# 0199: Geometry out of an input's changes

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2027-01-01 |
| **Updated** | 2027-01-01 |
| **Implemented in** | "Count sizes and positions in an input's reply (0199)" (2027-01-01) |
| **Updates** | [0130](0130-what-an-input-changed.md) (D4, what the reply shows) |
| **Related** | [0179](0179-a-wait-as-easy-as-sleep.md) (the runs that found it), [rough edges](../rough-edges.md#fixed) (2026-12-31) |

## Summary

In a large application, almost every input's "Changed" block ends "(111 more: state_diff
…)": the agents of 0179's runs called it noise and stopped reading it. Measured in the same
application, four in five of those changes are sizes and positions, each widget's one
resize told five to seven times. This document proposes that an input's reply list no
geometry, and say in one line how many objects moved or changed size; that new and gone
objects of one class under one parent share a line; and that the count of the rest count
only what is left.

## Motivation

The rough edge (2026-12-31): all three agents in 0179's runs, fixing a Kate bug, said an
input's reply was too long in a large application: "input_keys output large (100+ changed
lines)". None of them ever called `state_diff {"from": "input"}` for the rest.

The reply lists ten lines, ranked (0130, D4), and counts the rest. Across the three runs'
transcripts the count was 111 to 114 on most inputs and up to 130. To see what the rest
were, the same Kate (0179's image, `sonde-ft/kde2-build:528326-0179`, with Sonde at
"Count a key a shortcut took as input") was driven as the agents drove it, with three
documents open, and `state_diff {"from": "input"}` read after each input:

| Input | Lines | Geometry | Objects with geometry | Left |
|---|---|---|---|---|
| Ctrl+Shift+L (split the view) | 123 | 91 | 19 | 29 |
| Ctrl+F (find) | 134 | 110 | 18 | 20 |
| Escape | 126 | 103 | 18 | 19 |

"Geometry" is `geometry`, `frameGeometry`, `pos`, `x`, `y`, `size`, `frameSize`, `rect`,
`frameRect`, `width`, `height`, `childrenRect`, `childrenRegion` and the size hints: one
widget that grows by a line gives seven of them. Of what is left, the reply already leaves
focus out (the reply's first line has it), which takes Ctrl+F's 20 to 9.

The ranking is right: every one of the ten lines shown was a change the agents acted on
(a stack's page, a bar shown or hidden, a new view). The cost is in the tail. "111 more"
says there is much more to read, when there are a dozen telling lines past the tenth, and
a hundred that aren't.

Geometry is rarely the answer to "what did my input do", and when it is (a panel too
small to see), the agent asks: `state_diff` and `object_inspect` give it whole.

## Prior art

### The MCP specification

Checked on 2027-01-01, revision 2026-07-28
([Tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools)): a tool's
result is its content and `structuredContent`, with nothing on how long it should be or
how to summarise it; no SEP in the survey, accepted or in a working group, is about a
result's size. Verdict: nothing to use; the reply's text is Sonde's.

### Elsewhere

- **Playwright MCP**
  ([Snapshots](https://playwright.dev/mcp/snapshots)): its tools return a fresh
  accessibility snapshot after each action, and its cost in tokens is its best-known
  problem. A snapshot is a description of the page, not of what changed. Not suitable:
  Sonde's reply already says what changed; the question here is which changes.
- **Sonde's own folding** (`state_diff`, 0130): an object created with others in it is
  one line, "(new, with 55 more objects in it)", and a change shared by the objects in an
  object is counted on its line. This document folds by kind the same way.

## Decisions

### D1. What the reply does with geometry

- **A (recommended): no line for it, and one line at the end saying how many objects
  moved or changed size,** such as "Sizes and positions changed in 19 objects: state_diff
  {"from": "input"}". The line names `state_diff` for the values. Kate's replies go from
  "(111 more)" to a count of about twenty.
- B: one line per object, "moved and resized: 0,0 481×176 -> 0,0 737×176". 19 lines for
  the split instead of 91: fewer, but still the bulk of the tail.
- C: as now, ranked last. What the agents called noise.

*Decided (2027-01-01):* A, as recommended.

### D2. Which properties are geometry

- **A (recommended): 0130's rank 3, as `rankOf()` has it:** the geometry list
  (`geometry`, `frameGeometry`, `normalGeometry`, `rect`, `childrenRect`,
  `childrenRegion`, `pos`, `size`, `frameSize`, `x`, `y`, `width`, `height`,
  `implicitWidth`, `implicitHeight`, `baselineOffset`) and the names ending as a size or
  shape does (`Width`, `Height`, `Rect`, `Size`, `sizeHint` …). One rule for ranking and
  for leaving out, tested already on the widgets and Quick examples.
- B: only the properties Qt derives from a layout (`geometry`, `rect`, the size hints
  and the like), listing `minimumSize` and `maximumSize`, which an application sets. More
  precise, but a layout sets those too (Kate's main window's `minimumWidth` changed with
  the split), and it is a second list to keep.

*Decided (2027-01-01):* A, as recommended.

### D3. New and gone objects of one class

- **A (recommended): one line for those under one parent,** "+ 4 QToolButton in
  @0x… QTabBar (new)", with the first's id, as the split's four tab buttons made anew.
- B: a line each, as now: eight lines of the split's 21.

*Decided (2027-01-01):* A, as recommended.

### D4. What `changes` counts

- **A (recommended): what it counts now, every change,** so its meaning doesn't change in
  1.x; the structured content gets `geometryChanges`, the objects the geometry line
  counts. The text's "(N more)" counts the lines left out, not geometry.
- B: only what the text lists and counts: a smaller number, but one whose meaning
  changes under a script that reads it.

*Decided (2027-01-01):* A, as recommended.

## Design

An input's reply (the input tools, `object_invoke` and `object_set`: 0130, D6) compares the
objects as now, and then:

1. Leaves out focus, as now, and geometry: each change whose property `rankOf()` ranks 3.
   The objects it left out for geometry are counted.
2. Folds new and gone objects of one class with one parent into one line, with the
   first's id and how many.
3. Ranks the rest, as now, and lists ten, with "(N more: state_diff {"from": "input"})"
   for the lines past ten.
4. Ends with "Sizes and positions changed in N objects: state_diff {"from": "input"}" when
   N is not 0.

"Nothing changed" is said only when nothing did, geometry included; an input that only
moved things says "Only sizes and positions changed, in N objects". `state_diff` is
unchanged: it lists everything, as now.

For Kate's split, from the lines measured (the wording is a sketch until it runs):

```text
Changed:
  ~ @0xbeea5a0 QStackedWidget: count 1 -> 2
  ~ @0xbeea5a0 QStackedWidget: currentIndex 0 -> 1 (the same in 1 objects in it)
  ~ @0xc5a15f0 KateStatusBar: visible true -> false
  ~ @0xbf82740 QStackedLayout: currentIndex 1 -> 2
  ~ @0xc5b2870 KateViewBar: visible true -> false
  ~ @0xbf936b0 QToolButton#ScrollLeftButton: enabled false -> true
  ~ @0xbf936b0 QToolButton#ScrollLeftButton: visible false -> true
  ~ @0xbf84bd0 QToolButton#ScrollRightButton: visible false -> true
  + @0xc865620 KateViewSpace (new, with 55 more objects in it)
  + @0xca9b530 KateStatusBar (new, with 16 more objects in it)
  (11 more: state_diff {"from": "input"})
Sizes and positions changed in 19 objects: state_diff {"from": "input"}
```

[tools.md](../guide/tools.md) and the skill's driving reference say what the reply
leaves out; the walkthroughs whose replies change are run again.

## Alternatives considered

D1's B and C, D2's B, D3's B and D4's B, each with why not in its decision. Leaving the
count of the rest out altogether was not considered: it is how the agent knows to ask.

## Implementation notes

In "Count sizes and positions in an input's reply (0199)" (2027-01-01):

- **"object(s)", not "objects".** The line reads "Sizes and positions changed in 19
  object(s)", as Sonde writes "1 event(s)", since "in 1 objects" read badly.
- **`geometryChanges` only when it isn't 0.** Every structured field reaches the model as
  JSON after the text (0040), so a zero on every input's reply would cost tokens for
  nothing; `changes` is there on every reply, as before.
- **Folding siblings needed each entry's folded count.** `DiffEntry` keeps how many
  objects in a new or gone object are folded into its line, so a shared line says "with N
  more objects in them" across its siblings.
- **Measured in Kate** (0179's image, with this change built in the container and
  preloaded): the split gave ten lines and "(10 more)", against "(111 more)" before, with
  19 objects counted; Ctrl+F and Escape listed all of their 9 changes, with 18 and 17
  objects counted, against "(113 more)" and "(105 more)".
- **The invisible-overlay walkthrough was run again.** Its Apply reply no longer lists the
  toast's geometry among its ten lines, so the text after it says the reply counts it and
  `state_diff` gives it. The rerun also found the walkthrough older than two changes
  before this one: the application logs one more event at start, so its `sinceSequence`
  values are one higher, and the baseline click now names the status bar's message.

## References

- `InputChanges::report()` and `rankOf()` in `src/core/statetools.cpp`.
- The measurement: 0179's Kate image, driven through `sonde` on 2027-01-01; the three
  runs' transcripts (private, with the KDE field tests).
- [rough-edges.md](../rough-edges.md#open), 2026-12-31: "an input's 'Changed' list is too
  long in a large application".
