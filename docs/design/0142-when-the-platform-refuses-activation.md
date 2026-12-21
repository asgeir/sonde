# 0142: When the platform refuses to activate a window

| | |
|---|---|
| **Status** | Withdrawn |
| **Created** | 2026-12-21 |
| **Updated** | 2026-12-21 |
| **Related** | [0079](0079-activating-a-window-inside-qt.md) (activating a window inside Qt), [0141](0141-a-drag-from-the-background.md) (a drag from the background), [0078](0078-acting-on-an-inactive-window.md) (an inactive window), [0143](0143-a-window-whose-dialog-has-the-focus.md) (the cause found instead) |

## Withdrawn

*Withdrawn (2026-12-21):* the refusal this design answers didn't happen. Checking its
implementation in Dolphin showed that the platform was never asked: the second window
was a transient child of the main window (`ui_open` gives its windows the application's
window as transient parent), and `QWindow::isActive()` is true for a window whose
transient child has the focus, so `whenActive()` went on at once. With a second window
that had no transient parent, Openbox granted the activation. The implementation was
dropped before it was committed. Design
[0143](0143-a-window-whose-dialog-has-the-focus.md) addresses the cause.

## Summary

When another of the application's own windows has the focus, the keyboard tools and
`input_drag` ask the platform to activate their target window, and wait up to 500 ms
for it. A window manager may refuse. The keys then go to an inactive window, where
shortcuts don't match, and a drag in a KDE file view starts nothing.

This design proposes that when the wait ends with the window still inactive, Sonde
makes it active inside Qt for the call, as it does from the background (0079), and then
gives Qt's focus back to the window that had it.

## Motivation

**Dolphin on X11 under Openbox** (2026-12-21, in the KDE container):
1. Sonde's `ui_open` opened a second window in Dolphin with `acceptFocus: true`.
2. A click on it, sent with xdotool through the window manager, gave it the focus.
   Openbox's active window and Qt's focus window were both that window.
3. `input_drag` in Dolphin's main window asked the platform to activate it. Openbox did
   nothing. After 500 ms the drag ran in the inactive main window: ten QDrags with no
   source, all ignored by Qt.

The same check during 0141 used a window that `ui_open` had opened without
`acceptFocus`, focused with `xdotool windowfocus`, which goes around the window
manager. This check removes both doubts: the focus was given as a person gives it.

**Why the platform refuses** isn't established. Qt's xcb plugin sends a
`_NET_ACTIVE_WINDOW` request, and a window manager that prevents focus stealing
compares the time in it with the user's last input; this is probably what Openbox did.
Elsewhere:
- **Wayland** compositors grant activation only with a token tied to recent user input.
  0078 expected background requests to be refused there; a request from within the
  application may be refused for the same reason.
- **macOS and Windows** let an active application activate its own windows. No refusal
  is expected there, so they should see no change.

**Who meets it.** Any application with a second top-level window: a tool window, a
detached panel, a dialog that isn't modal, Sonde's own `ui_open` windows. The person
clicked one of them last; the agent then drives another.

### Goals

- Keys and drags work in a window whose activation the platform refused, as they do
  from the background.
- What the application believes afterwards matches what the platform says: the window
  that had the focus has it again.

### Non-goals

- Making the platform grant the request, such as by sending a newer time. Qt chooses
  what it sends, and a window manager that grants it would take the focus for longer
  than the call.

## Prior art

### The MCP specification

- 0079 and 0141 checked the specification, its extensions and the SEPs for anything
  about the state of the server's own user interface, and found nothing. The survey of
  2026-12-08 ([docs/research/mcp-seps-2026-12.md](../research/mcp-seps-2026-12.md))
  lists nothing since that would apply.

*Nothing to use.* This happens inside the application.

### Elsewhere

- **0079's activation inside Qt**, `QWindowSystemInterface::handleFocusWindowChanged`
  found at run time. *Used*, with the window to give the focus back to as a new part.
- **Qt's own tests** activate a window and wait for it with
  `QTest::qWaitForWindowActive()`, which returns false when the window manager refuses,
  and the test fails. *Not suitable:* Sonde can't fail where a person
  would succeed.

## Design

### 1. When

In `whenActive()` (`src/gui/keyboardtools.cpp`), when another of the application's
windows is active:
1. Sonde asks the platform to activate the target window, as now.
2. If the window is active within 500 ms, the call goes on, as now.
3. **New:** if it isn't, and activation inside Qt is on, Sonde makes it active inside Qt
   for the call.

