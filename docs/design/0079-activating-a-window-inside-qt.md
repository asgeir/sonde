# 0079: Activating a window inside Qt only

| | |
|---|---|
| **Status** | Implemented |
| **Implemented in** | "Act from the background as in an active window, inside Qt only (0079) (#33)" (2026-12-08) |
| **Created** | 2026-12-08 |
| **Updated** | 2026-12-21 |
| **Related** | [0078](0078-acting-on-an-inactive-window.md) (acting on an inactive window; this design revisits its decision 2), [0047](0047-inactive-windows-stall-size-and-the-cli-over-a-socket.md) (the inactive-window note), [0048](0048-handing-control-between-user-and-agent.md) (taking turns), [0076](0076-the-tour-with-an-agent-as-the-user.md) (the tour run), [0141](0141-a-drag-from-the-background.md) (a drag from the background; revisits decision 1) |

## Summary

When an agent drives an application, the person types to the agent in
another window, so the application is in the background. Qt then matches no
shortcuts and gives no widget focus. Design 0078 stopped Sonde taking the
keyboard from the person, and has the agent ask the person to click the
window. The tour's fourth run showed that this doesn't work: each answer
the person types makes the window inactive again.

This design proposes that the keyboard tools make the window active
**inside Qt only**, for the length of the call, when the application is in
the background. Qt then behaves as for an active window: shortcuts fire,
and keys go to the focus widget. The platform is not told, so the keyboard
stays with the person.

## Motivation

**Tour run 4** (2026-12-08, [tour-runs.md](../field-tests/tour-runs.md)) was
the first run with 0078:
- Sonde never took the keyboard from the terminal.
- The guide asked the user to click the window, and the user did. Each
  answer they then typed in the terminal made the window inactive again.
  `window_list` said `active: false` from start to finish.
- `Ctrl+N` in chapter 2 and `Del` in chapter 6 didn't fire. The user then
  pressed `Ctrl+N` in the window, saw it work, and concluded the guide was
  wrong.
- Both agents named it the costliest problem of the tour. The guide asked
  for a way to activate the window.

A person at a desktop doesn't meet this, because typing into an application
means clicking it first. An agent and a person share one desktop and one
keyboard, so the agent's input always arrives in the background.

**What Qt offers.** `QWindowSystemInterface::handleFocusWindowChanged()`
is how a platform plugin tells Qt which window is active. Called by
Sonde, it changes what Qt thinks, and nothing else. A probe on 2026-12-08
made a widgets window active this way, while another application had the
keyboard, then pressed `Ctrl+J` and typed `x`, then gave the focus back.

| | macOS (Cocoa) | X11 (xcb, Openbox) |
|---|---|---|
| The action's `Ctrl+J` shortcut fired | yes | yes |
| `x` reached the focus widget | yes | yes |
| The other application kept the keyboard | yes | yes |
| `applicationStateChanged` | none | Active, then Inactive, on each call |
| `focusWindowChanged` | twice a call | twice a call |
| The focus widget's `editingFinished` when the focus went | once | once |
| The platform corrected Qt afterwards | no | no |

Offscreen, a window is always active, so nothing changes there.

## The MCP specification

Checked, as in 0078 and from the survey of 2026-12
([docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md)):
- **Elicitation** could ask the person to click the window. Run 4 shows a
  click doesn't last, so it wouldn't help, and Sonde makes no requests to
  the client (0073).
- Nothing in the specification, its extensions, or the SEPs in progress
  addresses the state of the server's own user interface. This is inside
  the application.

## Design

### 1. When

The keyboard tools (`input_keys`, `input_text`) do this when the target
window isn't active and the application is in the background (no focus
window, or not `Qt::ApplicationActive`, as in 0078). When another of the
application's own windows is active, they activate the target as now: that
is a click in the application, and the platform allows it.

### 2. For how long

For one call:
1. Sonde makes the window active inside Qt.
2. It sends the keys, as now (`qt_handleKeyEvent`).
3. It waits for the application to settle, as now.
4. It gives the focus back: Qt's focus window is set to none again,
   which is what the platform last said.

Between calls, Qt and the platform agree again. If the person clicks the
window during the call, the platform's own focus change comes after
Sonde's and wins.

### 3. How Sonde calls it

`handleFocusWindowChanged` is in Qt's platform interface, whose header comes
with `Qt6::GuiPrivate`. Sonde doesn't use the private modules: many Linux
distributions package their headers separately, and the `sonde-dev` image
doesn't have them.

Its instantiation for synchronous delivery is exported from QtGui, as
`qt_handleKeyEvent` is. Sonde looks it up at run time by its symbol name,
like a plugin's entry point, in `src/gui/`:
- On Linux and macOS, by its Itanium name. On Windows, by its MSVC name,
  checked when it is implemented.
- **Not found** (a Qt that renamed it, or a platform that hides it): the
  tools behave as 0078 says. They send the keys to the inactive window and
  report a missed shortcut. Sonde still starts and still links.
- The lookup is done once, and `app_info` says whether it was found.

The probe declared the function in its own source instead, and linked. Sonde
doesn't do that, because a missing symbol would then stop the application
starting.

### 4. What the reply says

The reply says once per session (as 0078 does) what Sonde did, and what
the application saw:

> Note: the application is in the background, so Sonde made @0x...
> QWidgetWindow "Sonde tour" active inside Qt for this call: shortcuts and
> focus work as in an active window, and the keyboard stayed with the
> other application. The application saw its window gain and lose focus.

After that, a short "(Active inside Qt for this call.)" line. The structured
content has `windowActive: false` and `activatedInQt: true`.

