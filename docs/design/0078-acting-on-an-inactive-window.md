# 0078: Acting on an inactive window

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Act on an inactive window without taking the keyboard (0078)" (2026-12-08) |
| **Created** | 2026-12-08 |
| **Updated** | 2026-12-13 |
| **Updated by** | [0099](0099-what-input-did.md) (the inactive-window note) |
| **Related** | [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) (the inactive-window note), [0048](0048-handing-control-between-user-and-agent.md) (taking turns), [0053](0053-focus-and-hover.md) (focus), [0076](0076-the-tour-with-an-agent-as-the-user.md) (the tour run) |

## Summary

When a person works with an agent, they type to it in a terminal, so the
application's window is usually not active while the agent drives it. What
Sonde does then depends on the platform, and its replies say too little.

On X11 the keyboard tools take the keyboard from the person's terminal. On
macOS the activation they ask for is refused, so shortcuts don't fire.

This design proposes four changes:
- Sonde never activates a window across applications. It activates one only
  when the application is already in front.
- When input goes to an inactive window, the reply says what it changed:
  whether a shortcut didn't fire, which widget the keys went to, and how to
  get the window active.
- Saying it costs less after the first time.
- The guides, and the tour, say how to work with an inactive window.

## Motivation

**The trial run of the tour** on macOS (2026-12-08) hit this theme in
several of its findings:
- `Ctrl+N` didn't add an item;
- "Focus: none" in every reply;
- a real freeze was reported as one that "may not be real".

The application was in the background because the maintainer was typing in
the terminal. The triage of the run traced all three to activation.

**The tour runs with an agent as the user** (0076, on X11 with Openbox)
showed the other side. In run 1:
- `input_text`, `input_keys` and the next few calls all reported the window
  active, and `Ctrl+N` fired as a shortcut. The keyboard tools' activation
  request had succeeded, and the window manager had moved the keyboard from
  the terminal to the application.
- After the user's next answer, every click again reported the window
  inactive (23 input calls, 12 of them to an inactive window).

A person typing their next message at that moment would have typed it into
the application. Run 3's trace is lost from chapter 10: the trace file starts
afresh when the application starts again.

**What an inactive window changes**, as Sonde sends input (inside Qt, through
the functions QtTest uses):
- **Keys** go to the window's focus widget as usual in Qt Widgets. In Qt
  Quick they reach the focus item only while the window is active (the
  reason the keyboard tools ask for activation at all).
- **Shortcuts** whose context is the window, its widget, or the application
  don't match without an active window. The key goes to the focus widget as
  a plain key instead. `Ctrl+N` on the tour's window does nothing, or types
  into a field.
- **Focus:** `QApplication::focusWidget()` is null, so Sonde's focus summary
  says "Focus: none", though the window still has a focus widget.
- **Clicks, moves, drags and scrolls** arrive as usual (0047). A click
  doesn't activate the window, though a person's click would.
- **The stall level** is a separate item, decided in its own short design.

**What the platform does with an activation request** (`QWindow::requestActivate()`
from a background application):
- **X11:** it depends on the window manager. Openbox grants it, and others'
  focus-stealing prevention may not.
- **Wayland:** the compositor needs an activation token, which a background
  application doesn't have.
- **macOS:** the trial run's `Ctrl+N` shows it was refused.
- **Windows:** the foreground lock usually turns it into a flashing taskbar
  button.

Only the X11 and macOS cases have been seen; the Wayland and Windows cases
are to be checked in the implementation.

So today the same call takes the person's keyboard on one desktop and fails
silently on another.

**Goals:**
- Sonde never takes the keyboard from the person, on any platform.
- An agent knows from the reply when an inactive window changed what its
  input did, and what to do about it.
- The note costs little when nothing depended on activation.

**Non-goals:**
- Making the platform activate the application. That is the person's
  choice, made with a click.
