# 0008: Input delivery reports

| | |
|---|---|
| **Status** | Implemented |
| **Created** | 2026-11-29 (after the fact) |
| **Updated** | 2026-12-25 |
| **Implemented in** | "Add input-delivery reports, signal_watch, qtmcp-run and bridge --reconnect" (2026-11-29); a wording fix in "Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29) |
| **Updates** | [0004](0004-gui-integrations-and-input.md) |
| **Updated by** | [0099](0099-what-input-did.md) (the delivery report), [0154](0154-which-action-a-shortcut-triggers.md) (an ambiguous shortcut) |

## Summary

The input tools say which objects actually *received* each press, wheel
turn, key press or shortcut, in the order Qt offered the event to them:

```
press: @0x... QLabel#toast -> @0x... QWidget -> @0x... QMainWindow#orderWindow
Note: the press did not reach @0x... QPushButton#placeOrder or anything inside it
```

## Motivation

Before this, `input_click` reported what was *under* the pointer, from a
hit-test. That is a prediction, not where the event went. Bugs where input
goes to the wrong object are common, hard to see, and easy to describe
wrongly:
- overlays and transparent widgets;
- disabled widgets passing the event to their parent;
- event filters;
- popups.

Feedback on Sonde ranked "better identification of the widget receiving an
input event" among the most valuable small additions.

## Design

- **`DeliveryRecorder`:** while a tool injects events, it is installed as an
  *application event filter*. Those see every event `notify()` delivers,
  including each step of Qt Widgets' propagation to parents, and each item
  Qt Quick offers an event to.
- **Chains:** the tools call `mark()` before each injected event, which
  starts a new chain. Windows are left out, because every event reaches its
  `QWindow` first.
- **Only primary events** are recorded: presses, double clicks, wheel events,
  key presses and `QEvent::Shortcut`. Moves and releases would be noise.
- **Receivers are described when the event arrives,** with
  `describeBrief()`. So a receiver that deletes itself is reported
  correctly, and nothing is dereferenced later. Whether a receiver is
  inside the targeted object is decided at the same moment, following Qt
  Quick's visual parents where there are some.
- **The note** appears when the tool targeted an object, and the first chain
  never reached it or anything inside it.
- **Limits:** 256 deliveries per tool call. Recorders nest, because a handler
  may run a modal `exec()`.

## Alternatives considered

- **An event filter on the target only:** it would miss the case that
  matters, an event going *elsewhere*.
- **Overriding `QApplication::notify()`:** a library can't, because the
  application owns it.

## Implementation notes

- **`describe()` includes an object's text,** so key presses into a line edit
  made every chain different ("abc", "ab", ...) and nothing merged.
  `describeBrief()` (id, class, name) was added for this.
- **Modifier-only key presses** (the Ctrl of Ctrl+K) produced a confusing
  chain of their own. They are left out.
- **"Fix review findings: stale pids, TableView scrolling, diff limits, threads" (2026-11-29):** the note said "the press" even for `input_scroll`. It now names
  the event.

## References

- `src/gui/inputtools.cpp` (`DeliveryRecorder`)
- [using.md, "Where did the input go?"](../guide/tools.md#where-did-the-input-go)
- `tests/gui/test_input.cpp`, `test_quick.cpp`