With activation inside Qt off or unavailable, step 3 doesn't happen, and the reply says
what an inactive window changed, as now (0078).

### 2. Giving the focus back

`InsideQtActivation` remembers Qt's focus window when it is made. When released, it
gives the focus back to that window, rather than to none, if:
- that window still exists and is visible, and
- Qt's focus is still on the target window, or on a window no click could focus (0141's
  rule).

From the background, the remembered window is none, so nothing changes there. If the
person clicked another window during the call, the platform's change stands, as now.

### 3. What the reply says

The note says why Sonde acted inside Qt, and what the application saw. It is told in
full once per session, as 0079's note, then as the short line:

> Note: the platform didn't activate @0x... DolphinMainWindow "dragsrc" within 500 ms
> while @0x... QQuickWindowQmlImpl "focusable" was active, so Sonde made it active inside
> Qt for this call, and then gave the focus back to "focusable". The application saw
> both windows lose and gain focus.

The structured content has `windowActive: false` and `activatedInQt: true`, as from the
background.

### 4. Guides

- **[tools.md](../guide/tools.md)**, "When the window isn't active": the paragraph on
  asking the platform gains what happens when it refuses.
- **The changelog**, in "Changed", linking tools.md.
- **[rough-edges.md](../rough-edges.md):** the entry moves to "Fixed", corrected: the
  first check's window didn't accept focus.

### Tests

- **Unit tests,** offscreen. Offscreen grants every activation, so the test makes it
  refuse: a test hook that skips `requestActivate()`, as 0079's test turns its lookup
  off. With two windows, the second active:
  - `input_keys` fires a shortcut of the first window, and afterwards Qt's focus window
    is the second again.
  - The drag test of 0141 starts a drag in the first window.
  - With `SONDE_ACTIVATE_INSIDE_QT=0`, the inactive-window note, as now.
- **Dolphin** in the KDE container, as in the motivation: the drag starts and drops,
  and afterwards Qt's focus window and Openbox's active window are both the second
  window.

## Decisions

### D1. What Sonde does when the platform refuses

- **A (recommended): make the window active inside Qt for the call, after the wait.**
  The platform gets the first chance, as with a person's click, and a refusal costs the
  500 ms it costs now.
- B: don't ask the platform at all; within the application too, act inside Qt at once.
  No wait, and one path for all cases. But where the platform would grant the request,
  a person's click would have activated the window for good, raised it and moved the
  keyboard to it; inside Qt, the window would stay behind the other, and Qt and the
  platform would disagree for the call where they needn't.
- C: leave it, and say in the reply that the platform refused. The agent can't do
  anything about it, except ask the person to click the window, which 0079 found
  doesn't last.

*Decided (2026-12-21):* A, as recommended.

### D2. Where the focus goes afterwards

- **A (recommended): back to the window that had it,** if it still exists and is
  visible. That is what the platform says, so Qt and the platform agree again.
- B: to none, as from the background. Qt would then think no window is active while
  the platform shows the other window active, until the person next switches windows:
  shortcuts would stop working there.

*Decided (2026-12-21):* A, as recommended.

### D3. The wait

- **A (recommended): wait the 500 ms on each call.** The platform may grant a later
  request, such as after the person's next input, and the wait already happens today.
- B: remember a refusal for the process, and act inside Qt at once from then on. It
  saves 500 ms a call after the first, but a platform that grants the next request
  would never be asked again.

*Decided (2026-12-21):* A, as recommended.

### D4. The note

- **A (recommended): a variant of 0079's note,** naming the refusal and the window the
  focus went back to, told once per session together with 0079's. One mechanism, one
  note an agent learns once.
- B: 0079's note unchanged. Shorter, but it says "the application is in the
  background", which is wrong here, and doesn't say where the focus went.

*Decided (2026-12-21):* A, as recommended.

## Alternatives considered

- **Asking the platform with a newer time.** Qt's xcb plugin chooses the time it sends
  (not checked in Qt's source for this design); Sonde could send the request itself with
  a newer one. It reaches
  into the platform plugin, works on X11 only, and when granted it takes the focus for
  good, which is the platform's choice to refuse.

## Open questions

- **Wayland:** whether a request from within an application with the focus is refused.
  To check when Wayland is probed for 0079.

## References

- `whenActive()` in `src/gui/keyboardtools.cpp`, and `InsideQtActivation` in
  `src/gui/inputtools.cpp`.
- The rough edge of 2026-12-21 in [rough-edges.md](../rough-edges.md), "when another of
  the application's windows has the focus, the window manager may refuse Sonde's
  activation".
