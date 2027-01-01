# 0130: What an input changed

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-12-18 |
| **Updated** | 2026-12-18 |
| **Implemented in** | "Say what an input changed in its reply (0130)" (2026-12-18) |
| **Updated by** | [0131](0131-what-an-input-logged.md) (what the input logged), [0133](0133-getters-an-input-reads.md) (the getters an input reads), [0137](0137-what-an-input-compares-in-a-large-window.md) (what an input compares in a large window), [0138](0138-how-long-an-input-may-compare.md) (how long an input may compare), [0199](0199-geometry-out-of-an-inputs-changes.md) (geometry out of an input's changes) |
| **Updates** | [0099](0099-what-input-did.md) (what the input tools' replies say), [0013](0013-models-state-and-layout.md) (`state_snapshot` and `state_diff`) |
| **Related** | [0008](0008-input-delivery-reports.md) (input delivery reports), [0040](0040-what-the-model-sees.md) (what the model sees), [0098](0098-checking-through-sonde.md) (checking through Sonde), [rough edges](../rough-edges.md#open) (2026-12-12) |

## Summary

An input tool's reply says where its events went, not what they did. To see what changed,
an agent has to take a `state_snapshot` before the input and call `state_diff` after it,
and agents don't: no run in the Wireshark field test used them, and in the KDE reruns
agents judged their fixes by screenshots. This design has the input tools and
`object_invoke` and `object_set` compare the window's state before and after, and put
the most telling changes in the reply, as Playwright MCP does with its page snapshots.

## Motivation

The question an agent should ask after every input is "did that do what I expected?".
Sonde has the tools to answer it, but they take two extra calls and the foresight to make
the first one before acting:

- **Wireshark field test** ([wireshark.md](../field-tests/wireshark.md)): no run used
  `state_snapshot`/`state_diff`; in bug 4 both arms wrote a wrong explanation into a code
  comment that a check would have disproved.
- **The open rough edge of 2026-12-12** ([rough edges](../rough-edges.md#open)): agents
  that never loaded the skill claimed their fixes worked from xdotool and a screenshot;
  each then named a Sonde check that would have been stronger.
- **The server's instructions** already say "To see what an action changed, take a
  state_snapshot before it and call state_diff after it." The instructions reach the
  agent; the habit doesn't follow.

The answer is already cheap to compute. On the widgets demo (2026-12-18, macOS, Debug),
a snapshot of the window took 4–8 ms (25–55 objects, about 45 property values each,
about 3 µs a value), and the diffs say exactly what an agent needs:

```
input_click greetButton:
  ~ QLabel#greetingLabel: text "Nobody greeted yet." -> "HELLO, ADA!"
  ~ QListWidget#historyList: count 0 -> 1
  ~ QPushButton#greetButton: focus false -> true
  ~ QLabel#greetingLabel: sizeHint {...} -> {...}
  ~ QScrollBar: singleStep 1 -> 81
  ... 9 changes in all
```

They also show the noise to manage: focus, which the reply already reports; derived
values (`sizeHint`, `displayText` beside `text`); and, in Qt Quick, more of it: a click
that focused a `TextField` changed 8 values, among them `childrenRect`, `focusReason`,
`cursorVisible` and a new focus frame.

The wheel tools already do a narrow version of this: since 0099, `input_scroll` says
what scrolled ("Scrolled: ... 0 -> 120", or "Nothing scrolled"). This design generalises
that.

## Prior art

### The MCP specification

Checked on 2026-12-18 against
[2025-11-25/server/tools](https://modelcontextprotocol.io/specification/2025-11-25/server/tools)
and [2026-07-28/server/tools](https://modelcontextprotocol.io/specification/2026-07-28/server/tools):

- **Side effects:** neither revision says anything about a tool result describing what it
  changed. *Nothing to use.*
- **Structured content:** "a tool that returns structured content SHOULD also return the
  serialized JSON in a TextContent block". *Used* as Sonde already uses it (0040): the
  changes go in `$message` and in a structured field.
- **Resource links:** "A tool MAY return links to Resources"; a client needn't fetch them.
  *Not suitable* for the whole diff: `state_diff` already gives it on request (D5), and a
  client that doesn't fetch links would lose it.
- **Tool annotations** (`readOnlyHint` and the others) describe a tool, not a call.
  *Not relevant.*

### Other prior art

- **Playwright MCP** (`microsoft/playwright`, `packages/playwright-core/src/tools/backend/`,
  read 2026-12-18): every action's reply carries the page's accessibility snapshot,
  numbered (`r1`, `r2`, ...), written to a file and linked, and inline "Snapshot changes
  since r4" as a diff of at most 4,000 characters, left out when it isn't smaller than
  the snapshot. *Used:* the diff in the reply, its size limit, and a name to diff from
  later (D5). *Not used:* the whole snapshot in a file: Sonde's agents ask for the tree
  when they need it, and the file needs a workspace both sides share.
- **Playwright's settle:** after an action it waits 500 ms, then for the network requests
  the action started (up to 5 s), then for a page load if it navigated. *Not used:* Sonde
  waits `settleMs` (100 ms) and for scrolling to stop; work that comes later is
  `state_wait`'s job. Waiting for a `QNetworkReply` the input started is a possible
  follow-up.
- **Sonde's own `state_snapshot`/`state_diff`** (0013): the walk, the property values, the
  folding of changes an outer object made. *Used* whole; this design calls them, it
  doesn't write another diff.

## Decisions

### D1. Whether the reply says what changed by default

- **A (recommended): yes, always,** with no new argument. An option would be used as
  rarely as `state_diff` is, and an argument on eight tools would cost the tool list roughly 500
  bytes (an estimate) of a budget of 23,600. D3 bounds the cost.
- B: only when asked, with an argument `changes: true`. Cheap when unused, which is the
  problem.
- C: leave the tools, and push the habit harder in the instructions and the skill. That
  has been tried (0098): with the skill's trigger reworded, three agents of four checked
  their fix through Sonde, against none of four before, and the fourth still judged a
  screenshot enough. Four runs, and the agents that check still need the two calls.

*Decided (2026-12-18):* A, as recommended.

### D2. What is compared

- **A (recommended): the window the input went to,** all its objects, hidden ones
  included, as `state_snapshot {"root": window}` records them; windows that opened or
  closed during the input are named, not walked. The label that changed after a click is
  nearly always in the same window.
- B: the whole tree. Catches effects in other windows, at the cost of every object of the
  application on every input.
- C: the target object, its ancestors and their direct children. Cheapest, but it misses
  exactly the greeting label above, which is a sibling's child.

*Decided (2026-12-18):* A, as recommended.

### D3. What bounds the cost

The cost is two walks of the window per input, about 3 µs a property value on a Mac
(Debug), 15 µs on a Zen 5 runner and 40 µs on an overloaded CI runner (the rough edge of
2026-12-15).

- **A (recommended): a limit on objects,** 500. A window with more isn't compared, and
  the reply says so in a line ("not compared: 1,820 objects in the window; use
  state_snapshot and state_diff"). At 45 values an object that is at most about 70 ms a
  walk on a Mac. The result doesn't depend on the machine's speed, so a test that checks
  it isn't a timing test.
- B: a time limit, say 50 ms for the first walk. Adapts to the machine, but whether a
  reply has its changes would then depend on load, which makes it flaky in tests and
  puzzling to an agent.
- C: no limit beyond `state_snapshot`'s 2,000 objects.

*Decided (2026-12-18):* A, as recommended.

### D4. What the reply shows

- **A (recommended): the ten most telling changes, ranked, and a count of the rest.**
  First, changes to an object's user property (`QMetaProperty::isUser()`: `text`,
  `checked`, `value`, `currentIndex`) and to `text`, `title`, `count`, `current*`,
  `visible` and `enabled`; then objects created and destroyed, folded as `state_diff`
  folds them; then other values; last, size hints and geometry. Focus changes are left
  out: the reply already has `focusBefore` and `focusAfter`. "No changes" is said too:
  it's often the answer. Structured content gets `changes`, the same lines, up to 50.
- B: the first ten in tree order. Simpler, but in the Quick example the focus frame and
  `childrenRect` came before what mattered.
- C: everything, up to `state_diff`'s 200. Long replies on every input, most of them
  noise.

*Decided (2026-12-18):* A, as recommended.

### D5. Whether the agent can see the rest

- **A (recommended): keep the state before the input as a snapshot called `input`,**
  replaced by each input, outside the five that `state_snapshot` keeps. "(14 more:
  state_diff {"from": "input"})" then gives all of them, and later changes since the
  input too.
- B: don't keep it. The agent sees only the ten, and takes its own snapshot for more.

*Decided (2026-12-18):* A, as recommended.

### D6. Which tools

- **A (recommended): the input tools** (`input_click`, `input_drag`, `input_keys`,
  `input_move`, `input_scroll`, `input_text`) **and `object_invoke` and `object_set`.**
  `object_invoke {method: "trigger"}` is how the instructions say to run an action, so it
  is an input too. `input_scroll` keeps its "Scrolled:" line, and its scroll changes
  aren't repeated.
- B: the input tools only.

*Decided (2026-12-18):* A, as recommended.

## Design

Assuming the recommendations:

1. **Before the input** is delivered, the tool records the target window's objects and
   values with `takeSnapshot()`, unless it has more than 500 objects. For `object_invoke`
   and `object_set`, the window is the object's window; an object with no window (a
   model, a controller) compares the windows that are visible, if they have 500 objects
   between them, else nothing.
2. **After the settle time and the scrolling** (`finishWhenStill()`), it walks the same
   window again and diffs the two with `state_diff`'s code, skipping focus and the scroll
   positions `input_scroll` reports.
3. **The reply** gets a "Changed:" block of up to ten ranked lines, or "Nothing changed in
   the window.", with "(14 more: state_diff {"from": "input"})" when there are more; and a
   structured `changes` array of up to 50 lines, beside the existing fields.
4. **The snapshot `input`** is the state before the last input, kept apart from the five
   `state_snapshot` keeps.
5. **Objects of other threads** have no values in a snapshot (0059), so their changes
   aren't seen, as with `state_diff`.

## Alternatives considered

- **A whole-tree snapshot in a file, as Playwright does:** gives the agent everything,
  but Sonde's server and agent may not share a file system (containers, 0006), and the
  agent already asks for the tree when it needs it.
- **Watching for changes instead of comparing walks** (connecting to every notify
  signal): costs nothing between inputs and sees changes as they happen, but connecting
  to every property of every object in a window is a heavier change, and misses
  properties without a notify signal.

## Open questions

- Whether `sizeHint`-like derived values should be left out altogether rather than ranked
  last. The implementation can measure how often they push something useful out of the
  ten in the examples.

## Implementation notes

"Say what an input changed in its reply (0130)" (2026-12-18):

- **The ranking needed more than D4's lists.** In the Qt Quick example a click on a
  switch put `pressX`, `pressY` and the focus frame's `radius`, still animating, among
  the ten, and a QML `Switch` has no user property. So `checked` and `value` rank with
  the values people read, and sizes and positions are matched by name too: any
  property ending in `Width`, `Height`, `Rect`, `Rectangle`, `Radius`, `Point` or
  `Size`, plus `pressX`, `pressY` and `advance`. `Size` came from Windows CI, where the
  test form's `minimumSize` ranked above other values. Derived values such as `sizeHint` stay in, ranked
  last: in the examples they never pushed a telling change out of the ten, which
  answers the open question for now.
- **Windows that opened or closed come first,** as `+ window ... (opened)` and `- window
  ... (closed)` lines in the same list, before the ranked changes. A modal window the
  reply already names (0092) isn't repeated.
- **`object_invoke` and `object_set` wait 100 ms,** the input tools' default `settleMs`,
  before they compare: they have no `settleMs` argument. On an object of another thread
  they compare nothing, and their reply is as before: its window, if any, is on another
  thread, and the call answers from there (0059). For an object in no window the reply
  says "Nothing changed in the visible windows."
- **The snapshot `input` is one per process,** not one per server as `state_snapshot`'s
  five are: the input tools record it in Sonde::Gui, which doesn't see the server's
  store. With one server per application, as usual, nobody sees a difference.
- **`changes` is a count, not the lines (D4 changed, 2026-12-18).** A client is sent
  `$message` followed by the other structured fields as JSON (0040), so 50 lines in
  `changes` reached the model a second time after the ten in the text: D4's option C,
  which D4 rejected. Found rerunning the invisible-overlay walkthrough. The maintainer
  chose a count, as `state_diff`'s `changes` is; a script that wants the lines calls
  `state_diff {"from": "input"}`. `sonde` leaves the count out when the message has the
  change block (0106's rule, for a number), so its output is the text alone.
- **After "Scrolled:", the reply says "Nothing else changed",** not "Nothing changed",
  and a scroll bar's `sliderPosition` is skipped with its `value`, which "Scrolled:"
  gives. Found rerunning the scroll example in tools.md.
- **Each object's changes are in property-name order,** in `state_diff` too: they came
  in `QHash` order, which differs from run to run, so two runs of the walkthrough
  ordered the lines of one rank differently.
- **Every input reply now has structured content,** if only `changes`. One test checked
  that an input to an active window had none; it now checks that it has no
  `windowActive` field, which is what it meant.

"Fix what the 1.20.0 review found in input replies" (2026-12-18):

- **Another thread's root isn't read.** For an object in no visible window, object_set
  and object_invoke compare the visible roots, and asked each root whether it was
  visible from the main thread, a worker thread's roots included: a data race with that
  thread (design 0059). The release review found it; a root of another thread is now
  left out before it is asked.

## References

- Playwright: `packages/playwright-core/src/tools/backend/response.ts` (the snapshot and
  its changes), `utils.ts` (`waitForCompletion`), in `microsoft/playwright` (Apache-2.0)
- `src/core/statetools.cpp` (`takeSnapshot()`, `diffLines()`), `src/gui/inputtools.cpp`
  (`finishWhenStill()`, `scrollChanges()`)
- [wireshark.md](../field-tests/wireshark.md), [rough edges](../rough-edges.md)

"Read an input's changes before lending the activation back" (2026-12-31): an input to a
window in the background, which the keyboard tools make active inside Qt for the call
([0079](0079-activating-a-window-inside-qt.md)), read its "before" with the window active
and its "after" once the reply's summary had given that back. So the reply said
`isActiveWindow true -> false` in every object of the window. Found in tour run 15's
replies, and in runs 13 and 14's. The "after" is now read before the summary, with the
activation still lent, as the "before" was.