0078's full inactive-window note remains for the mouse tools, and for the
keyboard tools when the lookup failed.

### 5. Guides and the tour

- **[tools.md](../guide/tools.md)**, "When the window isn't active":
  rewritten. The keyboard tools activate inside Qt; the table above, with
  what the application sees on each platform; the mouse tools unchanged.
- **`TOUR.md`:** the line asking the user to click the window goes.
  Chapter 2's `Ctrl+N` works again.
- **0078** gets a line under its decision 2 pointing here.
- **The changelog**, in "Changed".

### Tests

- **Unit tests,** offscreen, with the application made inactive as in
  0078's tests:
  - `input_keys` with a shortcut fires it, and the window is inactive
    again after the call.
  - `input_text` reaches the focus widget.
  - The note, then the short line.
  - With the lookup made to fail (a test hook), the 0078 behaviour.
- **The tour run** (0076): chapter 2's `Ctrl+N` adds the item. The terminal
  check still finds no tool taking the keyboard.
- **By hand,** on macOS and on X11, as the probe did.

## Decisions

Each with a recommendation first. All five recommendations were accepted on 2026-12-08.

### 1. Activate inside Qt

Revisited after a drag in Dolphin found the need: design
[0141](0141-a-drag-from-the-background.md) makes `input_drag` activate inside Qt too.

- **Recommended: yes, for the keyboard tools,** when the application is in
  the background. It is what run 4 needed, it works on both platforms
  probed, and it takes nothing from the person.
- *Keep 0078 as it is:* the agent asks for a click that doesn't last.
- *For the mouse tools too:* a person's click activates the window. But
  pointer events already behave as for a person, except a Qt Quick item
  taking focus on a click. Left out until a run finds a need.

### 2. For how long

- **Recommended: one call.** Qt and the platform agree between calls, and
  nothing outlives the call.
- *Until the agent's turn ends,* or a few seconds without a call: fewer
  focus changes (one `editingFinished` for several calls). But Sonde can't
  tell when a turn ends, and meanwhile Qt would think a window active that
  the platform doesn't: the caret would blink in a background window.
- *Until the platform says otherwise:* the platform has already said the
  window is inactive, so it won't say it again. Qt would believe it was
  active until the person next switched windows.

### 3. How to reach the function

- **Recommended: look it up at run time,** with 0078's behaviour as the
  fallback. No private headers, no new package dependency, and a Qt that
  changes it costs a feature, not a start-up.
- *`Qt6::GuiPrivate`:* the header and type checking, but every build of
  Sonde would need Qt's private headers, and its CMake package would ask
  for them.
- *Declare it in Sonde's source and link,* as the probe did: no headers,
  but a missing symbol stops the application starting.

### 4. On by default

- **Recommended: on,** with `SONDE_ACTIVATE_INSIDE_QT=0` to turn it off for
  an application that misbehaves when its window gains and loses focus.
  The reply says what happened, so an agent can tell why.
- *Off unless turned on:* few would know to, and the tour's agents would
  hit run 4's problem.
- *On, with no switch:* simpler, but an application that does work on a
  focus change (saving, validating, pausing on X11) has no way out.

### 5. The application state on X11

On xcb, Qt derives the application's state from the focus window, so each
call makes the application Active and then Inactive.

- **Recommended: accept it, and say so** in tools.md's table. It is what
  the application would see if the person clicked it and went back.
- *Hold the state at Inactive* with `handleApplicationStateChanged`: a
  second private call, and Qt would then report an active window in an
  inactive application, which nothing in Qt expects.

## Alternatives considered

- **A `window_activate` tool** that activates the window inside Qt until the
  agent says otherwise. It costs a tool in the list (0047), and the agent
  would have to know to call it. The note already tells it what happened.
- **Matching shortcuts ourselves** (`QShortcutMap` is private): it covers
  shortcuts but not focus, and it duplicates Qt's matching rules.
- **`QApplication::setActiveWindow()`:** public, but deprecated since Qt 6.5,
  and for widgets only.

## Implementation notes

Implemented on 2026-12-08, in `src/gui/inputtools.cpp` and `keyboardtools.cpp`.

- **The lookup** is `dlsym(RTLD_DEFAULT, ...)` with the Itanium name on Linux and macOS,
  and `GetProcAddress` with the MSVC x64 name on Windows. The Windows name is unchecked:
  if it is wrong, the lookup fails and the tools act as 0078 says. A Qt built in a
  namespace (`QT_NAMESPACE`) has other names, with the same result.
- **`InsideQtActivation`** makes the window active when made, and gives the focus back
  when the reply's text has been made (`release()`), or when the call ends without one.
  It gives it back only if the window is still Qt's focus window: if the person clicked
  another window meanwhile, the platform's change stands. If they clicked this one, Sonde
  can't tell, and Qt is left inactive until the next platform change.
- **The setting** is read on each call, so the unit test turns it off with
  `SONDE_ACTIVATE_INSIDE_QT=0` for 0078's behaviour.
- **Qt Quick:** a test types into a `TextInput` and fires a `Shortcut` from the
  background, offscreen, which answers that open question.

## Open questions

- **Windows and Wayland:** what each does, to probe when it is implemented.
  The tools.md table gets their rows.
- **A modal dialog** open in the background: the call should activate the
  dialog, not the window behind it, as a click would.

## References

- [docs/field-tests/tour-runs.md](../field-tests/tour-runs.md), run 4.
- `QWindowSystemInterface` in Qt's `qpa/qwindowsysteminterface.h`, and the
  exported `qt_handleKeyEvent` that `src/gui/keyboardtools.cpp` uses.