- The stall level (its own design).
- Graphics View focus (0047's non-goal still).

## The MCP specification

Checked, from the survey of 2026-12 ([docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)):
- **Elicitation** (`elicitation/create`, a server asking the person
  through the client): it could ask "click the application's window once".
  But the agent can ask in its own words, in the conversation the person is
  already reading. Elicitation is a request from the server to the client,
  and Sonde makes none: 0073 left multi round-trip requests out. Not every
  client shows it either. Not used; the reply tells the agent instead.
- Nothing else in MCP addresses the state of the server's own user
  interface.

## Design

### 1. No activation across applications

The keyboard tools (`input_keys`, `input_text`) ask for activation only when
the application is already active (`QGuiApplication::applicationState()`
is `Qt::ApplicationActive`). That is, they activate only to move between the
application's own windows, as a click in the application would. When the
application is in the background, they send the keys at once, without the
wait of up to 500 ms, and the reply says so (2).

The hand-over's "Hand to agent" button keeps activating the window: it is a
click by the person, in the window (0048).

### 2. What the reply says

When the input went to an inactive window, the note says what that changed
in this call, most specific first:
- **A shortcut that didn't fire.** For `input_keys`: when a key combination
  is the shortcut of an action Sonde can list (as `action_list` does), and
  no shortcut delivery was recorded for it:

  > Ctrl+N is the shortcut of QAction#addAction, but it didn't fire: shortcuts
  > need an active window, and the application is in the background. The key
  > went to QLineEdit#nameEdit.
- **Where the keys went.** For the keyboard tools: the window's focus
  widget, by name, instead of "Focus: none":

  > Focus: none while the window is inactive; its keys go to QLineEdit#nameEdit.
- **How to make it active:** once per note:

  > To act as with an active window, ask the user to click the window once, or
  > hand it over with app_handover.
- **For the mouse tools**, the note as now, shorter (3).

The structured content keeps `windowActive: false`, and adds
`missedShortcut: {"keys": "Ctrl+N", "action": "QAction#addAction"}` when
there is one.

### 3. Saying it once

Both tour runs' guides called the note noise after the first time. So:
- The **full note** comes on the first input to an inactive window in a
  session. It comes again whenever activation changed what happened (a
  missed shortcut, keys to a focus widget other than the one the agent
  named), and the first time after the window was active again.
- **Otherwise,** the reply gets a short line, "(window inactive)", and
  `windowActive: false`.

### 4. Guides and the tour

- **[for-agents.md](../guide/for-agents.md)**, a short section, "When the
  window isn't active": what changes, and that the person activates it with a
  click (ask, or `app_handover`).
- **[tools.md](../guide/tools.md):** the inactive-window paragraph rewritten,
  with the table of what each platform does.
- **`TOUR.md`:** at the start, the guide asks the user to click the tour's
  window once if they want the keyboard chapters to behave as for a person.
  Chapter 2's `Ctrl+N` says what the reply shows when the window is
  inactive.
- **The changelog.** The change to the keyboard tools is a change of
  behaviour, in "Changed", with the reason.

### Tests

- **Unit tests,** offscreen:
  - The application made inactive, with a QPA call in the test only (tests
    may use Qt's private API): `input_keys` doesn't call `requestActivate()`,
    doesn't wait, and reports the missed shortcut and the focus widget.
  - Another of the application's windows active: `input_keys` still
    activates the target, as now.
  - The full note, then the short one, then the full one again after a missed
    shortcut.
- **The tour run** (0076): an objective check in `report.py` that the
  terminal is still the active X window after each of the guide's turns
  (`xdotool getactivewindow`). It fails today.

## Decisions

Each with a recommendation first. All five recommendations were accepted on 2026-12-08.

### 1. Activation across applications

- **Recommended: never.** Activate only between the application's own
  windows. The person activates the application with a click. It is the
  same on every platform, and never takes the keyboard.
- *As now, leave it to the platform:* shortcuts work on X11 and offscreen,
  but the keyboard is taken from the person there, and the call fails
  silently elsewhere.
- *For every input tool, mouse included:* closest to a person, who clicks
  first; the most disruptive, and still refused on macOS and Wayland.

### 2. Activation inside Qt only

Revisited after the tour's fourth run: design
[0079](0079-activating-a-window-inside-qt.md) makes the keyboard tools
activate inside Qt, for one call.

Qt can be told a window is active without the platform:
`QWindowSystemInterface::handleFocusWindowChanged()`, part of Qt's platform
interface (QPA).

- **Recommended: not now.** Its header comes only through
  `Qt6::GuiPrivate`, which Sonde doesn't use. The QPA has no compatibility
  promise between minor versions (`qt_handleKeyEvent`, which Sonde does use,
  is held stable by QtTest depending on it). And the application would see
  focus come and go with every call: `editingFinished` on every
  `input_text`, `applicationStateChanged` for an application that pauses in
  the background. Qt and the platform would also disagree about which window
  is active until the person next switches.
- *Yes, for the duration of each input call:* shortcuts and Quick focus
  would work everywhere without taking the keyboard. Worth a design of its
  own if (1) and (3) leave agents stuck. It would come with the private
  module's build and packaging cost, and a check in each Qt release.
- *Yes, as an opt-in* (an environment variable): the same cost in the
  build, for a few.

### 3. Missed shortcuts

- **Recommended: report them,** from the actions Sonde can list, when no
  shortcut delivery was recorded. It names the action, and the reply already
  has the delivery report it compares with.
- *Trigger the action on the agent's behalf:* does what the agent meant,
  but a person pressing the keys in an inactive window gets nothing, and
  `object_invoke {"method": "trigger"}` already does it on purpose.
- *Only a general sentence* ("shortcuts need an active window"): cheaper,
  but the agent has to work out whether its keys were one.

### 4. The note's cost

- **Recommended: full once, then short,** again whenever it mattered (3
  above).
- *Full every time,* as now: what both tour runs' guides called noise.
- *Only `windowActive: false`*, no text: cheapest, but Claude Code shows the
  model the structured content, and a bare flag doesn't say what to do.

### 5. Asking the person

- **Recommended: the agent asks,** in its own words, told how by the note
  and for-agents.md. The hand-over's button already activates the window.
- *MCP elicitation:* Sonde makes no requests to the client (0073 left multi
  round-trip requests out), and not every client shows it.
- *A panel in the window,* like the hand-over's, saying "click to let the
  agent type": visible to the person, but it appears in the window
  unbidden, and its click is the same click the agent can ask for.

## Alternatives considered

- **A `window_activate` tool.** Rejected in 0047 for its cost in the tool
  list. It would also do what decision 1 says not to: take the keyboard.
- **Deliver shortcuts to inactive windows by matching them ourselves**
  (`QShortcutMap` is private). It is decision 3's second option, done the
  hard way.

## Implementation notes

Implemented on 2026-12-08.

- **"In the background"** is `QGuiApplication::focusWindow()` being null, or the
  application state not `Qt::ApplicationActive`. On the offscreen platform the state stays
  Active with no focus window, so the state alone would miss it. That answers the second
  open question: the unit tests make the application inactive by activating another of its
  windows and deleting it, with no QPA call.
- **The keyboard tools** still activate the target when another of the application's own
  windows is active (`whenActive` in `keyboardtools.cpp`); only activation from the
  background is gone.
- **The note** is built by `Input::inactiveNote`, which returns an `Inactive` (the text and
  the structured fields) that `finishAfterSettle` appends. The sessions already told are a
  set capped at 1000; a session leaves it when it acts on an active window, so the full note
  comes again after the window was active. A missed shortcut always gets the full note.
- **The short line** is "(Window inactive.)".
- **The missed shortcut** is found by `Input::actionWithShortcut` in `actiontools.cpp`:
  enabled `QAction`s and Quick `Action`s, not menu entries, preferring one in the target
  window. `DeliveryRecorder` records a `QEvent::Shortcut`, so a shortcut that did fire is
  never reported.
- **Focus:** `focusSummary(window)` says when the window is inactive that there is no focus
  chain, and which object its keys go to.

## Open questions

- **Wayland and Windows:** what `requestActivate()` does from the
  background, to confirm in the implementation; the guide's table says what
  was seen.
- **"Application active" on offscreen:** whether the offscreen platform ever
  reports the application inactive. If not, the unit tests need the QPA call
  to make it so.
- **The trace file** starts afresh when the application starts again
  (`SONDE_TRACE`), which lost run 3's first nine chapters. That is a fix of
  its own, not part of this design.

## References

- The tour's trial run and its triage (private, 2026-12-08).
- [docs/field-tests/tour-runs.md](../field-tests/tour-runs.md): the runs on
  X11.
- `src/gui/keyboardtools.cpp` (`whenActive`), `src/gui/inputtools.cpp`
  (`inactiveNote`, `focusSummary`).
