# 0013: Models, waiting, state diffs, QML evaluation and layout

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-29 (after the fact) |
| **Updated** | 2026-11-29 |
| **Implemented in** | "Add model, wait, snapshot, QML eval and layout tools, and stall events" (2026-11-29); fixes in "Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29) and "Update the notes for the new tools and the review fixes" (2026-11-29) |
| **Updates** | [0003](0003-object-tree.md), [0004](0004-gui-integrations-and-input.md), [0005](0005-events.md) |
| **Updated by** | [0017](0017-overflow-search.md), [0130](0130-what-an-input-changed.md) (a diff in every input reply) |
| **Related** | [0011](0011-qml-windows.md), [0015](0015-threaded-transport.md) (the stall source stays independent of it) |

## Summary

A group of tools chosen in one review of "what is still missing", ranked by
how often an agent would hit the gap:

| Tool | Answers |
|------|---------|
| `model_read`, `model_locate` | What's in a table, list, tree or combo box, and where is a row on screen? |
| `state_wait` | Has the application reached a state? (Without sleeping.) |
| `state_snapshot`, `state_diff` | What did an action change? |
| `qml_eval` | What is the state that lives in QML? |
| `layout_explain` | Why is it that size, cut off, or covered? |
| the `stalls` source | Did the UI freeze, and for how long? |
| `SONDE_NON_NATIVE_DIALOGS=1` | Lets the tools drive file and colour dialogs |

The network-request event source in the same review was rejected (see
below).

## Motivation

- **Models** were the biggest blind spot. Most data in desktop applications
  lives in item models, and neither a view's model (it isn't a property) nor
  its items (they aren't QObjects) were reachable. The only way to "read" a
  table was a screenshot.
- **Waiting** for state was done by sleeping and polling, which is slow and
  flaky.
- **"What changed?"** meant comparing two dumps by eye.
- **QML applications** keep state in ids and JavaScript, which
  `object_inspect` can't see.
- **Layout bugs** (too small, cut off, overlapped) are a common class of UI
  bug, and the facts behind them weren't collected anywhere.

## Design

- **New `GuiIntegration` hooks**, each implemented for Widgets and Quick:
  - `model(view)`;
  - `cellGeometry(view, index, scroll)`;
  - `layoutInfo(object)`.
- **`model_read`:**
  - Rows are paged (50 by default, 500 at most), or chosen with `find`.
  - `parent` paths walk into trees.
  - Each cell gives its display text, plus the model's own roles (those at
    `Qt::UserRole` and above, as QML models use); `roles` chooses others.
- **`model_locate`** scrolls the cell into view, then returns its rectangle
  and centre in window coordinates.
- **`state_wait`:** a property value (equals, not equals, contains, or simply
  true), or an object appearing (`exists`) or going (`gone`).
  - It checks every 50 ms, and looks the object up again each time.
  - A timeout is a result, not an error.
- **`state_snapshot` and `state_diff`:** every readable property of every
  object in the tree.
  - At most 2000 objects by default, 10 000 with `maxObjects`.
  - The server keeps five snapshots.
  - The diff lists new objects (`+`), destroyed ones (`-`) and changed
    values (`~`). An object is matched by address *and* class, so a new
    object at a freed address isn't taken for the old one.
- **`qml_eval`:** a `QQmlExpression` evaluated in the object's own QML
  context. A watchdog thread calls `QJSEngine::setInterrupted()` after a
  time limit (2 s by default), so a runaway loop can't freeze the
  application.
- **`object_inspect`** shows the QML file and id of QML objects, through a
  new `ObjectTree::addInspectProvider()`.
- **`layout_explain`:** findings first, then the data.
  - Widgets: size hints, minimum and maximum sizes, policy, the layout
    it's in and its own layout, visible region, siblings above it.
  - Quick: implicit size, anchors, `z`, opacity, the clipping ancestor,
    items above it.
- **`StallEventSource`:** a 100 ms timer that measures how late it fires,
  and reports a block once the thread is back.
- **Non-native dialogs:** an opt-in variable that sets
  `Qt::AA_DontUseNativeDialogs`.

## Alternatives considered

- **A network-request event source,** finding `QNetworkAccessManager`s in the
  tree and logging their requests: rejected. Many applications keep theirs
  in service objects outside the tree, so it would miss requests silently.
  `signal_watch` on a manager's `finished` covers the cases it could find.
- **Rendering the cell's text from a screenshot (OCR):** imprecise, and
  model data is more than its text.
- **Diffing on the client:** two full dumps per step cost far more tokens
  than a diff.

## Implementation notes

- **The tests found** that TableView applies `positionViewAtIndex` only at
  its next polish, so `forceLayout()` is called afterwards.
- **"Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29)**, from the review:
  - TableView's "Contain" is 0x2000. The value 4, which is right for
    ListView, is `AlignHCenter` for TableView, so off-screen rows were
    never scrolled to.
  - `state_diff` against "now" used a higher object limit than the
    snapshot, so in big applications thousands of objects looked new.
  - Stalls while the application is in the background are marked as such,
    since macOS App Nap delays background timers on purpose.
- **"Update the notes for the new tools and the review fixes" (2026-11-29):** `model_read`'s error message claimed that QML `ListModel`s
  can't be read. They can: they are `QAbstractItemModel`s. Only JavaScript
  arrays, numbers and lists of QObjects can't.
- **Complexity:** a few functions were split to stay under clang-tidy's
  cognitive-complexity limit (`rolesFor`, `stateDiff`).

## References

- `src/gui/modeltools.cpp`, `src/core/statetools.cpp`,
  `src/quick/qmltools.cpp`, `src/core/stalleventsource.cpp`,
  `src/gui/windowtools.cpp` (`layout_explain`), `src/widgets/`, `src/quick/`
- [using.md, "Which tool answers my question?"](../guide/tools.md#which-tool-answers-my-question)
- `tests/gui/test_models.cpp`, `test_layout.cpp`, `tests/core/test_state.cpp`,
  `test_stalls.cpp`
