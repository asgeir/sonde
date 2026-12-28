# 0171: The hand-over panel and the keyboard

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Keep the keyboard with the application after a hand-over press" (2026-12-28) |
| **Created** | 2026-12-28 |
| **Updated** | 2026-12-28 |
| **Updates** | [0048](0048-handing-control-between-user-and-agent.md) (the press activates the window), [0084](0084-a-take-back-button-out-of-the-way.md) (the panel's buttons) |
| **Related** | [0049](0049-show-me-recording-the-users-turn.md) (recording the user's turn), [0076](0076-the-tour-with-an-agent-as-the-user.md) (the tour run) |

## Summary

After the user presses "Hand to agent" in a Widgets application, the panel's keyboard focus
lands on "Take back", and the next space the user types takes control back. A press that
was queued while the application was frozen also activates the window, taking the keyboard
from the terminal the user had moved to. This document keeps the panel's buttons from
taking focus with a click, moves focus off a panel widget that a change hides, and
activates the window only while the application is already active.

## Motivation

**Tour run 12** (2026-12-28, `docs/field-tests/tour-runs.md`) lost chapter 9's freeze turn
to this. The user froze the application, clicked rows, pressed "Hand to agent", and
clicked the terminal; all of it queued. When the freeze ended:

1. the queued press handed control to the agent and called `requestActivate()`, so the
   tour window took the keyboard back from the terminal;
2. "Hand to agent" and "Hand back without it" were hidden, and Qt moved focus from the
   pressed button to the next one in the chain, "Take back";
3. the user's message to the agent began with a word and a space: the space pressed
   "Take back" (event #106, 0.6 s after the hand-back), and the rest went into the window.

Sonde then rightly refused the agent's `app_handover`, since the user had control again.

**Reproduced** in the tour container (Fusion style, Openbox), twice out of two from a fresh
panel: `app_handover {"to": "show"}`, a click on "Hand to agent", then `xdotool key space`
gives "The user took control back". After a take-back the same happens the other way:
"Take back" is hidden, focus moves on to the reply box, and typing goes there.

**Where it happens.** QWidget, when it hides the focus widget, calls
`focusNextPrevChild(true)` (`QWidgetPrivate::hide_helper`). A `QPushButton` takes the
style's `SH_Button_FocusPolicy`: `Qt::StrongFocus` in the common styles, so a click gives it
focus, and `Qt::TabFocus` in the macOS style, so it doesn't. On macOS a click on the panel
leaves focus where it was; Return in the reply box still hides the focused reply box and
moves focus to "Take back". The Qt Quick panel's buttons are `MouseArea`s, which take no
focus; its reply box is a `TextInput`, which can.

Goals:
- A press of the panel leaves the keyboard where the user would expect: on the
  application's own widget, not on a panel button they didn't choose.
- A press that is handled late doesn't take the keyboard from another application.
- The panel can still be used from the keyboard: Tab reaches its buttons, Return in the
  reply box presses "Hand to agent".

Non-goals: a press queued during a freeze still counts. The user meant it, and the
recording (0049) has what they showed.

## Prior art

### The MCP specification

Not applicable: the panel is a widget in the application's window, not part of the
protocol, as in 0084. Its events already go through the `handover` event source.

### Other prior art

- **Qt's focus on hide** (`QWidgetPrivate::hide_helper`, qtbase 6.8.3
  `src/widgets/kernel/qwidget.cpp`): moves focus to the next widget in the chain. *Used*: it
  is the cause, and the fix works with it by moving focus first.
- **`SH_Button_FocusPolicy`** (`QAbstractButtonPrivate::init()`, qtbase 6.8.3
  `src/widgets/widgets/qabstractbutton.cpp`): the macOS style makes buttons `TabFocus`.
  *Used*: the panel takes the macOS behaviour everywhere, for its own buttons only.
- **Toolbars and floating panels** (`QToolButton` in a `QToolBar` is `TabFocus` by default
  in Qt): controls beside the main content that don't take the keyboard from it. *Used* as
  the model.
- **`QWindow::requestActivate()`** and `QGuiApplication::applicationState()`: activation
  of a window is a request the platform may refuse (0079, 0142); the application's state
  says whether one of its windows has it. *Used* for D2.

## Decisions

### D1. Where the keyboard goes when the user presses the panel

- **A (recommended): the panel's buttons take focus only by Tab, and focus leaves a panel
  widget that a change hides.** All three buttons get `Qt::TabFocus`, so a click leaves
  focus on the application's widget, as on macOS. When a change hides the panel widget that
  has focus (Tab to a button, or Return in the reply box), the panel moves focus back to the
  widget that had it before the panel did, or clears the window's focus if that widget is
  gone. Keyboard users can still Tab to every button.
- B: `Qt::NoFocus` on the buttons. The smallest change, and enough for clicks, but the
  panel can no longer be used from the keyboard, and Return in the reply box still hands
  focus to "Take back".
- C: "Take back" ignores keyboard presses. It stops the take-back, but the keyboard still
  lands in the panel, and typing goes to the reply box or nowhere.

*Decided (2026-12-28):* A, as recommended.

### D2. Whether a press activates the window

- **A (recommended): only while the application is active.** The press calls
  `requestActivate()` only if `QGuiApplication::applicationState()` is
  `Qt::ApplicationActive`, as it is after a click handled at once. A press handled after the
  user moved to another application leaves the keyboard there. 0048's test that a press
  activates the window still holds.
- B: never. The platform has already activated the window on the click; but a press
  through `input_click` or a test's synthetic event leaves the window inactive, and the
  agent then works in a window without focus, which 0048 avoided.
- C: by the press's age: skip the activation if the press's event is more than 500 ms
  old. It needs the event's timestamp where the panel only has `clicked()`, and the Quick
  panel's `MouseArea` gives none.

*Decided (2026-12-28):* A, as recommended.

## Design

### 1. The Widgets panel (`src/widgets/handoverpanel.cpp`)

- `m_button`, `m_withoutButton` and `m_takeBack` get `setFocusPolicy(Qt::TabFocus)`.
- The panel remembers, in a `QPointer<QWidget>`, the window's focus widget whenever focus
  moves into the panel from outside it (`QApplication::focusChanged`).
- In `refresh()`, before it hides anything: if the focus widget is a child of the panel and
  is about to be hidden, focus goes to the remembered widget if it is still visible and
  enabled, else the window's focus is cleared. Then Qt's own move on hide doesn't happen,
  because the hidden widget no longer has focus.

### 2. The Qt Quick panel (`src/quick/handoverpanel.cpp`)

The buttons are `MouseArea`s and take no focus. The reply box's `TextInput`, when it has
active focus and the change hides it, gives focus back to the item that had it, the same
rule as in the Widgets panel. Whether Qt Quick already drops active focus from a hidden
item is checked in the tests, not assumed.

### 3. The activation (`HandoverState::handTo`)

```cpp
if (m_window && QGuiApplication::applicationState() == Qt::ApplicationActive)
    m_window->requestActivate();
```

### Tests

In `tests/gui/test_handover.cpp`, for both panels:

- After a click on "Hand to agent", a Space key leaves the agent in control, and focus is
  on the widget that had it before the click.
- After Return in the reply box, a Space key leaves the agent in control.
- After a take-back, typing doesn't go into the reply box.
- Tab still reaches "Take back", and Space then takes control back.
- A press while the application is inactive hands control to the agent and doesn't call
  `requestActivate()` (a test hook, as 0142's).

And through Sonde: the tour run's freeze turn, replayed in the tour container as in the
reproduction above, keeps the agent in control and the terminal active.

## Alternatives considered

- **Telling the user to wait for the freeze to end** (in `TOUR.md`): the trap is not the
  freeze's. A user who presses "Hand to agent" and starts typing a message in the window,
  as an agent acting as the user does, takes control back without a freeze.
- **A longer press guard** (0084's 500 ms): a guard against presses soon after a change.
  The space came 0.6 s after; any guard long enough would also swallow a deliberate
  "Take back".

## Implementation notes

Implemented in "Keep the keyboard with the application after a hand-over press"
(2026-12-28).

- **The test hook** for the application's state is
  `HandoverState::setApplicationStateForTests()`, beside `setPressGuard()`: the tests have
  no QPA private API to make the application inactive.
- **Qt Quick:** the reply box gives the focus back in its `onVisibleChanged`, after Qt has
  hidden it. That is late enough there: the Quick panel's buttons take no focus, so nothing
  in the panel catches a key in between.
- **D2 alone wasn't enough for a press queued during a freeze.** Replayed in the tour
  container, the window still took the keyboard back: the queued press is handled before
  the focus change that followed it, so the application still counts as active. The press
  now also skips `requestActivate()` when the window is already active, which a real click
  has made it; only a synthetic press, as from `input_click`, on an inactive window of an
  active application asks for it. After that, the replayed freeze turn left the terminal
  active, the agent in control and the row selected.
- **The tests** check each fix against the code before it: all three fail without it. The
  Widgets test failed with "a space took control back", as in tour run 12.

## References

- `src/widgets/handoverpanel.cpp`, `src/quick/handoverpanel.cpp`, `src/gui/handover.cpp`
- `tests/gui/test_handover.cpp`
- [Taking turns with the user](../guide/tools.md#taking-turns-with-the-user)
